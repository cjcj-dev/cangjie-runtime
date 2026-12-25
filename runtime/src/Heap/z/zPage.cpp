// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include "Heap/z/zPageAllocator.hpp"
#include "Heap/z/zAddress.inline.hpp"
#include "Heap/z/zGeneration.hpp"
#include "Heap/z/zVerify.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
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

namespace MapleRuntime {
// ZGC zPage.cpp:74-80: promotion installation revokes the raw-null promise.
bool ZPage::allows_raw_null() const
{
    return is_young() && !__atomic_load_n(&_relocate_promoted, __ATOMIC_RELAXED);
}

void ZPage::set_is_relocate_promoted()
{
    __atomic_store_n(&_relocate_promoted, true, __ATOMIC_RELAXED);
}

void ZPage::clear_is_relocate_promoted()
{
    __atomic_store_n(&_relocate_promoted, false, __ATOMIC_RELAXED);
}

// Keep the empty allocation page identity in the product DSO. An inline
// function-local object gives callers in another DSO a different sentinel.
ZPage* ZPage::NullRegion()
{
    static ZPage nullRegion;
    return &nullRegion;
}

uintptr_t ZPage::heapStartAddress = 0;
std::vector<ZPage::ReservedSegment> ZPage::reservedSegments;


size_t RegionManager::GetYoungAllocatedSize() const
{
    return used_generation(ZGenerationId::young);
}

static size_t GetPageSize() noexcept
{
    size_t pageSize = 0;
#if defined(_WIN64)
    SYSTEM_INFO systeminfo;
    GetSystemInfo(&systeminfo);
    if (systeminfo.dwPageSize != 0) {
        pageSize = systeminfo.dwPageSize;
    } else {
        // default page size is 4KB if get system page size failed.
        pageSize = 4 * KB;
    }
#elif defined(__APPLE__)
    pageSize = static_cast<size_t>(sysconf(_SC_PAGESIZE));
#else
    pageSize = static_cast<size_t>(getpagesize());
#endif
    return pageSize;
}

// System default page size
const size_t MRT_PAGE_SIZE = GetPageSize();
const size_t AllocatorUtils::ALLOC_PAGE_SIZE = MapleRuntime::MRT_PAGE_SIZE;
// ZGC zPage.cpp:153-163: the page owns both remembered-set checks.
void ZPage::verify_remset_cleared_current() const
{
    if (ZVerifyRemembered) {
        CHECK_DETAIL(is_remset_cleared_current(), "current remset bits should be cleared");
    }
}

void ZPage::verify_remset_cleared_previous() const
{
    if (ZVerifyRemembered) {
        CHECK_DETAIL(is_remset_cleared_previous(), "previous remset bits should be cleared");
    }
}

// ZGC zPage.cpp:196-203: verify the source page's own livemap.
void ZPage::verify_live(uint32_t liveObjects, size_t liveBytes, bool inPlace) const
{
    const ZLiveMap* map = &livemap();
    if (!inPlace) {
        // In-place relocation has changed the page to allocating
        const ZGenerationId id = generation_id();
        MRT_ASSERT(map->is_marked(id), "Should be marked");
        (void)id;
        ZGeneration* generation = ZGeneration::generation(id);
        MRT_ASSERT(generation == nullptr || !generation->is_phase_mark(), "Wrong phase");
        (void)generation;
    }
    CHECK_DETAIL(liveObjects == map->live_objects(), "Invalid number of live objects");
    CHECK_DETAIL(liveBytes == map->live_bytes(), "Invalid number of live bytes");
}

} // namespace MapleRuntime


// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include "Base/ImmortalWrapper.h"
#include "Heap/z/zPage.hpp"
#include "Heap/z/zLiveMap.inline.hpp"
#include "Heap/z/zAddress.inline.hpp"
#include "Heap/z/zGlobals.hpp"

namespace MapleRuntime {
// ZPage::reset_seqnum (zPage.cpp:90-93), after owner selection and before publication.
void ZPage::ResetPageSequence()
{
    _seqnum = generation()->seqnum();
    _seqnum_other = ZGeneration::generation(
        _generation_id == ZGenerationId::young ? ZGenerationId::old : ZGenerationId::young)->seqnum();
}
} // namespace MapleRuntime

