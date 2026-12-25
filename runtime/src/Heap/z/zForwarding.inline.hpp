// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.
#pragma once
#include "Heap/z/zForwarding.hpp"
#include "Heap/z/zHash.inline.hpp"

namespace MapleRuntime {

}

namespace MapleRuntime {
inline bool ZForwarding::is_claimed() const
{ return _claimed.load(std::memory_order_acquire); }
}

namespace MapleRuntime {
inline bool ZForwarding::in_place() const
{ return _in_place.load(std::memory_order_acquire); }
}

namespace MapleRuntime {
inline void ZForwarding::set_in_place()
{ _in_place.store(true, std::memory_order_release); }
}

namespace MapleRuntime {

}

namespace MapleRuntime {

}

namespace MapleRuntime {

}

namespace MapleRuntime {

}

namespace MapleRuntime {

}

namespace MapleRuntime {

}

namespace MapleRuntime {
inline size_t ZForwarding::nentries(size_t objectCountUpperBound)
    {
        // zForwarding.inline.hpp:44-50: power-of-two capacity, at most half full.
        // size_t arithmetic also covers counts above the old uint32_t doubling limit.
        const size_t required = objectCountUpperBound == 0 ? 2 : objectCountUpperBound * 2;
        size_t capacity = 2;
        while (capacity < required) {
            capacity <<= 1;
        }
        return capacity;
    }
}

namespace MapleRuntime {

}

namespace MapleRuntime {
inline zoffset ZForwarding::start() const { return _start; }
// ZGC zForwarding.inline.hpp:133-136: hot forwarding-to-page accessor stays inline.
inline ZPage* ZForwarding::page() const
{
    DCHECK(_ref_count.load(std::memory_order_relaxed) != 0);
    return _page;
}
}

namespace MapleRuntime {
inline size_t ZForwarding::size() const { return _size; }
}

namespace MapleRuntime {
inline uintptr_t ZForwarding::index(zoffset from) const
{
    return static_cast<uintptr_t>((from - _start) >> _object_alignment_shift);
}
}

namespace MapleRuntime {
inline ZForwardingEntry* ZForwarding::entries() const { return _entries(this); }
}

namespace MapleRuntime {
inline ForwardingEntry ZForwarding::at(ForwardingCursor* cursor) const
    {
        // zForwarding.inline.hpp:207-211 load-acquire
        ForwardingEntry entry;
        __atomic_load(entries() + *cursor, &entry, __ATOMIC_ACQUIRE);
        return entry;
    }
}

namespace MapleRuntime {
inline ForwardingEntry ZForwarding::first(uintptr_t fromIndex, ForwardingCursor* cursor) const
    {
        const size_t mask = _entries.length() - 1;
        *cursor = static_cast<size_t>(ZHash::uint32_to_uint32(static_cast<uint32_t>(fromIndex))) & mask;
        return at(cursor);
    }
}

namespace MapleRuntime {
inline ForwardingEntry ZForwarding::next(ForwardingCursor* cursor) const
    {
        const size_t mask = _entries.length() - 1;
        *cursor = (*cursor + 1) & mask;
        return at(cursor);
    }
}

namespace MapleRuntime {
inline ForwardingEntry ZForwarding::find_index(uintptr_t fromIndex, ForwardingCursor* cursor) const
    {
        ForwardingEntry entry = first(fromIndex, cursor);
        while (entry.populated()) {
            if (entry.from_index() == fromIndex) {
                return entry;
            }
            entry = next(cursor);
        }
        return entry;
    }
}

namespace MapleRuntime {
inline zaddress ZForwarding::find(zaddress_unsafe from) const
    {
        ForwardingCursor cursor;
        return find(from, &cursor);
    }
}

