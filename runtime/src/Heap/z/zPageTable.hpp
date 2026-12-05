// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#pragma once
#include <functional>
#include "Heap/z/zAddress.inline.hpp"
#include "Heap/z/zGenerationId.hpp"
#include "Heap/z/zGranuleMap.hpp"
#include "Heap/z/zIndexDistributor.hpp"

namespace MapleRuntime {
class ZPage;
class RegionManager;

class ZPageTable {
    friend class ZPageTableIterator;
    friend class ZGenerationPagesIterator;
    friend class ZGenerationPagesParallelIterator;

    ZGranuleMap<ZPage*> _map;

public:
    ZPageTable();


    int count() const;
    ZPage* get(zaddress_unsafe addr) const;
    ZPage* get(zaddress addr) const { return get(unsafe(addr)); }
    ZPage* get(const volatile zpointer* p) const { return get(to_zaddress_unsafe(p)); }
    bool is_in(zaddress_unsafe addr) const;
    ZPage* at(size_t index) const { return _map.at(index); }

    void insert(ZPage* page);
    void remove(ZPage* page);
    void replace(ZPage* old_page, ZPage* new_page);

    ZGranuleMap<ZPage*>& map() { return _map; }
    const ZGranuleMap<ZPage*>& map() const { return _map; }

    static ZPageTable& heap_table();
};

class ZPageTableIterator {
    ZGranuleMapIterator<ZPage*, false> _iter;
    ZPage* _prev;

public:
    explicit ZPageTableIterator(const ZPageTable* table);
    bool next(ZPage** page);
};

class ZPageTableParallelIterator {
    const ZPageTable* _table;
    ZIndexDistributor _index_distributor;

public:
    explicit ZPageTableParallelIterator(const ZPageTable* table);
    template<typename Function>
    void do_pages(Function function);
};

class ZGenerationPagesIterator {
    ZPageTableIterator _iterator;
    ZGenerationId _generation_id;
    RegionManager* _page_allocator;

public:
    ZGenerationPagesIterator(const ZPageTable* page_table, ZGenerationId id, RegionManager* page_allocator);
    ~ZGenerationPagesIterator();
    bool next(ZPage** page);
    void yield(const std::function<void()>& function);
};

class ZGenerationPagesParallelIterator {
    ZPageTableParallelIterator _iterator;
    ZGenerationId _generation_id;
    RegionManager* _page_allocator;

public:
    ZGenerationPagesParallelIterator(const ZPageTable* page_table, ZGenerationId id, RegionManager* page_allocator);
    ~ZGenerationPagesParallelIterator();
    template<typename Function>
    void do_pages(Function function);
};

} // namespace MapleRuntime

#include "Heap/z/zPageTable.inline.hpp"
