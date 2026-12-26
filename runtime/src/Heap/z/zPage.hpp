// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#ifndef MRT_ZPAGE_H
#define MRT_ZPAGE_H

#include "Heap/z/zPageAge.hpp"
#include "Heap/z/zPageType.hpp"
#include "Heap/z/zPageFwd.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <limits>
#include <sched.h>
#include <list>
#include <map>
#include <set>
#include <unordered_map>
#include <vector>
#ifdef _WIN64
#include <errhandlingapi.h>
#include <handleapi.h>
#include <memoryapi.h>
#else
#include <dlfcn.h>
#include <sys/mman.h>
#endif
#include "Base/Globals.h"
#include "Base/Log.h"
#include "Base/MemUtils.h"
#include "Base/Panic.h"
#include "Base/RwLock.h"
#include "Heap/z/zForwarding.hpp"
#include "Heap/z/zSafeDelete.hpp"
#include "Heap/z/zUncommitter.hpp"
#include "Heap/z/zForwardingTable.hpp"
#include "Heap/z/zVirtualMemory.hpp"
#include "Heap/z/zGranuleMap.hpp"

#include "Base/TimeUtils.h"
#include "securec.h"
#ifdef CANGJIE_ASAN_SUPPORT
#include "Sanitizer/SanitizerInterface.h"
#endif

#include "Heap/z/zLiveMap.hpp"
#include "Heap/z/zRememberedSet.hpp"
namespace MapleRuntime {

class ZPage {
    friend class ForwardingTable;
private:
    const ZPageType _type;
    ZGenerationId _generation_id;
    PageAge _age;
    const uint8_t _object_alignment_shift;
    uint32_t _seqnum;
    uint32_t _seqnum_other;
    uint32_t _partition_id;
    const ZVirtualMemory _virtual;
    volatile zoffset_end _top;
    friend class RegionManager;

    // Offsets used by zNativePageAlloc in rt_zgc_cycle/src/z_heap.cj.
    static void CheckSelfhostLayout()
    {
        static_assert(sizeof(ZVirtualMemory) == 16 && ZVirtualMemory::size_offset() == 8);
        static_assert(offsetof(ZPage, _object_alignment_shift) == 3);
        static_assert(offsetof(ZPage, _virtual) == 16);
        static_assert(offsetof(ZPage, _top) == 32 && sizeof(_top) == 8);
    }

    // Initially true only for entirely new anonymous backing. Revoked before
    // any allocation-top rewind can hand out bytes previously owned by an object.
    std::atomic<bool> _zeroed_tail{false};
#if defined(__linux__) || defined(hongmeng)
    std::atomic<bool> _startup_page_pending{false};
#endif
    ZLiveMap _livemap;
    ZRememberedSet _remembered_set;
    bool _relocate_promoted;
public:
    using Page = ZPage;
    // The table serializes publication/unbinding of this facade's owner.
    friend class ForwardingTable;
public:


    // regarding a object as a large object when the size is greater than 8 units.

    // release a large object when the size is greater than 4096KB.

    // ZPage::generation()->seqnum(), shared by all pages in that generation.
    ZGeneration* generation();
    const ZGeneration* generation() const;
    void ResetPageSequence();
    void reset_seqnum() { ResetPageSequence(); }
    uint64_t BirthSequence() const { return _seqnum; }
    uint64_t OtherSequence() const { return _seqnum_other; }
    uint32_t seqnum() const { return _seqnum; }
    bool IsAllocating() const;
    bool IsRelocatable() const;
    bool is_allocating() const { return IsAllocating(); }
    bool is_relocatable() const { return IsRelocatable(); }
    friend class ZPageTest;

    ZPageType type() const { return _type; }
    uint32_t partition_id() const { return _partition_id; }
    bool has_zeroed_tail() const { return _zeroed_tail.load(std::memory_order_acquire); }
    void reset_top_for_allocation()
    {
        _zeroed_tail.store(false, std::memory_order_release);
        _top = to_zoffset_end(start());
    }
    PageAge age() const { return _age; }
    bool is_young() const { return IsYoungRegion(); }
    bool allows_raw_null() const;
    void set_is_relocate_promoted();
    __attribute__((visibility("hidden"))) void clear_is_relocate_promoted();
    bool is_small() const { return _type == ZPageType::small; }
    bool is_medium() const { return _type == ZPageType::medium; }
    bool is_large() const { return _type == ZPageType::large; }
    const char* type_to_string() const;
    size_t object_alignment() const;
    zoffset start() const { return _virtual.start(); }
    zoffset_end end() const { return _virtual.end(); }
    size_t size() const { return _virtual.size(); }
    zoffset_end top() const
    {
        zoffset_end value;
        __atomic_load(&_top, &value, __ATOMIC_ACQUIRE);
        return value;
    }
    size_t remaining() const
    {
        return GetRegionEnd() > GetRegionAllocPtr() ? GetRegionEnd() - GetRegionAllocPtr() : 0;
    }
    size_t used() const { return GetRegionAllocatedSize(); }
    ZPage* clone_for_promotion() const;
    uintptr_t alloc_object(size_t size);
    uintptr_t alloc_object_atomic(size_t size);
    bool undo_alloc_object(uintptr_t addr, size_t size);
    bool undo_alloc_object_atomic(uintptr_t addr, size_t size);
    ZPage* reset(PageAge age);

