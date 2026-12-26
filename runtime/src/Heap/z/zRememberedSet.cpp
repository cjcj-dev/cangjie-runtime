// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#include "Heap/z/zRememberedSet.hpp"
#include "Heap/z/zRememberedSet.inline.hpp"
#include "Heap/z/zPage.hpp"
#include "Heap/z/zPage.inline.hpp"
#include "Common/BaseObject.inline.h"

namespace MapleRuntime {

int ZRememberedSet::_current = 0;

void ZRememberedSet::flip()
{
    std::atomic_thread_fence(std::memory_order_seq_cst);
    _current ^= 1;
}

ZRememberedSet::ZRememberedSet() : _bitmap{ ZMovableBitMap(), ZMovableBitMap() }
{
    _dirty[0].store(false, std::memory_order_relaxed);
    _dirty[1].store(false, std::memory_order_relaxed);
}

bool ZRememberedSet::is_initialized() const
{
    return _bitmap[0].size() > 0;
}

void ZRememberedSet::initialize(size_t page_size)
{
    CHECK(!is_initialized());
    const BitMap::idx_t size_in_bits = to_bit_size(page_size);
    _bitmap[0].initialize(size_in_bits, true);
    _bitmap[1].initialize(size_in_bits, true);
}

bool ZRememberedSet::is_cleared_current() const
{
    return current()->is_empty();
}

bool ZRememberedSet::is_cleared_previous() const
{
    return previous()->is_empty();
}

void ZRememberedSet::clear_previous()
{
    const int prev = _current ^ 1;
    if (!_dirty[prev].load(std::memory_order_acquire)) {
        return;
    }
#if defined(CJCJ_SELFHOST_ZGC_HEAP)
    CJCJ_ZRememberedSetLiveClearRange(_bitmap[prev].raw_map(), _bitmap[prev].size(), 0,
                                      _bitmap[prev].size());
#else
    _bitmap[prev].clear_large();
#endif
    _dirty[prev].store(false, std::memory_order_release);
}

void ZRememberedSet::swap_remset_bitmaps()
{
    CHECK(previous()->is_empty());
    const int cur = _current;
    const int prev = cur ^ 1;
    if (!_dirty[cur].load(std::memory_order_acquire)) {
        _dirty[prev].store(false, std::memory_order_release);
        return;
    }
#if defined(CJCJ_SELFHOST_ZGC_HEAP)
    CJCJ_ZRememberedSetLiveCopyAndClear(_bitmap[cur].raw_map(), _bitmap[prev].raw_map(),
                                        _bitmap[cur].size());
    _dirty[prev].store(true, std::memory_order_release);
    _dirty[cur].store(false, std::memory_order_release);
#else
    bool copied = false;
    _bitmap[cur].iterate([&](BitMap::idx_t index) {
        _bitmap[prev].set_bit(index);
        copied = true;
        return true;
    });
    if (copied) {
        _dirty[prev].store(true, std::memory_order_release);
    }
    _bitmap[cur].clear_large();
    _dirty[cur].store(false, std::memory_order_release);
#endif
}

ZBitMap::ReverseIterator ZRememberedSet::iterator_reverse_previous()
{
    if (!is_dirty_previous()) {
        return ZBitMap::ReverseIterator(previous(), 0, 0);
    }
    return ZBitMap::ReverseIterator(previous());
}

ZRememberedSet::Iterator ZRememberedSet::iterator_limited_current(uintptr_t offset, size_t size)
{
    const size_t index = to_index(offset);
    if (!is_dirty_current()) {
        return Iterator(*current(), index, index);
    }
    return Iterator(*current(), index, index + to_bit_size(size));
}

ZRememberedSet::Iterator ZRememberedSet::iterator_limited_previous(uintptr_t offset, size_t size)
{
    const size_t index = to_index(offset);
    if (!is_dirty_previous()) {
        return Iterator(*previous(), index, index);
    }
    return Iterator(*previous(), index, index + to_bit_size(size));
}

size_t ZRememberedSetContainingIterator::to_index(zaddress_unsafe addr)
{
    return ZRememberedSet::to_index(_page->local_offset(addr));
}

volatile zpointer* ZRememberedSetContainingIterator::to_field(BitMap::idx_t index)
{
    const zoffset offset = _page->global_offset(ZRememberedSet::to_offset(index));
    return reinterpret_cast<volatile zpointer*>(untype(ZOffset::address_unsafe(offset)));
}

ZRememberedSetContainingIterator::ZRememberedSetContainingIterator(ZPage* page)
    : _page(page),
      _remset_iter(page->remset_reverse_iterator_previous()),
      _obj(zaddress_unsafe::null),
      _obj_remset_iter(page->remset_reverse_iterator_previous())
{}

bool ZRememberedSetContainingIterator::next(ZRememberedSetContaining* containing)
{
    BitMap::idx_t index;
    if (!is_null(_obj)) {
        if (_obj_remset_iter.next(&index)) {
            containing->_field_addr = to_field(index);
            containing->_addr = _obj;
            return true;
        }
        _obj = zaddress_unsafe::null;
    }
    if (_remset_iter.next(&index)) {
        containing->_field_addr = to_field(index);
        containing->_addr = _page->find_base(containing->_field_addr);
        if (is_null(containing->_addr)) {
            return false;
        }
        const BitMap::idx_t obj_index = to_index(containing->_addr);
        _remset_iter.reset(obj_index);
        _obj = containing->_addr;
        _obj_remset_iter.reset(obj_index, index);
        return true;
    }
    return false;
}

ZRememberedSetContainingInLiveIterator::ZRememberedSetContainingInLiveIterator(ZPage* page)
    : _iter(page), _addr(zaddress_unsafe::null), _addr_size(0), _count(0), _count_skipped(0), _page(page)
{}

bool ZRememberedSetContainingInLiveIterator::next(ZRememberedSetContaining* containing)
{
    ZRememberedSetContaining local;
    while (_iter.next(&local)) {
        if (local._addr != _addr) {
            _addr = local._addr;
            BaseObject* obj = to_object(safe(_addr));
            _addr_size = obj != nullptr ? obj->GetSize(obj->GetTypeInfo()) : 0;
        }
        const size_t field_offset = untype(to_zaddress_unsafe(local._field_addr)) - untype(_addr);
        if (field_offset < _addr_size) {
            *containing = local;
            _count++;
            return true;
        }
        _count_skipped++;
    }
    return false;
}

void ZRememberedSetContainingInLiveIterator::print_statistics() const {}

} // namespace MapleRuntime
