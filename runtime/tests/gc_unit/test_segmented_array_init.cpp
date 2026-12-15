// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.


#include <atomic>
#include <chrono>
#include <thread>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <dlfcn.h>
#include <cstdlib>
#include <cstring>
#include <vector>
#include "Heap/z/concurrentGCBreakpoints.hpp"
#include <memory>
#include <optional>
#include "LoaderManager.h"
#include "Heap/z/zWorkers.hpp"
#include "Heap/z/zAddress.hpp"
#if defined(__linux__)
#include <sched.h>
#include <sys/wait.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

#include "gc_unittest.hpp"

#include "Cangjie.h"
#include "Common/Runtime.h"
#include "Concurrency/ConcurrencyModel.h"
extern "C" void CJ_ScheduleAllCJThreadVisit(void (*visitor)(void*, void*), void* handle);
#include "Common/ScopedObjectAccess.h"
#include "Heap/z/zCollectedHeap.hpp"
#include "Heap/z/zGeneration.inline.hpp"
#include "Heap/z/zDriver.hpp"
#include "Heap/z/zDriverPort.hpp"
#include "Heap/z/zMarkPartialArray.hpp"
#include "Heap/z/zIterator.inline.hpp"
#include "Heap/z/zHeapIterator.hpp"
#include "Heap/z/zHeap.hpp"
#include "Mutator/Mutator.h"
#include "Mutator/MutatorManager.h"
#include "Mutator/VMOperation.h"
#include "ObjectModel/MArray.inline.h"
#include "ObjectModel/MObject.h"
#include "TypeInfoManager.h"
#include "Heap/z/zMarkStack.hpp"
#include "Heap/z/zMark.hpp"
#include "Heap/z/zMark.hpp"
#include "Heap/z/zBarrier.hpp"
#include "Heap/z/zStoreBarrierBuffer.hpp"

namespace MapleRuntime {
extern "C" ArrayRef MCC_NewObjArray(const TypeInfo* arrayInfo, MIndex nElems);
extern "C" ArrayRef MCC_NewArray(const TypeInfo* arrayInfo, MIndex nElems);
extern "C" void MCC_WriteStructField(ObjectPtr, MAddress, size_t, MAddress, size_t, GCTib);
extern "C" ArrayRef MCC_NewArray8(const TypeInfo* arrayInfo, MIndex nElems);
extern "C" ArrayRef MCC_NewArray64(const TypeInfo* arrayInfo, MIndex nElems);
}

#include "Heap/z/zAccess.hpp"

using namespace MapleRuntime;
using namespace MapleRuntime::GcUnit;

namespace {
struct ReferenceArrayTypeInfos {
    ReferenceArrayTypeInfos()
    {
        std::memset(componentStorage, 0, sizeof(componentStorage));
        component = reinterpret_cast<TypeInfo*>(componentStorage);
        component->SetType(TypeKind::TYPE_KIND_CLASS);
        component->SetInstanceSize(sizeof(void*));

        std::memset(arrayStorage, 0, sizeof(arrayStorage));
        array = reinterpret_cast<TypeInfo*>(arrayStorage);
        array->SetType(TypeKind::TYPE_KIND_RAWARRAY);
        array->SetComponentTypeInfo(component);

        TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(
            reinterpret_cast<uintptr_t>(this), sizeof(*this));
    }

    alignas(TypeInfo) unsigned char componentStorage[sizeof(TypeInfo)];
    alignas(TypeInfo) unsigned char arrayStorage[sizeof(TypeInfo)];
    TypeInfo* component = nullptr;
    TypeInfo* array = nullptr;
};

ReferenceArrayTypeInfos& GetReferenceArrayTypeInfos()
{
    static ReferenceArrayTypeInfos infos;
    return infos;
}

struct ByteArrayTypeInfos {
    ByteArrayTypeInfos()
    {
        std::memset(componentStorage, 0, sizeof(componentStorage));
        component = reinterpret_cast<TypeInfo*>(componentStorage);
        component->SetType(TypeKind::TYPE_KIND_UINT8);
        component->SetInstanceSize(sizeof(uint8_t));

        std::memset(arrayStorage, 0, sizeof(arrayStorage));
        array = reinterpret_cast<TypeInfo*>(arrayStorage);
        array->SetType(TypeKind::TYPE_KIND_RAWARRAY);
        array->SetComponentTypeInfo(component);

        TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(
            reinterpret_cast<uintptr_t>(this), sizeof(*this));
    }

