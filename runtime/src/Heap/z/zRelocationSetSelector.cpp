// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include "Heap/z/zPageAllocator.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <sched.h>
#include <unistd.h>
#include <vector>
#if defined(_WIN64)
#include <processthreadsapi.h>
#endif

#include "Base/CString.h"
#include "Base/LogFile.h"
#include "Base/TimeUtils.h"
#include "Heap/z/zCollectedHeap.hpp"
#include "Heap/z/zGeneration.hpp"
#include "Heap/z/zForwarding.hpp"
#include "Heap/z/zDriver.hpp"
#include "Heap/z/zMark.hpp"
#include "Heap/z/zDirector.hpp"
#include "Heap/z/zUncommitter.hpp"
#include "Heap/z/zStat.hpp"
#include "Heap/z/zRelocationSetSelector.hpp"
#include "Common/BaseObject.h"
#include "Common/ScopedObjectAccess.h"
#include "Heap/z/zHeap.hpp"
#include "Heap/z/zRememberedSet.hpp"
#include "Heap/shared/collectedHeap.hpp"
#include "Heap/z/zForwardingTable.hpp"
#include "Heap/z/zRelocationSetSelector.hpp"
#include "Mutator/Mutator.inline.h"
#include "Mutator/MutatorManager.h"
#include "ObjectModel/RefField.inline.h"
#if defined(CANGJIE_TSAN_SUPPORT)
#include "Sanitizer/SanitizerInterface.h"
#endif
#include "Sync/Sync.h"
#include "Heap/z/zRelocationSetSelector.inline.hpp"
#include "Heap/z/zForwarding.inline.hpp"

#if defined(CJCJ_SELFHOST_ZGC_CYCLE)
// Pure-Cangjie rt_zgc_cycle. No entry returns void: a Cangjie Unit result takes a hidden sret pointer.
extern "C" uint64_t CJCJ_ZCycleSelect(uint64_t context);
#endif

