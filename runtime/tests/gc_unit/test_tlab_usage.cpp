// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.

// HotSpot ThreadLocalAllocBuffer::compute_size/resize, and allocation-cycle
// coverage corresponding to gc/shenandoah/TestResizeTLAB.java (shared TLAB
// implementation). The ZGC test directory has no dedicated TLAB sizing test.
// History is produced only by MCC_NewObject and a real young collection.
#define MRT_USE_CJTHREAD_RENAME 1
#include <algorithm>
#include <cstring>
#include <limits>
#include <fstream>
#include "Mutator/ThreadSMR.h"
#include "Cangjie.h"
#include "Common/ScopedObjectAccess.h"
#include "gc_heap_fixture.hpp"
#include "mark_consumer_fixture.hpp"
#include "Heap/shared/collectedHeap.hpp"
#include "Heap/Allocator/LocalObjectAllocator.h"
#include "Heap/z/zCollectedHeap.hpp"
#include "Heap/z/zMark.hpp"
#include "Heap/z/concurrentGCBreakpoints.hpp"
#include "UnwindStack/StackFrameCursor.h"
#include "TypeInfoManager.h"
#include "ObjectModel/MObject.h"
#include "gc_unittest.hpp"
#if defined(__linux__)
#include <sched.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

using namespace MapleRuntime;
using namespace MapleRuntime::GcUnit;

namespace MapleRuntime {
extern "C" ObjRef MCC_NewObject(const TypeInfo* klass, MSize size);

class AllocBufferTest {
public:
    static constexpr size_t Step = AllocBuffer::ZeroingStep;
    static bool HasRefillHistory(const AllocBuffer& buffer) { return buffer.refillRate.HasHistory(); }
    // A new TLAB as the refill path installs it, before its first step.
    static void FillUncleared(AllocBuffer& buffer, uintptr_t start, size_t size) { buffer.FillTLAB(start, size, 0, true); }
    static void Extend(AllocBuffer& buffer, size_t size) { buffer.ExtendTLAB(size); }
};
}

GC_TEST(TLABUsage, ExitRetiresSliceWithoutStartingRefillWindow)
{
    uintptr_t storage[16]{};
    const auto start = reinterpret_cast<uintptr_t>(storage);
    AllocBuffer buffer;
    buffer.Init();
    buffer.Fini();
    GC_EXPECT_FALSE(AllocBufferTest::HasRefillHistory(buffer));

    // A donor can hand its entire tail to the next task before exiting.
    for (size_t used : {sizeof(storage), size_t{24}, size_t{0}}) {
        buffer.Init();
        buffer.FillTLAB(start, sizeof(storage));
        if (used != 0) {
            GC_EXPECT_EQ(buffer.Allocate(used, AllocType::MOVEABLE_OBJECT), start);
        }
        buffer.Fini();
        GC_EXPECT_FALSE(AllocBufferTest::HasRefillHistory(buffer));
        GC_EXPECT_EQ(buffer.TLABSize(), size_t{0});
        if (used < sizeof(storage)) {
            GC_EXPECT_TRUE(CollectedHeap::is_filler_object(reinterpret_cast<BaseObject*>(start + used)));
        }
        TLABStatistics stats;
        buffer.AccumulateTLABStatistics(stats, 0, sizeof(storage));
        GC_EXPECT_EQ(stats.refills, size_t{1});
        GC_EXPECT_EQ(stats.Used(), used);
        GC_EXPECT_EQ(stats.gcWaste, sizeof(storage) - used);
        GC_EXPECT_EQ(stats.allocatingThreads, size_t{used != 0});
    }

    buffer.Init();
    buffer.FillTLAB(start, sizeof(storage));
    GC_EXPECT_EQ(buffer.Allocate(sizeof(storage), AllocType::MOVEABLE_OBJECT), start);
    buffer.RetireTLAB(true);
    GC_EXPECT_TRUE(AllocBufferTest::HasRefillHistory(buffer));
    buffer.Fini();
    buffer.Init();
    GC_EXPECT_FALSE(AllocBufferTest::HasRefillHistory(buffer));
    buffer.Fini();
}

namespace {
constexpr size_t DirtySize = 64 * 1024;
alignas(16) unsigned char dirtyStorage[DirtySize];

uintptr_t DirtyTLAB(AllocBuffer& buffer)
{
    std::memset(dirtyStorage, 0xa5, sizeof(dirtyStorage));
    const auto start = reinterpret_cast<uintptr_t>(dirtyStorage);
    buffer.Init();
    AllocBufferTest::FillUncleared(buffer, start, sizeof(dirtyStorage));
    return start;
}

bool AllBytes(uintptr_t begin, uintptr_t end, unsigned char value)
{
    const auto* first = reinterpret_cast<const unsigned char*>(begin);
    return std::all_of(first, first + (end - begin), [value](unsigned char byte) { return byte == value; });
}
} // namespace

// Compiled code allocates while top + size <= end and never clears. Everything
// below end must therefore be zero, and nothing beyond it is touched early.
GC_TEST(TLABUsage, ProgressiveZeroingStaysAheadOfAllocation)
{
    AllocBuffer buffer;
    const uintptr_t start = DirtyTLAB(buffer);
    constexpr size_t bytes = 256;
    GC_EXPECT_EQ(buffer.TLABSize(), DirtySize);
    GC_EXPECT_EQ(buffer.TLABReadySize(), size_t{0});
    size_t steps = 0;
    size_t wrong = 0;
    for (size_t used = 0; used < DirtySize; used += bytes) {
        uintptr_t object = buffer.Allocate(bytes, AllocType::MOVEABLE_OBJECT);
        if (object == 0) {
            const size_t before = buffer.TLABReadySize();
            AllocBufferTest::Extend(buffer, bytes);
            const size_t cleared = buffer.TLABReadySize() - before;
            wrong += cleared < bytes || cleared > bytes + AllocBufferTest::Step + AllocBufferTest::Step / 2;
            ++steps;
            object = buffer.Allocate(bytes, AllocType::MOVEABLE_OBJECT);
        }
        const uintptr_t ready = start + buffer.TLABReadySize();
        wrong += object != start + used;
        wrong += !AllBytes(start + used, ready, 0);
        wrong += !AllBytes(ready, start + DirtySize, 0xa5);
        wrong += buffer.TLABFree() != DirtySize - used - bytes;
        std::memset(reinterpret_cast<void*>(start + used), 0x5a, bytes);
    }
    GC_EXPECT_EQ(wrong, size_t{0});
    GC_EXPECT_TRUE(steps > 4);
    GC_EXPECT_EQ(buffer.TLABReadySize(), DirtySize);
    buffer.Fini();

    // One object larger than a step is cleared completely.
    AllocBuffer large;
    GC_EXPECT_EQ(DirtyTLAB(large), start);
    constexpr size_t largeBytes = 5 * AllocBufferTest::Step + 8;
    AllocBufferTest::Extend(large, largeBytes);
    GC_EXPECT_EQ(large.Allocate(largeBytes, AllocType::MOVEABLE_OBJECT), start);
    GC_EXPECT_TRUE(AllBytes(start, start + large.TLABReadySize(), 0));
    large.Fini();
}

GC_TEST(TLABUsage, EarlyRetirementFillsUnclearedTail)
{
    AllocBuffer buffer;
    const uintptr_t start = DirtyTLAB(buffer);
    constexpr size_t bytes = 256;
    AllocBufferTest::Extend(buffer, bytes);
    GC_EXPECT_EQ(buffer.Allocate(bytes, AllocType::MOVEABLE_OBJECT), start);
    const size_t ready = buffer.TLABReadySize();
    buffer.RetireTLAB(true);
    // One filler covers the tail up to the real end, not up to the ready end.
    auto* filler = reinterpret_cast<BaseObject*>(start + bytes);
    GC_EXPECT_TRUE(CollectedHeap::is_filler_object(filler));
    GC_EXPECT_EQ(filler->GetSize(), DirtySize - bytes);
#ifdef NDEBUG
    GC_EXPECT_TRUE(AllBytes(start + ready, start + DirtySize, 0xa5));
#else
    (void)ready;
#endif
    TLABStatistics stats;
    buffer.AccumulateTLABStatistics(stats, 0, DirtySize);
    GC_EXPECT_EQ(stats.Used(), bytes);
    GC_EXPECT_EQ(stats.gcWaste, DirtySize - bytes);
    buffer.Fini();
}

// MutatorManager::PassAllocationTail: the next task inherits both ends.
GC_TEST(TLABUsage, PassedTailKeepsUnclearedPartUnreachable)
{
    AllocBuffer donor;
    AllocBuffer next;
    const uintptr_t start = DirtyTLAB(donor);
    next.Init();
    constexpr size_t bytes = 256;
    AllocBufferTest::Extend(donor, bytes);
    GC_EXPECT_EQ(donor.Allocate(bytes, AllocType::MOVEABLE_OBJECT), start);
    const uintptr_t ready = start + donor.TLABReadySize();
    donor.PassTail(next);
    GC_EXPECT_EQ(donor.TLABFree(), size_t{0});
    GC_EXPECT_EQ(donor.Allocate(8, AllocType::MOVEABLE_OBJECT), uintptr_t{0});
    GC_EXPECT_EQ(next.TLABSize(), DirtySize - bytes);
    GC_EXPECT_EQ(start + bytes + next.TLABReadySize(), ready);
    GC_EXPECT_TRUE(AllBytes(start + bytes, ready, 0));

    const size_t rest = ready - (start + bytes);
    GC_EXPECT_EQ(next.Allocate(rest + 8, AllocType::MOVEABLE_OBJECT), uintptr_t{0});
    GC_EXPECT_EQ(next.Allocate(rest, AllocType::MOVEABLE_OBJECT), start + bytes);
    GC_EXPECT_EQ(next.Allocate(8, AllocType::MOVEABLE_OBJECT), uintptr_t{0});
    AllocBufferTest::Extend(next, bytes);
    GC_EXPECT_EQ(next.Allocate(bytes, AllocType::MOVEABLE_OBJECT), ready);
    GC_EXPECT_TRUE(AllBytes(ready, start + bytes + next.TLABReadySize(), 0));
    donor.Fini();
    next.Fini();
}

GC_TEST(TLABUsage, BoundsAndDemand)
{
    AllocBuffer buffer;
    buffer.ClearRegion();
    std::fprintf(stderr, "TLAB_EMPTY_IDENTITY product=%p caller=%p\n",
                 static_cast<void*>(buffer.GetRegion()), static_cast<void*>(ZPage::NullRegion()));
    GC_EXPECT_TRUE(buffer.GetRegion() == nullptr);
    const size_t unit = 2 * 1024;
    const size_t maximum = ZObjectSizeLimitSmall;
    GC_EXPECT_EQ(buffer.ComputeTLABSize(0, maximum), unit);
    GC_EXPECT_EQ(buffer.ComputeTLABSize(unit, maximum), 2 * unit);
    GC_EXPECT_EQ(buffer.ComputeTLABSize(maximum, maximum), maximum);
    GC_EXPECT_EQ(buffer.ComputeTLABSize(maximum + 1, maximum), size_t{0});
    GC_EXPECT_EQ(buffer.ComputeTLABSize(std::numeric_limits<size_t>::max(), maximum), size_t{0});
    GC_EXPECT_EQ(buffer.ComputeTLABSize(1, 0), size_t{0});
}

