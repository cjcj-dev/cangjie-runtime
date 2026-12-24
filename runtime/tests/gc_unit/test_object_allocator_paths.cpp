#include "Heap/z/zRootsIterator.hpp"
#include "gc_allocation_flags.hpp"
// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
#include <cstring>
#include <atomic>
#include <chrono>
#include <thread>
#include "Heap/z/zAbort.inline.hpp"
#include "Heap/z/zCollectedHeap.hpp"
#include "Heap/z/zDriver.hpp"
#include "Cangjie.h"
#include "Common/ScopedObjectAccess.h"
#include "gc_unittest.hpp"
#include "gc_capacity_objects.hpp"
#include "Heap/z/zHeap.hpp"
#include "Heap/z/zPage.hpp"
#include "Heap/z/zGlobals.hpp"
#include "TypeInfoManager.h"
#include "Mutator/Mutator.h"
#include "Mutator/MutatorManager.h"
#include "ObjectModel/MObject.h"
#include "ObjectModel/MArray.h"
#include "ObjectModel/MArray.inline.h"

using namespace MapleRuntime;
using namespace MapleRuntime::GcUnit;
namespace MapleRuntime {
extern "C" ObjRef MCC_NewObject(const TypeInfo*, MSize);
}
namespace {
// ZGC zObjectAllocator.cpp:136-148 tries the mapped cache before the cold
// path. Reserve the constructor's cache while constructing a cold geometry.
struct InitialCacheReservation {
    ZPage* page;
    InitialCacheReservation()
    {
        const size_t cached = Heap::GetHeap().page_allocator().GetCachedBytes();
        page = cached == 0 ? nullptr : Heap::alloc_page(cached, ZPageType::large, PageAge::eden,
                                                       NonBlockingAllocationFlags());
        GC_EXPECT_TRUE(cached == 0 || page != nullptr);
    }
    ~InitialCacheReservation() { if (page != nullptr) { Heap::free_page(page); } }
};

void* AllocateSizedObjects(void*)
{
    alignas(TypeInfo) static unsigned char storage[sizeof(TypeInfo)];
    std::memset(storage, 0, sizeof(storage));
    auto* type = reinterpret_cast<TypeInfo*>(storage);
    type->SetType(TypeKind::TYPE_KIND_CLASS);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(reinterpret_cast<uintptr_t>(storage), sizeof(storage));
    // Product entry sizes straddle both routing boundaries. Each result is
    // observed through the product page table, not a test-side page model.
    const size_t sizes[] = {256, ZObjectSizeLimitSmall + 8, ZObjectSizeLimitMedium + 8};
    for (size_t i = 0; i < 3; ++i) {
        if (i == 1 && !ZPageSizeMediumEnabled) { continue; }
        const size_t size = sizes[i];
        type->SetInstanceSize(size - TYPEINFO_PTR_SIZE);
        const auto first = reinterpret_cast<uintptr_t>(MCC_NewObject(type, size));
        const auto second = reinterpret_cast<uintptr_t>(MCC_NewObject(type, size));
        if (first == 0 || second == 0) { return reinterpret_cast<void*>(1); }
        const auto* page = Heap::page(to_zaddress_unsafe(first));
        const auto* next = Heap::page(to_zaddress_unsafe(second));
        const bool distinctObjects = first != second;
        const bool correctType = page != nullptr && (i == 0 ? page->IsSmallRegion() :
                                 i == 1 ? (page->type() == ZPageType::medium) : page->IsLargeRegion());
        const bool shared = i == 2 ? page != next : page == next;
        const bool geometry = i != 2 || (page != nullptr && page->size() == AlignUp(size, ZGranuleSize));
        const auto* buffer = AllocBuffer::GetAllocBuffer();
        const bool tlab = i != 0 || (buffer != nullptr && buffer->TLABSize() >= size && buffer->GetRegion() == page);
        std::fprintf(stderr, "OBJECT_ALLOCATOR_TARGET branch=%zu size=%zu page_size=%zu type=%d sharing=%d distinct=%d tlab=%d geometry=%d\n",
                     i, size, page == nullptr ? 0 : page->GetRegionSize(), correctType, shared, distinctObjects, tlab, geometry);
        if (!correctType || !shared || !distinctObjects || !tlab || !geometry) { return reinterpret_cast<void*>(2 + i); }
    }
    return nullptr;
}
}
static void RunAllocatorCase(CJTaskFunc task, bool queuedCollectionAtShutdown = false, size_t heapKB = 512 * 1024)
{
    RuntimeParam param{};
    param.heapParam.heapSize = heapKB;
    param.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    CJThreadHandle handle = RunCJTask(task, nullptr);
    GC_EXPECT_TRUE(handle != nullptr);
    void* result = nullptr;
    std::fprintf(stderr, "ALLOCATOR_PHASE before_get_task_ret\n");
    GC_EXPECT_EQ(GetTaskRet(handle, &result), E_OK);
    std::fprintf(stderr, "ALLOCATOR_PHASE after_get_task_ret\n");
    ReleaseHandle(handle);
    GC_EXPECT_EQ(reinterpret_cast<uintptr_t>(result), uintptr_t{0});
#if defined(MRT_TESTABLE_INTERNALS)
    std::atomic<bool> queued{false};
    std::atomic<bool> finiCompleted{false};
    bool abortObserved = false;
    std::thread collection;
    if (queuedCollectionAtShutdown) {
        collection = std::thread([&] {
            // ZGC zDriver.cpp:207-220: acquire the driver lock before testing abort.
            // Queue a real collection while holding that same product lock;
            // release it only after Fini has published its stop request.
            ZDriver::lock();
            ZCollectedHeap::heap()->driver_minor()->collect(ZDriverRequest(GC_REASON_ALLOCATION_STALL, ZYoungGCThreads, 0));
            queued.store(true, std::memory_order_release);
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
            while (!ZAbort::should_abort() && std::chrono::steady_clock::now() < deadline) {
                std::this_thread::yield();
            }
            abortObserved = ZAbort::should_abort();
            std::fprintf(stderr, "MEDIUM_SHUTDOWN_RELEASE abort_observed=%d\n", abortObserved);
            ZDriver::unlock();
            const auto finishDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
            while (!finiCompleted.load(std::memory_order_acquire) &&
                   std::chrono::steady_clock::now() < finishDeadline) {
                std::this_thread::yield();
            }
            const bool completed = finiCompleted.load(std::memory_order_acquire);
            std::fprintf(stderr, "MEDIUM_SHUTDOWN_COMPLETION_TARGET completed=%d abort_retained=%d\n",
                         completed, ZAbort::should_abort());
            if (!completed) {
                try { GC_EXPECT_TRUE(completed); }
                catch (const std::exception& error) {
                    std::fprintf(stderr, "MEDIUM_SHUTDOWN_COMPLETION_ASSERTION %s\n", error.what());
                    std::_Exit(1);
                }
            }
        });
        while (!queued.load(std::memory_order_acquire)) { std::this_thread::yield(); }
    }
#else
    (void)queuedCollectionAtShutdown;
#endif
    std::fprintf(stderr, "ALLOCATOR_PHASE before_fini\n");
    const auto finiResult = FiniCJRuntime();
#if defined(MRT_TESTABLE_INTERNALS)
    finiCompleted.store(true, std::memory_order_release);
    if (collection.joinable()) { collection.join(); }
    if (queuedCollectionAtShutdown) {
        const bool abortRetained = ZAbort::should_abort();
        std::fprintf(stderr, "MEDIUM_SHUTDOWN_TARGET fini=%d observed=%d retained=%d\n",
                     finiResult, abortObserved, abortRetained);
        GC_EXPECT_TRUE(abortObserved && abortRetained);
    }
#endif
    GC_EXPECT_EQ(finiResult, E_OK);
    std::fprintf(stderr, "ALLOCATOR_PHASE after_fini\n");
}

