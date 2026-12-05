#include "gc_allocation_flags.hpp"
// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#include <exception>
#include <limits>
#include <future>
#include <chrono>
#include <thread>

#include "Heap/Allocator/CartesianTree.h"
#define private public
#include "Heap/z/zPageAllocator.hpp"
#include "Heap/z/zPhysicalMemoryManager.hpp"
#undef private
#include "Common/ScopedObjectAccess.h"
#include "Heap/z/zHeuristics.hpp"
#include "Heap/z/zVirtualMemoryManager.hpp"
#include "zunittest.hpp"
#include "Heap/z/zUncommitter.hpp"
#include "Heap/z/z_globals.hpp"
#include "Heap/z/zHeap.hpp"
#include "Mutator/ThreadLocal.h"
#include "Mutator/MutatorManager.h"
#include "CjScheduler.h"

extern "C" int CJ_ScheduleManagerInit();
#include "gc_unittest.hpp"

#include "gc_product_access_test.hpp"
#include "gc_capacity_objects.hpp"

namespace MapleRuntime {
struct UncommitterTestAccess {
    static ZPartition& Partition()
    {
        return *Heap::GetHeap().page_allocator().partitions.front();
    }
    static Uncommitter& Current() { return Partition().uncommitter; }
    static void StopAll()
    {
        Heap::GetHeap().page_allocator().StopUncommitters();
    }
    static void ResetCancel()
    {
        Uncommitter& worker = UncommitterTestAccess::Current();
        auto& regions = worker.partition.regionManager;
        std::lock_guard<std::mutex> guard(regions.pageAllocatorMutex);
        worker.ResetCycle();
        worker.stopped.store(false);
    }
    static bool Activate(Uncommitter& worker) { return worker.Activate(); }
    static size_t Budget(Uncommitter& worker) { return worker.toUncommit; }
    static size_t Uncommit(Uncommitter& worker) { return worker.Uncommit(); }
    static size_t ReleaseChunk(Uncommitter& worker, size_t keep, size_t budget)
    {
        return worker.ReleaseChunk(keep, budget);
    }
    static void SetBudget(Uncommitter& worker, size_t size) { worker.toUncommit = size; }
    static size_t Claimed() { return Partition().claimed; }
    static void Cancel()
    {
        auto& regions = Heap::GetHeap().page_allocator();
        std::lock_guard<std::mutex> guard(regions.pageAllocatorMutex);
        Current().Cancel();
    }
    static bool Canceled()
    {
        auto& regions = Heap::GetHeap().page_allocator();
        std::lock_guard<std::mutex> guard(regions.pageAllocatorMutex);
        return UncommitterTestAccess::Current().CycleIsCanceled();
    }
    static void PrepareChunk(Uncommitter& worker)
    {
        worker.partition.cache.reset_min_size_watermark();
        worker.cycleStart = double(TimeUtil::NanoSeconds()) / SECOND_TO_NANO_SECOND;
        worker.toUncommit = ZGranuleSize;
    }
    static bool Wait(Uncommitter& worker, uint64_t deadline) { const uint64_t now = TimeUtil::NanoSeconds();
        return worker.Wait(deadline > now ? (deadline - now) / MILLI_SECOND_TO_NANO_SECOND : 0); }
};
}


using namespace MapleRuntime;
using namespace MapleRuntime::GcUnit;

GC_RUNTIME_OTHER_VM_TEST(Uncommitter, ReleaseFreeHeapKeepsLiveDataAndReserve)
{
    GC_EXPECT_EQ(setenv("cjUncommit", "1", 1), 0);
    GC_EXPECT_EQ(setenv("cjUncommitDelay", "0", 1), 0);
    GC_EXPECT_EQ(setenv("cjSoftMaxHeapSize", "256MB", 1), 0);
    RuntimeParam params{};
    params.heapParam.heapSize = 512 * 1024;
    params.coParam.processorNum = 1;
    params.gcParam.concGCThreads = 1;
    params.gcParam.concGCThreadsSet = true;
    GC_EXPECT_EQ(InitCJRuntime(&params), E_OK);
    std::exception_ptr failure;
    const auto task = RunCJTask(+[](void* arg) -> void* {
        try {
            ScopedObjectAccess access;
            auto& heap = Heap::GetHeap();
            auto& regions = heap.page_allocator();
            auto& roots = heap.cross_vm().export_roots();
            const auto live = AllocateRootedCapacity(16 * MB, true);
            auto* object = roots.GetExportRoot(live.front());
            GC_EXPECT_TRUE(object != nullptr);
            auto* payload = reinterpret_cast<uint64_t*>(reinterpret_cast<uintptr_t>(object) + TYPEINFO_PTR_SIZE);
            constexpr uint64_t marker = 0xfeed1234dead5678ULL;
            *payload = marker;

            auto* spare = regions.TakeRegion(96 * MB, ZPageType::large, PageAge::old, NonBlockingAllocationFlags());
            GC_EXPECT_TRUE(spare != nullptr);
            regions.free_page(spare);
            const size_t before = regions.capacity();
            const size_t keep = before - 3 * ZGranuleSize + 1;
            const bool wasSafe = Mutator::GetMutator()->InSaferegion();
            GC_EXPECT_EQ(CJ_MCC_ReleaseFreeHeap(keep), 2 * ZGranuleSize);
            const size_t afterKeep = regions.capacity();
            GC_EXPECT_EQ(afterKeep, before - 2 * ZGranuleSize);
            GC_EXPECT_EQ(CJ_MCC_ReleaseFreeHeap(keep), size_t{0});

            const size_t floor = regions.GetAllocatedSize() +
                ZHeuristics::relocation_headroom(regions.soft_max_capacity(), regions.largest_medium_page_size()) +
                8 * MB;
            GC_EXPECT_TRUE(floor < afterKeep);
            GC_EXPECT_EQ(CJ_MCC_ReleaseFreeHeap(0), afterKeep - floor);
            GC_EXPECT_EQ(regions.capacity(), floor);
            GC_EXPECT_EQ(Mutator::GetMutator()->InSaferegion(), wasSafe);
            GC_EXPECT_TRUE(roots.GetExportRoot(live.front()) == object);
            GC_EXPECT_EQ(*payload, marker);
            const auto subsequent = AllocateRootedCapacity(64 * MB, true);
            GC_EXPECT_TRUE(roots.GetExportRoot(subsequent.front()) != nullptr);
            GC_EXPECT_EQ(*payload, marker);
            roots.RemoveExportRoot(subsequent.front());
            roots.RemoveExportRoot(live.front());
        } catch (...) {
            *static_cast<std::exception_ptr*>(arg) = std::current_exception();
        }
        return nullptr;
    }, &failure);
    GC_EXPECT_TRUE(task != nullptr);
    void* result = nullptr;
    GC_EXPECT_EQ(GetTaskRet(task, &result), E_OK);
    ReleaseHandle(task);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
    if (failure) {
        std::rethrow_exception(failure);
    }
}

