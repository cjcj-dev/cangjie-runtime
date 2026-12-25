// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#include "Heap/z/zRemembered.hpp"
#include "Heap/z/zAbort.inline.hpp"
#include "Heap/z/zUtils.inline.hpp"
#include "Heap/z/zRemembered.inline.hpp"
#include "Heap/z/zBarrier.inline.hpp"
#include "Heap/z/zForwarding.hpp"
#include "Heap/z/zForwardingTable.hpp"
#include "Heap/z/zGeneration.hpp"
#include "Heap/z/zGlobals.hpp"
#include "Heap/z/zHeap.hpp"
#include "Heap/z/zMark.hpp"
#include "Heap/z/zPage.hpp"
#include "Heap/z/zPageAllocator.hpp"
#include "Heap/z/zPageTable.hpp"
#include "Heap/z/zRelocate.hpp"
#include "Heap/z/zTask.hpp"
#include "Heap/z/zVerify.hpp"
#include "Heap/z/zWorkers.hpp"
#include "Heap/z/zRelocate.hpp"
#include "Common/BaseObject.inline.h"
#include "Common/SuspendibleThreadSet.h"
#include "Mutator/ThreadLocal.h"

#include <atomic>

namespace MapleRuntime {

ZRemembered::FoundOld::FoundOld()
    : _allocated_bitmap_0(ZAddressOffsetMax >> ZGranuleSizeShift, true),
      _allocated_bitmap_1(ZAddressOffsetMax >> ZGranuleSizeShift, true),
      _bitmaps{ &_allocated_bitmap_0, &_allocated_bitmap_1 }, _current(0)
{}

BitMap* ZRemembered::FoundOld::current_bitmap()
{
    return _bitmaps[_current];
}

BitMap* ZRemembered::FoundOld::previous_bitmap()
{
    return _bitmaps[_current ^ 1];
}

void ZRemembered::FoundOld::flip()
{
    _current ^= 1;
}

void ZRemembered::FoundOld::clear_previous()
{
    previous_bitmap()->clear_large_range(0, previous_bitmap()->size());
}

void ZRemembered::FoundOld::register_page(ZPage* page)
{
    CHECK(!page->IsYoungRegion());
    const size_t index = untype(page->start()) >> ZGranuleSizeShift;
    BitMap* bitmap = current_bitmap();
    CHECK(index < bitmap->size());
    bitmap->par_set_bit(index, std::memory_order_relaxed);
}

ZRemembered::ZRemembered(ZPageTable* page_table, const ZForwardingTable* old_forwarding_table,
                         RegionManager* page_allocator)
    : _page_table(page_table), _old_forwarding_table(old_forwarding_table),
      _page_allocator(page_allocator), _found_old()
{}

void ZRemembered::flip_found_old_sets()
{
    _found_old.flip();
}

void ZRemembered::clear_found_old_previous_set()
{
    _found_old.clear_previous();
}

void ZRemembered::register_found_old(ZPage* page)
{
    CHECK(!page->IsYoungRegion());
    CHECK(_page_table != nullptr);
    _found_old.register_page(page);
}

template<typename Function>
void ZRemembered::oops_do_forwarded_via_containing(const std::vector<ZRememberedSetContaining>* array,
                                                   Function function) const
{
    zaddress_unsafe from_addr = zaddress_unsafe::null;
    zaddress to_addr = zaddress::null;
    size_t object_size = 0;
    for (const ZRememberedSetContaining containing : *array) {
        if (from_addr != containing._addr) {
            from_addr = containing._addr;
            to_addr = ZGeneration::old()->relocate_or_remap_object(from_addr);
            const BaseObject* const toObj = to_object(to_addr);
            object_size = toObj->GetSize(toObj->GetTypeInfoInline());
        }
        const uintptr_t field_offset = untype(to_zaddress_unsafe(containing._field_addr)) - untype(from_addr);
        if (field_offset < object_size) {
            function(reinterpret_cast<volatile zpointer*>(untype(to_addr + field_offset)));
        }
    }
}

bool ZRemembered::should_scan_page(ZPage* page) const
{
    if (ZGeneration::old() == nullptr || !ZGeneration::old()->is_phase_relocate()) {
        return true;
    }
    ZForwarding* forwarding = (*ZGeneration::old()).forwarding(
        ZOffset::address_unsafe(page->start()));
    if (forwarding == nullptr) {
        return true;
    }
    if (!forwarding->relocated_remembered_fields_is_concurrently_scanned()) {
        return true;
    }
    return false;
}

static inline void PrefetchRemsetSlot(volatile zpointer* p)
{
    const zpointer obs = HeapSlotAt(p).GetFieldValue(std::memory_order_relaxed);
    if (is_null_any(obs)) {
        return;
    }
    if (LIKELY(ZPointer::is_load_good_or_null(obs))) {
        const zaddress addr = ZPointer::uncolor(obs);
        if (LIKELY(!is_null(addr) && Heap::IsHeapAddress(to_object(addr)))) {
            ZPage* const targetPage = Heap::page(addr);
            if (targetPage->IsYoungRegion()) {
                targetPage->prefetch_livemap(addr);
                __builtin_prefetch(to_object(addr), 0, 1);
            }
        }
        return;
    }
    ZGeneration* const gen = ZBarrier::remap_generation(obs);
    const zaddress_unsafe unsafe = ZPointer::uncolor_unsafe(obs);
    if (ZForwarding* const fwd = gen->forwarding_table().get(unsafe)) {
        fwd->prefetch_entry(unsafe, false);
    }
}

bool ZRemembered::scan_page_and_clear_remset(ZPage* page, MarkThreadLocalStacks* stacks, MarkLiveCache* cache) const
{
    const bool can_trust_live_bits =
        page->is_relocatable() && !ZGeneration::old()->is_phase_mark();
    bool result = false;
    // ZGC zRemembered.cpp:127-168 scans one page inside a single STS-joined
    // interval; the only yield is between pages (zRemembered.cpp:536). A
    // mid-page yield lets a safepoint release the page under the scan.
    constexpr size_t BatchSize = 16;
    volatile zpointer* batch[BatchSize];
    size_t count = 0;
    const auto flushBatch = [&]() {
        for (size_t i = 0; i < count; ++i) {
            PrefetchRemsetSlot(batch[i]);
        }
        for (size_t i = 0; i < count; ++i) {
            result |= scan_field_on_page(batch[i], page, stacks, cache);
        }
        count = 0;
    };
    const auto scan = [&](volatile zpointer* p) {
        batch[count++] = p;
        if (count == BatchSize) {
            flushBatch();
        }
    };
    if (!can_trust_live_bits) {
        page->oops_do_remembered(scan);
    } else if (page->is_marked()) {
        page->oops_do_remembered_in_live(scan);
    }
    if (count != 0) {
        flushBatch();
    }
    if (ZVerifyRemembered) {
        // Order pointer self healing before clearing the previous remset bits.
        std::atomic_thread_fence(std::memory_order_release);
    }
    if (!can_trust_live_bits || page->is_marked()) {
        page->clear_remset_previous();
    }
    return result;
}

#if defined(MRT_TESTABLE_INTERNALS)
bool ZRemembered::ScanPageAndClearRemsetForTest(ZPage* page) const
{
    return scan_page_and_clear_remset(page);
}
#endif

static void fill_containing(std::vector<ZRememberedSetContaining>* array, ZPage* page)
{
    ZRememberedSetContainingIterator iter(page);
    for (ZRememberedSetContaining containing; iter.next(&containing);) {
        array->push_back(containing);
    }
}

struct ZRememberedScanForwardingContext {
    std::vector<ZRememberedSetContaining> _containing_array;
};

bool ZRemembered::scan_forwarding(ZForwarding* forwarding, void* context_void, MarkThreadLocalStacks* stacks,
                                  MarkLiveCache* cache) const
{
    auto* context = static_cast<ZRememberedScanForwardingContext*>(context_void);
    bool result = false;
    if (forwarding->retain_page(ZGeneration::old()->relocate().queue())) {
        forwarding->relocated_remembered_fields_notify_concurrent_scan_of();
        context->_containing_array.clear();
        fill_containing(&context->_containing_array, forwarding->page());
        forwarding->release_page();
        oops_do_forwarded_via_containing(&context->_containing_array, [&](volatile zpointer* p) {
            result |= scan_field_on_page(p, nullptr, stacks, cache);
        });
    } else {
        forwarding->relocated_remembered_fields_apply_to_published([&](volatile zpointer* field) {
            result |= scan_field_on_page(field, nullptr, stacks, cache);
        });
    }
    return result;
}

ZRemsetTableIterator::ZRemsetTableIterator(ZRemembered* remembered, bool previous)
    : _remembered(remembered),
      _bm(previous ? remembered->_found_old.previous_bitmap() : remembered->_found_old.current_bitmap()),
      _page_table(remembered->_page_table),
      _old_forwarding_table(remembered->_old_forwarding_table),
      _claimed(0)
{}

bool ZRemsetTableIterator::next(ZRemsetTableEntry* entry_addr)
{
    BitMap::idx_t prev = __atomic_load_n(&_claimed, __ATOMIC_RELAXED);
    for (;;) {
        if (prev == _bm->size()) {
            return false;
        }
        const BitMap::idx_t page_index = _bm->find_first_set_bit(__atomic_load_n(&_claimed, __ATOMIC_RELAXED));
        if (page_index == _bm->size()) {
            __atomic_compare_exchange_n(&_claimed, &prev, page_index, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED);
            return false;
        }
        BitMap::idx_t expected = prev;
        if (!__atomic_compare_exchange_n(&_claimed, &expected, page_index + 1, false, __ATOMIC_RELAXED,
                                         __ATOMIC_RELAXED)) {
            prev = expected;
            continue;
        }
        ZForwarding* forwarding = nullptr;
        if (ZGeneration::old()->is_phase_relocate()) {
            forwarding = _old_forwarding_table->at(page_index);
        }
        ZPage* page = _page_table->at(page_index);
        if (page != nullptr && page->IsYoungRegion()) {
            page = nullptr;
        }
        if (page == nullptr && forwarding == nullptr) {
            continue;
        }
        entry_addr->_forwarding = forwarding;
        entry_addr->_page = page;
        return true;
    }
}

void ZRemembered::remap_current(ZRemsetTableIterator* iter)
{
    for (ZRemsetTableEntry entry; iter->next(&entry);) {
        CHECK(entry._forwarding == nullptr);
        CHECK(entry._page != nullptr);
        entry._page->oops_do_current_remembered([](volatile zpointer* p) {
            (void)ZBarrier::load_barrier_on_oop_field(p);
        });
    }
}

bool ZRemembered::scan_field(volatile zpointer* p) const
{
    return scan_field_on_page(p, nullptr, nullptr, nullptr);
}

bool ZRemembered::scan_field_on_page(volatile zpointer* p, ZPage* oldPage, MarkThreadLocalStacks* stacks,
                                     MarkLiveCache* cache) const
{
    RefField<>& field = HeapSlotAt(p);
    if (ZBarrier::RemsetBarrierOnOopField(field, stacks, cache)) {
        if (oldPage != nullptr) {
            oldPage->remember(p);
        } else {
            remember(p);
        }
        return true;
    }
    return false;
}

void ZRemembered::flip()
{
    ZRememberedSet::flip();
    flip_found_old_sets();
}

class ZRememberedScanMarkFollowTask : public ZRestartableTask {
private:
    ZRemembered* const _remembered;
    ZMark* const _mark;
    ZRemsetTableIterator _remset_table_iterator;

public:
    ZRememberedScanMarkFollowTask(ZRemembered* remembered, ZMark* mark)
        : ZRestartableTask("ZRememberedScanMarkFollowTask"),
          _remembered(remembered),
          _mark(mark),
          _remset_table_iterator(remembered, true)
    {
        _mark->PrepareWork();
        Heap::GetHeap().page_allocator().enable_safe_destroy();
    }

