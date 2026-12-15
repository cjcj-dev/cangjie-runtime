#include "Heap/z/zDirector.hpp"
#include "Heap/z/zCollectedHeap.hpp"
#include "Heap/z/zDriver.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>

#include "Base/SysCall.h"
#include "Base/Log.h"
#include "CangjieRuntime.h"
#include "Common/Runtime.h"
#include "Heap/z/zMark.hpp"
#include "Heap/z/zGeneration.hpp"
#include "Heap/z/zGlobals.hpp"
#include "Heap/z/zHeap.hpp"
#include "Heap/z/zHeuristics.hpp"
#include "Heap/z/zStat.hpp"
#include "Heap/z/zWorkers.hpp"
#include "Heap/z/z_globals.hpp"
#include "os/Processor.h"

namespace MapleRuntime {

constexpr double one_in_1000 = 3.290527;

size_t ZSoftMaxPolicy::warmup_threshold(size_t soft, size_t max_capacity, uint32_t completed)
{
    const size_t step = completed + 1;
    const double pct = step * 0.1;
    if (!ZHeuristics::use_dynamic_soft_max()) {
        return static_cast<size_t>(soft * pct);
    }
    // Anchor AHS warmup against initial_soft_max so soft-max expansion during
    // warmup never postpones an already-due stage, and cap each step to a
    // reachable share of max_capacity so small legal heaps (e.g. 16 MiB) always
    // complete all three warmup cycles.
    const size_t base_soft = std::min(soft, ZHeuristics::initial_soft_max(max_capacity));
    // zDirector.cpp:401-425 samples occupancy before using cycle timings.
    // Keep a 32 MiB margin in the initial window. The independent allocation
    // rate and high-usage rules still account for actual relocation headroom.
    if (completed == 0 && base_soft >= 64 * MB) {
        return std::min(base_soft - 32 * MB, max_capacity / 8);
    }
    const size_t floor_cap = static_cast<size_t>(max_capacity * std::min(0.75, step * 0.25));
    const size_t floor_bytes = std::min(step * 8 * MB, floor_cap);
    return std::max(static_cast<size_t>(base_soft * pct), floor_bytes);
}

// A large page holds one object. During array growth the old and new
// payloads must coexist, and collecting while the new one is being filled
// forces a restart with store-bad nulls. Allow at most one extra initial
// window for these pages, leaving at least half the hard heap in reserve.
size_t ZSoftMaxPolicy::warmup_allowance(size_t soft, size_t maximum, size_t large_bytes)
{
    if (large_bytes == 0 || !ZHeuristics::use_dynamic_soft_max()) {
        return 0;
    }
    const size_t initial = std::min(soft, ZHeuristics::initial_soft_max(maximum));
    if (initial >= maximum / 2) {
        return 0;
    }
    return std::min({large_bytes, initial, maximum / 2 - initial});
}

double ZSoftMaxPolicy::proactive_time(double average, double deviation)
{
    return average + std::min(deviation * one_in_1000, average);
}

size_t ZSoftMaxPolicy::update(size_t soft, size_t maximum, size_t used, size_t live, size_t headroom,
                             double allocation_rate, double gc_cpu_time, double gc_cpu_load, uint32_t active_cpus,
                             bool warm, bool stalling, bool completed_cycle, bool major_completed)
{
    const uint32_t cpus = std::max(1u, active_cpus);
    if (completed_cycle) {
        stall_expanded_this_cycle = false;
        if (major_completed && live_envelope > 0.0) {
            live_envelope = std::min(live_envelope, double(live) * 1.15);
        }
        live_envelope = std::max(double(live), live_envelope * 0.8 + live * 0.2);
        // On multi-core hosts a single-threaded mutator cannot reach 12% of
        // all machine cores, so cap the high-GC-CPU threshold at 0.40 cores
        // (ZGC generational pacing: relieve sustained GC CPU thrashing).
        const double high_cpu_threshold = std::min(0.12 * cpus, 0.40);
        if (gc_cpu_load > high_cpu_threshold) {
            ++high_cpu_cycles;
        } else {
            high_cpu_cycles = 0;
        }
    }
    const uint32_t window_cpus = std::min(cpus, 16u);
    double cpu_window = std::min(0.06, std::max(0.03, gc_cpu_time / (0.05 * window_cpus)));
    if (live_envelope > double(64 * MB) && gc_cpu_time > 0.0) {
        // Substantial live heaps under active allocation need a wider GC cycle
        // interval (targeting <= ~12% of one core, up to 250ms) so young GC
        // does not thrash every 30-60ms while keeping small heaps unchanged.
        cpu_window = std::max(cpu_window, std::min(0.25, gc_cpu_time / 0.12));
    }
    const double alloc_window = allocation_rate * cpu_window + headroom;
    const double raw_rate = live_envelope + alloc_window;
    // Cushion above the live set: at least 16 MiB, at most the historical 2.4x
    // (1.4x live). A stable table with little allocation per GC window keeps
    // ~1.6x instead of 2.4x; once the window demand reaches ~0.4x live the
    // full 2.4x cushion is restored, so allocation-heavy heaps are unchanged.
    const double live_cushion = std::max(double(16 * MB),
        std::min(live_envelope * 1.4, live_envelope * 0.6 + 2.0 * alloc_window));
    const double target_live = live_envelope + live_cushion;
    // On a small heap with short-lived objects, a transient rate spike can
    // otherwise commit almost the entire heap before the next collection.
    // For larger live heaps (> 64 MiB), allow rate-driven expansion smoothly
    // toward cjHeapSize (up to 85% of hard max or 4x live) to avoid GC thrash.
    const double rate_cap = live_envelope > double(64 * MB)
        ? std::max(live_envelope * 4.0, std::min(double(480 * MB), maximum * 0.85))
        : std::max(live_envelope * 2.5, std::min(double(480 * MB), maximum / 3.0));
    const double target_rate = std::min(raw_rate, rate_cap);
    const auto aligned = [maximum](double target) {
        if (target >= maximum) {
            return maximum;
        }
        return std::min(maximum, AlignUp(static_cast<size_t>(std::ceil(target)), ZGranuleSize));
    };
    const size_t target = aligned(std::max({target_live, target_rate, double(32 * MB)}));
    if (stalling) {
        stable_cycles = 0;
        high_cpu_cycles = 0;
        double stall_soft = stall_expanded_this_cycle ? double(soft) : soft * 1.5;
        // A measured live set above the 32 MiB floor whose target is driven by
        // the live cushion rather than the allocation rate: repeated 1.5x
        // ratchets overshoot it (32 -> 48 -> 72 -> 108 -> 162 MiB for a ~40 MiB
        // table). Damp to 1.25x past the 2.4x live ceiling. Rate-driven and
        // tiny-live heaps keep the full 1.5x step.
        if (!stall_expanded_this_cycle && target_live > double(32 * MB) && target_live >= target_rate) {
            stall_soft = std::min(stall_soft, std::max(soft * 1.25, live_envelope * 2.4));
        }
        stall_expanded_this_cycle = true;
        return aligned(std::max({double(target), used + 2.0 * headroom, stall_soft}));
    }
    // Give the initial warmup collections a chance to sample a small heap,
    // while still expanding once active usage plus collection headroom exceeds
    // the initial soft limit so back-to-back minor GCs cannot starve the warmup
    // major cycle.
    if (!warm && used + headroom <= soft) {
        return soft;
    }
    // Reserve spike-tolerance headroom below hard maximum when not stalling
    // (ZGC zDirector.cpp:174 ZAllocationSpikeTolerance): a bursty allocator
    // (e.g. 2+ GB/s) must keep slack below maximum so concurrent GC finishes
    // without triggering an allocation stall, while moderate-rate workloads
    // expand smoothly toward cjHeapSize.
    const double spike_margin = std::min(maximum * 0.30, allocation_rate * 0.06);
    const size_t ceiling = aligned(std::max(double(32 * MB), maximum - spike_margin));
    if (high_cpu_cycles >= 2) {
        stable_cycles = 0;
        high_cpu_cycles = 0;
        const size_t desired = aligned(std::max({double(target), raw_rate, soft * 1.25}));
        return std::max(soft, std::min(desired, ceiling));
    }
    const size_t bounded_target = std::min(target, ceiling);
    if (bounded_target > soft) {
        stable_cycles = 0;
        const size_t min_step = std::max<size_t>(8 * MB, soft / 8);
        if (bounded_target >= soft + min_step || bounded_target >= aligned(rate_cap) || bounded_target == ceiling) {
            const size_t desired = aligned(std::max<double>(bounded_target, std::min<double>(rate_cap, soft * 1.25)));
            return std::min(desired, ceiling);
        }
        return soft;
    }
    if (!warm || !completed_cycle) {
        return soft;
    }
    if (target >= soft * 0.85 || used > target || gc_cpu_load > 0.15) {
        stable_cycles = 0;
        return soft;
    }
    if (stable_cycles < 2) {
        ++stable_cycles;
    }
    return stable_cycles >= 2 ? aligned(soft * 0.8 + target * 0.2) : soft;
}

ZDirector* ZDirector::_director = nullptr;

struct ZWorkerResizeStats {
    bool is_active = false;
    double serial_gc_time_passed = 0.0;
    double parallel_gc_time_passed = 0.0;
    uint32_t nworkers_current = 0;
};

struct ZDirectorHeapStats {
    size_t soft_max_heap_size = 0;
    size_t warmup_allowance = 0;
    size_t used = 0;
    size_t largest_medium_page_size = 0;
    uint32_t total_collections = 0;
};

struct ZDirectorGenerationGeneralStats {
    size_t used = 0;
    uint32_t total_collections_at_start = 0;
};

struct ZDirectorGenerationStats {
    ZStatCycleStats cycle;
    ZStatWorkersStats workers{};
    ZWorkerResizeStats resize;
    ZStatHeapStats stat_heap;
    ZDirectorGenerationGeneralStats general;
};

struct ZDirectorStats {
    ZStatMutatorAllocRateStats mutator_alloc_rate;
    ZDirectorHeapStats heap;
    ZDirectorGenerationStats young_stats;
    ZDirectorGenerationStats old_stats;
};

ZDirector::ZDirector()
{
    _director = this;
    set_name("ZDirector");
    create_and_start();
}

void ZDirector::evaluate_rules()
{
    if (_director == nullptr) {
        return;
    }
    std::lock_guard<std::mutex> lock(_director->monitor);
    _director->condition.notify_one();
}

bool ZDirector::wait_for_tick()
{
    const uint64_t interval_ms = 1000 / DecisionHz;
    std::unique_lock<std::mutex> lock(monitor);
    if (stopped) {
        return false;
    }
    condition.wait_for(lock, std::chrono::milliseconds(interval_ms));
    return !stopped;
}

static uint32_t young_gc_threads(const ZDirectorStats&)
{
    return ZYoungGCThreads;
}

static uint32_t old_gc_threads(const ZDirectorStats&)
{
    return ZOldGCThreads;
}

static bool rule_minor_timer(const ZDirectorStats& stats)
{
    if (ZCollectionIntervalMinor <= 0) {
        return false;
    }
    const double time_until_gc = ZCollectionIntervalMinor - stats.young_stats.cycle.timeSinceLast;
    VLOG(REPORT, "Rule Minor: Timer, Interval: %.3fs, TimeUntilGC: %.3fs\n",
        ZCollectionIntervalMinor, time_until_gc);
    return time_until_gc <= 0;
}

static double estimated_gc_workers(double serial_gc_time, double parallelizable_gc_time, double time_until_deadline)
{
    const double parallelizable_time_until_deadline = std::max(time_until_deadline - serial_gc_time, 0.001);
    return parallelizable_gc_time / parallelizable_time_until_deadline;
}

// HotSpot utilities/globalDefinitions.hpp: clamp; runtime builds as C++14.
static uint32_t clamp(uint32_t value, uint32_t low, uint32_t high)
{
    return std::min(std::max(value, low), high);
}

static uint32_t discrete_young_gc_workers(double gc_workers)
{
    return clamp(static_cast<uint32_t>(std::ceil(gc_workers)), 1u, ZYoungGCThreads);
}

static double select_young_gc_workers(const ZDirectorStats& stats, double serial_gc_time,
    double parallelizable_gc_time, double time_until_oom)
{
    const uint32_t cap = young_gc_threads(stats);
    if (!stats.old_stats.cycle.isWarm) {
        VLOG(REPORT, "Select Minor GC Workers (Not Warm), GCWorkers: %.3f\n", static_cast<double>(cap));
        return static_cast<double>(cap);
    }
    const double gc_workers = estimated_gc_workers(serial_gc_time, parallelizable_gc_time, time_until_oom);
    const uint32_t actual_gc_workers = discrete_young_gc_workers(gc_workers);
    const double last_gc_workers = stats.young_stats.cycle.lastActiveWorkers;
    if (static_cast<double>(actual_gc_workers) < last_gc_workers) {
        const double gc_duration_delta =
            (parallelizable_gc_time / static_cast<double>(actual_gc_workers)) - (parallelizable_gc_time / last_gc_workers);
        const double additional_time_for_allocations = stats.young_stats.cycle.timeSinceLast - gc_duration_delta;
        const double next_time_until_oom = time_until_oom + additional_time_for_allocations;
        const double next_avoid_oom_gc_workers =
            estimated_gc_workers(serial_gc_time, parallelizable_gc_time, next_time_until_oom);
        const double next_gc_workers = next_avoid_oom_gc_workers + 0.5;
        const double lo = static_cast<double>(actual_gc_workers);
        const double try_lowering_gc_workers = next_gc_workers < lo ? lo :
            (next_gc_workers > last_gc_workers ? last_gc_workers : next_gc_workers);
        VLOG(REPORT, "Select Minor GC Workers (Try Lowering), AvoidOOMGCWorkers: %.3f, "
            "NextAvoidOOMGCWorkers: %.3f, LastGCWorkers: %.3f, GCWorkers: %.3f\n",
            gc_workers, next_avoid_oom_gc_workers, last_gc_workers, try_lowering_gc_workers);
        return try_lowering_gc_workers;
    }
    VLOG(REPORT, "Select Minor GC Workers (Normal), AvoidOOMGCWorkers: %.3f, LastGCWorkers: %.3f, GCWorkers: %.3f\n",
        gc_workers, last_gc_workers, gc_workers);
    return gc_workers;
}

static ZDriverRequest rule_minor_allocation_rate_dynamic(const ZDirectorStats& stats, double serial_gc_time_passed,
    double parallel_gc_time_passed, bool conservative_alloc_rate, size_t capacity)
{
    if (!stats.old_stats.cycle.isTimeTrustable) {
        return ZDriverRequest(GC_REASON_INVALID, young_gc_threads(stats), 0);
    }
    const size_t used = stats.heap.used;
    const size_t free_including_headroom = capacity - std::min(capacity, used);
    const size_t headroom = ZHeuristics::collection_headroom(capacity, stats.heap.largest_medium_page_size);
    const size_t free = free_including_headroom - std::min(free_including_headroom, headroom);
    const auto alloc_rate_stats = stats.mutator_alloc_rate;
    const double alloc_rate_sd_percent = alloc_rate_stats.sd / (alloc_rate_stats.avg + 1.0);
    const double alloc_rate_conservative =
        (std::max(alloc_rate_stats.predict, alloc_rate_stats.avg) * ZAllocationSpikeTolerance) +
        (alloc_rate_stats.sd * one_in_1000) + 1.0;
    // Use the same one-byte/s floor as the conservative estimate. An idle
    // sample with no free bytes then has a zero deadline, even during warmup.
    const double alloc_rate = conservative_alloc_rate ? alloc_rate_conservative : std::max(alloc_rate_stats.avg, 1.0);
    const double time_until_oom = (static_cast<double>(free) / alloc_rate) / (1.0 + alloc_rate_sd_percent);
    const double serial_gc_time = std::fabs(stats.young_stats.cycle.serialTime +
        (stats.young_stats.cycle.serialTimeSd * one_in_1000) - serial_gc_time_passed);
    const double parallelizable_gc_time = std::fabs(stats.young_stats.cycle.parallelTime +
        (stats.young_stats.cycle.parallelTimeSd * one_in_1000) - parallel_gc_time_passed);
    const double gc_workers =
        select_young_gc_workers(stats, serial_gc_time, parallelizable_gc_time, time_until_oom);
    const uint32_t actual_gc_workers = discrete_young_gc_workers(gc_workers);
    const double actual_gc_duration = serial_gc_time + (parallelizable_gc_time / actual_gc_workers);
    const double time_until_gc = time_until_oom - actual_gc_duration;
    VLOG(REPORT, "Rule Minor: Allocation Rate (Dynamic GC Workers), MaxAllocRate: %.1fMB/s (+/-%.1f%%), "
        "Free: %zuMB, GCCPUTime: %.3f, GCDuration: %.3fs, TimeUntilOOM: %.3fs, TimeUntilGC: %.3fs, GCWorkers: %u\n",
        alloc_rate / MB, alloc_rate_sd_percent * 100, free / MB, serial_gc_time + parallelizable_gc_time,
        actual_gc_duration, time_until_oom, time_until_gc, actual_gc_workers);
    if (time_until_gc > time_until_oom * 0.05) {
        return ZDriverRequest(GC_REASON_INVALID, actual_gc_workers, 0);
    }
    return ZDriverRequest(GC_REASON_ALLOCATION_RATE, actual_gc_workers, 0);
}

// HotSpot zDirector.cpp:221-246 estimates a complete cycle for all three limits.
static ZDriverRequest rule_soft_minor_allocation_rate_dynamic(const ZDirectorStats& stats)
{
    return rule_minor_allocation_rate_dynamic(stats, 0.0, 0.0, false,
        stats.heap.soft_max_heap_size);
}

static ZDriverRequest rule_semi_hard_minor_allocation_rate_dynamic(const ZDirectorStats& stats)
{
    return rule_minor_allocation_rate_dynamic(stats, 0.0, 0.0, false,
        Heap::GetHeap().GetMaxCapacity());
}

static ZDriverRequest rule_hard_minor_allocation_rate_dynamic(const ZDirectorStats& stats)
{
    return rule_minor_allocation_rate_dynamic(stats, 0.0, 0.0, true,
        Heap::GetHeap().GetMaxCapacity());
}

static bool rule_minor_allocation_rate_static(const ZDirectorStats& stats)
{
    if (!stats.old_stats.cycle.isTimeTrustable) {
        return false;
    }
    const size_t soft_max_capacity = stats.heap.soft_max_heap_size;
    const size_t used = stats.heap.used;
    const size_t free_including_headroom = soft_max_capacity - std::min(soft_max_capacity, used);
    const size_t headroom = ZHeuristics::collection_headroom(soft_max_capacity, stats.heap.largest_medium_page_size);
    const size_t free = free_including_headroom - std::min(free_including_headroom, headroom);
    const auto alloc_rate_stats = stats.mutator_alloc_rate;
    const double max_alloc_rate =
        (alloc_rate_stats.avg * ZAllocationSpikeTolerance) + (alloc_rate_stats.sd * one_in_1000);
    const double time_until_oom = static_cast<double>(free) / (max_alloc_rate + 1.0);
    const double serial_gc_time =
        stats.young_stats.cycle.serialTime + (stats.young_stats.cycle.serialTimeSd * one_in_1000);
    const double parallelizable_gc_time =
        stats.young_stats.cycle.parallelTime + (stats.young_stats.cycle.parallelTimeSd * one_in_1000);
    const double gc_duration = serial_gc_time + (parallelizable_gc_time / young_gc_threads(stats));
    const double time_until_gc = time_until_oom - gc_duration;
    VLOG(REPORT, "Rule Minor: Allocation Rate (Static GC Workers), MaxAllocRate: %.1fMB/s, "
        "Free: %zuMB, GCDuration: %.3fs, TimeUntilGC: %.3fs\n",
        max_alloc_rate / MB, free / MB, gc_duration, time_until_gc);
    return time_until_gc <= 0;
}

static bool is_young_small(const ZDirectorStats& stats)
{
    const size_t soft_max_capacity = stats.heap.soft_max_heap_size;
    if (soft_max_capacity == 0) {
        return true;
    }
    const double young_used_percent =
        100.0 * static_cast<double>(stats.young_stats.general.used) / static_cast<double>(soft_max_capacity);
    return young_used_percent <= 5.0;
}

static bool is_high_usage(const ZDirectorStats& stats, bool log = false)
{
    // Until we have timings, sample high usage against the same window
    // as the first warmup. Keep the full relocation reserve in that window.
    size_t soft_max_capacity = stats.heap.soft_max_heap_size;
    if (!stats.old_stats.cycle.isTimeTrustable && stats.heap.warmup_allowance != 0) {
        const size_t initial = std::min(soft_max_capacity,
            ZHeuristics::initial_soft_max(Heap::GetHeap().GetMaxCapacity()));
        soft_max_capacity = std::max(soft_max_capacity, initial + stats.heap.warmup_allowance);
    }
    if (soft_max_capacity == 0) {
        return true;
    }
    const size_t used = stats.heap.used;
    const size_t free_including_headroom = soft_max_capacity - std::min(soft_max_capacity, used);
    const size_t headroom = ZHeuristics::collection_headroom(soft_max_capacity, stats.heap.largest_medium_page_size);
    const size_t free = free_including_headroom - std::min(free_including_headroom, headroom);
    const double free_percent = 100.0 * static_cast<double>(free) / static_cast<double>(soft_max_capacity);
    if (log) {
        VLOG(REPORT, "Rule Minor: High Usage, Free: %zuMB(%.1f%%)\n", free / MB, free_percent);
    }
    return free_percent <= 5.0;
}

static bool is_major_urgent(const ZDirectorStats& stats)
{
    return is_young_small(stats) && is_high_usage(stats);
}

static bool rule_minor_allocation_rate(const ZDirectorStats& stats)
{
    if (ZCollectionIntervalOnly) {
        return false;
    }
    const bool stalling_for_old = Heap::GetHeap().page_allocator().IsAllocationStallingForOld();
    if (stalling_for_old) {
        VLOG(REPORT, "Rule Minor: Allocation Stall, StallingForOld: %d, Stalling: %d, Suppressed: 1\n",
            stalling_for_old, Heap::GetHeap().page_allocator().IsAllocationStalling());
        return false;
    }
    VLOG(REPORT, "Rule Minor: Allocation Stall, StallingForOld: %d, Stalling: %d, Suppressed: 0\n",
        stalling_for_old, Heap::GetHeap().page_allocator().IsAllocationStalling());
    if (is_young_small(stats)) {
        return false;
    }
    if (UseDynamicNumberOfGCThreads) {
        if (rule_soft_minor_allocation_rate_dynamic(stats).cause() != GC_REASON_INVALID) {
            return true;
        }
        if (rule_hard_minor_allocation_rate_dynamic(stats).cause() != GC_REASON_INVALID) {
            return true;
        }
        return false;
    }
    return rule_minor_allocation_rate_static(stats);
}

static bool rule_minor_high_usage(const ZDirectorStats& stats)
{
    if (ZCollectionIntervalOnly) {
        return false;
    }
    if (is_young_small(stats)) {
        return false;
    }
    return is_high_usage(stats, true);
}

static bool rule_major_timer(const ZDirectorStats& stats)
{
    if (ZCollectionIntervalMajor <= 0) {
        return false;
    }
    const double time_until_gc = ZCollectionIntervalMajor - stats.old_stats.cycle.timeSinceLast;
    VLOG(REPORT, "Rule Major: Timer, Interval: %.3fs, TimeUntilGC: %.3fs\n",
        ZCollectionIntervalMajor, time_until_gc);
    return time_until_gc <= 0;
}

static bool recent_major_sample(const ZDirectorStats& stats)
{
    const size_t used_after_last_gc = stats.old_stats.stat_heap.usedAtRelocateEnd;
    const size_t used_increase_threshold = static_cast<size_t>(stats.heap.soft_max_heap_size * 0.10);
    const size_t used_threshold = used_after_last_gc + used_increase_threshold;
    if (stats.heap.used < used_threshold && stats.old_stats.cycle.timeSinceLast < 5 * 60) {
        VLOG(REPORT, "Rule Major: UsedUntilEnabled: %zuMB, TimeUntilEnabled: %.3fs\n",
            (used_threshold - stats.heap.used) / MB, 5 * 60 - stats.old_stats.cycle.timeSinceLast);
        return true;
    }
    return false;
}

static bool rule_major_warmup(const ZDirectorStats& stats)
{
    if (ZCollectionIntervalOnly) {
        return false;
    }
    if (stats.old_stats.cycle.isWarm) {
        return false;
    }
    const size_t soft_max_capacity = stats.heap.soft_max_heap_size;
    const size_t used_threshold = ZSoftMaxPolicy::warmup_threshold(
        soft_max_capacity, Heap::GetHeap().GetMaxCapacity(), stats.old_stats.cycle.warmupCycles) +
        stats.heap.warmup_allowance;
    // A recent major already sampled these pages. Wait for more allocation
    // before sampling them again unless space is tight.
    if (stats.heap.warmup_allowance != 0 && stats.old_stats.cycle.completedCollections != 0 &&
        recent_major_sample(stats) && !is_high_usage(stats)) {
        return false;
    }
    VLOG(REPORT, "Rule Major: Warmup %u, Used: %zuMB, UsedThreshold: %zuMB\n",
        stats.old_stats.cycle.warmupCycles + 1, stats.heap.used / MB, used_threshold / MB);
    return stats.heap.used >= used_threshold;
}

static double gc_time(const ZDirectorGenerationStats& generation_stats)
{
    const double serial_gc_time =
        generation_stats.cycle.serialTime + (generation_stats.cycle.serialTimeSd * one_in_1000);
    const double parallelizable_gc_time =
        generation_stats.cycle.parallelTime + (generation_stats.cycle.parallelTimeSd * one_in_1000);
    return serial_gc_time + parallelizable_gc_time;
}

static double calculate_extra_young_gc_time(const ZDirectorStats& stats)
{
    if (!stats.old_stats.cycle.isTimeTrustable) {
        return 0.0;
    }
    const size_t old_used = stats.old_stats.general.used;
    const size_t old_live = stats.old_stats.stat_heap.liveAtMarkEnd;
    const double old_garbage = static_cast<double>(old_used - old_live);
    const double young_gc_time = gc_time(stats.young_stats);
    const double reclaimed_per_young_gc = stats.young_stats.stat_heap.reclaimedAverage;
    const double current_young_gc_time_per_bytes_freed = young_gc_time / reclaimed_per_young_gc;
    const double potential_young_gc_time_per_bytes_freed = young_gc_time / (reclaimed_per_young_gc + old_garbage);
    if (std::isinf(current_young_gc_time_per_bytes_freed) && current_young_gc_time_per_bytes_freed > 0) {
        return std::numeric_limits<double>::infinity();
    }
    const double extra_young_gc_time_per_bytes_freed =
        current_young_gc_time_per_bytes_freed - potential_young_gc_time_per_bytes_freed;
    return extra_young_gc_time_per_bytes_freed * (reclaimed_per_young_gc + old_garbage);
}

static bool rule_major_allocation_rate(const ZDirectorStats& stats)
{
    if (!stats.old_stats.cycle.isTimeTrustable) {
        return false;
    }
    const double old_gc_time = gc_time(stats.old_stats);
    const double young_gc_time = gc_time(stats.young_stats);
    const double reclaimed_per_young_gc = stats.young_stats.stat_heap.reclaimedAverage;
    const double reclaimed_per_old_gc = stats.old_stats.stat_heap.reclaimedAverage;
    const double current_young_gc_time_per_bytes_freed = young_gc_time / reclaimed_per_young_gc;
    const double current_old_gc_time_per_bytes_freed = old_gc_time / reclaimed_per_old_gc;
    const double extra_young_gc_time = calculate_extra_young_gc_time(stats);
    const uint32_t lookahead = stats.heap.total_collections - stats.old_stats.general.total_collections_at_start;
    const double extra_young_gc_time_for_lookahead = extra_young_gc_time * static_cast<double>(lookahead);
    VLOG(REPORT, "Rule Major: Allocation Rate, ExtraYoungGCTime: %.3fs, OldGCTime: %.3fs, "
        "Lookahead: %u, ExtraYoungGCTimeForLookahead: %.3fs\n",
        extra_young_gc_time, old_gc_time, lookahead, extra_young_gc_time_for_lookahead);
    const bool can_amortize_time_cost = extra_young_gc_time_for_lookahead > old_gc_time;
    const bool old_garbage_is_cheaper = current_old_gc_time_per_bytes_freed < current_young_gc_time_per_bytes_freed;
    return can_amortize_time_cost || old_garbage_is_cheaper || is_major_urgent(stats);
}

static double calculate_young_to_old_worker_ratio(const ZDirectorStats& stats)
{
    if (!stats.old_stats.cycle.isTimeTrustable) {
        return 1.0;
    }
    const double young_gc_time = gc_time(stats.young_stats);
    const double old_gc_time = gc_time(stats.old_stats);
    const double reclaimed_per_young_gc = stats.young_stats.stat_heap.reclaimedAverage;
    const double reclaimed_per_old_gc = stats.old_stats.stat_heap.reclaimedAverage;
    const double current_young_bytes_freed_per_gc_time = reclaimed_per_young_gc / young_gc_time;
    const double current_old_bytes_freed_per_gc_time = reclaimed_per_old_gc / old_gc_time;
    if (current_young_bytes_freed_per_gc_time == 0.0) {
        return current_old_bytes_freed_per_gc_time == 0.0 ? 1.0 : static_cast<double>(old_gc_threads(stats));
    }
    return std::min(current_old_bytes_freed_per_gc_time / current_young_bytes_freed_per_gc_time,
        static_cast<double>(old_gc_threads(stats)));
}

static bool rule_major_proactive(const ZDirectorStats& stats)
{
    if (ZCollectionIntervalOnly) {
        return false;
    }
    if (!ZProactive) {
        return false;
    }
    if (!stats.old_stats.cycle.isWarm) {
        return false;
    }
    if (recent_major_sample(stats)) {
        return false;
    }
    const auto proactive_cpu_time = [](const ZStatCycleStats& cycle) {
        return ZSoftMaxPolicy::proactive_time(cycle.serialTime, cycle.serialTimeSd) +
            ZSoftMaxPolicy::proactive_time(cycle.parallelTime, cycle.parallelTimeSd);
    };
    const double cpu_time = proactive_cpu_time(stats.old_stats.cycle) + proactive_cpu_time(stats.young_stats.cycle);
    const double acceptable_gc_interval = cpu_time * ((0.50 / 0.01) - 1.0);
    const double time_until_gc = acceptable_gc_interval - stats.old_stats.cycle.timeSinceLast;
    VLOG(REPORT, "Rule Major: Proactive, AcceptableGCInterval: %.3fs, TimeSinceLastGC: %.3fs, TimeUntilGC: %.3fs\n",
        acceptable_gc_interval, stats.old_stats.cycle.timeSinceLast, time_until_gc);
    return time_until_gc <= 0;
}

static GCReason make_minor_gc_decision(const ZDirectorStats& stats)
{
    if (ZDriver::minor()->is_busy()) {
        return GC_REASON_INVALID;
    }
    if (ZDriver::major()->is_busy() && !stats.old_stats.resize.is_active) {
        return GC_REASON_INVALID;
    }
    if (rule_minor_timer(stats)) {
        return GC_REASON_TIMER;
    }
    if (rule_minor_allocation_rate(stats)) {
        return GC_REASON_ALLOCATION_RATE;
    }
    if (rule_minor_high_usage(stats)) {
        return GC_REASON_HIGH_USAGE;
    }
    return GC_REASON_INVALID;
}

static GCReason make_major_gc_decision(const ZDirectorStats& stats)
{
    if (ZDriver::major()->is_busy()) {
        return GC_REASON_INVALID;
    }
    if (rule_major_timer(stats)) {
        return GC_REASON_TIMER;
    }
    if (rule_major_warmup(stats)) {
        return GC_REASON_WARMUP;
    }
    if (rule_major_proactive(stats)) {
        return GC_REASON_PROACTIVE;
    }
    return GC_REASON_INVALID;
}

enum class ZWorkerSelectionType {
    start_major,
    minor_during_old,
    normal
};

struct ZWorkerCounts {
    uint32_t young_workers;
    uint32_t old_workers;
};

static ZWorkerCounts select_worker_threads(const ZDirectorStats& stats, uint32_t young_workers,
    ZWorkerSelectionType type)
{
    const uint32_t active_young_workers = stats.young_stats.resize.nworkers_current;
    const uint32_t active_old_workers = stats.old_stats.resize.nworkers_current;
    if (Heap::GetHeap().page_allocator().IsAllocationStalling()) {
        return {ZYoungGCThreads, ZOldGCThreads};
    }
    if (active_young_workers + active_old_workers > ConcGCThreads) {
        return {active_young_workers, active_old_workers};
    }
    const double young_to_old_ratio = calculate_young_to_old_worker_ratio(stats);
    uint32_t old_workers = clamp(static_cast<uint32_t>(young_workers * young_to_old_ratio), 1u, ZOldGCThreads);
    if (type != ZWorkerSelectionType::normal && old_workers + young_workers > ConcGCThreads) {
        const double old_ratio = young_to_old_ratio / (1.0 + young_to_old_ratio);
        const double young_ratio = 1.0 - old_ratio;
        const uint32_t young_workers_clamped =
            clamp(static_cast<uint32_t>(ConcGCThreads * young_ratio), 1u, ZYoungGCThreads);
        const uint32_t old_workers_clamped =
            clamp(ConcGCThreads - young_workers_clamped, 1u, ZOldGCThreads);
        if (type == ZWorkerSelectionType::start_major) {
            old_workers = old_workers_clamped;
            young_workers = clamp(std::max(old_workers, young_workers), 1u, ZYoungGCThreads);
        } else if (type == ZWorkerSelectionType::minor_during_old) {
            young_workers = young_workers_clamped;
            old_workers = old_workers_clamped;
        }
    }
    return {young_workers, old_workers};
}

static void adjust_gc(const ZDirectorStats& stats)
{
    if (!UseDynamicNumberOfGCThreads) {
        return;
    }
    if (!stats.young_stats.resize.is_active) {
        // An allocating mutator can stall while only the old follower is running.
        if (stats.old_stats.resize.is_active && stats.old_stats.resize.nworkers_current < ZOldGCThreads &&
            Heap::GetHeap().page_allocator().IsAllocationStallingForOld()) {
            Heap::GetHeap().old().Workers()->request_resize_workers(ZOldGCThreads);
        }
        return;
    }
    const ZDriverRequest request = rule_semi_hard_minor_allocation_rate_dynamic(stats);
    if (request.cause() == GC_REASON_INVALID) {
        return;
    }
    uint32_t desired_young_workers = std::max(request.young_nworkers(), stats.young_stats.resize.nworkers_current);
    if (desired_young_workers > stats.young_stats.resize.nworkers_current) {
        const uint32_t needed_young_increase = desired_young_workers - stats.young_stats.resize.nworkers_current;
        desired_young_workers = std::min(stats.young_stats.resize.nworkers_current + needed_young_increase * 2,
            ZYoungGCThreads);
    }
    const ZWorkerSelectionType type = stats.old_stats.resize.is_active ? ZWorkerSelectionType::minor_during_old :
                                                                       ZWorkerSelectionType::normal;
    const ZWorkerCounts selection = select_worker_threads(stats, desired_young_workers, type);
    if (stats.old_stats.resize.is_active &&
        stats.old_stats.resize.nworkers_current != selection.old_workers) {
        Heap::GetHeap().old().Workers()->request_resize_workers(selection.old_workers);
    }
    if (stats.young_stats.resize.nworkers_current != selection.young_workers) {
        Heap::GetHeap().young().Workers()->request_resize_workers(selection.young_workers);
    }
}

static ZWorkerCounts initial_workers(const ZDirectorStats& stats, ZWorkerSelectionType type)
{
    if (!UseDynamicNumberOfGCThreads) {
        return {ZYoungGCThreads, ZOldGCThreads};
    }
    const ZDriverRequest soft_request = rule_soft_minor_allocation_rate_dynamic(stats);
    const ZDriverRequest hard_request = rule_hard_minor_allocation_rate_dynamic(stats);
    const uint32_t young_workers =
        std::max(1u, std::max(soft_request.young_nworkers(), hard_request.young_nworkers()));
    return select_worker_threads(stats, young_workers, type);
}

static void start_major_gc(const ZDirectorStats& stats, GCReason cause)
{
    const ZWorkerCounts selection = initial_workers(stats, ZWorkerSelectionType::start_major);
    ZDriver::major()->collect(
        ZDriverRequest(cause, selection.young_workers, selection.old_workers));
}

#if defined(MRT_TESTABLE_INTERNALS)
static void InvokeTestBeforeMinorDispatch();
#endif

static bool start_minor_gc(const ZDirectorStats& stats, GCReason cause)
{
    const ZWorkerSelectionType type =
        ZDriver::major()->is_busy() ? ZWorkerSelectionType::minor_during_old :
                                                                ZWorkerSelectionType::normal;
    const ZWorkerCounts selection = initial_workers(stats, type);
#if defined(MRT_TESTABLE_INTERNALS)
    InvokeTestBeforeMinorDispatch();
#endif
    if (!ZGenerationOld::dispatch_minor_unless_major_waiting(
            ZDriverRequest(cause, selection.young_workers, 0))) {
        return false;
    }
    if (UseDynamicNumberOfGCThreads && ZDriver::major()->is_busy()) {
        const ZWorkerResizeStats old_resize_stats = stats.old_stats.resize;
        const uint32_t old_current_workers = old_resize_stats.nworkers_current;

        if (old_current_workers != selection.old_workers) {
            Heap::GetHeap().old().Workers()->request_resize_workers(selection.old_workers);
        }
    }
    return true;
}

static bool start_gc(const ZDirectorStats& stats)
{
    const GCReason major_cause = make_major_gc_decision(stats);
    if (major_cause != GC_REASON_INVALID) {
        start_major_gc(stats, major_cause);
        return true;
    }
    const GCReason minor_cause = make_minor_gc_decision(stats);
    if (minor_cause != GC_REASON_INVALID) {
        if (!ZDriver::major()->is_busy() && rule_major_allocation_rate(stats)) {
            start_major_gc(stats, GC_REASON_ALLOCATION_RATE);
            return true;
        }
        return start_minor_gc(stats, minor_cause);
    }
    return false;
}

static ZWorkerResizeStats sample_worker_resize_stats(const ZStatCycleStats& cycle_stats,
    ZStatWorkersStats worker_stats, ZWorkers* workers)
{
    std::lock_guard<std::mutex> locker(*workers->resizing_lock());
    if (!workers->is_active()) {
        return {};
    }
    const double parallel_gc_duration_passed = worker_stats._accumulated_duration;
    const double parallel_gc_time_passed = worker_stats._accumulated_time;
    const double serial_gc_time_passed = cycle_stats.durationSinceStart - parallel_gc_duration_passed;
    return {true, serial_gc_time_passed, parallel_gc_time_passed, workers->active_workers()};
}

static ZDirectorStats sample_stats()
{
    const uint64_t now = TimeUtil::NanoSeconds();
    auto& regions = Heap::GetHeap().page_allocator();
    ZDirectorStats stats;
    stats.mutator_alloc_rate = ZStatMutatorAllocRate::stats();
    stats.heap.soft_max_heap_size = Heap::GetHeap().soft_max_capacity();
    stats.heap.used = regions.GetAllocatedSize();
    stats.heap.largest_medium_page_size = regions.largest_medium_page_size();
    stats.heap.total_collections = ZCollectedHeap::heap()->total_collections();
    stats.young_stats.cycle = (*ZGeneration::young()).CycleStats().Stats(now);
    stats.old_stats.cycle = (*ZGeneration::old()).CycleStats().Stats(now);
    if (!stats.old_stats.cycle.isWarm) {
        stats.heap.warmup_allowance = ZSoftMaxPolicy::warmup_allowance(stats.heap.soft_max_heap_size,
            Heap::GetHeap().GetMaxCapacity(), regions.large_page_bytes());
    }
    stats.young_stats.workers = (*ZGeneration::young()).StatWorkers()->stats();
    stats.old_stats.workers = (*ZGeneration::old()).StatWorkers()->stats();
    stats.young_stats.resize = sample_worker_resize_stats(stats.young_stats.cycle, stats.young_stats.workers,
        Heap::GetHeap().young().Workers());
    stats.old_stats.resize = sample_worker_resize_stats(stats.old_stats.cycle, stats.old_stats.workers,
        Heap::GetHeap().old().Workers());
    stats.young_stats.stat_heap = (*ZGeneration::young()).StatHeap()->Stats();
    stats.old_stats.stat_heap = (*ZGeneration::old()).StatHeap()->Stats();
    stats.young_stats.general.used = regions.used_generation(ZGenerationId::young);
    stats.old_stats.general.used = regions.used_generation(ZGenerationId::old);
    stats.old_stats.general.total_collections_at_start = Heap::GetHeap().old().total_collections_at_start();
    return stats;
}

#if defined(MRT_TESTABLE_INTERNALS)
namespace {
std::mutex g_testDirectorHookMutex;
std::function<void()> g_testAfterEpochSample;
std::function<void()> g_testBeforeMinorDispatch;
std::atomic<uint64_t> g_testDirectorTicks{ 0 };

void InvokeTestAfterEpochSample()
{
    std::function<void()> hook;
    {
        std::lock_guard<std::mutex> lock(g_testDirectorHookMutex);
        hook = g_testAfterEpochSample;
    }
    if (hook) {
        hook();
    }
}
} // namespace

static void InvokeTestBeforeMinorDispatch()
{
    std::function<void()> hook;
    {
        std::lock_guard<std::mutex> lock(g_testDirectorHookMutex);
        hook = std::move(g_testBeforeMinorDispatch);
    }
    if (hook) {
        hook();
    }
}

ZDriverRequest ZWave1DirectorTestAccess::SoftMinorAllocationRate(size_t capacity, size_t used, size_t medium,
                                                               double rate)
{
    ZDirectorStats stats{};
    stats.heap.soft_max_heap_size = capacity;
    stats.heap.used = used;
    stats.heap.largest_medium_page_size = medium;
    stats.mutator_alloc_rate.avg = rate;
    stats.old_stats.cycle.isTimeTrustable = true;
    stats.old_stats.cycle.isWarm = true;
    stats.young_stats.cycle.parallelTime = 0.01;
    return rule_soft_minor_allocation_rate_dynamic(stats);
}

void ZWave1DirectorTestAccess::SetTestAfterEpochSample(std::function<void()> callback)
{
    std::lock_guard<std::mutex> lock(g_testDirectorHookMutex);
    g_testAfterEpochSample = std::move(callback);
}

void ZWave1DirectorTestAccess::SetTestBeforeMinorDispatch(std::function<void()> callback)
{
    std::lock_guard<std::mutex> lock(g_testDirectorHookMutex);
    g_testBeforeMinorDispatch = std::move(callback);
}

uint64_t ZWave1DirectorTestAccess::TestTickCount()
{
    return g_testDirectorTicks.load(std::memory_order_acquire);
}
#endif

void ZDirector::run_thread()
{
    ZSoftMaxPolicy sizing;
    bool initialized_alloc_epoch = false;
    uint64_t last_young_completed = 0;
    uint64_t last_old_completed = 0;
    uint64_t last_seen_alloc_epoch = 0;
    while (wait_for_tick()) {
        if (!ConcurrentGCThread::IsRuntimeInitialized()) {
            continue;
        }
        auto& regions = Heap::GetHeap().page_allocator();
        // Sample the monotonic allocation epoch BEFORE sample_stats() so any
        // allocation arriving after this boundary advances the epoch past
        // observed_epoch and is guaranteed to be observed on the next tick.
        const uint64_t observed_epoch = regions.mutator_alloc_epoch();
        const uint64_t baseline_epoch = regions.reserve_epoch_baseline();
        if (!initialized_alloc_epoch) {
            last_seen_alloc_epoch = baseline_epoch;
            initialized_alloc_epoch = true;
        } else if (last_seen_alloc_epoch < baseline_epoch) {
            last_seen_alloc_epoch = baseline_epoch;
        }
#if defined(MRT_TESTABLE_INTERNALS)
        InvokeTestAfterEpochSample();
#endif
        ZDirectorStats stats = sample_stats();
        // A larger soft limit helps an allocation burst, but must not erase
        // the collection request that the current limit already calls for.
        const bool started = start_gc(stats);
        const double rate = stats.mutator_alloc_rate.avg;
        if (ZHeuristics::use_dynamic_soft_max()) {
            const auto& young = stats.young_stats;
            const auto& old = stats.old_stats;
            // The heap's total_collections counts mark starts. Use the
            // sequences published with each generation's end statistics.
            const bool new_young = young.cycle.ConsumeCompletion(last_young_completed);
            const bool new_old = old.cycle.ConsumeCompletion(last_old_completed);
            const bool completed = new_young || new_old;
            // Measure live footprint from young mark-end live bytes (excluding
            // concurrent allocations during relocate) plus old-gen measured live
            // bytes. Only Major GC marks OldGen; between Major GCs, old.general.used
            // includes dead promoted midlife objects that Minor GC cannot collect,
            // so once OldGen is warm keep old_live anchored to old.liveAtMarkEnd
            // instead of letting unverified promotions spike live_envelope.
            const size_t young_live = std::min(young.stat_heap.liveAtMarkEnd, young.general.used);
            const size_t old_bound = new_old
                ? old.stat_heap.liveAtMarkEnd
                : (old.stat_heap.liveAtMarkEnd + old.stat_heap.liveAtMarkEnd / 16);
            const size_t old_live = (new_old || (old.cycle.isWarm && old.stat_heap.liveAtMarkEnd > 0))
                ? std::min(old_bound, old.general.used)
                : old.general.used;
            const size_t live = young_live + old_live;
            const double cpu_time = young.cycle.serialTime + young.cycle.parallelTime;
            // A just-finished cycle has nearly zero timeSinceLast. Use the
            // sampled interval between young cycles once warmup is complete.
            const double interval = young.cycle.avgCycleInterval;
            const double cpu_load = old.cycle.isWarm && new_young && interval > 0 ? cpu_time / interval : 0.0;
            const size_t soft = stats.heap.soft_max_heap_size;
            const size_t headroom = ZHeuristics::collection_headroom(soft, stats.heap.largest_medium_page_size);
            const size_t next = sizing.update(soft, regions.current_max_capacity(), stats.heap.used,
                live, headroom, rate, cpu_time, cpu_load,
                OS::InitialActiveProcessorCount(), old.cycle.isWarm, regions.IsAllocationStalling(),
                completed, new_old);
            if (next != soft) {
                stats.heap.soft_max_heap_size = regions.set_soft_max_capacity(next);
                VLOG(REPORT, "SoftMaxHeapSize: %zuM -> %zuM", soft / MB, stats.heap.soft_max_heap_size / MB);
            }
            const uint64_t current_baseline = regions.reserve_epoch_baseline();
            if (last_seen_alloc_epoch < current_baseline) {
                last_seen_alloc_epoch = current_baseline;
            }
            if (observed_epoch > last_seen_alloc_epoch) {
                if (regions.capacity() < stats.heap.soft_max_heap_size) {
                    regions.request_ready_reserve_for_epoch(std::max(rate, 1.0), observed_epoch);
                }
                last_seen_alloc_epoch = observed_epoch;
            }
        }
        if (!started) {
            adjust_gc(stats);
        }
#if defined(MRT_TESTABLE_INTERNALS)
        g_testDirectorTicks.fetch_add(1, std::memory_order_release);
#endif
    }
}

void ZDirector::terminate()
{
    std::lock_guard<std::mutex> locker(monitor);
    stopped = true;
    condition.notify_all();
}

} // namespace MapleRuntime