namespace {
void* InitializeDirtyObjectHeaders(void*)
{
    alignas(TypeInfo) static unsigned char storage[sizeof(TypeInfo)];
    std::memset(storage, 0, sizeof(storage));
    auto* type = reinterpret_cast<TypeInfo*>(storage);
    type->SetType(TypeKind::TYPE_KIND_CLASS);
    type->SetInstanceSize(64 - TYPEINFO_PTR_SIZE);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(reinterpret_cast<uintptr_t>(storage), sizeof(storage));
    auto* object = reinterpret_cast<BaseObject*>(MCC_NewObject(type, 64));
    if (object == nullptr || object->GetTypeInfo() != type || object->IsInvisibleObject()) {
        return reinterpret_cast<void*>(1);
    }
    // Corrupt only a local copy, never a published heap header. Nonzero high
    // and low address halves also exercise the complete TypeInfo encoding.
    const uintptr_t address = sizeof(uintptr_t) == 8 ? UINT64_C(0x123456789ab8) : UINT64_C(0x12349ab8);
    auto* replacement = reinterpret_cast<TypeInfo*>(address);
    size_t cases = 0;
    for (uint16_t oldCode = ObjectState::NORMAL; oldCode < ObjectState::INVISIBLE_OBJECT_BIT; ++oldCode) {
        for (unsigned oldInvisible = 0; oldInvisible != 2; ++oldInvisible) {
            for (unsigned invisible = 0; invisible != 2; ++invisible) {
                StateWord header = object->GetStateWord();
                const uint16_t dirtyState = static_cast<uint16_t>(0xfff8U | oldCode |
                    (oldInvisible ? ObjectState::INVISIBLE_OBJECT_BIT : 0));
                uint64_t dirtyBits;
                std::memcpy(&dirtyBits, &header, sizeof(dirtyBits));
                dirtyBits = (dirtyBits & UINT64_C(0x0000ffffffffffff)) |
                    (static_cast<uint64_t>(dirtyState) << 48);
                std::memcpy(&header, &dirtyBits, sizeof(header));
                header.InitTypeInfoAndState(replacement, invisible != 0);
                const uint16_t expected = invisible ? ObjectState::INVISIBLE_OBJECT_BIT : 0;
                const bool typeValid = header.GetTypeInfo() == replacement;
                const bool stateValid = header.GetObjectState().GetStateBits() == expected;
                std::fprintf(stderr, "STATEWORD_INIT_TARGET old_code=%u old_invisible=%u invisible=%u type=%d state=%d\n",
                             static_cast<unsigned>(oldCode), oldInvisible, invisible, typeValid, stateValid);
                if (!typeValid || !stateValid) { return reinterpret_cast<void*>(2); }
                ++cases;
            }
        }
    }
    std::fprintf(stderr, "STATEWORD_INIT_CASES=%zu\n", cases);
    return reinterpret_cast<void*>(cases == 16 ? 0 : 3);
}

void* AllocateTLABSlices(void*)
{
    alignas(TypeInfo) static unsigned char storage[sizeof(TypeInfo)];
    std::memset(storage, 0, sizeof(storage));
    auto* type = reinterpret_cast<TypeInfo*>(storage);
    type->SetType(TypeKind::TYPE_KIND_CLASS);
    constexpr size_t bytes = 256;
    type->SetInstanceSize(bytes - TYPEINFO_PTR_SIZE);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(reinterpret_cast<uintptr_t>(storage), sizeof(storage));
    auto* buffer = AllocBuffer::GetAllocBuffer();
    buffer->ClearRegion();
    const size_t requested = buffer->ComputeTLABSize(bytes, Heap::GetHeap().unsafe_max_tlab_alloc());
    const uintptr_t first = reinterpret_cast<uintptr_t>(MCC_NewObject(type, bytes));
    const size_t actual = buffer->TLABSize();
    buffer->ClearRegion();
    const uintptr_t second = reinterpret_cast<uintptr_t>(MCC_NewObject(type, bytes));
    const bool shared = first != 0 && second == first + requested && Heap::page(to_zaddress_unsafe(first)) == Heap::page(to_zaddress_unsafe(second));
    const bool descriptor = actual == requested;
    std::fprintf(stderr, "TLAB_SHARED_TARGET first=%#zx second=%#zx shared=%d requested=%zu actual=%zu descriptor=%d\n",
                 first, second, shared, requested, actual, descriptor);
    return reinterpret_cast<void*>(shared && descriptor ? 0 : 1);
}
void* AllocateManagedFastMedium(void*)
{
    InitialCacheReservation initialCache;
    auto& manager = Heap::GetHeap().page_allocator();
    if (!ZPageSizeMediumEnabled) { return reinterpret_cast<void*>(1); }
    ZPage* cached = Heap::alloc_page(ZPageSizeMediumMin, ZPageType::medium, PageAge::eden, MapleRuntime::GcUnit::NonBlockingAllocationFlags());
    if (cached == nullptr) { return reinterpret_cast<void*>(2); }
    Heap::free_page(cached);
    const size_t capacity = manager.GetCommittedBytes();
    alignas(TypeInfo) static unsigned char storage[sizeof(TypeInfo)];
    std::memset(storage, 0, sizeof(storage));
    auto* type = reinterpret_cast<TypeInfo*>(storage);
    type->SetType(TypeKind::TYPE_KIND_CLASS);
    const size_t bytes = ZObjectSizeLimitSmall + 8;
    type->SetInstanceSize(bytes - TYPEINFO_PTR_SIZE);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(reinterpret_cast<uintptr_t>(storage), sizeof(storage));
    const uintptr_t first = reinterpret_cast<uintptr_t>(MCC_NewObject(type, bytes));
    const uintptr_t second = reinterpret_cast<uintptr_t>(MCC_NewObject(type, bytes));
    const ZPage* page = first == 0 ? nullptr : Heap::page(to_zaddress_unsafe(first));
    const size_t actual = page == nullptr ? 0 : page->size();
    const bool valid = page != nullptr && page->type() == ZPageType::medium && actual == ZPageSizeMediumMin &&
                       second == first + AlignUp(bytes, static_cast<size_t>(ZObjectAlignmentMedium)) && Heap::page(to_zaddress_unsafe(second)) == page && manager.GetCommittedBytes() == capacity;
    std::fprintf(stderr, "MANAGED_FAST_MEDIUM_TARGET min=%zu actual=%zu capacity_before=%zu capacity_after=%zu stride=%zu alignment=%d valid=%d\n",
                 ZPageSizeMediumMin, actual, capacity, manager.GetCommittedBytes(), second - first, ZObjectAlignmentMedium, valid);
    return reinterpret_cast<void*>(valid ? 0 : 3);
}
void* AllocateMediumNonBlocking(void*)
{
    InitialCacheReservation initialCache;
    auto& heap = Heap::GetHeap();
    const size_t bytes = ZObjectSizeLimitSmall + 8;
    alignas(TypeInfo) static unsigned char storage[sizeof(TypeInfo)];
    std::memset(storage, 0, sizeof(storage));
    auto* type = reinterpret_cast<TypeInfo*>(storage);
    type->SetType(TypeKind::TYPE_KIND_CLASS);
    type->SetInstanceSize(bytes - TYPEINFO_PTR_SIZE);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(reinterpret_cast<uintptr_t>(storage), sizeof(storage));
    const uint64_t before = (*ZGeneration::old()).seqnum();
    const uintptr_t result = heap.object_allocator().alloc_for_relocation(bytes, PageAge::eden);
    if (result != 0) { reinterpret_cast<BaseObject*>(result)->SetClassInfo(type); }
    const ZPage* page = result == 0 ? nullptr : Heap::page(to_zaddress_unsafe(result));
    const size_t actual = page == nullptr ? 0 : page->size();
    const uint64_t after = (*ZGeneration::old()).seqnum();
    const bool valid = page != nullptr && page->type() == ZPageType::medium && actual == ZPageSizeMediumMax && before == after;
    std::fprintf(stderr, "MEDIUM_NONBLOCKING_TARGET actual=%zu expected=%zu before=%llu after=%llu valid=%d\n",
                 actual, ZPageSizeMediumMax, (unsigned long long)before, (unsigned long long)after, valid);
    return reinterpret_cast<void*>(valid ? 0 : 1);
}
void* AllocateMediumBlockingFailure(void*)
{
    auto& heap = Heap::GetHeap();
    // A single cached granule can satisfy fast-medium after prime. Occupy
    // all remaining capacity so both cache and cold branches must fail.
    const size_t occupiedBytes = heap.GetMaxCapacity() - heap.page_allocator().GetAllocatedSize();
    const auto roots = AllocateRootedCapacity(occupiedBytes, false);
    Mutator* mutator = Mutator::GetMutator();
    mutator->SetManagedContext(false);
    const uint64_t before = (*ZGeneration::old()).seqnum();
    // The rooted large object leaves less than a medium page. A blocking
    // allocator must attempt collection before reporting the terminal failure.
    const uintptr_t result = heap.object_allocator().alloc(ZObjectSizeLimitSmall + 8);
    const uint64_t after = (*ZGeneration::old()).seqnum();
    const bool valid = result == 0 && after > before;
    std::fprintf(stderr, "MEDIUM_BLOCKING_TARGET result=%#zx occupied=%zu before=%llu after=%llu valid=%d\n",
                 result, occupiedBytes, (unsigned long long)before, (unsigned long long)after, valid);
    for (const U64 root : roots) { heap.cross_vm().export_roots().RemoveExportRoot(root); }
    mutator->SetManagedContext(true);
    return reinterpret_cast<void*>(valid ? 0 : 1);
}
// ZGC zObjectAllocator.cpp:243-250: failed relocation allocation must not stall.
void* AllocateRelocationCapacity(void*)
{
    auto& heap = Heap::GetHeap();
    const size_t occupiedBytes = heap.GetMaxCapacity() - ZGranuleSize;
    const auto roots = AllocateRootedCapacity(occupiedBytes, false);
    Mutator* mutator = Mutator::GetMutator();
    mutator->SetManagedContext(false);
    const uint64_t before = (*ZGeneration::old()).seqnum();
    const uintptr_t result = heap.object_allocator().alloc_for_relocation(heap.GetMaxCapacity(), PageAge::old);
    const uint64_t after = (*ZGeneration::old()).seqnum();
    const bool valid = result == 0 && after == before;
    std::fprintf(stderr, "RELOCATION_CAPACITY_TARGET result=%#zx before=%llu after=%llu valid=%d\n",
                 result, (unsigned long long)before, (unsigned long long)after, valid);
    for (const U64 root : roots) { heap.cross_vm().export_roots().RemoveExportRoot(root); }
    mutator->SetManagedContext(true);
    return reinterpret_cast<void*>(valid ? 0 : 1);
}
void* AllocateNonBlockingCapacity(void*)
{
    auto& heap = Heap::GetHeap();
    ZAllocationFlags flags;
    flags.set_non_blocking();
    ZPage* occupied = Heap::alloc_page(ZPageSizeSmall, ZPageType::small, PageAge::eden, flags);
    if (occupied == nullptr) { return reinterpret_cast<void*>(1); }
    Mutator* mutator = Mutator::GetMutator();
    mutator->SetManagedContext(false);
    const uint64_t before = (*ZGeneration::old()).seqnum();
    // A valid page size that cannot fit while occupied consumes part of capacity.
    // The non-blocking allocation must return its failure without starting a GC.
    ZPage* result = Heap::alloc_page(heap.GetMaxCapacity(), ZPageType::large, PageAge::eden, flags);
    const uint64_t after = (*ZGeneration::old()).seqnum();
    const bool valid = result == nullptr && after == before;
    std::fprintf(stderr, "NONBLOCKING_CAPACITY_TARGET result=%p before=%llu after=%llu valid=%d\n",
                 result, (unsigned long long)before, (unsigned long long)after, valid);
    mutator->SetManagedContext(true);
    return reinterpret_cast<void*>(valid ? 0 : 2);
}
void* AllocateFastMedium(void*)
{
    InitialCacheReservation initialCache;
    auto& manager = Heap::GetHeap().page_allocator();
    if (!ZPageSizeMediumEnabled) { return reinterpret_cast<void*>(1); }
    const size_t size = ZPageSizeMediumMin;
    ZPage* cached = Heap::alloc_page(size, ZPageType::medium, PageAge::eden, MapleRuntime::GcUnit::NonBlockingAllocationFlags());
    if (cached == nullptr) { return reinterpret_cast<void*>(2); }
    Heap::free_page(cached);
    const size_t capacity = manager.GetCommittedBytes();
    const size_t before = manager.GetUsedRegionSize();
    ZAllocationFlags flags;
    flags.set_non_blocking();
    flags.set_fast_medium();
    ZPage* result = Heap::alloc_page(ZPageSizeMediumMax, ZPageType::medium, PageAge::eden, flags);
    const size_t actual = result == nullptr ? 0 : result->size();
    const bool valid = result != nullptr && actual == size && result->type() == ZPageType::medium &&
                       manager.GetCommittedBytes() == capacity && manager.GetUsedRegionSize() - before == actual;
    std::fprintf(stderr, "FAST_MEDIUM_TARGET min=%zu max=%zu actual=%zu capacity_before=%zu capacity_after=%zu valid=%d\n",
                 size, ZPageSizeMediumMax, actual, capacity, manager.GetCommittedBytes(), valid);
    return reinterpret_cast<void*>(valid ? 0 : 3);
}
}
GC_RUNTIME_OTHER_VM_TEST(ObjectAllocatorPaths, ManagedSizeRouting) { RunAllocatorCase(AllocateSizedObjects); }
GC_RUNTIME_OTHER_VM_TEST(ObjectAllocatorPaths, DirtyHeaderInitialization) { RunAllocatorCase(InitializeDirtyObjectHeaders); }
GC_RUNTIME_OTHER_VM_TEST(ObjectAllocatorPaths, TLABsShareSmallPage) { RunAllocatorCase(AllocateTLABSlices); }
GC_RUNTIME_OTHER_VM_TEST(ObjectAllocatorPaths, FastMediumConsumesCachedActualSize)
{
    GC_EXPECT_EQ(setenv("cjDynamicSoftMaxHeapSize", "0", 1), 0);
    RunAllocatorCase(AllocateFastMedium);
}

