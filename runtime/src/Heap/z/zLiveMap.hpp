// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#ifndef MRT_Z_LIVEMAP_HPP
#define MRT_Z_LIVEMAP_HPP

#include <atomic>
#include <cstddef>
#include <cstdint>

#include "Base/BitMap.h"
#include "Heap/z/zBitMap.hpp"
#include "Heap/z/zGenerationId.hpp"

namespace MapleRuntime {

// ZGC zLiveMap.hpp:35-101. One object per page: the marking seqnum, the live
// counters, the 64 segment live/claim bits and the lazily initialized bit-pair
// map live together and are reset together (reset(id)).
class ZLiveMap {
    friend class ZLiveMapTest;
#if defined(CJCJ_SELFHOST_ZGC_HEAP)
    friend struct ZLiveMapLayoutProbe;
#endif

private:
    static const uint32_t NumSegments = 64;
    static const uint32_t BitsPerObject = 2;

    const uint32_t _segment_size;
    const int _segment_shift;

    std::atomic<uint32_t> _seqnum;
    std::atomic<uint32_t> _live_objects;
    std::atomic<size_t> _live_bytes;
    BitMap::bm_word_t _segment_live_bits;
    BitMap::bm_word_t _segment_claim_bits;
    ZBitMap _bitmap;

    static uint32_t segment_size(uint32_t object_max_count);
    static int segment_shift(uint32_t segment_size);

    const BitMapView segment_live_bits() const;
    const BitMapView segment_claim_bits() const;

    BitMapView segment_live_bits();
    BitMapView segment_claim_bits();

    BitMap::idx_t segment_start(BitMap::idx_t segment) const;
    BitMap::idx_t segment_end(BitMap::idx_t segment) const;

    bool is_segment_live(BitMap::idx_t segment) const;
    bool set_segment_live(BitMap::idx_t segment);

    BitMap::idx_t first_live_segment() const;
    BitMap::idx_t next_live_segment(BitMap::idx_t segment) const;
    BitMap::idx_t index_to_segment(BitMap::idx_t index) const;

    bool claim_segment(BitMap::idx_t segment);

    void initialize_bitmap();

    void reset(ZGenerationId id);
    void reset_segment(BitMap::idx_t segment);

    template <typename Function>
    void iterate_segment(BitMap::idx_t segment, Function function);

public:

    ZLiveMap(uint32_t object_max_count);
    ZLiveMap(const ZLiveMap& other) = delete;

    void reset();

    bool is_marked(ZGenerationId id) const;

    uint32_t live_objects() const;
    size_t live_bytes() const;

    // Scalar ABI accessors for the pure-Cangjie marking bit operations.
    uint64_t* raw_words() { return reinterpret_cast<uint64_t*>(this); }
    const uint64_t* raw_words() const { return reinterpret_cast<const uint64_t*>(this); }
    uint64_t* raw_bitmap() {
        static_assert(sizeof(BitMap::bm_word_t) == sizeof(uint64_t), "64-bit bitmap word required");
        return reinterpret_cast<uint64_t*>(_bitmap.raw_map());
    }
    const uint64_t* raw_bitmap() const {
        static_assert(sizeof(BitMap::bm_word_t) == sizeof(uint64_t), "64-bit bitmap word required");
        return reinterpret_cast<const uint64_t*>(_bitmap.raw_map());
    }
    size_t raw_bitmap_bits() const { return _bitmap.size(); }
    uint32_t* raw_seqnum() { return reinterpret_cast<uint32_t*>(&_seqnum); }
    const uint32_t* raw_seqnum() const { return reinterpret_cast<const uint32_t*>(&_seqnum); }
    uint64_t* raw_segment_live_bits() { return reinterpret_cast<uint64_t*>(&_segment_live_bits); }
    const uint64_t* raw_segment_live_bits() const { return reinterpret_cast<const uint64_t*>(&_segment_live_bits); }
    uint64_t* raw_segment_claim_bits() { return reinterpret_cast<uint64_t*>(&_segment_claim_bits); }
    uint32_t raw_segment_size() const { return _segment_size; }
    int raw_segment_shift() const { return _segment_shift; }
    uint32_t* raw_live_objects() { return reinterpret_cast<uint32_t*>(&_live_objects); }
    uint64_t* raw_live_bytes() { return reinterpret_cast<uint64_t*>(&_live_bytes); }

    bool get(ZGenerationId id, BitMap::idx_t index) const;
    bool set(ZGenerationId id, BitMap::idx_t index, bool finalizable, bool& inc_live);
    void prefetch_bit(BitMap::idx_t index) const;

    void inc_live(uint32_t objects, size_t bytes);

    template <typename Function>
    void iterate(ZGenerationId id, Function function);

    BitMap::idx_t find_base_bit(BitMap::idx_t index);
    BitMap::idx_t find_base_bit_in_segment(BitMap::idx_t start, BitMap::idx_t index);
};

#if defined(CJCJ_SELFHOST_ZGC_HEAP)
// rt_zgc's z_page.cj reads the live map header through these offsets.
struct ZLiveMapLayoutProbe {
    static_assert(offsetof(ZLiveMap, _segment_size) == 0, "live map segment size must be at 0");
    static_assert(offsetof(ZLiveMap, _segment_shift) == 4, "live map segment shift must be at 4");
    static_assert(offsetof(ZLiveMap, _seqnum) == 8, "live map seqnum must be at 8");
    static_assert(offsetof(ZLiveMap, _segment_live_bits) == 24, "live map segment live bits must be at 24");
    static_assert(offsetof(ZLiveMap, _segment_claim_bits) == 32, "live map segment claim bits must be at 32");
};
#endif

} // namespace MapleRuntime

#endif // MRT_Z_LIVEMAP_HPP
