#ifndef MRT_Z_BARRIER_SET_INLINE_HPP
#define MRT_Z_BARRIER_SET_INLINE_HPP

#include "Heap/z/zBarrier.inline.hpp"
#include "Heap/z/zBarrierSet.hpp"
#include "Heap/z/zArrayCopy.inline.hpp"
#include "Heap/z/accessBarrierSupport.inline.hpp"
#include "ObjectModel/MArray.h"
#include <algorithm>
#include <functional>

namespace MapleRuntime {

template<DecoratorSet decorators>
inline bool is_store_barrier_no_keep_alive()
{
    if constexpr (decorators & ON_STRONG_OOP_REF) { return (decorators & AS_NO_KEEPALIVE) != 0; }
    return true;
}

template<DecoratorSet decorators>
inline bool is_store_barrier_no_keep_alive(BaseObject* base, ptrdiff_t offset)
{
    if constexpr ((decorators & ON_UNKNOWN_OOP_REF) == 0) { return is_store_barrier_no_keep_alive<decorators>(); }
    const DecoratorSet strength = AccessBarrierSupport::resolve_possibly_unknown_oop_ref_strength<decorators>(base, offset);
    return (strength & ON_STRONG_OOP_REF) == 0 || (decorators & AS_NO_KEEPALIVE) != 0;
}

template<DecoratorSet decorators, typename BarrierSetT>
template<DecoratorSet expected>
inline void ZBarrierSet::AccessBarrier<decorators, BarrierSetT>::verify_decorators_present()
{
    static_assert((decorators & expected) != 0, "required access decorator absent");
}

template<DecoratorSet decorators, typename BarrierSetT>
template<DecoratorSet expected>
inline void ZBarrierSet::AccessBarrier<decorators, BarrierSetT>::verify_decorators_absent()
{
    static_assert((decorators & expected) == 0, "unsupported access decorator present");
}

template<DecoratorSet decorators, typename BarrierSetT>
inline volatile zpointer* ZBarrierSet::AccessBarrier<decorators, BarrierSetT>::field_addr(BaseObject* base, ptrdiff_t offset)
{
    return reinterpret_cast<volatile zpointer*>(reinterpret_cast<uintptr_t>(base) + offset);
}

template<DecoratorSet decorators, typename BarrierSetT>
inline zaddress ZBarrierSet::AccessBarrier<decorators, BarrierSetT>::load_barrier(volatile zpointer* p, zpointer observed)
{
    verify_decorators_absent<ON_UNKNOWN_OOP_REF>();
    if constexpr (decorators & AS_NO_KEEPALIVE) {
        if constexpr (decorators & ON_STRONG_OOP_REF) {
            return ZBarrier::load_barrier_on_oop_field_preloaded(p, observed);
        } else if constexpr (decorators & ON_WEAK_OOP_REF) {
            return ZBarrier::no_keep_alive_load_barrier_on_weak_oop_field_preloaded(p, observed);
        } else {
            verify_decorators_present<ON_PHANTOM_OOP_REF>();
            return ZBarrier::no_keep_alive_load_barrier_on_phantom_oop_field_preloaded(p, observed);
        }
    } else {
        if constexpr (decorators & ON_STRONG_OOP_REF) {
            return ZBarrier::load_barrier_on_oop_field_preloaded(p, observed);
        } else if constexpr (decorators & ON_WEAK_OOP_REF) {
            return ZBarrier::load_barrier_on_weak_oop_field_preloaded(p, observed);
        } else {
            verify_decorators_present<ON_PHANTOM_OOP_REF>();
            return ZBarrier::load_barrier_on_phantom_oop_field_preloaded(p, observed);
        }
    }
}

template<DecoratorSet decorators, typename BarrierSetT>
inline zaddress ZBarrierSet::AccessBarrier<decorators, BarrierSetT>::load_barrier_on_unknown_oop_ref(BaseObject* base, ptrdiff_t offset, volatile zpointer* p, zpointer observed)
{
    verify_decorators_present<ON_UNKNOWN_OOP_REF>();
    const DecoratorSet strength = AccessBarrierSupport::resolve_possibly_unknown_oop_ref_strength<decorators>(base, offset);
    if constexpr (decorators & AS_NO_KEEPALIVE) {
        if (strength & ON_STRONG_OOP_REF) {
            return ZBarrier::load_barrier_on_oop_field_preloaded(p, observed);
        } else if (strength & ON_WEAK_OOP_REF) {
            return ZBarrier::no_keep_alive_load_barrier_on_weak_oop_field_preloaded(p, observed);
        } else {
            CHECK(strength & ON_PHANTOM_OOP_REF);
            return ZBarrier::no_keep_alive_load_barrier_on_phantom_oop_field_preloaded(p, observed);
        }
    } else {
        if (strength & ON_STRONG_OOP_REF) {
            return ZBarrier::load_barrier_on_oop_field_preloaded(p, observed);
        } else if (strength & ON_WEAK_OOP_REF) {
            return ZBarrier::load_barrier_on_weak_oop_field_preloaded(p, observed);
        } else {
            CHECK(strength & ON_PHANTOM_OOP_REF);
            return ZBarrier::load_barrier_on_phantom_oop_field_preloaded(p, observed);
        }
    }
}

template<DecoratorSet decorators, typename BarrierSetT>
inline void ZBarrierSet::AccessBarrier<decorators, BarrierSetT>::store_barrier_heap_with_healing(volatile zpointer* p)
{
    if constexpr ((decorators & IS_DEST_UNINITIALIZED) == 0) {
        ZBarrier::store_barrier_on_heap_oop_field(p, true);
    } else {
        static_assert((decorators & IS_DEST_UNINITIALIZED) == 0, "healing requires initialized storage");
    }
}

template<DecoratorSet decorators, typename BarrierSetT>
inline void ZBarrierSet::AccessBarrier<decorators, BarrierSetT>::store_barrier_heap_without_healing(volatile zpointer* p)
{
    if constexpr ((decorators & IS_DEST_UNINITIALIZED) == 0) {
        ZBarrier::store_barrier_on_heap_oop_field(p, false);
    }
}

template<DecoratorSet decorators, typename BarrierSetT>
inline void ZBarrierSet::AccessBarrier<decorators, BarrierSetT>::store_barrier_native_with_healing(volatile zpointer* p)
{
    if constexpr ((decorators & IS_DEST_UNINITIALIZED) == 0) {
        ZBarrier::store_barrier_on_native_oop_field(p, true);
    } else {
        static_assert((decorators & IS_DEST_UNINITIALIZED) == 0, "healing requires initialized storage");
    }
}

template<DecoratorSet decorators, typename BarrierSetT>
inline void ZBarrierSet::AccessBarrier<decorators, BarrierSetT>::store_barrier_native_without_healing(volatile zpointer* p)
{
    if constexpr ((decorators & IS_DEST_UNINITIALIZED) == 0) {
        ZBarrier::store_barrier_on_native_oop_field(p, false);
    }
}

template<DecoratorSet decorators, typename BarrierSetT>
inline void ZBarrierSet::AccessBarrier<decorators, BarrierSetT>::no_keep_alive_store_barrier_heap(volatile zpointer* p)
{
    if constexpr ((decorators & IS_DEST_UNINITIALIZED) == 0) {
        ZBarrier::no_keep_alive_store_barrier_on_heap_oop_field(p);
    }
}

template<DecoratorSet decorators, typename BarrierSetT>
inline BaseObject* ZBarrierSet::AccessBarrier<decorators, BarrierSetT>::oop_load_in_heap(volatile zpointer* p)
{
    verify_decorators_absent<ON_UNKNOWN_OOP_REF>();
    const zpointer observed = Raw::load_in_heap(p);
    assert_is_valid(observed);
    return to_object(load_barrier(p, observed));
}

template<DecoratorSet decorators, typename BarrierSetT>
inline void ZBarrierSet::AccessBarrier<decorators, BarrierSetT>::oop_store_in_heap(volatile zpointer* p, BaseObject* value)
{
    verify_decorators_absent<ON_UNKNOWN_OOP_REF>();
    if (is_store_barrier_no_keep_alive<decorators>()) {
        no_keep_alive_store_barrier_heap(p);
    } else {
        store_barrier_heap_without_healing(p);
    }
    Raw::store_in_heap(p, ZAddress::store_good(from_object(value)));
}

template<DecoratorSet decorators, typename BarrierSetT>
inline BaseObject* ZBarrierSet::AccessBarrier<decorators, BarrierSetT>::oop_atomic_cmpxchg_in_heap(volatile zpointer* p, BaseObject* compare, BaseObject* value)
{
    verify_decorators_present<ON_STRONG_OOP_REF>();
    verify_decorators_absent<AS_NO_KEEPALIVE>();
    store_barrier_heap_with_healing(p);
    const zpointer observed = Raw::atomic_cmpxchg_in_heap(p, ZAddress::store_good(from_object(compare)), ZAddress::store_good(from_object(value)));
    assert_is_valid(observed);
    return to_object(ZPointer::uncolor_store_good(observed));
}

template<DecoratorSet decorators, typename BarrierSetT>
inline BaseObject* ZBarrierSet::AccessBarrier<decorators, BarrierSetT>::oop_atomic_xchg_in_heap(volatile zpointer* p, BaseObject* value)
{
    verify_decorators_present<ON_STRONG_OOP_REF>();
    verify_decorators_absent<AS_NO_KEEPALIVE>();
    store_barrier_heap_with_healing(p);
    const zpointer observed = Raw::atomic_xchg_in_heap(p, ZAddress::store_good(from_object(value)));
    assert_is_valid(observed);
    return to_object(ZPointer::uncolor_store_good(observed));
}

template<DecoratorSet decorators, typename BarrierSetT>
inline BaseObject* ZBarrierSet::AccessBarrier<decorators, BarrierSetT>::oop_load_not_in_heap(volatile zpointer* p)
{
    verify_decorators_absent<ON_UNKNOWN_OOP_REF>();
    const zpointer observed = Raw::load(p);
    assert_is_valid(observed);
    return to_object(load_barrier(p, observed));
}

template<DecoratorSet decorators, typename BarrierSetT>
inline void ZBarrierSet::AccessBarrier<decorators, BarrierSetT>::oop_store_not_in_heap(volatile zpointer* p, BaseObject* value)
{
    verify_decorators_absent<ON_UNKNOWN_OOP_REF>();
    if (!is_store_barrier_no_keep_alive<decorators>()) { store_barrier_native_without_healing(p); }
    Raw::store(p, ZAddress::store_good(from_object(value)));
}

template<DecoratorSet decorators, typename BarrierSetT>
inline BaseObject* ZBarrierSet::AccessBarrier<decorators, BarrierSetT>::oop_atomic_cmpxchg_not_in_heap(volatile zpointer* p, BaseObject* compare, BaseObject* value)
{
    verify_decorators_present<ON_STRONG_OOP_REF>();
    verify_decorators_absent<AS_NO_KEEPALIVE>();
    store_barrier_native_with_healing(p);
    const zpointer observed = Raw::atomic_cmpxchg(p, ZAddress::store_good(from_object(compare)), ZAddress::store_good(from_object(value)));
    assert_is_valid(observed);
    return to_object(ZPointer::uncolor_store_good(observed));
}

template<DecoratorSet decorators, typename BarrierSetT>
inline BaseObject* ZBarrierSet::AccessBarrier<decorators, BarrierSetT>::oop_atomic_xchg_not_in_heap(volatile zpointer* p, BaseObject* value)
{
    verify_decorators_present<ON_STRONG_OOP_REF>();
    verify_decorators_absent<AS_NO_KEEPALIVE>();
    store_barrier_native_with_healing(p);
    const zpointer observed = Raw::atomic_xchg(p, ZAddress::store_good(from_object(value)));
    assert_is_valid(observed);
    return to_object(ZPointer::uncolor_store_good(observed));
}

template<DecoratorSet decorators, typename BarrierSetT>
inline BaseObject* ZBarrierSet::AccessBarrier<decorators, BarrierSetT>::oop_load_in_heap_at(BaseObject* base, ptrdiff_t offset)
{
    volatile zpointer* const p = field_addr(base, offset);
    const zpointer observed = Raw::load_in_heap(p);
    assert_is_valid(observed);
    if constexpr (decorators & ON_UNKNOWN_OOP_REF) {
        return to_object(load_barrier_on_unknown_oop_ref(base, offset, p, observed));
    } else {
        return to_object(load_barrier(p, observed));
    }
}

template<DecoratorSet decorators, typename BarrierSetT>
inline void ZBarrierSet::AccessBarrier<decorators, BarrierSetT>::oop_store_in_heap_at(BaseObject* base, ptrdiff_t offset, BaseObject* value)
{
    volatile zpointer* const p = field_addr(base, offset);
    if (is_store_barrier_no_keep_alive<decorators>(base, offset)) {
        no_keep_alive_store_barrier_heap(p);
    } else {
        store_barrier_heap_without_healing(p);
    }
    Raw::store_in_heap(p, ZAddress::store_good(from_object(value)));
}

template<DecoratorSet decorators, typename BarrierSetT>
inline BaseObject* ZBarrierSet::AccessBarrier<decorators, BarrierSetT>::oop_atomic_cmpxchg_in_heap_at(BaseObject* base, ptrdiff_t offset, BaseObject* compare, BaseObject* value)
{
    verify_decorators_present<ON_STRONG_OOP_REF | ON_UNKNOWN_OOP_REF>();
    verify_decorators_absent<AS_NO_KEEPALIVE>();
    volatile zpointer* const p = field_addr(base, offset);
    store_barrier_heap_with_healing(p);
    const zpointer observed = Raw::atomic_cmpxchg_in_heap(p, ZAddress::store_good(from_object(compare)), ZAddress::store_good(from_object(value)));
    assert_is_valid(observed);
    return to_object(ZPointer::uncolor_store_good(observed));
}

template<DecoratorSet decorators, typename BarrierSetT>
inline BaseObject* ZBarrierSet::AccessBarrier<decorators, BarrierSetT>::oop_atomic_xchg_in_heap_at(BaseObject* base, ptrdiff_t offset, BaseObject* value)
{
    verify_decorators_present<ON_STRONG_OOP_REF>();
    verify_decorators_absent<AS_NO_KEEPALIVE>();
    volatile zpointer* const p = field_addr(base, offset);
    store_barrier_heap_with_healing(p);
    const zpointer observed = Raw::atomic_xchg_in_heap(p, ZAddress::store_good(from_object(value)));
    assert_is_valid(observed);
    return to_object(ZPointer::uncolor_store_good(observed));
}

template<DecoratorSet decorators, typename BarrierSetT>
inline void ZBarrierSet::AccessBarrier<decorators, BarrierSetT>::oop_arraycopy_in_heap(zpointer* src, zpointer* dst, size_t length)
{
    oop_arraycopy_in_heap_no_check_cast(dst, src, length);
}

template<DecoratorSet decorators, typename BarrierSetT>
inline zaddress ZBarrierSet::AccessBarrier<decorators, BarrierSetT>::oop_copy_one_barriers(volatile zpointer* dst, volatile zpointer* src)
{
    store_barrier_heap_without_healing(dst);
    return ZBarrier::load_barrier_on_oop_field(src);
}

template<DecoratorSet decorators, typename BarrierSetT>
inline void ZBarrierSet::AccessBarrier<decorators, BarrierSetT>::oop_copy_one(volatile zpointer* dst, volatile zpointer* src)
{
    const zaddress obj = oop_copy_one_barriers(dst, src);
    Raw::store(dst, ZAddress::store_good(obj));
}

template<DecoratorSet decorators, typename BarrierSetT>
inline void ZBarrierSet::AccessBarrier<decorators, BarrierSetT>::oop_clear_one(volatile zpointer* dst)
{
    store_barrier_heap_without_healing(dst);
    Raw::store(dst, color_null());
}

template<DecoratorSet decorators, typename BarrierSetT>
inline void ZBarrierSet::AccessBarrier<decorators, BarrierSetT>::oop_arraycopy_in_heap_no_check_cast(
    zpointer* dst, zpointer* src, size_t length)
{
    // ZGC zBarrierSet.inline.hpp:395-424. These entry points permit overlap.
    if (src == dst || length == 0) { return; }
    const auto from = reinterpret_cast<uintptr_t>(src);
    const auto to = reinterpret_cast<uintptr_t>(dst);
    const size_t distance = from < to ? to - from : from - to;
    if (!ZVerifyOops && !(decorators & IS_DEST_UNINITIALIZED) &&
        (from | to) % alignof(zpointer) == 0 && distance / sizeof(zpointer) >= length) {
        ZArrayCopy::Disjoint<1, 0>(reinterpret_cast<std::byte*>(dst), reinterpret_cast<std::byte*>(src),
                                   length, oop_copy_one);
    } else if (from > to) {
        for (size_t i = 0; i < length; ++i) { oop_copy_one(dst + i, src + i); }
    } else {
        for (size_t i = length; i > 0; --i) { oop_copy_one(dst + i - 1, src + i - 1); }
    }
}
// ZGC zBarrierSet.inline.hpp:451-459: each primitive segment shares the
// atomic value-content backend with the no-oop Raw branch.
static inline void copy_primitive_payload(std::byte* src, std::byte* dst, size_t size, size_t& copied)
{
    if (size == 0) { return; }
    AccessInternal::value_copy_internal(src + copied, dst + copied, size);
    copied += size;
}

// ZGC zBarrierSet.inline.hpp:494-517 re-reads one value's oop map and applies
// oop_copy_one per slot. Cangjie has no klass oop map here, so each element
// currently decodes its component GCTib into OffsetList. One struct-array copy
// has one component bitmap. Decode that bitmap once at the incoming source
// address when the relative slots fit in the existing inline buffer. A 17th
// reference would spill on OffsetList copy, so that call keeps the per-element decode.
struct InlineElementOffsets {
    static constexpr size_t kCapacity = ValuePayload::OffsetList::INLINE_CAPACITY;
    size_t slots[kCapacity];
    size_t count = 0;
    bool overflows = false;
};

inline bool ElementStrideReusesOffsets(size_t length, std::byte* src, std::byte* dst, size_t stride)
{
    return length > 0 && src != dst && stride != 0 && stride % sizeof(RefField<>) == 0;
}

inline bool DecodeInlineElementOffsets(GCTib layout, std::byte* address, size_t size, InlineElementOffsets& out)
{
    out.count = 0;
    out.overflows = false;
    if (layout.tag == 0) { return true; }
    const uintptr_t start = reinterpret_cast<uintptr_t>(address);
    layout.ForEachBitmapWordInRange(start, [&](RefField<>& slot) {
        if (out.count == InlineElementOffsets::kCapacity) {
            out.overflows = true;
            return;
        }
        out.slots[out.count++] = reinterpret_cast<uintptr_t>(&slot) - start;
    }, start, start + size);
    return !out.overflows;
}

inline void CopyInlineElementOffsets(ValuePayload& payload, const InlineElementOffsets& offsets)
{
    for (size_t index = 0; index < offsets.count; ++index) {
        payload.offsets.push_back(offsets.slots[index]);
    }
}

template<DecoratorSet decorators, typename BarrierSetT>
inline void ZBarrierSet::AccessBarrier<decorators, BarrierSetT>::struct_copy_one(MArray* layout, std::byte* dst, std::byte* src)
{
    // Cangjie inline array elements have no header; use their component bitmap.
    const size_t stride = layout->GetElementSize();
    ValuePayload source(src, stride, layout->GetComponentTypeInfo()->GetGCTib(), ValuePayload::Kind::Heap);
    ValuePayload destination(dst, stride, ValuePayload::Kind::Heap);
    value_copy_in_heap(source, destination);
}

// Decoded slot offsets must describe disjoint, ascending words inside one
// element. Checked once per copy instead of once per element and slot.
inline void CheckInlineElementOffsets(const InlineElementOffsets& offsets, size_t stride)
{
    size_t copied = 0;
    for (size_t index = 0; index < offsets.count; ++index) {
        const size_t offset = offsets.slots[index];
        CHECK(copied <= offset && offset + sizeof(zpointer) <= stride);
        copied = offset + sizeof(zpointer);
    }
}

// Elements without reference slots: ZGC zBarrierSet.inline.hpp:451-459 sends a
// value without oops to the raw value backend. Disjoint ranges are one payload;
// overlapping ranges keep per-element copies in the caller's direction.
inline void CopyRefFreeElements(std::byte* dst, std::byte* src, size_t stride, size_t length)
{
    const size_t size = stride * length;
    if (src + size <= dst || dst + size <= src) {
        AccessInternal::value_copy_internal(src, dst, size);
        return;
    }
    if (std::less<>{}(dst, src)) {
        for (size_t i = 0; i < length; ++i) {
            AccessInternal::value_copy_internal(src + i * stride, dst + i * stride, stride);
        }
    } else {
        for (size_t i = length; i > 0; --i) {
            AccessInternal::value_copy_internal(src + (i - 1) * stride, dst + (i - 1) * stride, stride);
        }
    }
}

// The compiler entry already has the component and the byte count. Check a
// two-word inline map before division, offset decoding and generic dispatch.
template<DecoratorSet decorators, typename BarrierSetT>
ALWAYS_INLINE inline bool ZBarrierSet::AccessBarrier<decorators, BarrierSetT>::try_copy_pairs(
    TypeInfo* component, uintptr_t dst, uintptr_t src, size_t bytes)
{
    if (ZVerifyOops || (decorators & IS_DEST_UNINITIALIZED) != 0 ||
        (src | dst) % alignof(zpointer) != 0 || bytes % (2 * sizeof(zpointer)) != 0 ||
        (src < dst ? dst - src : src - dst) < bytes) {
        return false;
    }
    const GCTib tib = component->GetGCTib();
    if (!tib.IsGCTibWord() || (tib.tag != (SIGN_BIT | 1) && tib.tag != (SIGN_BIT | 2)) ||
        !component->HasRefField()) {
        return false;
    }
    ZArrayCopy::DisjointPairs(reinterpret_cast<std::byte*>(dst), reinterpret_cast<std::byte*>(src),
                              bytes / sizeof(zpointer), (tib.tag & 1) ? 0 : 1, oop_copy_one);
    return true;
}

template<DecoratorSet decorators, typename BarrierSetT>
inline void ZBarrierSet::AccessBarrier<decorators, BarrierSetT>::struct_arraycopy_in_heap_no_check_cast(
    MArray* layout, std::byte* dst, std::byte* src, size_t length, size_t stride)
{
    if (length == 0 || src == dst || stride == 0) { return; }
    auto* component = layout->GetComponentTypeInfo();
    if (!component->HasRefField() || component->GetGCTib().tag == 0) {
        CopyRefFreeElements(dst, src, stride, length);
        return;
    }
    InlineElementOffsets shared;
    const GCTib tib = component->GetGCTib();
    bool decoded;
    if (stride == 2 * sizeof(zpointer) && reinterpret_cast<uintptr_t>(src) % alignof(zpointer) == 0 &&
        tib.IsGCTibWord() && (tib.tag == (SIGN_BIT | 1) || tib.tag == (SIGN_BIT | 2))) {
        shared.slots[0] = (tib.tag & 1) ? 0 : sizeof(zpointer);
        shared.count = 1;
        decoded = true;
    } else {
        decoded = DecodeInlineElementOffsets(tib, src, stride, shared);
    }
    if (decoded && shared.count == 0) {
        CopyRefFreeElements(dst, src, stride, length);
        return;
    }
    const bool reuse = decoded && stride % sizeof(RefField<>) == 0;
    if (reuse) { CheckInlineElementOffsets(shared, stride); }
    const uintptr_t from = reinterpret_cast<uintptr_t>(src);
    const uintptr_t to = reinterpret_cast<uintptr_t>(dst);
    const uintptr_t distance = from < to ? to - from : from - to;
    const bool overlap = distance < length * stride;
    // Each reference field and primitive gap is an independent column when
    // overlaps are element-aligned. Never precheck then reread an oop for a
    // raw copy: publish only the captured words that passed the color check.
    if (reuse && !ZVerifyOops && (decorators & IS_DEST_UNINITIALIZED) == 0 &&
        ((from | to) % alignof(uintptr_t)) == 0 && (!overlap || distance % stride == 0)) {
        const bool twoWords = stride == 2 * sizeof(zpointer) && shared.count == 1;
        if (twoWords && !overlap) {
            const size_t ref = shared.slots[0];
            DCHECK(ref == 0 || ref == sizeof(zpointer));
            ZArrayCopy::DisjointPairs(dst, src, length * 2, ref / sizeof(zpointer), oop_copy_one);
            return;
        }
        constexpr size_t batch = 4;
        const bool backward = overlap && from < to;
        auto copyRefs = [&](std::byte* destination, std::byte* source, size_t step) {
            zpointer refs[batch];
            uintptr_t observed = 0;
            uintptr_t previous = 0;
            for (size_t i = 0; i < batch; ++i) {
                refs[i] = Raw::load(reinterpret_cast<zpointer*>(source + i * step));
                observed |= raw(refs[i]);
                previous |= raw(Raw::load(reinterpret_cast<zpointer*>(destination + i * step)));
            }
            if ((observed & ZPointerLoadBadMask) == 0 && (previous & ZPointerStoreBadMask) == 0) {
                for (size_t i = 0; i < batch; ++i) {
                    const auto good = to_zpointer((raw(refs[i]) & ~(ZPointerAllMetadataMask | ZPointerReservedMask)) | ZPointerStoreGoodMask);
                    Raw::store(reinterpret_cast<zpointer*>(destination + i * step), good);
                }
            } else {
                for (size_t i = 0; i < batch; ++i) {
                    const size_t offset = (backward ? batch - 1 - i : i) * step;
                    oop_copy_one(reinterpret_cast<zpointer*>(destination + offset),
                                 reinterpret_cast<zpointer*>(source + offset));
                }
            }
        };
        while (length >= batch) {
            const size_t base = backward ? (length - batch) * stride : 0;
            std::byte* source = src + base;
            std::byte* destination = dst + base;
            if (twoWords) {
                // String and other two-word records: keep the stride constant
                // and move the single primitive word with atomic word accesses.
                const size_t ref = shared.slots[0];
                DCHECK(ref == 0 || ref == sizeof(zpointer));
                copyRefs(destination + ref, source + ref, 2 * sizeof(zpointer));
                const size_t primitive = sizeof(zpointer) - ref;
                for (size_t i = 0; i < batch; ++i) {
                    const size_t offset = (backward ? batch - 1 - i : i) * 2 * sizeof(zpointer) + primitive;
                    auto* input = reinterpret_cast<uintptr_t*>(source + offset);
                    __atomic_store_n(reinterpret_cast<uintptr_t*>(destination + offset),
                                     __atomic_load_n(input, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
                }
            } else {
                size_t copied = 0;
                // The sentinel at stride accounts for a trailing primitive gap.
                for (size_t index = 0; index <= shared.count; ++index) {
                    const bool atEnd = index == shared.count;
                    const size_t ref = atEnd ? stride : shared.slots[index];
                    if (ref != copied) {
                        for (size_t i = 0; i < batch; ++i) {
                            const size_t offset = (backward ? batch - 1 - i : i) * stride + copied;
                            AccessInternal::value_copy_internal(source + offset, destination + offset, ref - copied);
                        }
                    }
                    if (!atEnd) {
                        copyRefs(destination + ref, source + ref, stride);
                        copied = ref + sizeof(zpointer);
                    }
                }
            }
            if (!backward) {
                src += batch * stride;
                dst += batch * stride;
            }
            length -= batch;
        }
    }
    // zBarrierSet.inline.hpp:494-517: per element, primitive gaps go to the raw
    // value backend and every reference slot takes oop_copy_one (store barrier on
    // the destination, load barrier on the source, store-good publication).
    auto copyOne = [&](std::byte* destination, std::byte* source) {
        if (!reuse) {
            struct_copy_one(layout, destination, source);
            return;
        }
        size_t copied = 0;
        for (size_t index = 0; index < shared.count; ++index) {
            const size_t offset = shared.slots[index];
            copy_primitive_payload(source, destination, offset - copied, copied);
            oop_copy_one(reinterpret_cast<volatile zpointer*>(destination + offset),
                         reinterpret_cast<volatile zpointer*>(source + offset));
            copied = offset + sizeof(zpointer);
        }
        copy_primitive_payload(source, destination, stride - copied, copied);
    };
    if (std::less<>{}(dst, src)) {
        for (size_t i = 0; i < length; ++i) {
            copyOne(dst + i * stride, src + i * stride);
        }
    } else {
        for (size_t i = length; i > 0; --i) {
            const size_t offset = (i - 1) * stride;
            copyOne(dst + offset, src + offset);
        }
    }
}

// ZGC zBarrierSet.inline.hpp:473-519: primitive gap, oop_copy_one, trailer.
// Native and Uncolored are Cangjie headerless/global/stack value adaptations.
template<DecoratorSet decorators, typename BarrierSetT>
inline void ZBarrierSet::AccessBarrier<decorators, BarrierSetT>::value_copy_in_heap(
    const ValuePayload& src, const ValuePayload& dst)
{
    CHECK(src.size <= dst.size);
    const auto& offsets = src.offsets.empty() ? dst.offsets : src.offsets;
    if (!offsets.empty()) {
        size_t copied = 0;
        for (size_t offset : offsets) {
            if (offset >= src.size) { break; }
            CHECK(copied <= offset && offset + sizeof(zpointer) <= src.size);
            copy_primitive_payload(src.address, dst.address, offset - copied, copied);
            auto* const srcSlot = reinterpret_cast<volatile zpointer*>(src.address + offset);
            auto* const dstSlot = reinterpret_cast<volatile zpointer*>(dst.address + offset);
            if (src.kind == ValuePayload::Kind::Heap && dst.kind == ValuePayload::Kind::Heap) {
                oop_copy_one(dstSlot, srcSlot);
            } else {
                if (dst.kind == ValuePayload::Kind::Heap) { store_barrier_heap_without_healing(dstSlot); }
                else if (dst.kind == ValuePayload::Kind::Native) { store_barrier_native_without_healing(dstSlot); }
                const zaddress value = src.kind == ValuePayload::Kind::Uncolored ?
                    safe(RootSlotAt(src.address + offset).LoadPlain()) :
                    ZBarrier::load_barrier_on_oop_field(srcSlot);
                if (dst.kind == ValuePayload::Kind::Uncolored) { StorePlain(RootSlotAt(dst.address + offset), value); }
                else { Raw::store(dstSlot, ZAddress::store_good(value)); }
            }
            copied = offset + sizeof(zpointer);
        }
        copy_primitive_payload(src.address, dst.address, src.size - copied, copied);
    } else {
        Raw::value_copy(src, dst);
    }
}

template<DecoratorSet decorators, typename BarrierSetT>
inline void ZBarrierSet::AccessBarrier<decorators, BarrierSetT>::oop_arraycopy_in_heap(
    BaseObject*, std::byte* src, BaseObject*, std::byte* dst, size_t length)
{
    if (Heap::IsHeapAddress(src) && Heap::IsHeapAddress(dst)) {
        oop_arraycopy_in_heap(reinterpret_cast<zpointer*>(src), reinterpret_cast<zpointer*>(dst), length);
        return;
    }
    if (src == dst) { return; }
    for (size_t i = 0; i < length; ++i) {
        const size_t offset = (std::less<>{}(dst, src) ? i : length - i - 1) * sizeof(zpointer);
        ValuePayload source(src + offset, sizeof(zpointer));
        source.offsets.push_back(0);
        value_copy_in_heap(source, ValuePayload(dst + offset, sizeof(zpointer)));
    }
}

template<DecoratorSet decorators, typename BarrierSetT>
inline void ZBarrierSet::AccessBarrier<decorators, BarrierSetT>::value_arraycopy_in_heap(
    MArray* layout, std::byte* src, std::byte* dst, size_t length, size_t stride, bool srcHeap, bool dstHeap)
{
    if (layout == nullptr) {
        Raw::value_arraycopy(layout, src, dst, length);
        return;
    }
    if (srcHeap && dstHeap) {
        struct_arraycopy_in_heap_no_check_cast(layout, dst, src, length, stride);
        return;
    }
    if (src == dst) { return; }
    const auto srcKind = srcHeap ? ValuePayload::Kind::Heap : ValuePayload::Kind::Uncolored;
    const auto dstKind = dstHeap ? ValuePayload::Kind::Heap : ValuePayload::Kind::Uncolored;
    InlineElementOffsets shared;
    const bool reuse = ElementStrideReusesOffsets(length, src, dst, stride) &&
        DecodeInlineElementOffsets(layout->GetComponentTypeInfo()->GetGCTib(), src, stride, shared);
    for (size_t i = 0; i < length; ++i) {
        const size_t offset = (std::less<>{}(dst, src) ? i : length - i - 1) * stride;
        if (!reuse) {
            ValuePayload source(src + offset, stride, layout->GetComponentTypeInfo()->GetGCTib(), srcKind);
            value_copy_in_heap(source, ValuePayload(dst + offset, stride, dstKind));
            continue;
        }
        ValuePayload source(src + offset, stride, srcKind);
        CopyInlineElementOffsets(source, shared);
        value_copy_in_heap(source, ValuePayload(dst + offset, stride, dstKind));
    }
}

} // namespace MapleRuntime
#endif
