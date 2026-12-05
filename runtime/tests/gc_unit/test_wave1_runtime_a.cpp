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
#include "Heap/z/concurrentGCBreakpoints.hpp"
#include "Heap/z/zCPU.inline.hpp"
#include "Heap/z/zDirector.hpp"
#include "Heap/z/zDriver.hpp"
#include "Heap/z/zForwardingAllocator.inline.hpp"
#include "Heap/z/zGeneration.hpp"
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
bool Until(Predicate predicate, std::chrono::milliseconds timeout = std::chrono::milliseconds(3000))
{
    const auto end = std::chrono::steady_clock::now() + timeout;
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
    const auto* page = Heap::page(to_zaddress_unsafe(address));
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
    // Dynamic soft-max mode requires SoftMaxHeapSize != 0 (unified use_dynamic_soft_max gate).
    SoftMaxHeapSize.store(32 * MB, std::memory_order_release);
    GC_EXPECT_EQ(ZSoftMaxPolicy::warmup_threshold(32 * MB, 2 * GB, 0), size_t{8} * MB);
    GC_EXPECT_EQ(ZSoftMaxPolicy::warmup_threshold(32 * MB, 2 * GB, 1), size_t{16} * MB);
    GC_EXPECT_EQ(ZSoftMaxPolicy::warmup_threshold(32 * MB, 2 * GB, 2), size_t{24} * MB);
    // Soft-max expansion during warmup must not push back an already-due stage.
    GC_EXPECT_EQ(ZSoftMaxPolicy::warmup_threshold(480 * MB, 2 * GB, 2), size_t{24} * MB);
    // Small legal hard heap (16 MiB) caps warmup thresholds within reachable heap size.
    GC_EXPECT_EQ(ZSoftMaxPolicy::warmup_threshold(16 * MB, 16 * MB, 0), size_t{4} * MB);
    GC_EXPECT_EQ(ZSoftMaxPolicy::warmup_threshold(16 * MB, 16 * MB, 1), size_t{8} * MB);
    GC_EXPECT_EQ(ZSoftMaxPolicy::warmup_threshold(16 * MB, 16 * MB, 2), size_t{12} * MB);
    // Unified use_dynamic_soft_max() returns static soft * pct when SoftMaxHeapSize == 0.
    SoftMaxHeapSize.store(0, std::memory_order_release);
    GC_EXPECT_EQ(ZSoftMaxPolicy::warmup_threshold(32 * MB, 2 * GB, 0), static_cast<size_t>(32 * MB * 0.1));
    GC_EXPECT_EQ(ZSoftMaxPolicy::proactive_time(2.0, 0.0), 2.0);
    GC_EXPECT_EQ(ZSoftMaxPolicy::proactive_time(2.0, 100.0), 4.0);
}

