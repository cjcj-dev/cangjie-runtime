// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

#include "Heap/z/zHeuristics.hpp"

#include <algorithm>
#include <cmath>
#include "Base/Globals.h"
#include "Common/Runtime.h"
#include "os/Processor.h"

#include "Heap/z/zCPU.inline.hpp"
#include "Heap/z/zGlobals.hpp"
#include "Heap/z/zNUMA.inline.hpp"
#include "Heap/z/zPageAge.hpp"
#include "Heap/z/z_globals.hpp"

#if defined(CJCJ_SELFHOST_ZGC_CYCLE)
// Pure-Cangjie rt_zgc_cycle. No entry returns void: a Cangjie Unit result takes a hidden sret pointer.
extern "C" uint64_t CJCJ_ZCycleHeurMediumPageSize(uint64_t maxHeap, uint64_t granule);
extern "C" uint64_t CJCJ_ZCycleHeurEffectiveMedium(uint64_t capacity, uint64_t minSize, uint64_t maxSize);
extern "C" uint64_t CJCJ_ZCycleHeurInitialSoftMax(uint64_t maxCapacity, uint64_t granule);
extern "C" uint64_t CJCJ_ZCycleHeurShardCount(uint64_t softCapacity, uint64_t cpus, uint64_t maxSlots);
extern "C" uint64_t CJCJ_ZCycleHeurTenuringLimit(uint64_t perAge, uint64_t budget, uint64_t maxAges);
#endif

