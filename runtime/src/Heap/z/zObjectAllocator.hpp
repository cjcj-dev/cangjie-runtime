// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#ifndef MRT_OBJECT_ALLOCATOR_H
#define MRT_OBJECT_ALLOCATOR_H

#include "Heap/z/zDeferredConstructed.inline.hpp"
#include "Heap/z/zValue.inline.hpp"
#include "Heap/z/zLock.hpp"
#include "Heap/z/zPageAge.hpp"
#include "Heap/z/zPageFwd.hpp"
#include <atomic>
#include "Heap/z/zAllocationFlags.hpp"
#include "Heap/z/zPageType.hpp"

namespace MapleRuntime {
class ZObjectAllocator {
public:
    struct PerAge {
        explicit PerAge(PageAge pageAge);
        const PageAge age;
        bool usePerCpuSharedSmallPages;
        uint32_t smallPageShardCount;
        uint32_t smallPageShardMask;
        ZPerCPU<ZPage*> sharedSmallPage;
        ZContended<ZPage*> sharedMediumPage;
        ZLock mediumPageAllocLock;

        void update_small_page_sharding(size_t soft_capacity);
        uint32_t small_page_slot() const;

        ZPage* alloc_page(ZPageType type, size_t size, ZAllocationFlags flags);
        void undo_alloc_page(ZPage* page);
        uintptr_t alloc_object_in_shared_page(ZPage** shared, ZPageType type, size_t pageSize,
                                              size_t size, ZAllocationFlags flags);
        uintptr_t alloc_object_in_medium_page(size_t size, ZAllocationFlags flags);
        uintptr_t alloc_small_object(size_t size, ZAllocationFlags flags);
        uintptr_t alloc_medium_object(size_t size, ZAllocationFlags flags);
        uintptr_t alloc_large_object(size_t size, ZAllocationFlags flags);
        uintptr_t alloc_object(size_t size, ZAllocationFlags flags);
        void retire_pages();
        ZPage** shared_small_page_addr();
        ZPage* const* shared_small_page_addr() const;
        ZPage** shared_medium_page_addr();
        ZPage* const* shared_medium_page_addr() const;
    };

    ZObjectAllocator();
    PerAge* allocator(PageAge age) { return objectAllocators[untype(age)].get(); }
    const PerAge* allocator(PageAge age) const { return objectAllocators[untype(age)].get(); }
    size_t fast_available(PageAge age) const;
    uintptr_t alloc(size_t size);
    uintptr_t alloc_for_relocation(size_t size, PageAge age);
    void retire_pages(PageAgeRange ages);

private:
    ZDeferredConstructed<PerAge> objectAllocators[kPageAgeCount];
};

// zObjectAllocator.cpp:48-54: bounded power-of-2 sharding under AHS, full
// per-CPU indexing on static/explicit heaps when ZHeuristics enables it.
inline uint32_t ZObjectAllocator::PerAge::small_page_slot() const
{
    const uint32_t shards = __atomic_load_n(&smallPageShardCount, __ATOMIC_RELAXED);
    if (shards <= 1u) {
        return 0u;
    }
    const uint32_t cpu = ZCPU::id();
    if (shards == ZCPU::count()) {
        return cpu;
    }
    return cpu & __atomic_load_n(&smallPageShardMask, __ATOMIC_RELAXED);
}

inline ZPage** ZObjectAllocator::PerAge::shared_small_page_addr()
{
    return sharedSmallPage.addr(small_page_slot());
}

inline ZPage* const* ZObjectAllocator::PerAge::shared_small_page_addr() const
{
    return sharedSmallPage.addr(small_page_slot());
}

inline ZPage** ZObjectAllocator::PerAge::shared_medium_page_addr()
{
    return sharedMediumPage.addr();
}

inline ZPage* const* ZObjectAllocator::PerAge::shared_medium_page_addr() const
{
    return sharedMediumPage.addr();
}

} // namespace MapleRuntime
#endif