GC_RUNTIME_OTHER_VM_TEST(ObjectAllocatorPaths, ManagedFastMediumConsumesCachedPage)
{
    GC_EXPECT_EQ(setenv("cjDynamicSoftMaxHeapSize", "0", 1), 0);
    RunAllocatorCase(AllocateManagedFastMedium);
}

GC_RUNTIME_OTHER_VM_TEST(ObjectAllocatorPaths, RelocationCapacityDoesNotStartCollection) { RunAllocatorCase(AllocateRelocationCapacity); }
GC_RUNTIME_OTHER_VM_TEST(ObjectAllocatorPaths, NonBlockingCapacityDoesNotStartCollection) { RunAllocatorCase(AllocateNonBlockingCapacity); }

GC_RUNTIME_OTHER_VM_TEST(ObjectAllocatorPaths, MediumNonBlockingAllocatesAfterCacheMiss)
{
    GC_EXPECT_EQ(setenv("cjDynamicSoftMaxHeapSize", "0", 1), 0);
    RunAllocatorCase(AllocateMediumNonBlocking);
}
GC_RUNTIME_OTHER_VM_TEST(ObjectAllocatorPaths, MediumBlockingFailureAttemptsCollection) { RunAllocatorCase(AllocateMediumBlockingFailure); }