namespace MapleRuntime {
namespace {
size_t g_maxHeapSize = 0;

#if !defined(CJCJ_SELFHOST_ZGC_CYCLE)
size_t round_down_pow2(size_t value)
{
    if (value <= 1) {
        return value;
    }
    return size_t(1) << (63 - __builtin_clzll(value));
}
#endif

uint32_t nworkers_based_on_ncpus(double cpu_share_in_percent)
{
    const uint32_t ncpu = OS::InitialActiveProcessorCount();
    return static_cast<uint32_t>(std::ceil(ncpu * cpu_share_in_percent / 100.0));
}

uint32_t nworkers_based_on_heap_size(double heap_share_in_percent)
{
    return static_cast<uint32_t>(g_maxHeapSize * (heap_share_in_percent / 100.0) / ZPageSizeSmall);
}

// Keep the CPU-share limit from zHeuristics.cpp:85-108. On small heaps,
// leave space for the director to add workers as an allocation deadline nears.
uint32_t nworkers_based_on_heap_size_floored()
{
    const uint32_t heap_floor = static_cast<uint32_t>(std::min<size_t>(8, g_maxHeapSize / (32 * MB)));
    return std::max(nworkers_based_on_heap_size(2.0), heap_floor);
}

uint32_t nworkers(double cpu_share_in_percent)
{
    return std::min(nworkers_based_on_ncpus(cpu_share_in_percent), nworkers_based_on_heap_size_floored());
}
}

void ZHeuristics::set_max_heap_size(size_t bytes) { g_maxHeapSize = bytes; }
size_t ZHeuristics::max_heap_size() { return g_maxHeapSize; }

void ZHeuristics::set_medium_page_size()
{
#if defined(CJCJ_SELFHOST_ZGC_CYCLE)
    // ZGC zHeuristics.cpp:36-59.
    const size_t size = CJCJ_ZCycleHeurMediumPageSize(g_maxHeapSize, ZGranuleSize);
#else
    const size_t min = ZGranuleSize;
    const size_t max = ZGranuleSize * 16;
    const size_t unclamped = static_cast<size_t>(g_maxHeapSize * 0.03125);
    const size_t clamped = std::min(max, std::max(min, unclamped));
    const size_t size = round_down_pow2(clamped);
#endif
    if (size > ZPageSizeSmall) {
        ZPageSizeMediumMax = size;
        ZPageSizeMediumMaxShift = 63 - __builtin_clzll(ZPageSizeMediumMax);
        ZObjectSizeLimitMedium = ZPageSizeMediumMax / 8;
        ZObjectAlignmentMediumShift = ZPageSizeMediumMaxShift - 13;
        ZObjectAlignmentMedium = 1 << ZObjectAlignmentMediumShift;
        ZPageSizeMediumEnabled = true;
        ZPageSizeMediumMin = ZObjectSizeLimitMedium < ZGranuleSize ? ZGranuleSize :
                             ((ZObjectSizeLimitMedium + ZGranuleSize - 1) & ~(ZGranuleSize - 1));
    }
}

bool ZHeuristics::use_dynamic_soft_max()
{
    return ZAutomaticHeapSizing && !ZSoftMaxExplicitlySet &&
        SoftMaxHeapSize.load(std::memory_order_acquire) != 0;
}

size_t ZHeuristics::relocation_headroom()
{
    const size_t per_numa = (static_cast<size_t>(ConcGCThreads) * ZPageSizeSmall) + ZPageSizeMediumMax;
    return per_numa * std::max<size_t>(1, NumaTopology::SealProcessTopology().Count());
}

size_t ZHeuristics::effective_medium_page_size(size_t effective_capacity)
{
    if (!ZPageSizeMediumEnabled) {
        return 0;
    }
    if (!use_dynamic_soft_max()) {
        return ZPageSizeMediumMax;
    }
#if defined(CJCJ_SELFHOST_ZGC_CYCLE)
    return CJCJ_ZCycleHeurEffectiveMedium(effective_capacity, ZPageSizeMediumMin, ZPageSizeMediumMax);
#else
    return std::max(ZPageSizeMediumMin, std::min(ZPageSizeMediumMax, round_down_pow2(effective_capacity / 32)));
#endif
}

static size_t dynamic_headroom(size_t capacity, size_t largest_medium_page, size_t small_workers)
{
    const size_t medium = largest_medium_page == 0 ? 0 :
        std::max(largest_medium_page, ZHeuristics::effective_medium_page_size(capacity));
    return (small_workers * ZPageSizeSmall + medium) * ZPerNUMAStorage::count();
}

size_t ZHeuristics::relocation_headroom(size_t effective_capacity, size_t max_live_medium_page_size)
{
    if (!use_dynamic_soft_max()) {
        return relocation_headroom();
    }
    const size_t small_workers = std::min<size_t>(ConcGCThreads,
        std::max<size_t>(1, effective_capacity / 50 / ZPageSizeSmall));
    return dynamic_headroom(effective_capacity, max_live_medium_page_size, small_workers);
}

size_t ZHeuristics::relocation_headroom(size_t effective_capacity, bool has_medium_pages)
{
    return relocation_headroom(effective_capacity,
        has_medium_pages ? effective_medium_page_size(effective_capacity) : size_t{0});
}

size_t ZHeuristics::collection_headroom(size_t capacity, size_t largest_medium_page)
{
    // zDirector.cpp:158-161 and zHeuristics.cpp:61-66. Every concurrent worker
    // can claim a private small relocation target before a source page is freed.
    // Bound the total across NUMA partitions so an empty heap still has
    // allocation space even when the worker budget was set for a larger heap.
    const size_t reserve = use_dynamic_soft_max() ? dynamic_headroom(capacity, largest_medium_page, ConcGCThreads)
                                                  : relocation_headroom();
    return std::min(reserve, capacity / 2);
}

size_t ZHeuristics::initial_cache_size(size_t max_capacity)
{
    return std::min(4 * ZGranuleSize, max_capacity);
}

size_t ZHeuristics::initial_soft_max(size_t max_capacity)
{
    // Scale the first sampling window on large heaps without increasing the
    // mapped cache. Bound it even for very large address space reservations.
#if defined(CJCJ_SELFHOST_ZGC_CYCLE)
    return CJCJ_ZCycleHeurInitialSoftMax(max_capacity, ZGranuleSize);
#else
    const size_t window = std::clamp<size_t>(max_capacity / 32, 64 * MB, 512 * MB);
    return std::max(ZGranuleSize, AlignDown(std::min(max_capacity, window), ZGranuleSize));
#endif
}

bool ZHeuristics::use_per_cpu_shared_small_pages()
{
    // The first per-age allocator is constructed before Heap::GetHeap() exists.
    return use_per_cpu_shared_small_pages(soft_max_capacity(max_heap_size()));
}

size_t ZHeuristics::soft_max_capacity(size_t max_capacity)
{
    const size_t soft = SoftMaxHeapSize.load(std::memory_order_acquire);
    // A stand-alone or fixture heap can be constructed without ZArguments.
    // Zero is only honored as an explicit user soft limit.
    return soft == 0 && !ZSoftMaxExplicitlySet ? max_capacity : std::min(max_capacity, soft);
}

uint32_t ZHeuristics::small_page_shard_count()
{
    return small_page_shard_count(soft_max_capacity(max_heap_size()));
}

uint32_t ZHeuristics::small_page_shard_count(size_t soft_capacity)
{
    // ZGC zHeuristics.cpp:69-75: static/explicit heaps retain the baseline
    // per-CPU contract. Dynamic AHS heaps use bounded power-of-2 sharding
    // (1 / 4 / 8 / 16) so 16c/32c/192c all activate at 64 MiB without wasting
    // 192 * 2 MiB active small pages on high-core-count machines.
    const uint32_t max_slots = std::max(1u, ZCPU::count());
    if (!use_dynamic_soft_max()) {
        return significant_heap_overhead() / max_slots >= ZPageSizeSmall ? max_slots : 1u;
    }
#if defined(CJCJ_SELFHOST_ZGC_CYCLE)
    return static_cast<uint32_t>(CJCJ_ZCycleHeurShardCount(soft_capacity, OS::InitialActiveProcessorCount(), max_slots));
#else
    if (soft_capacity <= 48 * MB) {
        return 1u;
    }
    const uint32_t cpu_pow2 = static_cast<uint32_t>(
        round_down_pow2(std::max<size_t>(1, OS::InitialActiveProcessorCount())));
    const uint32_t cap_pow2 = static_cast<uint32_t>(
        round_down_pow2(std::max<size_t>(1, soft_capacity / (16 * MB))));
    const uint32_t bounded = std::min<uint32_t>({16u, cap_pow2, cpu_pow2});
    const uint32_t target = soft_capacity >= 64 * MB
        ? std::max(bounded, std::min<uint32_t>(4u, cpu_pow2))
        : bounded;
    return std::max<uint32_t>(1u, std::min<uint32_t>(target, max_slots));
#endif
}

bool ZHeuristics::use_per_cpu_shared_small_pages(size_t soft_capacity)
{
    if (use_dynamic_soft_max()) {
        return small_page_shard_count(soft_capacity) > 1u;
    }
    const uint32_t ncpu = std::max(1u, ZCPU::count());
    return significant_heap_overhead() / ncpu >= ZPageSizeSmall;
}

uint32_t ZHeuristics::nparallel_workers() { return std::max(nworkers(60.0), 1u); }
uint32_t ZHeuristics::nconcurrent_workers()
{
    // Size the pool for the maximum heap. Collection deadlines cap its
    // relocation reserve against the capacity being evaluated.
    return std::max(nworkers(25.0), 1u);
}

size_t ZHeuristics::significant_heap_overhead()
{
    return static_cast<size_t>(g_maxHeapSize * (ZFragmentationLimit / 100));
}

size_t ZHeuristics::significant_young_overhead()
{
    return static_cast<size_t>(g_maxHeapSize * (ZYoungCompactionLimit / 100));
}

uint32_t ZHeuristics::tenuring_limit(bool has_medium_pages)
{
    // zArguments.cpp:162-170. Charge each age for its relocation targets.
    const size_t per_age = relocation_headroom(max_heap_size(), has_medium_pages);
    const size_t budget = significant_young_overhead();
#if defined(CJCJ_SELFHOST_ZGC_CYCLE)
    return static_cast<uint32_t>(CJCJ_ZCycleHeurTenuringLimit(per_age, budget, kNumRelocationAges));
#else
    uint32_t ages = 0;
    while (ages < kNumRelocationAges && per_age * ages < budget) {
        ++ages;
    }
    return ages;
#endif
}
}
