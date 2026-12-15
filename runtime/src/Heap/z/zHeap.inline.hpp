// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#pragma once

#include "Heap/z/zHeap.hpp"
#include "Heap/z/zPage.inline.hpp"
#include "Heap/z/zPageTable.inline.hpp"

namespace MapleRuntime {

// ZGC zHeap.inline.hpp:39-66: hot heap/page/generation lookups stay inline.
inline Heap& Heap::GetHeap()
{
    return *_heap;
}

inline ZRemembered& Heap::remembered()
{
    return *ZGeneration::young()->remembered();
}

inline ZPageTable& Heap::page_table()
{
    return GetHeap()._page_table;
}

inline RegionManager& Heap::page_allocator()
{
    return _page_allocator;
}

inline const RegionManager& Heap::page_allocator() const
{
    return _page_allocator;
}

inline ZPage* Heap::page(zaddress_unsafe addr)
{
    return page_table().get(addr);
}

inline bool Heap::is_in(zaddress_unsafe addr)
{
    return page_table().is_in(addr);
}

inline bool Heap::is_young(zaddress addr)
{
    return page(addr)->IsYoungRegion();
}

inline bool Heap::is_old(zaddress addr)
{
    return !is_young(addr);
}

inline bool Heap::is_old(const volatile zpointer* p)
{
    return !page(p)->IsYoungRegion();
}

} // namespace MapleRuntime