#if defined(MRT_TESTABLE_INTERNALS)
GC_RUNTIME_OTHER_VM_TEST(ObjectAllocatorPaths, MediumBlockingFailureShutdownWithQueuedCollection)
{
    RunAllocatorCase(AllocateMediumBlockingFailure, true);
}

#endif

// #905: dirty backing is a fixture input, never an alternate implementation of
// allocation. MCC entries return the objects inspected below. Refilling must
// initialize the entire TLAB, while page/object allocation leaves its suffix alone.
namespace MapleRuntime {
extern "C" ArrayRef MCC_NewArray8(const TypeInfo*, MIndex);
extern "C" ObjRef MCC_NewPinnedObject(const TypeInfo*, MSize);
}
namespace {
enum class ZeroCase { Page, TLAB, Medium, Large, Array, Pinned, SegmentedArray, PreclearedArray };
bool BytesAre(uintptr_t begin, uintptr_t end, unsigned char value)
{
    for (; begin < end; ++begin) {
        if (*reinterpret_cast<const unsigned char*>(begin) != value) { return false; }
    }
    return true;
}

template<ZeroCase kind>
void* AllocateFromDirtyCache(void*)
{
    auto& heap = Heap::GetHeap();
    auto* buffer = AllocBuffer::GetAllocBuffer();
    buffer->RetireTLAB(false);
    {
        // ZGC zObjectAllocator.cpp:196-202: retire shared pages only in a pause.
        ScopedEnterSaferegion saferegion(false);
        ScopedStopTheWorld stopped("allocation zeroing fixture retirement");
        heap.object_allocator().retire_pages(kPageAgeRangeEden);
    }
    constexpr bool preclearedArray = kind == ZeroCase::PreclearedArray;
    const bool small = kind == ZeroCase::TLAB || preclearedArray;
    const bool medium = kind == ZeroCase::Medium || kind == ZeroCase::Array || kind == ZeroCase::Pinned ||
        kind == ZeroCase::SegmentedArray;
    const bool isArray = kind == ZeroCase::Array || kind == ZeroCase::SegmentedArray || preclearedArray;
    constexpr size_t preclearedLength = MArray::LARGE_ARRAY_INIT_SEGMENT_SIZE + 1;
    const size_t bytes = preclearedArray ? AlignUp(MArray::GetContentOffset() + preclearedLength, sizeof(uintptr_t)) :
        small ? 256 : medium ? ZObjectSizeLimitSmall + 32 : ZObjectSizeLimitMedium + 32;
    const auto pageType = small ? ZPageType::small : medium ? ZPageType::medium : ZPageType::large;
    const size_t pageBytes = small ? ZPageSizeSmall : medium ? ZPageSizeMediumMin : AlignUp(bytes, ZGranuleSize);
    ZPage* seed = Heap::alloc_page(pageBytes, pageType, PageAge::eden, MapleRuntime::GcUnit::NonBlockingAllocationFlags());
    if (seed == nullptr) { return reinterpret_cast<void*>(1); }
    const uintptr_t base = seed->GetRegionStart();
    std::memset(reinterpret_cast<void*>(base), 0xa5, pageBytes);
    const bool seeded = BytesAre(base, base + pageBytes, 0xa5);
    Heap::free_page(seed);
    // Mapped-cache metadata is spread across the last granule. Select an
    // unchanged input span beyond the requested allocation, not that metadata.
    const size_t expectedInitialized = small ? buffer->ComputeTLABSize(bytes, heap.unsafe_max_tlab_alloc()) : bytes;
    size_t witness = expectedInitialized;
    while (witness + 64 <= pageBytes && !BytesAre(base + witness, base + witness + 64, 0xa5)) { witness += 64; }
    const bool dirtyWitness = witness + 64 <= pageBytes;

    alignas(TypeInfo) static unsigned char storage[3 * sizeof(TypeInfo)]{};
    auto* type = reinterpret_cast<TypeInfo*>(storage);
    auto* component = reinterpret_cast<TypeInfo*>(storage + sizeof(TypeInfo));
    auto* arrayType = reinterpret_cast<TypeInfo*>(storage + 2 * sizeof(TypeInfo));
    type->SetType(TypeKind::TYPE_KIND_CLASS);
    type->SetInstanceSize(bytes - TYPEINFO_PTR_SIZE);
    // A one-byte value struct uses ordinary array initialization; the primitive
    // case deliberately exercises the existing segmented initializer instead.
    component->SetType(kind == ZeroCase::Array ? TypeKind::TYPE_KIND_STRUCT : TypeKind::TYPE_KIND_UINT8);
    component->SetInstanceSize(1);
    arrayType->SetType(TypeKind::TYPE_KIND_RAWARRAY);
    arrayType->SetComponentTypeInfo(component);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(reinterpret_cast<uintptr_t>(storage), sizeof(storage));

    uintptr_t object = 0;
    if (kind == ZeroCase::Page) {
        ZPage* reused = Heap::alloc_page(pageBytes, pageType, PageAge::eden, MapleRuntime::GcUnit::NonBlockingAllocationFlags());
        object = reused == nullptr ? 0 : reused->GetRegionStart();
        // Observe the dirty input span selected outside cache metadata.
        const bool preserved = object != 0 && dirtyWitness && BytesAre(object + witness, object + witness + 64, 0xa5);
        std::fprintf(stderr, "CACHE_ZERO_TARGET kind=page seeded=%d reused=%d preserved=%d\n",
                     seeded, object == base, preserved);
        const bool valid = seeded && object == base && preserved;
        if (reused != nullptr) { Heap::free_page(reused); }
        return reinterpret_cast<void*>(valid ? 0 : 2);
    }
    if (isArray) {
        const MIndex length = preclearedArray ? preclearedLength : bytes - MArray::GetContentOffset();
        MArray* array = MCC_NewArray8(arrayType, length);
        if constexpr (preclearedArray) {
            // The fixture retired the old TLAB, so this allocation must consume
            // its extent from a newly refilled, precleared TLAB.
            const bool refilled = buffer->TLABSize() - buffer->TLABFree() == bytes;
            const bool header = array != nullptr && array->GetLength() == length &&
                array->GetTypeInfo() == arrayType && !array->IsInvisibleObject();
            std::fprintf(stderr, "PRECLEARED_ARRAY_TARGET refilled=%d header=%d\n", refilled, header);
            if (!refilled || !header) { return reinterpret_cast<void*>(4); }
        }
        object = reinterpret_cast<uintptr_t>(array);
    } else if (kind == ZeroCase::Pinned) {
        object = reinterpret_cast<uintptr_t>(MCC_NewPinnedObject(type, bytes));
    } else {
        object = reinterpret_cast<uintptr_t>(MCC_NewObject(type, bytes));
    }
    const size_t initialized = small ? buffer->TLABReadySize() : bytes;
    const size_t header = isArray ? MArray::GetContentOffset() : sizeof(BaseObject);
    const bool zero = object != 0 && BytesAre(object + header, object + initialized, 0);
    const bool suffix = object != 0 && dirtyWitness && initialized <= witness &&
                        BytesAre(object + witness, object + witness + 64, 0xa5);
    const bool reused = object == base;
    std::fprintf(stderr, "CACHE_ZERO_TARGET kind=%u seeded=%d reused=%d zero=%d suffix=%d initialized=%zu page=%zu\n",
                 unsigned(kind), seeded, reused, zero, suffix, initialized, pageBytes);
    return reinterpret_cast<void*>(seeded && reused && zero && suffix ? 0 : 3);
}
}
GC_RUNTIME_OTHER_VM_TEST(AllocationZeroing, CachedPagePreservesPayload)
{
    RunAllocatorCase(AllocateFromDirtyCache<ZeroCase::Page>);
}
GC_RUNTIME_OTHER_VM_TEST(AllocationZeroing, RefillClearsOnlyTLAB)
{
    RunAllocatorCase(AllocateFromDirtyCache<ZeroCase::TLAB>);
}
namespace {
// Use one whole TLAB from a dirty cached page through the product entry. After
// each allocation everything up to the inline end is zero, as compiled code needs.
void* AllocateAcrossZeroingSteps(void*)
{
    auto* buffer = AllocBuffer::GetAllocBuffer();
    buffer->RetireTLAB(false);
    {
        ScopedEnterSaferegion saferegion(false);
        ScopedStopTheWorld stopped("allocation zeroing fixture retirement");
        Heap::GetHeap().object_allocator().retire_pages(kPageAgeRangeEden);
    }
    ZPage* seed = Heap::alloc_page(ZPageSizeSmall, ZPageType::small, PageAge::eden,
                                   MapleRuntime::GcUnit::NonBlockingAllocationFlags());
    if (seed == nullptr) { return reinterpret_cast<void*>(1); }
    const uintptr_t base = seed->GetRegionStart();
    std::memset(reinterpret_cast<void*>(base), 0xa5, ZPageSizeSmall);
    Heap::free_page(seed);

    constexpr size_t bytes = 256;
    alignas(TypeInfo) static unsigned char storage[sizeof(TypeInfo)]{};
    auto* type = reinterpret_cast<TypeInfo*>(storage);
    type->SetType(TypeKind::TYPE_KIND_CLASS);
    type->SetInstanceSize(bytes - TYPEINFO_PTR_SIZE);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(reinterpret_cast<uintptr_t>(storage), sizeof(storage));
    // Ask for 32 KiB TLABs. A fresh task otherwise gets one of a single step.
    buffer->ResizeTLAB(size_t{1} << 30, 1.0, ZObjectSizeLimitSmall);
    size_t steps = 0;
    size_t ready = 0;
    size_t size = 0;
    uintptr_t next = 0;
    for (size_t used = 0; used == 0 || used + bytes <= size; used += bytes) {
        const auto object = reinterpret_cast<uintptr_t>(MCC_NewObject(type, bytes));
        if (used == 0) {
            size = buffer->TLABSize();
            next = object;
            if (object != base || size < 4 * bytes) { return reinterpret_cast<void*>(2); }
        }
        if (object != next || buffer->TLABSize() != size) { return reinterpret_cast<void*>(3); }
        if (!BytesAre(object + sizeof(BaseObject), base + buffer->TLABReadySize(), 0)) {
            return reinterpret_cast<void*>(4);
        }
        steps += buffer->TLABReadySize() > ready;
        ready = buffer->TLABReadySize();
        next += bytes;
    }
    std::fprintf(stderr, "PROGRESSIVE_ZERO_TARGET size=%zu steps=%zu\n", size, steps);
    return reinterpret_cast<void*>(uintptr_t(size == 32 * 1024 && steps >= 3 ? 0 : 5));
}
}
GC_RUNTIME_OTHER_VM_TEST(AllocationZeroing, TLABClearsInSteps)
{
    RunAllocatorCase(AllocateAcrossZeroingSteps);
}
GC_RUNTIME_OTHER_VM_TEST(AllocationZeroing, MediumObjectClearsOnlyObject)
{
    RunAllocatorCase(AllocateFromDirtyCache<ZeroCase::Medium>);
}
GC_RUNTIME_OTHER_VM_TEST(AllocationZeroing, LargeObjectClearsOnlyObject)
{
    RunAllocatorCase(AllocateFromDirtyCache<ZeroCase::Large>);
}
GC_RUNTIME_OTHER_VM_TEST(AllocationZeroing, ArrayClearsOnlyObject)
{
    RunAllocatorCase(AllocateFromDirtyCache<ZeroCase::Array>);
}
GC_RUNTIME_OTHER_VM_TEST(AllocationZeroing, PinnedClearsOnlyObject)
{
    RunAllocatorCase(AllocateFromDirtyCache<ZeroCase::Pinned>);
}

