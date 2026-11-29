// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <thread>
#if defined(__linux__)
#include <sched.h>
#include <sys/mman.h>
#include <unistd.h>
#endif
#if defined(__GLIBC__)
#include <malloc.h>
#endif

#include "Base/TimeUtils.h"
#include "Cangjie.h"
#include "CangjieRuntime.h"
#include "Common/ScopedObjectAccess.h"
#include "Heap/z/zCPU.inline.hpp"
#include "Heap/z/zDirector.hpp"
#include "Heap/z/zDriver.hpp"
#include "Heap/z/zForwardingAllocator.inline.hpp"
#include "Heap/z/zGlobals.hpp"
#include "Heap/z/zHeap.hpp"
#include "Heap/z/zHeuristics.hpp"
#include "Heap/z/zPageAllocator.hpp"
#include "Heap/z/zRelocationSet.inline.hpp"
#include "Heap/z/zUncommitter.hpp"
#include "Heap/z/z_globals.hpp"
#include "Mutator/MutatorManager.h"
#include "RuntimeConfig.h"
#include "gc_unittest.hpp"
#include "gc_allocation_flags.hpp"
#include "gc_capacity_objects.hpp"
#include "gc_cycle_sequence_fixture.hpp"
#include "gc_worker_fixture.hpp"

using namespace MapleRuntime;
using namespace MapleRuntime::GcUnit;

extern "C" void CJ_MRT_CjRuntimeInitWithConfigV1(const RuntimeConfigEntryV1*, size_t);

namespace {
void Start(const char* soft = nullptr, const char* dynamic = nullptr, bool default_processors = false,
           const char* hard = "2GB")
{
    GC_EXPECT_EQ(setenv("cjHeapSize", hard, 1), 0);
    GC_EXPECT_EQ(setenv("cjUncommit", "0", 1), 0);
    GC_EXPECT_EQ(soft != nullptr ? setenv("cjSoftMaxHeapSize", soft, 1) : unsetenv("cjSoftMaxHeapSize"), 0);
    GC_EXPECT_EQ(dynamic != nullptr ? setenv("cjDynamicSoftMaxHeapSize", dynamic, 1) :
                 unsetenv("cjDynamicSoftMaxHeapSize"), 0);
    RuntimeParam params{};
    params.coParam.processorNum = default_processors ? 0 : 1;
    GC_EXPECT_EQ(InitCJRuntime(&params), E_OK);
}

template <class Predicate>
bool Until(Predicate predicate)
{
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    do {
        if (predicate()) { return true; }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    } while (std::chrono::steady_clock::now() < end);
    return predicate();
}
}