    ZPage(ZPageType type, PageAge age, const ZVirtualMemory& vmem);


    // enroltime: when does a region actually join the relocation set?
    //
    // OpenJDK installs the whole set before the colour flips: ZRelocationSet::install runs in the
    // concurrent select_relocation_set (zGeneration.cpp:254), and only afterwards does
    // relocate_start -> flip_relocate_start run (:918 -> :922 -> :651).  Because of that ordering,
    // "painted with the current colour, after the flip" is equivalent to "names an object that
    // will not move this cycle", and ZGC's whole colour-epoch argument rests on that equivalence.
    //
    // Pages join the relocation set when forwarding is installed (zRelocationSet.cpp
    // install). A store-good value painted after relocate-start must already name a
    // to-version or wait for the page worker (zRelocate.cpp:382-415).
    //
    // GCPhase is the cheap witness: PREFORWARD/FORWARD mean the relocate-start flip has run.
    static std::atomic<uint64_t>& EnrolBeforeFlip();
    static std::atomic<uint64_t>& EnrolAfterFlip();

    ZPage();
    static ZPage* NullRegion();

    ZLiveMap& livemap();
    const ZLiveMap& livemap() const;


    Generation GetOwnerGeneration() const;

    // ---- ZPage livemap surface (zPage.inline.hpp:57-70, 223-331, 371-392) ----
    // Names follow ZGC.
    static uint32_t object_max_count_for(ZPageType type, size_t size);
    int object_alignment_shift() const;
    uint32_t object_max_count() const;

    bool is_in(zaddress addr) const;
    bool is_in(zoffset offset) const;

    bool is_marked() const;

    BitMap::idx_t bit_index(zaddress addr) const;
    uint64_t livemap_word_address(zaddress addr) const;
    zoffset offset_from_bit_index(BitMap::idx_t index) const;
    BaseObject* object_from_bit_index(BitMap::idx_t index) const;

    bool is_live_bit_set(zaddress addr) const;
    bool is_strong_bit_set(zaddress addr) const;

    bool is_object_live(zaddress addr) const;
    bool is_object_strongly_live(zaddress addr) const;
    bool is_object_marked_live(zaddress addr) const;
    bool is_object_marked_strong(zaddress addr) const;
    bool is_object_marked(zaddress addr, bool finalizable) const;

    // ZPage::mark_object: the only mark entry. Returns true when this call set
    // the bit(s); inc_live reports the first live claim for the caller's
    // ZMarkCache / inc_live accounting (zMark.cpp:405-425).
    bool mark_object(zaddress addr, bool finalizable, bool& inc_live);
    void prefetch_livemap(zaddress addr) const;
    void prefetch_remset_current(volatile zpointer* p) const;

    void inc_live(uint32_t objects, size_t bytes);
    uint32_t live_objects() const;
    size_t live_bytes() const;

    template <typename Function>
    void object_iterate(Function function);

    // zPage.inline.hpp:371-392: nearest object-start pair (strong or
    // finalizable) at or before a field address; 0 when no bit is found
    // (zaddress_unsafe::null).
    zaddress_unsafe find_base_unsafe(volatile zpointer* p);
    zaddress_unsafe find_base(volatile zpointer* p);

    uintptr_t local_offset(zoffset offset) const
    {
        DCHECK(start() <= offset);
        return offset - start();
    }
    uintptr_t local_offset(zaddress addr) const { return local_offset(ZAddress::offset(addr)); }
    uintptr_t local_offset(zaddress_unsafe addr) const { return local_offset(ZAddress::offset(addr)); }
    zoffset global_offset(uintptr_t l_offset) const { return start() + l_offset; }

