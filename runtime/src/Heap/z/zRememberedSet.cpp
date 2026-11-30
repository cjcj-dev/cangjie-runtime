// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#include "Heap/z/zRememberedSet.hpp"
#include "Heap/z/zRememberedSet.inline.hpp"
#include "Heap/z/zPage.hpp"
#include "Heap/z/zPage.inline.hpp"
#include "Common/BaseObject.h"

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
    _bitmap[prev].clear_large();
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

size_t ZRememberedSetContainingIterator::to_index(MAddress addr)
{
    return ZRememberedSet::to_index(_page->local_offset(addr));
}

MAddress ZRememberedSetContainingIterator::to_addr(BitMap::idx_t index)
{
    return _page->global_offset(ZRememberedSet::to_offset(index));
}

ZRememberedSetContainingIterator::ZRememberedSetContainingIterator(ZPage* page)
    : _page(page),
      _remset_iter(page->remset_reverse_iterator_previous()),
      _obj(0),
      _obj_remset_iter(page->remset_reverse_iterator_previous())
{}

bool ZRememberedSetContainingIterator::next(ZRememberedSetContaining* containing)
{
    BitMap::idx_t index;
    if (_obj != 0) {
        if (_obj_remset_iter.next(&index)) {
            containing->_field_addr = to_addr(index);
            containing->_addr = _obj;
            return true;
        }
        _obj = 0;
    }
    if (_remset_iter.next(&index)) {
        containing->_field_addr = to_addr(index);
        containing->_addr = _page->find_base(containing->_field_addr);
        if (containing->_addr == 0) {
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
    : _iter(page), _addr(0), _addr_size(0), _count(0), _count_skipped(0), _page(page)
{}

bool ZRememberedSetContainingInLiveIterator::next(ZRememberedSetContaining* containing)
{
    ZRememberedSetContaining local;
    while (_iter.next(&local)) {
        if (local._addr != _addr) {
            _addr = local._addr;
            BaseObject* obj = reinterpret_cast<BaseObject*>(_addr);
            _addr_size = obj != nullptr ? obj->GetSize() : 0;
        }
        const size_t field_offset = local._field_addr - _addr;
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
