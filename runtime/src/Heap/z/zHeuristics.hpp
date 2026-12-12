// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

#ifndef SHARE_GC_Z_ZHEURISTICS_HPP
#define SHARE_GC_Z_ZHEURISTICS_HPP

#include <cstddef>
#include <cstdint>

namespace MapleRuntime {
class ZHeuristics {
public:
    static void set_medium_page_size();
    static bool use_dynamic_soft_max();
    static size_t relocation_headroom();
    static size_t relocation_headroom(size_t effective_capacity, bool has_medium_pages);
    static size_t relocation_headroom(size_t effective_capacity, size_t max_live_medium_page_size);
    static size_t collection_headroom(size_t capacity, size_t largest_medium_page);
    static size_t effective_medium_page_size(size_t effective_capacity);
    static size_t initial_cache_size(size_t max_capacity);
    static size_t initial_soft_max(size_t max_capacity);
    static size_t soft_max_capacity(size_t max_capacity);
    static bool use_per_cpu_shared_small_pages();
    static bool use_per_cpu_shared_small_pages(size_t soft_capacity);
    static uint32_t small_page_shard_count();
    static uint32_t small_page_shard_count(size_t soft_capacity);
    static uint32_t nparallel_workers();
    static uint32_t nconcurrent_workers();
    static size_t significant_heap_overhead();
    static size_t significant_young_overhead();
    static uint32_t tenuring_limit(bool has_medium_pages);
    static void set_max_heap_size(size_t bytes);
    static size_t max_heap_size();
};
}

#endif