#if defined(__linux__)
// ZGC zStackWatermark.cpp:187-192. A real phase flip publishes the new
// masks; the root task installs them on each logical owner.
GC_RUNTIME_OTHER_VM_TEST(ThreadStoreMask, YoungPhasePublishesToOwners)
{
    RuntimeParam param{};
    param.heapParam.heapSize = 512 * 1024;
    param.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    std::atomic<Mutator*> owner{nullptr};
    ThreadLocalData* carrier = nullptr;
    std::atomic<bool> finish{false};
    std::thread thread([&] {
        auto& manager = MutatorManager::Instance();
        Mutator* current = manager.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
        carrier = ThreadLocal::GetThreadLocalData();
        owner.store(current, std::memory_order_release);
        while (!finish.load(std::memory_order_acquire)) { std::this_thread::yield(); }
        manager.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    });
    while (owner.load(std::memory_order_acquire) == nullptr) { std::this_thread::yield(); }
    Mutator* current = owner.load();
    const uintptr_t before = current->GetGCData().storeBadMask;
    auto& young = Heap::GetHeap().young();
    young.Workers()->set_active_workers(1);
    young.pause_mark_start();
    const uintptr_t published = ZPointerStoreBadMask;
    ZMark::VisitMinorRoots();
    const uintptr_t after = current->GetGCData().storeBadMask;
    // Consume the carrier slot and field through the fixed target ABI, as the
    // paired compiler lowering does. Do not derive either offset from offsetof.
    const auto* byCarrier = *reinterpret_cast<ThreadGCData* const*>(
        reinterpret_cast<const unsigned char*>(carrier) + ThreadGCDataABI::GCDataPointer);
    const bool sameOwner = byCarrier == &current->GetGCData();
    const uintptr_t byOffset = *reinterpret_cast<const uintptr_t*>(
        reinterpret_cast<const unsigned char*>(byCarrier) + ThreadGCDataABI::StoreBadMask);
    finish.store(true, std::memory_order_release);
    thread.join();
    std::fprintf(stderr, "THREAD_STORE_MASK_TARGET executed=1 before=%zx published=%zx after=%zx offset_value=%zx same_owner=%d\n",
                 before, published, after, byOffset, sameOwner);
    GC_EXPECT_TRUE(before != published && after == published && byOffset == published && sameOwner);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

namespace {
void NativeFrameProbe() {}

void CheckNativeFrameScan(bool derived)
{
    const auto* pc = reinterpret_cast<const uint32_t*>(&NativeFrameProbe);
    GC_EXPECT_TRUE(MFuncDesc::GetFuncDesc(reinterpret_cast<Uptr>(pc)) == nullptr);
    FrameInfo frame(pc);
    frame.mFrame.SetIP(pc);
    Mutator mutator;
    RegSlotsMap registers;
    size_t visits = 0;
    const RootVisitor roots = [&](RootSlot&) { ++visits; };
    const DerivedPtrVisitor derivedRoots = [&](BasePtrType, DerivedSlot&) { ++visits; };
    StackFrameCursor::ProcessManagedFrame(roots, derived ? &derivedRoots : nullptr, registers, frame, mutator);
    std::fprintf(stderr, "NATIVE_FRAME_TARGET executed=1 derived=%d visits=%zu\n", derived, visits);
    GC_EXPECT_EQ(visits, size_t{0});
}
}

GC_OTHER_VM_TEST(TLABUsage, NativeFrameRootScan)
{
    CheckNativeFrameScan(false);
}

GC_OTHER_VM_TEST(TLABUsage, NativeFrameDerivedScan)
{
    CheckNativeFrameScan(true);
}
#endif

// zPageAllocator.cpp:1375-1393: occupancy is increase/decrease_used_generation
// and promote_used.
GC_OTHER_VM_TEST(TLABUsage, YoungOccupancyUsesActualExtent)
{
    auto& manager = Heap::GetHeap().page_allocator();
    const size_t beforeYoung = manager.used_generation(ZGenerationId::young);
    const size_t beforeOld = manager.used_generation(ZGenerationId::old);
    const size_t small = ZGranuleSize;
    const size_t two = 2 * ZGranuleSize;
    manager.increase_used_generation(ZGenerationId::young, small + two);
    GC_EXPECT_EQ(manager.GetYoungAllocatedSize() - beforeYoung, small + two);
    manager.decrease_used_generation(ZGenerationId::young, two);
    manager.increase_used_generation(ZGenerationId::old, two);
    GC_EXPECT_EQ(manager.GetYoungAllocatedSize() - beforeYoung, small);
    GC_EXPECT_EQ(manager.used_generation(ZGenerationId::old) - beforeOld, two);
    manager.decrease_used_generation(ZGenerationId::young, small);
    manager.decrease_used_generation(ZGenerationId::old, two);
    GC_EXPECT_EQ(manager.GetYoungAllocatedSize(), beforeYoung);
    GC_EXPECT_EQ(manager.used_generation(ZGenerationId::old), beforeOld);
}

#if defined(__linux__)
namespace {
void* AllocateThroughCycle(void*)
{
    alignas(TypeInfo) static unsigned char storage[sizeof(TypeInfo)];
    std::memset(storage, 0, sizeof(storage));
    auto* type = reinterpret_cast<TypeInfo*>(storage);
    type->SetType(TypeKind::TYPE_KIND_CLASS);
    type->SetInstanceSize(256);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(reinterpret_cast<uintptr_t>(storage), sizeof(storage));
    const MSize objectSize = 256 + TYPEINFO_PTR_SIZE;
    auto& manager = Heap::GetHeap().page_allocator();
    AllocBuffer* buffer = AllocBuffer::GetAllocBuffer();
    const size_t maximum = ZObjectSizeLimitSmall;
    Heap::GetHeap().RequestGC(GC_REASON_YOUNG);
    buffer = AllocBuffer::GetAllocBuffer();
    const size_t initial = buffer->ComputeTLABSize(objectSize, maximum);
    size_t backingBytes = 0;
    size_t requestedBytes = 0;
    ZPage* previous = nullptr;
    for (size_t bytes = 0; bytes < 2 * MB; bytes += objectSize) {
        if (MCC_NewObject(type, objectSize) == nullptr) {
            return reinterpret_cast<void*>(1);
        }
        ZPage* current = buffer->GetRegion();
        if (current != previous) {
            backingBytes += current->GetRegionSize();
            previous = current;
        }
        requestedBytes += objectSize;
    }
    Heap::GetHeap().RequestGC(GC_REASON_YOUNG);
    buffer = AllocBuffer::GetAllocBuffer();
    // ZHeap::account_alloc_page: the cycle denominator retains backing
    // capacity, including unused TLAB tails. These values come from actual
    // MCC_NewObject refills, never a test history setter.
    const size_t cycleBacking = Heap::GetHeap().tlab_used();
    if (backingBytes <= requestedBytes || cycleBacking < backingBytes) {
        std::fprintf(stderr, "TLAB_BACKING requested=%zu observed=%zu cycle=%zu\n",
                     requestedBytes, backingBytes, cycleBacking);
        return reinterpret_cast<void*>(4);
    }
    if (MCC_NewObject(type, objectSize) == nullptr) {
        return reinterpret_cast<void*>(2);
    }
    const size_t computed = buffer->ComputeTLABSize(objectSize, maximum);
    const size_t actual = buffer->TLABSize();
    // ZHeap::alloc_tlab reserves a slice from a shared small page.
    const bool valid = initial >= objectSize && computed >= objectSize &&
                       actual == computed && computed <= maximum &&
                       buffer->GetRegion()->GetRegionSize() == ZPageSizeSmall;
    std::fprintf(stderr, "TLAB_CYCLE initial=%zu computed=%zu refill=%zu maximum=%zu valid=%u\n",
                 initial, computed, actual, maximum, static_cast<unsigned>(valid));
    return reinterpret_cast<void*>(valid ? 0 : 3);
}
}

GC_RUNTIME_OTHER_VM_TEST(TLABUsage, AllocationCycleKeepsGranuleBacking)
{
    RuntimeParam param{};
    param.heapParam.heapSize = 512 * 1024;
    param.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    CJThreadHandle handle = RunCJTask(AllocateThroughCycle, nullptr);
    GC_EXPECT_TRUE(handle != nullptr);
    void* result = nullptr;
    GC_EXPECT_EQ(GetTaskRet(handle, &result), E_OK);
    ReleaseHandle(handle);
    GC_EXPECT_EQ(reinterpret_cast<uintptr_t>(result), uintptr_t{0});
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}
// ZGC zTLABUsage.cpp:41-67: sample nonempty cycles, preserve idle cycles.
namespace {
void* ObserveUsageHistory(void* argument)
{
    const bool idle = argument != nullptr;
    alignas(TypeInfo) static unsigned char storage[sizeof(TypeInfo)];
    std::memset(storage, 0, sizeof(storage));
    auto* type = reinterpret_cast<TypeInfo*>(storage);
    type->SetType(TypeKind::TYPE_KIND_CLASS);
    type->SetInstanceSize(256);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(reinterpret_cast<uintptr_t>(storage), sizeof(storage));
    auto& heap = Heap::GetHeap();
    heap.RequestGC(GC_REASON_YOUNG);
    // All history inputs are produced by actual allocations and GC pauses.
    for (size_t i = 0; i < 32; ++i) {
        if (MCC_NewObject(type, 256 + TYPEINFO_PTR_SIZE) == nullptr) { return reinterpret_cast<void*>(1); }
    }
    heap.RequestGC(GC_REASON_YOUNG);
    const size_t firstUsed = heap.tlab_used();
    const size_t firstCapacity = heap.tlab_capacity();
    if (idle) {
        heap.RequestGC(GC_REASON_YOUNG);
        heap.RequestGC(GC_REASON_YOUNG);
        const size_t after = heap.tlab_capacity();
        std::fprintf(stderr, "TLAB1306_IDLE_TARGET before=%zu after=%zu used=%zu\n",
                     firstCapacity, after, firstUsed);
        return reinterpret_cast<void*>(firstCapacity != 0 && after == firstCapacity ? 0 : 2);
    }
    for (size_t i = 0; i < 20000; ++i) {
        if (MCC_NewObject(type, 256 + TYPEINFO_PTR_SIZE) == nullptr) { return reinterpret_cast<void*>(1); }
    }
    heap.RequestGC(GC_REASON_YOUNG);
    const size_t secondUsed = heap.tlab_used();
    const size_t actual = heap.tlab_capacity();
    const double expected = firstCapacity + 0.3 * (static_cast<double>(secondUsed) - firstCapacity);
    // The published capacity truncates fractional bytes; tolerate that one-byte observation loss.
    const bool valid = firstUsed != 0 && secondUsed > firstUsed &&
        actual >= static_cast<size_t>(expected) && actual <= static_cast<size_t>(expected) + 1;
    std::fprintf(stderr, "TLAB1306_HISTORY_TARGET first=%zu first_capacity=%zu second=%zu actual=%zu expected=%zu\n",
                 firstUsed, firstCapacity, secondUsed, actual, static_cast<size_t>(expected));
    return reinterpret_cast<void*>(valid ? 0 : 3);
}

void CheckUsageHistory(bool idle)
{
    RuntimeParam param{};
    param.heapParam.heapSize = 512 * 1024;
    param.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    CJThreadHandle handle = RunCJTask(ObserveUsageHistory, reinterpret_cast<void*>(idle ? 1 : 0));
    GC_EXPECT_TRUE(handle != nullptr);
    void* result = nullptr;
    GC_EXPECT_EQ(GetTaskRet(handle, &result), E_OK);
    ReleaseHandle(handle);
    GC_EXPECT_EQ(reinterpret_cast<uintptr_t>(result), uintptr_t{0});
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}
}

namespace {
int allocationCpu1306 = 0;

void* ObserveContendedUsage(void*)
{
    alignas(TypeInfo) static unsigned char storage[sizeof(TypeInfo)];
    std::memset(storage, 0, sizeof(storage));
    auto* type = reinterpret_cast<TypeInfo*>(storage);
    type->SetType(TypeKind::TYPE_KIND_CLASS);
    type->SetInstanceSize(256);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(reinterpret_cast<uintptr_t>(storage), sizeof(storage));
    Heap::GetHeap().RequestGC(GC_REASON_YOUNG);
    std::atomic<unsigned> ready{0};
    ZPage* pages[2]{};
    auto allocate = [&](unsigned index) {
        pthread_setname_np(pthread_self(), index == 0 ? "tlab1306-A" : "tlab1306-B");
        // Both owners use the same product per-CPU shared slot.
        cpu_set_t cpus;
        CPU_ZERO(&cpus);
        CPU_SET(allocationCpu1306, &cpus);
        pthread_setaffinity_np(pthread_self(), sizeof(cpus), &cpus);
        auto& manager = MutatorManager::Instance();
        Mutator* owner = manager.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
        owner->DoLeaveSaferegion();
        ready.fetch_add(1);
        while (ready.load() != 2) { std::this_thread::yield(); }
        (void)MCC_NewObject(type, 256 + TYPEINFO_PTR_SIZE);
        pages[index] = owner->tlab()->GetRegion(); // GDB scheduling stop, after product allocation.
        owner->DoEnterSaferegion();
        manager.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    };
    std::thread first(allocate, 0);
    std::thread second(allocate, 1);
    first.join();
    second.join();
    Heap::GetHeap().RequestGC(GC_REASON_YOUNG);
    const size_t used = Heap::GetHeap().tlab_used();
    const bool shared = pages[0] != nullptr && pages[0] == pages[1];
    std::fprintf(stderr, "TLAB1306_UNDO_TARGET shared=%d used=%zu expected=%zu\n",
                 shared, used, ZPageSizeSmall);
    return reinterpret_cast<void*>(shared && used == ZPageSizeSmall ? 0 : 4);
}
}

GC_RUNTIME_OTHER_VM_TEST(TLABUsage1306, ContendedPageUndoKeepsNetUsage)
{
    allocationCpu1306 = sched_getcpu();
    RuntimeParam param{};
    param.heapParam.heapSize = 512 * 1024;
    param.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    CJThreadHandle handle = RunCJTask(ObserveContendedUsage, nullptr);
    GC_EXPECT_TRUE(handle != nullptr);
    void* result = nullptr;
    GC_EXPECT_EQ(GetTaskRet(handle, &result), E_OK);
    ReleaseHandle(handle);
    GC_EXPECT_EQ(reinterpret_cast<uintptr_t>(result), uintptr_t{0});
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_RUNTIME_OTHER_VM_TEST(TLABUsage1306, TwoIdleCyclesPreserveCapacity)
{
    CheckUsageHistory(true);
}

GC_RUNTIME_OTHER_VM_TEST(TLABUsage1306, NonemptyCyclesUseDecayingAverage)
{
    CheckUsageHistory(false);
}
#endif

#if defined(__linux__)
namespace {
void* AllocateInlineBounds(void*)
{
    alignas(TypeInfo) static unsigned char storage[sizeof(TypeInfo)];
    std::memset(storage, 0, sizeof(storage));
    auto* type = reinterpret_cast<TypeInfo*>(storage);
    type->SetType(TypeKind::TYPE_KIND_CLASS);
    constexpr size_t bytes = 256;
    type->SetInstanceSize(bytes - TYPEINFO_PTR_SIZE);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(reinterpret_cast<uintptr_t>(storage), sizeof(storage));
    AllocBuffer* buffer = AllocBuffer::GetAllocBuffer();
    const size_t requested = buffer->ComputeTLABSize(bytes, Heap::GetHeap().unsafe_max_tlab_alloc());
    size_t fits = 0;
    size_t refills = 0;
    // Read the actual ABI words consumed by generated code. No layout copy is
    // populated by this test: all state comes from MCC_NewObject/FillTLAB.
    for (size_t i = 0; i < requested / bytes + 2; ++i) {
        uintptr_t before[3];
        std::memcpy(before, buffer, sizeof(before));
        const uintptr_t object = reinterpret_cast<uintptr_t>(MCC_NewObject(type, bytes));
        uintptr_t after[3];
        std::memcpy(after, buffer, sizeof(after));
        const bool fitsBefore = before[0] != 0 && before[0] <= before[1] && bytes <= before[1] - before[0];
        const bool bounds = object != 0 && after[2] <= object && object <= after[1] &&
                            bytes <= after[1] - object && after[0] == object + bytes &&
                            after[1] - after[2] == requested;
        const bool advance = !fitsBefore || (object == before[0] && after[1] == before[1]);
        std::fprintf(stderr, "TLAB_INLINE_BOUNDS_TARGET iteration=%zu object=%#zx top=%#zx end=%#zx start=%#zx fits=%d bounds=%d advance=%d\n",
                     i, object, after[0], after[1], after[2], fitsBefore, bounds, advance);
        if (!bounds || !advance) { return reinterpret_cast<void*>(1); }
        fits += fitsBefore;
        refills += !fitsBefore;
    }
    std::fprintf(stderr, "TLAB_INLINE_BRANCHES fits=%zu refills=%zu\n", fits, refills);
    return reinterpret_cast<void*>(fits > 0 && refills > 0 ? 0 : 2);
}
}

GC_OTHER_VM_TEST(TLABUsage, InlineBoundsThroughAllocationEntry)
{
    RuntimeParam param{};
    param.heapParam.heapSize = 512 * 1024;
    param.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    CJThreadHandle handle = RunCJTask(AllocateInlineBounds, nullptr);
    GC_EXPECT_TRUE(handle != nullptr);
    void* result = nullptr;
    GC_EXPECT_EQ(GetTaskRet(handle, &result), E_OK);
    ReleaseHandle(handle);
    GC_EXPECT_EQ(reinterpret_cast<uintptr_t>(result), uintptr_t{0});
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}
#endif

#if defined(__linux__)
#include <atomic>
#include <chrono>
#include <thread>
#include "Mutator/Mutator.inline.h"
#include "Mutator/MutatorManager.h"
#include "Heap/z/zWorkers.hpp"
#include "schedule.h"
extern "C" int CJ_CJThreadResched();

namespace {
TypeInfo* TLABTestType()
{
    alignas(TypeInfo) static unsigned char storage[sizeof(TypeInfo)]{};
    auto* type = reinterpret_cast<TypeInfo*>(storage);
    type->SetType(TypeKind::TYPE_KIND_CLASS);
    type->SetInstanceSize(4096 - TYPEINFO_PTR_SIZE);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(reinterpret_cast<uintptr_t>(storage), sizeof(storage));
    return type;
}

struct TLABOwnerCase {
    TypeInfo* type;
    std::atomic<unsigned> turn{0};
    AllocBuffer* first = nullptr;
    AllocBuffer* second = nullptr;
    bool stable = false;
    bool distinct = false;
    bool firstBinding = false;
    bool secondBinding = false;
};
void* FirstTLABOwner(void* argument)
{
    auto& state = *static_cast<TLABOwnerCase*>(argument);
    (void)MCC_NewObject(state.type, 4096);
    state.first = AllocBuffer::GetAllocBuffer();
    state.firstBinding = state.first == ThreadLocal::GetThreadLocalData()->buffer;
    state.turn.store(1, std::memory_order_release);
    while (state.turn.load(std::memory_order_acquire) != 2) { CJ_CJThreadResched(); }
    state.stable = AllocBuffer::GetAllocBuffer() == state.first;
    state.distinct = state.first != state.second;
    (void)MCC_NewObject(state.type, 4096);
    state.turn.store(3, std::memory_order_release);
    return nullptr;
}
void* SecondTLABOwner(void* argument)
{
    auto& state = *static_cast<TLABOwnerCase*>(argument);
    while (state.turn.load(std::memory_order_acquire) != 1) { CJ_CJThreadResched(); }
    (void)MCC_NewObject(state.type, 4096);
    state.second = AllocBuffer::GetAllocBuffer();
    state.secondBinding = state.second == ThreadLocal::GetThreadLocalData()->buffer;
    state.turn.store(2, std::memory_order_release);
    while (state.turn.load(std::memory_order_acquire) != 3) { CJ_CJThreadResched(); }
    return nullptr;
}
}

// HotSpot Thread::_tlab (thread.hpp:258,406) belongs to a logical thread.
// Two real tasks alternate on the same worker through the product scheduler.
GC_RUNTIME_OTHER_VM_TEST(TLABOwnership, ParkResumeKeepsExclusiveBuffer)
{
    RuntimeParam param{};
    param.heapParam.heapSize = 512 * 1024;
    param.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    TLABOwnerCase state{TLABTestType()};
    auto first = RunCJTask(FirstTLABOwner, &state);
    auto second = RunCJTask(SecondTLABOwner, &state);
    void* result = nullptr;
    GC_EXPECT_EQ(GetTaskRet(first, &result), E_OK);
    GC_EXPECT_EQ(GetTaskRet(second, &result), E_OK);
    ReleaseHandle(first);
    ReleaseHandle(second);
    std::fprintf(stderr, "TLAB_OWNER_TARGET executed=1 first=%p second=%p stable=%d distinct=%d bindings=%d,%d\n",
                 state.first, state.second, state.stable, state.distinct, state.firstBinding, state.secondBinding);
    GC_EXPECT_TRUE(state.stable && state.distinct && state.firstBinding && state.secondBinding);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

namespace {
struct TLABSnapshotCase {
    TypeInfo* type;
    int allocationCpu;
    std::atomic<Mutator*> owner[2]{};
    std::atomic<int> refillOwner{-1};
    std::atomic<uint32_t> epoch{0};
    std::atomic<bool> refilled{false};
    std::atomic<bool> published{false};
    TLABStatistics pending;
};
void SnapshotOwner(TLABSnapshotCase& state, unsigned index)
{
    // ZGC zHeuristics.cpp:69-75 selects either one shared page or per-CPU
    // shared pages. Keep both owners on one CPU so the same allocation
    // history has the same backing capacity in either product branch.
    cpu_set_t allocationCpu;
    CPU_ZERO(&allocationCpu);
    CPU_SET(state.allocationCpu, &allocationCpu);
    GC_EXPECT_EQ(sched_setaffinity(0, sizeof(allocationCpu), &allocationCpu), 0);
    auto& manager = MutatorManager::Instance();
    Mutator* owner = manager.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    owner->DoLeaveSaferegion();
    for (unsigned i = 0; i < 256; ++i) { (void)MCC_NewObject(state.type, 2048); }
    owner->DoEnterSaferegion();
    state.owner[index].store(owner, std::memory_order_release);
    while (state.epoch.load(std::memory_order_acquire) == 0) { std::this_thread::yield(); }
    if (state.refillOwner.load(std::memory_order_acquire) == static_cast<int>(index)) {
        while (!owner->GetStackWatermark().IsDone(state.epoch.load())) { std::this_thread::yield(); }
        owner->DoLeaveSaferegion();
        for (unsigned i = 0; i < 64; ++i) { (void)MCC_NewObject(state.type, 2048); }
        owner->DoEnterSaferegion();
        state.refilled.store(true, std::memory_order_release);
    }
    while (!state.published.load(std::memory_order_acquire)) { std::this_thread::yield(); }
    if (state.refillOwner.load() == static_cast<int>(index)) {
        // Read the owner's remaining product statistics only after publication.
        // They are assertion output, never injected into a downstream phase.
        owner->tlab()->AccumulateTLABStatistics(state.pending,
            Heap::GetHeap().tlab_used(), Heap::GetHeap().tlab_capacity());
    }
    manager.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
}
}

// ZGC zStackWatermark.cpp:197 and zMark.cpp:703: a retired snapshot is
// consumed after finish_processing, while that owner may already allocate again.
static void CheckRootPublicationPreservesLaterRefills(unsigned workers)
{
    RuntimeParam param{};
    param.heapParam.heapSize = 512 * 1024;
    param.coParam.processorNum = 1;
    param.gcParam.youngGCThreads = workers;
    param.gcParam.youngGCThreadsSet = true;
    param.gcParam.oldGCThreads = workers;
    param.gcParam.oldGCThreadsSet = true;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    GC_EXPECT_EQ(ZYoungGCThreads, workers);
    GC_EXPECT_EQ(ZOldGCThreads, workers);
    GC_EXPECT_TRUE(ConcGCThreads >= workers);
    const int allocationCpu = sched_getcpu();
    GC_EXPECT_TRUE(allocationCpu >= 0 && allocationCpu < CPU_SETSIZE);
    // memAllocator.cpp:273-278 retains useful tails. Use objects that fit the
    // minimum TLAB quantum so this history is allocated inside TLABs, instead
    // of assuming every failed fit discards its tail. Double the object count
    // to preserve the original 512 KiB/128 KiB per-owner allocation volumes.
    alignas(TypeInfo) unsigned char storage[sizeof(TypeInfo)]{};
    auto* type = reinterpret_cast<TypeInfo*>(storage);
    type->SetType(TypeKind::TYPE_KIND_CLASS);
    type->SetInstanceSize(2048 - TYPEINFO_PTR_SIZE);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(reinterpret_cast<uintptr_t>(storage), sizeof(storage));
    TLABSnapshotCase state{type, allocationCpu};
    std::thread a([&] { SnapshotOwner(state, 0); });
    std::thread b([&] { SnapshotOwner(state, 1); });
    while (state.owner[0].load(std::memory_order_acquire) == nullptr ||
           state.owner[1].load(std::memory_order_acquire) == nullptr) { std::this_thread::yield(); }
    auto& heap = Heap::GetHeap();
    heap.young().Workers()->set_active_workers(workers);
    GC_EXPECT_EQ(heap.young().Workers()->active_workers(), workers);
    heap.young().pause_mark_start();
    const auto initialTLABSize = [] {
        size_t size = 0;
        std::thread probe([&] {
            auto* owner = MutatorManager::Instance().CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
            size = owner->tlab()->ComputeTLABSize(0, ZObjectSizeLimitSmall);
            MutatorManager::Instance().DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
        });
        probe.join();
        return size;
    };
    // Keep the capacity history identical on both sides: mark-start already
    // reset it, and only root-worker publication may change this next sample.
    const size_t beforePublication = initialTLABSize();
    // Choose using the same product inventory order as JavaThreadsIterator.
    int first = -1;
    MutatorManager::Instance().VisitAllMutators([&](Mutator& owner) {
        for (int i = 0; i < 2; ++i) {
            if (&owner == state.owner[i].load() && first == -1) { first = i; }
        }
    });
    Mutator* last = state.owner[1 - first].load();
    last->MutatorLock();
    state.refillOwner.store(first, std::memory_order_release);
    state.epoch.store(StackWatermark::epoch_id(), std::memory_order_release);
    std::thread roots([&] { ZMark::VisitMinorRoots(); });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!state.refilled.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::yield();
    }
    const bool overlapped = state.refilled.load(std::memory_order_acquire);
    last->MutatorUnlock();
    roots.join();
    TLABStatistics retired;
    for (auto& owner : state.owner) { retired.Update(owner.load()->GetStackWatermark().stats()); }
    // A fresh thread's initial size consumes the published worker totals.
    // Both allocating owners have real allocation history; no history setter.
    const size_t initial = initialTLABSize();
    state.published.store(true, std::memory_order_release);
    a.join();
    b.join();
    std::fprintf(stderr, "TLAB_SNAPSHOT_TARGET executed=1 overlap=%d retired=%zu threads=%zu pending=%zu initial=%zu before_publication=%zu\n",
                 overlapped, retired.allocatedSize, retired.allocatingThreads, state.pending.allocatedSize, initial, beforePublication);
    GC_EXPECT_TRUE(overlapped);
    GC_EXPECT_TRUE(retired.allocatedSize > 0 && retired.allocatingThreads == 2);
    GC_EXPECT_TRUE(state.pending.allocatedSize > 0);
    // threadLocalAllocBuffer.cpp:324 seeds the averages at startup. Test
    // the published history's observable effect, not a reconstructed average.
    GC_EXPECT_TRUE(initial > beforePublication);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_RUNTIME_OTHER_VM_TEST(TLABSnapshot, RootPublicationPreservesLaterRefills)
{
    CheckRootPublicationPreservesLaterRefills(1);
}

GC_RUNTIME_OTHER_VM_TEST(TLABSnapshot, ParallelRootPublicationPreservesLaterRefills)
{
    CheckRootPublicationPreservesLaterRefills(2);
}

#endif

#if defined(__linux__)
// Exercise the scheduler's actual bind/resume entry on two OS workers. The
// first worker stays alive until the second has resumed the parked owner.
GC_RUNTIME_OTHER_VM_TEST(TLABOwnership, ResumeOnAnotherWorkerKeepsBuffer)
{
    RuntimeParam param{};
    param.heapParam.heapSize = 512 * 1024;
    param.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    TypeInfo* type = TLABTestType();
    std::atomic<Mutator*> parked{nullptr};
    std::atomic<bool> complete{false};
    AllocBuffer* before = nullptr;
    AllocBuffer* after = nullptr;
    uintptr_t allocated = 0;
    std::thread source([&] {
        auto& manager = MutatorManager::Instance();
        Mutator* owner = manager.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
        owner->DoLeaveSaferegion();
        (void)MCC_NewObject(type, 4096);
        before = owner->tlab();
        owner->PreparedToPark(nullptr, nullptr);
        manager.UnbindMutator(*owner);
        parked.store(owner, std::memory_order_release);
        while (!complete.load(std::memory_order_acquire)) { std::this_thread::yield(); }
        manager.UnregisterMarkFlushThread(ThreadLocal::GetThreadLocalData());
    });
    std::thread destination([&] {
        while (parked.load(std::memory_order_acquire) == nullptr) { std::this_thread::yield(); }
        auto* owner = parked.load();
        auto& manager = MutatorManager::Instance();
        manager.BindMutator(*owner);
        owner->PreparedToRun(ThreadLocal::GetThreadLocalData());
        after = AllocBuffer::GetAllocBuffer();
        allocated = reinterpret_cast<uintptr_t>(MCC_NewObject(type, 4096));
        owner->DoEnterSaferegion();
        manager.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
        complete.store(true, std::memory_order_release);
    });
    source.join();
    destination.join();
    std::fprintf(stderr, "TLAB_MIGRATION_TARGET executed=1 before=%p after=%p allocated=%#zx\n", before, after, allocated);
    GC_EXPECT_TRUE(before == after && allocated != 0);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}
#endif

#if defined(__linux__)
#include <climits>
#include "waitqueue.h"
namespace {
struct ParkedTLABCase {
    TypeInfo* type;
    Waitqueue release{};
    std::atomic<bool> parked{false}, ready{false}, flipped{false}, refilled{false}, rootsDone{false}, finish{false};
    size_t before = 0;
    size_t after = 0;
    Mutator* parkedOwner = nullptr;
    size_t parkedBefore = 0;
};
bool ParkedTLABReleased(void* value) { return static_cast<ParkedTLABCase*>(value)->finish.load(); }
void* ParkOldTLABOwner(void* value)
{
    auto& state = *static_cast<ParkedTLABCase*>(value);
    (void)MCC_NewObject(state.type, 4096);
    state.parkedOwner = Mutator::GetMutator();
    state.parkedBefore = state.parkedOwner->tlab()->TLABSize();
    state.parked.store(true, std::memory_order_release);
    WaitqueuePark(&state.release, LLONG_MAX, ParkedTLABReleased, &state, false);
    return nullptr;
}
void* RunNewTLABOwner(void* value)
{
    auto& state = *static_cast<ParkedTLABCase*>(value);
    while (!state.parked.load(std::memory_order_acquire)) { CJ_CJThreadResched(); }
    auto* owner = Mutator::GetMutator();
    (void)MCC_NewObject(state.type, 4096);
    owner->DoEnterSaferegion();
    state.ready.store(true, std::memory_order_release);
    while (!state.flipped.load(std::memory_order_acquire)) { std::this_thread::yield(); }
    owner->DoLeaveSaferegion(); // Process this owner's new epoch before refill.
    (void)MCC_NewObject(state.type, 4096);
    state.before = AllocBuffer::GetAllocBuffer()->TLABSize();
    owner->DoEnterSaferegion();
    state.refilled.store(true, std::memory_order_release);
    while (!state.rootsDone.load(std::memory_order_acquire)) { std::this_thread::yield(); }
    state.after = AllocBuffer::GetAllocBuffer()->TLABSize();
    owner->DoLeaveSaferegion();
    state.finish.store(true, std::memory_order_release);
    WaitqueueWakeAll(&state.release, nullptr, nullptr);
    return nullptr;
}
}
GC_RUNTIME_OTHER_VM_TEST(TLABOwnership, ParkedRootDoesNotRetireRunningOwner)
{
    RuntimeParam param{};
    param.heapParam.heapSize = 512 * 1024;
    param.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    ParkedTLABCase state{TLABTestType()};
    GC_EXPECT_EQ(WaitqueueNew(&state.release), 0);
    auto first = RunCJTask(ParkOldTLABOwner, &state);
    auto second = RunCJTask(RunNewTLABOwner, &state);
    while (!state.ready.load(std::memory_order_acquire)) { std::this_thread::yield(); }
    auto& young = Heap::GetHeap().young();
    young.pause_mark_start();
    state.flipped.store(true, std::memory_order_release);
    while (!state.refilled.load(std::memory_order_acquire)) { std::this_thread::yield(); }
    ZMark::VisitMinorRoots();
    const size_t parkedAfter = state.parkedOwner->tlab()->TLABSize();
    state.rootsDone.store(true, std::memory_order_release);
    void* result = nullptr;
    GC_EXPECT_EQ(GetTaskRet(first, &result), E_OK);
    GC_EXPECT_EQ(GetTaskRet(second, &result), E_OK);
    ReleaseHandle(first);
    ReleaseHandle(second);
    WaitqueueDelete(&state.release);
    std::fprintf(stderr, "TLAB_PARKED_OWNER_TARGET executed=1 before=%zu after=%zu parked_before=%zu parked_after=%zu\n",
                 state.before, state.after, state.parkedBefore, parkedAfter);
    GC_EXPECT_TRUE(state.before > 0 && state.after == state.before && state.parkedBefore > 0 && parkedAfter == 0);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}
#endif

#if defined(__linux__)
namespace {
bool WaitForSMR(const std::function<bool()>& done)
{
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!done() && std::chrono::steady_clock::now() < end) { std::this_thread::yield(); }
    return done();
}
struct ThreadSnapshotCase {
    TypeInfo* type;
    std::atomic<Mutator*> owner[2]{};
    std::atomic<BaseObject*> marker{nullptr};
    std::atomic<bool> exitTarget{false};
    std::atomic<bool> exited{false};
    std::atomic<bool> finish{false};
    std::atomic<pid_t> targetTid{0};
};
void SnapshotExitOwner(ThreadSnapshotCase& state, unsigned index)
{
    auto& manager = MutatorManager::Instance();
    auto* owner = manager.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    owner->DoLeaveSaferegion();
    BaseObject* object = nullptr;
    for (unsigned i = 0; i < 128; ++i) { object = reinterpret_cast<BaseObject*>(MCC_NewObject(state.type, 4096)); }
    const size_t mark = owner->NativeFrameRootCount();
    owner->AddNativeFrameRoot(object);
    owner->DoEnterSaferegion();
    if (index == 0) { state.marker.store(object, std::memory_order_release); }
    else { state.targetTid.store(static_cast<pid_t>(syscall(SYS_gettid))); }
    state.owner[index].store(owner, std::memory_order_release);
    while (!(index == 1 ? state.exitTarget.load() : state.finish.load())) { std::this_thread::yield(); }
    owner->PopNativeFrameRootsTo(mark);
    manager.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    if (index == 1) { state.exited.store(true, std::memory_order_release); }
}

void CheckConcurrentRootSnapshot(bool exitDuringRoots, bool nested = false)
{
    RuntimeParam param{};
    param.heapParam.heapSize = 512 * 1024;
    param.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    ThreadSnapshotCase state{TLABTestType()};
    std::thread first([&] { SnapshotExitOwner(state, 0); });
    GC_EXPECT_TRUE(WaitForSMR([&] { return state.owner[0].load() != nullptr; }));
    std::thread target([&] { SnapshotExitOwner(state, 1); });
    GC_EXPECT_TRUE(WaitForSMR([&] { return state.owner[1].load() != nullptr; }));
    Mutator* identity = state.owner[1].load();
    auto& young = Heap::GetHeap().young();
    young.Workers()->set_active_workers(1);
    young.pause_mark_start();
    const uint32_t epoch = StackWatermark::epoch_id();
    std::atomic<SMRThread*> rootExecutor{nullptr};
    std::atomic<bool> releaseExecutor{false};
    // Hold an existing watermark lock across the root task's snapshot lifetime.
    // Its published executor hazard proves the product handle has been acquired.
    auto& blockedWatermark = state.owner[0].load()->GetStackWatermark();
    blockedWatermark.BeginGrowFlush();
    std::atomic<bool> innerDone{false};
    std::atomic<bool> releaseOuter{false};
    const auto consumeRoots = [&] { ZMark::VisitMinorRoots(); };
    std::thread roots([&] {
        SMRThread executor;
        rootExecutor.store(&executor, std::memory_order_release);
        if (nested) {
            ThreadsListHandle outer;
            consumeRoots();
            innerDone.store(true, std::memory_order_release);
            while (!releaseOuter.load(std::memory_order_acquire)) { std::this_thread::yield(); }
        } else {
            consumeRoots();
        }
        while (!releaseExecutor.load(std::memory_order_acquire)) { std::this_thread::yield(); }
    });
    const bool observed = WaitForSMR([&] {
        auto* executor = rootExecutor.load(std::memory_order_acquire);
        if (executor == nullptr) { return false; }
        const uintptr_t hazard = executor->hazard.load(std::memory_order_acquire);
        return hazard != 0 && (hazard & 1) == 0;
    });
    bool removed = false;
    bool exitSettled = false;
    if (exitDuringRoots && observed) {
        state.exitTarget.store(true, std::memory_order_release);
        removed = WaitForSMR([&] {
            ThreadsListHandle current;
            return !current.includes(identity);
        });
        // Observe the real exit's wait, or its completed return on the cut
        // arm. No sleep window, injected product hook, or thread pointer read.
        exitSettled = WaitForSMR([&] {
            if (state.exited.load(std::memory_order_acquire)) { return true; }
            std::ifstream status("/proc/self/task/" + std::to_string(state.targetTid.load()) + "/wchan");
            std::string where;
            status >> where;
            return where.find("futex") != std::string::npos;
        });
    }
    bool retained = false;
    bool statsPreserved = !exitDuringRoots;
    size_t allocated = 0;
    // The blocked root worker remains inside the product's old ThreadsListHandle.
    // A fresh thread list intentionally excludes the removed identity
    // (HotSpot runtime/threads.cpp:238-262). Observe its protected state, and
    // do not dereference it if the exit already returned on a broken SO.
    retained = observed && !state.exited.load(std::memory_order_acquire);
    if (retained && exitDuringRoots) {
        allocated = identity->GetStackWatermark().stats().allocatedSize;
        statsPreserved = identity->GetStackWatermark().IsDone(epoch) && allocated > 0;
    }
    std::fprintf(stderr, "THREAD_SNAPSHOT_LIFETIME_TARGET executed=1 exit=%d observed=%d removed=%d settled=%d retained=%d stats=%d allocated=%zu returned=%d\n",
                 exitDuringRoots, observed, removed, exitSettled, retained, statsPreserved, allocated, state.exited.load());
    // On a broken SO do not resume a consumer whose input object was reclaimed.
    // The explicit target assertion is the verdict; cleanup cannot hide it.
    try {
        GC_EXPECT_TRUE(observed && retained && statsPreserved &&
                       (!exitDuringRoots || (removed && exitSettled && !state.exited.load())));
    } catch (const std::exception& error) {
        std::fprintf(stderr, "THREAD_SNAPSHOT_LIFETIME_ASSERT_FAIL %s\n", error.what());
        std::fflush(stderr);
        _exit(1);
    }
    blockedWatermark.EndGrowFlush();
    if (nested) {
        const bool consumed = WaitForSMR([&] { return innerDone.load(std::memory_order_acquire); });
        // Give the exit thread a definite chance to report premature completion,
        // or observe it still sleeping in the product's deletion wait.
        const bool settled = WaitForSMR([&] {
            if (state.exited.load()) { return true; }
            std::ifstream status("/proc/self/task/" + std::to_string(state.targetTid.load()) + "/wchan");
            std::string where;
            status >> where;
            return where.find("futex") != std::string::npos;
        });
        const bool outerRetained = !state.exited.load(std::memory_order_acquire) &&
            identity->GetStackWatermark().IsDone(epoch) &&
            identity->GetStackWatermark().stats().allocatedSize == allocated;
        std::fprintf(stderr, "THREAD_SNAPSHOT_NESTED_TARGET executed=1 consumed=%d settled=%d retained=%d returned=%d\n",
                     consumed, settled, outerRetained, state.exited.load());
        try {
            GC_EXPECT_TRUE(consumed && settled && outerRetained && !state.exited.load());
        } catch (const std::exception& error) {
            std::fprintf(stderr, "THREAD_SNAPSHOT_NESTED_ASSERT_FAIL %s\n", error.what());
            std::fflush(stderr);
            _exit(1);
        }
        releaseOuter.store(true, std::memory_order_release);
    }
    releaseExecutor.store(true, std::memory_order_release);
    roots.join();
    state.finish.store(true, std::memory_order_release);
    state.exitTarget.store(true, std::memory_order_release);
    first.join();
    target.join();
    bool stillRegistered = false;
    ThreadGCData::VisitOwners([&](ThreadGCData&, Mutator* owner, ThreadLocalData*) {
        stillRegistered |= owner == identity;
    });
    std::fprintf(stderr, "THREAD_SNAPSHOT_RECLAIM_TARGET executed=1 returned=%d registered=%d\n",
                 state.exited.load(), stillRegistered);
    GC_EXPECT_TRUE(state.exited.load() && !stillRegistered);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}
}
GC_RUNTIME_OTHER_VM_TEST(ThreadSnapshot, ExitBeforeYoungRootConsumption)
{
    CheckConcurrentRootSnapshot(true);
}
GC_RUNTIME_OTHER_VM_TEST(ThreadSnapshot, LiveYoungRootConsumption)
{
    CheckConcurrentRootSnapshot(false);
}
GC_RUNTIME_OTHER_VM_TEST(ThreadSnapshot, NestedHandleOutlivesYoungRootTask)
{
    CheckConcurrentRootSnapshot(true, true);
}
#endif

#if defined(__linux__)
namespace {
// Opaque product scheduler interfaces declared in inner/cjthread.h. Keep
// scheduler-private storage out of the test executable.
extern "C" struct CJThread* CJThreadBuild(ScheduleHandle, const CJThreadAttr*, CJThreadFunc,
                                         const void*, unsigned int, CJThreadCreateSource, uintptr_t);
extern "C" void CJ_CJThreadFree(struct CJThread*, bool);
struct CancelledThreadCase {
    bool created = false;
    bool registered = false;
    bool removed = false;
    CJThreadHandle cleanupTask = nullptr;
};
void* EmptySnapshotTask(void*) { return nullptr; }
void* NeverScheduledSnapshotTask(void*, unsigned int) { return nullptr; }
// threads.cpp:1089-1114: the destructor of an unstarted carrier enters the
// same pause-exclusive removal transaction as a regular exit.
struct ExcludedFreeCase {
    bool waitInSaferegion = false;
    std::atomic<bool> ready{false};
    std::atomic<bool> proceed{false};
    std::atomic<bool> freeStarted{false};
    std::atomic<bool> freeDone{false};
    std::atomic<CJThread*> carrier{nullptr};
    std::atomic<Mutator*> identity{nullptr};
};
void* ExcludedFreeTask(void* value)
{
    auto& state = *static_cast<ExcludedFreeCase*>(value);
    CJThreadAttr attr;
    CJThreadAttrInit(&attr);
    CJThread* carrier = CJThreadBuild(reinterpret_cast<ScheduleHandle>(ThreadLocal::GetSchedule()), &attr,
                                      NeverScheduledSnapshotTask, nullptr, 0, CJTHREAD_CREATE_SOURCE_DEFAULT,
                                      ZPointerStoreGoodMask);
    state.carrier.store(carrier, std::memory_order_release);
    if (carrier != nullptr) {
        ThreadsListHandle list;
        for (size_t i = 0; i < list.length(); ++i) {
            if (list.thread_at(i)->GetCjthreadPtr() == carrier) {
                state.identity.store(list.thread_at(i), std::memory_order_release);
                break;
            }
        }
    }
    if (state.waitInSaferegion) { (void)Mutator::GetMutator()->EnterSaferegion(false); }
    state.ready.store(true, std::memory_order_release);
    while (!state.proceed.load(std::memory_order_acquire)) { std::this_thread::yield(); }
    state.freeStarted.store(true, std::memory_order_release);
    CJ_CJThreadFree(carrier, true);
    state.freeDone.store(true, std::memory_order_release);
    if (state.waitInSaferegion) { (void)Mutator::GetMutator()->LeaveSaferegion(); }
    return nullptr;
}
void* CancelBuiltSnapshotTask(void* value)
{
    auto& state = *static_cast<CancelledThreadCase*>(value);
    CJThreadAttr attr;
    CJThreadAttrInit(&attr);
    // Use the same product construction and recycling entries as the
    // enqueue-failure branch in CJThreadNew; no Mutator is manufactured here.
    auto* carrier = CJThreadBuild(reinterpret_cast<ScheduleHandle>(ThreadLocal::GetSchedule()), &attr, NeverScheduledSnapshotTask,
                                 nullptr, 0, CJTHREAD_CREATE_SOURCE_DEFAULT, ZPointerStoreGoodMask);
    state.created = carrier != nullptr;
    if (carrier == nullptr) { return nullptr; }
    Mutator* identity = nullptr;
    {
        ThreadsListHandle list;
        for (size_t i = 0; i < list.length(); ++i) {
            if (list.thread_at(i)->GetCjthreadPtr() == carrier) { identity = list.thread_at(i); }
        }
        state.registered = identity != nullptr;
    }
    CJ_CJThreadFree(carrier, true);
    {
        ThreadsListHandle list;
        state.removed = !list.includes(identity);
    }
    // Run a real task on the reusable carrier so the scheduling state also
    // follows its normal completion path before shutting down the runtime.
    state.cleanupTask = RunCJTask(EmptySnapshotTask, nullptr);
    return nullptr;
}
}
GC_RUNTIME_OTHER_VM_TEST(ThreadSnapshot, UnstartedCarrierReleasesIdentity)
{
    RuntimeParam param{};
    param.heapParam.heapSize = 512 * 1024;
    param.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    CancelledThreadCase state;
    auto task = RunCJTask(CancelBuiltSnapshotTask, &state);
    void* result = nullptr;
    GC_EXPECT_EQ(GetTaskRet(task, &result), E_OK);
    ReleaseHandle(task);
    if (state.cleanupTask != nullptr) {
        GC_EXPECT_EQ(GetTaskRet(state.cleanupTask, &result), E_OK);
        ReleaseHandle(state.cleanupTask);
    }
    std::fprintf(stderr, "THREAD_SNAPSHOT_CANCEL_TARGET executed=1 created=%d registered=%d removed=%d\n",
                 state.created, state.registered, state.removed);
    GC_EXPECT_TRUE(state.created && state.registered && state.removed);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

// threads.cpp:1089-1114: while a pause holds the safepoint-exclusive lock,
// the unstarted-carrier destructor cannot complete its removal; once the
// pause releases it, the identity leaves the thread list.
static void CheckUnstartedCarrierFreeLock(bool exclusive)
{
    RuntimeParam param{};
    param.heapParam.heapSize = 512 * 1024;
    param.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    ExcludedFreeCase state;
    auto task = RunCJTask(ExcludedFreeTask, &state);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!state.ready.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    auto& manager = MutatorManager::Instance();
    if (exclusive) {
        manager.MutatorManagementWLock();
    } else {
        manager.MutatorManagementRLock();
    }
    state.proceed.store(true, std::memory_order_release);
    while (!state.freeStarted.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    // The exclusive arm must block removal. The shared arm must let it
    // finish while the other reader still holds the lock.
    if (exclusive) {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
    } else {
        while (!state.freeDone.load(std::memory_order_acquire) &&
               std::chrono::steady_clock::now() < deadline) {
            std::this_thread::yield();
        }
    }
    const bool doneWhileLocked = state.freeDone.load(std::memory_order_acquire);
    if (exclusive) {
        manager.MutatorManagementWUnlock();
    } else {
        manager.MutatorManagementRUnlock();
    }
    void* result = nullptr;
    GC_EXPECT_EQ(GetTaskRet(task, &result), E_OK);
    ReleaseHandle(task);
    bool removed = false;
    {
        ThreadsListHandle list;
        removed = state.identity.load() != nullptr && !list.includes(state.identity.load());
    }
    std::fprintf(stderr,
                 "THREAD_SNAPSHOT_FREE_EXCLUSION executed=1 exclusive=%d ready=%d started=%d done_while_locked=%d removed=%d\n",
                 exclusive, state.ready.load(), state.freeStarted.load(), doneWhileLocked, removed);
    GC_EXPECT_TRUE(state.ready.load());
    GC_EXPECT_TRUE(state.freeStarted.load());
    GC_EXPECT_EQ(doneWhileLocked, !exclusive);
    GC_EXPECT_TRUE(removed);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_RUNTIME_OTHER_VM_TEST(ThreadSnapshot, UnstartedCarrierFreeExcludesPauseLock)
{
    CheckUnstartedCarrierFreeLock(true);
}

GC_RUNTIME_OTHER_VM_TEST(ThreadSnapshot, UnstartedCarrierFreeCanOverlapReader)
{
    CheckUnstartedCarrierFreeLock(false);
}
// javaThread.cpp:898 + threads.cpp:1090-1114: failed-attach removal and
// the actual mark-end safepoint share the same exclusion protocol.
GC_RUNTIME_OTHER_VM_TEST(ThreadSnapshot, UnstartedCarrierFreeExcludesMarkEnd)
{
    RuntimeParam param{};
    param.heapParam.heapSize = 512 * 1024;
    param.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    auto& young = Heap::GetHeap().young();
    young.Workers()->set_active_workers(1);
    young.pause_mark_start();
    ExcludedFreeCase state;
    state.waitInSaferegion = true;
    auto task = RunCJTask(ExcludedFreeTask, &state);
    auto waitFor = [](auto pred) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!pred() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return pred();
    };
    const bool ready = waitFor([&] { return state.ready.load(std::memory_order_acquire); });
    bool stopped = false;
    bool markEndCalled = false;
    bool doneDuringPause = false;
    bool started = false;
    bool registeredDuringPause = false;
    std::thread pause([&] {
        ThreadLocal::SetThreadType(ThreadType::GC_THREAD);
        ScopedStopTheWorld stw("unstarted carrier young mark-end", false);
        stopped = MutatorManager::Instance().WorldStopped();
        const bool ended = young.mark_end();
        markEndCalled = true;
        state.proceed.store(true, std::memory_order_release);
        started = waitFor([&] { return state.freeStarted.load(std::memory_order_acquire); });
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        doneDuringPause = state.freeDone.load(std::memory_order_acquire);
        ThreadsListHandle list;
        registeredDuringPause = list.includes(state.identity.load());
        std::fprintf(stderr, "UNSTARTED_MARK_END_PAUSE stopped=%d mark_end=%d started=%d done=%d registered=%d\n",
                     stopped, ended, started, doneDuringPause, registeredDuringPause);
    });
    pause.join();
    void* result = nullptr;
    GC_EXPECT_EQ(GetTaskRet(task, &result), E_OK);
    ReleaseHandle(task);
    bool removed = false;
    {
        ThreadsListHandle list;
        removed = state.identity.load() != nullptr && !list.includes(state.identity.load());
    }
    std::fprintf(stderr, "UNSTARTED_MARK_END_TARGET executed=1 ready=%d stopped=%d called=%d started=%d done_during_pause=%d retained=%d removed=%d\n",
                 ready, stopped, markEndCalled, started, doneDuringPause, registeredDuringPause, removed);
    GC_EXPECT_TRUE(ready && stopped && markEndCalled && started);
    GC_EXPECT_FALSE(doneDuringPause);
    GC_EXPECT_TRUE(registeredDuringPause);
    GC_EXPECT_TRUE(state.freeDone.load() && removed);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

#endif

#if defined(__linux__)
namespace {
struct TailMarkCase {
    TypeInfo* type;
    std::atomic<uintptr_t> object{0};
    std::atomic<uintptr_t> tail{0};
    std::atomic<uintptr_t> bound{0};
    std::atomic<bool> allocated{false};
    std::atomic<bool> retire{false};
    std::atomic<bool> retired{false};
    std::atomic<bool> release{false};
};
void TailMarkOwner(TailMarkCase& state)
{
    auto& manager = MutatorManager::Instance();
    Mutator* owner = manager.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    owner->DoLeaveSaferegion();
    BaseObject* obj = reinterpret_cast<BaseObject*>(MCC_NewObject(state.type, 4096));
    AllocBuffer* buffer = AllocBuffer::GetAllocBuffer();
    uintptr_t words[3];
    std::memcpy(words, buffer, sizeof(words));
    state.object.store(reinterpret_cast<uintptr_t>(obj), std::memory_order_release);
    state.tail.store(words[0], std::memory_order_release);
    state.bound.store(words[1], std::memory_order_release);
    owner->DoEnterSaferegion();
    state.allocated.store(true, std::memory_order_release);
    while (!state.retire.load(std::memory_order_acquire)) { std::this_thread::yield(); }
    // threadLocalAllocBuffer.cpp:130-158: the owner retires its own buffer
    // (ZGC zThreadLocalAllocBuffer.cpp:60-67: retire_for_thread reaches the
    // owning thread's TLAB). The tail span becomes a filler object.
    owner->DoLeaveSaferegion();
    AllocBuffer::GetAllocBuffer()->RetireTLAB(true);
    owner->DoEnterSaferegion();
    state.retired.store(true, std::memory_order_release);
    while (!state.release.load(std::memory_order_acquire)) { std::this_thread::yield(); }
    manager.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
}
}

// #826: the NW256 crash consumer chain. A slot naming the TLAB tail reaches
// the real mark consumer ZMark::MarkAndFollow (zMark.cpp:620-634; the crash
// instruction was GetSize+0x12 reading TypeInfo+8 on a zero head). After the
// retire above the tail is a filler with a valid header, so the same entry
// must complete. Red arm: revert the retire coverage and the tail stays raw,
// so this faults with the original signature (see the #822 report evidence).
GC_RUNTIME_OTHER_VM_TEST(TLABTail, RetiredTailSurvivesMarkEntry)
{
    RuntimeParam param{};
    param.heapParam.heapSize = 512 * 1024;
    param.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    TailMarkCase state{TLABTestType()};
    std::thread worker([&] { TailMarkOwner(state); });
    while (!state.allocated.load(std::memory_order_acquire)) { std::this_thread::yield(); }
    auto& young = Heap::GetHeap().young();
    young.Workers()->set_active_workers(1);
    young.pause_mark_start();
    state.retire.store(true, std::memory_order_release);
    while (!state.retired.load(std::memory_order_acquire)) { std::this_thread::yield(); }
    const uintptr_t tail = state.tail.load(std::memory_order_acquire);
    const uintptr_t bound = state.bound.load(std::memory_order_acquire);
    GC_EXPECT_TRUE(tail != 0 && bound > tail);
    BaseObject* tailObj = reinterpret_cast<BaseObject*>(tail);
    GC_EXPECT_TRUE(CollectedHeap::is_filler_object(tailObj));
    BaseObject* obj = reinterpret_cast<BaseObject*>(state.object.load(std::memory_order_acquire));
    // Positive control: the live object takes the same entry without faulting.
    { MarkConsumerFixture consumer; consumer.Consume(MarkStackEntry(untype(ZAddress::offset(from_object(obj))), true, true, false, false)); consumer.context.Cache().Flush(); }
    // Target: the retired tail filler through the same consumer.
    { MarkConsumerFixture consumer; consumer.Consume(MarkStackEntry(untype(ZAddress::offset(from_object(tailObj))), true, true, false, false)); consumer.context.Cache().Flush(); }
    std::fprintf(stderr, "TLAB_TAIL_TARGET executed=1 tail=%#zx bound=%#zx tail_size=%zu obj_size=%zu\n",
                 tail, bound, tailObj->GetSize(), obj->GetSize());
    state.release.store(true, std::memory_order_release);
    worker.join();
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}
#endif

#if defined(__linux__)
// HotSpot memAllocator.cpp:288-291,335-345: a size-rejected refill falls
// through to real outside-TLAB allocation. Heap capacity remains available.
GC_RUNTIME_OTHER_VM_TEST(TLABRefill, FailureFallsBackOutsideTLAB)
{
    RuntimeParam param{};
    param.heapParam.heapSize = 64 * 1024;
    param.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    Heap& heap = Heap::GetHeap();
    auto& threads = MutatorManager::Instance();
    Mutator* owner = threads.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    cpu_set_t saved;
    cpu_set_t selected;
    GC_EXPECT_EQ(sched_getaffinity(0, sizeof(saved), &saved), 0);
    CPU_ZERO(&selected);
    CPU_SET(sched_getcpu(), &selected);
    GC_EXPECT_EQ(sched_setaffinity(0, sizeof(selected), &selected), 0);
    bool success = false;
    {
        ScopedObjectAccess access;
        AllocBuffer* buffer = owner->tlab();
        buffer->RetireTLAB(false);
        constexpr size_t chunk = 4096;
        constexpr size_t tail = chunk;
        constexpr size_t bytes = 2 * chunk;
        auto& allocator = heap.object_allocator();
        TypeInfo* fillerType = TLABTestType(); // 4096-byte ordinary objects
        auto fill = [&] {
            const uintptr_t address = allocator.alloc(chunk);
            GC_EXPECT_TRUE(address != 0);
            std::memset(reinterpret_cast<void*>(address), 0, chunk);
            reinterpret_cast<BaseObject*>(address)->SetClassInfo(fillerType);
            return address;
        };
        ZPage* page = Heap::page(to_zaddress_unsafe(fill()));
        while (page->remaining() > tail) { (void)fill(); }
        const uintptr_t before = page->GetRegionAllocPtr();
        const size_t maximum = heap.unsafe_max_tlab_alloc();
        const size_t refill = buffer->ComputeTLABSize(bytes, maximum);
        alignas(TypeInfo) unsigned char storage[sizeof(TypeInfo)]{};
        auto* type = reinterpret_cast<TypeInfo*>(storage);
        type->SetType(TypeKind::TYPE_KIND_CLASS);
        type->SetInstanceSize(bytes - TYPEINFO_PTR_SIZE);
        TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(reinterpret_cast<uintptr_t>(storage), sizeof(storage));
        auto* object = MObject::NewObject(type, bytes, AllocType::MOVEABLE_OBJECT);
        const uintptr_t after = page->GetRegionAllocPtr();
        // The request exceeds the actual shared-page tail, so the product
        // computes no refill; the successful object must be outside the TLAB.
        success = refill == 0 && maximum == tail && object != nullptr &&
                  Heap::page(to_zaddress_unsafe(reinterpret_cast<MAddress>(object))) != page && after == before &&
                  buffer->TLABSize() == 0;
        std::fprintf(stderr, "TLAB_REFILL_FALLBACK_TARGET executed=1 refill=%zu maximum=%zu request=%zu "
                     "object=%p before=%zx after=%zx tlab=%zu success=%d\n",
                     refill, maximum, bytes, static_cast<void*>(object), before, after, buffer->TLABSize(), success);
    }
    GC_EXPECT_EQ(sched_setaffinity(0, sizeof(saved), &saved), 0);
    threads.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    GC_EXPECT_TRUE(success);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}
#endif

#if defined(__linux__)
// memAllocator.cpp:273-286; threadLocalAllocBuffer.inline.hpp:90-97.
// Requests enter through the object allocator; only the compiler's existing
// three-word TLAB ABI is read to observe the returned product state.
namespace {
void CheckTLABWasteLimit(bool excessive)
{
    RuntimeParam param{};
    param.heapParam.heapSize = 64 * 1024;
    param.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    auto& threads = MutatorManager::Instance();
    Mutator* owner = threads.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    bool retained = false;
    bool refilled = false;
    bool statistics = false;
    {
        ScopedObjectAccess access;
        AllocBuffer* buffer = owner->tlab();
        alignas(TypeInfo) unsigned char storage[4][sizeof(TypeInfo)]{};
        TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(
            reinterpret_cast<uintptr_t>(storage), sizeof(storage));
        auto allocate = [&](size_t index, size_t bytes) {
            auto* type = reinterpret_cast<TypeInfo*>(storage[index]);
            type->SetType(TypeKind::TYPE_KIND_CLASS);
            type->SetInstanceSize(bytes - TYPEINFO_PTR_SIZE);
            return reinterpret_cast<uintptr_t>(MObject::NewObject(type, bytes, AllocType::MOVEABLE_OBJECT));
        };
        const uintptr_t seed = allocate(0, 4096);
        uintptr_t bounds[3];
        std::memcpy(bounds, buffer, sizeof(bounds));
        const size_t initialLimit = buffer->RefillWasteLimit();
        const size_t tail = initialLimit + (excessive ? 8 : 0);
        // Construct the boundary with ordinary objects, never FillTLAB or a hook.
        GC_EXPECT_TRUE(seed != 0 && bounds[1] - bounds[0] > tail + 16);
        const uintptr_t fitting = allocate(1, bounds[1] - bounds[0] - tail);
        uintptr_t before[3];
        std::memcpy(before, buffer, sizeof(before));
        GC_EXPECT_TRUE(fitting == bounds[0] && before[1] - before[0] == tail);
        const size_t request = tail + 8;
        const uintptr_t outside = allocate(2, request);
        uintptr_t after[3];
        std::memcpy(after, buffer, sizeof(after));
        retained = !excessive || (outside != 0 && (outside < before[2] || outside >= before[1]) &&
                   std::memcmp(before, after, sizeof(before)) == 0 &&
                   buffer->RefillWasteLimit() == initialLimit + 4 * sizeof(uintptr_t));
        std::fprintf(stderr, "TLAB_RETAIN_TARGET executed=1 outside=%zx before=%zx,%zx,%zx "
                     "after=%zx,%zx,%zx limit=%zu next_limit=%zu retained=%d\n",
                     outside, before[0], before[1], before[2], after[0], after[1], after[2],
                     initialLimit, buffer->RefillWasteLimit(), retained);
        // The raised limit now permits retirement. Same request, real entry.
        const uintptr_t refill = excessive ? allocate(3, request) : outside;
        uintptr_t finalBounds[3];
        std::memcpy(finalBounds, buffer, sizeof(finalBounds));
        refilled = refill != 0 && finalBounds[2] == refill && finalBounds[2] != before[2] &&
                   buffer->RefillWasteLimit() == initialLimit;
        buffer->RetireTLAB(true);
        TLABStatistics total;
        buffer->AccumulateTLABStatistics(total, 0, 1);
        TLABStatistics reset;
        buffer->AccumulateTLABStatistics(reset, 0, 1);
        statistics = total.slowAllocations == (excessive ? 1u : 0u) && total.refills == 2 &&
                     total.refillWaste == tail && reset.slowAllocations == 0;
        std::fprintf(stderr, "TLAB_REFILL_LIMIT_TARGET executed=1 refill=%zx start=%zx refilled=%d "
                     "slow=%zu refills=%zu waste=%zu reset_slow=%zu statistics=%d\n",
                     refill, finalBounds[2], refilled, total.slowAllocations, total.refills,
                     total.refillWaste, reset.slowAllocations, statistics);
    }
    threads.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    GC_EXPECT_TRUE(retained);
    GC_EXPECT_TRUE(refilled);
    GC_EXPECT_TRUE(statistics);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}
} // namespace
GC_RUNTIME_OTHER_VM_TEST(TLABRefill, RetainsUsefulTailAndRaisesWasteLimit)
{
    CheckTLABWasteLimit(true);
}
GC_RUNTIME_OTHER_VM_TEST(TLABRefill, WasteLimitEqualityRefills)
{
    CheckTLABWasteLimit(false);
}
#endif

#if defined(__linux__)
namespace {
class CountCarrier final : public HandshakeClosure {
public:
    explicit CountCarrier(Mutator* owner) : HandshakeClosure("count carrier incarnation"), target(owner) {}
    void do_thread(Mutator* thread) override { if (thread == target) { ++calls; } }
    Mutator* target;
    std::atomic<unsigned> calls{0};
};

struct CarrierCycle {
    Mutator* first = nullptr;
    Mutator* second = nullptr;
    uint64_t generation = 0;
    bool duringMark = false;
    std::unique_ptr<CountCarrier> previous;
    std::unique_ptr<HandshakeOperation> stale;
    bool parked = false;
    bool clean = false;
    bool hidden = false;
    bool rearmed = false;
    bool handshake = false;
    bool root = false;
};

void* FirstCarrierTask(void* arg)
{
    auto& state = *static_cast<CarrierCycle*>(arg);
    auto* owner = Mutator::GetMutator();
    owner->SetManagedContext(false);
    state.first = owner;
    state.previous = std::make_unique<CountCarrier>(owner);
    state.stale = std::make_unique<HandshakeOperation>(state.previous.get(), owner);
    state.generation = owner->Incarnation();
    MCC_NewObject(TLABTestType(), 4096);
    return nullptr;
}
void* NextCarrierTask(void* arg)
{
    auto& state = *static_cast<CarrierCycle*>(arg);
    auto* owner = Mutator::GetMutator();
    state.second = owner;
    if (owner != state.first) { return nullptr; }
    owner->SetManagedContext(false);
    state.rearmed = !owner->IsGCDetached() && owner->Incarnation() > state.generation &&
        owner->GetGCData().storeGoodMask == ThreadGCData::PublishedMasks().storeGood;
    owner->GetHandshakeState().add_operation(state.stale.get());
    owner->GetHandshakeState().process_by_self();
    CountCarrier current(owner);
    Handshake::execute(&current);
    state.handshake = state.stale->is_completed() && current.calls.load() == 1;
    auto* type = TLABTestType();
    const size_t depth = owner->NativeFrameRootCount();
    auto* object = MCC_NewObject(type, 4096);
    auto* slot = owner->AddNativeFrameRoot(object);
    ConcurrentGCBreakpoints::RunToIdle();
    Heap::GetHeap().RequestGC(GC_REASON_YOUNG);
    auto* live = to_object(safe(slot->LoadPlain()));
    state.root = live != nullptr && live->GetTypeInfo() == type;
    owner->PopNativeFrameRootsTo(depth);
    return nullptr;
}
bool AwaitCarrierTask(CJTaskFunc task, void* state)
{
    auto handle = RunCJTask(task, state);
    if (!handle) { return false; }
    // Yield the only processor to the newly enqueued child. Returning to the
    // parent puts the completed child's carrier on this processor's free list.
    CJThreadResched();
    void* result = nullptr;
    const bool ok = GetTaskRet(handle, &result) == E_OK;
    ReleaseHandle(handle);
    return ok;
}
void* DriveCarrierCycle(void* arg)
{
    auto& state = *static_cast<CarrierCycle*>(arg);
    Mutator::GetMutator()->SetManagedContext(false);
    state.duringMark = ConcurrentGCBreakpoints::RunTo("BEFORE MARKING COMPLETED");
    if (!AwaitCarrierTask(FirstCarrierTask, &state)) { return nullptr; }
    {
        ThreadsListHandle list;
        if (!list.includes(state.first)) { return nullptr; }
        state.parked = state.first->IsGCDetached();
        auto& data = state.first->GetGCData();
        state.clean = data.storeBarrierBuffer->IsEmpty() && data.markStacks[0].IsEmpty() &&
            data.markStacks[1].IsEmpty() && state.first->tlab()->TLABSize() == 0;
    }
    Handshake::execute(state.previous.get());
    state.hidden = state.previous->calls.load() == 0;
    AwaitCarrierTask(NextCarrierTask, &state);
    state.handshake &= state.previous->calls.load() == 0;
    return nullptr;
}
}
GC_RUNTIME_OTHER_VM_TEST(CarrierLifecycle, ReuseAcrossCollectionAndHandshake)
{
    RuntimeParam param{};
    param.heapParam.heapSize = 512 * 1024;
    param.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    CarrierCycle state;
    ConcurrentGCBreakpoints::AcquireControl();
    auto task = RunCJTask(DriveCarrierCycle, &state);
    void* result = nullptr;
    GC_EXPECT_EQ(GetTaskRet(task, &result), E_OK);
    ReleaseHandle(task);
    ConcurrentGCBreakpoints::ReleaseControl();
    const bool same = state.first != nullptr && state.first == state.second;
    std::fprintf(stderr, "CARRIER_CYCLE same=%d parked=%d clean=%d hidden=%d rearmed=%d handshake=%d root=%d\n",
        same, state.parked, state.clean, state.hidden, state.rearmed, state.handshake, state.root);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
    GC_EXPECT_TRUE(state.duringMark && same && state.parked && state.clean && state.hidden && state.rearmed && state.handshake && state.root);
}

GC_RUNTIME_OTHER_VM_TEST(CarrierLifecycle, ShutdownRemovesParkedIdentity)
{
    RuntimeParam param{};
    param.heapParam.heapSize = 512 * 1024;
    param.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    CarrierCycle state;
    auto task = RunCJTask(FirstCarrierTask, &state);
    void* result = nullptr;
    GC_EXPECT_EQ(GetTaskRet(task, &result), E_OK);
    ReleaseHandle(task);
    {
        ThreadsListHandle before;
        GC_EXPECT_TRUE(before.includes(state.first) && state.first->IsGCDetached());
    }
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
    ThreadsListHandle after;
    GC_EXPECT_TRUE(!after.includes(state.first));
}
#endif

#if defined(__linux__)
namespace {
struct SingleSliceCase {
    Mutator* owner = nullptr;
    bool reused = false;
    size_t first = 0;
    size_t second = 0;
    bool grew = false;
};
void* AllocateSingleSlice(void* arg)
{
    auto& state = *static_cast<SingleSliceCase*>(arg);
    auto* owner = Mutator::GetMutator();
    owner->SetManagedContext(false);
    alignas(TypeInfo) static unsigned char storage[sizeof(TypeInfo)]{};
    auto* type = reinterpret_cast<TypeInfo*>(storage);
    type->SetType(TypeKind::TYPE_KIND_CLASS);
    type->SetInstanceSize(64 - TYPEINFO_PTR_SIZE);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(reinterpret_cast<uintptr_t>(storage), sizeof(storage));
    MCC_NewObject(type, 64);
    if (!state.owner) {
        state.owner = owner;
        state.first = owner->tlab()->TLABSize();
    } else {
        state.reused = state.owner == owner;
        state.second = owner->tlab()->TLABSize();
        for (size_t i = 0; i < 128; ++i) { MCC_NewObject(type, 64); }
        state.grew = owner->tlab()->TLABSize() > state.second;
    }
    return nullptr;
}
void* DriveSingleSlice(void* arg)
{
    auto& state = *static_cast<SingleSliceCase*>(arg);
    Mutator::GetMutator()->SetManagedContext(false);
    for (unsigned i = 0; i < 2; ++i) {
        if (!AwaitCarrierTask(AllocateSingleSlice, &state)) { break; }
    }
    return nullptr;
}
}
GC_RUNTIME_OTHER_VM_TEST(CarrierLifecycle, DetachRetiresAllocationBeforeOwnerDisappears)
{
    RuntimeParam param{};
    param.heapParam.heapSize = 512 * 1024;
    param.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    auto& manager = MutatorManager::Instance();
    auto* owner = manager.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    owner->DoLeaveSaferegion();
    MCC_NewObject(TLABTestType(), 64);
    LocalObjectAllocator::Instance().StartRegion(*owner, nullptr);
    const bool active = owner->tlab()->TLABSize() != 0 && owner->GetLocalObjectAllocatorData() != nullptr;
    manager.RemoveMutator(*owner);
    // The phase writer can now acquire the lock and skip this identity. No
    // destructor, logical-task reset or scheduler free has run at this point.
    const bool retired = owner->tlab()->TLABSize() == 0 && owner->GetLocalObjectAllocatorData() == nullptr;
    const bool detached = owner->IsGCDetached();
    manager.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
    std::fprintf(stderr, "DETACH_ALLOCATION active=%d detached=%d retired=%d\n", active, detached, retired);
    GC_EXPECT_TRUE(active && detached && retired);
}

GC_RUNTIME_OTHER_VM_TEST(CarrierLifecycle, SingleSliceDemandBoundsFirstRefill)
{
    RuntimeParam param{};
    param.heapParam.heapSize = 512 * 1024;
    param.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    SingleSliceCase state;
    auto task = RunCJTask(DriveSingleSlice, &state);
    void* result = nullptr;
    GC_EXPECT_EQ(GetTaskRet(task, &result), E_OK);
    ReleaseHandle(task);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
    std::fprintf(stderr, "CARRIER_SLICE first=%zu second=%zu grew=%d\n", state.first, state.second, state.grew);
    GC_EXPECT_TRUE(state.reused);
    GC_EXPECT_TRUE(state.second >= 64 && state.second < state.first && state.grew);
}
#endif

#if defined(__linux__) && defined(MRT_PRODUCT_TESTABLE_INTERNALS)
#include "Mutator/VMOperation.h"
#include "Heap/z/zJNICritical.hpp"
#include "gc_product_access_test.hpp"

namespace {
class HoldConcurrentVMOperation final : public VMOperation {
public:
    const char* name() const override { return "HoldConcurrentVMOperation"; }
    bool evaluate_at_safepoint() const override { return false; }
    void doit() override
    {
        entered.store(true);
        while (!release.load()) { std::this_thread::yield(); }
    }
    std::atomic<bool> entered{false};
    std::atomic<bool> release{false};
};

struct DelayedFlush {
    CarrierCycle carrier;
    HoldConcurrentVMOperation gate;
    std::atomic<bool> done{false};
    std::unique_ptr<HandshakeState> delayedQueue;
    std::unique_ptr<HandshakeOperation> delayedOperation;
    bool discarded = false;
    bool reused = false;
    bool seeded = false;
    bool drained = false;
};

void* EnqueueBeforeParking(void* arg)
{
    auto& state = *static_cast<DelayedFlush*>(arg);
    FirstCarrierTask(&state.carrier);
    // Use an independent queue so the exiting task cannot consume the entry
    // in an unrelated safepoint poll before the next logical task runs.
    state.delayedQueue = std::make_unique<HandshakeState>(state.carrier.first);
    state.delayedOperation = std::make_unique<HandshakeOperation>(state.carrier.previous.get(), nullptr);
    state.delayedQueue->add_operation(state.delayedOperation.get());
    return nullptr;
}

void* SeedReattachedCarrier(void* arg)
{
    auto& state = *static_cast<DelayedFlush*>(arg);
    auto* owner = Mutator::GetMutator();
    owner->SetManagedContext(false);
    state.delayedQueue->process_by_self();
    state.discarded = state.delayedOperation->is_completed() && state.carrier.previous->calls.load() == 0;
    state.reused = owner == state.carrier.first && owner->Incarnation() > state.carrier.generation;
    auto object = MCC_NewObject(TLABTestType(), 64);
    auto& stripes = Heap::GetHeap().young().Mark().Stripes();
    auto& stack = owner->GetGCData().markStacks[0];
    stack.Push(stripes, stripes.At(0), MarkStackEntry(untype(ZAddress::offset(from_object(object))),
                                                     true, true, true, false), false);
    state.seeded = !stack.IsEmpty();
    {
        ScopedEnterSaferegion safe(true);
        state.gate.release.store(true);
        while (!state.done.load()) { std::this_thread::yield(); }
        state.drained = stack.IsEmpty();
    }
    return nullptr;
}

void* DriveDelayedFlush(void* arg)
{
    auto& state = *static_cast<DelayedFlush*>(arg);
    Mutator::GetMutator()->SetManagedContext(false);
    if (!AwaitCarrierTask(EnqueueBeforeParking, &state)) { return nullptr; }
    std::thread blocker([&] { VMThread::execute(&state.gate); });
    while (!state.gate.entered.load()) { std::this_thread::yield(); }
    std::thread flush([&] {
        ZMark::FlushAllGenerations();
        state.done.store(true);
    });
    while (!VMThread::HasWaitingOperationNamed("ZMarkFlushStacks")) { std::this_thread::yield(); }
    AwaitCarrierTask(SeedReattachedCarrier, &state);
    state.gate.release.store(true);
    blocker.join();
    flush.join();
    return nullptr;
}

void* ExitWithRawDataHolds(void* arg)
{
    auto* owner = Mutator::GetMutator();
    owner->SetManagedContext(false);
    *static_cast<Mutator**>(arg) = owner;
    auto object = MCC_NewObject(TLABTestType(), 64);
    for (int i = 0; i <= Mutator::kRawDataSlots; ++i) {
        ZJNICritical::enter(*owner, reinterpret_cast<uintptr_t>(object));
    }
    return nullptr;
}

void* CheckParkedHolds(void* arg)
{
    Mutator::GetMutator()->SetManagedContext(false);
    Mutator* owner = nullptr;
    if (AwaitCarrierTask(ExitWithRawDataHolds, &owner)) {
        ThreadsListHandle list;
        *static_cast<bool*>(arg) = list.includes(owner) && owner->IsGCDetached() &&
            ZJNICritical::holds(*owner) == 0;
    }
    return nullptr;
}
}

GC_RUNTIME_OTHER_VM_TEST(CarrierLifecycle, GlobalFlushIncludesReattachBeforeVMOperation)
{
    RuntimeParam param{};
    param.heapParam.heapSize = 512 * 1024;
    param.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    DelayedFlush state;
    auto task = RunCJTask(DriveDelayedFlush, &state);
    void* result = nullptr;
    GC_EXPECT_EQ(GetTaskRet(task, &result), E_OK);
    ReleaseHandle(task);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
    GC_EXPECT_TRUE(state.reused);
    GC_EXPECT_TRUE(state.discarded);
    GC_EXPECT_TRUE(state.seeded);
    GC_EXPECT_TRUE(state.drained);
}

extern "C" void* CJ_CJThreadAndArgsMemAlloc();
extern "C" void CJ_CJThreadMemFree(void*);

GC_OTHER_VM_TEST(CarrierLifecycle, FreeBeforeDestructorHookRegistration)
{
    // This isolated scheduler has no runtime destructor hook installed.
    void* carrier = CJ_CJThreadAndArgsMemAlloc();
    GC_EXPECT_TRUE(carrier != nullptr);
    Mutator owner;
    owner.SetCjthreadPtr(carrier);
    MutatorManagerTest::ParkOnCarrier(owner);
    CJ_CJThreadMemFree(carrier);
    owner.SetCjthreadPtr(nullptr);
}

GC_RUNTIME_OTHER_VM_TEST(CarrierLifecycle, ParkRetiresRawDataSlotsAndOverflow)
{
    RuntimeParam param{};
    param.heapParam.heapSize = 512 * 1024;
    param.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    bool clean = false;
    auto task = RunCJTask(CheckParkedHolds, &clean);
    void* result = nullptr;
    GC_EXPECT_EQ(GetTaskRet(task, &result), E_OK);
    ReleaseHandle(task);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
    GC_EXPECT_TRUE(clean);
}
#endif

#if defined(__linux__)
namespace {
struct ReattachMasks {
    Mutator* owner = nullptr;
    uintptr_t parkedColor = 0;
    bool sameCarrier = false;
    bool phaseChanged = false;
    bool installed = false;
};

void* ObserveCarrierMasks(void* arg)
{
    auto& state = *static_cast<ReattachMasks*>(arg);
    auto* owner = Mutator::GetMutator();
    owner->SetManagedContext(false);
    const auto& data = owner->GetGCData();
    if (state.owner == nullptr) {
        state.owner = owner;
        state.parkedColor = data.storeGoodMask;
    } else {
        const auto phase = ThreadGCData::PublishedMasks();
        state.sameCarrier = state.owner == owner;
        state.phaseChanged = state.parkedColor != phase.storeGood;
        state.installed = data.loadGoodMask == phase.loadGood && data.loadBadMask == phase.loadBad &&
            data.markBadMask == phase.markBad && data.storeGoodMask == phase.storeGood &&
            data.storeBadMask == phase.storeBad;
    }
    return nullptr;
}

void* FlipWhileCarrierParked(void* arg)
{
    Mutator::GetMutator()->SetManagedContext(false);
    if (AwaitCarrierTask(ObserveCarrierMasks, arg)) {
        Heap::GetHeap().RequestGC(GC_REASON_YOUNG);
        AwaitCarrierTask(ObserveCarrierMasks, arg);
    }
    return nullptr;
}
}

GC_RUNTIME_OTHER_VM_TEST(CarrierLifecycle, ReattachInstallsPhaseAfterParkedCollection)
{
    RuntimeParam param{};
    param.heapParam.heapSize = 512 * 1024;
    param.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    ReattachMasks state;
    auto task = RunCJTask(FlipWhileCarrierParked, &state);
    void* result = nullptr;
    GC_EXPECT_EQ(GetTaskRet(task, &result), E_OK);
    ReleaseHandle(task);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
    GC_EXPECT_TRUE(state.sameCarrier);
    GC_EXPECT_TRUE(state.phaseChanged);
    GC_EXPECT_TRUE(state.installed);
}
#endif
