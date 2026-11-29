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
#include "Heap/z/z_globals.hpp"

namespace MapleRuntime {
namespace {
size_t g_maxHeapSize = 0;

size_t round_down_pow2(size_t value)
{
    if (value <= 1) {
        return value;
    }
    return size_t(1) << (63 - __builtin_clzll(value));
}

uint32_t nworkers_based_on_ncpus(double cpu_share_in_percent)
{
    const uint32_t ncpu = OS::InitialActiveProcessorCount();
    return static_cast<uint32_t>(std::ceil(ncpu * cpu_share_in_percent / 100.0));
}

uint32_t nworkers_based_on_heap_size(double heap_share_in_percent)
{
    return static_cast<uint32_t>(g_maxHeapSize * (heap_share_in_percent / 100.0) / ZPageSizeSmall);
}

uint32_t nworkers(double cpu_share_in_percent)
{
    return std::min(nworkers_based_on_ncpus(cpu_share_in_percent), nworkers_based_on_heap_size(2.0));
}
}

void ZHeuristics::set_max_heap_size(size_t bytes) { g_maxHeapSize = bytes; }
size_t ZHeuristics::max_heap_size() { return g_maxHeapSize; }

void ZHeuristics::set_medium_page_size()
{
    const size_t min = ZGranuleSize;
    const size_t max = ZGranuleSize * 16;
    const size_t unclamped = static_cast<size_t>(g_maxHeapSize * 0.03125);
    const size_t clamped = std::min(max, std::max(min, unclamped));
    const size_t size = round_down_pow2(clamped);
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
    return std::max(ZPageSizeMediumMin, std::min(ZPageSizeMediumMax, round_down_pow2(effective_capacity / 32)));
}

size_t ZHeuristics::relocation_headroom(size_t effective_capacity, size_t max_live_medium_page_size)
{
    if (!use_dynamic_soft_max()) {
        return relocation_headroom();
    }
    // ZGC zHeuristics.cpp:61-73: reserve relocation targets per NUMA partition,
    // covering the largest live Medium page so shrinking soft_max never forces
    // larger pre-existing Medium pages into in-place fallback.
    const size_t small_workers = std::min<size_t>(ConcGCThreads,
        std::max<size_t>(1, effective_capacity / 50 / ZPageSizeSmall));
    const size_t medium = max_live_medium_page_size > 0
        ? std::max(max_live_medium_page_size, effective_medium_page_size(effective_capacity))
        : 0;
    return (small_workers * ZPageSizeSmall + medium) * ZPerNUMAStorage::count();
}

size_t ZHeuristics::relocation_headroom(size_t effective_capacity, bool has_medium_pages)
{
    return relocation_headroom(effective_capacity,
        has_medium_pages ? effective_medium_page_size(effective_capacity) : size_t{0});
}

size_t ZHeuristics::initial_soft_max(size_t max_capacity)
{
    const size_t target = std::max<size_t>(32 * MB, std::min<size_t>(64 * MB, max_capacity / 64));
    return std::min(max_capacity, AlignUp(target, ZGranuleSize));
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

bool ZHeuristics::use_per_cpu_shared_small_pages(size_t soft_capacity)
{
    // ZGC zHeuristics.cpp:69-75: under AHS, soft_capacity tracks the working
    // set across InitialActiveProcessorCount(); static/explicit heaps match
    // baseline max_heap_size (significant_heap_overhead) and ZCPU::count().
    if (use_dynamic_soft_max()) {
        const size_t overhead = static_cast<size_t>(soft_capacity * (2.0 * ZFragmentationLimit / 100.0));
        return overhead / OS::InitialActiveProcessorCount() >= ZPageSizeSmall;
    }
    const uint32_t ncpu = std::max(1u, ZCPU::count());
    return significant_heap_overhead() / ncpu >= ZPageSizeSmall;
}

uint32_t ZHeuristics::nparallel_workers() { return std::max(nworkers(60.0), 1u); }
uint32_t ZHeuristics::nconcurrent_workers() { return std::max(nworkers(25.0), 1u); }

size_t ZHeuristics::significant_heap_overhead()
{
    return static_cast<size_t>(g_maxHeapSize * (ZFragmentationLimit / 100));
}

size_t ZHeuristics::significant_young_overhead()
{
    return static_cast<size_t>(g_maxHeapSize * (ZYoungCompactionLimit / 100));
}
}