GC_RUNTIME_OTHER_VM_TEST(AllocationZeroing, SegmentedArrayKeepsItsOwnInitializer)
{
    RunAllocatorCase(AllocateFromDirtyCache<ZeroCase::SegmentedArray>);
}
GC_RUNTIME_OTHER_VM_TEST(AllocationZeroing, LargePreclearedPrimitiveArray)
{
    RunAllocatorCase(AllocateFromDirtyCache<ZeroCase::PreclearedArray>);
}
namespace {
struct PageAllocationTiming {
    long long elapsedNs{0};
    size_t validPages{0};
};

void* AllocateWithoutPacing(void* argument)
{
    auto& timing = *static_cast<PageAllocationTiming*>(argument);
    alignas(TypeInfo) static unsigned char storage[sizeof(TypeInfo)]{};
    auto* type = reinterpret_cast<TypeInfo*>(storage);
    const size_t size = ZObjectSizeLimitMedium + 8;
    type->SetType(TypeKind::TYPE_KIND_CLASS);
    type->SetInstanceSize(size - TYPEINFO_PTR_SIZE);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(reinterpret_cast<uintptr_t>(storage), sizeof(storage));
    for (size_t i = 0; i < 3; ++i) {
        const auto start = std::chrono::steady_clock::now();
        const auto object = reinterpret_cast<uintptr_t>(MCC_NewObject(type, size));
        timing.elapsedNs += std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - start).count();
        const auto* page = object == 0 ? nullptr : Heap::page(to_zaddress_unsafe(object));
        timing.validPages += page != nullptr && page->IsLargeRegion() && page->size() >= size;
    }
    return nullptr;
}

