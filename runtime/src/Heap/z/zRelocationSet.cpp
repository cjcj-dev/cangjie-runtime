// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include "Heap/z/zForwardingTable.hpp"
#include "Heap/z/zMark.hpp"
#include "Heap/z/zAddress.hpp"
#include "Heap/z/zForwarding.hpp"
#include "Heap/z/zGeneration.hpp"
#include "Heap/z/zHeap.hpp"
#include "Heap/z/zRelocationSet.hpp"
#include "Heap/z/zRelocate.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <iterator>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <unistd.h>

#include "Concurrency/CJThreadModel/CJThreadModel.h"
#include "Heap/z/zStoreBarrierBuffer.hpp"
#include "Heap/z/zDirector.hpp"
#include "Heap/z/zMarkPartialArray.hpp"
#include "Heap/z/zRelocationSetSelector.hpp"
#include "Heap/z/zRelocationSetSelector.inline.hpp"
#include "Heap/z/zWorkers.hpp"
#include "Heap/z/zTask.hpp"
#include "Heap/z/zForwardingEntry.hpp"
#include "Heap/z/zArray.inline.hpp"
#include "Heap/z/zAddress.inline.hpp"
#include "Mutator/MutatorManager.h"
#include "ObjectModel/MArray.inline.h"
#include "UnwindStack/StackFrameCursor.h"
#include "ObjectModel/RefField.inline.h"
#include "TypeInfoManager.h"
#include "Heap/z/zRelocate.hpp"


namespace MapleRuntime {

ZRelocationSet::ZRelocationSet(ZGeneration* generation)
    : _generation(generation),
      _allocator(),
      _forwardings(nullptr),
      _nforwardings(0)
{
}

ZWorkers* ZRelocationSet::workers() const { return _generation->Workers(); }

class ZRelocationSetInstallTask : public ZTask {
private:
    ZRelocationSet* _relocation_set;
    ZForwardingAllocator* const _allocator;
    ZForwarding** _forwardings;
    const size_t _nforwardings;
    const ZArray<ZPage*>* _small;
    const ZArray<ZPage*>* _medium;
    ZArrayParallelIterator<ZPage*> _small_iter;
    ZArrayParallelIterator<ZPage*> _medium_iter;

    // ZGC zRelocationSet.cpp:72-77.
    void track_if_promoted(ZPage* page, ZForwarding* forwarding, ZArray<ZPage*>& relocate_promoted)
    {
        if (forwarding->is_promotion()) {
            page->set_is_relocate_promoted();
            relocate_promoted.push(page);
        }
    }

    void install(ZForwarding* forwarding, size_t index)
    {
        MRT_ASSERT(index < _nforwardings, "Invalid index");
        _forwardings[index] = forwarding;
    }

public:
    ZRelocationSetInstallTask(ZRelocationSet* relocation_set, const ZRelocationSetSelector* selector)
        : ZTask("ZRelocationSetInstallTask"),
          _relocation_set(relocation_set),
          _allocator(&relocation_set->_allocator),
          _forwardings(nullptr),
          _nforwardings(static_cast<size_t>(selector->selected_small()->length()) +
                        static_cast<size_t>(selector->selected_medium()->length())),
          _small(selector->selected_small()),
          _medium(selector->selected_medium()),
          _small_iter(selector->selected_small()),
          _medium_iter(selector->selected_medium())
    {
        const size_t relocation_set_size = _nforwardings * sizeof(ZForwarding*);
        const size_t forwardings_size = _nforwardings * sizeof(ZForwarding);
        const size_t forwarding_entries_size = selector->forwarding_entries() * sizeof(ZForwardingEntry);
        _allocator->reset(relocation_set_size + forwardings_size + forwarding_entries_size);
        _forwardings = new (_allocator->alloc(relocation_set_size)) ZForwarding*[_nforwardings];
    }

    ~ZRelocationSetInstallTask() { CHECK(_allocator->is_full()); }

    virtual void work()
    {
        ZArray<ZPage*> relocate_promoted;
        for (size_t page_index; _small_iter.next_index(&page_index);) {
            ZPage* page = _small->at(static_cast<int>(page_index));
            ZForwarding* const forwarding = ZForwarding::alloc(_allocator, page, ZRelocate::compute_to_age(page->age()));
            install(forwarding, static_cast<size_t>(_medium->length()) + page_index);
            track_if_promoted(page, forwarding, relocate_promoted);
        }
        for (size_t page_index; _medium_iter.next_index(&page_index);) {
            ZPage* page = _medium->at(static_cast<int>(page_index));
            ZForwarding* const forwarding = ZForwarding::alloc(_allocator, page, ZRelocate::compute_to_age(page->age()));
            install(forwarding, page_index);
            track_if_promoted(page, forwarding, relocate_promoted);
        }
        _relocation_set->register_relocate_promoted(relocate_promoted);
    }

