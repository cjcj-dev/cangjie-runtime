// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#include "Heap/z/zAbort.hpp"
#include "Heap/z/zVerify.hpp"
#include "Heap/z/zJNICritical.hpp"
#include "Heap/z/zIterator.inline.hpp"
#include "Heap/z/zFlatArray.inline.hpp"
#include "Heap/z/zMark.hpp"
#include <array>
#include <cassert>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <iterator>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <unistd.h>
#include "Concurrency/CJThreadModel/CJThreadModel.h"
#include "Heap/z/zStoreBarrierBuffer.hpp"
#include "Heap/z/zThreadLocalData.hpp"
#include "Heap/z/zDirector.hpp"
#include "Heap/z/zMarkPartialArray.hpp"
#include "Heap/z/zRelocationSetSelector.hpp"
#include "Heap/z/zArray.inline.hpp"
#include "Heap/z/zPage.inline.hpp"
#include "Heap/z/zTask.hpp"
#include "Heap/z/zWorkers.inline.hpp"
#include "Heap/z/zGeneration.inline.hpp"
#include "Heap/z/zAddress.inline.hpp"
#include "Heap/z/zBarrier.inline.hpp"
#include "Common/SuspendibleThreadSet.h"
#include "Heap/z/zUncoloredRoot.inline.hpp"

#if defined(CJCJ_SELFHOST_ZGC_CYCLE)
// Pure-Cangjie rt_zgc_cycle. No entry returns void: a Cangjie Unit result takes a hidden sret pointer.
extern "C" uint64_t CJCJ_ZRelocateCopyObject(uint64_t from, uint64_t to, uint64_t size, uint64_t conjoint);
extern "C" uint64_t CJCJ_ZRelocateToAge(uint64_t fromAge, uint64_t tenuringThreshold);
extern "C" uint64_t CJCJ_ZRelocateDroppedAge(uint64_t fromAge);
#endif
#include "Mutator/MutatorManager.h"
#include "ObjectModel/MArray.inline.h"
#include "UnwindStack/StackFrameCursor.h"
#include "Heap/z/zStackWatermark.hpp"
#include "ObjectModel/RefField.inline.h"
#include "TypeInfoManager.h"
#include "Heap/z/zThreadLocalAllocBuffer.hpp"
#include "Heap/z/zRememberedSet.hpp"
#include "Heap/z/zRemembered.hpp"
#include "Heap/z/zForwarding.hpp"
#include "Heap/z/zRelocate.hpp"
#include "Heap/z/zPageAllocator.hpp"
#include <cmath>
#include <sched.h>
#if defined(_WIN64)
#include <processthreadsapi.h>
#endif
#include "Base/CString.h"
#include "Base/LogFile.h"
#include "Base/TimeUtils.h"
#include "Heap/z/zCollectedHeap.hpp"
#include "Heap/z/zDriver.hpp"
#include "Heap/z/zUncommitter.hpp"
#include "Heap/z/zStat.hpp"
#include "Heap/z/zUtils.inline.hpp"
#include "Common/BaseObject.h"
#include "Common/ScopedObjectAccess.h"
#include "Heap/z/zHeap.hpp"
#include "Heap/shared/collectedHeap.hpp"
#include "Heap/z/zForwardingTable.hpp"
#include "Mutator/Mutator.inline.h"
#if defined(CANGJIE_TSAN_SUPPORT)
#include "Sanitizer/SanitizerInterface.h"
#endif
#include "Sync/Sync.h"
#include <chrono>
#include "Heap/z/zPage.hpp"
#include "Base/Log.h"
#include "Heap/z/zGeneration.hpp"


namespace MapleRuntime {
static const ZStatCriticalPhase ZCriticalPhaseRelocationStall("Relocation Stall");

// ZGC zRelocate.cpp:1051-1078: claim each thread once across the workers.
class ZRelocateStoreBufferInstallBasePointersTask final : public ZTask {
    JavaThreadsIterator threads;
public:
    explicit ZRelocateStoreBufferInstallBasePointersTask(ZGeneration* generation)
        : ZTask("ZRelocateStoreBufferInstallBasePointersTask"), threads(generation->id_optional()) {}