GC_TEST(Uncommitter, ParseDelayDefaultAndOff)
{
    GC_EXPECT_EQ(Uncommitter::ParseDelayNs(nullptr), Uncommitter::kDefaultDelayNs);
    GC_EXPECT_EQ(Uncommitter::ParseDelayNs("0"), 0ULL);
    GC_EXPECT_EQ(Uncommitter::ParseDelayNs("0s"), 0ULL);
    GC_EXPECT_EQ(Uncommitter::ParseDelayNs("20s"), 20ULL * SECOND_TO_NANO_SECOND);
    GC_EXPECT_EQ(Uncommitter::ParseDelayNs("20"), 20ULL * SECOND_TO_NANO_SECOND);
    GC_EXPECT_EQ(Uncommitter::ParseDelayNs("300s"), 300ULL * SECOND_TO_NANO_SECOND);
}

// Port of gc/z/TestNoUncommit.java: a partition at its capacity floor
// cannot supply any uncommit budget.
GC_OTHER_VM_TEST(Uncommitter, TestNoUncommitAtCapacityFloor)
{
    ThreadLocal::SetThreadType(ThreadType::FP_THREAD);
    ZPartition partition(0, Heap::GetHeap().page_allocator());
    Uncommitter& worker = partition.uncommitter;
    GC_EXPECT_TRUE(UncommitterTestAccess::Activate(worker));
    GC_EXPECT_EQ(UncommitterTestAccess::Budget(worker), 0U);
    GC_EXPECT_EQ(UncommitterTestAccess::Uncommit(worker), 0U);
}

// ZGC zUncommitter.cpp:72-85: a relative timeout must reach the timed wait.
GC_OTHER_VM_TEST(Uncommitter, RelativeTimeoutReachesTimedWait)
{
    ZPartition partition(0, Heap::GetHeap().page_allocator());
    Uncommitter& worker = partition.uncommitter;
    const auto start = std::chrono::steady_clock::now();
    const bool continued = UncommitterTestAccess::Wait(
        worker, TimeUtil::NanoSeconds() + 100ULL * MILLI_SECOND_TO_NANO_SECOND);
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start).count();
    // Permit the two sub-millisecond truncations; scheduling delay has no upper bound.
    std::printf("TARGET_WAIT elapsed_ms=%lld continued=%d\n", static_cast<long long>(elapsed), continued);
    GC_EXPECT_TRUE(elapsed >= 98);
    GC_EXPECT_TRUE(continued);
}

