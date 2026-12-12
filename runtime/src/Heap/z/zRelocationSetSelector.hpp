#include "Heap/z/z_globals.hpp"
// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#ifndef MRT_TENURING_THRESHOLD_H
#define MRT_TENURING_THRESHOLD_H

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include "Heap/z/zPageAge.hpp"
#include "Heap/z/zGlobals.hpp"

namespace MapleRuntime {

// Act on the computed threshold: age < threshold stays young (in-place, no Route to old).
// Copy dest is still old; stay-young is flip-survive (zRelocate.cpp:1346-1352), not per-age to-space.
constexpr bool kPageAgeAdaptiveTenuring = true;

struct TenuringInputs {
    size_t liveByAge[kPageAgeCount]{};
    size_t youngGarbage = 0;
    size_t youngAllocated = 0;
    size_t softMaxCapacity = 0;
    bool promoteAll = false;
};

inline uint32_t ComputeTenuringThreshold(const TenuringInputs& in, uint32_t smallPageLimit = 0,
                                         size_t youngCapacity = 0)
{
    if (in.promoteAll) {
        return 0;
    }

    size_t youngLiveTotal = 0;
    size_t youngLiveLast = 0;
    double lifeExpectancySum = 0.0;
    uint32_t lifeExpectancySamples = 0;
    uint32_t lastPopulatedAge = 0;

    for (PageAge age : kPageAgeRangeAll) {
        const size_t youngLive = in.liveByAge[untype(age)];
        if (youngLive > 0) {
            lastPopulatedAge = untype(age);
            if (youngLiveLast > 0) {
                lifeExpectancySum += static_cast<double>(youngLive) / static_cast<double>(youngLiveLast);
                ++lifeExpectancySamples;
            }
        }
        youngLiveTotal += youngLive;
        youngLiveLast = youngLive;
    }

    if (youngLiveTotal == 0) {
        return 0;
    }

    const double lifeExpectancy =
        lifeExpectancySamples == 0 ? 1.0 : lifeExpectancySum / static_cast<double>(lifeExpectancySamples);
    const double lifeDecayFactor = 1.0 / lifeExpectancy;
    const double residencyReciprocal =
        in.softMaxCapacity == 0 ? 1.0 :
        static_cast<double>(in.softMaxCapacity) / static_cast<double>(youngLiveTotal);
    const double residencyFactor = std::max(residencyReciprocal, 1.0);
    const double allocatedGarbageRatio =
        static_cast<double>(in.youngAllocated) / static_cast<double>(in.youngGarbage + 1);
    const double youngLog = std::max(std::min(allocatedGarbageRatio, 1.0) * 16.0, 2.0);
    const double logResidency = std::log(residencyFactor) / std::log(youngLog);
    const double thresholdRaw = lifeDecayFactor * logResidency;

    const uint32_t upperBound = std::min(lastPopulatedAge + 1u, MaxTenuringThreshold);
    // Only shrinking cohorts can earn another age through reclamation.
    // Flat or growing cohorts use HotSpot ZGC's decay and residency formula
    // (zGeneration.cpp:782-816).
    constexpr double target = ZYoungCompactionLimit / 100.0;
    const double live = static_cast<double>(youngLiveTotal);
    const double garbage = static_cast<double>(in.youngGarbage);
    const bool fitsSoftLimit = live <= (1.0 - target) * static_cast<double>(in.softMaxCapacity);
    // zGeneration.cpp:749-816. Weight adjacent age ratios by their source
    // bytes: sum(age[1..last]) < sum(age[0..last-1]) iff Eden exceeds the
    // oldest cohort. A few long-lived objects in a sparse tail should not
    // promote the entire graph. Leave room for another mark's allocations.
    const bool shrinking = in.liveByAge[0] > in.liveByAge[lastPopulatedAge];
    if (smallPageLimit != 0 && shrinking && fitsSoftLimit &&
        youngLiveTotal <= youngCapacity / 2 && in.youngAllocated <= youngCapacity - youngLiveTotal &&
        garbage >= target * live) {
        return std::min(lastPopulatedAge + 1u, smallPageLimit);
    }
    if (lifeExpectancy < 1.0 && in.youngAllocated <= in.youngGarbage &&
        garbage >= target * (garbage + live) && fitsSoftLimit) {
        return upperBound;
    }
    const uint32_t lowerBound = std::min(1u, upperBound);
    if (thresholdRaw >= static_cast<double>(upperBound)) {
        return upperBound;
    }
    if (thresholdRaw <= static_cast<double>(lowerBound)) {
        return lowerBound;
    }
    return static_cast<uint32_t>(std::llround(thresholdRaw));
}

inline PageAge ComputeToAge(PageAge fromAge, uint32_t tenuringThreshold)
{
    if (fromAge == PageAge::old) {
        return PageAge::old;
    }
    if (untype(fromAge) >= tenuringThreshold) {
        return PageAge::old;
    }
    return to_pageage(untype(fromAge) + 1);
}

inline bool ShouldPromoteAge(uint8_t youngAge, uint32_t tenuringThreshold)
{
    return ComputeToAge(to_pageage(youngAge), tenuringThreshold) == PageAge::old;
}

} // namespace MapleRuntime