    void work() override
    {
        // ZGC zRelocate.cpp:1065-1078, zRootsIterator.cpp:126-137: iterate
        // SMR-protected threads without Mutator::lifecycleLock; each buffer
        // synchronizes under its leaf basePointerLock and skips detached owners.
        threads.ApplyUnlocked([](Mutator& mutator) { mutator.GetGCData().storeBarrierBuffer->install_base_pointers(); });
    }
};

bool ZRelocate::IsFromObject(BaseObject* obj)
    {
        if (!Heap::IsHeapAddress(obj)) {
            return false;
        }
        const zaddress_unsafe addr = to_zaddress_unsafe(reinterpret_cast<uintptr_t>(obj));
        return (*ZGeneration::young()).forwarding_table().get(addr) != nullptr ||
               (*ZGeneration::old()).forwarding_table().get(addr) != nullptr;
    }

void ZRelocate::StartRelocationTasks(ZGenerationId generation)
{
    ZWorkers& workers = *(*ZGeneration::generation(static_cast<ZGenerationId>(generation))).Workers();
    auto& queue = *(*ZGeneration::generation(static_cast<ZGenerationId>(generation))).relocate().queue();
    CHECK(!queue.is_active());
    queue.activate(workers.active_workers());
}

// ZGC zRelocate.cpp:350-352.
void ZRelocate::add_remset(volatile zpointer* p)
{
    ZGeneration::young()->remember(p);
}

// ZGC zRelocate.cpp:1227-1255.
static void RemapAndMaybeAddRemset(volatile zpointer* p, zpointer ptr)
{
    const zaddress address = ZBarrier::load_barrier_on_oop_field_preloaded(p, ptr);
    if (is_null(address)) {
        return;
    }
    if (Heap::is_old(address)) {
        return;
    }
    ZRelocate::add_remset(p);
}

static void AddRemsetForFlipPromotedObject(BaseObject* object)
{
    TypeInfo* const klass = object->GetTypeInfoInline();
    if (klass->IsRawArray() && !ZVerifyOops) {
        const size_t ref = ZFlatArray::PairReferenceOffset(klass->GetComponentTypeInfo());
        if (ref != ZFlatArray::NoReference) {
            if (object->IsInvisibleObject()) {
                return;
            }
            auto* array = static_cast<MArray*>(object);
            const auto start = reinterpret_cast<uintptr_t>(array->ConvertToCArray()) + ref;
            const size_t length = array->GetLength();
            const uintptr_t bad = ZPointerStoreBadMask;
            for (size_t i = 0; i < length; ++i) {
                auto& field = HeapSlotAt(start + i * ZFlatArray::PairSize);
                const zpointer ptr = field.GetFieldValue(std::memory_order_relaxed);
                // Store-good fields already have a remembered-set entry.
                if ((raw(ptr) & bad) != 0) {
                    RemapAndMaybeAddRemset(field.AsZPointer(), ptr);
                }
            }
            return;
        }
    }
    ZIterator::basic_oop_iterate_safe(object, klass, [](RefField<>& field) {
        const zpointer ptr = field.GetFieldValue();
        if (!ZPointer::is_store_good(ptr)) {
            RemapAndMaybeAddRemset(field.AsZPointer(), ptr);
        }
    });
}

// These iterators scan promoted pages with an STS membership. ForwardTask
// uses the relocation queue instead and may own an in-place relocation.
// ZGC zRelocate.cpp:1272-1281: a promoted page is iterated without yielding;
// callers yield only between pages.
template<typename Visit>
static void ScanPromotedPage(ZPage* page, Visit visit)
{
    page->object_iterate([&](BaseObject* object) { visit(object); });
}

class ZRelocateAddRemsetForFlipPromoted final : public ZRestartableTask {
public:
    explicit ZRelocateAddRemsetForFlipPromoted(ZArray<ZPage*>* pages)
        : ZRestartableTask("ZRelocateAddRemsetForFlipPromoted"), iter(pages) {}
    void work() override
    {
        SuspendibleThreadSetJoiner stsJoiner;
        for (ZPage* page; iter.next(&page);) {
            ScanPromotedPage(page, AddRemsetForFlipPromotedObject);
            SuspendibleThreadSet::yield();
            if (ZGeneration::young()->Workers()->should_worker_resize()) {
                return;
            }
        }
    }
private:
    ZArrayParallelIterator<ZPage*> iter;
};

// ZGC zRelocate.cpp:1289: both generations submit their installed set.
void ZRelocate::relocate(ZRelocationSet* relocation_set)
{
    CHECK(relocation_set->generation() == generation);
    auto& manager = Heap::GetHeap().page_allocator();
    ZWorkers& workers = *generation->Workers();
    {
        // ZGC zRelocate.cpp:1289-1296: preserve object starts before page
        // relocation destroys the liveness information used to find them.
        ZRelocateStoreBufferInstallBasePointersTask bufferTask(generation);
        workers.run(&bufferTask);
    }
    if (generation->is_young()) {
        ForwardTask<Generation::Young> task(manager, relocation_set);
        workers.run(&task);
    } else {
        ForwardTask<Generation::Old> task(manager, relocation_set);
        workers.run(&task);
    }
    if (relocation_set->generation()->is_young()) {
        ZRelocateAddRemsetForFlipPromoted task(relocation_set->flip_promoted_pages());
        workers.run(&task);
    }
}

static void copy_relocated_object(zaddress from, zaddress to, size_t size, bool conjoint)
{
#if defined(CJCJ_SELFHOST_ZGC_CYCLE)
    static_assert(sizeof(zaddress) == sizeof(uint64_t) && sizeof(size_t) == sizeof(uint64_t));
    (void)CJCJ_ZRelocateCopyObject(untype(from), untype(to), size, conjoint ? 1 : 0);
#if defined(CANGJIE_TSAN_SUPPORT)
    Sanitizer::TsanFixShadow(reinterpret_cast<void*>(untype(from)), reinterpret_cast<void*>(untype(to)), size);
#endif
#else
    if (conjoint) {
        ZUtils::object_copy_conjoint(from, to, size);
    } else {
        ZUtils::object_copy_disjoint(from, to, size);
    }
#endif
}

zaddress ZRelocate::relocate_object_inner(ZForwarding* forwarding, zaddress from, ForwardingCursor* cursor)
{
    // ZGC zRelocate.cpp:354-380: allocation, disjoint copy, insert, undo.
    assert(Heap::GetHeap().IsSurvivedObject(to_object(from)) && "Should be live");
    const BaseObject* const fromObj = to_object(from);
    const size_t size = fromObj->GetSize(fromObj->GetTypeInfoInline());
    const PageAge toAge = forwarding->to_age();
    const zaddress to = to_zaddress(Heap::GetHeap().object_allocator().alloc_for_relocation(size, toAge));
    if (is_null(to)) {
        return zaddress::null;
    }

    copy_relocated_object(from, to, size, false);
    const zaddress result = forwarding->insert(from, to, cursor);
    if (result != to) {
        Heap::GetHeap().undo_alloc_object_for_relocation(to, size);
    }
    return result;
}


} // namespace MapleRuntime