namespace MapleRuntime {
inline zaddress ZForwarding::find(zaddress from, ForwardingCursor* cursor) const
{
    return find(ZAddress::offset(from), cursor);
}

inline zaddress ZForwarding::find(zaddress_unsafe from, ForwardingCursor* cursor) const
{
    return find(ZAddress::offset(from), cursor);
}

inline zaddress ZForwarding::find(zoffset from, ForwardingCursor* cursor) const
{
    const ForwardingEntry entry = find_index(index(from), cursor);
    return entry.populated() ? ZOffset::address(to_zoffset(entry.to_offset())) : zaddress::null;
}

inline void ZForwarding::prefetch_entry(zaddress_unsafe from, bool for_write) const
{
    const uintptr_t fromIndex = index(ZAddress::offset(from));
    const size_t mask = _entries.length() - 1;
    const size_t slot = static_cast<size_t>(ZHash::uint32_to_uint32(static_cast<uint32_t>(fromIndex))) & mask;
    if (for_write) {
        __builtin_prefetch(entries() + slot, 1, 1);
    } else {
        __builtin_prefetch(entries() + slot, 0, 1);
    }
}

inline void ZForwarding::prefetch_entry(zaddress from, bool for_write) const
{
    prefetch_entry(to_zaddress_unsafe(untype(from)), for_write);
}
}

namespace MapleRuntime {
inline zoffset ZForwarding::insert_index(uintptr_t fromIndex, zoffset toOffset, ForwardingCursor* cursor)
    {
        ForwardingEntry entryToInstall(fromIndex, untype(toOffset));
        std::atomic_thread_fence(std::memory_order_release);
        for (;;) {
            ForwardingEntry expected;
            if (__atomic_compare_exchange(entries() + *cursor, &expected, &entryToInstall,
                    false, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
                return toOffset;
            }
            ForwardingEntry entry = at(cursor);
            while (entry.populated()) {
                if (entry.from_index() == fromIndex) {
                    return to_zoffset(entry.to_offset());
                }
                entry = next(cursor);
            }
        }
    }
}

namespace MapleRuntime {
inline zaddress ZForwarding::insert(zaddress from, zaddress to, ForwardingCursor* cursor)
{
    const zoffset fromOffset = ZAddress::offset(from);
    const zoffset toOffset = ZAddress::offset(to);
    return ZOffset::address(insert_index(index(fromOffset), toOffset, cursor));
}
}

namespace MapleRuntime {
inline void ZForwarding::relocated_remembered_fields_register(volatile zpointer* field)
    {
        const ZPublishState state = _relocated_remembered_fields_state.load(std::memory_order_relaxed);
        if (state == ZPublishState::none) {
            _relocated_remembered_fields_array.push_back(field);
            return;
        }
        CHECK_DETAIL(state == ZPublishState::reject, "Unexpected relocated remembered fields register state");
    }
}

namespace MapleRuntime {
inline bool ZForwarding::relocated_remembered_fields_is_concurrently_scanned() const
    {
        return _relocated_remembered_fields_state.load(std::memory_order_relaxed) == ZPublishState::reject;
    }
}

namespace MapleRuntime {
template<typename Function>
inline
    void ZForwarding::relocated_remembered_fields_apply_to_published(Function function)
    {
        const ZPublishState state = _relocated_remembered_fields_state.load(std::memory_order_acquire);
        if (state == ZPublishState::published) {
            for (volatile zpointer* field : _relocated_remembered_fields_array) {
                function(field);
            }
            _relocated_remembered_fields_array.clear();
        }
        if (_relocated_remembered_fields_publish_young_seqnum == ZGeneration::young()->seqnum()) {
            _relocated_remembered_fields_state.store(ZPublishState::reject, std::memory_order_relaxed);
        } else {
            _relocated_remembered_fields_state.store(ZPublishState::accept, std::memory_order_relaxed);
        }
    }
}

namespace MapleRuntime {
inline ZForwarding::ZForwarding(ZPage* page, zoffset start, size_t regionSize, size_t nentries,
                PageAge from_age, PageAge to_age, size_t object_alignment_shift)
        : _start(start),
          _size(regionSize),
          _object_alignment_shift(object_alignment_shift),
          _entries(nentries),
          _page(page),
          _from_age(from_age),
          _to_age(to_age),
          _claimed(false),
          _in_place(false),
          _in_place_top_at_start(zoffset_end::invalid),
          _in_place_thread(),
          _ref_lock(),
          _ref_count(1),
          _done(false),
          _relocated_remembered_fields_state(ZPublishState::none),
          _relocated_remembered_fields_publish_young_seqnum(0)
    {}
}
