// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.

#include "Base/Globals.h"
#include "Heap/z/zDirector.hpp"
#include "Heap/z/zGlobals.hpp"
#include "Heap/z/zHeuristics.hpp"
#include "os/Processor.h"
#include "gc_unittest.hpp"

#include <algorithm>
#include <cmath>

using namespace MapleRuntime;
using namespace MapleRuntime::GcUnit;

// Stable ~40 MiB table, no allocation pressure: the cushion saturates at
// live + max(16 MiB, 0.6 * live + 2 * window) instead of 2.4x live, so a
// steady heap shrinks below the old 96 MiB floor.
GC_COMPONENT_OTHER_VM_TEST(ZgcSoftMaxRss, StableModerateLiveSetUsesTightCushion)
{
    ZSoftMaxPolicy policy;
    GC_EXPECT_EQ(policy.update(96 * MB, 256 * MB, 50 * MB, 40 * MB, ZGranuleSize,
                               0.0, 0.0, 0.0, 16, true, false, true),
                 size_t{96} * MB);
    const size_t shrunk = policy.update(96 * MB, 256 * MB, 50 * MB, 40 * MB, ZGranuleSize,
                                        0.0, 0.0, 0.0, 16, true, false, true);
    GC_EXPECT_EQ(shrunk, size_t{92} * MB);
}

// A stall on a live-driven moderate heap grows by 1.25x past the 2.4x live
// ceiling instead of 1.5x (108 -> 136 MiB rather than 162 MiB).
GC_COMPONENT_OTHER_VM_TEST(ZgcSoftMaxRss, StallRatchetDampedForLiveDrivenTarget)
{
    ZSoftMaxPolicy policy;
    const size_t next = policy.update(108 * MB, 256 * MB, 100 * MB, 40 * MB, ZGranuleSize,
                                      0.0, 0.0, 0.0, 16, true, true, true);
    GC_EXPECT_EQ(next, size_t{136} * MB);
    // Still once per completed cycle.
    GC_EXPECT_EQ(policy.update(next, 256 * MB, 100 * MB, 40 * MB, ZGranuleSize,
                               0.0, 0.0, 0.0, 16, true, true, false),
                 next);
}

// Allocation-heavy heaps (rate term drives the target) are unchanged: the
// rate target (166 MiB) beats the live target (96 MiB) and lies between the
// damped 1.25x step (150 MiB) and the full 1.5x step (180 MiB), so dropping
// the target_live >= target_rate guard would return 166 MiB instead of 180.
GC_COMPONENT_OTHER_VM_TEST(ZgcSoftMaxRss, RateDrivenHeapKeepsFullStallStep)
{
    ZSoftMaxPolicy policy;
    GC_EXPECT_EQ(policy.update(120 * MB, 2 * GB, 100 * MB, 40 * MB, ZGranuleSize,
                               4.0 * GB, 0.0, 0.0, 16, true, true, true),
                 size_t{180} * MB);
    // Tiny live sets (target under the 32 MiB floor) keep the pinned 1.5x step.
    ZSoftMaxPolicy tiny;
    GC_EXPECT_EQ(tiny.update(64 * MB, 2 * GB, 16 * MB, 8 * MB, ZGranuleSize,
                             0.0, 0.0, 0.0, 16, true, true, true),
                 size_t{96} * MB);
}

// 256 MiB heaps no longer truncate to 2 concurrent workers; small heaps keep
// the previous count and the 25% CPU share still bounds the result.
GC_COMPONENT_OTHER_VM_TEST(ZgcSoftMaxRss, ConcurrentWorkersFloorOn256MiBHeap)
{
    OS::InitializeProcessorCount();
    const size_t saved = ZHeuristics::max_heap_size();
    const uint32_t ncpu = OS::InitialActiveProcessorCount();
    const uint32_t cpu_workers = static_cast<uint32_t>(std::ceil(ncpu * 25.0 / 100.0));
    ZHeuristics::set_max_heap_size(256 * MB);
    GC_EXPECT_EQ(ZHeuristics::nconcurrent_workers(), std::max(1u, std::min(cpu_workers, 8u)));
    ZHeuristics::set_max_heap_size(1 * GB);
    GC_EXPECT_EQ(ZHeuristics::nconcurrent_workers(), std::max(1u, std::min(cpu_workers, 10u)));
    ZHeuristics::set_max_heap_size(32 * MB);
    GC_EXPECT_EQ(ZHeuristics::nconcurrent_workers(), 1u);
    ZHeuristics::set_max_heap_size(saved);
}

// Upstream zHeuristics.cpp:85-108 invariant: ConcGCThreads <= ParallelGCThreads.
// The heap floor is shared by both counts, so it holds on every small heap.
GC_COMPONENT_OTHER_VM_TEST(ZgcSoftMaxRss, ConcurrentWorkersNeverExceedParallel)
{
    OS::InitializeProcessorCount();
    const size_t saved = ZHeuristics::max_heap_size();
    const uint32_t ncpu = OS::InitialActiveProcessorCount();
    const uint32_t cpu_parallel = static_cast<uint32_t>(std::ceil(ncpu * 60.0 / 100.0));
    for (const size_t heap : {size_t{64} * MB, size_t{128} * MB, size_t{192} * MB, size_t{256} * MB,
                              size_t{384} * MB, size_t{512} * MB}) {
        ZHeuristics::set_max_heap_size(heap);
        const uint32_t conc = ZHeuristics::nconcurrent_workers();
        const uint32_t par = ZHeuristics::nparallel_workers();
        GC_EXPECT_TRUE(conc >= 1u);
        GC_EXPECT_TRUE(conc <= par);
    }
    // 256 MiB: the floored heap term (8) bounds both counts.
    ZHeuristics::set_max_heap_size(256 * MB);
    GC_EXPECT_EQ(ZHeuristics::nparallel_workers(), std::max(1u, std::min(cpu_parallel, 8u)));
    ZHeuristics::set_max_heap_size(saved);
}