namespace MapleRuntime {
// ZGC zRelocate.cpp:419-447: target pages are separate from mutator allocation.
static ZPage* AllocateRelocationTarget(ZForwarding* forwarding)
{
    ZAllocationFlags flags;
    flags.set_non_blocking();
    flags.set_gc_relocation();
    ZPage* source = forwarding->page();
    return Heap::alloc_page(forwarding->size(), source->type(), forwarding->to_age(), flags);
}

static void RetireRelocationTarget(ZGeneration* generation, ZPage* page)
{
    if (generation->is_young() && page->age() == PageAge::old) {
        generation->increase_promoted(page->GetRegionAllocatedSize());
    } else {
        generation->increase_compacted(page->GetRegionAllocatedSize());
    }
    if (page->GetRegionAllocatedSize() == 0) { Heap::free_page(page); }
}

ZPage* ZRelocateSmallAllocator::alloc_and_retire_target_page(ZForwarding* forwarding, ZPage* target)
{
    ZPage* page = AllocateRelocationTarget(forwarding);
    if (page == nullptr) { inPlaceCount.fetch_add(1, std::memory_order_relaxed); }
    if (target != nullptr) { RetireRelocationTarget(generation, target); }
    return page;
}
void ZRelocateSmallAllocator::free_target_page(ZPage* page)
{
    if (page != nullptr) { RetireRelocationTarget(generation, page); }
}
zaddress ZRelocateSmallAllocator::alloc_object(ZPage* page, size_t size) const
{
    return page == nullptr ? zaddress::null : to_zaddress(page->alloc_object(size));
}
void ZRelocateSmallAllocator::undo_alloc_object(ZPage* page, zaddress addr, size_t size) const
{
    page->undo_alloc_object(untype(addr), size);
}

// ZGC zRelocate.cpp:515-582: a medium in-place page is shared only after
// its source layout and previous remembered bitmap have been consumed.
ZRelocateMediumAllocator::~ZRelocateMediumAllocator()
{
    sharedTargets->apply_and_clear_targets([&](ZPage* page) {
        if (page != nullptr) { RetireRelocationTarget(generation, page); }
    });
}
ZPage* ZRelocateMediumAllocator::alloc_and_retire_target_page(ZForwarding* forwarding, ZPage* target)
{
    std::unique_lock<std::mutex> guard(lock);
    changed.wait(guard, [&] { return !inPlace; });
    const uint32_t partition = forwarding->page()->partition_id();
    const PageAge age = forwarding->to_age();
    if (sharedTargets->get(partition, age) == target) {
        ZPage* page = AllocateRelocationTarget(forwarding);
        sharedTargets->set(partition, age, page);
        if (page == nullptr) {
            inPlaceCount.fetch_add(1, std::memory_order_relaxed);
            inPlace = true;
        }
        if (target != nullptr) { RetireRelocationTarget(generation, target); }
    }
    return sharedTargets->get(partition, age);
}
void ZRelocateMediumAllocator::share_target_page(ZPage* page, uint32_t partition)
{
    std::lock_guard<std::mutex> guard(lock);
    CHECK(inPlace && page != nullptr);
    CHECK(sharedTargets->get(partition, page->age()) == nullptr);
    sharedTargets->set(partition, page->age(), page);
    inPlace = false;
    changed.notify_all();
}
zaddress ZRelocateMediumAllocator::alloc_object(ZPage* page, size_t size) const
{
    return page == nullptr ? zaddress::null : to_zaddress(page->alloc_object_atomic(size));
}
void ZRelocateMediumAllocator::undo_alloc_object(ZPage* page, zaddress addr, size_t size) const
{
    page->undo_alloc_object_atomic(untype(addr), size);
}

// ZGC zRelocate.cpp:587-1047. Each worker keeps targets across source pages.
// Only the mutator retain/copy/release path uses ZObjectAllocator.
template<class Allocator>
class ZRelocateWork {
public:
    // ZGC zRelocate.cpp:733-740.
    static bool AddRemsetIfYoung(volatile zpointer* field, zaddress address)
    {
        if (Heap::page(address)->IsYoungRegion()) {
            ZRelocate::add_remset(field);
            return true;
        }
        return false;
    }