GC_RUNTIME_OTHER_VM_TEST(Wave1RuntimeA, AutomaticSoftLimitGrowsOnBurst)
{
    Start();
    auto& heap = Heap::GetHeap();
    GC_EXPECT_EQ(heap.GetMaxCapacity(), size_t{2} * GB);
    GC_EXPECT_EQ(heap.soft_max_capacity(), size_t{32} * MB);
    auto& mutators = MutatorManager::Instance();
    mutators.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    std::vector<U64> roots;
    {
        ScopedObjectAccess access;
        roots = AllocateRootedCapacity(192 * MB, true);
    }
    GC_EXPECT_TRUE(Until([&] { return heap.soft_max_capacity() > 256 * MB; }));
    GC_EXPECT_EQ(heap.GetMaxCapacity(), size_t{2} * GB);
    for (const U64 root : roots) {
        heap.cross_vm().export_roots().RemoveExportRoot(root);
    }
    mutators.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_RUNTIME_OTHER_VM_TEST(Wave1RuntimeA, ExplicitSoftLimitOverridesAutomatic)
{
    Start("512MB", "true");
    GC_EXPECT_EQ(Heap::GetHeap().soft_max_capacity(), size_t{512} * MB);
    GC_EXPECT_EQ(Heap::GetHeap().GetMaxCapacity(), size_t{2} * GB);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_RUNTIME_OTHER_VM_TEST(Wave1RuntimeA, AutomaticSoftLimitCanBeDisabled)
{
    Start(nullptr, "0");
    GC_EXPECT_EQ(Heap::GetHeap().soft_max_capacity(), size_t{2} * GB);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_RUNTIME_OTHER_VM_TEST(Wave1RuntimeA, SmallHardHeapRecyclesSeveralHeapfuls)
{
    Start(nullptr, nullptr, false, "32MB");
    auto& heap = Heap::GetHeap();
    auto& mutators = MutatorManager::Instance();
    mutators.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    constexpr unsigned kBatches = 6;
    for (unsigned batch = 0; batch < kBatches; ++batch) {
        {
            ScopedObjectAccess access;
            const auto roots = AllocateRootedCapacity(12 * MB, true);
            for (const U64 root : roots) {
                heap.cross_vm().export_roots().RemoveExportRoot(root);
            }
        }
        heap.RequestGC(GC_REASON_USER);
    }
    GC_EXPECT_EQ(heap.GetMaxCapacity(), size_t{32} * MB);
    GC_EXPECT_EQ(heap.soft_max_capacity(), size_t{32} * MB);
    mutators.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_COMPONENT_OTHER_VM_TEST(Wave1RuntimeA, SmallHeadroomAndMediumPageSize)
{
    // Use a stand-alone allocator to exercise page state without a racing GC.
    SoftMaxHeapSize.store(32 * MB);
    ZHeuristics::set_max_heap_size(2 * GB);
    ZHeuristics::set_medium_page_size();
    CreateStandaloneHeap(1024);
    ZStat::Initialize();
    auto& heap = Heap::GetHeap();
    auto& regions = heap.page_allocator();
    GC_EXPECT_FALSE(regions.has_medium_pages());
    for (const size_t capacity : {32 * MB, 42 * MB, 48 * MB}) {
        GC_EXPECT_EQ(ZHeuristics::relocation_headroom(capacity, regions.has_medium_pages()), ZGranuleSize);
    }
    GC_EXPECT_FALSE(heap.object_allocator().allocator(PageAge::eden)->usePerCpuSharedSmallPages);
    const uintptr_t address = heap.object_allocator().alloc(ZObjectSizeLimitSmall + ZObjectAlignmentMedium);
    GC_EXPECT_TRUE(address != 0);
    const auto* page = Heap::page(address);
    GC_EXPECT_TRUE(page != nullptr && page->is_medium());
    GC_EXPECT_EQ(page->size(), ZPageSizeMediumMin);
    GC_EXPECT_TRUE(regions.has_medium_pages());
    GC_EXPECT_EQ(ZHeuristics::relocation_headroom(32 * MB, regions.has_medium_pages()),
                 ZGranuleSize + page->size());
}

GC_COMPONENT_OTHER_VM_TEST(Wave1RuntimeA, StableCyclesGateShrink)
{
    ZSoftMaxPolicy policy;
    const auto sample = [&](bool completed, bool stalling) {
        return policy.update(256 * MB, 2 * GB, 16 * MB, 8 * MB, ZGranuleSize, 0, 0, 0, 32,
                             true, stalling, completed);
    };
    GC_EXPECT_EQ(sample(true, false), size_t{256} * MB);
    GC_EXPECT_EQ(sample(false, false), size_t{256} * MB);
    GC_EXPECT_EQ(sample(true, false), size_t{212} * MB);
    GC_EXPECT_EQ(sample(false, true), size_t{384} * MB);
}

GC_COMPONENT_OTHER_VM_TEST(Wave1RuntimeA, HighUsageWithoutStallAndRateCapStayBounded)
{
    ZSoftMaxPolicy policy;
    // 95% full without allocation stall or high GC CPU must not ratchet soft_max.
    GC_EXPECT_EQ(policy.update(64 * MB, 2 * GB, 61 * MB, 4 * MB, ZGranuleSize,
                               200.0 * MB, 0.004, 0.05, 16, true, false, false),
                 size_t{64} * MB);
    // Tiny upward drift (< max(8 MiB, soft/8)) is suppressed to avoid lock thrashing.
    GC_EXPECT_EQ(policy.update(100 * MB, 2 * GB, 60 * MB, 4 * MB, ZGranuleSize,
                               3.4 * GB, 0.004, 0.05, 16, true, false, false),
                 size_t{100} * MB);
    // Extreme allocation rate with a small live set is bounded by the 480 MiB rate cap.
    GC_EXPECT_EQ(policy.update(32 * MB, 2 * GB, 30 * MB, 8 * MB, ZGranuleSize,
                               24.0 * GB, 0.006, 0.30, 16, true, false, true),
                 size_t{480} * MB);
}

GC_COMPONENT_OTHER_VM_TEST(Wave1RuntimeA, SustainedHighGcCpuExpandsSoftLimit)
{
    ZSoftMaxPolicy policy;
    // A single noisy high-CPU cycle stays at the 480 MiB rate cap.
    GC_EXPECT_EQ(policy.update(480 * MB, 2 * GB, 440 * MB, 8 * MB, ZGranuleSize,
                               24.0 * GB, 0.006, 2.5, 16, true, false, true),
                 size_t{480} * MB);
    // Two consecutive completed cycles above 12% of active CPUs break past the cap.
    const size_t expanded = policy.update(480 * MB, 2 * GB, 440 * MB, 8 * MB, ZGranuleSize,
                                          24.0 * GB, 0.006, 2.5, 16, true, false, true);
    GC_EXPECT_TRUE(expanded >= size_t{600} * MB);
}

GC_COMPONENT_OTHER_VM_TEST(Wave1RuntimeA, WarmupExpandsOnlyWhenUsageExceedsSoftLimit)
{
    ZSoftMaxPolicy policy;
    // Before warmup completes, a small heap staying within soft_max is not expanded.
    GC_EXPECT_EQ(policy.update(32 * MB, 2 * GB, 24 * MB, 8 * MB, ZGranuleSize,
                               4.0 * GB, 0.004, 0.0, 16, false, false, false),
                 size_t{32} * MB);
    // Once active usage exceeds soft_max during warmup, expand so minor GCs do not starve warmup major GC.
    const size_t grown = policy.update(32 * MB, 2 * GB, 64 * MB, 32 * MB, ZGranuleSize,
                                       4.0 * GB, 0.004, 0.0, 16, false, false, true);
    GC_EXPECT_TRUE(grown >= size_t{128} * MB);
    // Warmup never shrinks an already-expanded soft limit.
    GC_EXPECT_EQ(policy.update(256 * MB, 2 * GB, 260 * MB, 8 * MB, ZGranuleSize,
                               0.0, 0.0, 0.0, 16, false, false, true),
                 size_t{256} * MB);
}

GC_COMPONENT_OTHER_VM_TEST(Wave1RuntimeA, WarmupFloorAndProactiveVariance)
{
    GC_EXPECT_EQ(ZSoftMaxPolicy::warmup_threshold(32 * MB, 2 * GB, 0), size_t{8} * MB);
    GC_EXPECT_EQ(ZSoftMaxPolicy::warmup_threshold(32 * MB, 2 * GB, 1), size_t{16} * MB);
    GC_EXPECT_EQ(ZSoftMaxPolicy::warmup_threshold(32 * MB, 2 * GB, 2), size_t{24} * MB);
    // Soft-max expansion during warmup must not push back an already-due stage.
    GC_EXPECT_EQ(ZSoftMaxPolicy::warmup_threshold(480 * MB, 2 * GB, 2), size_t{24} * MB);
    // Small legal hard heap (16 MiB) caps warmup thresholds within reachable heap size.
    GC_EXPECT_EQ(ZSoftMaxPolicy::warmup_threshold(16 * MB, 16 * MB, 0), size_t{4} * MB);
    GC_EXPECT_EQ(ZSoftMaxPolicy::warmup_threshold(16 * MB, 16 * MB, 1), size_t{8} * MB);
    GC_EXPECT_EQ(ZSoftMaxPolicy::warmup_threshold(16 * MB, 16 * MB, 2), size_t{12} * MB);
    GC_EXPECT_EQ(ZSoftMaxPolicy::proactive_time(2.0, 0.0), 2.0);
    GC_EXPECT_EQ(ZSoftMaxPolicy::proactive_time(2.0, 100.0), 4.0);
}

GC_RUNTIME_OTHER_VM_TEST(Wave1RuntimeA, SmallHardHeapReachesThirdWarmup)
{
    Start(nullptr, nullptr, false, "16MB");
    auto& heap = Heap::GetHeap();
    GC_EXPECT_EQ(heap.GetMaxCapacity(), size_t{16} * MB);
    GC_EXPECT_EQ(ZSoftMaxPolicy::warmup_threshold(16 * MB, 16 * MB, 2), size_t{12} * MB);
    auto& mutators = MutatorManager::Instance();
    mutators.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    std::vector<U64> roots;
    {
        ScopedObjectAccess access;
        roots = AllocateRootedCapacity(12 * MB, true);
    }
    GC_EXPECT_TRUE(Until([&] {
        return heap.old().CycleStats().Stats(TimeUtil::NanoSeconds()).warmupCycles >= 3;
    }));
    const auto stats = heap.old().CycleStats().Stats(TimeUtil::NanoSeconds());
    GC_EXPECT_TRUE(stats.isWarm);
    GC_EXPECT_EQ(stats.warmupCycles, 3u);
    for (const U64 root : roots) {
        heap.cross_vm().export_roots().RemoveExportRoot(root);
    }
    mutators.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_RUNTIME_OTHER_VM_TEST(Wave1RuntimeA, MajorProgressesUnderTight32MBPressure)
{
    GC_EXPECT_TRUE(ZSoftMaxPolicy::should_yield_minor_to_major(true, 0.001));
    GC_EXPECT_FALSE(ZSoftMaxPolicy::should_yield_minor_to_major(true, 0.020));
    GC_EXPECT_FALSE(ZSoftMaxPolicy::should_yield_minor_to_major(false, 0.001));
    Start(nullptr, nullptr, false, "32MB");
    auto& heap = Heap::GetHeap();
    auto& mutators = MutatorManager::Instance();
    mutators.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    std::vector<U64> roots;
    {
        ScopedObjectAccess access;
        roots = AllocateRootedCapacity(24 * MB, true);
    }
    // Sustain used <= soft pressure on 32 MiB while warmup #3 and an explicit
    // major cycle must both complete without DriverLocker starvation.
    GC_EXPECT_TRUE(Until([&] {
        return heap.old().CycleStats().Stats(TimeUtil::NanoSeconds()).isWarm;
    }));
    const uint32_t oldBefore = heap.old().seqnum();
    ZDriver::major()->collect(ZDriverRequest(GC_REASON_USER, ZYoungGCThreads, ZOldGCThreads));
    GC_EXPECT_TRUE(Until([&] {
        return heap.old().seqnum() > oldBefore && !ZDriver::major()->is_busy();
    }));
    for (const U64 root : roots) {
        heap.cross_vm().export_roots().RemoveExportRoot(root);
    }
    mutators.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_RUNTIME_OTHER_VM_TEST(Wave1RuntimeA, ExplicitZeroSoftLimitPreservesBaseline)
{
    GC_EXPECT_EQ(setenv("cjHeapSize", "2GB", 1), 0);
    GC_EXPECT_EQ(setenv("cjUncommit", "0", 1), 0);
    GC_EXPECT_EQ(unsetenv("cjSoftMaxHeapSize"), 0);
    GC_EXPECT_EQ(setenv("cjDynamicSoftMaxHeapSize", "true", 1), 0);
    RuntimeParam params{};
    params.heapParam.softHeapSize = 0;
    params.heapParam.softHeapSizeSet = true;
    params.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&params), E_OK);
    auto& heap = Heap::GetHeap();
    GC_EXPECT_EQ(heap.soft_max_capacity(), size_t{0});
    GC_EXPECT_FALSE(ZHeuristics::use_dynamic_soft_max());
    GC_EXPECT_EQ(ZSoftMaxPolicy::warmup_threshold(0, 2 * GB, 0), size_t{0});
    GC_EXPECT_EQ(ZHeuristics::effective_medium_page_size(0), ZPageSizeMediumMax);
    auto& mutators = MutatorManager::Instance();
    mutators.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    {
        DriverLocker driverPause;
        // Drain initial 8 MiB primed cache so the Medium allocation exercises the cold commit path.
        ZPage* drain = Heap::alloc_page(8 * MB, ZPageType::large, PageAge::old, NonBlockingAllocationFlags());
        GC_EXPECT_TRUE(drain != nullptr);
        ScopedObjectAccess access;
        const uintptr_t addr = heap.object_allocator().alloc(ZObjectSizeLimitSmall + ZObjectAlignmentMedium);
        GC_EXPECT_TRUE(addr != 0);
        const auto* page = Heap::page(addr);
        GC_EXPECT_TRUE(page != nullptr && page->is_medium());
        GC_EXPECT_EQ(page->size(), ZPageSizeMediumMax);
        Heap::free_page(drain);
    }
    mutators.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_RUNTIME_OTHER_VM_TEST(Wave1RuntimeA, ExplicitSmallSoftLimitPreservesBaseline)
{
    Start("32MB", "true", false, "2GB");
    auto& heap = Heap::GetHeap();
    GC_EXPECT_EQ(heap.soft_max_capacity(), size_t{32} * MB);
    GC_EXPECT_FALSE(ZHeuristics::use_dynamic_soft_max());
    GC_EXPECT_EQ(ZSoftMaxPolicy::warmup_threshold(32 * MB, 2 * GB, 0), static_cast<size_t>(32 * MB * 0.1));
    GC_EXPECT_EQ(ZHeuristics::effective_medium_page_size(32 * MB), ZPageSizeMediumMax);
    GC_EXPECT_EQ(ZHeuristics::relocation_headroom(32 * MB, size_t{0}), ZHeuristics::relocation_headroom());
    const bool expectedShared = ZHeuristics::significant_heap_overhead() / std::max(1u, ZCPU::count()) >= ZPageSizeSmall;
    GC_EXPECT_EQ(ZHeuristics::use_per_cpu_shared_small_pages(32 * MB), expectedShared);
    auto& mutators = MutatorManager::Instance();
    mutators.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    {
        DriverLocker driverPause;
        ZPage* drain = Heap::alloc_page(8 * MB, ZPageType::large, PageAge::old, NonBlockingAllocationFlags());
        GC_EXPECT_TRUE(drain != nullptr);
        ScopedObjectAccess access;
        const uintptr_t addr = heap.object_allocator().alloc(ZObjectSizeLimitSmall + ZObjectAlignmentMedium);
        GC_EXPECT_TRUE(addr != 0);
        const auto* page = Heap::page(addr);
        GC_EXPECT_TRUE(page != nullptr && page->is_medium());
        GC_EXPECT_EQ(page->size(), ZPageSizeMediumMax);
        Heap::free_page(drain);
    }
    mutators.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_RUNTIME_OTHER_VM_TEST(Wave1RuntimeA, DisabledAhsPreservesBaseline)
{
    Start(nullptr, "0", false, "2GB");
    auto& heap = Heap::GetHeap();
    GC_EXPECT_EQ(heap.soft_max_capacity(), size_t{2} * GB);
    GC_EXPECT_FALSE(ZHeuristics::use_dynamic_soft_max());
    GC_EXPECT_EQ(ZSoftMaxPolicy::warmup_threshold(2 * GB, 2 * GB, 0), static_cast<size_t>(2 * GB * 0.1));
    GC_EXPECT_EQ(ZHeuristics::effective_medium_page_size(32 * MB), ZPageSizeMediumMax);
    auto& mutators = MutatorManager::Instance();
    mutators.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    {
        DriverLocker driverPause;
        ZPage* drain = Heap::alloc_page(8 * MB, ZPageType::large, PageAge::old, NonBlockingAllocationFlags());
        GC_EXPECT_TRUE(drain != nullptr);
        ScopedObjectAccess access;
        const uintptr_t addr = heap.object_allocator().alloc(ZObjectSizeLimitSmall + ZObjectAlignmentMedium);
        GC_EXPECT_TRUE(addr != 0);
        const auto* page = Heap::page(addr);
        GC_EXPECT_TRUE(page != nullptr && page->is_medium());
        GC_EXPECT_EQ(page->size(), ZPageSizeMediumMax);
        Heap::free_page(drain);
    }
    mutators.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

#if defined(__linux__) || defined(hongmeng)
GC_RUNTIME_OTHER_VM_TEST(Wave1RuntimeA, TakeRegionDrivesDirectorReserveRefill)
{
    Start(nullptr, nullptr, false, "2GB");
    auto& regions = Heap::GetHeap().page_allocator();
    {
        DriverLocker driverPause;
        // Drain the initial 8 MiB cache via real TakeRegion (no direct request_ready_reserve call).
        const uint64_t epoch0 = regions.mutator_alloc_epoch();
        ZPage* hold = Heap::alloc_page(8 * MB, ZPageType::large, PageAge::old, NonBlockingAllocationFlags());
        GC_EXPECT_TRUE(hold != nullptr);
        const uint64_t epoch1 = regions.mutator_alloc_epoch();
        GC_EXPECT_TRUE(epoch1 > epoch0);
        // Director must observe the monotonic epoch and drive Uncommitter to refill mapped reserve.
        GC_EXPECT_TRUE(Until([&] { return regions.GetCachedBytes() >= ZGranuleSize; }));
        // Verify monotonic lossless handoff: a new allocation strictly advances past any prior epoch/baseline.
        regions.mark_reserve_epoch_baseline();
        GC_EXPECT_EQ(regions.reserve_epoch_baseline(), regions.mutator_alloc_epoch());
        ZPage* extra = Heap::alloc_page(ZPageSizeSmall, ZPageType::small, PageAge::old, NonBlockingAllocationFlags());
        GC_EXPECT_TRUE(extra != nullptr);
        GC_EXPECT_TRUE(regions.mutator_alloc_epoch() > regions.reserve_epoch_baseline());
        Heap::free_page(extra);
        Heap::free_page(hold);
    }
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_RUNTIME_OTHER_VM_TEST(Wave1RuntimeA, ReserveAdmissionBlocksAtSoftBudget)
{
    Start("12MB");
    auto& mutators = MutatorManager::Instance();
    mutators.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    auto& regions = Heap::GetHeap().page_allocator();
    GC_EXPECT_EQ(regions.GetCachedBytes(), size_t{8} * MB);
    GC_EXPECT_TRUE(regions.TestRefillReadyReserve(32.0 * GB));
    GC_EXPECT_EQ(regions.GetCommittedCapacity(), size_t{12} * MB);
    regions.ResetTestReserveHooks();
    // At soft budget, admission must reject BEFORE attempting any backing commit.
    GC_EXPECT_FALSE(regions.TestRefillReadyReserve(32.0 * GB));
    GC_EXPECT_EQ(regions.TestReserveCommitAttempts(), uint64_t{0});
    GC_EXPECT_EQ(regions.GetCommittedCapacity(), size_t{12} * MB);
    mutators.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_RUNTIME_OTHER_VM_TEST(Wave1RuntimeA, ReservePublishRejectsSoftDropForegroundAndShutdown)
{
    Start("16MB");
    auto& mutators = MutatorManager::Instance();
    mutators.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    auto& regions = Heap::GetHeap().page_allocator();
    GC_EXPECT_EQ(regions.GetCommittedCapacity(), size_t{8} * MB);
    {
        DriverLocker driverPause;
        // 1. Soft limit lowered while reserve batch is in flight -> publish rejects and rolls back.
        regions.SetTestReserveBeforePublish([&] { regions.set_soft_max_capacity(8 * MB); });
        GC_EXPECT_FALSE(regions.TestRefillReadyReserve(32.0 * GB));
        GC_EXPECT_EQ(regions.GetCommittedCapacity(), size_t{8} * MB);
        GC_EXPECT_EQ(regions.GetCachedBytes(), size_t{8} * MB);
        // 2. Foreground allocation consumes budget while reserve is in flight -> publish rejects.
        regions.ResetTestReserveHooks();
        GC_EXPECT_EQ(regions.set_soft_max_capacity(16 * MB), size_t{16} * MB);
        ZPage* hold = Heap::alloc_page(8 * MB, ZPageType::large, PageAge::old, NonBlockingAllocationFlags());
        GC_EXPECT_TRUE(hold != nullptr);
        ZPage* fg = nullptr;
        regions.SetTestReserveBeforePublish([&] {
            fg = Heap::alloc_page(8 * MB, ZPageType::large, PageAge::old, NonBlockingAllocationFlags());
        });
        GC_EXPECT_FALSE(regions.TestRefillReadyReserve(32.0 * GB));
        GC_EXPECT_TRUE(fg != nullptr);
        GC_EXPECT_EQ(regions.GetCommittedCapacity(), size_t{16} * MB);
        Heap::free_page(fg);
        Heap::free_page(hold);
        // 3. Short physical commit publishes only committed prefix and releases remainder.
        regions.ResetTestReserveHooks();
        GC_EXPECT_EQ(regions.set_soft_max_capacity(24 * MB), size_t{24} * MB);
        ZFailLargerCommits = 2 * MB;
        GC_EXPECT_TRUE(regions.TestRefillReadyReserve(32.0 * GB));
        ZFailLargerCommits = 0;
        GC_EXPECT_EQ(regions.GetCommittedCapacity(), size_t{18} * MB);
        GC_EXPECT_EQ(regions.GetCachedBytes(), size_t{18} * MB);
        // 4. Shutdown closes stall queue while reserve is in flight -> publish rejects and rolls back.
        regions.SetTestReserveBeforePublish([&] { regions.StopStalledAllocations(); });
        GC_EXPECT_FALSE(regions.TestRefillReadyReserve(32.0 * GB));
        GC_EXPECT_EQ(regions.GetCommittedCapacity(), size_t{18} * MB);
        GC_EXPECT_EQ(regions.GetCachedBytes(), size_t{18} * MB);
        regions.ResetTestReserveHooks();
    }
    mutators.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_RUNTIME_OTHER_VM_TEST(Wave1RuntimeA, ReserveRollbackPreservesUncommittedBacking)
{
    Start("16MB");
    auto& mutators = MutatorManager::Instance();
    mutators.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    auto& regions = Heap::GetHeap().page_allocator();
    GC_EXPECT_EQ(regions.GetCommittedCapacity(), size_t{8} * MB);
    // 1. Partial punch failure (2 MiB uncommitted of 4 MiB): retained 2 MiB stays in capacity/cache.
    regions.SetTestReserveBeforePublish([&] { regions.set_soft_max_capacity(8 * MB); });
    ZFailUncommitLimit = 2 * MB;
    GC_EXPECT_FALSE(regions.TestRefillReadyReserve(32.0 * GB));
    ZFailUncommitLimit = ~size_t{0};
    GC_EXPECT_EQ(regions.GetCommittedCapacity(), size_t{10} * MB);
    GC_EXPECT_EQ(regions.GetCachedBytes(), size_t{10} * MB);
    // 2. Total punch failure (0 MiB uncommitted of 4 MiB): all 4 MiB stays accounted in capacity/cache.
    GC_EXPECT_EQ(regions.set_soft_max_capacity(16 * MB), size_t{16} * MB);
    regions.SetTestReserveBeforePublish([&] { regions.set_soft_max_capacity(10 * MB); });
    ZFailUncommitLimit = 0;
    GC_EXPECT_FALSE(regions.TestRefillReadyReserve(32.0 * GB));
    ZFailUncommitLimit = ~size_t{0};
    regions.ResetTestReserveHooks();
    GC_EXPECT_EQ(regions.GetCommittedCapacity(), size_t{14} * MB);
    GC_EXPECT_EQ(regions.GetCachedBytes(), size_t{14} * MB);
    // Verify the retained granules remain validly mapped and usable under sole cache ownership.
    {
        DriverLocker driverPause;
        ZPage* page = Heap::alloc_page(14 * MB, ZPageType::large, PageAge::old, NonBlockingAllocationFlags());
        GC_EXPECT_TRUE(page != nullptr);
        *reinterpret_cast<uint64_t*>(page->GetRegionStart() + 4096) = 0x51a7beefULL;
        GC_EXPECT_EQ(*reinterpret_cast<uint64_t*>(page->GetRegionStart() + 4096), uint64_t{0x51a7beefULL});
        Heap::free_page(page);
    }
    mutators.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}
#endif

#if defined(__linux__) || defined(hongmeng)
GC_RUNTIME_OTHER_VM_TEST(Wave1RuntimeA, ReadyReserveStopsAtSoftBudget)
{
    Start("12MB");
    auto& regions = Heap::GetHeap().page_allocator();
    GC_EXPECT_EQ(regions.GetCachedBytes(), size_t{8} * MB);
    GC_EXPECT_FALSE(Uncommitter::Enabled());
    // 32 MiB of desired stock, but only 4 MiB of heap growth is admissible.
    regions.request_ready_reserve(32.0 * GB);
    GC_EXPECT_TRUE(Until([&] { return regions.GetCachedBytes() == 12 * MB; }));
    GC_EXPECT_EQ(regions.GetCommittedCapacity(), size_t{12} * MB);
    for (int i = 0; i < 3; ++i) {
        regions.request_ready_reserve(32.0 * GB);
    }
    // A larger budget proves this request can actually produce more mapped
    // pages. The next increase is still bounded by the new budget.
    GC_EXPECT_EQ(regions.set_soft_max_capacity(16 * MB), size_t{16} * MB);
    regions.request_ready_reserve(32.0 * GB);
    GC_EXPECT_TRUE(Until([&] { return regions.GetCachedBytes() == 16 * MB; }));
    GC_EXPECT_EQ(regions.GetCommittedCapacity(), size_t{16} * MB);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}
#endif

GC_COMPONENT_OTHER_VM_TEST(Wave1RuntimeA, HarvestsFragmentedCacheBeforeGrowth)
{
    SoftMaxHeapSize.store(8 * MB);
    CreateStandaloneHeap(32);
    ZStat::Initialize();
    ZAllocationFlags flags;
    flags.set_non_blocking();
    ZPage* pages[4];
    for (auto& page : pages) {
        page = Heap::alloc_page(ZGranuleSize, ZPageType::large, PageAge::old, flags);
        GC_EXPECT_TRUE(page != nullptr);
    }
    Heap::free_page(pages[0]);
    Heap::free_page(pages[2]);
    auto& regions = Heap::GetHeap().page_allocator();
    GC_EXPECT_EQ(regions.GetCommittedCapacity(), size_t{8} * MB);
    GC_EXPECT_EQ(regions.GetCachedBytes(), size_t{4} * MB);
    ZPage* reclaimed = Heap::alloc_page(2 * ZGranuleSize, ZPageType::large, PageAge::old, flags);
    GC_EXPECT_TRUE(reclaimed != nullptr);
    GC_EXPECT_EQ(regions.GetCommittedCapacity(), size_t{8} * MB);
    GC_EXPECT_EQ(regions.GetCachedBytes(), size_t{0});
    Heap::free_page(reclaimed);
    Heap::free_page(pages[1]);
    Heap::free_page(pages[3]);
}

GC_COMPONENT_OTHER_VM_TEST(Wave1RuntimeA, AboveSoftCanGrowWithEmptyMappedCache)
{
    SoftMaxHeapSize.store(8 * MB);
    CreateStandaloneHeap(32);
    ZStat::Initialize();
    constexpr size_t initial = 8 * MB;
    auto* first = Heap::alloc_page(initial, ZPageType::large, PageAge::old, NonBlockingAllocationFlags());
    GC_EXPECT_TRUE(first != nullptr);
    auto& regions = Heap::GetHeap().page_allocator();
    GC_EXPECT_EQ(regions.GetCachedBytes(), size_t{0});
    GC_EXPECT_EQ(regions.GetCommittedCapacity(), initial);
    auto* second = Heap::alloc_page(2 * ZGranuleSize, ZPageType::large, PageAge::old, NonBlockingAllocationFlags());
    GC_EXPECT_TRUE(second != nullptr);
    GC_EXPECT_EQ(regions.GetCommittedCapacity(), initial + 2 * ZGranuleSize);
    Heap::free_page(second);
    Heap::free_page(first);
}

#if defined(__linux__)
GC_RUNTIME_OTHER_VM_TEST(Wave1RuntimeA, NativeSchedulerUsesAffinity)
{
    Start(nullptr, "0", true);
    cpu_set_t mask;
    GC_EXPECT_EQ(sched_getaffinity(0, sizeof(mask), &mask), 0);
    GC_EXPECT_EQ(CangjieRuntime::GetConcurrencyParam().processorNum, static_cast<uint32_t>(CPU_COUNT(&mask)));
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_RUNTIME_OTHER_VM_TEST(Wave1RuntimeA, ManagedSchedulerUsesAffinity)
{
    GC_EXPECT_EQ(unsetenv("cjProcessorNum"), 0);
    static const RuntimeConfigEntryV1 entries[] = {{"cjHeapSize", "2GB"}};
    CJ_MRT_CjRuntimeInitWithConfigV1(entries, 1);
    cpu_set_t mask;
    GC_EXPECT_EQ(sched_getaffinity(0, sizeof(mask), &mask), 0);
    GC_EXPECT_EQ(CangjieRuntime::GetConcurrencyParam().processorNum, static_cast<uint32_t>(CPU_COUNT(&mask)));
}
#endif

GC_COMPONENT_OTHER_VM_TEST(Wave1RuntimeA, UncommitDelayDefaultAndOverride)
{
    GC_EXPECT_EQ(Uncommitter::ParseDelayNs(nullptr), 10ULL * SECOND_TO_NANO_SECOND);
    GC_EXPECT_EQ(Uncommitter::ParseDelayNs("25s"), 25ULL * SECOND_TO_NANO_SECOND);
}

#if defined(__linux__) && defined(__GLIBC__)
GC_COMPONENT_OTHER_VM_TEST(Wave1RuntimeA, ForwardingShrinkReleasesMappedPeak)
{
    // Force a dedicated mmap for the peak arena in this subprocess.
    GC_EXPECT_EQ(mallopt(M_MMAP_THRESHOLD, 128 * KB), 1);
    ZForwardingAllocator arena(4 * MB);
    const size_t page_size = static_cast<size_t>(sysconf(_SC_PAGESIZE));
    const uintptr_t old_page = AlignDown(reinterpret_cast<uintptr_t>(arena.alloc(16)), page_size);
    unsigned char resident = 0;
    GC_EXPECT_EQ(mincore(reinterpret_cast<void*>(old_page), page_size, &resident), 0);
    arena.reset(4 * KB);
    GC_EXPECT_EQ(arena.size(), size_t{4} * KB);
    GC_EXPECT_TRUE(arena.alloc(16) != nullptr);
    GC_EXPECT_EQ(mincore(reinterpret_cast<void*>(old_page), page_size, &resident), -1);
    GC_EXPECT_EQ(errno, ENOMEM);
}

GC_COMPONENT_OTHER_VM_TEST(Wave1RuntimeA, RelocationSetResetReleasesMappedPeak)
{
    GC_EXPECT_EQ(mallopt(M_MMAP_THRESHOLD, 128 * KB), 1);
    CreateStandaloneHeap(32);
    ThreadLocal::SetThreadType(ThreadType::FP_THREAD);
    ZStat::Initialize();
    auto& generation = *ZGeneration::old();
    ZPage* pages[2];
    for (auto& page : pages) {
        page = Heap::alloc_page(ZPageSizeSmall, ZPageType::small, PageAge::old, NonBlockingAllocationFlags());
        GC_EXPECT_TRUE(page != nullptr);
    }
    GenerationSequenceFixture::Advance(generation);
    for (ZPage* page : pages) {
        bool increment = false;
        page->livemap().set(ZGenerationId::old, 0, false, increment);
        page->inc_live(33000, 528000);
    }
    InitializeGenerationWorkers(generation, 1);
    generation.Workers()->set_active_workers(1);
    generation.select_relocation_set(false);
    GC_EXPECT_EQ(generation.relocation_set().nforwardings(), size_t{2});
    ZRelocationSetIterator iterator(&generation.relocation_set());
    ZForwarding* forwarding = nullptr;
    GC_EXPECT_TRUE(iterator.next(&forwarding));
    GC_EXPECT_TRUE(forwarding->length() * sizeof(ZForwardingEntry) >= MB);
    const size_t page_size = static_cast<size_t>(sysconf(_SC_PAGESIZE));
    const uintptr_t arena_page = AlignDown(reinterpret_cast<uintptr_t>(forwarding), page_size);
    unsigned char resident = 0;
    GC_EXPECT_EQ(mincore(reinterpret_cast<void*>(arena_page), page_size, &resident), 0);
    generation.reset_relocation_set();
    GC_EXPECT_EQ(generation.relocation_set().nforwardings(), size_t{0});
    GC_EXPECT_EQ(mincore(reinterpret_cast<void*>(arena_page), page_size, &resident), -1);
    GC_EXPECT_EQ(errno, ENOMEM);
    for (ZPage* page : pages) {
        Heap::free_page(page);
    }
}
#endif
