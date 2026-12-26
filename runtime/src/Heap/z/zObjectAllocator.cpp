// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include "Heap/z/zPage.inline.hpp"
#include "Heap/z/zObjectAllocator.hpp"
#include "Heap/z/zHeuristics.hpp"
#include "Heap/z/zGlobals.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <sched.h>
#include <unistd.h>
#include <vector>
#if defined(_WIN64)
#include <processthreadsapi.h>
#endif

#include "Base/CString.h"
#include "Base/LogFile.h"
#include "Base/TimeUtils.h"
#include "Heap/z/zCollectedHeap.hpp"
#include "Heap/z/zForwarding.hpp"
#include "Heap/z/zDriver.hpp"
#include "Heap/z/zMark.hpp"
#include "Heap/z/zDirector.hpp"
#include "Heap/z/zUncommitter.hpp"
#include "Heap/z/zStat.hpp"
#include "Heap/z/zRelocationSetSelector.hpp"
#include "Common/BaseObject.h"
#include "Common/ScopedObjectAccess.h"
#include "Heap/z/zHeap.hpp"
#include "Heap/z/zRememberedSet.hpp"
#include "Heap/shared/collectedHeap.hpp"
#include "Heap/z/zForwardingTable.hpp"
#include "Mutator/Mutator.inline.h"
#include "Mutator/MutatorManager.h"
#include "ObjectModel/RefField.inline.h"
#if defined(CANGJIE_TSAN_SUPPORT)
#include "Sanitizer/SanitizerInterface.h"
#endif
#include "Sync/Sync.h"