#endif

#ifndef MRT_RELOCATION_SET_SELECTOR_H
#define MRT_RELOCATION_SET_SELECTOR_H

#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "Heap/z/zArray.hpp"
#include "Heap/z/zPageFwd.hpp"
#include "Heap/z/zPageAge.hpp"
#include "Heap/z/zPageType.hpp"

namespace MapleRuntime {

class ZPage;

class ZRelocationSetSelectorGroupStats {
    friend class ZRelocationSetSelectorGroup;
private:
    size_t _npages_candidates = 0;
    size_t _total = 0;
    size_t _live = 0;
    size_t _empty = 0;
    size_t _npages_selected = 0;
    size_t _relocate = 0;
public:
    ZRelocationSetSelectorGroupStats();
    size_t npages_candidates() const;
    size_t total() const;
    size_t live() const;
    size_t empty() const;
    size_t npages_selected() const;
    size_t relocate() const;
};

class ZRelocationSetSelectorStats {
    friend class ZRelocationSetSelector;
private:
    ZRelocationSetSelectorGroupStats _small[kPageAgeCount];
    ZRelocationSetSelectorGroupStats _medium[kPageAgeCount];
    ZRelocationSetSelectorGroupStats _large[kPageAgeCount];
    size_t _has_relocatable_pages = 0;
public:
    const ZRelocationSetSelectorGroupStats& small(PageAge age) const;
    const ZRelocationSetSelectorGroupStats& medium(PageAge age) const;
    const ZRelocationSetSelectorGroupStats& large(PageAge age) const;
    bool has_relocatable_pages() const;
};

class ZRelocationSetSelectorGroup {
private:
    static constexpr int NumPartitionsShift = 11;
    static constexpr int NumPartitions = int(1) << NumPartitionsShift;

    [[maybe_unused]] const char* const _name;
    const ZPageType _page_type;
    const size_t _max_page_size;
    const size_t _object_size_limit;
    const double _fragmentation_limit;
    const size_t _page_fragmentation_limit;
    ZArray<ZPage*> _live_pages;
    ZArray<ZPage*> _not_selected_pages;
    size_t _forwarding_entries;
    ZRelocationSetSelectorGroupStats _stats[kPageAgeCount];

    bool is_disabled();
    bool is_selectable();
    size_t partition_index(const ZPage* page) const;
    void semi_sort();
    void select_inner();
    bool pre_filter_page(const ZPage* page, size_t live_bytes) const;

public:
    ZRelocationSetSelectorGroup(const char* name, ZPageType page_type, size_t max_page_size,
                                size_t object_size_limit, double fragmentation_limit);
    void register_live_page(ZPage* page);
    void register_empty_page(ZPage* page);
    void select();
    // Raw-data holders (ZJNICritical): after select(), moves the selected pages in
    // `held` (sorted), or every selected page if `all`, to the not-selected path.
    size_t deselect(const std::vector<ZPage*>& held, bool all);
    const ZArray<ZPage*>* selected_pages() const;
    const ZArray<ZPage*>* not_selected_pages() const;
    size_t forwarding_entries() const;
    const ZRelocationSetSelectorGroupStats& stats(PageAge age) const;
};

class ZRelocationSetSelector {
private:
    ZRelocationSetSelectorGroup _small;
    ZRelocationSetSelectorGroup _medium;
    ZRelocationSetSelectorGroup _large;
    ZArray<ZPage*> _empty_pages;
    size_t total() const;
    size_t empty() const;
    size_t relocate() const;
public:
    explicit ZRelocationSetSelector(double fragmentation_limit);
    void register_live_page(ZPage* page);
    void register_empty_page(ZPage* page);
    bool should_free_empty_pages(int bulk) const;
    const ZArray<ZPage*>* empty_pages() const;
    void clear_empty_pages();
    void select();
    size_t deselect(const std::vector<ZPage*>& held, bool all);
    const ZArray<ZPage*>* selected_small() const;
    const ZArray<ZPage*>* selected_medium() const;
    const ZArray<ZPage*>* not_selected_small() const;
    const ZArray<ZPage*>* not_selected_medium() const;
    const ZArray<ZPage*>* not_selected_large() const;
    size_t forwarding_entries() const;
    ZRelocationSetSelectorStats stats() const;
};

} // namespace MapleRuntime

#endif
