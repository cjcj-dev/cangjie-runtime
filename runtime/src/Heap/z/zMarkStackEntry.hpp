// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#ifndef MRT_Z_MARK_STACK_ENTRY_HPP
#define MRT_Z_MARK_STACK_ENTRY_HPP

#include <cstddef>
#include <cstdint>

#include "Heap/z/zBitField.hpp"

namespace MapleRuntime {

#if defined(CJCJ_SELFHOST_ZGC_HEAP)
extern "C" uint64_t CJCJ_ZMarkStackEntryObjectRaw(uint64_t, bool, bool, bool, bool);
extern "C" uint64_t CJCJ_ZMarkStackEntryPartialRaw(uint64_t, uint64_t, bool, uint8_t);
#endif

//
// ZGC zMarkStackEntry.hpp:30-140.
//
// Mark stack entry layout
// -----------------------
//
//  Object entry
//  ------------
//
//   6
//   3                                                                5 4 3 2 1 0
//  +------------------------------------------------------------------+-+-+-+-+-+
//  |11111111 11111111 11111111 11111111 11111111 11111111 11111111 111|1|1|1|1|1|
//  +------------------------------------------------------------------+-+-+-+-+-+
//  |                                                                  | | | | |
//  |                                            4-4 Mark Flag (1-bit) * | | | |
//  |                                                                    | | | |
//  |                                    3-3 Increment Live Flag (1-bit) * | | |
//  |                                                                      | | |
//  |                                              2-2 Follow Flag (1-bit) * | |
//  |                                                                        | |
//  |                                         1-1 Partial Array Flag (1-bit) * |
//  |                                                                          |
//  |                                                   0-0 Final Flag (1-bit) *
//  |
//  * 63-5 Object Address (59-bits)
//
//
//  Partial array entry
//  -------------------
//
//   6                                 3  3
//   3                                 2  1                               2 1 0
//  +------------------------------------+---------------------------------+-+-+
//  |11111111 11111111 11111111 11111111 |11111111 11111111 11111111 111111|1|1|
//  +------------------------------------+---------------------------------+-+-+
//  |                                    |                                 | |
//  |                                    |  1-1 Partial Array Flag (1-bit) * |
//  |                                    |                                   |
//  |                                    |            0-0 Final Flag (1-bit) *
//  |                                    |
//  |                                    * 31-30 Partial Array Layout / 29-2 Length
//  |
//  * 63-32 Partial Array Address Offset (32-bits)
//
// The object address field carries ZAddress::offset(addr) (zMark.inline.hpp:82)
// and is decoded with ZOffset::address (zMark.cpp:403).

class MarkStackEntry {
private:
    typedef ZBitField<uint64_t, bool,      0,  1>  field_finalizable;
    typedef ZBitField<uint64_t, bool,      1,  1>  field_partial_array;
    typedef ZBitField<uint64_t, bool,      2,  1>  field_follow;
    typedef ZBitField<uint64_t, bool,      3,  1>  field_inc_live;
    typedef ZBitField<uint64_t, bool,      4,  1>  field_mark;
    typedef ZBitField<uint64_t, uintptr_t, 5,  59> field_object_address;
    typedef ZBitField<uint64_t, size_t,    2,  28> field_partial_array_length;
    typedef ZBitField<uint64_t, uint8_t,   30, 2>  field_partial_array_layout;
    typedef ZBitField<uint64_t, size_t,    32, 32> field_partial_array_offset;

    uint64_t _entry;

public:
    enum class ArrayLayout : uint8_t { Contiguous, PairFirstWord, PairSecondWord };
    static constexpr size_t MaxPartialArrayLength = (size_t(1) << 28) - 1;

    MarkStackEntry()
    {
        // This constructor is intentionally left empty and does not initialize
        // _entry to allow it to be optimized out when instantiating the mark
        // stack, which has a long array of MarkStackEntry elements, but doesn't
        // care what _entry is initialized to.
    }

    MarkStackEntry(uintptr_t object_address, bool mark, bool inc_live, bool follow, bool finalizable)
#if defined(CJCJ_SELFHOST_ZGC_HEAP)
        : _entry(CJCJ_ZMarkStackEntryObjectRaw(object_address, mark, inc_live, follow, finalizable)) {}
#else
        : _entry(field_object_address::encode(object_address) |
                 field_mark::encode(mark) |
                 field_inc_live::encode(inc_live) |
                 field_follow::encode(follow) |
                 field_partial_array::encode(false) |
                 field_finalizable::encode(finalizable)) {}
#endif

    MarkStackEntry(size_t partial_array_offset, size_t partial_array_length, bool finalizable,
                   ArrayLayout layout = ArrayLayout::Contiguous)
#if defined(CJCJ_SELFHOST_ZGC_HEAP)
        : _entry(CJCJ_ZMarkStackEntryPartialRaw(partial_array_offset, partial_array_length, finalizable,
                                                static_cast<uint8_t>(layout))) {}
#else
        : _entry(field_partial_array_offset::encode(partial_array_offset) |
                 field_partial_array_length::encode(partial_array_length) |
                 field_partial_array_layout::encode(static_cast<uint8_t>(layout)) |
                 field_partial_array::encode(true) |
                 field_finalizable::encode(finalizable)) {}
#endif

    bool finalizable() const
    {
        return field_finalizable::decode(_entry);
    }

    bool partial_array() const
    {
        return field_partial_array::decode(_entry);
    }

    size_t partial_array_offset() const
    {
        return field_partial_array_offset::decode(_entry);
    }

    size_t partial_array_length() const
    {
        return field_partial_array_length::decode(_entry);
    }

    ArrayLayout partial_array_layout() const
    {
        return static_cast<ArrayLayout>(field_partial_array_layout::decode(_entry));
    }

    bool follow() const
    {
        return field_follow::decode(_entry);
    }

    bool inc_live() const
    {
        return field_inc_live::decode(_entry);
    }

    bool mark() const
    {
        return field_mark::decode(_entry);
    }

    uintptr_t object_address() const
    {
        return field_object_address::decode(_entry);
    }

    uint64_t raw() const { return _entry; }
    static MarkStackEntry FromRaw(uint64_t raw)
    {
        MarkStackEntry entry;
        entry._entry = raw;
        return entry;
    }
};

static_assert(sizeof(MarkStackEntry) == sizeof(uint64_t), "mark stack entry must stay one word");

} // namespace MapleRuntime

#endif // MRT_Z_MARK_STACK_ENTRY_HPP
