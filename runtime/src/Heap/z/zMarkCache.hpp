// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#ifndef MRT_ZMARKCACHE_HPP
#define MRT_ZMARKCACHE_HPP
#include <cstddef>
#include <cstdint>
#include "Heap/z/zPageFwd.hpp"
#include "Heap/z/zGlobals.hpp"

#if defined(CJCJ_SELFHOST_ZGC_HEAP)
// rt_zgc z_page.cj: a worker-local ring of objects whose bitmap word is being prefetched.
extern "C" uint64_t CJCJ_ZMarkPrefetchRingSwap(uint64_t* ring, uint64_t address, uint64_t page, uint64_t bitmapWord);
extern "C" uint64_t CJCJ_ZMarkPrefetchRingTake(uint64_t* ring);
#endif

namespace MapleRuntime {
class MarkLiveCache {
public:
    explicit MarkLiveCache(size_t stripeCount);
    ~MarkLiveCache();
    MarkLiveCache(const MarkLiveCache&) = delete;
    MarkLiveCache& operator=(const MarkLiveCache&) = delete;

    void SetNStripes(size_t stripeCount);
    void IncLive(ZPage* region, size_t bytes);
    void Flush();

#if defined(CJCJ_SELFHOST_ZGC_HEAP)
    // Only ZMark::Drain enables deferral, and it empties the ring before it returns.
    bool DefersMarks() const { return defersMarks; }
    void SetDefersMarks(bool value) { defersMarks = value; }
    // Parks an object and replaces it with the oldest parked one; false while the ring fills up.
    bool DeferMark(uint64_t& address, ZPage*& page, uint64_t bitmapWord)
    {
        address = CJCJ_ZMarkPrefetchRingSwap(ring, address, reinterpret_cast<uint64_t>(page), bitmapWord);
        page = reinterpret_cast<ZPage*>(ring[1]);
        return address != 0;
    }
    bool TakeDeferredMark(uint64_t& address, ZPage*& page)
    {
        address = CJCJ_ZMarkPrefetchRingTake(ring);
        page = reinterpret_cast<ZPage*>(ring[1]);
        return address != 0;
    }
#endif

private:
    struct Entry {
        ZPage* region = nullptr;
        size_t bytes = 0;
        uint32_t objects = 0;
    };

    void Evict(Entry& entry);
    size_t shift;
    Entry entries[ZMarkCacheSize];
#if defined(CJCJ_SELFHOST_ZGC_HEAP)
    // Cursor, page of the last returned object, 16 (address, page) slots: the layout z_page.cj indexes.
    uint64_t ring[34] = {};
    static_assert(sizeof(ring) == (2 + 16 * 2) * sizeof(uint64_t), "z_page.cj mark prefetch ring layout");
    bool defersMarks = false;
#endif
};
} // namespace MapleRuntime
#endif