    // ZGC zRelocate.cpp:742-794: defer unresolved young relocation; eagerly
    // remap null and old targets so they do not need a remembered-set entry.
    static void UpdateRemsetPromotedFilterAndRemapPerField(RefField<>& field)
    {
        volatile zpointer* const p = field.AsZPointer();
        const zpointer ptr = field.GetFieldValue();
        CHECK_DETAIL(ZPointer::is_old_load_good(ptr), "promoted field must be old load-good");
        if (ZPointer::is_store_good(ptr)) {
            // ZGC zRelocate.cpp:747-749: store-good already has a remset entry.
            return;
        }
        if (ZPointer::is_load_good(ptr)) {
            if (!is_null_any(ptr)) {
                AddRemsetIfYoung(p, ZPointer::uncolor(ptr));
            }
            return;
        }
        if (is_null_any(ptr)) {
            ZBarrier::remap_young_relocated(p, ptr);
            return;
        }
        const zaddress_unsafe address = ZPointer::uncolor_unsafe(ptr);
        ZForwarding* const forwarding = ZGeneration::young()->forwarding_table().get(address);
        if (forwarding == nullptr) {
            if (!AddRemsetIfYoung(p, safe(address))) {
                ZBarrier::remap_young_relocated(p, ptr);
            }
            return;
        }
        const zaddress to = forwarding->find(address);
        if (!is_null(to)) {
            if (!AddRemsetIfYoung(p, to)) {
                ZBarrier::remap_young_relocated(p, ptr);
            }
            return;
        }
        ZRelocate::add_remset(p);
    }

    static void UpdateRemsetPromoted(zaddress object)
    {
        ZIterator::basic_oop_iterate(to_object(object), UpdateRemsetPromotedFilterAndRemapPerField);
    }

    void UpdateRemsetOldToOld(zaddress from, zaddress to)
    {
        // ZGC zRelocate.cpp:652-738: the forwarding retains the source identity;
        // the young sequence selects the face active when old relocation started.
        ZPage* const fromPage = forwarding->page();
        ZPage* const toPage = Heap::page(to);
        const uintptr_t fromLocal = fromPage->local_offset(from);
        const BaseObject* const toObj = to_object(to);
        const size_t size = toObj->GetSize(toObj->GetTypeInfoInline());
        const bool iterateCurrent = ZGeneration::old()->active_remset_is_current() && !forwarding->in_place();
        auto iter = iterateCurrent
            ? fromPage->remset_iterator_limited_current(fromLocal, size)
            : fromPage->remset_iterator_limited_previous(fromLocal, size);
        BitMap::idx_t index;
        while (iter.next(&index)) {
            const uintptr_t offset = ZRememberedSet::to_offset(index) - fromLocal;
            auto* const p = reinterpret_cast<volatile zpointer*>(untype(to + offset));
            if (ZGeneration::young()->is_phase_mark()) {
                forwarding->relocated_remembered_fields_register(p);
            } else {
                toPage->remember(p);
                if (forwarding->in_place()) {
                    ASSERT(toPage->is_remembered(p));
                }
            }
        }
    }

