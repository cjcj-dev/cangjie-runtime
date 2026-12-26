// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#ifndef MRT_BARRIER_INLINE_H
#define MRT_BARRIER_INLINE_H

#include "Heap/z/zBarrier.hpp"
#include "Heap/z/zResurrection.inline.hpp"
#include "Base/Log.h"
#include "Heap/z/zAddress.inline.hpp"
#include "Heap/z/zVerify.hpp"
#include "Heap/z/zCollectedHeap.hpp"
#include "Heap/z/zForwardingTable.hpp"
#include "Heap/z/zForwarding.hpp"
#include "Heap/z/zGenerationId.hpp"
#include "Heap/z/zGeneration.hpp"
#include "Heap/z/zHeap.hpp"
#include "Heap/z/zPage.hpp"
#include "ObjectModel/RefField.inline.h"
#include "securec.h"

namespace MapleRuntime {
#if defined(CJCJ_SELFHOST_ZGC_HEAP)
extern "C" uint64_t CJCJ_ZBarrierLiveIsLoadGoodOrNull(uint64_t, uintptr_t);
extern "C" uint64_t CJCJ_ZBarrierLiveIsMarkGood(uint64_t, uintptr_t);
extern "C" uint64_t CJCJ_ZBarrierLiveIsStoreGood(uint64_t, uintptr_t);
extern "C" uint64_t CJCJ_ZBarrierLiveIsMarkYoungGood(uint64_t, uintptr_t, uintptr_t);
extern "C" uint64_t CJCJ_ZBarrierLiveIsFinalizableGood(uint64_t, uintptr_t, uintptr_t);
extern "C" uint64_t CJCJ_ZBarrierLiveLoadAtomic(const volatile uint64_t*);
#endif
// ZZBarrier::barrier, zBarrier.inline.hpp:319-344. Retain the observed colored
// word until after marking: the color operation needs its old-generation bits.
template<typename SlowPath>
inline zaddress ZBarrier::MarkBarrier(MarkFastPath fast, SlowPath slow, MarkColor color,
                                 RefField<>& field, zpointer observed)
{
    return barrier(fast, slow, color, field.AsZPointer(), observed, false);
}

// ZZBarrier::mark_if_young, zBarrier.inline.hpp:763-767. Native literal roots
// are the Cangjie non-heap case and have no generation owner.
inline void ZBarrier::MarkIfYoung(zaddress address)
{
    BaseObject* object = to_object(address);
    if (Heap::IsHeapAddress(object) &&
        Heap::page(from_object(object))->IsYoungRegion()) {
        MarkYoung<false, true, true>(address);
    }
}

// ZBarrier::mark_young, zBarrier.inline.hpp:753-759.
template<bool resurrect, bool gcThread, bool follow>
inline void ZBarrier::MarkYoung(zaddress address)
{
    auto& young = (*ZGeneration::young());
    ASSERT(young.IsPhaseMark());
    assert_is_oop(address);
    ASSERT(Heap::page(address)->IsYoungRegion());

    young.MarkObject<resurrect, gcThread, follow, false>(address);
}

// ZZBarrier::is_mark_young_good_fast_path, zBarrier.inline.hpp:392-394.
inline bool ZBarrier::IsMarkYoungGoodFastPath(zpointer value)
{
#if defined(CJCJ_SELFHOST_ZGC_HEAP)
    return CJCJ_ZBarrierLiveIsMarkYoungGood(raw(value), ZPointerLoadBadMask,
                                            ZPointerMarkedYoung) != 0;
#else
    return ZPointer::is_load_good(to_zpointer(raw(value))) &&
           ZPointer::is_marked_young(to_zpointer(raw(value)));
#endif
}

inline zpointer ZBarrier::ColorMarkYoungGood(zaddress address, zpointer previous)
{
    return ZAddress::mark_young_good(address, previous);
}

inline void ZBarrier::MarkYoungGoodBarrierOnOopField(NativeSlot& field)
{
    const zpointer observed = field.GetFieldValue(std::memory_order_relaxed);
    MarkBarrier(IsMarkYoungGoodFastPath, &ZBarrier::MarkYoungSlowPath,
                ColorMarkYoungGood, field, observed);
}

// ZBarrier fast/color functions, zBarrier.inline.hpp:379-448.
inline bool ZBarrier::IsMarkGoodFastPath(zpointer value)
{
#if defined(CJCJ_SELFHOST_ZGC_HEAP)
    return CJCJ_ZBarrierLiveIsMarkGood(raw(value), ZPointerMarkBadMask) != 0;
#else
    return ZPointer::is_mark_good(value);
#endif
}

inline bool ZBarrier::IsStoreGoodOrNullAnyFastPath(zpointer value)
{
    return is_null_any(value) || !ZPointer::is_store_bad(value);
}

inline zpointer ZBarrier::ColorMarkGood(zaddress address, zpointer previous)
{
    return ZAddress::mark_good(address, previous);
}

// ZZBarrier::is_finalizable_good_fast_path / color_finalizable_good, :396/:418.
inline bool ZBarrier::IsFinalizableGoodFastPath(zpointer value)
{
#if defined(CJCJ_SELFHOST_ZGC_HEAP)
    return CJCJ_ZBarrierLiveIsFinalizableGood(raw(value), ZPointerLoadBadMask,
                                              ZPointerMarkedOld | ZPointerFinalizable) != 0;
#else
    return ZPointer::is_load_good(value) && ZPointer::is_marked_any_old(value);
#endif
}

inline zpointer ZBarrier::ColorFinalizableGood(zaddress address, zpointer previous)
{
    return ZPointer::is_marked_old(previous) ? ZAddress::mark_old_good(address, previous)
                                           : ZAddress::finalizable_good(address, previous);
}

inline zpointer ZBarrier::ColorStoreGood(zaddress address, zpointer)
{
    return ZAddress::store_good(address);
}

// ZGC zBarrier.inline.hpp:405-407: hot load-barrier recolor stays inline.
inline zpointer ZBarrier::ColorLoadGood(zaddress address, zpointer previous)
{
    return ZAddress::load_good(address, previous);
}

inline zpointer ZBarrier::ColorRemsetGood(zaddress address, zpointer previous)
{
    if (is_null(address) || Heap::page(address)->IsYoungRegion()) {
        return ColorMarkGood(address, previous);
    }
    return ColorMarkYoungGood(address, previous);
}

// ZZBarrier::mark_barrier_on_old_oop_field, zBarrier.inline.hpp:626-660.
// ZBarrier::mark_barrier_on_oop_field, zBarrier.inline.hpp:591-623.
inline void ZBarrier::MarkBarrierOnOopField(RefField<>& field, bool finalizable)
{
    const zpointer observed = field.GetFieldValue(std::memory_order_relaxed);
    if (finalizable) {
        (void)MarkBarrier(IsFinalizableGoodFastPath, &ZBarrier::MarkFinalizableSlowPath,
                          ColorFinalizableGood, field, observed);
    } else {
        (void)MarkBarrier(IsMarkGoodFastPath, &ZBarrier::MarkSlowPath, ColorMarkGood, field, observed);
    }
}

inline void ZBarrier::MarkBarrierOnOldOopField(RefField<>& field, bool finalizable, MarkThreadLocalStacks* stacks,
                                              MarkLiveCache* cache)
{
    const zpointer observed = field.GetFieldValue(std::memory_order_relaxed);
    zaddress result;
    if (finalizable) {
        result = MarkBarrier(IsFinalizableGoodFastPath, [stacks](zaddress addr) { return MarkFinalizableFromOldSlowPath(addr, stacks); },
                             ColorFinalizableGood, field, observed);
    } else {
        result = MarkBarrier(IsMarkGoodFastPath,
                             [stacks, cache](zaddress addr) { return MarkFromOldSlowPath(addr, stacks, cache); },
                             ColorMarkGood, field, observed);
    }
    (void)result;
}

// ZZBarrier::mark_barrier_on_young_oop_field, zBarrier.inline.hpp:662-666.
inline void ZBarrier::MarkBarrierOnYoungOopField(RefField<>& field, MarkThreadLocalStacks* stacks,
                                                 MarkLiveCache* cache)
{
    const zpointer observed = field.GetFieldValue(std::memory_order_relaxed);
    MarkBarrierOnYoungOopFieldPreloaded(field, observed, stacks, cache);
}

inline void ZBarrier::MarkBarrierOnYoungOopFieldPreloaded(RefField<>& field, zpointer observed,
                                                          MarkThreadLocalStacks* stacks, MarkLiveCache* cache)
{
    (void)MarkBarrier(IsStoreGoodOrNullAnyFastPath,
                      [stacks, cache](zaddress addr) { return MarkFromYoungSlowPath(addr, stacks, cache); },
                      ColorStoreGood, field, observed);
}

inline void ZBarrier::MarkBarrierOnYoungOopPairs(zpointer* start, size_t length, MarkThreadLocalStacks* stacks,
                                                 MarkLiveCache* cache)
{
#if defined(MRT_DEBUG) && MRT_DEBUG == 1
    z_verify_safepoints_are_blocked();
#endif
    const uintptr_t bad = ZPointerStoreBadMask;
    zpointer previous = zpointer::null;
    zpointer healed = zpointer::null;
    for (size_t i = 0; i < length; ++i) {
        auto& field = HeapSlotAt(start + 2 * i);
        const zpointer observed = field.GetFieldValue(std::memory_order_relaxed);
        if ((raw(observed) & bad) == 0 || is_null_any(observed)) {
            continue;
        }
        // Repeated references (such as slices of one string) share the mark
        // and remap result for this chunk. This loop never yields across a
        // color flip. Each slot still needs its own conditional heal.
        if (observed != previous) {
            previous = observed;
            healed = ColorStoreGood(MarkFromYoungSlowPath(make_load_good(observed), stacks, cache), observed);
        }
        self_heal(IsStoreGoodOrNullAnyFastPath, field.AsZPointer(), observed, healed, false);
    }
}

// ZZBarrier::remset_barrier_on_oop_field, zBarrier.inline.hpp:681-684.
inline zaddress ZBarrier::RemsetBarrierOnOopField(RefField<>& field)
{
    const zpointer observed = field.GetFieldValue(std::memory_order_relaxed);
    const zaddress result = MarkBarrier(IsMarkYoungGoodFastPath, &ZBarrier::MarkYoungSlowPath,
                                       ColorRemsetGood, field, observed);
    return result;
}

// Single-page-lookup remembered-set barrier for GC workers with local stacks
// and live cache: resolves Heap::page(addr) once for mark, recolor, and
// young-generation classification, and accounts leaf referents in place.
inline bool ZBarrier::RemsetBarrierOnOopField(RefField<>& field, MarkThreadLocalStacks* stacks, MarkLiveCache* cache)
{
#if defined(MRT_DEBUG) && MRT_DEBUG == 1
    z_verify_safepoints_are_blocked();
#endif
    const zpointer observed = field.GetFieldValue(std::memory_order_relaxed);
    if (IsMarkYoungGoodFastPath(observed)) {
        const zaddress addr = ZPointer::uncolor(observed);
        return !is_null(addr) && Heap::IsHeapAddress(to_object(addr)) && Heap::page(addr)->IsYoungRegion();
    }
    const zaddress addr = make_load_good(observed);
    if (is_null(addr)) {
        const zpointer good_ptr = ColorMarkGood(addr, observed);
        assert(!is_null(good_ptr));
        self_heal(IsMarkYoungGoodFastPath, field.AsZPointer(), observed, good_ptr, false);
        return false;
    }
    bool targetIsYoung = false;
    if (LIKELY(Heap::IsHeapAddress(to_object(addr)))) {
        ZPage* const targetPage = Heap::page(addr);
        targetIsYoung = targetPage->IsYoungRegion();
        if (targetIsYoung) {
            MarkYoungPageSlowPath(addr, targetPage, stacks, cache);
        }
    }
    const zpointer good_ptr = targetIsYoung ? ColorMarkGood(addr, observed) : ColorMarkYoungGood(addr, observed);
    assert(!is_null(good_ptr));
    self_heal(IsMarkYoungGoodFastPath, field.AsZPointer(), observed, good_ptr, false);
    return targetIsYoung;
}

inline bool ZBarrier::is_load_good_or_null_fast_path(zpointer ptr)
{
#if defined(CJCJ_SELFHOST_ZGC_HEAP)
    return CJCJ_ZBarrierLiveIsLoadGoodOrNull(raw(ptr), ZPointerLoadBadMask) != 0;
#else
    return ZPointer::is_load_good_or_null(ptr);
#endif
}

inline bool ZBarrier::is_mark_good_fast_path(zpointer ptr)
{
#if defined(CJCJ_SELFHOST_ZGC_HEAP)
    return CJCJ_ZBarrierLiveIsMarkGood(raw(ptr), ZPointerMarkBadMask) != 0;
#else
    return ZPointer::is_mark_good(ptr);
#endif
}

inline bool ZBarrier::is_store_good_fast_path(zpointer ptr)
{
#if defined(CJCJ_SELFHOST_ZGC_HEAP)
    return CJCJ_ZBarrierLiveIsStoreGood(raw(ptr), ZPointerStoreBadMask) != 0;
#else
    return ZPointer::is_store_good(ptr);
#endif
}

inline bool ZBarrier::is_store_good_or_null_fast_path(zpointer ptr)
{
    return ZPointer::is_store_good_or_null(ptr);
}

inline bool ZBarrier::is_store_good_or_null_any_fast_path(zpointer ptr)
{
    return IsStoreGoodOrNullAnyFastPath(ptr);
}

inline bool ZBarrier::is_mark_young_good_fast_path(zpointer ptr)
{
    return IsMarkYoungGoodFastPath(ptr);
}

inline bool ZBarrier::is_finalizable_good_fast_path(zpointer ptr)
{
    return IsFinalizableGoodFastPath(ptr);
}

inline zpointer ZBarrier::load_atomic(volatile zpointer* p)
{
#if defined(CJCJ_SELFHOST_ZGC_HEAP)
    return to_zpointer(CJCJ_ZBarrierLiveLoadAtomic(reinterpret_cast<const volatile uint64_t*>(p)));
#else
    return HeapSlotAt(p).GetFieldValue(std::memory_order_relaxed);
#endif
}

inline zaddress ZBarrier::promote_slow_path(zaddress addr)
{
    return addr;
}

inline void ZBarrier::promote_barrier_on_young_oop_field(volatile zpointer* p)
{
    const zpointer o = load_atomic(p);
    // ZGC zBarrier.inline.hpp:668-678. Promoted fields, including null, are
    // store-good before relocate start. The relocate-start color flip is what
    // makes the next store miss the fast path; a store-bad null is not.
    barrier(is_store_good_fast_path, promote_slow_path, ColorStoreGood, p, o);
}

inline ZGeneration* ZBarrier::remap_generation(zpointer ptr)
{
    // ZGC zBarrier.inline.hpp:110-130. Callers already took the load-bad
    // branch, so decode the stale word without classifying its store bits.
    assert(!ZPointer::is_load_good(ptr));
    if (ZPointer::is_old_load_good(ptr)) {
        return &(*ZGeneration::young());
    }
    if (ZPointer::is_young_load_good(ptr)) {
        return &(*ZGeneration::old());
    }
    if ((raw(ptr) & ZPointerRememberedMask) == ZPointerRememberedMask) {
        return &(*ZGeneration::old());
    }
    const zaddress_unsafe address = ZPointer::uncolor_unsafe(ptr);
    if ((*ZGeneration::young()).forwarding_table().get(address) != nullptr) {
        return &(*ZGeneration::young());
    }
    return &(*ZGeneration::old());
}

inline zaddress ZBarrier::relocate_or_remap(zaddress_unsafe addr, ZGeneration* generation)
{
    return generation->relocate_or_remap_object(addr);
}

inline zaddress ZBarrier::remap(zaddress_unsafe addr, ZGeneration* generation)
{
    return generation->remap_object(addr);
}

// ZGC zBarrier.inline.hpp:695-727: strong, native and no-keep-alive entries.
inline void ZBarrier::store_barrier_on_heap_oop_field(volatile zpointer* p, bool heal)
{
    const zpointer prev = load_atomic(p);
    auto slow_path = [=](zaddress addr) {
        return heap_store_slow_path(p, addr, prev, heal);
    };
    if (heal) {
        barrier(is_store_good_fast_path, slow_path, ColorStoreGood, p, prev, false);
    } else {
        barrier(is_store_good_or_null_fast_path, slow_path, ColorStoreGood, nullptr, prev, false);
    }
}

inline void ZBarrier::store_barrier_on_native_oop_field(volatile zpointer* p, bool heal)
{
    const zpointer prev = load_atomic(p);
    if (heal) {
        barrier(is_store_good_fast_path, native_store_slow_path, ColorStoreGood, p, prev, false);
    } else {
        barrier(is_store_good_or_null_fast_path, native_store_slow_path, ColorStoreGood, nullptr, prev, false);
    }
}

inline void ZBarrier::no_keep_alive_store_barrier_on_heap_oop_field(volatile zpointer* p)
{
    const zpointer prev = load_atomic(p);
    auto slow_path = [=](zaddress addr) {
        return no_keep_alive_heap_store_slow_path(p, addr);
    };
    barrier(is_store_good_fast_path, slow_path, ColorStoreGood, nullptr, prev, false);
}

inline zaddress ZBarrier::make_load_good(zpointer ptr)
{
    if (is_null_any(ptr)) {
        return zaddress::null;
    }
    if (LIKELY(ZPointer::is_load_good_or_null(ptr))) {
        return ZPointer::uncolor(ptr);
    }
    return make_load_good_slow_path(ptr);
}

inline zaddress ZBarrier::make_load_good_no_relocate(zpointer ptr)
{
    if (is_null_any(ptr)) {
        return zaddress::null;
    }
    if (LIKELY(ZPointer::is_load_good_or_null(ptr))) {
        return ZPointer::uncolor(ptr);
    }
    return make_load_good_no_relocate_slow_path(ptr);
}

inline void ZBarrier::assert_transition_monotonicity(zpointer oldPtr, zpointer newPtr)
{
#if defined(MRT_DEBUG) && MRT_DEBUG == 1
    AssertBarrierTransitionMonotonicity(oldPtr, newPtr);
#endif
}

inline void ZBarrier::self_heal(ZBarrierFastPath fast_path, volatile zpointer* p, zpointer ptr, zpointer heal_ptr,
                               bool allow_null)
{
    if (!allow_null && is_null_assert_load_good(heal_ptr) && !is_null_any(ptr)) {
        return;
    }
    assert_is_valid(ptr);
    assert_is_valid(heal_ptr);
    assert(!fast_path(ptr));
    assert(fast_path(heal_ptr));
    assert(ZPointer::is_remapped(heal_ptr));
    auto& field = HeapSlotAt(p);
    for (;;) {
        assert_transition_monotonicity(ptr, heal_ptr);
        zpointer prev = zpointer::null;
        if (field.CompareExchange(ptr, heal_ptr, std::memory_order_relaxed, std::memory_order_relaxed, &prev)) {
            return;
        }
        if (fast_path(prev)) {
            return;
        }
        ptr = prev;
    }
}

template<typename SlowPath>
inline zaddress ZBarrier::barrier(ZBarrierFastPath fast_path, SlowPath slow_path, ZBarrierColor color,
                                  volatile zpointer* p, zpointer o, bool allow_null)
{
#if defined(MRT_DEBUG) && MRT_DEBUG == 1
    z_verify_safepoints_are_blocked();
#endif
    if (fast_path(o)) {
        return ZPointer::uncolor(o);
    }
    const zaddress load_good_addr = make_load_good(o);
    const zaddress good_addr = slow_path(load_good_addr);
    if (p != nullptr) {
        const zpointer good_ptr = color(good_addr, o);
        // zBarrier.inline.hpp:338: a heal word is never a raw null.
        assert(!is_null(good_ptr));
        self_heal(fast_path, p, o, good_ptr, allow_null);
    }
    return good_addr;
}

inline void ZBarrier::remap_young_relocated(volatile zpointer* p, zpointer o)
{
    assert(ZPointer::is_old_load_good(o));
    assert(!ZPointer::is_young_load_good(o));
    const zaddress load_good_addr = make_load_good_no_relocate(o);
    const zpointer good_ptr = ZAddress::load_good(load_good_addr, o);
    // zBarrier.inline.hpp:356: a heal word is never a raw null.
    assert(!is_null(good_ptr));
    self_heal(is_load_good_or_null_fast_path, p, o, good_ptr, false);
}

inline void ZBarrier::remember(volatile zpointer* p)
{
    if (Heap::is_old(p)) {
        ZGeneration::young()->remember(p);
    }
}

inline void ZBarrier::mark_and_remember(volatile zpointer* p, zaddress addr)
{
    if (!is_null(addr)) {
        ZBarrier::Mark<false, false, true, false>(addr);
    }
    remember(p);
}

inline zaddress ZBarrier::load_barrier_on_oop_field(volatile zpointer* p) {
  const zpointer o = load_atomic(p);
  return load_barrier_on_oop_field_preloaded(p, o);
}

inline zaddress ZBarrier::load_barrier_on_oop_field_preloaded(volatile zpointer* p, zpointer o) {
  auto slow_path = [](zaddress addr) -> zaddress {
    return addr;
  };

  return barrier(is_load_good_or_null_fast_path, slow_path, ColorLoadGood, p, o);
}

inline zaddress ZBarrier::keep_alive_load_barrier_on_oop_field_preloaded(volatile zpointer* p, zpointer o) {
  ASSERT(!ZResurrection::is_blocked());
  return barrier(is_mark_good_fast_path, keep_alive_slow_path, ColorMarkGood, p, o);
}

//
// Load barrier on non-strong oop refs
//

inline zaddress ZBarrier::load_barrier_on_weak_oop_field_preloaded(volatile zpointer* p, zpointer o) {
  verify_on_weak(p);

  if (ZResurrection::is_blocked()) {
    return blocking_keep_alive_load_barrier_on_weak_oop_field_preloaded(p, o);
  }

  return keep_alive_load_barrier_on_oop_field_preloaded(p, o);
}

inline zaddress ZBarrier::load_barrier_on_phantom_oop_field_preloaded(volatile zpointer* p, zpointer o) {
  if (ZResurrection::is_blocked()) {
    return blocking_keep_alive_load_barrier_on_phantom_oop_field_preloaded(p, o);
  }

  return keep_alive_load_barrier_on_oop_field_preloaded(p, o);
}

inline zaddress ZBarrier::no_keep_alive_load_barrier_on_weak_oop_field_preloaded(volatile zpointer* p, zpointer o) {
  verify_on_weak(p);

  if (ZResurrection::is_blocked()) {
    return blocking_load_barrier_on_weak_oop_field_preloaded(p, o);
  }

  // Normal load barrier doesn't keep the object alive
  return load_barrier_on_oop_field_preloaded(p, o);
}

inline zaddress ZBarrier::no_keep_alive_load_barrier_on_phantom_oop_field_preloaded(volatile zpointer* p, zpointer o) {
  if (ZResurrection::is_blocked()) {
    return blocking_load_barrier_on_phantom_oop_field_preloaded(p, o);
  }

  // Normal load barrier doesn't keep the object alive
  return load_barrier_on_oop_field_preloaded(p, o);
}

inline zaddress ZBarrier::blocking_keep_alive_load_barrier_on_weak_oop_field_preloaded(volatile zpointer* p, zpointer o) {
  auto slow_path = [=](zaddress addr) -> zaddress {
    return ZBarrier::blocking_keep_alive_on_weak_slow_path(p, addr);
  };
  return barrier(is_mark_good_fast_path, slow_path, ColorMarkGood, p, o);
}

inline zaddress ZBarrier::blocking_keep_alive_load_barrier_on_phantom_oop_field_preloaded(volatile zpointer* p, zpointer o) {
  auto slow_path = [=](zaddress addr) -> zaddress {
    return ZBarrier::blocking_keep_alive_on_phantom_slow_path(p, addr);
  };
  return barrier(is_mark_good_fast_path, slow_path, ColorMarkGood, p, o);
}

inline zaddress ZBarrier::blocking_load_barrier_on_weak_oop_field_preloaded(volatile zpointer* p, zpointer o) {
  auto slow_path = [=](zaddress addr) -> zaddress {
    return ZBarrier::blocking_load_barrier_on_weak_slow_path(p, addr);
  };
  return barrier(is_mark_good_fast_path, slow_path, ColorMarkGood, p, o);
}

inline zaddress ZBarrier::blocking_load_barrier_on_phantom_oop_field_preloaded(volatile zpointer* p, zpointer o) {
  auto slow_path = [=](zaddress addr) -> zaddress {
    return ZBarrier::blocking_load_barrier_on_phantom_slow_path(p, addr);
  };
  return barrier(is_mark_good_fast_path, slow_path, ColorMarkGood, p, o);
}


} // namespace MapleRuntime
#endif // ~MRT_BARRIER_INLINE_H