void CheckNoPageAllocationPacing()
{
    // ZGC zPageAllocator.cpp:1401-1407 has no allocation-rate sleep before
    // allocating a page. Keep this workload far below capacity: it tests the
    // removed fixed pacing delay, not the legitimate allocation-stall path.
    RuntimeParam param{};
    param.heapParam.heapSize = 512 * 1024;
    param.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    PageAllocationTiming timing;
    CJThreadHandle handle = RunCJTask(AllocateWithoutPacing, &timing);
    GC_EXPECT_TRUE(handle != nullptr);
    void* result = nullptr;
    GC_EXPECT_EQ(GetTaskRet(handle, &result), E_OK);
    ReleaseHandle(handle);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
    // A restored pacing path sleeps for two seconds on each page request.
    // The one-second envelope distinguishes that deliberate delay.
    std::fprintf(stderr, "PAGE_PACING_TARGET elapsed_ns=%lld pages=%zu samples=3\n",
                 timing.elapsedNs, timing.validPages);
    GC_EXPECT_TRUE(timing.elapsedNs < 1000000000LL);
    GC_EXPECT_EQ(timing.validPages, size_t{3});
}
}
GC_RUNTIME_OTHER_VM_TEST(PageAllocationPacing, DefaultConfiguration) { CheckNoPageAllocationPacing(); }

namespace {
void* AllocateFacadeObjects(void* argument)
{
    const bool large = argument != nullptr;
    const size_t size = large ? ZObjectSizeLimitMedium + 8 : 256;
    alignas(TypeInfo) static unsigned char storage[sizeof(TypeInfo)]{};
    auto* type = reinterpret_cast<TypeInfo*>(storage);
    type->SetType(TypeKind::TYPE_KIND_CLASS);
    type->SetInstanceSize(size - TYPEINFO_PTR_SIZE);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(reinterpret_cast<uintptr_t>(storage), sizeof(storage));
    Heap& heap = Heap::GetHeap();
    const uintptr_t first = heap.Allocate(size, AllocType::MOVEABLE_OBJECT);
    const uintptr_t second = heap.Allocate(size, AllocType::MOVEABLE_OBJECT);
    if (first != 0) { reinterpret_cast<BaseObject*>(first)->SetClassInfo(type); }
    if (second != 0) { reinterpret_cast<BaseObject*>(second)->SetClassInfo(type); }
    const ZPage* page = first == 0 ? nullptr : Heap::page(to_zaddress_unsafe(first));
    const ZPage* next = second == 0 ? nullptr : Heap::page(to_zaddress_unsafe(second));
    const bool shape = page != nullptr && next != nullptr && first != second &&
        (large ? (page->is_large() && next->is_large() && page != next) :
                 (page->is_small() && page == next && second == first + size));
    // Read product results before asserting: an ownership fault must not be
    // hidden behind an existence assertion or an exception in the test.
    const bool owner = page != nullptr && next != nullptr &&
        page->age() == PageAge::eden && next->age() == PageAge::eden &&
        page->is_young() && next->is_young();
    std::fprintf(stderr, "HEAP1334_SHAPE_TARGET executed=1 large=%d first=%#zx second=%#zx shape=%d\n",
                 large, first, second, shape);
    std::fprintf(stderr, "HEAP1334_OWNER_TARGET executed=1 large=%d age=%u next_age=%u owner=%d\n",
                 large, page == nullptr ? 255u : unsigned(untype(page->age())),
                 next == nullptr ? 255u : unsigned(untype(next->age())), owner);
    return reinterpret_cast<void*>(uintptr_t(!shape ? 1 : !owner ? 2 : 0));
}
void* AllocateFacadeSmall(void*) { return AllocateFacadeObjects(nullptr); }
void* AllocateFacadeLarge(void*) { return AllocateFacadeObjects(reinterpret_cast<void*>(1)); }
}
GC_RUNTIME_OTHER_VM_TEST(HeapFacade1334, SmallAllocationOwner)
{
    RunAllocatorCase(AllocateFacadeSmall);
}
GC_RUNTIME_OTHER_VM_TEST(HeapFacade1334, LargeAllocationOwner)
{
    RunAllocatorCase(AllocateFacadeLarge);
}