namespace MapleRuntime {

ZRelocationSetSelectorGroupStats::ZRelocationSetSelectorGroupStats() = default;

ZRelocationSetSelectorGroup::ZRelocationSetSelectorGroup(const char* name, ZPageType page_type, size_t max_page_size,
                                                         size_t object_size_limit, double fragmentation_limit)
    : _name(name),
      _page_type(page_type),
      _max_page_size(max_page_size),
      _object_size_limit(object_size_limit),
      _fragmentation_limit(fragmentation_limit),
      _page_fragmentation_limit(static_cast<size_t>(max_page_size * (fragmentation_limit / 100.0))),
      _live_pages(),
      _not_selected_pages(),
      _forwarding_entries(0),
      _stats()
{}

bool ZRelocationSetSelectorGroup::is_disabled()
{
    return _page_type == ZPageType::medium && !ZPageSizeMediumEnabled;
}

bool ZRelocationSetSelectorGroup::is_selectable()
{
    return _page_type != ZPageType::large;
}

#if defined(CJCJ_SELFHOST_ZGC_CYCLE)
namespace {
// Shared with rt_zgc_cycle/src/z_cycle_live.cj.
struct SelectorRow {
    uint64_t page;
    uint64_t live;
    uint64_t entries;
    uint64_t age;
    uint64_t size;
};
struct SelectorContext {
    uint64_t rows;
    uint64_t sorted;
    uint64_t partitions;
    uint64_t npages;
    uint64_t usable;
    uint64_t keep;
    uint64_t forwardingEntries;
    uint64_t relocate[kPageAgeCount];
    uint64_t selected[kPageAgeCount];
};
static_assert(sizeof(SelectorRow) == 40 && offsetof(SelectorRow, live) == 8 && offsetof(SelectorRow, entries) == 16 &&
              offsetof(SelectorRow, age) == 24 && offsetof(SelectorRow, size) == 32);
static_assert(kPageAgeCount == 16 && offsetof(SelectorContext, sorted) == 8 && offsetof(SelectorContext, partitions) == 16 &&
              offsetof(SelectorContext, npages) == 24 && offsetof(SelectorContext, usable) == 32 &&
              offsetof(SelectorContext, keep) == 40 && offsetof(SelectorContext, forwardingEntries) == 48 &&
              offsetof(SelectorContext, relocate) == 56 && offsetof(SelectorContext, selected) == 184 &&
              sizeof(SelectorContext) == 312);
} // namespace

// ZGC zRelocationSetSelector.cpp:77-196: rt_zgc_cycle sorts the pages and chooses the prefix to relocate.
void ZRelocationSetSelectorGroup::select_inner()
{
    static_assert(NumPartitions == 2048);
    const int npages = _live_pages.length();
    std::vector<SelectorRow> rows(static_cast<size_t>(npages) * 2);
    std::vector<uint64_t> partitions(NumPartitions);
    for (int i = 0; i < npages; i++) {
        ZPage* const page = _live_pages.at(i);
        rows[static_cast<size_t>(i)] = { reinterpret_cast<uint64_t>(page), page->live_bytes(),
                                         ZForwarding::nentries(page), untype(page->age()), page->size() };
    }
    SelectorRow* const sorted = rows.data() + npages;
    SelectorContext context{};
    context.rows = reinterpret_cast<uint64_t>(rows.data());
    context.sorted = reinterpret_cast<uint64_t>(sorted);
    context.partitions = reinterpret_cast<uint64_t>(partitions.data());
    context.npages = static_cast<uint64_t>(npages);
    context.usable = _max_page_size > _object_size_limit ? _max_page_size - _object_size_limit : 0;
    context.keep = static_cast<uint64_t>(std::llround((100.0 - _fragmentation_limit) * 1000.0));
    const uint64_t selected = CJCJ_ZCycleSelect(reinterpret_cast<uint64_t>(&context));
    CHECK(selected <= static_cast<uint64_t>(npages));
    for (int i = 0; i < npages; i++) {
        ZPage* const page = reinterpret_cast<ZPage*>(sorted[i].page);
        _live_pages.at_put(i, page);
        if (static_cast<uint64_t>(i) >= selected && page->is_young()) {
            _not_selected_pages.append(page);
        }
    }
    _live_pages.trunc_to(static_cast<int>(selected));
    _forwarding_entries = context.forwardingEntries;
    for (uint32_t i = 0; i < kPageAgeCount; ++i) {
        _stats[i]._relocate = context.relocate[i];
        _stats[i]._npages_selected = context.selected[i];
    }
}
#else
size_t ZRelocationSetSelectorGroup::partition_index(const ZPage* page) const
{
    const size_t partitionSize = page->size() >> NumPartitionsShift;
    const int partitionSizeShift = Log2Exact(partitionSize);
    return page->live_bytes() >> partitionSizeShift;
}

void ZRelocationSetSelectorGroup::semi_sort()
{
    int partitions[NumPartitions] = {};
    ZArrayIterator<ZPage*> iter1(&_live_pages);
    for (ZPage* page; iter1.next(&page);) {
        partitions[partition_index(page)]++;
    }
    int finger = 0;
    for (int i = 0; i < NumPartitions; i++) {
        const int slots = partitions[i];
        partitions[i] = finger;
        finger += slots;
    }
    const int npages = _live_pages.length();
    ZArray<ZPage*> sorted_live_pages(npages, npages, nullptr);
    ZArrayIterator<ZPage*> iter2(&_live_pages);
    for (ZPage* page; iter2.next(&page);) {
        const size_t index = partition_index(page);
        const int dest = partitions[index]++;
        DCHECK(sorted_live_pages.at(dest) == nullptr);
        sorted_live_pages.at_put(dest, page);
    }
    _live_pages.swap(&sorted_live_pages);
}

void ZRelocationSetSelectorGroup::select_inner()
{
    const int npages = _live_pages.length();
    int selected_from = 0;
    int selected_to = 0;
    size_t selected_forwarding_entries = 0;
    size_t from_live_bytes = 0;
    size_t from_forwarding_entries = 0;
    size_t live_bytes_per_age[kPageAgeCount] = {};
    size_t npages_per_age[kPageAgeCount] = {};
    semi_sort();
    const double denom = static_cast<double>(_max_page_size - _object_size_limit);
    for (int from = 1; from <= npages; from++) {
        ZPage* const page = _live_pages.at(from - 1);
        const size_t page_live_bytes = page->live_bytes();
        from_live_bytes += page_live_bytes;
        from_forwarding_entries += ZForwarding::nentries(page);
        live_bytes_per_age[untype(page->age())] += page_live_bytes;
        npages_per_age[untype(page->age())] += 1;
        const int to = denom <= 0.0 ? from : static_cast<int>(std::ceil(static_cast<double>(from_live_bytes) / denom));
        const int diff_from = from - selected_from;
        const int diff_to = to - selected_to;
        const double percentToOfFrom =
            (diff_from != 0) ? (static_cast<double>(diff_to) / static_cast<double>(diff_from) * 100.0) : 0.0;
        const double diff_reclaimable = 100.0 - percentToOfFrom;
        if (diff_reclaimable > _fragmentation_limit) {
            selected_from = from;
            selected_to = to;
            selected_forwarding_entries = from_forwarding_entries;
        }
    }
    size_t rejected_live_bytes_per_age[kPageAgeCount] = {};
    size_t rejected_npages_per_age[kPageAgeCount] = {};
    for (int i = selected_from; i < _live_pages.length(); i++) {
        ZPage* const page = _live_pages.at(i);
        if (page->is_young()) {
            _not_selected_pages.append(page);
        }
        rejected_live_bytes_per_age[untype(page->age())] += page->live_bytes();
        rejected_npages_per_age[untype(page->age())] += 1;
    }
    _live_pages.trunc_to(selected_from);
    _forwarding_entries = selected_forwarding_entries;
    for (uint32_t i = 0; i < kPageAgeCount; ++i) {
        _stats[i]._relocate = live_bytes_per_age[i] - rejected_live_bytes_per_age[i];
        _stats[i]._npages_selected = npages_per_age[i] - rejected_npages_per_age[i];
    }
    (void)selected_to;
}
#endif

void ZRelocationSetSelectorGroup::select()
{
    if (is_disabled()) {
        return;
    }
    if (is_selectable()) {
        select_inner();
    } else {
        const int npages = _live_pages.length();
        for (int from = 1; from <= npages; from++) {
            _not_selected_pages.append(_live_pages.at(from - 1));
        }
    }
}

// Raw-data holders (ZJNICritical::open_selection). A deselected page takes the
// path of the tail that select_inner rejects: young pages are age-flipped or
// promoted in place, old pages are left as they are. Statistics and forwarding
// entries follow, so install() and the tenuring inputs see the final set.
size_t ZRelocationSetSelectorGroup::deselect(const std::vector<ZPage*>& held, bool all)
{
    if (is_disabled() || !is_selectable() || (!all && held.empty())) {
        return 0;
    }
    size_t removed = 0;
    int kept = 0;
    for (int i = 0; i < _live_pages.length(); i++) {
        ZPage* const page = _live_pages.at(i);
        if (all || std::binary_search(held.begin(), held.end(), page)) {
            if (page->is_young()) {
                _not_selected_pages.append(page);
            }
            ZRelocationSetSelectorGroupStats& stats = _stats[untype(page->age())];
            stats._relocate -= page->live_bytes();
            stats._npages_selected -= 1;
            _forwarding_entries -= ZForwarding::nentries(page);
            removed++;
        } else {
            _live_pages.at_put(kept++, page);
        }
    }
    _live_pages.trunc_to(kept);
    return removed;
}

ZRelocationSetSelector::ZRelocationSetSelector(double fragmentation_limit)
    : _small("Small", ZPageType::small, ZPageSizeSmall, ZObjectSizeLimitSmall, fragmentation_limit),
      _medium("Medium", ZPageType::medium, ZPageSizeMediumMax, ZObjectSizeLimitMedium, fragmentation_limit),
      _large("Large", ZPageType::large, 0, 0, fragmentation_limit),
      _empty_pages()
{}

void ZRelocationSetSelector::select()
{
    _large.select();
    _medium.select();
    _small.select();
}

size_t ZRelocationSetSelector::deselect(const std::vector<ZPage*>& held, bool all)
{
    return _medium.deselect(held, all) + _small.deselect(held, all);
}

ZRelocationSetSelectorStats ZRelocationSetSelector::stats() const
{
    ZRelocationSetSelectorStats stats;
    for (PageAge age : kPageAgeRangeAll) {
        const uint32_t i = untype(age);
        stats._small[i] = _small.stats(age);
        stats._medium[i] = _medium.stats(age);
        stats._large[i] = _large.stats(age);
    }
    stats._has_relocatable_pages = total() > 0 ? 1 : 0;
    return stats;
}

} // namespace MapleRuntime
