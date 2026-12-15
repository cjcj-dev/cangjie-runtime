// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#pragma once
#include "Heap/z/zPageTable.hpp"
#include "Heap/z/zGranuleMap.inline.hpp"
#include "Heap/z/zIndexDistributor.inline.hpp"
#include "Heap/z/zPage.inline.hpp"
#include <limits>

namespace MapleRuntime {
// ZGC zPageTable.inline.hpp:43-50: hot page-table lookup stays inline.
inline ZPage* ZPageTable::get(zaddress_unsafe addr) const
{
    if (is_null(addr) || untype(addr) - ZAddressHeapBase >= ZAddressOffsetMax) {
        return nullptr;
    }
    return _map.get(ZAddress::offset(addr));
}

inline ZPage* ZPageTable::get(zaddress addr) const
{
    return get(unsafe(addr));
}

inline ZPage* ZPageTable::get(const volatile zpointer* p) const
{
    return get(to_zaddress_unsafe(p));
}

inline bool ZPageTable::is_in(zaddress_unsafe addr) const
{
    ZPage* const page = get(addr);
    return page != nullptr && page->is_in(ZAddress::offset(addr));
}

inline int ZPageTable::count() const
{
    const size_t size = _map._size;
    assert(size <= static_cast<size_t>(std::numeric_limits<int>::max()));
    return static_cast<int>(size);
}

inline ZPageTableIterator::ZPageTableIterator(const ZPageTable* table)
    : _iter(&table->_map), _prev(nullptr)
{}

inline bool ZPageTableIterator::next(ZPage** page)
{
    for (ZPage* entry; _iter.next(&entry);) {
        if (entry != nullptr && entry != _prev) {
            *page = _prev = entry;
            return true;
        }
    }
    return false;
}

inline ZPageTableParallelIterator::ZPageTableParallelIterator(const ZPageTable* table)
    : _table(table), _index_distributor(table->count())
{}

template<typename Function>
inline void ZPageTableParallelIterator::do_pages(Function function)
{
    _index_distributor.do_indices([&](int index) {
        ZPage* const page = _table->at(static_cast<size_t>(index));
        if (page != nullptr) {
            const size_t start_index = untype(page->start()) >> ZGranuleSizeShift;
            if (static_cast<size_t>(index) == start_index) {
                return function(page);
            }
        }
        return true;
    });
}

} // namespace MapleRuntime