namespace {
void* CollectAndReadCount(bool young)
{
    const uint32_t before = ZCollectedHeap::heap()->total_collections();
    Heap::GetHeap().RequestGC(young ? GC_REASON_YOUNG : GC_REASON_USER);
    const uint32_t after = ZCollectedHeap::heap()->total_collections();
    const bool advanced = after > before;
    std::fprintf(stderr, "HEAP1334_COLLECTION_TARGET executed=1 young=%d before=%u after=%u advanced=%d\n",
                 young, before, after, advanced);
    return reinterpret_cast<void*>(uintptr_t(!advanced));
}
void* CollectYoungAndReadCount(void*) { return CollectAndReadCount(true); }
void* CollectMajorAndReadCount(void*) { return CollectAndReadCount(false); }
}
GC_RUNTIME_OTHER_VM_TEST(HeapFacade1334, YoungCollectionCountOwner)
{
    RunAllocatorCase(CollectYoungAndReadCount);
}
GC_RUNTIME_OTHER_VM_TEST(HeapFacade1334, MajorCollectionCountOwner)
{
    RunAllocatorCase(CollectMajorAndReadCount);
}

namespace {
// gc/shared/memAllocator.cpp:255-325: the TLAB slow path lives in MemAllocator.
// Both branches are reached with ordinary objects through MCC_NewObject, the
// product entry HeapManager.cpp:20 builds the TLAB allocator from. No hook, no
// counter and no direct call into the TLAB refill schedule.
void* AllocateUntilSlowBranch(void*)
{
    alignas(TypeInfo) static unsigned char storage[sizeof(TypeInfo)]{};
    auto* type = reinterpret_cast<TypeInfo*>(storage);
    type->SetType(TypeKind::TYPE_KIND_CLASS);
    // A small object whose size does not divide the TLAB, so the tail left in
    // the TLAB is larger than the refill waste limit: the retain branch.
    const size_t size = 3000;
    type->SetInstanceSize(size - TYPEINFO_PTR_SIZE);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(reinterpret_cast<uintptr_t>(storage), sizeof(storage));
    // The product entry is MCC_NewObject -> HeapManager.cpp:20 -> the TLAB
    // selection; Heap::Allocate is the outside-TLAB fallback it calls.
    const uintptr_t first = reinterpret_cast<uintptr_t>(MCC_NewObject(type, size));
    const ZPage* firstRegion = AllocBuffer::GetAllocBuffer()->GetRegion();
    const bool created = first != 0 && firstRegion != nullptr && Heap::page(to_zaddress_unsafe(first)) == firstRegion;
    size_t retained = 0;
    size_t refilled = 0;
    size_t outside = 0;
    size_t limitRaisedBy = 0;
    size_t previousLimit = AllocBuffer::GetAllocBuffer()->RefillWasteLimit();
    const ZPage* previousRegion = firstRegion;
    for (size_t i = 0; i < 200000 && (retained == 0 || refilled == 0); ++i) {
        const uintptr_t addr = reinterpret_cast<uintptr_t>(MCC_NewObject(type, size));
        if (addr == 0) { break; }
        const ZPage* region = AllocBuffer::GetAllocBuffer()->GetRegion();
        const size_t limit = AllocBuffer::GetAllocBuffer()->RefillWasteLimit();
        if (limit > previousLimit) {
            // memAllocator.cpp:276-278 retains the TLAB and returns 0, so the
            // allocation lands outside while the waste limit grew by one step.
            limitRaisedBy = limit - previousLimit;
            retained = (Heap::page(to_zaddress_unsafe(addr)) != region) ? 1 : 0;
        } else if (region != nullptr && region != previousRegion && Heap::page(to_zaddress_unsafe(addr)) == region) {
            // memAllocator.cpp:287-306 retired the TLAB and published a new
            // one; the object that triggered the refill lives in it.
            refilled = 1;
            previousRegion = region;
        } else if (region == previousRegion && Heap::page(to_zaddress_unsafe(addr)) != region) {
            ++outside;
        }
        previousLimit = limit;
    }
    const bool step = limitRaisedBy == AllocBuffer::RefillWasteLimitIncrement();
    const bool shape = created && retained == 1 && refilled == 1;
    std::fprintf(stderr, "HEAP1334_TLAB_SLOW_TARGET executed=1 created=%d retained=%d refilled=%d outside=%zu "
                         "limit_raised_by=%zu step=%d shape=%d\n",
                 created, retained, refilled, outside, limitRaisedBy, step, shape);
    return reinterpret_cast<void*>(uintptr_t(!shape ? 1 : !step ? 2 : 0));
}
}
GC_RUNTIME_OTHER_VM_TEST(HeapFacade1334, TlabSlowPathOwnsRefillSchedule)
{
    RunAllocatorCase(AllocateUntilSlowBranch);
}

#if defined(MRT_DEBUG) && (MRT_DEBUG == 1)
// HotSpot memAllocator.cpp:366-373 checks the extent at the clearing consumer.
// This deliberately invalid input tests only that Debug contract.
GC_RUNTIME_OTHER_VM_TEST(AllocationZeroing, DebugRejectsExtentBelowHeader)
{
    int output[2];
    GC_EXPECT_EQ(pipe(output), 0);
    const pid_t child = fork();
    GC_EXPECT_TRUE(child >= 0);
    if (child == 0) {
        close(output[0]);
        dup2(output[1], STDOUT_FILENO);
        dup2(output[1], STDERR_FILENO);
        close(output[1]);
        RunAllocatorCase([](void*) -> void* {
            alignas(TypeInfo) static unsigned char storage[sizeof(TypeInfo)]{};
            auto* type = reinterpret_cast<TypeInfo*>(storage);
            type->SetType(TypeKind::TYPE_KIND_CLASS);
            type->SetInstanceSize(0);
            TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(reinterpret_cast<uintptr_t>(storage), sizeof(storage));
            MObject::NewObject(type, 0, AllocType::MOVEABLE_OBJECT);
            return nullptr;
        });
        _exit(0);
    }
    close(output[1]);
    std::string transcript;
    char buffer[1024];
    ssize_t count;
    while ((count = read(output[0], buffer, sizeof(buffer))) > 0) { transcript.append(buffer, count); }
    close(output[0]);
    int status = 0;
    GC_EXPECT_EQ(waitpid(child, &status, 0), child);
    const bool target = WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT &&
                        transcript.find("unexpected object size") != std::string::npos;
    std::fprintf(stderr, "CLEAR_EXTENT_CONTRACT_TARGET status=%d target=%d\n%s", status, target, transcript.c_str());
    GC_EXPECT_TRUE(target);
}
#endif