    void remember(volatile zpointer* p);
    bool is_remembered(volatile zpointer* p);
    bool was_remembered(volatile zpointer* p);
    void remset_alloc();
    void clear_remset_bit_non_par_current(uintptr_t l_offset);
    void clear_remset_range_non_par_current(uintptr_t l_offset, size_t size);
    void swap_remset_bitmaps();
    ZBitMap::ReverseIterator remset_reverse_iterator_previous();
    ZRememberedSet::Iterator remset_iterator_limited_current(uintptr_t l_offset, size_t size);
    ZRememberedSet::Iterator remset_iterator_limited_previous(uintptr_t l_offset, size_t size);
    template<typename Function>
    void oops_do_remembered(Function function);
    template<typename Function>
    void oops_do_remembered_in_live(Function function);
    template<typename Function>
    void oops_do_current_remembered(Function function);
    bool is_remset_cleared_current() const;
    bool is_remset_cleared_previous() const;
    void verify_remset_cleared_current() const;
    void verify_remset_cleared_previous() const;
    void clear_remset_previous();
    void* remset_current();

    void verify_live(uint32_t live_objects, size_t live_bytes, bool in_place) const;

    // ZPage::reset_livemap (zPage.cpp:115-117).
    void reset_livemap();



    // Reservation boundaries for the compiler heap-slot address-domain ABI.
    // Page and backing maps use global granule offsets, including holes.
    struct ReservedSegment {
        uintptr_t start;
        size_t size;
        uintptr_t End() const { return start + size; }
    };

    static std::vector<ReservedSegment> reservedSegments;

    // Metadata over one unit range at an arbitrary native address (fixtures
    // that build a heap outside the zoffset address domain).
    static void Initialize(size_t pageSize, uintptr_t heapAddress)
    {
        InitializeSegments(heapAddress, { ReservedSegment{ heapAddress, pageSize } });
    }

    // Metadata over the reserved heap address ranges (zoffset domain).
    static void InitializeSegments(uintptr_t metadataEnd, const std::vector<ZVirtualMemory>& ranges);
    static void InitializeSegments(uintptr_t metadataEnd, const std::vector<ReservedSegment>& segments);

    static size_t GranuleIndex(uintptr_t address);

    static bool ContainsReservedRange(uintptr_t start, size_t size);


    static ZPage* InitRegion(size_t granuleIndex, size_t pageSize, ZPageType uclass,
                                  PageAge age = PageAge::old);


    BaseObject* GetFirstObject() const { return from_region_addr(GetRegionStart()); }

    bool IsEmpty() const;

    size_t GetRegionSize() const;
    const ZVirtualMemory& virtual_memory() const { return _virtual; }

    size_t GetAvailableSize() const;

    size_t GetRegionAllocatedSize() const { return GetRegionAllocPtr() - GetRegionStart(); }


    ZGenerationId generation_id() const;


    bool IsYoungRegion() const;

    uint8_t GetYoungAge() const;


    size_t granule_index() const { return GranuleIndex(GetRegionStart()); }

    // Raw region geometry for callers at the object-layout and OS boundaries.
    MAddress GetRegionStart() const;

    MAddress GetRegionEnd() const;

    void SetRegionAllocPtr(MAddress addr)
    {
        _zeroed_tail.store(false, std::memory_order_release);
        _top = to_zoffset_end(addr - ZAddressHeapBase);
    }

    MAddress GetRegionAllocPtr() const;


    bool IsSmallRegion() const;

    bool IsLargeRegion() const;


    // zRelocationSetSelector.cpp / zGeneration.cpp:216-221: a relocatable page
    // marked this cycle with no live bytes.
    bool IsKnownEmpty() const;

    bool IsKnownYoungEmpty() const;

    static uintptr_t heapStartAddress;
    constexpr static uint32_t INVALID_IDX = std::numeric_limits<uint32_t>::max();

    ALWAYS_INLINE static size_t GranuleIndexAt(uintptr_t allocAddr)
    {
        const size_t idx = GranuleIndex(allocAddr);
        CHECK_DETAIL(idx != INVALID_IDX, "address is outside heap reservations: %#zx", allocAddr);
        return idx;
    }

    static MAddress GranuleAddress(size_t idx);


    // Reinitialization consumes an already retired descriptor. The allocator
    // must remove the old page and finish safe retirement before reaching here.
    void InitZPage(size_t pageSize, ZPageType uClass, PageAge age = PageAge::old, bool live = true);

    void InitRegion(size_t pageSize, ZPageType uClass, PageAge age = PageAge::old);

    static constexpr uint32_t NULLPTR_IDX = INVALID_IDX;
};
} // namespace MapleRuntime

#include "Heap/z/zPage.inline.hpp"
#endif // MRT_ZPAGE_H