// Single-threaded allocation-heavy workloads with substantial live sets
// (> 64 MiB) must expand soft_max smoothly past the old ~250 MiB thrash cap
// even on 16-core hosts where gc_cpu_load (~0.55 cores) is below 0.12 * cpus,
// must not shrink while GC CPU load remains active (> 0.15 cores), and must
// break out of warmup thrash once used + headroom exceeds soft_max.
GC_COMPONENT_OTHER_VM_TEST(ZgcSoftMaxRss, SingleThreadAllocationHeavyExpandsWithoutThrash)
{
    ZSoftMaxPolicy policy;
    size_t soft = 240 * MB;
    // Cycle 1: live=110 MiB, rate=800 MiB/s, gc_cpu_time=0.04s, gc_cpu_load=0.55 on 16 CPUs.
    // The wider cpu_window (up to 0.25s) and unthrottled rate_cap expand past 250 MiB.
    soft = policy.update(soft, 512 * MB, 220 * MB, 110 * MB, 10 * MB,
                         800.0 * MB, 0.04, 0.55, 16, true, false, true);
    GC_EXPECT_TRUE(soft >= size_t{320} * MB);

    // Cycle 2: second consecutive high-GC-CPU cycle (0.55 > 0.40 threshold) expands further.
    const size_t expanded = policy.update(soft, 512 * MB, 300 * MB, 110 * MB, 10 * MB,
                                          800.0 * MB, 0.04, 0.55, 16, true, false, true);
    GC_EXPECT_TRUE(expanded > soft);

    // While GC CPU load remains active (> 0.15), policy must not oscillate downward.
    const size_t held1 = policy.update(expanded, 512 * MB, 160 * MB, 110 * MB, 10 * MB,
                                       200.0 * MB, 0.02, 0.25, 16, true, false, true);
    const size_t held2 = policy.update(held1, 512 * MB, 160 * MB, 110 * MB, 10 * MB,
                                       200.0 * MB, 0.02, 0.25, 16, true, false, true);
    GC_EXPECT_EQ(held1, expanded);
    GC_EXPECT_EQ(held2, expanded);

    // Warmup anti-starvation: used + headroom > soft expands even before used > soft
    // (old `used <= soft` gate pinned soft_max at 64 MiB).
    ZSoftMaxPolicy warmupPolicy;
    const size_t warmupExpanded = warmupPolicy.update(64 * MB, 512 * MB, 56 * MB, 32 * MB, 10 * MB,
                                                      1.5 * GB, 0.004, 0.0, 16, false, false, true);
    GC_EXPECT_TRUE(warmupExpanded >= size_t{80} * MB);

    // Bursty high-rate allocator (2.5 GiB/s on 512 MiB hard heap) retains
    // spike-tolerance headroom below hard maximum so concurrent GC avoids stalls.
    ZSoftMaxPolicy bursty;
    size_t burstySoft = 240 * MB;
    for (int i = 0; i < 4; ++i) {
        burstySoft = bursty.update(burstySoft, 512 * MB, 220 * MB, 180 * MB, 10 * MB,
                                   2.5 * GB, 0.04, 2.5, 16, true, false, true);
    }
    GC_EXPECT_TRUE(burstySoft >= size_t{320} * MB);
    GC_EXPECT_TRUE(burstySoft <= size_t{384} * MB);
}

// Small-heap / startup profiles must never expand soft_max under light
// allocation and must preserve tight RSS bounds once warm.
GC_COMPONENT_OTHER_VM_TEST(ZgcSoftMaxRss, SmallHeapStartupPreservesRssStability)
{
    ZSoftMaxPolicy policy;
    // Startup before warmup with tiny usage: soft_max remains pinned at 64 MiB.
    GC_EXPECT_EQ(policy.update(64 * MB, 512 * MB, 4 * MB, 2 * MB, 8 * MB,
                               20.0 * MB, 0.002, 0.0, 16, false, false, false),
                 size_t{64} * MB);
    // Warm idle/light workload shrinks cleanly toward the 32 MiB floor.
    const size_t c1 = policy.update(64 * MB, 512 * MB, 6 * MB, 4 * MB, 8 * MB,
                                    10.0 * MB, 0.001, 0.0, 16, true, false, true);
    const size_t c2 = policy.update(c1, 512 * MB, 6 * MB, 4 * MB, 8 * MB,
                                    10.0 * MB, 0.001, 0.0, 16, true, false, true);
    GC_EXPECT_EQ(c1, size_t{64} * MB);
    GC_EXPECT_TRUE(c2 < size_t{64} * MB);
}