namespace {
struct WideArrayObservation {
    int executed = 0;
    int width = 0;
    int zero = 0;
    int dirtyBacking = 0;
};
WideArrayObservation g_wideArrayObservation;

void* AllocateWideArray(void*)
{
    // Byte size past the 32-bit boundary. The product entry is MCC_NewArray8,
    // which computes the byte size and calls ZCollectedHeap::array_allocate.
    constexpr size_t bytes = (size_t{1} << 32) + 128;
    alignas(TypeInfo) static unsigned char storage[2 * sizeof(TypeInfo)]{};
    auto* component = reinterpret_cast<TypeInfo*>(storage);
    auto* type = reinterpret_cast<TypeInfo*>(storage + sizeof(TypeInfo));
    component->SetType(TypeKind::TYPE_KIND_STRUCT);
    component->SetInstanceSize(1);
    type->SetType(TypeKind::TYPE_KIND_RAWARRAY);
    type->SetComponentTypeInfo(component);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(reinterpret_cast<uintptr_t>(storage), sizeof(storage));
    const MIndex length = bytes - MArray::GetContentOffset();
    // The mapped cache coalesces adjacent extents, then removes a size-class
    // slice (zMappedCache.cpp:620-668). Dirty the whole available cache extent
    // so either end selected for the array is provably nonzero beforehand.
    const size_t cached = Heap::GetHeap().page_allocator().GetCachedBytes();
    const size_t backingSize = std::max(AlignUp(bytes, ZGranuleSize), cached);
    // A smaller preexisting cache cannot satisfy the wide allocation but may
    // coalesce with the newly committed extent on free. Keep it occupied.
    auto& heap = Heap::GetHeap();
    auto& exportRoots = heap.cross_vm().export_roots();
    const auto reservationRoots = cached != 0 && cached < backingSize
        ? AllocateRootedCapacity(cached, false) : std::vector<U64>{};
    // A real array has a valid header and remains live while its payload is
    // scanned. Only GC owns its page after the export root is removed.
    MArray* seed = reinterpret_cast<MArray*>(MCC_NewArray8(type, backingSize - MArray::GetContentOffset()));
    if (seed == nullptr) { return reinterpret_cast<void*>(10); }
    const U64 seedRoot = exportRoots.RegisterExportRoot(seed);
    const ZPage* seedPage = Heap::page(to_zaddress_unsafe(reinterpret_cast<uintptr_t>(seed)));
    const uintptr_t dirtyStart = seedPage->GetRegionStart();
    const uintptr_t seedPayload = reinterpret_cast<uintptr_t>(seed->ConvertToCArray());
    const size_t seedContentSize = seed->GetContentSize();
    const bool seedGeometry = reinterpret_cast<uintptr_t>(seed) == dirtyStart &&
                              seedPage->size() == backingSize &&
                              seedPayload + seedContentSize == dirtyStart + backingSize;
    if (!seedGeometry) {
        std::fprintf(stderr, "ARRAY_CLEAR_PRECONDITION seed_geometry=0\n");
        return reinterpret_cast<void*>(12);
    }
    std::memset(reinterpret_cast<void*>(seedPayload), 0xa5, seedContentSize);
    bool dirty = BytesAre(seedPayload, seedPayload + seedContentSize, 0xa5);
    exportRoots.RemoveExportRoot(seedRoot);
    seed = nullptr;
    seedPage = nullptr;
    heap.RequestGC(GC_REASON_USER);
    // Cache entries legitimately occupy bytes in the final granule. Select
    // a still-nonzero witness after free, as in AllocateFromDirtyCache.
    uintptr_t witness = dirtyStart + bytes;
    while (witness + 64 <= dirtyStart + backingSize &&
           !BytesAre(witness, witness + 64, 0xa5)) { witness += 64; }
    const bool witnessReady = witness + 64 <= dirtyStart + backingSize;
    MArray* array = reinterpret_cast<MArray*>(MCC_NewArray8(type, length));
    const U64 arrayRoot = array == nullptr ? 0 : exportRoots.RegisterExportRoot(array);
    const uintptr_t object = array == nullptr ? 0 : reinterpret_cast<uintptr_t>(array);
    const ZPage* page = object == 0 ? nullptr : Heap::page(to_zaddress_unsafe(object));
    const size_t actual = page == nullptr ? 0 : page->size();
    const uintptr_t pageStart = page == nullptr ? 0 : page->GetRegionStart();
    const bool lengthKept = array != nullptr && array->GetLength() == length;
    // The allocator received the untruncated size when the returned page covers
    // the requested byte size. A larger legal backing still satisfies this.
    const bool width = page != nullptr && actual >= bytes && object >= pageStart &&
                       object + bytes >= object && object + bytes <= pageStart + actual;
    const bool reused = page != nullptr && pageStart >= dirtyStart &&
                        pageStart + actual >= pageStart &&
                        pageStart + actual <= dirtyStart + backingSize;
    bool payloadZero = false;
    bool rangeInside = false;
    bool sentinel = false;
    size_t contentSize = 0;
    if (array != nullptr && page != nullptr && lengthKept && reused) {
        // Read the product's content extent. This byte array has no tail
        // padding, so it is exactly the complete segmented clear interval.
        contentSize = array->GetContentSize();
        const uintptr_t payload = reinterpret_cast<uintptr_t>(array->ConvertToCArray());
        rangeInside = payload >= pageStart && payload + contentSize >= payload &&
                      payload + contentSize < pageStart + actual;
        if (rangeInside) {
            const auto* data = reinterpret_cast<const unsigned char*>(payload);
            payloadZero = true;
            for (size_t i = 0; i < contentSize; ++i) { payloadZero &= data[i] == 0; }
            sentinel = witnessReady && witness >= payload + contentSize &&
                       witness + 64 <= pageStart + actual &&
                       BytesAre(witness, witness + 64, 0xa5);
        }
    }
    const bool zero = dirty && reused && lengthKept && rangeInside && payloadZero && sentinel;
    std::fprintf(stderr, "ARRAY_CLEAR_TARGET dirty=%d reused=%d content_size=%zu full_zero=%d sentinel=%d zero=%d witness_ready=%d witness_offset=%zu\n",
                 dirty, reused, contentSize, payloadZero, sentinel, zero, witnessReady,
                 witness >= object ? witness - object : 0);
    g_wideArrayObservation = WideArrayObservation{1, width ? 1 : 0, zero ? 1 : 0, dirty && reused ? 1 : 0};
    std::fprintf(stderr,
                 "ARRAY_WIDTH_RANGE_TARGET executed=1 requested=%zu allocated=%zu width=%d "
                 "length_kept=%d range_inside=%d payload_zero=%d zero_and_bounds=%d\n",
                 bytes, actual, width, lengthKept, rangeInside, payloadZero, zero);
    if (array != nullptr) { exportRoots.RemoveExportRoot(arrayRoot); }
    for (const U64 root : reservationRoots) { exportRoots.RemoveExportRoot(root); }
    return nullptr;
}
}
GC_RUNTIME_OTHER_VM_TEST(ArrayAllocationWidth, PreservesSizeAndClearRange)
{
    GC_EXPECT_EQ(setenv("cjDynamicSoftMaxHeapSize", "0", 1), 0);
    g_wideArrayObservation = {};
    RunAllocatorCase(AllocateWideArray, false, 8 * 1024 * 1024);
    GC_EXPECT_EQ(g_wideArrayObservation.executed, 1);
    GC_EXPECT_EQ(g_wideArrayObservation.dirtyBacking, 1);
    GC_EXPECT_EQ(g_wideArrayObservation.width, 1);
    GC_EXPECT_EQ(g_wideArrayObservation.zero, 1);
}