    alignas(TypeInfo) unsigned char componentStorage[sizeof(TypeInfo)];
    alignas(TypeInfo) unsigned char arrayStorage[sizeof(TypeInfo)];
    TypeInfo* component = nullptr;
    TypeInfo* array = nullptr;
};

ByteArrayTypeInfos& GetByteArrayTypeInfos()
{
    static ByteArrayTypeInfos infos;
    return infos;
}


struct PlainStructArrayTypeInfos : ByteArrayTypeInfos {
    PlainStructArrayTypeInfos()
    {
        component->SetType(TypeKind::TYPE_KIND_STRUCT);
        component->SetInstanceSize(sizeof(uint64_t));
    }
};
PlainStructArrayTypeInfos& GetPlainStructArrayTypeInfos()
{
    static PlainStructArrayTypeInfos infos;
    return infos;
}

// Same flattened shape as an entry array, with one independently traceable
// strong reference between two primitive words. No String/AST metadata model.
struct BufferedStructEntry {
    uintptr_t key;
    BaseObject* value;
    uintptr_t stamp;
};
static_assert(offsetof(BufferedStructEntry, value) == sizeof(uintptr_t));
static_assert(sizeof(BufferedStructEntry) == 3 * sizeof(uintptr_t));

struct BufferedStructEntryArrayInfos : ByteArrayTypeInfos {
    BufferedStructEntryArrayInfos()
    {
        component->SetType(TypeKind::TYPE_KIND_STRUCT);
        component->SetInstanceSize(sizeof(BufferedStructEntry));
        component->SetFlagHasRefField();
        GCTib tib{};
        tib.tag = SIGN_BIT | 2;
        component->SetGCTib(tib);
    }
};
BufferedStructEntryArrayInfos& GetBufferedStructEntryArrayInfos()
{
    static BufferedStructEntryArrayInfos infos;
    return infos;
}

struct PairStructArrayTypeInfos : ByteArrayTypeInfos {
    explicit PairStructArrayTypeInfos(size_t column)
    {
        component->SetType(TypeKind::TYPE_KIND_STRUCT);
        component->SetInstanceSize(2 * sizeof(uintptr_t));
        component->SetFlagHasRefField();
        GCTib tib{};
        tib.tag = SIGN_BIT | (uintptr_t(1) << column);
        component->SetGCTib(tib);
    }
};

TypeInfo* GetPairStructArrayType(size_t column)
{
    static PairStructArrayTypeInfos first(0);
    static PairStructArrayTypeInfos second(1);
    return (column == 0 ? first : second).array;
}

// External controller: a real collection is already waiting for the mutator
// when allocation starts. The first product yield lets mark-start proceed.
// Neither initialization nor a synthetic payload is compiled into this test.
class ArrayGCWindow {
public:
    ArrayGCWindow(Mutator* target, bool enabled, bool young, size_t requests)
        : target(target), enabled(enabled), young(young), requests(requests) {}
    void start()
    {
        if (!enabled) { return; }
        // Existing root-observer ownership keeps HandleSuspensionRequest from
        // returning while the external thread reads the initialization window.
        // No product callback or allocation wrapper is installed.
        target->VisitMutatorRoots([&](ObjectRef& root) {
            ordinarySlots.push_back(reinterpret_cast<uintptr_t>(&root));
        });
        target->IncObserver();
        requester = std::thread([&] {
            for (size_t i = 0; i < requests; ++i) {
                Heap::GetHeap().RequestGC(young ? GC_REASON_YOUNG : GC_REASON_FORCE);
                target->MutatorLock();
                zaddress_unsafe* slot = target->GetGCData().invisible_root();
                MArray* array = slot == nullptr ? nullptr : static_cast<MArray*>(to_object(safe(*slot)));
                if (array != nullptr) {
                    windowAddress.store(reinterpret_cast<uintptr_t>(array), std::memory_order_release);
                    windowSlot.store(reinterpret_cast<uintptr_t>(slot), std::memory_order_release);
                    const uint64_t sequence =
                        (*ZGeneration::generation(young ? ZGenerationId::young : ZGenerationId::old)).seqnum();
                    windowSequence.store(sequence, std::memory_order_release);
                    size_t fields = 0;
                    auto visit = [&](RefField<>&) { ++fields; };
                    ZBasicOopIterateClosure<decltype(visit)> closure(visit);
                    ZIterator::oop_iterate_safe(array, &closure);
                    if (!array->IsInvisibleObject() || fields != 0) {
                        headerInvalid.store(true, std::memory_order_release);
                    }
                }
                target->MutatorUnlock();
                std::vector<uintptr_t> observed;
                target->VisitMutatorRoots([&](ObjectRef& root) {
                    observed.push_back(reinterpret_cast<uintptr_t>(&root));
                });
                ordinaryPreserved.store(observed == ordinarySlots, std::memory_order_release);
            }
            target->DecObserver();
        });
        const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (!MutatorManager::Instance().SyncTriggered() && std::chrono::steady_clock::now() < limit) {
            std::this_thread::yield();
        }
        armed = MutatorManager::Instance().SyncTriggered();
    }
    void finish()
    {
        if (!enabled) { return; }
        // The returned array is checked before entering a saferegion. Do not
        // keep a native unregistered array pointer across the remaining GC.
        ScopedEnterSaferegion saferegion(true);
        requester.join();
    }
    Mutator* target;
    bool enabled;
    bool young;
    size_t requests;
    uint64_t before = 0;
    bool armed = false;
    std::atomic<uint64_t> windowSequence{0};
    std::atomic<bool> headerInvalid{false};
    std::atomic<uintptr_t> windowAddress{0};
    std::atomic<uintptr_t> windowSlot{0};
    std::atomic<bool> ordinaryPreserved{true};
    std::vector<uintptr_t> ordinarySlots;
    std::thread requester;
};

constexpr MIndex kLargeRefLength = 1024 * 1024;

#if defined(__linux__)
void* CheckDemandPagedArray(void*)
{
    Mutator::GetMutator()->SetManagedContext(false);
    constexpr size_t length = 32 * 1024 * 1024;
    MArray* array = MCC_NewArray8(GetByteArrayTypeInfos().array, length);
    if (!array || array->GetLength() != length) { return reinterpret_cast<void*>(1); }
    const size_t page = static_cast<size_t>(sysconf(_SC_PAGESIZE));
    auto* interior = reinterpret_cast<unsigned char*>(AlignUp(
        reinterpret_cast<uintptr_t>(array->ConvertToCArray()), page));
    constexpr size_t pages = 256;
    unsigned char residency[pages];
    if (mincore(interior, pages * page, residency) != 0) { return reinterpret_cast<void*>(2); }
    size_t resident = 0;
    for (auto value : residency) { resident += value & 1; }
    for (size_t i = 0; i < pages; ++i) {
        if (interior[i * page] != 0) { return reinterpret_cast<void*>(3); }
        interior[i * page] = 17;
    }
    if (mincore(interior, pages * page, residency) != 0) { return reinterpret_cast<void*>(4); }
    size_t touched = 0;
    for (auto value : residency) { touched += value & 1; }
    std::fprintf(stderr, "DEMAND_PAGED_ARRAY before=%zu after=%zu pages=%zu\n", resident, touched, pages);
    return reinterpret_cast<void*>(resident == 0 && touched == pages ? 0 : 5);
}
#endif

void* RunDirtySmallArrayCase(void*)
{
    Mutator* mutator = Mutator::GetMutator();
    mutator->SetManagedContext(false);
    TypeInfo* type = GetByteArrayTypeInfos().array;
    AllocBuffer* buffer = AllocBuffer::GetAllocBuffer();
    // Supply actual heap extents to the existing TLAB, with dirty bytes rather
    // than relying on a fresh OS page. Allocation and initialization below are
    // the public product entry, never a test-side copy of mem_clear.
    const MIndex lengths[] = {0, 1, 7, 8, 9, 15, 16, 17, 20, 23, 24, 25, 63, 64, 65};
    for (MIndex length : lengths) {
        buffer->RetireTLAB(false);
        size_t actual = 0;
        const uintptr_t start = ZCollectedHeap::heap()->allocate_new_tlab(4096, 4096, &actual);
        if (start == 0 || actual != 4096) { return reinterpret_cast<void*>(1); }
        std::memset(reinterpret_cast<void*>(start), 0xa5, actual);
        buffer->FillTLAB(start, actual);
        const size_t size = AlignUp(MArray::GetContentOffset() + length, sizeof(uintptr_t));
        MArray* array = MCC_NewArray8(type, length);
        const bool reused = reinterpret_cast<uintptr_t>(array) == start;
        if (!reused) { return reinterpret_cast<void*>(2); }
        size_t mismatches = 0;
        const auto* bytes = reinterpret_cast<const unsigned char*>(start);
        for (size_t i = MArray::GetContentOffset(); i < size; ++i) {
            mismatches += bytes[i] != 0;
        }
        bool guard = true;
        for (size_t i = size; i < size + sizeof(uintptr_t); ++i) { guard &= bytes[i] == 0xa5; }
        const bool header = array->GetLength() == length && array->GetTypeInfo() == type &&
                            !array->IsInvisibleObject();
        std::fprintf(stderr, "SMALL_ARRAY_DIRTY_TARGET length=%zu bytes=%zu reused=%d mismatches=%zu guard=%d header=%d\n",
                     static_cast<size_t>(length), size, reused, mismatches, guard, header);
        if (mismatches != 0 || !guard || !header) { return reinterpret_cast<void*>(3); }
    }
    mutator->SetManagedContext(true);
    return nullptr;
}

void* RunArrayCase(void* argument)
{
    const uintptr_t mode = reinterpret_cast<uintptr_t>(argument);
    const bool flatPair = (mode & 256) != 0;
    const size_t pairColumn = (mode & 512) == 0 ? 0 : 1;
    const bool flatRefs = flatPair || (mode & 128) != 0;
    const bool plainStruct = (mode & 64) != 0;
    const bool primitive = (mode & 1) != 0 || plainStruct;
    const bool small = (mode & 2) != 0;
    const bool young = (mode & 4) != 0;
    const bool full = (mode & 8) != 0;
    const bool twice = (mode & 16) != 0;
    Mutator* mutator = Mutator::GetMutator();
    mutator->SetManagedContext(false);
    const MIndex length = plainStruct ? (1024 * 1024 / sizeof(uint64_t)) :
        small ? 16 : kLargeRefLength + ((mode & 32) != 0 ? 1 : 0);
    auto& heap = Heap::GetHeap();
    if (primitive && !small && (young || full)) {
        // Fresh primed anonymous medium pages carry _zeroed_tail and legitimately
        // skip segmented zeroing in ObjArrayAllocator::initialize_precleared().
        // Dirty and reclaim one medium allocation first so the target array reuses
        // a recycled non-zeroed page and exercises segmented clearing across GC.
        MArray* dirty = MCC_NewArray8(GetByteArrayTypeInfos().array, kLargeRefLength);
        if (dirty != nullptr) {
            std::memset(dirty->ConvertToCArray(), 0xa5, dirty->GetContentSize());
            heap.RequestGC(GC_REASON_YOUNG);
        }
    }
    const ZGenerationId generation = young ? ZGenerationId::young : ZGenerationId::old;
    const uint64_t before = (*ZGeneration::generation(generation)).seqnum();
    const uint64_t youngBefore = (*ZGeneration::young()).seqnum();
    const uint64_t oldBefore = (*ZGeneration::old()).seqnum();
    const uintptr_t colorBefore = ::g_cjStoreGoodMask;
    // Initialize fixture metadata before a GC is queued.
    TypeInfo* arrayType = flatPair ? GetPairStructArrayType(pairColumn) :
        flatRefs ? GetBufferedStructEntryArrayInfos().array : plainStruct ? GetPlainStructArrayTypeInfos().array :
        primitive ? GetByteArrayTypeInfos().array : GetReferenceArrayTypeInfos().array;
    ArrayGCWindow window(mutator, young || full, young, twice ? 2 : 1);
    window.before = before;
    const bool emptyBefore = mutator->GetGCData().invisible_root() == nullptr;
    window.start();
    MArray* array = flatRefs ? MCC_NewArray(arrayType, length) : plainStruct ? MCC_NewArray64(arrayType, length) :
        primitive ? MCC_NewArray8(arrayType, length) : MCC_NewObjArray(arrayType, length);
    if (array == nullptr) { window.finish(); return reinterpret_cast<void*>(1); }
    size_t mismatches = 0;
    const uintptr_t expected = primitive || small ? 0 :
        (::g_cjStoreGoodMask | ((young || full) ? ZPointerRememberedMask : 0));
    if (flatPair) {
        const auto* words = reinterpret_cast<const uintptr_t*>(array->ConvertToCArray());
        for (size_t i = 0; i < length; ++i) {
            mismatches += words[2 * i + pairColumn] != expected || words[2 * i + (1 - pairColumn)] != 0;
        }
    } else if (flatRefs) {
        const auto* words = reinterpret_cast<const uintptr_t*>(array->ConvertToCArray());
        for (size_t i = 0; i < length; ++i) {
            mismatches += words[3 * i] != 0 || words[3 * i + 1] != expected || words[3 * i + 2] != 0;
        }
    } else if (primitive) {
        for (size_t i = 0; i < array->GetContentSize(); ++i) {
            mismatches += array->ConvertToCArray()[i] != 0;
        }
    } else {
        const uintptr_t* elements = reinterpret_cast<const uintptr_t*>(array->ConvertToCArray());
        for (size_t i = 0; i < length; ++i) {
            // ZGC zObjArrayAllocator.cpp:158-169: later GC flips during the
            // second pass can change its per-segment store-good color, but
            // every null must retain both remembered bits and a null address.
            const bool valid = twice ?
                ((elements[i] & ~ZPointerAllMetadataMask) == 0 &&
                 (elements[i] & ZPointerRememberedMask) == ZPointerRememberedMask) :
                elements[i] == expected;
            mismatches += !valid;
        }
    }
    const bool uninterrupted = young || full ||
        (youngBefore == (*ZGeneration::young()).seqnum() &&
         oldBefore == (*ZGeneration::old()).seqnum() && colorBefore == ::g_cjStoreGoodMask);
    const bool published = !array->IsInvisibleObject() && mutator->GetGCData().invisible_root() == nullptr;
    const uint64_t after = (*ZGeneration::generation(generation)).seqnum();
    const uint64_t inWindow = window.windowSequence.load(std::memory_order_acquire);
    const bool gc = !(young || full) || (window.armed && inWindow >= before + (twice ? 2 : 1));
    const bool header = !window.headerInvalid.load(std::memory_order_acquire);
    const bool lengthValid = array->GetLength() == length;
    const bool ordinary = window.ordinaryPreserved.load(std::memory_order_acquire);
    const bool windowResult = !(young || full) ||
        (window.windowSlot.load(std::memory_order_acquire) != 0 &&
         window.windowAddress.load(std::memory_order_acquire) == reinterpret_cast<uintptr_t>(array));
    std::fprintf(stderr, "INVISIBLE_WINDOW_TARGET mode=%zu before_empty=%d after_empty=%d window_result=%d ordinary_preserved=%d slot=%zx result=%zx\n",
                 mode, emptyBefore, mutator->GetGCData().invisible_root() == nullptr, windowResult, ordinary,
                 window.windowSlot.load(), reinterpret_cast<uintptr_t>(array));
    std::fprintf(stderr, "SEGMENTED_RESULT_TARGET mode=%zu size=%zu length=%d published=%d mismatches=%zu before=%llu after=%llu window=%llu gc=%d header=%d expected=0x%zx uninterrupted=%d\n",
                 mode, array->GetContentSize(), lengthValid, published, mismatches,
                 (unsigned long long)before, (unsigned long long)after, (unsigned long long)inWindow,
                 gc, header, expected, uninterrupted);
    if (!primitive && (young || full) && gc && mismatches == 0) {
        // All slots have 11 after the observed GC; the first-pass prefix was
        // therefore rewritten by the product's second pass.
        std::fprintf(stderr, "SEGMENTED_PASSES=2\n");
    }
    window.finish();
    mutator->SetManagedContext(true);
    return reinterpret_cast<void*>((mismatches == 0 && published && lengthValid && gc && header && uninterrupted && emptyBefore && windowResult && ordinary) ? 0 : 2);
}

void* RunLargePageIdentityCase(void*)
{
    MArray* array = MCC_NewObjArray(GetReferenceArrayTypeInfos().array, kLargeRefLength);
    ZPage* page = array == nullptr ? nullptr : Heap::page(to_zaddress_unsafe(reinterpret_cast<uintptr_t>(array)));
    const bool valid = page != nullptr && page->is_large() && page->age() == PageAge::eden;
    std::fprintf(stderr, "LARGE_PAGE_IDENTITY_TARGET eden_large=%d\n", valid);
    return reinterpret_cast<void*>(valid ? 0 : 1);
}

// ZGC zGeneration.cpp:216-258: empty pages leave the page table before
// not-selected live pages are aged. Only the export root keeps the second
// large page alive; native local values are not managed roots.
void* RunYoungSelectionLifetimeCase(void*)
{
    auto& heap = Heap::GetHeap();
    MArray* dead = MCC_NewObjArray(GetReferenceArrayTypeInfos().array, kLargeRefLength);
    MArray* live = MCC_NewObjArray(GetReferenceArrayTypeInfos().array, kLargeRefLength);
    if (dead == nullptr || live == nullptr) {
        return reinterpret_cast<void*>(10);
    }
    const uintptr_t deadAddress = reinterpret_cast<uintptr_t>(dead);
    const uintptr_t liveAddress = reinterpret_cast<uintptr_t>(live);
    ZPage* const deadPage = Heap::page(to_zaddress_unsafe(deadAddress));
    ZPage* const livePage = Heap::page(to_zaddress_unsafe(liveAddress));
    const bool distinctYoungPages = deadPage != livePage && deadPage->IsYoungRegion() &&
        livePage->IsYoungRegion() && deadPage->is_large() && livePage->is_large();
    const PageAge beforeAge = livePage->age();
    const U64 root = heap.cross_vm().export_roots().RegisterExportRoot(live);
    Mutator::GetMutator()->SetManagedContext(false);
    heap.RequestGC(GC_REASON_YOUNG);
    // Read through the page table, never through either saved descriptor.
    const bool emptyReleased = Heap::page(to_zaddress_unsafe(deadAddress)) == nullptr;
    BaseObject* const survivor = heap.cross_vm().export_roots().GetExportRoot(root);
    ZPage* const current = survivor == nullptr ? nullptr : Heap::page(to_zaddress_unsafe(reinterpret_cast<uintptr_t>(survivor)));
    const bool liveProcessed = current != nullptr && current->age() != beforeAge &&
        reinterpret_cast<uintptr_t>(survivor) == liveAddress;
    std::fprintf(stderr,
        "YOUNG_SELECTION_LIFETIME_TARGET distinct_young_pages=%d empty_released=%d live_processed=%d\n",
        distinctYoungPages, emptyReleased, liveProcessed);
    heap.cross_vm().export_roots().RemoveExportRoot(root);
    Mutator::GetMutator()->SetManagedContext(true);
    return reinterpret_cast<void*>((distinctYoungPages && emptyReleased && liveProcessed) ? 0 : 1);
}

// ZGC zGeneration.cpp:180-194 and zRelocate.cpp:1384-1387. A large page
// stays out of the relocation set; its raw null fields must survive promotion
// as colored nulls. Read the product result before any mutator load barrier.
void* RunFlipPromotionCase(void* argument)
{
    const uintptr_t mode = reinterpret_cast<uintptr_t>(argument);
    const bool promote = mode != 1;
    const bool relocate = mode == 2;
    auto& heap = Heap::GetHeap();
    MArray* array = MCC_NewObjArray(GetReferenceArrayTypeInfos().array, relocate ? 16 : kLargeRefLength);
    if (array == nullptr) {
        return reinterpret_cast<void*>(10);
    }
    const uintptr_t address = reinterpret_cast<uintptr_t>(array);
    const U64 root = heap.cross_vm().export_roots().RegisterExportRoot(array);
    auto* fields = reinterpret_cast<RefField<>*>(array->ConvertToCArray());
    const zpointer before = fields[0].GetFieldValue();
    // A non-null field is already colored by marking, independently of the
    // promotion barrier. It is the positive control in the debugger test.
    auto& selfField = array->GetRefField(reinterpret_cast<MAddress>(fields + 1) - address);
    HeapAccess<>::oop_store(&(selfField), array);
    std::vector<U64> extraRoots;
    if (relocate) {
        // Sparsely live small pages provide a packing gain to the real
        // selector (ZGC zRelocationSetSelector.cpp:154-186).
        for (size_t page = 0; page < 3; ++page) {
            for (size_t i = 0; i < 40; ++i) {
                (void)MCC_NewArray8(GetByteArrayTypeInfos().array, 64 * 1024);
            }
            extraRoots.push_back(heap.cross_vm().export_roots().RegisterExportRoot(
                MCC_NewObjArray(GetReferenceArrayTypeInfos().array, 16)));
        }
    }
    Mutator::GetMutator()->SetManagedContext(false);
    heap.RequestGC(promote ? GC_REASON_USER : GC_REASON_YOUNG);
    array = static_cast<MArray*>(heap.cross_vm().export_roots().GetExportRoot(root));
    fields = reinterpret_cast<RefField<>*>(array->ConvertToCArray());
    const zpointer after = fields[0].GetFieldValue();
    const bool sameAddress = reinterpret_cast<uintptr_t>(array) == address;
    const bool old = !Heap::page(to_zaddress_unsafe(reinterpret_cast<uintptr_t>(array)))->IsYoungRegion();
    // The full major cycle has since flipped old relocate colors (ZGC
    // zAddress.cpp:149-152). The strict store-good assertion belongs before
    // relocate start and is made by test_flip_promotion_gdb.py.
    const bool target = promote ? (raw(after) != 0 && is_null_any(after)) : raw(after) == raw(before);
    std::fprintf(stderr,
        "FLIP_PROMOTION_TARGET promote=%d same_address=%d old=%d before=%zx after=%zx store_good=%d target=%d\n",
        promote, sameAddress, old, raw(before), raw(after), ZPointer::is_store_good(after), target);
    bool remembered = true;
    if (mode == 3) {
        MArray* young = MCC_NewArray8(GetByteArrayTypeInfos().array, 16);
        auto& field = array->GetRefField(reinterpret_cast<MAddress>(fields) - reinterpret_cast<MAddress>(array));
        HeapAccess<>::oop_store(&(field), young);
        // Same recorded-field invariant consumed by zVerify.cpp:221-228:
        // an old-to-young store is either in the page remset or pending buffer.
        remembered = Heap::page(to_zaddress_unsafe(reinterpret_cast<MAddress>(array)))->is_remembered(
            reinterpret_cast<volatile zpointer*>(&field)) ||
            StoreBarrierBuffer::is_in(field.AsZPointer());
        std::fprintf(stderr, "PROMOTION_REMEMBERED_STORE_TARGET remembered=%d value=%zx\n",
                     remembered, raw(field.GetFieldValue()));
    }
    for (U64 extraRoot : extraRoots) {
        heap.cross_vm().export_roots().RemoveExportRoot(extraRoot);
    }
    heap.cross_vm().export_roots().RemoveExportRoot(root);
    Mutator::GetMutator()->SetManagedContext(true);
    return reinterpret_cast<void*>(((relocate || sameAddress) && old == promote && target && remembered) ? 0 : 1);
}

// ZGC zGeneration.cpp:1058-1063 and zStat.cpp:1789-1798:
// an old collection publishes selector liveness before relocation starts.
void* RunOldRelocationStatisticsCase(void*)
{
    auto& heap = Heap::GetHeap();
    auto* mutator = Mutator::GetMutator();
    MArray* survivor = MCC_NewObjArray(GetReferenceArrayTypeInfos().array, kLargeRefLength);
    if (survivor == nullptr) {
        return reinterpret_cast<void*>(10);
    }
    const size_t minimumLive = survivor->GetContentSize();
    const U64 root = heap.cross_vm().export_roots().RegisterExportRoot(survivor);
    mutator->SetManagedContext(false);
    heap.RequestGC(GC_REASON_USER);
    auto* current = heap.cross_vm().export_roots().GetExportRoot(root);
    const bool retainedOld = current != nullptr &&
        !Heap::page(to_zaddress_unsafe(reinterpret_cast<uintptr_t>(current)))->IsYoungRegion();
    const auto input = ZGeneration::old()->StatHeap()->Stats();
    const size_t live = input.liveAtMarkEnd;
    // Report both independently: a setup check must not hide the live assertion.
    const bool liveAccount = live >= minimumLive;
    std::fprintf(stderr,
        "OLD_RELOCATION_STATS_TARGET retained_old=%d live=%zu minimum_live=%zu live_account=%d\n",
        retainedOld, live, minimumLive, liveAccount);
    heap.cross_vm().export_roots().RemoveExportRoot(root);
    mutator->SetManagedContext(true);
    return reinterpret_cast<void*>((retainedOld && liveAccount) ? 0 : 1);
}

void* RunOrdinaryBirthCase(void*)
{
    auto& heap = Heap::GetHeap();
    auto* mutator = Mutator::GetMutator();
    TypeInfo* type = GetReferenceArrayTypeInfos().component;
    const size_t size = AlignUp(type->GetInstanceSize() + TYPEINFO_PTR_SIZE, size_t{8});
    MObject* dead = MObject::NewPinnedObject(type, size);
    MObject* survivor = MObject::NewPinnedObject(type, size);
    ZPage* oldPage = Heap::page(to_zaddress_unsafe(reinterpret_cast<uintptr_t>(dead)));
    const bool shared = Heap::page(to_zaddress_unsafe(reinterpret_cast<uintptr_t>(survivor))) == oldPage;
    const U64 root = heap.cross_vm().export_roots().RegisterExportRoot(survivor);
    mutator->SetManagedContext(false);
    heap.RequestGC(GC_REASON_USER);
    mutator->SetManagedContext(true);
    MObject* fresh = MObject::NewPinnedObject(type, size);
    ZPage* page = Heap::page(to_zaddress_unsafe(reinterpret_cast<uintptr_t>(fresh)));
    // ZGC zGeneration.cpp:205-259 permits relocation; reload the live object
    // through its root before checking that fresh eden allocation is separate.
    BaseObject* currentSurvivor = heap.cross_vm().export_roots().GetExportRoot(root);
    const bool fromNewPage = currentSurvivor != nullptr &&
        page != Heap::page(to_zaddress_unsafe(reinterpret_cast<uintptr_t>(currentSurvivor)));
    const bool noExplicitMark = !page->is_marked();
    const bool allocating = page->IsAllocating();
    const bool retained = currentSurvivor != nullptr && currentSurvivor->GetTypeInfo() == type &&
        currentSurvivor->GetSize() == size;
    std::fprintf(stderr, "P1_ORDINARY_ASSERT_EXECUTED shared=%d new_page=%d allocating=%d no_bitmap=%d retained=%d\n",
                 shared, fromNewPage, allocating, noExplicitMark, retained);
    heap.cross_vm().export_roots().RemoveExportRoot(root);
    return reinterpret_cast<void*>((shared && fromNewPage && allocating && noExplicitMark && retained) ? 0 : 1);
}

void* RunVisibleArrayGraph(void*)
{
    Mutator::GetMutator()->SetManagedContext(false);
    MArray* array = MCC_NewObjArray(GetReferenceArrayTypeInfos().array, kLargeRefLength);
    NativeSlot root(zpointer::null);
    NativeAccess<>::oop_store(&(root), array);
    NativeSlot* roots[] = { &root };
    LoaderManager::GetInstance()->RegisterStaticRoots(reinterpret_cast<Uptr>(roots), 1);
    std::vector<size_t> visits(array->GetLength(), 0);
    size_t invalid = 0;
    size_t objects = 0;
    const MAddress first = reinterpret_cast<MAddress>(array->ConvertToCArray());
    {
        ScopedEnterSaferegion saferegion(false);
        ScopedStopTheWorld stw("segmented-array range graph", false);
        HeapIterator(false).Iterate([&](BaseObject* object) { objects += object == array; },
            [&](BaseObject* base, const void* slot, uintptr_t) {
                if (base != array) { return; }
                const MAddress field = reinterpret_cast<MAddress>(slot);
                if (field < first || (field - first) % sizeof(RefField<>) != 0 ||
                    (field - first) / sizeof(RefField<>) >= visits.size()) {
                    ++invalid;
                } else {
                    ++visits[(field - first) / sizeof(RefField<>)];
                }
            });
    }
    LoaderManager::GetInstance()->UnregisterStaticRoots(reinterpret_cast<Uptr>(roots), 1);
    for (size_t count : visits) { invalid += count != 1; }
    const bool complete = objects == 1 && invalid == 0;
    std::fprintf(stderr, "SEGMENTED_GRAPH_RANGE_ASSERT objects=%zu fields=%zu invalid=%zu pass=%d\n",
                 objects, visits.size(), invalid, complete);
    Mutator::GetMutator()->SetManagedContext(true);
    return reinterpret_cast<void*>(complete ? 0 : 1);
}

#if defined(MRT_TESTABLE_INTERNALS)
// Phase-unit fixture: stop after the real concurrent mark result, before
// relocation can replace pages. ZGC zGeneration.cpp:538-553,665-669.
// DriverLocker excludes automatic collections while the phase is inspected.
class YoungMarkPhase {
    std::optional<DriverLocker> locker;
    std::optional<YoungTypeSetter> type;
public:
    YoungMarkPhase()
    {
        // This native task is itself a mutator. Publish its safe state before
        // requesting the product pause, as the real GC-thread caller does.
        ScopedEnterSaferegion safe(false);
        locker.emplace();
        auto& young = Heap::GetHeap().young();
        type.emplace(young, ZYoungType::minor);
        young.pause_mark_start();
        young.concurrent_mark();
    }
    ~YoungMarkPhase()
    {
        auto& young = Heap::GetHeap().young();
        young.Workers()->set_inactive();
    }
};

// The only paths to the two targets are fields of a real allocated object.
// Read the product young-mark livemap before relocation; no test callback is
// installed in the iterator and no intermediate mark result is supplied.
void* RunConcreteFieldYoungMark(void*)
{
    alignas(TypeInfo) static unsigned char storage[sizeof(TypeInfo)]{};
    TypeInfo* type = reinterpret_cast<TypeInfo*>(storage);
    type->SetType(TypeKind::TYPE_KIND_CLASS);
    type->SetInstanceSize(3 * sizeof(void*));
    type->SetFlagHasRefField();
    GCTib tib{};
    tib.tag = SIGN_BIT | 5;
    type->SetGCTib(tib);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(reinterpret_cast<uintptr_t>(storage), sizeof(storage));
    MObject* holder = MObject::NewPinnedObject(type, TYPEINFO_PTR_SIZE + 3 * sizeof(void*));
    MArray* targets[] = {
        MCC_NewArray8(GetByteArrayTypeInfos().array, 16),
        MCC_NewArray8(GetByteArrayTypeInfos().array, 16)
    };
    for (size_t i = 0; i < 2; ++i) {
        auto& field = holder->GetRefField(TYPEINFO_PTR_SIZE + 2 * i * sizeof(void*));
        HeapAccess<>::oop_store(&(field), targets[i]);
    }
    auto& heap = Heap::GetHeap();
    const U64 root = heap.cross_vm().export_roots().RegisterExportRoot(holder);
    Mutator::GetMutator()->SetManagedContext(false);
    unsigned liveMask = 0;
    bool holderLive = false;
    {
        YoungMarkPhase phase;
        holderLive = Heap::page(to_zaddress_unsafe(reinterpret_cast<uintptr_t>(holder)))->is_object_strongly_live(from_object(holder));
        for (size_t i = 0; i < 2; ++i) {
            if (Heap::page(to_zaddress_unsafe(reinterpret_cast<uintptr_t>(targets[i])))->is_object_strongly_live(from_object(targets[i]))) {
                liveMask |= 1u << i;
            }
        }
        std::fprintf(stderr, "FIELD_ITERATOR_YOUNG_RESULT holder_live=%d live_mask=%u expected=3\n",
                     holderLive, liveMask);
    }
    heap.cross_vm().export_roots().RemoveExportRoot(root);
    Mutator::GetMutator()->SetManagedContext(true);
    return reinterpret_cast<void*>(holderLive && liveMask == 3 ? 0 : 1);
}

void* RunLargeYoungClosureCase(void*)
{
    // Construct the sole strong path before requesting GC. No unregistered
    // C++ reference is used to publish a target after marking has begun.
    MArray* holder = MCC_NewObjArray(GetReferenceArrayTypeInfos().array, kLargeRefLength);
    MArray* target = MCC_NewArray8(GetByteArrayTypeInfos().array, 16);
    auto& field = HeapSlotAt<>(reinterpret_cast<uintptr_t>(holder->ConvertToCArray()));
    HeapAccess<>::oop_store(&(field), target);
    const bool holderYoung = Heap::page(to_zaddress_unsafe(reinterpret_cast<uintptr_t>(holder)))->IsYoungRegion();
    const U64 holderRoot = Heap::GetHeap().cross_vm().export_roots().RegisterExportRoot(holder);
    Mutator* mutator = Mutator::GetMutator();
    mutator->SetManagedContext(false);
    bool live;
    bool followed;
    {
        YoungMarkPhase phase;
        live = Heap::page(to_zaddress_unsafe(reinterpret_cast<uintptr_t>(target)))->is_object_strongly_live(from_object(target));
        followed = live && to_object(field.GetTargetObject()) == target;
        std::fprintf(stderr, "LARGE_YOUNG_TARGET_LIVE_ASSERT_EXECUTED holder_young=%d live=%d followed=%d\n",
                     holderYoung, live, followed);
    }
    Heap::GetHeap().cross_vm().export_roots().RemoveExportRoot(holderRoot);
    mutator->SetManagedContext(true);
    return reinterpret_cast<void*>((holderYoung && live && followed) ? 0 : 1);
}
#endif

#if defined(MRT_TESTABLE_INTERNALS)
void* RunMarkAllocationCase(void* rawExisting)
{
    const bool existing = reinterpret_cast<uintptr_t>(rawExisting) != 0;
    // ZPage::is_object_strongly_live (zPage.inline.hpp:258-260): the page
    // predicate over the product-owned livemap.
    auto productLive = [](ZPage* page, const BaseObject* object) {
        return page->is_object_strongly_live(from_object(object));
    };
    auto& heap = Heap::GetHeap();
    auto& collector = heap;
    Mutator* mutator = Mutator::GetMutator();
    MArray* beforeSmall = MCC_NewArray8(GetByteArrayTypeInfos().array, 16);
    const U64 beforeSmallRoot = heap.cross_vm().export_roots().RegisterExportRoot(beforeSmall);
    ZPage* beforeSmallPage = Heap::page(to_zaddress_unsafe(reinterpret_cast<uintptr_t>(beforeSmall)));
    MArray* target = existing ? MCC_NewArray8(GetByteArrayTypeInfos().array, 16) : nullptr;
    const U64 targetRoot = target != nullptr ? heap.cross_vm().export_roots().RegisterExportRoot(target) : 0;
    mutator->SetManagedContext(false);
    auto markPhase = std::make_unique<YoungMarkPhase>();
    MArray* afterSmall = MCC_NewArray8(GetByteArrayTypeInfos().array, 16);
    ZPage* afterSmallPage = Heap::page(to_zaddress_unsafe(reinterpret_cast<uintptr_t>(afterSmall)));
    const bool retiredTLAB = afterSmallPage != beforeSmallPage && afterSmallPage->IsAllocating();
    std::fprintf(stderr, "P1_TLAB_RETIRE_ASSERT_EXECUTED different=%d birth=%llu owner=%llu\n",
                 afterSmallPage != beforeSmallPage,
                 static_cast<unsigned long long>(afterSmallPage->BirthSequence()),
                 static_cast<unsigned long long>(afterSmallPage->generation()->seqnum()));
    MArray* holder = MCC_NewObjArray(GetReferenceArrayTypeInfos().array, kLargeRefLength);
    if (!existing) target = MCC_NewArray8(GetByteArrayTypeInfos().array, 16);
    const U64 holderRoot = heap.cross_vm().export_roots().RegisterExportRoot(holder);
    auto& field = HeapSlotAt<>(reinterpret_cast<uintptr_t>(holder->ConvertToCArray()));
    HeapAccess<>::oop_store(&(field), target);
    ZPage* page = Heap::page(to_zaddress_unsafe(reinterpret_cast<uintptr_t>(holder)));
    ZPage* targetPage = Heap::page(to_zaddress_unsafe(reinterpret_cast<uintptr_t>(target)));
    const bool implicit = page->IsAllocating();
    const bool live = productLive(page, holder);
    const bool targetLive = productLive(targetPage, target);
    const bool excluded = page->IsAllocating() && !page->IsKnownYoungEmpty();
    // Registration is tested on finalizable instances at constructor return
    // (#1394). A reference array is not a valid Finalizer.register input.
    const auto during = Heap::GetHeap().young().seqnum();
    const auto phase = Heap::GetHeap().young().phase();
    std::fprintf(stderr, "MARK_ALLOC_TARGET_ASSERT_EXECUTED existing=%d phase=%u young=%d large=%d "
                 "implicit=%d live=%d target_live=%d excluded=%d\n",                   existing, static_cast<unsigned>(phase),
                 page->IsYoungRegion(), page->IsLargeRegion(), implicit, live, targetLive, excluded);
    heap.cross_vm().export_roots().RemoveExportRoot(beforeSmallRoot);
    if (existing) heap.cross_vm().export_roots().RemoveExportRoot(targetRoot);
    mutator->SetManagedContext(false);
    markPhase.reset();
    // The next real driver cycle resamples allocation watermarks and relocates.
    Heap::GetHeap().RequestGC(GC_REASON_YOUNG);
    bool completedValue = false;
    bool resampled = false;
    bool completedTargetLive = false;
    uint64_t after = 0;
    {
        // Exclude new young cycles with DriverLocker, then snapshot holder and
        // completedTarget on VMThread at a safepoint so:
        // 1) z_verify_safepoints_are_blocked() (zVerify.cpp:37-43) holds in Debug,
        // 2) neither young nor old concurrent relocation can race with inspection.
        ScopedEnterSaferegion safe(false);
        DriverLocker locker;
        class InspectMarkAllocationOp final : public VMOperation {
        public:
            InspectMarkAllocationOp(Heap& heapRef, U64 rootId,
                                    const decltype(productLive)& liveFn,
                                    bool& valueOut, bool& resampledOut,
                                    bool& targetLiveOut, uint64_t& afterOut)
                : heap_(heapRef), holderRoot_(rootId), productLive_(liveFn),
                  completedValue_(valueOut), resampled_(resampledOut),
                  completedTargetLive_(targetLiveOut), after_(afterOut) {}
            const char* name() const override { return "InspectMarkAllocationOp"; }
            bool evaluate_at_safepoint() const override { return true; }
            void doit() override
            {
                MArray* const currentHolder =
                    static_cast<MArray*>(heap_.cross_vm().export_roots().GetExportRoot(holderRoot_));
                ZPage* const currentPage = Heap::page(to_zaddress_unsafe(reinterpret_cast<uintptr_t>(currentHolder)));
                auto& completedField = HeapSlotAt<>(reinterpret_cast<uintptr_t>(currentHolder->ConvertToCArray()));
                BaseObject* const completedTarget = HeapAccess<>::oop_load(&(completedField));
                // The request includes relocation. Check the actual field result here;
                // the mark-end predicate was observed before relocation at the success exit.
                completedValue_ = completedTarget != nullptr &&
                    static_cast<MArray*>(completedTarget)->GetLength() == 16;
                std::fprintf(stderr, "MARK_ALLOC_COMPLETED_VALUE_ASSERT_EXECUTED length_valid=%d\n", completedValue_);
                // zRelocate.cpp:868-874 resets a survivor target or clones a promoted
                // page. A newly initialized target may still be allocating in its domain.
                resampled_ = currentPage->age() != PageAge::eden &&
                             currentPage->BirthSequence() <= currentPage->generation()->seqnum();
                after_ = Heap::GetHeap().young().seqnum();
                ZPage* const completedTargetPage =
                    completedTarget != nullptr ? Heap::page(to_zaddress_unsafe(reinterpret_cast<uintptr_t>(completedTarget))) : nullptr;
                completedTargetLive_ = completedTargetPage != nullptr &&
                    productLive_(completedTargetPage, completedTarget);
            }
        private:
            Heap& heap_;
            U64 holderRoot_;
            const decltype(productLive)& productLive_;
            bool& completedValue_;
            bool& resampled_;
            bool& completedTargetLive_;
            uint64_t& after_;
        } inspectOp(heap, holderRoot, productLive, completedValue, resampled, completedTargetLive, after);
        VMThread::execute(&inspectOp);
    }
    const bool nextCycle = after > during;
    std::fprintf(stderr, "MARK_ALLOC_NEXT_CYCLE_ASSERT_EXECUTED before=%llu after=%llu resampled=%d\n",
                 static_cast<unsigned long long>(during),
                 static_cast<unsigned long long>(after), resampled);
    heap.cross_vm().export_roots().RemoveExportRoot(holderRoot);
    mutator->SetManagedContext(true);
    const uintptr_t status = (retiredTLAB ? 0 : 1024) | (implicit ? 0 : 1) | (live ? 0 : 2) |
        (targetLive ? 0 : 4) | (excluded ? 0 : 8) | (nextCycle ? 0 : 16) |
        (resampled ? 0 : 32) |
        (completedTargetLive ? 0 : 128) |
        (completedValue ? 0 : 256) |
        ((phase == ZGenerationPhase::Mark) ? 0 : 64);
    std::fprintf(stderr, "MARK_ALLOC_ASSERT_RESULT status=%zu "
                 "bits=implicit:1,live:2,target_live:4,excluded:8,next_cycle:16,resampled:32,window:64,mark_end_live:128,completed_value:256\n", status);
    return reinterpret_cast<void*>(status);
}
#endif


// Exercise the actual scheduler argument copy and its registered root visitor.
void* RunNativeTaskRootCase(void*)
{
    Mutator::GetMutator()->SetManagedContext(false);
    // os.cpp:371-380 adds a real signal dispatcher task. Root classification
    // is an invariant of every live task, not an absolute task-count test.
    struct TaskRoots {
        RootSlot* object;
        uintptr_t native;
        size_t visits;
    };
    std::vector<TaskRoots> observed;
    CJ_ScheduleAllCJThreadVisit([](void* argument, void* context) {
        auto& result = *static_cast<std::vector<TaskRoots>*>(context);
        auto& data = *static_cast<LWTData*>(argument);
        if (data.fn != nullptr) {
            result.push_back({&RootSlotAt(&data.obj), reinterpret_cast<uintptr_t>(data.fn), 0});
        }
    }, &observed);
    size_t nativeRoots = 0;
    RootVisitor visitor = [&](RootSlot& root) {
        for (auto& task : observed) {
            task.visits += &root == task.object;
            nativeRoots += raw(root.LoadPlain()) == task.native;
        }
    };
    Runtime::Current().GetConcurrencyModel().VisitGCRoots(&visitor);
    bool rootsValid = !observed.empty() && nativeRoots == 0;
    size_t visits = 0;
    for (const auto& task : observed) {
        rootsValid = rootsValid && task.visits == 1;
        visits += task.visits;
        std::fprintf(stderr, "NATIVE_TASK_SLOT_TARGET slot=%p obj_visits=%zu expected=1\n",
                     static_cast<void*>(task.object), task.visits);
    }
    std::fprintf(stderr, "NATIVE_TASK_ROOT_TARGET tasks=%zu obj_visits=%zu native_roots=%zu pass=%d\n",
                 observed.size(), visits, nativeRoots, rootsValid);
    if (!rootsValid) {
        Mutator::GetMutator()->SetManagedContext(true);
        return reinterpret_cast<void*>(41);
    }
    // Positive managed-object control through the production heap iterator.
    MArray* array = MCC_NewObjArray(GetReferenceArrayTypeInfos().array, 1);
    NativeSlot root(zpointer::null);
    NativeAccess<>::oop_store(&(root), array);
    NativeSlot* roots[] = { &root };
    LoaderManager::GetInstance()->RegisterStaticRoots(reinterpret_cast<Uptr>(roots), 1);
    size_t objects = 0;
    {
        ScopedEnterSaferegion saferegion(false);
        ScopedStopTheWorld stw("native task heap iteration", false);
        HeapIterator(false).Iterate([&](BaseObject* object) { objects += object == array; });
    }
    Heap::GetHeap().RequestGC(GC_REASON_USER);
    LoaderManager::GetInstance()->UnregisterStaticRoots(reinterpret_cast<Uptr>(roots), 1);
    std::fprintf(stderr, "NATIVE_TASK_HEAP_TARGET managed_visits=%zu gc_returned=1\n", objects);
    Mutator::GetMutator()->SetManagedContext(true);
    return reinterpret_cast<void*>(objects == 1 ? 0 : 42);
}

// The allocating setter returns before the collection. Its uncolored source
// is consumed by the product struct-copy ABI, including the real pre-store.
// Native C++ frames are outside the managed root set; only holder/control are
// explicitly registered below. A dead sibling tests that native addresses do
// not accidentally keep these large pages alive.
__attribute__((noinline)) uintptr_t PublishBufferedStructEntry(MArray* holder, size_t targetLength)
{
    BufferedStructEntry entry{37, MCC_NewArray8(GetByteArrayTypeInfos().array, targetLength), 91};
    const uintptr_t address = reinterpret_cast<uintptr_t>(entry.value);
    MCC_WriteStructField(holder, reinterpret_cast<MAddress>(holder->ConvertToCArray()), sizeof(entry),
                         reinterpret_cast<MAddress>(&entry), sizeof(entry),
                         GetBufferedStructEntryArrayInfos().component->GetGCTib());
    return address;
}

void* RunBufferedStructArrayFlipCase(void*)
{
    auto& heap = Heap::GetHeap();
    Mutator* const mutator = Mutator::GetMutator();
    mutator->SetManagedContext(false);
    constexpr MIndex length = 1024 * 1024;
    constexpr size_t targetLength = 8 * 1024 * 1024;
    MArray* holder = MCC_NewArray(GetBufferedStructEntryArrayInfos().array, length);
    const U64 holderRoot = heap.cross_vm().export_roots().RegisterExportRoot(holder);
    heap.RequestGC(GC_REASON_USER);
    // Hold the normal driver lock across setup, the one product collect, and
    // all observations, so an automatic cycle cannot erase the flip evidence.
    std::optional<DriverLocker> driverLock;
    {
        ScopedEnterSaferegion safe(false);
        driverLock.emplace();
    }
    holder = static_cast<MArray*>(heap.cross_vm().export_roots().GetExportRoot(holderRoot));
    auto* const p = reinterpret_cast<volatile zpointer*>(holder->ConvertToCArray() +
                                                        offsetof(BufferedStructEntry, value));
    auto& field = *reinterpret_cast<RefField<>*>(const_cast<zpointer*>(p));
    const zpointer previous = field.GetFieldValue();
    const bool oldHolder = !Heap::page(to_zaddress_unsafe(reinterpret_cast<uintptr_t>(holder)))->IsYoungRegion();
    size_t refFields = 0;
    bool logicalSlot = false;
    holder->ForEachRefFieldInRange([&](RefField<>& slot) {
        ++refFields;
        logicalSlot = logicalSlot || reinterpret_cast<volatile zpointer*>(&slot) == p;
    }, reinterpret_cast<MAddress>(holder->ConvertToCArray()),
       reinterpret_cast<MAddress>(holder->ConvertToCArray()) + sizeof(BufferedStructEntry));

    U64 controlRoot;
    uintptr_t deadAddress;
    uintptr_t targetAddress;
    {
        // Exclude unrelated automatic driver cycles during this finite setup.
        // Allocation is bounded to three dedicated large pages, below capacity.
        MArray* control = MCC_NewArray8(GetByteArrayTypeInfos().array, targetLength);
        controlRoot = heap.cross_vm().export_roots().RegisterExportRoot(control);
        deadAddress = reinterpret_cast<uintptr_t>(MCC_NewArray8(GetByteArrayTypeInfos().array, targetLength));
        targetAddress = PublishBufferedStructEntry(holder, targetLength);
    }
    StoreBarrierBuffer& buffer = *mutator->GetGCData().storeBarrierBuffer;
    const size_t pending = buffer.Pending();
    const bool paired = pending == 1 && buffer.buffer[buffer.Current()].p == p &&
                        raw(buffer.buffer[buffer.Current()].prev) == raw(previous);
    ZPage* const targetBefore = Heap::page(to_zaddress_unsafe(targetAddress));
    const bool youngTarget = targetBefore != nullptr && targetBefore->IsYoungRegion() && targetBefore->is_large();
    const bool previousUnrecorded = !heap.young().is_remembered(p);
    const uintptr_t beforeColor = buffer.lastProcessedColor;
    const uint64_t beforeSequence = heap.young().seqnum();
    const bool published = raw(ZPointer::uncolor(field.GetFieldValue())) == targetAddress &&
                           ZPointer::is_store_good(field.GetFieldValue());
    const bool layout = holder->GetElementSize() == sizeof(BufferedStructEntry) &&
                        holder->GetLength() == length && logicalSlot && refFields == 1;
    const bool ready = layout && oldHolder && youngTarget && paired && previousUnrecorded && published &&
        is_null_any(previous) && !mutator->IsManagedContext() &&
        mutator->GetGCData().invisible_root() == nullptr &&
        (beforeColor & ZPointerMarkedYoungMask) == ZPointerMarkedYoung;
    if (!ready) {
        heap.cross_vm().export_roots().RemoveExportRoot(controlRoot);
        heap.cross_vm().export_roots().RemoveExportRoot(holderRoot);
        mutator->SetManagedContext(true);
        return reinterpret_cast<void*>(20); // Fixture premise, never a product red.
    }

    // ZGC zGeneration.cpp:538-576: the real collect entry owns the flip,
    // root processing, mark completion, selector, and age transition.
    {
        ScopedEnterSaferegion safe(false);
        heap.young().collect(ZYoungType::minor);
    }
    ZPage* const targetAfter = Heap::page(to_zaddress_unsafe(targetAddress));
    const bool survived = targetAfter != nullptr;
    const bool implicit = survived && targetAfter->IsAllocating();
    const bool marked = survived && targetAfter->is_marked();
    const bool stronglyLive = survived && targetAfter->is_object_strongly_live(to_zaddress(targetAddress));
    const bool remembered = heap.young().is_remembered(p);
    const bool flipped = heap.young().seqnum() == beforeSequence + 1 &&
                        (beforeColor & ZPointerMarkedYoungMask) != ZPointerMarkedYoung;
    const bool consumed = buffer.IsEmpty();
    BaseObject* const control = heap.cross_vm().export_roots().GetExportRoot(controlRoot);
    const bool controlLive = control != nullptr && Heap::page(to_zaddress_unsafe(reinterpret_cast<uintptr_t>(control))) != nullptr &&
                            static_cast<MArray*>(control)->GetLength() == targetLength;
    const bool deadReleased = Heap::page(to_zaddress_unsafe(deadAddress)) == nullptr;
    const auto* const primitive = reinterpret_cast<const BufferedStructEntry*>(holder->ConvertToCArray());
    const bool primitiveIntact = primitive->key == 37 && primitive->stamp == 91;
    const bool targetInvariant = survived && (marked || implicit) && stronglyLive && remembered && flipped && consumed;
    const bool controlInvariant = controlLive && deadReleased && primitiveIntact;
    heap.cross_vm().export_roots().RemoveExportRoot(controlRoot);
    heap.cross_vm().export_roots().RemoveExportRoot(holderRoot);
    mutator->SetManagedContext(true);
    return reinterpret_cast<void*>(!flipped ? 20 : !controlInvariant ? 2 : targetInvariant ? 0 : 1);
}

int RunRuntimeCase(CJTaskFunc task, uintptr_t argument, U32 processorCount = 1,
                   bool runtimeThread = false)
{
#if defined(__linux__)
    const pid_t child = fork();
    if (child == 0) {
        (void)setenv("cjDynamicSoftMaxHeapSize", "0", 1);
        (void)setenv("cjProcessorNum", processorCount == 1 ? "1" : "2", 1);
        if (task == RunOldRelocationStatisticsCase) {
            (void)setenv("cjSoftMaxHeapSize", "128MB", 1);
        }
        RuntimeParam param {};
        param.heapParam.heapSize = 512 * 1024;
        param.coParam.processorNum = processorCount;
        if (InitCJRuntime(&param) != E_OK) {
            _exit(100);
        }
        if (runtimeThread) {
            // Use the real native runtime-thread registration for graph tests.
            auto& manager = MutatorManager::Instance();
            manager.CreateRuntimeMutator(ThreadType::GC_THREAD);
            void* result = task(reinterpret_cast<void*>(argument));
            manager.DestroyRuntimeMutator(ThreadType::GC_THREAD);
            const uintptr_t status = reinterpret_cast<uintptr_t>(result);
            if (FiniCJRuntime() != E_OK) { _exit(103); }
            _exit(status > 99 ? 99 : static_cast<int>(status));
        }
        CJThreadHandle handle = RunCJTask(task, reinterpret_cast<void*>(argument));
        if (handle == nullptr) {
            _exit(101);
        }
        void* result = nullptr;
        if (GetTaskRet(handle, &result) != E_OK) {
            _exit(102);
        }
        ReleaseHandle(handle);
        const uintptr_t status = reinterpret_cast<uintptr_t>(result);
        if (FiniCJRuntime() != E_OK) {
            _exit(103);
        }
        _exit(status > 99 ? 99 : static_cast<int>(status));
    }
    int status = 0;
    if (child < 0 || waitpid(child, &status, 0) != child || !WIFEXITED(status)) {
        return 120;
    }
    return WEXITSTATUS(status);
#else
    (void)task;
    (void)argument;
    (void)processorCount;
    (void)runtimeThread;
    return 0;
#endif
}
} // namespace