    void UpdateRemsetForFields(zaddress from, zaddress to)
    {
        // ZGC zRelocate.cpp:801-815: use the immutable relocation plan, including
        // when an in-place destination has already replaced the source page table entry.
        if (forwarding->to_age() != PageAge::old) {
            return;
        }
        if (forwarding->from_age() == PageAge::old) {
            UpdateRemsetOldToOld(from, to);
            return;
        }
        UpdateRemsetPromoted(to);
    }

    ZRelocateWork(Allocator* allocator, ZRelocationTargets* targets, ZGeneration* generation)
        : allocator(allocator), targets(targets), generation(generation) {}
    ~ZRelocateWork()
    {
        targets->apply_and_clear_targets([&](ZPage* page) { allocator->free_target_page(page); });
        generation->increase_promoted(otherPromoted);
        generation->increase_compacted(otherCompacted);
    }

    // ZGC zRelocate.cpp:977-985,1031: detach before clearing the old bitmap.
    void clear_remset_before_in_place_reuse(ZPage* page)
    {
        if (forwarding->from_age() != PageAge::old) { return; }
        page->clear_remset_previous();
    }

    void do_forwarding(ZForwarding* owner)
    {
        forwarding = owner;
        ZPage* page = owner->page();
        ZVerify::BeforeRelocation(owner);
        iterate_objects(page);
        ZVerify::AfterRelocation(owner);
        if (ZVerifyForwarding) { owner->verify(); }
        generation->increase_freed(owner->size());
        const bool inPlace = owner->in_place();
        if (inPlace) { owner->in_place_relocation_finish(); }
        if (owner->from_age() == PageAge::old) { owner->relocated_remembered_fields_after_relocate(); }
        owner->release_page();
        if (inPlace) {
            ZPage* source = owner->detach_page();
            clear_remset_before_in_place_reuse(source);
            const uint32_t partition = source->partition_id();
            ZPage* target = targets->get(partition, owner->to_age());
            allocator->share_target_page(target, partition);
        } else {
            ZPage* source = owner->detach_page();
            Heap::free_page(source);
        }
    }

private:
    // ZGC zRelocate.cpp:1001: same single livemap entry as ZPage::object_iterate
    // (zPage.inline.hpp:319-331). The livemap is the only bound; a raw TLAB tail
    // holds no live bit and is never visited.
    void iterate_objects(ZPage* page)
    {
        constexpr size_t BatchSize = 16;
        zaddress batch[BatchSize];
        size_t count = 0;
        const auto flushBatch = [&]() {
            for (size_t i = 0; i < count; ++i) {
                forwarding->prefetch_entry(batch[i], true);
                __builtin_prefetch(to_object(batch[i]), 0, 1);
            }
            for (size_t i = 0; i < count; ++i) {
                relocate_object(batch[i]);
            }
            count = 0;
        };
        page->object_iterate([&](BaseObject* object) {
            batch[count++] = from_object(object);
            if (count == BatchSize) {
                flushBatch();
            }
        });
        if (count != 0) {
            flushBatch();
        }
    }
    void increase_other_forwarded(size_t size)
    {
        const size_t aligned = AlignUp<size_t>(size, size_t{1} << forwarding->object_alignment_shift());
        if (forwarding->is_promotion()) { otherPromoted += aligned; }
        else { otherCompacted += aligned; }
    }
    zaddress try_relocate_object_inner(zaddress from, uint32_t partition)
    {
        const BaseObject* const fromObj = to_object(from);
        const size_t size = fromObj->GetSize(fromObj->GetTypeInfoInline());
        ZPage* target = targets->get(partition, forwarding->to_age());
        ForwardingCursor cursor;
        if (const zaddress hit = forwarding->find(from, &cursor); !is_null(hit)) {
            increase_other_forwarded(size);
            return hit;
        }
        const zaddress addr = allocator->alloc_object(target, size);
        if (is_null(addr)) { return zaddress::null; }
        copy_relocated_object(from, addr, size, forwarding->in_place() && untype(addr) + size > untype(from));
        const zaddress result = forwarding->insert(from, addr, &cursor);
        if (result != addr) {
            allocator->undo_alloc_object(target, addr, size);
            increase_other_forwarded(size);
        }
        return result;
    }
    bool try_relocate_object(zaddress object, uint32_t partition)
    {
        const zaddress result = try_relocate_object_inner(object, partition);
        if (is_null(result)) { return false; }
        UpdateRemsetForFields(object, result);
        return true;
    }
    ZPage* start_in_place_relocation(zoffset watermark)
    {
        forwarding->in_place_relocation_claim_page();
        forwarding->in_place_relocation_start(watermark);
        ZPage* source = forwarding->page();
        ZPage* target = forwarding->is_promotion()
            ? source->clone_for_promotion() : source->reset(forwarding->to_age());
        target->reset_top_for_allocation();
        if (forwarding->from_age() == PageAge::old) {
            if (ZGeneration::old()->active_remset_is_current()) {
                target->verify_remset_cleared_previous();
                source->swap_remset_bitmaps();
            } else {
                target->verify_remset_cleared_current();
            }
        }
        if (forwarding->is_promotion()) {
            ZGeneration::young()->in_place_relocate_promote(source, target);
            ZGeneration::young()->register_in_place_relocate_promoted(source);
        }
        return target;
    }
    void relocate_object(zaddress object)
    {
        // ZGC zRelocate.cpp:902-905: the worker checks at the outer entry.
        assert(Heap::GetHeap().IsSurvivedObject(to_object(object)) && "Should be live");
        const uint32_t partition = forwarding->page()->partition_id();
        const PageAge age = forwarding->to_age();
        while (!try_relocate_object(object, partition)) {
            ZPage* target = targets->get(partition, age);
            ZPage* page = allocator->alloc_and_retire_target_page(forwarding, target);
            targets->set(partition, age, page);
            if (page != nullptr) { continue; }
            page = start_in_place_relocation(ZAddress::offset(object));
            targets->set(partition, age, page);
        }
    }
    Allocator* allocator;
    ZRelocationTargets* targets;
    ZGeneration* generation;
    ZForwarding* forwarding{nullptr};
    size_t otherPromoted{0};
    size_t otherCompacted{0};
};

template<Generation G>
void ForwardTask<G>::work()
{
    ZGeneration* generation = relocationSet->generation();
    ZRelocate& relocate = generation->relocate();
    ZRelocateWork<ZRelocateSmallAllocator> small(&smallAllocator, relocate.small_targets()->addr(), generation);
    ZRelocateWork<ZRelocateMediumAllocator> medium(&mediumAllocator, relocate.medium_targets()->addr(), generation);
    ZRelocateQueue& queue = *relocate.queue();
    const auto doForwarding = [&](ZForwarding* owner) {
        if (owner->page()->is_small()) { small.do_forwarding(owner); }
        else { medium.do_forwarding(owner); }
        owner->mark_done();
    };
    for (;;) {
        for (ZForwarding* owner; (owner = queue.synchronize_poll()) != nullptr;) { doForwarding(owner); }
        ZForwarding* owner = nullptr;
        if (!iter.next(&owner)) { break; }
        if (owner->claim()) { doForwarding(owner); }
        // ZGC zRelocate.cpp:1206-1214: finish one ordinary forwarding before
        // yielding the worker. The shared iterator survives the restart.
        if (generation->should_worker_resize()) { break; }
    }
    queue.leave();
}
template class ForwardTask<Generation::Young>;
template class ForwardTask<Generation::Old>;

} // namespace MapleRuntime