// ZUncommitter::terminate must wake a worker even during a long delay.
GC_OTHER_VM_TEST(Uncommitter, StopWakesDelayedWorker)
{
    ZPartition partition(0, Heap::GetHeap().page_allocator());
    Uncommitter& worker = partition.uncommitter;
    std::promise<void> entered;
    auto result = std::async(std::launch::async, [&] {
        entered.set_value();
        return UncommitterTestAccess::Wait(worker, TimeUtil::NanoSeconds() + 3600ULL * SECOND_TO_NANO_SECOND);
    });
    entered.get_future().wait();
    worker.Stop();
    GC_EXPECT_TRUE(result.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
    GC_EXPECT_FALSE(result.get());
}

GC_RUNTIME_OTHER_VM_TEST(Uncommitter, WorkerOutlivesFinalizerUntilHeapStop)
{
    GC_EXPECT_EQ(CJ_ScheduleManagerInit(), 0);
    MRT_CjRuntimeInit();
    auto& heap = Heap::GetHeap();
    auto& worker = UncommitterTestAccess::Current();
    GC_EXPECT_TRUE(worker.started);
    heap.GetFinalizerProcessor().Stop();
    GC_EXPECT_TRUE(worker.started);
    heap.StopGCWork();
    GC_EXPECT_FALSE(worker.started);
}

GC_RUNTIME_OTHER_VM_TEST(Uncommitter, StartStopRestartPartitionWorker)
{
    GC_EXPECT_EQ(CJ_ScheduleManagerInit(), 0);
    MRT_CjRuntimeInit();
    UncommitterTestAccess::StopAll();
    ZPartition partition(0, Heap::GetHeap().page_allocator());
    Uncommitter& worker = partition.uncommitter;
    worker.Start();
    worker.Stop();
    worker.Start();
    worker.Stop();
    GC_EXPECT_FALSE(UncommitterTestAccess::Wait(worker, TimeUtil::NanoSeconds()));
}

// Native counterpart of ZUncommitter's suspendible-thread membership:
// the real worker is registered while waiting and removed before Stop returns.
#if defined(MRT_TESTABLE_INTERNALS)
GC_RUNTIME_OTHER_VM_TEST(Uncommitter, PartitionWorkerParticipatesInSafepoints)
{
    GC_EXPECT_EQ(CJ_ScheduleManagerInit(), 0);
    MRT_CjRuntimeInit();
    auto& worker = UncommitterTestAccess::Current();
    worker.Stop();
    auto& manager = MutatorManager::Instance();
    const size_t before = MutatorManagerTest::RegistrySize(manager);
    worker.Start();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (MutatorManagerTest::RegistrySize(manager) == before &&
           std::chrono::steady_clock::now() < deadline) {
        std::this_thread::yield();
    }
    const size_t registered = MutatorManagerTest::RegistrySize(manager);
    worker.Stop();
    GC_EXPECT_EQ(registered, before + 1);
    GC_EXPECT_EQ(MutatorManagerTest::RegistrySize(manager), before);
}

#endif // MRT_TESTABLE_INTERNALS

GC_TEST(Uncommitter, ChunkLimitAtLeastPageAndAtMost256M)
{
    size_t oneG = 1024 * MB;
    size_t chunk = Uncommitter::ChunkLimit(oneG);
    GC_EXPECT_TRUE(chunk >= 4096);
    GC_EXPECT_TRUE(chunk <= Uncommitter::kMaxUncommitChunk);
    GC_EXPECT_EQ(Uncommitter::ChunkLimit(32 * GB), Uncommitter::kMaxUncommitChunk);
}

GC_TEST(Uncommitter, IdleTreeHonorsVirtualClockAndChunkOwnership)
{
    CartesianTree tree;
    tree.Init(32);
    GC_EXPECT_TRUE(tree.MergeInsert(4, 8, false));

    CartesianTree::Index idx = 0;
    CartesianTree::Count count = 0;
    GC_EXPECT_FALSE(tree.TakeIdleUnits(0, 8, idx, count));
    GC_EXPECT_TRUE(tree.TakeIdleUnits(std::numeric_limits<uint64_t>::max(), 3, idx, count));
    GC_EXPECT_EQ(idx, 4U);
    GC_EXPECT_EQ(count, 3U);
    GC_EXPECT_EQ(tree.GetTotalCount(), 5U);
    tree.Fini();
}

GC_COMPONENT_OTHER_VM_TEST(Uncommitter, CycleCancelStopsUncommit)
{
    CreateStandaloneHeap(64 * MB / ZGranuleSize);
    UncommitterTestAccess::ResetCancel();
    GC_EXPECT_FALSE(UncommitterTestAccess::Canceled());
    UncommitterTestAccess::Cancel();
    GC_EXPECT_TRUE(UncommitterTestAccess::Canceled());
    UncommitterTestAccess::ResetCancel();
    GC_EXPECT_FALSE(UncommitterTestAccess::Canceled());
}

GC_TEST(Uncommitter, AllocationTakeBumpsIdleClock)
{
    CartesianTree tree;
    tree.Init(16);
    GC_EXPECT_TRUE(tree.MergeInsert(0, 8, false));
    uint64_t before = tree.GetLastUsedNs();
    CartesianTree::Index idx = 0;
    GC_EXPECT_TRUE(tree.TakeUnits(2, idx, false));
    GC_EXPECT_TRUE(tree.GetLastUsedNs() >= before);
    CartesianTree::Count count = 0;
    GC_EXPECT_FALSE(tree.TakeIdleUnits(before, 2, idx, count));
    tree.Fini();
}

static void BindUncommitWorkerThread()
{
    ThreadLocal::SetThreadType(ThreadType::FP_THREAD);
}

// ZPageAllocator::prime (zPageAllocator.cpp:954-997): claim virtual and
// physical memory for the whole capacity, commit, map, and cache it.
struct ProbeHeap {
    size_t units;
    MAddress start;

    explicit ProbeHeap(size_t n) : units(n)
    {
        CreateStandaloneHeap(n);
        start = Heap::GetHeap().page_allocator().GetRegionHeapStart();
    }
};

static void InitializeUncommitCache(RegionManager& frm, ProbeHeap& heap)
{
    const size_t bytes = heap.units * ZGranuleSize;
    (void)bytes; // ProbeHeap initialized the capacity owner and its free cache together.
    // Prime partition 0 with all of its capacity: claim, commit, map, cache.
    // ZPartition::prime now runs during heap construction. Only fill the
    // remaining capacity, using the same product prime implementation.
    auto& partition = *frm.partitions.front();
    GC_EXPECT_TRUE(partition.prime(partition.currentMaxCapacity - partition.capacity));
}

GC_RUNTIME_OTHER_VM_TEST(Uncommitter, ReleaseFreeHeapExcludesPendingUncommittedCapacity)
{
    GC_EXPECT_EQ(setenv("cjUncommit", "1", 1), 0);
    GC_EXPECT_EQ(setenv("cjUncommitDelay", "0", 1), 0);
    GC_EXPECT_EQ(setenv("cjEnableGC", "0", 1), 0);
    GC_EXPECT_EQ(setenv("cjSoftMaxHeapSize", "512MB", 1), 0);
    RuntimeParam params{};
    params.heapParam.heapSize = 512 * 1024;
    params.coParam.processorNum = 1;
    params.gcParam.concGCThreads = 1;
    params.gcParam.concGCThreadsSet = true;
    GC_EXPECT_EQ(InitCJRuntime(&params), E_OK);
    BindUncommitWorkerThread();
    RegionManager& regions = Heap::GetHeap().page_allocator();
    ZPage* spare = regions.TakeRegion(128 * MB, ZPageType::large, PageAge::old, NonBlockingAllocationFlags());
    GC_EXPECT_TRUE(spare != nullptr);
    regions.free_page(spare);
    const size_t keep = regions.capacity();

    // Stop the allocation between the locked claim and the off-lock virtual
    // reservation. No cached extent can satisfy a request larger than the heap's backing.
    ZPageAllocation request(keep + ZGranuleSize, 0, PageAge::old, NonBlockingAllocationFlags());
    {
        std::lock_guard<std::mutex> guard(regions.pageAllocatorMutex);
        GC_EXPECT_TRUE(regions.ClaimAllocationLocked(request));
    }
    const auto* allocation = request.single_partition_allocation()->allocation();
    GC_EXPECT_TRUE(allocation->increased_capacity() > 0);
    GC_EXPECT_EQ(regions.capacity(), keep + allocation->increased_capacity());
    const size_t released = std::async(std::launch::async, [keep] {
        BindUncommitWorkerThread();
        return CJ_MCC_ReleaseFreeHeap(keep);
    }).get();

    ZArray<ZVirtualMemory> saved;
    const uint32_t numaId = allocation->partition().numaId;
    regions.virtualMemory->remove_from_low_many_at_most(ZAddressOffsetMax, numaId, &saved);
    GC_EXPECT_TRUE(regions.claim_virtual_memory(&request).is_null());
    regions.free_after_alloc_page_failed(&request);
    for (const ZVirtualMemory vmem : saved) {
        regions.virtualMemory->insert(vmem, numaId);
    }
    GC_EXPECT_EQ(released, size_t{0});
    GC_EXPECT_EQ(regions.capacity(), keep);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_COMPONENT_OTHER_VM_TEST(Uncommitter, ReleaseFreeHeapWakesStalledAllocationOnFullSuccess)
{
    BindUncommitWorkerThread();
    ProbeHeap heap(512 * MB / ZGranuleSize);
    RegionManager& regions = Heap::GetHeap().page_allocator();
    InitializeUncommitCache(regions, heap);
    ZPartition& partition = *regions.partitions.front();
    // Give the request a single eligible partition even on multi-NUMA hosts.
    for (size_t i = 1; i < regions.partitions.size(); ++i) {
        regions.partitions[i]->decrease_capacity(0, true);
    }
    const size_t before = regions.capacity();
    ZPageAllocation request(partition.available(), 0, PageAge::old);

    // Block the physical registry hand-back so the real ReleaseChunk holds
    // its claim until the test has queued the waiter.
    ZLock& registryLock = regions.physicalMemory->_partition_registries.get(partition.numaId)._lock;
    std::unique_lock<ZLock> holdRegistry(registryLock);
    auto release = std::async(std::launch::async, [&] {
        BindUncommitWorkerThread();
        return UncommitterTestAccess::ReleaseChunk(partition.uncommitter, before - ZGranuleSize, ZGranuleSize);
    });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (partition.claimed == 0 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::yield();
    }
    bool queued = false;
    {
        std::lock_guard<std::mutex> guard(regions.pageAllocatorMutex);
        if (partition.claimed == ZGranuleSize && !regions.ClaimAllocationLocked(request)) {
            regions.stalled.insert_last(&request);
            queued = true;
        }
    }
    holdRegistry.unlock();
    const size_t released = release.get();
    GC_EXPECT_TRUE(queued);
    GC_EXPECT_EQ(released, ZGranuleSize);
    {
        std::lock_guard<std::mutex> guard(regions.pageAllocatorMutex);
        if (regions.stalled.first() == &request) {
            regions.stalled.remove(&request);
            request.Satisfy(false);
        }
    }
    GC_EXPECT_TRUE(request.Wait());
    GC_EXPECT_EQ(partition.claimed.load(), size_t{0});
    GC_EXPECT_EQ(request.single_partition_allocation()->allocation()->increased_capacity(), released);
    regions.free_after_alloc_page_failed(&request);
    GC_EXPECT_EQ(regions.capacity(), before - released);
}

static size_t ProbeProductUncommit(bool cancelFirst)
{
    BindUncommitWorkerThread();
    const size_t n = 64 * MB / ZGranuleSize;
    std::fprintf(stderr, "DETAIL probe n=%zu\n", n);
    std::fflush(stderr);
    ProbeHeap heap(n);
    auto& space = Heap::GetHeap().page_allocator();
    RegionManager& rm = space;
    RegionManager& frm = rm;
    InitializeUncommitCache(frm, heap);
    std::fprintf(stderr, "DETAIL probe cache ready committed=%zu cached=%u\n", frm.capacity(), (frm.GetCachedBytes() / ZGranuleSize));
    std::fflush(stderr);
    // ZGC caches virtual memory after withdrawing the page-table entry.
    GC_EXPECT_TRUE(Heap::page(heap.start) == nullptr);
    UncommitterTestAccess::ResetCancel();
    if (cancelFirst) {
        UncommitterTestAccess::Cancel();
    }
    Uncommitter& worker = UncommitterTestAccess::Current();
    UncommitterTestAccess::PrepareChunk(worker);
    const size_t before = frm.capacity();
    const size_t backendReleased = UncommitterTestAccess::Uncommit(worker);
    std::fprintf(stderr,
                 "DETAIL backendReleased=%zu cancelFirst=%d unit=%zu capacity before=%zu after=%zu\n",
                 backendReleased, cancelFirst ? 1 : 0, ZGranuleSize, before, frm.capacity());
    std::fflush(stderr);
    // ZPartition::decrease_capacity followed the uncommit (zUncommitter.cpp:417-419).
    GC_EXPECT_EQ(frm.capacity(), before - backendReleased);
    return backendReleased;
}

GC_COMPONENT_OTHER_VM_TEST(Uncommitter, UncommitIdleUnitsReleasesPhysical)
{
    const size_t backendReleased = ProbeProductUncommit(false);
    std::fprintf(stderr, "TARGET_UNCOMMIT_RELEASE_ASSERT bytes=%zu\n", backendReleased);
    GC_EXPECT_EQ(backendReleased, ZGranuleSize);
}

#if defined(MRT_TESTABLE_INTERNALS)
// R2: production Uncommitter must only deduct the prefix that uncommit_physical()
// actually released and must re-cache the still-backed tail (never drop it).
// GetCachedBytes() is capacity - used - claimed, so the tail checks measure the
// mapped cache itself through product code: drain every cached extent with
// ZMappedCache::remove_discontiguous, then insert them all back unchanged.
static size_t MappedCacheBytes(ZPartition& partition)
{
    std::lock_guard<std::mutex> guard(partition.regionManager.pageAllocatorMutex);
    ZArray<ZVirtualMemory> drained;
    const size_t bytes = partition.cache.remove_discontiguous(partition.capacity, &drained);
    for (const ZVirtualMemory vmem : drained) {
        partition.cache.insert(vmem);
    }
    return bytes;
}

static void ProbePartialUncommit(size_t failLimit, size_t heapBytes, size_t budget)
{
    BindUncommitWorkerThread();
    ProbeHeap heap(heapBytes / ZGranuleSize);
    RegionManager& frm = Heap::GetHeap().page_allocator();
    InitializeUncommitCache(frm, heap);
    ZPartition& partition = *frm.partitions.front();
    UncommitterTestAccess::ResetCancel();
    Uncommitter& worker = UncommitterTestAccess::Current();
    // Measure before PrepareChunk: draining lowers the cache watermark, which
    // PrepareChunk then resets.
    const size_t mappedBefore = MappedCacheBytes(partition);
    UncommitterTestAccess::PrepareChunk(worker);
    UncommitterTestAccess::SetBudget(worker, budget);
    // zUncommitter.cpp:244: flush = min(release, budget, ChunkLimit(max capacity)).
    const size_t chunk = Uncommitter::ChunkLimit(partition.currentMaxCapacity);
    const size_t flushed = std::min(budget, chunk);
    const size_t capacityBefore = frm.capacity();
    const size_t cachedBefore = frm.GetCachedBytes();
    ZFailUncommitLimit = failLimit;
    const size_t released = UncommitterTestAccess::Uncommit(worker);
    ZFailUncommitLimit = ~size_t{0};
    const size_t mappedAfter = MappedCacheBytes(partition);
    std::fprintf(stderr,
                 "TARGET_PARTIAL_UNCOMMIT limit=%zu flushed=%zu chunk=%zu released=%zu capacity %zu->%zu "
                 "cached %zu->%zu mapped_cache %zu->%zu\n",
                 failLimit, flushed, chunk, released, capacityBefore, frm.capacity(), cachedBefore,
                 frm.GetCachedBytes(), mappedBefore, mappedAfter);
    GC_EXPECT_TRUE(released <= flushed);
    GC_EXPECT_EQ(released % ZGranuleSize, 0U);
    if (failLimit == 0) {
        GC_EXPECT_EQ(released, 0U);
    }
    GC_EXPECT_EQ(frm.capacity(), capacityBefore - released);
    GC_EXPECT_EQ(frm.GetCachedBytes(), cachedBefore - released);
    GC_EXPECT_EQ(UncommitterTestAccess::Claimed(), 0U);
    if (failLimit >= flushed) {
        return;
    }
    // Partial (0 < failLimit < flushed) or failed (failLimit == 0) uncommit: the
    // last_part/map_virtual/cache.insert path in zUncommitter.cpp must run and
    // the still-backed tail (the whole flushed extent when failed) must stay
    // in the mapped cache and be reusable.
    const size_t tail = flushed - released;
    if (failLimit > 0) {
        GC_EXPECT_TRUE(flushed >= 2 * ZGranuleSize);
    }
    GC_EXPECT_EQ(released, failLimit);
    GC_EXPECT_EQ(frm.capacity(), capacityBefore - failLimit);
    // The still-backed tail must be back in the mapped cache.
    GC_EXPECT_EQ(mappedAfter, mappedBefore - failLimit);
    GC_EXPECT_TRUE(mappedAfter >= tail);
    // Re-allocate one tail granule from the cache without committing capacity.
    const size_t capacityAfter = frm.capacity();
    ZVirtualMemory reused;
    {
        std::lock_guard<std::mutex> guard(partition.regionManager.pageAllocatorMutex);
        reused = partition.cache.remove_contiguous(ZGranuleSize);
    }
    std::fprintf(stderr, "TARGET_PARTIAL_TAIL_REUSE tail=%zu reused=%zu capacity %zu->%zu\n", tail,
                 reused.is_null() ? size_t{0} : reused.size(), capacityAfter, frm.capacity());
    GC_EXPECT_FALSE(reused.is_null());
    GC_EXPECT_EQ(reused.size(), ZGranuleSize);
    GC_EXPECT_EQ(frm.capacity(), capacityAfter);
    GC_EXPECT_EQ(MappedCacheBytes(partition), mappedAfter - ZGranuleSize);
    {
        std::lock_guard<std::mutex> guard(partition.regionManager.pageAllocatorMutex);
        partition.cache.insert(reused);
    }
    GC_EXPECT_EQ(MappedCacheBytes(partition), mappedAfter);
}

// 512 MiB max capacity makes ChunkLimit 4 MiB (2 granules); the fault cap
// releases only the first granule and leaves a 1-granule tail.
GC_COMPONENT_OTHER_VM_TEST(Uncommitter, PartialUncommitKeepsFailedTailAccounted)
{
    ProbePartialUncommit(ZGranuleSize, 512 * MB, 2 * ZGranuleSize);
}

GC_COMPONENT_OTHER_VM_TEST(Uncommitter, FailedUncommitKeepsAllAccounted)
{
    ProbePartialUncommit(0, 64 * MB, 4 * ZGranuleSize);
}

// A waiter queued while the uncommitter holds the flushed extent as claimed
// must be retried as soon as the failed extent is re-cached
// (zUncommitter.cpp, same owner as the reserve rollback retry in
// zPageAllocator.cpp). The request asks for the whole cache, so it can only be
// satisfied from the cache if the flushed extent came back to it.
GC_COMPONENT_OTHER_VM_TEST(Uncommitter, FailedUncommitTailWakesStalledAllocation)
{
    BindUncommitWorkerThread();
    ProbeHeap heap(64 * MB / ZGranuleSize);
    RegionManager& frm = Heap::GetHeap().page_allocator();
    InitializeUncommitCache(frm, heap);
    ZPartition& partition = *frm.partitions.front();
    UncommitterTestAccess::ResetCancel();
    Uncommitter& worker = UncommitterTestAccess::Current();
    const size_t mappedBefore = MappedCacheBytes(partition);
    UncommitterTestAccess::PrepareChunk(worker);
    UncommitterTestAccess::SetBudget(worker, 4 * ZGranuleSize);
    const size_t capacityBefore = frm.capacity();
    ZPageAllocation request(mappedBefore, 0, PageAge::old);
    {
        std::lock_guard<std::mutex> guard(frm.pageAllocatorMutex);
        frm.stalled.insert_last(&request);
    }
    ZFailUncommitLimit = 0;
    const size_t released = UncommitterTestAccess::Uncommit(worker);
    ZFailUncommitLimit = ~size_t{0};
    bool woke = true;
    {
        std::lock_guard<std::mutex> guard(frm.pageAllocatorMutex);
        for (ZPageAllocation* r = frm.stalled.first(); r != nullptr; r = frm.stalled.next(r)) {
            if (r == &request) {
                woke = false;
            }
        }
        if (!woke) {
            frm.stalled.remove(&request);
        }
    }
    const ZMemoryAllocation* allocation = request.single_partition_allocation()->allocation();
    const ZVirtualMemory whole = allocation->satisfied_from_cache_vmem();
    size_t fromCache = whole.is_null() ? size_t{0} : whole.size();
    for (const ZVirtualMemory vmem : *allocation->partial_vmems()) {
        fromCache += vmem.size();
    }
    std::fprintf(stderr, "TARGET_WAITER_WAKEUP released=%zu woke=%d from_cache=%zu mapped_before=%zu capacity %zu->%zu\n",
                 released, woke ? 1 : 0, fromCache, mappedBefore, capacityBefore, frm.capacity());
    GC_EXPECT_EQ(released, 0U);
    GC_EXPECT_EQ(frm.capacity(), capacityBefore);
    GC_EXPECT_TRUE(woke);
    GC_EXPECT_EQ(fromCache, mappedBefore);
}
#endif

static void ExercisePartitionWorker(bool enabled)
{
    GC_EXPECT_EQ(setenv("cjUncommitDelay", enabled ? "10ms" : "0", 1), 0);
    BindUncommitWorkerThread();
    GC_EXPECT_EQ(CJ_ScheduleManagerInit(), 0);
    MRT_CjRuntimeInit();
    RegionManager& space = Heap::GetHeap().page_allocator();
    RegionManager& regions = space;
    space.StopUncommitters();
    const size_t n = 64 * MB / ZGranuleSize;
    ZPage* region = regions.TakeRegion((n) * ZGranuleSize, ZPageType::large, PageAge::old, MapleRuntime::GcUnit::NonBlockingAllocationFlags());
    GC_EXPECT_TRUE(region != nullptr);
    const size_t beforeReclaim = regions.GetCommittedCapacity();
    regions.free_page(region);
    GC_EXPECT_EQ(regions.GetCommittedCapacity(), beforeReclaim);
    const size_t before = regions.GetCommittedCapacity();
    const uint64_t start = TimeUtil::NanoSeconds();
    Uncommitter& worker = UncommitterTestAccess::Current();
    worker.Start();
    const auto deadline = std::chrono::steady_clock::now() +
        (enabled ? std::chrono::seconds(2) : std::chrono::milliseconds(50));
    while (regions.GetCommittedCapacity() == before && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    const uint64_t observed = TimeUtil::NanoSeconds();
    worker.Stop();
    const size_t after = regions.GetCommittedCapacity();
    std::fprintf(stderr, "DETAIL partition-worker enabled=%d committed-before=%zu committed-after=%zu elapsed=%llu\n",
                 enabled, before, after, static_cast<unsigned long long>(observed - start));
    GC_EXPECT_TRUE(after >= UncommitterTestAccess::Partition().minCapacity);
    if (enabled) {
        GC_EXPECT_TRUE(after < before);
        constexpr uint64_t nanosPerMilli = 1000000;
        const uint64_t delayMillis = Uncommitter::DelayNs() / nanosPerMilli;
        GC_EXPECT_TRUE(delayMillis > 0);
        const uint64_t minimumWait = (delayMillis - 1) * nanosPerMilli;
        std::fprintf(stderr, "TARGET_UNCOMMIT_WAIT_ASSERT elapsed=%llu minimum=%llu delay-ms=%llu\n",
                     static_cast<unsigned long long>(observed - start),
                     static_cast<unsigned long long>(minimumWait),
                     static_cast<unsigned long long>(delayMillis));
        GC_EXPECT_TRUE(observed - start >= minimumWait);
        GC_EXPECT_TRUE(after >= UncommitterTestAccess::Partition().minCapacity);
    } else {
        GC_EXPECT_EQ(after, before);
    }
}

GC_RUNTIME_OTHER_VM_TEST(Uncommitter, TestUncommitIndependentPartitionThread)
{
    ExercisePartitionWorker(true);
}

GC_RUNTIME_OTHER_VM_TEST(Uncommitter, TestNoUncommitDisabledPartitionThread)
{
    ExercisePartitionWorker(false);
}

GC_COMPONENT_OTHER_VM_TEST(Uncommitter, CancelDelaysActivation)
{
    ThreadLocal::SetThreadType(ThreadType::FP_THREAD);
    CreateStandaloneHeap(64 * MB / ZGranuleSize);
    UncommitterTestAccess::ResetCancel();
    UncommitterTestAccess::Cancel();
    Uncommitter& worker = UncommitterTestAccess::Current();
    GC_EXPECT_FALSE(UncommitterTestAccess::Activate(worker));
    // ZGC zUncommitter.cpp:214-219 resets a pre-activation cancellation.
    GC_EXPECT_FALSE(UncommitterTestAccess::Canceled());
    GC_EXPECT_FALSE(worker.CycleIsActive());
    GC_EXPECT_TRUE(worker.CycleIsFinished());
    GC_EXPECT_TRUE(worker.nextCycleTimeout > 0);
}

GC_COMPONENT_OTHER_VM_TEST(Uncommitter, PeriodicUncommitStopsAfterCancel)
{
    const size_t backendReleased = ProbeProductUncommit(true);
    GC_EXPECT_EQ(backendReleased, 0U);
}

// ZGC zUncommitter.cpp:227-242: allocations lower the cycle watermark;
// returning that memory cannot increase the current cycle's budget.
GC_COMPONENT_OTHER_VM_TEST(Uncommitter, CacheValleyLimitsActivationBudget)
{
    BindUncommitWorkerThread();
    ProbeHeap heap(64 * MB / ZGranuleSize);
    auto& regions = Heap::GetHeap().page_allocator();
    auto& frm = regions;
    InitializeUncommitCache(frm, heap);
    auto& partition = UncommitterTestAccess::Partition();
    auto& worker = partition.uncommitter;
    UncommitterTestAccess::ResetCancel();
    // prime grows capacity: ZGC cancel resets history to the cache that
    // existed before that growth, so the initial watermark need not be zero.
    const size_t initialWatermark = partition.cache.min_size_watermark();
    const size_t initialBudget = AlignUp(static_cast<size_t>(double(initialWatermark) * 0.9), ZGranuleSize);
    GC_EXPECT_TRUE(UncommitterTestAccess::Activate(worker));
    std::fprintf(stderr, "TARGET_INITIAL_WATERMARK budget=%zu expected=%zu\n",
                 UncommitterTestAccess::Budget(worker), initialBudget);
    GC_EXPECT_EQ(UncommitterTestAccess::Budget(worker), initialBudget);

    const size_t total = partition.capacity;
    const size_t allocated = total - 10 * ZGranuleSize;
    ZPage* page = regions.TakeRegion(allocated, ZPageType::large, PageAge::old, MapleRuntime::GcUnit::NonBlockingAllocationFlags());
    GC_EXPECT_TRUE(page != nullptr);
    regions.free_page(page);
    UncommitterTestAccess::ResetCancel();
    GC_EXPECT_TRUE(UncommitterTestAccess::Activate(worker));
    const size_t actual = UncommitterTestAccess::Budget(worker);
    std::fprintf(stderr, "TARGET_CACHE_VALLEY budget=%zu expected=%zu capacity=%zu\n",
                 actual, 9 * ZGranuleSize, partition.capacity.load());
    GC_EXPECT_EQ(actual, 9 * ZGranuleSize);
    GC_EXPECT_EQ(partition.cache.min_size_watermark(), total);

    // The partition capacity floor wins when it is stricter than cache history.
    partition.minCapacity = total - ZGranuleSize;
    UncommitterTestAccess::ResetCancel();
    GC_EXPECT_TRUE(UncommitterTestAccess::Activate(worker));
    std::fprintf(stderr, "TARGET_PARTITION_FLOOR budget=%zu\n", UncommitterTestAccess::Budget(worker));
    GC_EXPECT_EQ(UncommitterTestAccess::Budget(worker), ZGranuleSize);
}

// Real worker entry: freshly returned memory cannot enlarge the historical
// budget. Earlier cached memory remains eligible after capacity-growth cancel
// (ZGC zUncommitter.cpp:286-290); the next cycle can include the new memory.
GC_RUNTIME_OTHER_VM_TEST(Uncommitter, FreshCacheWaitsForWatermarkCycle)
{
    GC_EXPECT_EQ(setenv("cjUncommitDelay", "1s", 1), 0);
    BindUncommitWorkerThread();
    GC_EXPECT_EQ(CJ_ScheduleManagerInit(), 0);
    MRT_CjRuntimeInit();
    auto& regions = Heap::GetHeap().page_allocator();
    regions.StopUncommitters();
    auto& partition = UncommitterTestAccess::Partition();
    ZPage* page = regions.TakeRegion(64 * MB, ZPageType::large, PageAge::old, MapleRuntime::GcUnit::NonBlockingAllocationFlags());
    GC_EXPECT_TRUE(page != nullptr);
    UncommitterTestAccess::ResetCancel();
    const size_t before = regions.GetCommittedCapacity();
    const size_t oldCacheBudget = AlignUp(
        static_cast<size_t>(double(partition.cache.min_size_watermark()) * 0.9), ZGranuleSize);
    partition.uncommitter.Start();
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    const uint64_t returnedAt = TimeUtil::NanoSeconds();
    regions.free_page(page);
    std::this_thread::sleep_for(std::chrono::milliseconds(750));
    const size_t firstCycle = regions.GetCommittedCapacity();
    const uint64_t cacheAgeAtObservation = TimeUtil::NanoSeconds() - returnedAt;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (regions.GetCommittedCapacity() >= before - oldCacheBudget && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    partition.uncommitter.Stop();
    const size_t after = regions.GetCommittedCapacity();
    std::fprintf(stderr, "TARGET_FRESH_CACHE before=%zu first=%zu later=%zu old_budget=%zu cache_age_ns=%llu delay_ns=%llu\n",
                 before, firstCycle, after, oldCacheBudget, static_cast<unsigned long long>(cacheAgeAtObservation),
                 static_cast<unsigned long long>(Uncommitter::DelayNs()));
    GC_EXPECT_TRUE(firstCycle <= before);
    GC_EXPECT_TRUE(before - firstCycle <= oldCacheBudget);
    GC_EXPECT_TRUE(cacheAgeAtObservation < Uncommitter::DelayNs());
    GC_EXPECT_TRUE(after < before - oldCacheBudget);
    const size_t stopped = regions.GetCommittedCapacity();
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    GC_EXPECT_EQ(regions.GetCommittedCapacity(), stopped);
}

// ZGC zUncommitter.cpp:383-395: the activation budget is only an upper
// bound. Allocations during the cycle can reduce the remaining allowance.
GC_COMPONENT_OTHER_VM_TEST(Uncommitter, AllocationDuringCycleLowersUncommitAllowance)
{
    BindUncommitWorkerThread();
    ProbeHeap heap(64 * MB / ZGranuleSize);
    auto& regions = Heap::GetHeap().page_allocator();
    InitializeUncommitCache(regions, heap);
    auto& partition = UncommitterTestAccess::Partition();
    auto& worker = partition.uncommitter;
    UncommitterTestAccess::ResetCancel();
    GC_EXPECT_TRUE(UncommitterTestAccess::Activate(worker));
    worker.Cancel();
    worker.Deactivate();
    GC_EXPECT_TRUE(UncommitterTestAccess::Activate(worker));
    const size_t before = partition.capacity;
    const size_t allocated = before - 2 * ZGranuleSize;
    ZPage* page = regions.TakeRegion(allocated, ZPageType::large, PageAge::old, MapleRuntime::GcUnit::NonBlockingAllocationFlags());
    GC_EXPECT_TRUE(page != nullptr);
    regions.free_page(page);
    size_t released = 0;
    for (int chunk = 0; chunk < 3; ++chunk) {
        released += UncommitterTestAccess::Uncommit(worker);
    }
    std::fprintf(stderr, "TARGET_CURRENT_WATERMARK released=%zu capacity=%zu expected=%zu\n",
                 released, partition.capacity.load(), 2 * ZGranuleSize);
    GC_EXPECT_EQ(released, 2 * ZGranuleSize);
    GC_EXPECT_EQ(partition.capacity.load(), before - released);
}

// ZGC zUncommitter.cpp:286-290,205-243. The real worker owns both cycles;
// prime -> increase_capacity -> Cancel produces the intervening cancellation.
GC_RUNTIME_OTHER_VM_TEST(Uncommitter, CancelStartsNewCacheWatermarkHistory)
{
    GC_EXPECT_EQ(setenv("cjUncommitDelay", "500ms", 1), 0);
    BindUncommitWorkerThread();
    GC_EXPECT_EQ(CJ_ScheduleManagerInit(), 0);
    MRT_CjRuntimeInit();
    auto& regions = Heap::GetHeap().page_allocator();
    regions.StopUncommitters();
    auto& partition = UncommitterTestAccess::Partition();
    auto& worker = partition.uncommitter;
    const size_t target = 64 * MB;
    GC_EXPECT_TRUE(partition.capacity < partition.currentMaxCapacity);
    if (partition.capacity < target) {
        GC_EXPECT_TRUE(partition.prime(target - partition.capacity));
    }
    UncommitterTestAccess::ResetCancel();
    partition.cache.reset_min_size_watermark();
    worker.Start();
    double canceledAt = 0.0;
    size_t expected = 0;
    size_t actual = 0;
    bool observed = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
        {
            ScopedObjectAccess participation;
            std::lock_guard<std::mutex> owner(regions.pageAllocatorMutex);
            if (canceledAt == 0 && worker.CycleIsActive() && !worker.CycleIsFinished()) {
                // A cache valley followed by return must be forgotten on cancel.
                const size_t high = partition.cache.min_size_watermark();
                const auto valley = partition.cache.remove_contiguous(AlignDown(high / 2, ZGranuleSize));
                partition.cache.insert(valley);
                // The first uncommit may already have reduced cache size.
                const size_t cacheAtCancel = partition.cache._size;
                expected = AlignUp(static_cast<size_t>(double(cacheAtCancel) * 0.9), ZGranuleSize);
                // Product prime grows capacity and cancels, then inserts memory.
                // It cannot lower the new cache watermark after cancellation.
                if (!partition.prime(ZGranuleSize)) {
                    break;
                }
                canceledAt = worker.cancelTime;
            } else if (canceledAt != 0 && worker.cycleStart > canceledAt) {
                // Read the product activation budget, including completed chunks.
                actual = worker.toUncommit + worker.uncommitted;
                observed = true;
                break;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    worker.Stop();
    std::fprintf(stderr, "TARGET_CANCEL_HISTORY observed=%d cancel=%.9f budget=%zu expected=%zu\n",
                 observed, canceledAt, actual, expected);
    GC_EXPECT_TRUE(observed);
    GC_EXPECT_EQ(actual, expected);
}
