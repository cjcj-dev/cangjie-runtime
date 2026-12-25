// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#include "Common/BaseObject.inline.h"
#include "Heap/z/zBarrier.inline.hpp"
#include "Heap/z/zBarrierSet.hpp"
#include "Heap/z/zMark.hpp"
#include "Heap/z/zGeneration.inline.hpp"
#include "Base/Macros.h"
#include "Base/Panic.h"
#include "Heap/z/zThreadLocalAllocBuffer.hpp"
#include "Heap/z/zStoreBarrierBuffer.hpp"
#include "Heap/z/zPage.hpp"
#include "Heap/z/zCollectedHeap.hpp"
#include "Heap/z/zResurrection.hpp"
#include "Heap/z/zDriver.hpp"
#include "Heap/z/zHeap.hpp"
#include "Mutator/Mutator.h"
#include "ObjectModel/Field.inline.h"
#include "ObjectModel/MArray.h"
#include "ObjectModel/RefField.inline.h"
#if defined(CANGJIE_TSAN_SUPPORT)
#include "Sanitizer/SanitizerInterface.h"
#endif
#include <atomic>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <type_traits>
#include <utility>
#include <vector>

namespace MapleRuntime {

static_assert(!std::is_polymorphic<ZBarrier>::value, "ZBarrier must not regain virtual dispatch");

// ZZBarrier::assert_transition_monotonicity, zBarrier.inline.hpp:40-70.
void AssertBarrierTransitionMonotonicity(zpointer oldPtr, zpointer newPtr)
{
    const uintptr_t oldRaw = raw(oldPtr), newRaw = raw(newPtr);
    CHECK(!ZPointer::is_load_good(to_zpointer(oldRaw)) ||
          ZPointer::is_load_good(to_zpointer(newRaw)));
    CHECK(!ZPointer::is_mark_good(to_zpointer(oldRaw)) ||
          ZPointer::is_mark_good(to_zpointer(newRaw)));
    CHECK(!ZPointer::is_store_good(to_zpointer(oldRaw)) ||
          ZPointer::is_store_good(to_zpointer(newRaw)));
    if (!(!is_null_any(to_zpointer(newRaw)))) {
        return;
    }
    CHECK(!ZPointer::is_marked_young(to_zpointer(oldRaw)) ||
          ZPointer::is_marked_young(to_zpointer(newRaw)));
    CHECK(!ZPointer::is_marked_old(to_zpointer(oldRaw)) ||
          ZPointer::is_marked_old(to_zpointer(newRaw)));
    CHECK(!ZPointer::is_marked_finalizable(to_zpointer(oldRaw)) ||
          ZPointer::is_marked_finalizable(to_zpointer(newRaw)) ||
          ZPointer::is_marked_old(to_zpointer(newRaw)));
}

// Value-type ABI entries carry their GC layout even when the optional holder
// is null. Process the same slots as object-layout copies without guessing a base.
// ZGC zBarrier.cpp:253-278: store slow paths are separate from entry routing.
zaddress ZBarrier::heap_store_slow_path(volatile zpointer* p, zaddress addr, zpointer prev, bool heal)
{
    StoreBarrierBuffer* buffer = StoreBarrierBuffer::buffer_for_store(heal);
    if (buffer != nullptr) {
        buffer->add(p, prev);
    } else {
        mark_and_remember(p, addr);
    }
    return addr;
}

zaddress ZBarrier::no_keep_alive_heap_store_slow_path(volatile zpointer* p, zaddress addr)
{
    remember(p);
    return addr;
}

zaddress ZBarrier::native_store_slow_path(zaddress addr)
{
    if (!is_null(addr)) {
        ZBarrier::Mark<false, false, true, false>(addr);
    }
    return addr;
}

// ZBarrier::mark, zBarrier.inline.hpp:742-751.
template<bool resurrect, bool gcThread, bool follow, bool finalizable>
void ZBarrier::Mark(zaddress addr)
{
    BaseObject* object = to_object(addr);
    if (!Heap::IsHeapAddress(object)) {
        return;
    }
    if (!Heap::page(from_object(object))->IsYoungRegion()) {
        Heap::GetHeap().old().MarkObjectIfActive<resurrect, gcThread, follow, finalizable>(addr);
    } else {
        Heap::GetHeap().young().MarkObjectIfActive<resurrect, gcThread, follow, false>(addr);
    }
}

template void ZBarrier::Mark<false, false, true, false>(zaddress);
template void ZBarrier::Mark<false, false, false, false>(zaddress);
template void ZBarrier::Mark<true, false, true, false>(zaddress);
template void ZBarrier::Mark<false, true, true, false>(zaddress);
template void ZBarrier::Mark<false, true, false, false>(zaddress);

// ZZBarrier::mark_slow_path, zBarrier.cpp:146-156.
zaddress ZBarrier::MarkSlowPath(zaddress address)
{
    if (is_null(address)) {
        return address;
    }
    Mark<false, false, true, false>(address);
    return address;
}

// ZZBarrier::mark_from_young_slow_path, zBarrier.cpp:158-183.
zaddress ZBarrier::MarkFromYoungSlowPath(zaddress address, MarkThreadLocalStacks* stacks, MarkLiveCache* cache)
{
    auto& young = (*ZGeneration::young());
    ASSERT(young.IsPhaseMark());
    if (is_null(address)) return address;
    auto* page = Heap::page(address);
    if (page->IsYoungRegion()) {
        young.Mark().MarkObject<false, true, true, false>(address, page, stacks, cache);
        return address;
    }
    if (young.IsMajorRoots()) {
        auto& old = (*ZGeneration::old());
        ASSERT(old.IsPhaseMark());
        // Reuse the already-resolved old page; keep young worker's live cache
        // strictly scoped to young pages.
        old.Mark().MarkObject<false, true, true, false>(address, page, nullptr, nullptr);
        return address;
    }
    return address;
}

// ZZBarrier::mark_from_old_slow_path, zBarrier.cpp:185-203.
zaddress ZBarrier::MarkFromOldSlowPath(zaddress address, MarkThreadLocalStacks* stacks, MarkLiveCache* cache)
{
    auto& old = (*ZGeneration::old());
    if (is_null(address)) return address;
    auto* page = Heap::page(address);
    if (!page->IsYoungRegion()) {
        ASSERT(old.IsPhaseMark());
        old.Mark().MarkObject<false, true, true, false>(address, page, stacks, cache);
        return address;
    }
    return zaddress::null;
}

// ZZBarrier::mark_finalizable_slow_path, zBarrier.cpp:218-232.
zaddress ZBarrier::MarkFinalizableSlowPath(zaddress address)
{
    auto& old = (*ZGeneration::old());
    auto& young = (*ZGeneration::young());
    ASSERT(old.IsPhaseMark() || young.IsPhaseMark());
    if (is_null(address)) return address;
    if (!Heap::page(address)->IsYoungRegion()) {
        old.MarkObject<false, true, true, true>(address);
        return address;
    }
    young.MarkObjectIfActive<false, true, true, false>(address);
    return address;
}

// ZZBarrier::mark_finalizable_from_old_slow_path, zBarrier.cpp:234-250.
zaddress ZBarrier::MarkFinalizableFromOldSlowPath(zaddress address, MarkThreadLocalStacks* stacks)
{
    auto& old = (*ZGeneration::old());
    CHECK(old.IsPhaseMark() || ZGeneration::young()->IsPhaseMark());
    if (is_null(address)) return address;
    auto* page = Heap::page(address);
    if (!page->IsYoungRegion()) {
        ASSERT(old.IsPhaseMark());
        old.Mark().MarkObject<false, true, true, true>(address, page, stacks);
        return address;
    }
    return zaddress::null;
}

// ZZBarrier::mark_young_slow_path, zBarrier.cpp:206-215.
zaddress ZBarrier::MarkYoungSlowPath(zaddress address)
{
    if (is_null(address)) {
        return address;
    }
    MarkIfYoung(address);
    return address;
}

void ZBarrier::MarkYoungPageSlowPath(zaddress address, ZPage* page, MarkThreadLocalStacks* stacks, MarkLiveCache* cache)
{
    auto& young = (*ZGeneration::young());
    ASSERT(young.IsPhaseMark());
    assert_is_oop(address);
    ASSERT(page->IsYoungRegion());
    young.Mark().MarkObject<false, true, true, false>(address, page, stacks, cache);
}

// ZGC zBarrier.cpp:280-285: keep-alive loads publish resurrecting marks.
zaddress ZBarrier::keep_alive_slow_path(zaddress addr)
{
    if (!is_null(addr)) {
        Mark<true, false, true, false>(addr);
    }
    return addr;
}

// ZGC zBarrier.cpp:61-144: distinct weak/phantom keep-alive and load slow paths.
static void keep_alive_young(zaddress addr)
{
    auto& young = (*ZGeneration::young());
    if (young.IsPhaseMark()) {
        ZBarrier::MarkYoung<true, false, true>(addr);
    }
}

zaddress ZBarrier::blocking_keep_alive_on_weak_slow_path(volatile zpointer* p, zaddress addr)
{
    if (is_null(addr)) {
        return zaddress::null;
    }
    // Cangjie stack objects and headerless records have no heap generation.
    if (!Heap::IsHeapAddress(to_object(addr))) {
        return addr;
    }
    ZPage* page = Heap::page(addr);
    if (!page->IsYoungRegion()) {
        if (!page->is_object_strongly_live(addr)) {
            return zaddress::null;
        }
    } else {
        keep_alive_young(addr);
    }
    return addr;
}

zaddress ZBarrier::blocking_keep_alive_on_phantom_slow_path(volatile zpointer* p, zaddress addr)
{
    if (is_null(addr)) {
        return zaddress::null;
    }
    // Cangjie stack objects and headerless records have no heap generation.
    if (!Heap::IsHeapAddress(to_object(addr))) {
        return addr;
    }
    ZPage* page = Heap::page(addr);
    if (!page->IsYoungRegion()) {
        if (!page->is_object_live(addr)) {
            return zaddress::null;
        }
    } else {
        keep_alive_young(addr);
    }
    return addr;
}

zaddress ZBarrier::blocking_load_barrier_on_weak_slow_path(volatile zpointer* p, zaddress addr)
{
    if (is_null(addr)) {
        return zaddress::null;
    }
    // Cangjie stack objects and headerless records have no heap generation.
    if (!Heap::IsHeapAddress(to_object(addr))) {
        return addr;
    }
    ZPage* page = Heap::page(addr);
    if (!page->IsYoungRegion()) {
        if (!page->is_object_strongly_live(addr)) {
            return zaddress::null;
        }
    } else {
        keep_alive_young(addr);
    }
    return addr;
}

zaddress ZBarrier::blocking_load_barrier_on_phantom_slow_path(volatile zpointer* p, zaddress addr)
{
    if (is_null(addr)) {
        return zaddress::null;
    }
    // Cangjie stack objects and headerless records have no heap generation.
    if (!Heap::IsHeapAddress(to_object(addr))) {
        return addr;
    }
    ZPage* page = Heap::page(addr);
    if (!page->IsYoungRegion()) {
        if (!page->is_object_live(addr)) {
            return zaddress::null;
        }
    } else {
        keep_alive_young(addr);
    }
    return addr;
}

#if defined(MRT_DEBUG) && MRT_DEBUG == 1
// ZGC zBarrier.cpp:291-299. The Cangjie referent follows the type-info word.
void ZBarrier::verify_on_weak(volatile zpointer* referent_addr)
{
    if (referent_addr != nullptr) {
        const uintptr_t base = reinterpret_cast<uintptr_t>(referent_addr) - TYPEINFO_PTR_SIZE;
        const BaseObject* obj = reinterpret_cast<const BaseObject*>(base);
        ASSERT(obj->IsValidObject());
        ASSERT(obj->IsWeakRef());
    }
}
#endif

// Cold relocation/remap fallback for make_load_good / make_load_good_no_relocate
// so callers inline the load-good fast path (ZGC zBarrier.inline.hpp:132-160).
zaddress ZBarrier::make_load_good_slow_path(zpointer ptr)
{
    return relocate_or_remap(ZPointer::uncolor_unsafe(ptr), remap_generation(ptr));
}

zaddress ZBarrier::make_load_good_no_relocate_slow_path(zpointer ptr)
{
    return remap(ZPointer::uncolor_unsafe(ptr), remap_generation(ptr));
}

bool ZBarrier::clean_barrier_on_weak_oop_field(volatile zpointer* p)
{
    DCHECK(ZResurrection::is_blocked());
    const zpointer o = load_atomic(p);
    auto slow_path = [=](zaddress addr) { return blocking_load_barrier_on_weak_slow_path(p, addr); };
    return is_null(barrier(is_mark_good_fast_path, slow_path, ColorMarkGood, p, o, true));
}

bool ZBarrier::clean_barrier_on_final_oop_field(volatile zpointer* p)
{
    DCHECK(ZResurrection::is_blocked());
    const zpointer o = load_atomic(p);
    auto slow_path = [=](zaddress addr) { return blocking_load_barrier_on_phantom_slow_path(p, addr); };
    const zaddress addr = barrier(is_mark_good_fast_path, slow_path, ColorMarkGood, p, o);
    DCHECK(!is_null(addr));
    return is_null(blocking_load_barrier_on_weak_slow_path(p, addr));
}

bool ZBarrier::clean_barrier_on_phantom_oop_field(volatile zpointer* p)
{
    CHECK_DETAIL(ZResurrection::is_blocked(),
                 "phantom clean is only valid when resurrection is blocked");
    const zpointer o = load_atomic(p);
    auto slow_path = [=](zaddress addr) {
        return blocking_load_barrier_on_phantom_slow_path(p, addr);
    };
    return is_null(barrier(is_mark_good_fast_path, slow_path, ColorMarkGood, p, o, true));
}

void ZBarrier::load_barrier_on_oop_array(volatile zpointer* p, size_t length)
{
    for (size_t i = 0; i < length; ++i) {
        (void)load_barrier_on_oop_field(p + i);
    }
}

RefField<> ZBarrier::GetAndTryTagRefField(BaseObject* target)
{
    // ZGC zAddress.inline.hpp:505-508: store_good consumes an uncolored address.
    return RefField<>(ZAddress::store_good_or_null(from_object(target)));
}
} // namespace MapleRuntime