namespace MapleRuntime {


bool ZRelocateQueue::needs_attention() const
{
    return needsAttention.load(std::memory_order_relaxed) != 0;
}

void ZRelocateQueue::inc_needs_attention()
{
    needsAttention.fetch_add(1, std::memory_order_acq_rel);
}

void ZRelocateQueue::dec_needs_attention()
{
    needsAttention.fetch_sub(1, std::memory_order_acq_rel);
}

void ZRelocateQueue::activate(uint32_t workers)
{
    _is_active.store(true, std::memory_order_release);
    join(workers);
}

void ZRelocateQueue::deactivate()
{
    _is_active.store(false, std::memory_order_release);
    clear();
}

bool ZRelocateQueue::is_active() const
{
    return _is_active.load(std::memory_order_acquire);
}

void ZRelocateQueue::join(uint32_t workers)
{
    CHECK_DETAIL(workers != 0 && nworkers == 0 && nsynchronized == 0,
                 "invalid relocate queue join workers=%u nworkers=%u nsync=%u",
                 workers, nworkers, nsynchronized);
    nworkers = workers;
}

void ZRelocateQueue::resize_workers(uint32_t workers)
{
    CHECK_DETAIL(workers != 0 && nworkers == 0 && nsynchronized == 0,
                 "invalid relocate queue resize workers=%u nworkers=%u nsync=%u",
                 workers, nworkers, nsynchronized);
    std::lock_guard<std::mutex> guard(lock);
    nworkers = workers;
}

void ZRelocateQueue::leave()
{
    std::lock_guard<std::mutex> guard(lock);
    nworkers--;
    const bool done = prune();
    const bool last = synchronizeFlag && nworkers == nsynchronized;
    if (done || last) {
        attention.notify_all();
    }
}

void ZRelocateQueue::add_and_wait(ZForwarding* forwarding)
{
    ZStatTimer timer(ZCriticalPhaseRelocationStall);
    std::unique_lock<std::mutex> guard(lock);
    if (forwarding->is_done()) {
        return;
    }
    queue.append(forwarding);
    if (queue.length() == 1) {
        inc_needs_attention();
        attention.notify_all();
    }
    while (!forwarding->is_done()) {
        attention.wait(guard);
    }
}

bool ZRelocateQueue::prune()
{
    if (queue.is_empty()) {
        return false;
    }
    bool done = false;
    for (int i = 0; i < queue.length();) {
        ZForwarding* forwarding = queue.at(i);
        if (forwarding->is_done()) {
            done = true;
            queue.delete_at(i);
        } else {
            i++;
        }
    }
    if (queue.is_empty()) {
        dec_needs_attention();
    }
    return done;
}

ZForwarding* ZRelocateQueue::prune_and_claim()
{
    if (prune()) {
        attention.notify_all();
    }
    for (int i = 0; i < queue.length(); i++) {
        ZForwarding* forwarding = queue.at(i);
        if (forwarding->claim()) {
            return forwarding;
        }
    }
    return nullptr;
}

void ZRelocateQueue::synchronize_thread()
{
    nsynchronized++;
    if (nsynchronized == nworkers) {
        attention.notify_all();
    }
}

void ZRelocateQueue::desynchronize_thread()
{
    nsynchronized--;
}

ZForwarding* ZRelocateQueue::synchronize_poll()
{
    if (!needs_attention()) {
        return nullptr;
    }
    std::unique_lock<std::mutex> guard(lock);
    if (ZForwarding* forwarding = prune_and_claim()) {
        return forwarding;
    }
    if (!synchronizeFlag) {
        return nullptr;
    }
    synchronize_thread();
    do {
        attention.wait(guard);
        if (ZForwarding* forwarding = prune_and_claim()) {
            desynchronize_thread();
            return forwarding;
        }
    } while (synchronizeFlag);
    desynchronize_thread();
    return nullptr;
}

void ZRelocateQueue::clear()
{
    assert(nworkers == 0 && "Invalid state");
    if (queue.is_empty()) {
        return;
    }
    ZArrayIterator<ZForwarding*> iter(&queue);
    for (ZForwarding* forwarding; iter.next(&forwarding);) {
        assert(forwarding->is_done() && "All should be done");
    }
    assert(false && "Clear was not empty");
    queue.clear();
    dec_needs_attention();
}

void ZRelocateQueue::synchronize()
{
    std::unique_lock<std::mutex> guard(lock);
    synchronizeFlag = true;
    inc_needs_attention();
    while (nworkers != nsynchronized) {
        attention.wait(guard);
    }
}

void ZRelocateQueue::desynchronize()
{
    std::lock_guard<std::mutex> guard(lock);
    synchronizeFlag = false;
    dec_needs_attention();
    attention.notify_all();
}

PageAge ZRelocate::compute_to_age(PageAge fromAge)
{
    const uint32_t threshold = ZGeneration::young()->tenuring_threshold();
#if defined(CJCJ_SELFHOST_ZGC_CYCLE)
    static_assert(static_cast<uint32_t>(PageAge::eden) == 0 && static_cast<uint32_t>(PageAge::survivor14) == 14 &&
                  static_cast<uint32_t>(PageAge::old) == 15);
    return static_cast<PageAge>(CJCJ_ZRelocateToAge(static_cast<uint64_t>(fromAge), threshold));
#else
    return ComputeToAge(fromAge, threshold);
#endif
}

void ZRelocate::flip_age_pages(ZWorkers& workers, const ZArray<ZPage*>* pages)
{
    class ZFlipAgePagesTask : public ZTask {
    public:
        explicit ZFlipAgePagesTask(const ZArray<ZPage*>* pages)
            : ZTask("ZFlipAgePagesTask"), iter(pages)
        {}
        void work() override
        {
            SuspendibleThreadSetJoiner stsJoiner;
            ZArray<ZPage*> promoted;
            for (ZPage* prev; iter.next(&prev);) {
                const PageAge fromAge = prev->age();
                const PageAge toAge = ZRelocate::compute_to_age(fromAge);
                const bool promotion = toAge == PageAge::old;
                ZPage* const newPage = promotion
                    ? prev->clone_for_promotion()
                    : prev->reset(toAge);
                newPage->reset_livemap();
                if (promotion) {
                    ZGeneration::young()->flip_promote(prev, newPage);
                    promoted.append(prev);
                }
                SuspendibleThreadSet::yield();
            }
            // zRelocate.cpp:1363: registration goes through the generation.
            ZGeneration::young()->register_flip_promoted(promoted);
        }
    private:
        ZArrayParallelIterator<ZPage*> iter;
    };
    ZFlipAgePagesTask task(pages);
    workers.run(&task);
}

// The not-selected path of flip_age_pages, taken late by a young page whose
// forwarding was dropped right before the relocate-start pause. Flip promotion is
// ordered before this cycle's rendezvous handshake and promotion barrier
// (ZGeneration::flip_age_pages), which have already
// run, so the page is not promoted: it is aged as a survivor, capped at the oldest
// young age, and is collected as a young page again in a later cycle.
void ZRelocate::flip_age_dropped_pages(ZWorkers& workers, const ZArray<ZPage*>* pages)
{
    class ZFlipAgeDroppedPagesTask : public ZTask {
    public:
        explicit ZFlipAgeDroppedPagesTask(const ZArray<ZPage*>* pages)
            : ZTask("ZFlipAgeDroppedPagesTask"), iter(pages)
        {}
        void work() override
        {
            SuspendibleThreadSetJoiner stsJoiner;
            constexpr uint32_t oldestYoung = static_cast<uint32_t>(PageAge::survivor14);
            for (ZPage* page; iter.next(&page);) {
                const uint32_t fromAge = static_cast<uint32_t>(page->age());
                CHECK(fromAge <= oldestYoung);
#if defined(CJCJ_SELFHOST_ZGC_CYCLE)
                const PageAge toAge = static_cast<PageAge>(CJCJ_ZRelocateDroppedAge(fromAge));
#else
                const PageAge toAge = static_cast<PageAge>(fromAge < oldestYoung ? fromAge + 1 : oldestYoung);
#endif
                page->reset(toAge)->reset_livemap();
                SuspendibleThreadSet::yield();
            }
        }
    private:
        ZArrayParallelIterator<ZPage*> iter;
    };
    ZFlipAgeDroppedPagesTask task(pages);
    workers.run(&task);
}

void ZRelocate::barrier_promoted_pages(ZWorkers& workers, const ZArray<ZPage*>* flipPromoted,
                                       const ZArray<ZPage*>* relocatePromoted)
{
    class ZPromoteBarrierTask : public ZTask {
    public:
        ZPromoteBarrierTask(const ZArray<ZPage*>* flip, const ZArray<ZPage*>* relocate)
            : ZTask("ZPromoteBarrierTask"), flipIter(flip), relocateIter(relocate)
        {}
        void work() override
        {
            SuspendibleThreadSetJoiner stsJoiner;
            auto promoteBarriers = [](ZArrayParallelIterator<ZPage*>* iter) {
                for (ZPage* page; iter->next(&page);) {
                    ScanPromotedPage(page, [](BaseObject* obj) {
                        ZIterator::basic_oop_iterate_safe(obj, [](RefField<>& field) {
                            ZBarrier::promote_barrier_on_young_oop_field(
                                field.AsZPointer());
                        });
                    });
                    SuspendibleThreadSet::yield();
                }
            };
            promoteBarriers(&flipIter);
            promoteBarriers(&relocateIter);
        }
    private:
        ZArrayParallelIterator<ZPage*> flipIter;
        ZArrayParallelIterator<ZPage*> relocateIter;
    };
    ZPromoteBarrierTask task(flipPromoted, relocatePromoted);
    workers.run(&task);
}

} // namespace MapleRuntime