    ~ZRememberedScanMarkFollowTask()
    {
        Heap::GetHeap().page_allocator().disable_safe_destroy();
        _mark->FinishWork();
        _remembered->clear_found_old_previous_set();
    }

    void work_inner()
    {
        ZRememberedScanForwardingContext context;
        const uint32_t workerId = WorkerThread::worker_id();
        MarkContext markContext(_mark->NWorkers(), workerId, _mark->Stripes(), _mark->Stacks());
        if (!_mark->FollowWork(markContext, true)) {
            return;
        }
        MarkThreadLocalStacks* const stacks = &markContext.Stacks();
        MarkLiveCache* const cache = &markContext.Cache();
        for (ZRemsetTableEntry entry; _remset_table_iterator.next(&entry);) {
            bool left_marking = false;
            ZForwarding* forwarding = entry._forwarding;
            ZPage* page = entry._page;
            if (forwarding != nullptr) {
                bool found_roots = _remembered->scan_forwarding(forwarding, &context, stacks, cache);
                ZVerify::AfterScan(forwarding);
                if (found_roots) {
                    left_marking = !_mark->FollowWork(markContext, true);
                }
            }
            if (page != nullptr) {
                if (_remembered->should_scan_page(page)) {
                    bool found_roots = _remembered->scan_page_and_clear_remset(page, stacks, cache);
                    if (found_roots && !left_marking) {
                        left_marking = !_mark->FollowWork(markContext, true);
                    }
                }
                _remembered->register_found_old(page);
            }
            SuspendibleThreadSet::yield();
            if (left_marking) {
                return;
            }
        }
        _mark->FollowWork(markContext, false);
    }

    void work() override
    {
        SuspendibleThreadSetJoiner sts_joiner;
        work_inner();
        Heap::GetHeap().mark_flush(ThreadLocal::GetGCData());
    }

    void resize_workers(uint32_t nworkers) override
    {
        _mark->ResizeWorkers(nworkers);
    }
};

void ZRemembered::scan_and_follow(ZMark* mark)
{
    {
        ZRememberedScanMarkFollowTask task(this, mark);
        ZWorkers* workers = (*ZGeneration::young()).Workers();
        CHECK_DETAIL(workers != nullptr, "ZRemembered::scan_and_follow requires young workers");
        workers->run(&task);
        if (ZAbort::should_abort() || !mark->TryTerminateFlush()) {
            return;
        }
    }
    mark->MarkFollow();
}

} // namespace MapleRuntime