    ZForwarding** forwardings() const { return _forwardings; }
    size_t nforwardings() const { return _nforwardings; }
};

void ZRelocationSet::install(const ZRelocationSetSelector* selector)
{
    ZRelocationSetInstallTask task(this, selector);
    workers()->run(&task);
    _forwardings = task.forwardings();
    _nforwardings = task.nforwardings();
    // zRelocationSet.cpp:179: forwarding-allocator usage after install.
    _generation->StatRelocation()->AtInstallRelocationSet(_allocator.size());
}

static void destroy_and_clear(RegionManager* page_allocator, ZArray<ZPage*>* array)
{
    for (int i = 0; i < array->length(); ++i) {
        // zRelocationSet.cpp:182-189: every registered page is destroyed, no
        // skip arm; a page still mapped here means registration was wrong.
        ZPage* const page = array->at(i);
        page_allocator->safe_destroy_page(page);
    }
    array->clear();
}

void ZRelocationSet::reset(RegionManager* page_allocator)
{
    ZRelocationSetIterator iter(this);
    for (ZForwarding* forwarding; iter.next(&forwarding);) {
        forwarding->~ZForwarding();
    }
    _nforwardings = 0;
    if (_allocator.release_if_large()) {
        _forwardings = nullptr;
    }
    destroy_and_clear(page_allocator, &_in_place_relocate_promoted_pages);
    destroy_and_clear(page_allocator, &_flip_promoted_pages);
    _relocate_promoted_pages.clear();
}

size_t ZRelocationSet::remove_pages(const std::vector<ZPage*>& pages, bool all, ZForwardingTable* table,
                                    ZArray<ZPage*>* removed)
{
    size_t kept = 0;
    size_t dropped = 0;
    for (size_t i = 0; i < _nforwardings; ++i) {
        ZForwarding* const forwarding = _forwardings[i];
        ZPage* const page = forwarding->page();
        if (all || std::binary_search(pages.begin(), pages.end(), page)) {
            if (forwarding->is_promotion()) {
                // The promotion barrier already processed this young page
                // through the list built by track_if_promoted. Removing its
                // forwarding cancels relocation promotion without undoing
                // that field processing. Clear the allocation-exit guard
                // along with the list entry; the page remains young.
                CHECK(_generation->is_young());
                std::lock_guard<std::mutex> locker(_promotion_lock);
                _relocate_promoted_pages.remove(page);
                page->clear_is_relocate_promoted();
            }
            table->remove(forwarding);
            forwarding->~ZForwarding();
            removed->push(page);
            ++dropped;
        } else {
            _forwardings[kept++] = forwarding;
        }
    }
    _nforwardings = kept;
    return dropped;
}

void ZRelocationSet::register_flip_promoted(const ZArray<ZPage*>& pages)
{
    std::lock_guard<std::mutex> locker(_promotion_lock);
    for (int i = 0; i < pages.length(); ++i) {
        // zRelocationSet.cpp:208: no duplicates allowed.
        CHECK(!_flip_promoted_pages.contains(pages.at(i)));
        _flip_promoted_pages.push(pages.at(i));
    }
}

void ZRelocationSet::register_relocate_promoted(const ZArray<ZPage*>& pages)
{
    if (pages.is_empty()) {
        return;
    }
    std::lock_guard<std::mutex> locker(_promotion_lock);
    for (int i = 0; i < pages.length(); ++i) {
        CHECK(!_relocate_promoted_pages.contains(pages.at(i)));
        _relocate_promoted_pages.push(pages.at(i));
    }
}

void ZRelocationSet::register_in_place_relocate_promoted(ZPage* page)
{
    std::lock_guard<std::mutex> locker(_promotion_lock);
    CHECK(!_in_place_relocate_promoted_pages.contains(page));
    _in_place_relocate_promoted_pages.push(page);
}

void ZGeneration::reset_relocation_set()
{
    ZRelocationSetIterator iter(&_relocation_set);
    for (ZForwarding* forwarding; iter.next(&forwarding);) {
        _forwarding_table.remove(forwarding);
    }
    _relocation_set.reset(&Heap::GetHeap().page_allocator());
}

} // namespace MapleRuntime