GC_RUNTIME_OTHER_VM_TEST(SegmentedArrayInit, SmallReferenceArrayKeepsFastPath)
{
    GC_EXPECT_EQ(RunRuntimeCase(RunArrayCase, 2), 0);
}
GC_RUNTIME_OTHER_VM_TEST(SegmentedArrayInit, SmallPrimitiveArrayKeepsFastPath)
{
    GC_EXPECT_EQ(RunRuntimeCase(RunArrayCase, 3), 0);
}
#if defined(__linux__)
GC_RUNTIME_OTHER_VM_TEST(SegmentedArrayInit, FreshAnonymousPrimitiveArrayFaultsOnDemand)
{
    GC_EXPECT_EQ(setenv("cjHeapBacking", "anon", 1), 0);
    GC_EXPECT_EQ(setenv("cjUseTransparentHugePages", "0", 1), 0);
    GC_EXPECT_EQ(RunRuntimeCase(CheckDemandPagedArray, 0), 0);
}
#endif
GC_RUNTIME_OTHER_VM_TEST(SegmentedArrayInit, DirtySmallPrimitiveArrayClearsAlignedExtent)
{
    GC_EXPECT_EQ(RunRuntimeCase(RunDirtySmallArrayCase, 0), 0);
}
GC_RUNTIME_OTHER_VM_TEST(SegmentedArrayInit, LargeReferenceArrayPublishesClearedPayload)
{
    GC_EXPECT_EQ(setenv("cjDynamicSoftMaxHeapSize", "0", 1), 0);
    GC_EXPECT_EQ(RunRuntimeCase(RunArrayCase, 0), 0);
}
GC_RUNTIME_OTHER_VM_TEST(SegmentedArrayInit, LargePrimitiveArrayUsesSegmentedClearing)
{
    GC_EXPECT_EQ(RunRuntimeCase(RunArrayCase, 1), 0);
}
GC_RUNTIME_OTHER_VM_TEST(SegmentedArrayInit, OddPrimitiveTailUsesSegmentedClearing)
{
    GC_EXPECT_EQ(RunRuntimeCase(RunArrayCase, 33), 0);
}
#if defined(MRT_PRODUCT_TESTABLE_INTERNALS)
GC_RUNTIME_OTHER_VM_TEST(SegmentedArrayInit, FlatStructReferencesRecoloredAcrossYoungGc)
{
    GC_EXPECT_EQ(setenv("cjDynamicSoftMaxHeapSize", "0", 1), 0);
    GC_EXPECT_EQ(RunRuntimeCase(RunArrayCase, 128 | 4), 0);
}
GC_RUNTIME_OTHER_VM_TEST(SegmentedArrayInit, FlatPairsPreserveBothColumnsAcrossYoungGc)
{
    GC_EXPECT_EQ(setenv("cjDynamicSoftMaxHeapSize", "0", 1), 0);
    // Check both reference placements and include a final partial segment.
    GC_EXPECT_EQ(RunRuntimeCase(RunArrayCase, 256 | 32 | 4), 0);
    GC_EXPECT_EQ(RunRuntimeCase(RunArrayCase, 512 | 256 | 32 | 4), 0);
}
GC_RUNTIME_OTHER_VM_TEST(SegmentedArrayInit, PlainStructArrayYieldsToYoungGc)
{
    GC_EXPECT_EQ(setenv("cjDynamicSoftMaxHeapSize", "0", 1), 0);
    GC_EXPECT_EQ(RunRuntimeCase(RunArrayCase, 64 | 4), 0);
}
GC_RUNTIME_OTHER_VM_TEST(SegmentedArrayInit, EpochFlipRestartsAndRewritesPublishedBlock)
{
    GC_EXPECT_EQ(setenv("cjDynamicSoftMaxHeapSize", "0", 1), 0);
    GC_EXPECT_EQ(RunRuntimeCase(RunArrayCase, 8), 0);
}
GC_RUNTIME_OTHER_VM_TEST(SegmentedArrayInit, EpochFlipRestartsAndRewritesPublishedBlockParallel)
{
    GC_EXPECT_EQ(setenv("cjDynamicSoftMaxHeapSize", "0", 1), 0);
    GC_EXPECT_EQ(RunRuntimeCase(RunArrayCase, 8, 2), 0);
}
GC_RUNTIME_OTHER_VM_TEST(SegmentedArrayInit, YoungGcRepairsIncompleteArrayRoot)
{
    GC_EXPECT_EQ(setenv("cjDynamicSoftMaxHeapSize", "0", 1), 0);
    GC_EXPECT_EQ(RunRuntimeCase(RunArrayCase, 4), 0);
}
GC_RUNTIME_OTHER_VM_TEST(SegmentedArrayInit, YoungGcRepairsIncompleteArrayRootParallel)
{
    GC_EXPECT_EQ(setenv("cjDynamicSoftMaxHeapSize", "0", 1), 0);
    GC_EXPECT_EQ(RunRuntimeCase(RunArrayCase, 4, 2), 0);
}
GC_RUNTIME_OTHER_VM_TEST(SegmentedArrayInit, TwoGcReferenceInitializationRestartsOnlyOnce)
{
    GC_EXPECT_EQ(setenv("cjDynamicSoftMaxHeapSize", "0", 1), 0);
    GC_EXPECT_EQ(RunRuntimeCase(RunArrayCase, 24), 0);
}
GC_RUNTIME_OTHER_VM_TEST(SegmentedArrayInit, TwoGcPrimitiveInitializationDoesNotRestart)
{
    GC_EXPECT_EQ(setenv("cjDynamicSoftMaxHeapSize", "0", 1), 0);
    GC_EXPECT_EQ(RunRuntimeCase(RunArrayCase, 25), 0);
}
GC_RUNTIME_OTHER_VM_TEST(SegmentedArrayInit, PrimitivePayloadSurvivesFullGcWindow)
{
    GC_EXPECT_EQ(setenv("cjDynamicSoftMaxHeapSize", "0", 1), 0);
    GC_EXPECT_EQ(RunRuntimeCase(RunArrayCase, 9), 0);
}
#endif
GC_RUNTIME_OTHER_VM_TEST(LargePageGeneration, AllocationPublishesYoungEden)
{
    GC_EXPECT_EQ(setenv("cjDynamicSoftMaxHeapSize", "0", 1), 0);
    GC_EXPECT_EQ(RunRuntimeCase(RunLargePageIdentityCase, 0), 0);
}
GC_RUNTIME_OTHER_VM_TEST(P1Mark, OrdinaryAllocationRetiresPageAcrossCollection)
{
    GC_EXPECT_EQ(RunRuntimeCase(RunOrdinaryBirthCase, 0), 0);
}
GC_RUNTIME_OTHER_VM_TEST(SegmentedArrayInit, VisibleArrayGraphUsesRangeChunks)
{
    GC_EXPECT_EQ(RunRuntimeCase(RunVisibleArrayGraph, 0, 1, true), 0);
}
#if defined(MRT_TESTABLE_INTERNALS)
GC_RUNTIME_OTHER_VM_TEST(FieldIteratorRuntime, YoungMarkFollowsBothObjectFields)
{
    GC_EXPECT_EQ(RunRuntimeCase(RunConcreteFieldYoungMark, 0), 0);
}
GC_RUNTIME_OTHER_VM_TEST(MarkAllocation, LargeHolderAndNewTargetAreImplicitlyLive)
{
    GC_EXPECT_EQ(RunRuntimeCase(RunMarkAllocationCase, 0), 0);
}
GC_RUNTIME_OTHER_VM_TEST(MarkAllocation, LargeHolderKeepsRootedExistingTargetLive)
{
    GC_EXPECT_EQ(RunRuntimeCase(RunMarkAllocationCase, 1), 0);
}
GC_RUNTIME_OTHER_VM_TEST(LargePageGeneration, ArrayRootKeepsYoungTargetLive)
{
    // Keep the large holder in the generation this manual mark is testing.
    GC_EXPECT_EQ(setenv("cjDynamicSoftMaxHeapSize", "0", 1), 0);
    GC_EXPECT_EQ(RunRuntimeCase(RunLargeYoungClosureCase, 0), 0);
}
#endif