GC_RUNTIME_OTHER_VM_TEST(Wave1RuntimeA, SmallHardHeapReachesThirdWarmup)
{
    Start(nullptr, nullptr, false, "16MB");
    auto& heap = Heap::GetHeap();
    GC_EXPECT_EQ(heap.GetMaxCapacity(), size_t{16} * MB);
    auto& mutators = MutatorManager::Instance();
    mutators.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    std::vector<U64> roots;
    {
        ScopedObjectAccess access;
        roots = AllocateRootedCapacity(12 * MB, true);
    }
    GC_EXPECT_TRUE(Until([&] {
        return heap.old().CycleStats().Stats(TimeUtil::NanoSeconds()).warmupCycles >= 3;
    }, std::chrono::milliseconds(1500)));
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
    Start(nullptr, nullptr, false, "32MB");
    auto& heap = Heap::GetHeap();
    auto& regions = heap.page_allocator();
    auto& mutators = MutatorManager::Instance();
    mutators.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    std::vector<U64> roots;
    {
        ScopedObjectAccess access;
        roots = AllocateRootedCapacity(24 * MB, true);
    }
    GC_EXPECT_TRUE(Until([&] {
        return heap.old().CycleStats().Stats(TimeUtil::NanoSeconds()).isWarm;
    }));
    const uint32_t oldBefore = heap.old().seqnum();
    ConcurrentGCBreakpoints::AcquireControl();
    GC_EXPECT_TRUE(ConcurrentGCBreakpoints::RunTo("AFTER MARKING STARTED"));
    GC_EXPECT_TRUE(Until([&] { return !ZDriver::minor()->is_busy(); }));
    bool minorBusyAfterDirector = false;
    bool minorBusyAfterStall = false;
    bool stalledPageValid = false;
    bool stillWaitingBeforeUnlock = false;
    {
        // Hold DriverLocker while letting the in-flight Major GC advance past
        // select_relocation_set() and deterministically park at zGeneration.cpp:882.
        DriverLocker driverHold;
        ConcurrentGCBreakpoints::ReleaseControl();
        GC_EXPECT_TRUE(Until([&] { return ZGenerationOld::is_any_waiting_for_driver_lock(); }));
        // Push young usage >= 6 MiB (>5% so is_young_small is false) and total
        // usage to 30 MiB (free == 0 <= 5% so rule_minor_high_usage is true).
        // DriverLocker prevents any Minor GC from running while we hold these pages.
        std::vector<ZPage*> pressurePages;
        while (regions.GetAllocatedSize() < 30 * MB) {
            ZPage* page = Heap::alloc_page(ZPageSizeSmall, ZPageType::small, PageAge::eden,
                                           NonBlockingAllocationFlags());
            GC_EXPECT_TRUE(page != nullptr);
            if (page == nullptr) { break; }
            pressurePages.push_back(page);
        }
        GC_EXPECT_TRUE(regions.GetAllocatedSize() >= 30 * MB);
        // Exercise real ZDirector ticks under high-usage pressure: Director must
        // yield minor dispatch while Major is waiting at zGeneration.cpp:882.
        const uint64_t ticksBefore = ZWave1DirectorTestAccess::TestTickCount();
        ZDirector::evaluate_rules();
        GC_EXPECT_TRUE(Until([&] { return ZWave1DirectorTestAccess::TestTickCount() >= ticksBefore + 4; }));
        minorBusyAfterDirector = ZDriver::minor()->is_busy();
        // Fill the remaining 2 MiB and verify direct StallAllocation / RestartGC
        // paths (zPageAllocator.cpp:796,870) also yield minor dispatch.
        while (regions.GetAllocatedSize() < 32 * MB) {
            ZPage* page = Heap::alloc_page(ZPageSizeSmall, ZPageType::small, PageAge::eden,
                                           NonBlockingAllocationFlags());
            GC_EXPECT_TRUE(page != nullptr);
            if (page == nullptr) { break; }
            pressurePages.push_back(page);
        }
        std::atomic<ZPage*> stalledPage{ nullptr };
        std::thread staller([&] {
            stalledPage.store(Heap::alloc_page(ZPageSizeSmall, ZPageType::small, PageAge::eden,
                                               ZAllocationFlags()), std::memory_order_release);
        });
        const bool enteredStall = Until([&] { return regions.IsAllocationStalling(); });
        if (enteredStall) {
            regions.HandleAllocStallingForYoung();
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
        minorBusyAfterStall = ZDriver::minor()->is_busy();
        // Always satisfy and join staller before any throwing GC_EXPECT so
        // red-turning cuts never unwind past an unjoined std::thread.
        if (!pressurePages.empty()) {
            Heap::free_page(pressurePages.back());
            pressurePages.pop_back();
        }
        staller.join();
        ZPage* got = stalledPage.load(std::memory_order_acquire);
        stalledPageValid = (got != nullptr);
        if (got != nullptr) { Heap::free_page(got); }
        for (ZPage* page : pressurePages) {
            Heap::free_page(page);
        }
        stillWaitingBeforeUnlock = ZGenerationOld::is_any_waiting_for_driver_lock();
        GC_EXPECT_TRUE(enteredStall);
    }
    GC_EXPECT_TRUE(stalledPageValid);
    GC_EXPECT_TRUE(stillWaitingBeforeUnlock);
    GC_EXPECT_FALSE(minorBusyAfterDirector);
    GC_EXPECT_FALSE(minorBusyAfterStall);
    GC_EXPECT_TRUE(Until([&] {
        return !ZGenerationOld::is_any_waiting_for_driver_lock() &&
               heap.old().seqnum() > oldBefore && !ZDriver::major()->is_busy();
    }));
    for (const U64 root : roots) {
        heap.cross_vm().export_roots().RemoveExportRoot(root);
    }
    mutators.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_RUNTIME_OTHER_VM_TEST(Wave1RuntimeA, MajorLockHandoffClosesToctouAndEpilogue)
{
    Start(nullptr, nullptr, false, "32MB");
    auto& heap = Heap::GetHeap();
    auto& regions = heap.page_allocator();
    auto& mutators = MutatorManager::Instance();
    mutators.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    std::vector<U64> roots;
    {
        ScopedObjectAccess access;
        roots = AllocateRootedCapacity(24 * MB, true);
    }
    GC_EXPECT_TRUE(Until([&] {
        return heap.old().CycleStats().Stats(TimeUtil::NanoSeconds()).isWarm;
    }));
    const uint32_t oldBefore = heap.old().seqnum();
    ConcurrentGCBreakpoints::AcquireControl();
    GC_EXPECT_TRUE(ConcurrentGCBreakpoints::RunTo("AFTER MARKING STARTED"));
    GC_EXPECT_TRUE(Until([&] { return !ZDriver::minor()->is_busy(); }));

    // Part A: Pin ZDirector strictly after make_minor_gc_decision() has decided
    // to dispatch minor (while major waiting == false), then let Major reach
    // zGeneration.cpp:905 and publish waiting == true before Director resumes
    // into dispatch_minor_unless_major_waiting().
    std::atomic<bool> toctouReached{ false };
    std::atomic<bool> toctouResume{ false };
    std::atomic<uint64_t> toctouTick{ 0 };
    std::atomic<bool> atEpilogue{ false };
    std::atomic<bool> epilogueHoldAcquired{ false };
    bool majorParkedInToctou = false;
    bool minorBusyAfterToctou = true;
    bool epilogueWaitPublished = false;
    bool minorRejectedAtEpilogue = false;
    bool minorBusyAtEpilogue = true;

    ZWave1GenerationTestAccess::SetTestBeforeEpilogueLock([&] {
        atEpilogue.store(true, std::memory_order_release);
        (void)Until([&] { return epilogueHoldAcquired.load(std::memory_order_acquire); });
    });

    {
        DriverLocker driverHold;
        std::vector<ZPage*> pressurePages;
        while (regions.GetAllocatedSize() < 30 * MB) {
            ZPage* page = Heap::alloc_page(ZPageSizeSmall, ZPageType::small, PageAge::eden,
                                           NonBlockingAllocationFlags());
            if (page == nullptr) { break; }
            pressurePages.push_back(page);
        }
        ZWave1DirectorTestAccess::SetTestBeforeMinorDispatch([&] {
            toctouTick.store(ZWave1DirectorTestAccess::TestTickCount(), std::memory_order_release);
            toctouReached.store(true, std::memory_order_release);
            (void)Until([&] { return toctouResume.load(std::memory_order_acquire); });
        });
        ZDirector::evaluate_rules();
        const bool enteredToctou = Until([&] { return toctouReached.load(std::memory_order_acquire); });
        // Now release Major from concurrent_mark() while Director is parked right
        // before minor submission, so Major publishes _waiting_for_driver_lock=true.
        ConcurrentGCBreakpoints::ReleaseControl();
        majorParkedInToctou = Until([&] { return ZGenerationOld::is_any_waiting_for_driver_lock(); });
        toctouResume.store(true, std::memory_order_release);
        if (enteredToctou) {
            (void)Until([&] {
                return ZWave1DirectorTestAccess::TestTickCount() > toctouTick.load(std::memory_order_acquire);
            });
        }
        ZWave1DirectorTestAccess::SetTestBeforeMinorDispatch(nullptr);
        minorBusyAfterToctou = ZDriver::minor()->is_busy();
        for (ZPage* page : pressurePages) {
            Heap::free_page(page);
        }
        GC_EXPECT_TRUE(enteredToctou);
    }

    // Part B: Verify ZGenerationCollectionScopeOld epilogue re-acquire publishes
    // _waiting_for_driver_lock=true before ~DriverUnlocker() acquires DriverLocker.
    const bool reachedEpilogue = Until([&] { return atEpilogue.load(std::memory_order_acquire); });
    if (reachedEpilogue) {
        DriverLocker epilogueHold;
        epilogueHoldAcquired.store(true, std::memory_order_release);
        epilogueWaitPublished = Until([&] {
            return ZGenerationOld::is_any_waiting_for_driver_lock();
        }, std::chrono::milliseconds(400));
        if (epilogueWaitPublished) {
            minorRejectedAtEpilogue = !ZGenerationOld::dispatch_minor_unless_major_waiting(
                ZDriverRequest(GC_REASON_ALLOCATION_STALL, ZYoungGCThreads, 0));
            minorBusyAtEpilogue = ZDriver::minor()->is_busy();
        }
    } else {
        epilogueHoldAcquired.store(true, std::memory_order_release);
    }
    ZWave1GenerationTestAccess::SetTestBeforeEpilogueLock(nullptr);

    GC_EXPECT_TRUE(Until([&] {
        return !ZGenerationOld::is_any_waiting_for_driver_lock() &&
               heap.old().seqnum() > oldBefore && !ZDriver::major()->is_busy();
    }));
    GC_EXPECT_TRUE(majorParkedInToctou);
    GC_EXPECT_FALSE(minorBusyAfterToctou);
    GC_EXPECT_TRUE(reachedEpilogue);
    GC_EXPECT_TRUE(epilogueWaitPublished);
    GC_EXPECT_TRUE(minorRejectedAtEpilogue);
    GC_EXPECT_FALSE(minorBusyAtEpilogue);
    for (const U64 root : roots) {
        heap.cross_vm().export_roots().RemoveExportRoot(root);
    }
    mutators.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_RUNTIME_OTHER_VM_TEST(Wave1RuntimeA, MajorLockReleaseWakesDeferredYoungStall)
{
    // Static 64 MiB heap before warmup completes (isTimeTrustable == false) with
    // 62 MiB old + 2 MiB unrooted eden (young_used = 3.125% <= 5% -> is_young_small).
    // All three ZDirector minor rules are false, and Major is held before epilogue
    // HandleAllocStallingForOld(), so ONLY the post-DriverLocker callback
    // HandleAllocStallingForYoung() can wake the deferred young stall without any
    // manual page freeing.
    Start("64MB", "0", false, "64MB");
    auto& heap = Heap::GetHeap();
    auto& regions = heap.page_allocator();
    auto& mutators = MutatorManager::Instance();
    mutators.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);

    ConcurrentGCBreakpoints::AcquireControl();
    GC_EXPECT_TRUE(ConcurrentGCBreakpoints::RunTo("AFTER MARKING STARTED"));
    GC_EXPECT_TRUE(Until([&] { return !ZDriver::minor()->is_busy(); }));

    std::atomic<bool> atEpilogue{ false };
    std::atomic<bool> releaseEpilogue{ false };
    ZWave1GenerationTestAccess::SetTestBeforeEpilogueLock([&] {
        atEpilogue.store(true, std::memory_order_release);
        (void)Until([&] { return releaseEpilogue.load(std::memory_order_acquire); });
    });

    std::vector<ZPage*> oldPages;
    ZPage* unrootedEden = nullptr;
    std::atomic<ZPage*> stalledPage{ nullptr };
    std::atomic<bool> stalledDone{ false };
    bool enteredStall = false;
    bool minorBusyWhileMajorWaiting = true;
    std::thread staller;
    {
        DriverLocker driverHold;
        ConcurrentGCBreakpoints::ReleaseControl();
        GC_EXPECT_TRUE(Until([&] { return ZGenerationOld::is_any_waiting_for_driver_lock(); }));
        while (regions.GetAllocatedSize() < 62 * MB) {
            ZPage* page = Heap::alloc_page(ZPageSizeSmall, ZPageType::small, PageAge::old,
                                           NonBlockingAllocationFlags());
            if (page == nullptr) { break; }
            oldPages.push_back(page);
        }
        unrootedEden = Heap::alloc_page(ZPageSizeSmall, ZPageType::small, PageAge::eden,
                                        NonBlockingAllocationFlags());
        GC_EXPECT_TRUE(unrootedEden != nullptr);
        GC_EXPECT_EQ(regions.GetAllocatedSize(), size_t{64} * MB);
        staller = std::thread([&] {
            stalledPage.store(Heap::alloc_page(ZPageSizeSmall, ZPageType::small, PageAge::old,
                                               ZAllocationFlags()), std::memory_order_release);
            stalledDone.store(true, std::memory_order_release);
        });
        enteredStall = Until([&] { return regions.IsAllocationStalling(); });
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
        minorBusyWhileMajorWaiting = ZDriver::minor()->is_busy();
        // Release DriverLocker WITHOUT freeing any page: only Major's post-lock
        // HandleAllocStallingForYoung() can dispatch Minor to reclaim unrootedEden.
    }

    const bool wokeByUnlockCallback = Until([&] {
        return stalledDone.load(std::memory_order_acquire);
    }, std::chrono::milliseconds(600));
    const bool reachedEpilogue = Until([&] { return atEpilogue.load(std::memory_order_acquire); });

    // Cleanup before throwing assertions: if the cut disabled the post-lock wakeup,
    // free one page now only so staller joins cleanly.
    if (!wokeByUnlockCallback && !oldPages.empty()) {
        Heap::free_page(oldPages.back());
        oldPages.pop_back();
    }
    if (staller.joinable()) {
        staller.join();
    }
    ZPage* got = stalledPage.load(std::memory_order_acquire);
    const bool stalledPageValid = (got != nullptr);
    if (got != nullptr) {
        Heap::free_page(got);
    }
    if (!wokeByUnlockCallback && unrootedEden != nullptr) {
        Heap::free_page(unrootedEden);
    }
    for (ZPage* page : oldPages) {
        Heap::free_page(page);
    }
    releaseEpilogue.store(true, std::memory_order_release);
    ZWave1GenerationTestAccess::SetTestBeforeEpilogueLock(nullptr);
    GC_EXPECT_TRUE(Until([&] { return !ZDriver::major()->is_busy(); }));

    GC_EXPECT_TRUE(enteredStall);
    GC_EXPECT_FALSE(minorBusyWhileMajorWaiting);
    GC_EXPECT_TRUE(reachedEpilogue);
    GC_EXPECT_TRUE(wokeByUnlockCallback);
    GC_EXPECT_TRUE(stalledPageValid);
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
        const auto* page = Heap::page(to_zaddress_unsafe(addr));
        GC_EXPECT_TRUE(page != nullptr && page->is_medium());
        GC_EXPECT_EQ(page->size(), ZPageSizeMediumMax);
        Heap::free_page(drain);
    }
    GC_EXPECT_EQ(heap.soft_max_capacity(), size_t{0});
    GC_EXPECT_FALSE(ZHeuristics::use_dynamic_soft_max());
    GC_EXPECT_EQ(ZSoftMaxPolicy::warmup_threshold(0, 2 * GB, 0), size_t{0});
    GC_EXPECT_EQ(ZHeuristics::effective_medium_page_size(0), ZPageSizeMediumMax);
    mutators.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_RUNTIME_OTHER_VM_TEST(Wave1RuntimeA, ExplicitSmallSoftLimitPreservesBaseline)
{
    Start("32MB", "true", false, "2GB");
    auto& heap = Heap::GetHeap();
    auto& mutators = MutatorManager::Instance();
    mutators.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    {
        DriverLocker driverPause;
        ZPage* drain = Heap::alloc_page(8 * MB, ZPageType::large, PageAge::old, NonBlockingAllocationFlags());
        GC_EXPECT_TRUE(drain != nullptr);
        ScopedObjectAccess access;
        const uintptr_t addr = heap.object_allocator().alloc(ZObjectSizeLimitSmall + ZObjectAlignmentMedium);
        GC_EXPECT_TRUE(addr != 0);
        const auto* page = Heap::page(to_zaddress_unsafe(addr));
        GC_EXPECT_TRUE(page != nullptr && page->is_medium());
        GC_EXPECT_EQ(page->size(), ZPageSizeMediumMax);
        Heap::free_page(drain);
    }
    GC_EXPECT_EQ(heap.soft_max_capacity(), size_t{32} * MB);
    GC_EXPECT_FALSE(ZHeuristics::use_dynamic_soft_max());
    GC_EXPECT_EQ(ZSoftMaxPolicy::warmup_threshold(32 * MB, 2 * GB, 0), static_cast<size_t>(32 * MB * 0.1));
    GC_EXPECT_EQ(ZHeuristics::effective_medium_page_size(32 * MB), ZPageSizeMediumMax);
    GC_EXPECT_EQ(ZHeuristics::relocation_headroom(32 * MB, size_t{0}), ZHeuristics::relocation_headroom());
    const bool expectedShared = ZHeuristics::significant_heap_overhead() / std::max(1u, ZCPU::count()) >= ZPageSizeSmall;
    GC_EXPECT_EQ(ZHeuristics::use_per_cpu_shared_small_pages(32 * MB), expectedShared);
    mutators.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_RUNTIME_OTHER_VM_TEST(Wave1RuntimeA, DisabledAhsPreservesBaseline)
{
    Start(nullptr, "0", false, "2GB");
    auto& heap = Heap::GetHeap();
    auto& mutators = MutatorManager::Instance();
    mutators.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    {
        DriverLocker driverPause;
        ZPage* drain = Heap::alloc_page(8 * MB, ZPageType::large, PageAge::old, NonBlockingAllocationFlags());
        GC_EXPECT_TRUE(drain != nullptr);
        ScopedObjectAccess access;
        const uintptr_t addr = heap.object_allocator().alloc(ZObjectSizeLimitSmall + ZObjectAlignmentMedium);
        GC_EXPECT_TRUE(addr != 0);
        const auto* page = Heap::page(to_zaddress_unsafe(addr));
        GC_EXPECT_TRUE(page != nullptr && page->is_medium());
        GC_EXPECT_EQ(page->size(), ZPageSizeMediumMax);
        Heap::free_page(drain);
    }
    GC_EXPECT_EQ(heap.soft_max_capacity(), size_t{2} * GB);
    GC_EXPECT_FALSE(ZHeuristics::use_dynamic_soft_max());
    GC_EXPECT_EQ(ZSoftMaxPolicy::warmup_threshold(2 * GB, 2 * GB, 0), static_cast<size_t>(2 * GB * 0.1));
    GC_EXPECT_EQ(ZHeuristics::effective_medium_page_size(32 * MB), ZPageSizeMediumMax);
    mutators.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_RUNTIME_OTHER_VM_TEST(Wave1RuntimeA, HeadroomTracksLargestLiveMediumAcrossShrink)
{
    Start(nullptr, nullptr, false, "2GB");
    auto& heap = Heap::GetHeap();
    auto& regions = heap.page_allocator();
    auto& mutators = MutatorManager::Instance();
    mutators.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    {
        DriverLocker driverPause;
        regions.set_soft_max_capacity(size_t{1} * GB);
        GC_EXPECT_EQ(ZHeuristics::effective_medium_page_size(size_t{1} * GB), ZPageSizeMediumMax);
        ZPage* drain = Heap::alloc_page(8 * MB, ZPageType::large, PageAge::old, NonBlockingAllocationFlags());
        GC_EXPECT_TRUE(drain != nullptr);
        ZPage* largeMedium = Heap::alloc_page(ZPageSizeMediumMax, ZPageType::medium, PageAge::old,
                                              NonBlockingAllocationFlags());
        GC_EXPECT_TRUE(largeMedium != nullptr);
        GC_EXPECT_EQ(largeMedium->size(), ZPageSizeMediumMax);
        GC_EXPECT_EQ(regions.largest_medium_page_size(), ZPageSizeMediumMax);
        // Shrink soft_max back to 32 MiB while the 32 MiB Medium page remains live:
        // new Medium tier drops to 4 MiB, but Director headroom preserves the 32 MiB tier.
        regions.set_soft_max_capacity(32 * MB);
        GC_EXPECT_EQ(ZHeuristics::effective_medium_page_size(32 * MB), ZPageSizeMediumMin);
        GC_EXPECT_EQ(regions.largest_medium_page_size(), ZPageSizeMediumMax);
        GC_EXPECT_EQ(ZHeuristics::relocation_headroom(32 * MB, regions.largest_medium_page_size()),
                     ZGranuleSize + ZPageSizeMediumMax);
        // Once the large Medium page is released, headroom falls back to the small-only baseline.
        Heap::free_page(largeMedium);
        GC_EXPECT_EQ(regions.largest_medium_page_size(), size_t{0});
        GC_EXPECT_EQ(ZHeuristics::relocation_headroom(32 * MB, regions.largest_medium_page_size()),
                     ZGranuleSize);
        Heap::free_page(drain);
    }
    mutators.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_RUNTIME_OTHER_VM_TEST(Wave1RuntimeA, HeapAccountingSmallEdenUnderDriverLocker)
{
    // Controlled no-GC arm at the exact 32 MiB soft limit matching
    // AllocationTransaction.HeapAccountingSmallEden: holding DriverLocker
    // prevents concurrent Warmup #1 from reclaiming manual unrooted pages.
    Start(nullptr, nullptr, false, "256MB");
    auto& heap = Heap::GetHeap();
    auto& manager = heap.page_allocator();
    GC_EXPECT_EQ(heap.soft_max_capacity(), size_t{32} * MB);
    {
        DriverLocker driverPause;
        const size_t used = manager.GetUsedBytes();
        const size_t youngBefore = manager.used_generation(ZGenerationId::young);
        const size_t oldBefore = manager.used_generation(ZGenerationId::old);
        ZPage* eden = Heap::alloc_page(ZPageSizeSmall, ZPageType::small, PageAge::eden,
                                       NonBlockingAllocationFlags());
        GC_EXPECT_TRUE(eden != nullptr);
        GC_EXPECT_EQ(manager.GetUsedBytes(), used + ZPageSizeSmall);
        GC_EXPECT_EQ(manager.used_generation(ZGenerationId::young), youngBefore + ZPageSizeSmall);
        heap.undo_alloc_page(eden);
        GC_EXPECT_EQ(manager.GetUsedBytes(), used);
        GC_EXPECT_EQ(manager.used_generation(ZGenerationId::young), youngBefore);
        ZPage* old = Heap::alloc_page(ZPageSizeSmall, ZPageType::small, PageAge::old,
                                      NonBlockingAllocationFlags());
        ZPage* large = Heap::alloc_page(8 * MB, ZPageType::large, PageAge::eden,
                                        NonBlockingAllocationFlags());
        ZPage* medium = Heap::alloc_page(ZPageSizeMediumMax, ZPageType::medium, PageAge::eden,
                                         NonBlockingAllocationFlags());
        GC_EXPECT_TRUE(old != nullptr && large != nullptr && medium != nullptr);
        GC_EXPECT_EQ(manager.used_generation(ZGenerationId::old), oldBefore + ZPageSizeSmall);
        heap.undo_alloc_page(old);
        heap.undo_alloc_page(large);
        heap.undo_alloc_page(medium);
        GC_EXPECT_EQ(manager.GetUsedBytes(), used);
        GC_EXPECT_EQ(manager.used_generation(ZGenerationId::young), youngBefore);
        GC_EXPECT_EQ(manager.used_generation(ZGenerationId::old), oldBefore);
    }
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

#if defined(__linux__) || defined(hongmeng)
GC_RUNTIME_OTHER_VM_TEST(Wave1RuntimeA, TakeRegionDrivesDirectorReserveRefill)
{
    Start(nullptr, nullptr, false, "2GB");
    auto& regions = Heap::GetHeap().page_allocator();
    {
        DriverLocker driverPause;
        // Phase 1: Drain the initial 8 MiB cache via real TakeRegion (no direct
        // request_ready_reserve call) and verify Director drives Uncommitter refill.
        ZPage* hold = Heap::alloc_page(8 * MB, ZPageType::large, PageAge::old, NonBlockingAllocationFlags());
        GC_EXPECT_TRUE(hold != nullptr);
        GC_EXPECT_TRUE(Until([&] { return regions.GetCachedBytes() >= 2 * ZGranuleSize; },
                             std::chrono::milliseconds(1500)));
        // Pin soft_max at current capacity so tick N observes a new epoch while
        // capacity == soft (cannot refill on tick N) and advances last_seen_alloc_epoch.
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        regions.set_soft_max_capacity(regions.capacity());
        const uint64_t settleTick = ZWave1DirectorTestAccess::TestTickCount();
        GC_EXPECT_TRUE(Until([&] { return ZWave1DirectorTestAccess::TestTickCount() >= settleTick + 2; }));
        const uint64_t settledEpoch = regions.mutator_alloc_epoch();
        GC_EXPECT_TRUE(regions.GetCachedBytes() >= 2 * ZGranuleSize);
        // Phase 2: Pin a late TakeRegion strictly between observed_epoch sample
        // (zDirector.cpp:770) and sample_stats() (zDirector.cpp:778) on tick N.
        // Tick N must only advance last_seen_alloc_epoch to observed_epoch so the
        // late event drives refill on tick N+1 once soft_max opens.
        std::atomic<bool> callbackFired{ false };
        std::atomic<uint64_t> boundaryTick{ 0 };
        std::vector<ZPage*> latePages;
        ZWave1DirectorTestAccess::SetTestAfterEpochSample([&] {
            if (callbackFired.load(std::memory_order_acquire)) { return; }
            if (regions.mutator_alloc_epoch() <= settledEpoch) { return; }
            boundaryTick.store(ZWave1DirectorTestAccess::TestTickCount(), std::memory_order_release);
            while (regions.GetCachedBytes() >= ZGranuleSize) {
                ZPage* p = Heap::alloc_page(ZPageSizeSmall, ZPageType::small, PageAge::old,
                                            NonBlockingAllocationFlags());
                if (p == nullptr) { break; }
                latePages.push_back(p);
            }
            callbackFired.store(true, std::memory_order_release);
        });
        ZPage* triggerPage = Heap::alloc_page(ZPageSizeSmall, ZPageType::small, PageAge::old,
                                              NonBlockingAllocationFlags());
        GC_EXPECT_TRUE(triggerPage != nullptr);
        ZDirector::evaluate_rules();
        GC_EXPECT_TRUE(Until([&] {
            return callbackFired.load(std::memory_order_acquire) &&
                   ZWave1DirectorTestAccess::TestTickCount() > boundaryTick.load(std::memory_order_acquire);
        }, std::chrono::milliseconds(1500)));
        ZWave1DirectorTestAccess::SetTestAfterEpochSample(nullptr);
        GC_EXPECT_TRUE(!latePages.empty());
        GC_EXPECT_EQ(regions.GetCachedBytes(), size_t{0});
        // Re-open soft_max and verify tick N+1 observes the preserved late epoch
        // and refills mapped cache without any additional allocation.
        regions.set_soft_max_capacity(regions.capacity() + 16 * MB);
        ZDirector::evaluate_rules();
        GC_EXPECT_TRUE(Until([&] { return regions.GetCachedBytes() >= ZGranuleSize; },
                             std::chrono::milliseconds(800)));
        for (ZPage* p : latePages) { Heap::free_page(p); }
        Heap::free_page(triggerPage);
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
    GC_EXPECT_TRUE(ZWave1PageAllocatorTestAccess::TestRefillReadyReserve(regions, 32.0 * GB));
    GC_EXPECT_EQ(regions.GetCommittedCapacity(), size_t{12} * MB);
    ZWave1PageAllocatorTestAccess::ResetTestReserveHooks();
    // At soft budget, admission must reject BEFORE attempting any backing commit.
    GC_EXPECT_FALSE(ZWave1PageAllocatorTestAccess::TestRefillReadyReserve(regions, 32.0 * GB));
    GC_EXPECT_EQ(ZWave1PageAllocatorTestAccess::TestReserveCommitAttempts(), uint64_t{0});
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
        ZWave1PageAllocatorTestAccess::SetTestReserveBeforePublish([&] { regions.set_soft_max_capacity(8 * MB); });
        GC_EXPECT_FALSE(ZWave1PageAllocatorTestAccess::TestRefillReadyReserve(regions, 32.0 * GB));
        GC_EXPECT_EQ(regions.GetCommittedCapacity(), size_t{8} * MB);
        GC_EXPECT_EQ(regions.GetCachedBytes(), size_t{8} * MB);
        // 2. Foreground allocation consumes budget while reserve is in flight -> publish rejects.
        ZWave1PageAllocatorTestAccess::ResetTestReserveHooks();
        GC_EXPECT_EQ(regions.set_soft_max_capacity(16 * MB), size_t{16} * MB);
        ZPage* hold = Heap::alloc_page(8 * MB, ZPageType::large, PageAge::old, NonBlockingAllocationFlags());
        GC_EXPECT_TRUE(hold != nullptr);
        ZPage* fg = nullptr;
        ZWave1PageAllocatorTestAccess::SetTestReserveBeforePublish([&] {
            fg = Heap::alloc_page(8 * MB, ZPageType::large, PageAge::old, NonBlockingAllocationFlags());
        });
        GC_EXPECT_FALSE(ZWave1PageAllocatorTestAccess::TestRefillReadyReserve(regions, 32.0 * GB));
        GC_EXPECT_TRUE(fg != nullptr);
        GC_EXPECT_EQ(regions.GetCommittedCapacity(), size_t{16} * MB);
        Heap::free_page(fg);
        Heap::free_page(hold);
        // 3. Short physical commit publishes only committed prefix and releases remainder.
        ZWave1PageAllocatorTestAccess::ResetTestReserveHooks();
        GC_EXPECT_EQ(regions.set_soft_max_capacity(24 * MB), size_t{24} * MB);
        ZFailLargerCommits = 2 * MB;
        GC_EXPECT_TRUE(ZWave1PageAllocatorTestAccess::TestRefillReadyReserve(regions, 32.0 * GB));
        ZFailLargerCommits = 0;
        GC_EXPECT_EQ(regions.GetCommittedCapacity(), size_t{18} * MB);
        GC_EXPECT_EQ(regions.GetCachedBytes(), size_t{18} * MB);
        // 4. Shutdown closes stall queue while reserve is in flight -> publish rejects and rolls back.
        ZWave1PageAllocatorTestAccess::SetTestReserveBeforePublish([&] { regions.StopStalledAllocations(); });
        GC_EXPECT_FALSE(ZWave1PageAllocatorTestAccess::TestRefillReadyReserve(regions, 32.0 * GB));
        GC_EXPECT_EQ(regions.GetCommittedCapacity(), size_t{18} * MB);
        GC_EXPECT_EQ(regions.GetCachedBytes(), size_t{18} * MB);
        ZWave1PageAllocatorTestAccess::ResetTestReserveHooks();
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
    ZWave1PageAllocatorTestAccess::SetTestReserveBeforePublish([&] { regions.set_soft_max_capacity(8 * MB); });
    ZFailUncommitLimit = 2 * MB;
    GC_EXPECT_FALSE(ZWave1PageAllocatorTestAccess::TestRefillReadyReserve(regions, 32.0 * GB));
    ZFailUncommitLimit = ~size_t{0};
    GC_EXPECT_EQ(regions.GetCommittedCapacity(), size_t{10} * MB);
    GC_EXPECT_EQ(regions.GetCachedBytes(), size_t{10} * MB);
    // 2. Total punch failure (0 MiB uncommitted of 4 MiB): all 4 MiB stays accounted in capacity/cache.
    GC_EXPECT_EQ(regions.set_soft_max_capacity(16 * MB), size_t{16} * MB);
    ZWave1PageAllocatorTestAccess::SetTestReserveBeforePublish([&] { regions.set_soft_max_capacity(10 * MB); });
    ZFailUncommitLimit = 0;
    GC_EXPECT_FALSE(ZWave1PageAllocatorTestAccess::TestRefillReadyReserve(regions, 32.0 * GB));
    ZFailUncommitLimit = ~size_t{0};
    ZWave1PageAllocatorTestAccess::ResetTestReserveHooks();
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