namespace MapleRuntime {
// ZGC zRelocate.cpp:412-416: consume the already published forwarding.
zaddress ZRelocate::forward_object(ZForwarding* forwarding, zaddress_unsafe from)
{
    const zaddress to = forwarding->find(from);
    DCHECK(!is_null(to));
    return to;
}

// zRelocate.cpp:382-410: lookup, retain/copy/release, then wait/forward.
zaddress ZRelocate::relocate_object(ZForwarding* forwarding, zaddress_unsafe from)
{
    ForwardingCursor cursor;
    if (const zaddress to = forwarding->find(from, &cursor); !is_null(to)) {
        return to;
    }
    if (forwarding->retain_page(&relocateQueue)) {
        DCHECK(generation->is_phase_relocate());
        const zaddress to = relocate_object_inner(forwarding, safe(from), &cursor);
        forwarding->release_page();
        if (!is_null(to)) {
            return to;
        }
        // ZGC zRelocate.cpp:402-406: only allocation failure after retaining
        // the page requests worker completion here. retain_page itself waits
        // for a claimed page (zForwarding.cpp:95-100).
        relocateQueue.add_and_wait(forwarding);
    }
    return forward_object(forwarding, from);
}
}


namespace MapleRuntime {
// ZGC zRelocate.cpp:1412-1418.
void ZRelocate::synchronize() { relocateQueue.synchronize(); }
void ZRelocate::desynchronize() { relocateQueue.desynchronize(); }
} // namespace MapleRuntime