namespace MapleRuntime {
static uint8_t AlignmentShiftForPageType(ZPageType type)
{
    switch (type) {
        case ZPageType::medium:
            return static_cast<uint8_t>(ZObjectAlignmentMediumShift);
        case ZPageType::large:
            return static_cast<uint8_t>(ZObjectAlignmentLargeShift);
        case ZPageType::small:
        default:
            return static_cast<uint8_t>(ZObjectAlignmentSmallShift);
    }
}

ZPage::ZPage()
    : _type(ZPageType::small),
      _generation_id(ZGenerationId::old),
      _age(PageAge::old),
      _object_alignment_shift(AlignmentShiftForPageType(ZPageType::small)),
      _seqnum(0),
      _seqnum_other(0),
      _partition_id(0),
      _virtual(),
      _top(zoffset_end::invalid),
       _livemap(object_max_count_for(ZPageType::small, 0)),
       _remembered_set(),
       _relocate_promoted(false)
    {
    }

ZPage::ZPage(ZPageType type, PageAge age, const ZVirtualMemory& vmem)
    : _type(type),
      _generation_id(age != PageAge::old ? ZGenerationId::young : ZGenerationId::old),
      _age(age),
      _object_alignment_shift(AlignmentShiftForPageType(type)),
      _seqnum(0),
      _seqnum_other(0),
      _partition_id(0),
      _virtual(vmem),
      _top(to_zoffset_end(vmem.start())),
       _livemap(object_max_count_for(type, vmem.size())),
       _remembered_set(),
       _relocate_promoted(false)
{
    MRT_ASSERT((type == ZPageType::small && size() == ZPageSizeSmall) ||
               (type == ZPageType::medium && ZPageSizeMediumMin <= size() && size() <= ZPageSizeMediumMax) ||
               (type == ZPageType::large && size() % ZGranuleSize == 0), "Page type/size mismatch");
    reset(age);
    if (age == PageAge::old) {
        remset_alloc();
    }
}

void ZPage::remset_alloc()
{
    CHECK(!_remembered_set.is_initialized());
    CHECK(!IsYoungRegion());
    _remembered_set.initialize(size());
}

const char* ZPage::type_to_string() const
{
    switch (type()) {
        case ZPageType::small:
            return "Small";
        case ZPageType::medium:
            return "Medium";
        case ZPageType::large:
            return "Large";
        default:
            return "Unknown";
    }
}

ZPage* ZPage::reset(PageAge age)
{
    _age = age;
    _generation_id = age == PageAge::old ? ZGenerationId::old : ZGenerationId::young;
    ResetPageSequence();
    return this;
}

ZPage* ZPage::clone_for_promotion() const
{
    CHECK(IsYoungRegion());
    ZPage* page = new ZPage(_type, PageAge::old, _virtual);
    page->_top = _top;
#if defined(__linux__) || defined(hongmeng)
    // In-place promotion replaces the descriptor but keeps the same mapping.
    page->_startup_page_pending.store(_startup_page_pending.load(std::memory_order_relaxed),
                                      std::memory_order_relaxed);
#endif
    return page;
}

// zPage.inline.hpp:481-522: allocation undo.
bool ZPage::undo_alloc_object(uintptr_t addr, size_t size)
{
    MRT_ASSERT(is_allocating(), "Invalid state");
    const zoffset offset = ZAddress::offset(to_zaddress_unsafe(addr));
    const size_t aligned = AlignUp<size_t>(size, object_alignment());
    const zoffset_end newTop = top() - aligned;
    if (newTop != offset) { return false; }
    _zeroed_tail.store(false, std::memory_order_release);
    _top = newTop;
    return true;
}

bool ZPage::undo_alloc_object_atomic(uintptr_t addr, size_t size)
{
    MRT_ASSERT(is_allocating(), "Invalid state");
    const zoffset offset = ZAddress::offset(to_zaddress_unsafe(addr));
    const size_t aligned = AlignUp<size_t>(size, object_alignment());
    zoffset_end oldTop = top();
    for (;;) {
        zoffset_end newTop = oldTop - aligned;
        if (newTop != offset) { return false; }
        _zeroed_tail.store(false, std::memory_order_release);
        if (__atomic_compare_exchange(&_top, &oldTop, &newTop, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            return true;
        }
    }
}


}