GC_RUNTIME_OTHER_VM_TEST(OldRelocationStatistics, FullCollectionPublishesLiveInput)
{
    GC_EXPECT_EQ(RunRuntimeCase(RunOldRelocationStatisticsCase, 0, 1, true), 0);
}

GC_RUNTIME_OTHER_VM_TEST(NativeTaskRoots, RunCJTaskKeepsNativeContextOutOfRoots)

{
    // InitCJRuntime must construct the heap with this runtime's parameters.
    GC_EXPECT_TRUE(ZCollectedHeap::heap() == nullptr);
    GC_EXPECT_EQ(RunRuntimeCase(RunNativeTaskRootCase, 0), 0);
}

GC_RUNTIME_OTHER_VM_TEST(YoungSelectionLifetime, EmptyReleasedAndLivePageAged)
{
    GC_EXPECT_EQ(RunRuntimeCase(RunYoungSelectionLifetimeCase, 0, 1, true), 0);
}

GC_RUNTIME_OTHER_VM_TEST(FlipPromotion, NullFieldsStayColoredThroughCollection)
{
    GC_EXPECT_EQ(RunRuntimeCase(RunFlipPromotionCase, 0, 1, true), 0);
}
GC_RUNTIME_OTHER_VM_TEST(FlipPromotion, SurvivingYoungFieldsAreNotRewritten)
{
    GC_EXPECT_EQ(RunRuntimeCase(RunFlipPromotionCase, 1, 1, true), 0);
}

GC_RUNTIME_OTHER_VM_TEST(RelocatePromotion, NullFieldsStayColoredThroughCollection)
{
    GC_EXPECT_EQ(RunRuntimeCase(RunFlipPromotionCase, 2, 1, true), 0);
}

GC_RUNTIME_OTHER_VM_TEST(FlipPromotion, FirstYoungStoreIntoPromotedNullIsRemembered)
{
    GC_EXPECT_EQ(RunRuntimeCase(RunFlipPromotionCase, 3, 1, true), 0);
}

GC_RUNTIME_OTHER_VM_TEST(StoreBarrierBufferFlip, StructArraySoleEdgeSurvivesYoungCollection)
{
    GC_EXPECT_EQ(setenv("cjDynamicSoftMaxHeapSize", "0", 1), 0);
    const int result = RunRuntimeCase(RunBufferedStructArrayFlipCase, 0);
    GC_EXPECT_EQ(result, 0);
}