namespace MapleRuntime {
#if defined(CJCJ_SELFHOST_ZGC_ALLOC)
// rt_zgc_cycle/src/z_heap.cj.
extern "C" uintptr_t CJCJ_ZObjectAllocatorAlloc(ZPage** shared, ZPage** observed, size_t size, uintptr_t heapBase);
extern "C" uintptr_t CJCJ_ZObjectAllocatorInstall(ZPage** shared, ZPage* observed, ZPage* fresh, size_t size,
                                                  uintptr_t heapBase);
extern "C" size_t CJCJ_ZObjectAllocatorRemaining(ZPage* const* shared);
#endif

void ZObjectAllocator::PerAge::update_small_page_sharding(size_t soft_capacity)
{
    const uint32_t shards = ZHeuristics::small_page_shard_count(soft_capacity);
    const bool perCpu = ZHeuristics::use_per_cpu_shared_small_pages(soft_capacity);
    const bool isPow2 = shards != 0 && (shards & (shards - 1u)) == 0;
    const uint32_t mask = (shards == ZCPU::count() && !isPow2) ? 0u : (shards - 1u);
    __atomic_store_n(&smallPageShardCount, shards, __ATOMIC_RELAXED);
    __atomic_store_n(&smallPageShardMask, mask, __ATOMIC_RELAXED);
    __atomic_store_n(&usePerCpuSharedSmallPages, perCpu, __ATOMIC_RELAXED);
}

// zObjectAllocator.cpp:40-45
ZObjectAllocator::PerAge::PerAge(PageAge pageAge)
    : age(pageAge),
      usePerCpuSharedSmallPages(false),
      smallPageShardCount(1u),
      smallPageShardMask(0u),
      sharedSmallPage(nullptr),
      sharedMediumPage(nullptr)
{
    update_small_page_sharding(ZHeuristics::soft_max_capacity(ZHeuristics::max_heap_size()));
}

// ZObjectAllocator::PerAge::alloc_page, ZHeap::alloc_page/account_alloc_page.
ZPage* RegionManager::AllocateSharedPage(size_t size, ZPageType role,
                                             PageAge age, ZAllocationFlags flags)
{
    ZPage* page = Heap::alloc_page(size, role, age, flags);
    if (page == nullptr) { return nullptr; }
    page->reset(age);
#if defined(__linux__) || defined(hongmeng)
    // One cache extent can supply several independent Eden and survivor shards.
    // Set the advice before publishing this shard to concurrent allocators.
    if (page->is_small()) {
        const uintptr_t base = page->GetRegionStart();
        const bool deferred = physicalMemory->defer_startup_thp(base, base == reservedStart);
        page->_startup_page_pending.store(deferred, std::memory_order_relaxed);
    }
#endif
    return page;
}

// ZGC zObjectAllocator.cpp:56-64.
ZPage* ZObjectAllocator::PerAge::alloc_page(ZPageType type, size_t size, ZAllocationFlags flags)
{
    return Heap::GetHeap().page_allocator().AllocateSharedPage(size, type, age, flags);
}

void ZObjectAllocator::PerAge::undo_alloc_page(ZPage* page)
{
    Heap::GetHeap().undo_alloc_page(page);
}

// ZGC zObjectAllocator.cpp:66-110: reserve the object before publishing its page.
uintptr_t ZObjectAllocator::PerAge::alloc_object_in_shared_page(
    ZPage** shared, ZPageType type, size_t pageSize, size_t size, ZAllocationFlags flags)
{
#if defined(CJCJ_SELFHOST_ZGC_ALLOC)
    ZPage* page;
    uintptr_t addr = CJCJ_ZObjectAllocatorAlloc(shared, &page, size, ZAddressHeapBase);
#else
    ZPage* page = __atomic_load_n(shared, __ATOMIC_ACQUIRE);
    uintptr_t addr = page == nullptr ? 0 : page->alloc_object_atomic(size);
#endif
    if (addr != 0) { return addr; }
#if defined(__linux__) || defined(hongmeng)
    // A failed small allocation on an existing Eden page means at least
    // seven eighths of that page have been allocated, even for a max TLAB.
    if (page != nullptr && type == ZPageType::small && age == PageAge::eden) {
        Heap::GetHeap().page_allocator().note_dense_eden();
    }
#endif
    ZPage* fresh = alloc_page(type, pageSize, flags);
    if (fresh == nullptr) { return 0; }
    addr = fresh->alloc_object(size);
    CHECK(addr != 0);
#if defined(CJCJ_SELFHOST_ZGC_ALLOC)
    const uintptr_t winner = CJCJ_ZObjectAllocatorInstall(shared, page, fresh, size, ZAddressHeapBase);
    if (winner == 0) { return addr; }
    undo_alloc_page(fresh);
    return winner;
#else
    for (;;) {
        if (__atomic_compare_exchange_n(shared, &page, fresh, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            return addr;
        }
        if (page == nullptr) { continue; }
        const uintptr_t previous = page->alloc_object_atomic(size);
        if (previous == 0) { continue; }
        undo_alloc_page(fresh);
        return previous;
    }
#endif
}

// ZGC zObjectAllocator.cpp:112-158: page-local, locked non-blocking, unlocked blocking.
uintptr_t ZObjectAllocator::PerAge::alloc_object_in_medium_page(size_t size, ZAllocationFlags flags)
{
    ZPage** shared = shared_medium_page_addr();
#if defined(CJCJ_SELFHOST_ZGC_ALLOC)
    ZPage* page;
    uintptr_t addr = CJCJ_ZObjectAllocatorAlloc(shared, &page, size, ZAddressHeapBase);
#else
    ZPage* page = __atomic_load_n(shared, __ATOMIC_ACQUIRE);
    uintptr_t addr = page == nullptr ? 0 : page->alloc_object_atomic(size);
#endif
    if (addr == 0) {
        std::lock_guard<ZLock> lock(mediumPageAllocLock);
        ZAllocationFlags nonBlocking = flags;
        nonBlocking.set_non_blocking();
        const size_t pageSize = ZHeuristics::effective_medium_page_size(Heap::GetHeap().soft_max_capacity());
        if (ZPageSizeMediumMin < pageSize) {
            ZAllocationFlags fastMedium = nonBlocking;
            fastMedium.set_fast_medium();
            addr = alloc_object_in_shared_page(shared, ZPageType::medium, pageSize, size, fastMedium);
        }
        if (addr == 0) {
            addr = alloc_object_in_shared_page(shared, ZPageType::medium, pageSize, size, nonBlocking);
        }
    }
    if (addr == 0 && !flags.non_blocking()) {
        const size_t pageSize = ZHeuristics::effective_medium_page_size(Heap::GetHeap().soft_max_capacity());
        addr = alloc_object_in_shared_page(shared, ZPageType::medium, pageSize, size, flags);
    }
    return addr;
}

uintptr_t ZObjectAllocator::PerAge::alloc_large_object(size_t size, ZAllocationFlags flags)
{
    ZPage* page = alloc_page(ZPageType::large, AlignUp(size, ZGranuleSize), flags);
    return page == nullptr ? 0 : page->alloc_object(size);
}

uintptr_t ZObjectAllocator::PerAge::alloc_medium_object(size_t size, ZAllocationFlags flags)
{
    return alloc_object_in_medium_page(size, flags);
}

uintptr_t ZObjectAllocator::PerAge::alloc_small_object(size_t size, ZAllocationFlags flags)
{
    const uintptr_t addr = alloc_object_in_shared_page(shared_small_page_addr(), ZPageType::small,
                                                       ZPageSizeSmall, size, flags);
#if defined(__linux__) || defined(hongmeng)
    // Keep startup SmallPages on 4 KiB pages until cumulative allocations
    // cross half of the 2 MiB granule, avoiding 2 MiB THP inflation on small
    // processes while promoting once the page becomes genuinely dense.
    constexpr size_t threshold = 1 * MB;
    const size_t offset = addr % ZPageSizeSmall;
    if (UNLIKELY(addr != 0 && offset < threshold && offset + size >= threshold)) {
        ZPage* const page = Heap::page(to_zaddress_unsafe(addr));
        Heap::GetHeap().page_allocator().promote_startup_page(page, true /* collapse */);
    }
#endif
    return addr;
}

uintptr_t ZObjectAllocator::PerAge::alloc_object(size_t size, ZAllocationFlags flags)
{
    if (size <= ZObjectSizeLimitSmall) {
        return alloc_small_object(size, flags);
    } else if (size <= ZObjectSizeLimitMedium) {
        return alloc_medium_object(size, flags);
    } else {
        return alloc_large_object(size, flags);
    }
}

// ZGC zObjectAllocator.cpp:226-236.
size_t ZObjectAllocator::fast_available(PageAge age) const
{
    CHECK_DETAIL(ThreadLocal::GetMutator() != nullptr, "Should be a mutator thread");

    ZPage* const* shared = allocator(age)->shared_small_page_addr();
#if defined(CJCJ_SELFHOST_ZGC_ALLOC)
    return CJCJ_ZObjectAllocatorRemaining(shared);
#else
    ZPage* page = __atomic_load_n(shared, __ATOMIC_ACQUIRE);
    return page == nullptr ? 0 : page->remaining();
#endif
}

// ZGC zObjectAllocator.cpp:238-241.
uintptr_t ZObjectAllocator::alloc(size_t size)
{
    ZAllocationFlags flags;
    return allocator(PageAge::eden)->alloc_object(size, flags);
}

// ZGC zObjectAllocator.cpp:243-250.
uintptr_t ZObjectAllocator::alloc_for_relocation(size_t size, PageAge age)
{
    CHECK(untype(age) < kPageAgeCount);
    ZAllocationFlags flags;
    flags.set_non_blocking();
    return allocator(age)->alloc_object(size, flags);
}

// ZGC zObjectAllocator.cpp:196-202.
void ZObjectAllocator::PerAge::retire_pages()
{
    CHECK_DETAIL(MutatorManager::Instance().WorldStopped(), "Should be at safepoint");

    sharedMediumPage.set(nullptr);
    sharedSmallPage.set_all(nullptr);
    if (ZHeuristics::use_dynamic_soft_max()) {
        size_t capacity = Heap::GetHeap().soft_max_capacity();
        // Eden refills contend with all running mutators. After startup,
        // give those refills up to one active page per 8 MiB instead of
        // 16 MiB, with the same 16-slot cap. Keep the single-slot small-heap
        // tier and the startup and survivor allocation budgets.
        if (age == PageAge::eden && capacity >= 64 * MB && capacity < 256 * MB) {
            capacity *= 2;
        }
        update_small_page_sharding(capacity);
    }
}

// ZObjectAllocator::retire_pages (zObjectAllocator.cpp:220-224).
// Called in the corresponding generation's mark-start pause. The lifecycle
// lists retain pages; retirement only removes allocation shortcuts.
void ZObjectAllocator::retire_pages(PageAgeRange ages)
{
    for (PageAge age : ages) {
        allocator(age)->retire_pages();
    }
}

ZObjectAllocator::ZObjectAllocator()
{
    for (PageAge age : kPageAgeRangeAll) {
        objectAllocators[untype(age)].initialize(age);
    }
}
} // namespace MapleRuntime
