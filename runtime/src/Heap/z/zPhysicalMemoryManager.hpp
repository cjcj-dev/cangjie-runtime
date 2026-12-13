// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

// ZGC zPhysicalMemoryManager.hpp:38-77.

#pragma once
#include "Heap/z/zAddress.hpp"
#include "Heap/z/zArray.hpp"
#include "Heap/z/zGranuleMap.hpp"
#include "Heap/z/zRange.hpp"
#include "Heap/z/zRangeRegistry.hpp"
#include "Heap/z/zValue.hpp"
#include "zPhysicalMemoryBacking.hpp"

namespace MapleRuntime {

class ZVirtualMemory;

using ZBackingIndexRange = ZRange<zbacking_index, zbacking_index_end>;

class ZPhysicalMemoryManager {
private:
  using ZBackingIndexRegistry = ZRangeRegistry<ZBackingIndexRange>;

  ZPhysicalMemoryBacking          _backing;
  ZPerNUMA<ZBackingIndexRegistry> _partition_registries;
  ZGranuleMap<zbacking_index>     _physical_mappings;

  void copy_to_stash(ZArraySlice<zbacking_index> stash, const ZVirtualMemory& vmem) const;
  void copy_from_stash(const ZArraySlice<const zbacking_index> stash, const ZVirtualMemory& vmem);

public:
  ZPhysicalMemoryManager(size_t max_capacity);

  bool is_initialized() const;
#if defined(__linux__) || defined(hongmeng)
  bool defer_startup_thp(uintptr_t base, bool first) const { return _backing.defer_startup_thp(base, first); }
  bool promote_startup_page(uintptr_t base, bool collapse) const {
    return _backing.promote_startup_page(base, collapse);
  }
  void note_dense_eden() { _backing.note_dense_eden(); }
#endif
  bool commits_zeroed_memory() const {
#if defined(__linux__) || defined(hongmeng)
    return _backing.uses_anonymous_backing();
#else
    return false;
#endif
  }

  void warn_commit_limits(size_t max_capacity) const;
  void try_enable_uncommit(size_t min_capacity, size_t max_capacity);

  void alloc(const ZVirtualMemory& vmem, uint32_t numa_id);
  void free(const ZVirtualMemory& vmem, uint32_t numa_id);

  size_t commit(const ZVirtualMemory& vmem, uint32_t numa_id);
  size_t uncommit(const ZVirtualMemory& vmem);

  void map(const ZVirtualMemory& vmem, uint32_t numa_id) const;
  void unmap(const ZVirtualMemory& vmem) const;

  void copy_physical_segments(const ZVirtualMemory& to, const ZVirtualMemory& from);

  void sort_segments_physical(const ZVirtualMemory& vmem);

  void stash_segments(const ZVirtualMemory& vmem, ZArray<zbacking_index>* stash_out) const;
  void restore_segments(const ZVirtualMemory& vmem, const ZArray<zbacking_index>& stash);

  void stash_segments(const ZArraySlice<const ZVirtualMemory>& vmems, ZArray<zbacking_index>* stash_out) const;
  void restore_segments(const ZArraySlice<const ZVirtualMemory>& vmems, const ZArray<zbacking_index>& stash);
};

} // namespace MapleRuntime
