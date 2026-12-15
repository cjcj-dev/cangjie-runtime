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

template<DecoratorSet decorators>
template<DecoratorSet expected>
inline void ZBarrierSet::AccessBarrier<decorators>::verify_decorators_present()
{
    static_assert((decorators & expected) != 0, "required access decorator absent");
}

template<DecoratorSet decorators>
template<DecoratorSet expected>
inline void ZBarrierSet::AccessBarrier<decorators>::verify_decorators_absent()
{
    static_assert((decorators & expected) == 0, "unsupported access decorator present");
}

template<DecoratorSet decorators>
inline volatile zpointer* ZBarrierSet::AccessBarrier<decorators>::field_addr(BaseObject* base, ptrdiff_t offset)
{
    return reinterpret_cast<volatile zpointer*>(reinterpret_cast<uintptr_t>(base) + offset);
}

template<DecoratorSet decorators>
inline zaddress ZBarrierSet::AccessBarrier<decorators>::load_barrier(volatile zpointer* p, zpointer observed)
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

template<DecoratorSet decorators>
inline zaddress ZBarrierSet::AccessBarrier<decorators>::load_barrier_on_unknown_oop_ref(BaseObject* base, ptrdiff_t offset, volatile zpointer* p, zpointer observed)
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

template<DecoratorSet decorators>
inline void ZBarrierSet::AccessBarrier<decorators>::store_barrier_heap_with_healing(volatile zpointer* p)
{
    if constexpr ((decorators & IS_DEST_UNINITIALIZED) == 0) {
        ZBarrier::store_barrier_on_heap_oop_field(p, true);
    } else {
        static_assert((decorators & IS_DEST_UNINITIALIZED) == 0, "healing requires initialized storage");
    }
}

template<DecoratorSet decorators>
inline void ZBarrierSet::AccessBarrier<decorators>::store_barrier_heap_without_healing(volatile zpointer* p)
{
    if constexpr ((decorators & IS_DEST_UNINITIALIZED) == 0) {
        ZBarrier::store_barrier_on_heap_oop_field(p, false);
    }
}

template<DecoratorSet decorators>
inline void ZBarrierSet::AccessBarrier<decorators>::store_barrier_native_with_healing(volatile zpointer* p)
{
    if constexpr ((decorators & IS_DEST_UNINITIALIZED) == 0) {
        ZBarrier::store_barrier_on_native_oop_field(p, true);
    } else {
        static_assert((decorators & IS_DEST_UNINITIALIZED) == 0, "healing requires initialized storage");
    }
}

template<DecoratorSet decorators>
inline void ZBarrierSet::AccessBarrier<decorators>::store_barrier_native_without_healing(volatile zpointer* p)
{
    if constexpr ((decorators & IS_DEST_UNINITIALIZED) == 0) {
        ZBarrier::store_barrier_on_native_oop_field(p, false);
    }
}

template<DecoratorSet decorators>
inline void ZBarrierSet::AccessBarrier<decorators>::no_keep_alive_store_barrier_heap(volatile zpointer* p)
{
    if constexpr ((decorators & IS_DEST_UNINITIALIZED) == 0) {
        ZBarrier::no_keep_alive_store_barrier_on_heap_oop_field(p);
    }
}

template<DecoratorSet decorators>
inline BaseObject* ZBarrierSet::AccessBarrier<decorators>::oop_load_in_heap(volatile zpointer* p)
{
    verify_decorators_absent<ON_UNKNOWN_OOP_REF>();
    const zpointer observed = Raw::load_in_heap(p);
    assert_is_valid(observed);
    return to_object(load_barrier(p, observed));
}

template<DecoratorSet decorators>
inline void ZBarrierSet::AccessBarrier<decorators>::oop_store_in_heap(volatile zpointer* p, BaseObject* value)
{
    verify_decorators_absent<ON_UNKNOWN_OOP_REF>();
    if (is_store_barrier_no_keep_alive<decorators>()) {
        no_keep_alive_store_barrier_heap(p);
    } else {
        store_barrier_heap_without_healing(p);
    }
    Raw::store_in_heap(p, ZAddress::store_good(from_object(value)));
}

template<DecoratorSet decorators>
inline BaseObject* ZBarrierSet::AccessBarrier<decorators>::oop_atomic_cmpxchg_in_heap(volatile zpointer* p, BaseObject* compare, BaseObject* value)
{
    verify_decorators_present<ON_STRONG_OOP_REF>();
    verify_decorators_absent<AS_NO_KEEPALIVE>();
    store_barrier_heap_with_healing(p);
    const zpointer observed = Raw::atomic_cmpxchg_in_heap(p, ZAddress::store_good(from_object(compare)), ZAddress::store_good(from_object(value)));
    assert_is_valid(observed);
    return to_object(ZPointer::uncolor_store_good(observed));
}

template<DecoratorSet decorators>
inline BaseObject* ZBarrierSet::AccessBarrier<decorators>::oop_atomic_xchg_in_heap(volatile zpointer* p, BaseObject* value)
{
    verify_decorators_present<ON_STRONG_OOP_REF>();
    verify_decorators_absent<AS_NO_KEEPALIVE>();
    store_barrier_heap_with_healing(p);
    const zpointer observed = Raw::atomic_xchg_in_heap(p, ZAddress::store_good(from_object(value)));
    assert_is_valid(observed);
    return to_object(ZPointer::uncolor_store_good(observed));
}

template<DecoratorSet decorators>
inline BaseObject* ZBarrierSet::AccessBarrier<decorators>::oop_load_not_in_heap(volatile zpointer* p)
{
    verify_decorators_absent<ON_UNKNOWN_OOP_REF>();
    const zpointer observed = Raw::load(p);
    assert_is_valid(observed);
    return to_object(load_barrier(p, observed));
}

template<DecoratorSet decorators>
inline void ZBarrierSet::AccessBarrier<decorators>::oop_store_not_in_heap(volatile zpointer* p, BaseObject* value)
{
    verify_decorators_absent<ON_UNKNOWN_OOP_REF>();
    if (!is_store_barrier_no_keep_alive<decorators>()) { store_barrier_native_without_healing(p); }
    Raw::store(p, ZAddress::store_good(from_object(value)));
}

template<DecoratorSet decorators>
inline BaseObject* ZBarrierSet::AccessBarrier<decorators>::oop_atomic_cmpxchg_not_in_heap(volatile zpointer* p, BaseObject* compare, BaseObject* value)
{
    verify_decorators_present<ON_STRONG_OOP_REF>();
    verify_decorators_absent<AS_NO_KEEPALIVE>();
    store_barrier_native_with_healing(p);
    const zpointer observed = Raw::atomic_cmpxchg(p, ZAddress::store_good(from_object(compare)), ZAddress::store_good(from_object(value)));
    assert_is_valid(observed);
    return to_object(ZPointer::uncolor_store_good(observed));
}

template<DecoratorSet decorators>
inline BaseObject* ZBarrierSet::AccessBarrier<decorators>::oop_atomic_xchg_not_in_heap(volatile zpointer* p, BaseObject* value)
{
    verify_decorators_present<ON_STRONG_OOP_REF>();
    verify_decorators_absent<AS_NO_KEEPALIVE>();
    store_barrier_native_with_healing(p);
    const zpointer observed = Raw::atomic_xchg(p, ZAddress::store_good(from_object(value)));
    assert_is_valid(observed);
    return to_object(ZPointer::uncolor_store_good(observed));
}

template<DecoratorSet decorators>
inline BaseObject* ZBarrierSet::AccessBarrier<decorators>::oop_load_in_heap_at(BaseObject* base, ptrdiff_t offset)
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

template<DecoratorSet decorators>
inline void ZBarrierSet::AccessBarrier<decorators>::oop_store_in_heap_at(BaseObject* base, ptrdiff_t offset, BaseObject* value)
{
    volatile zpointer* const p = field_addr(base, offset);
    if (is_store_barrier_no_keep_alive<decorators>(base, offset)) {
        no_keep_alive_store_barrier_heap(p);
    } else {
        store_barrier_heap_without_healing(p);
    }
    Raw::store_in_heap(p, ZAddress::store_good(from_object(value)));
}

template<DecoratorSet decorators>
inline BaseObject* ZBarrierSet::AccessBarrier<decorators>::oop_atomic_cmpxchg_in_heap_at(BaseObject* base, ptrdiff_t offset, BaseObject* compare, BaseObject* value)
{
    verify_decorators_present<ON_STRONG_OOP_REF | ON_UNKNOWN_OOP_REF>();
    verify_decorators_absent<AS_NO_KEEPALIVE>();
    volatile zpointer* const p = field_addr(base, offset);
    store_barrier_heap_with_healing(p);
    const zpointer observed = Raw::atomic_cmpxchg_in_heap(p, ZAddress::store_good(from_object(compare)), ZAddress::store_good(from_object(value)));
    assert_is_valid(observed);
    return to_object(ZPointer::uncolor_store_good(observed));
}

template<DecoratorSet decorators>
inline BaseObject* ZBarrierSet::AccessBarrier<decorators>::oop_atomic_xchg_in_heap_at(BaseObject* base, ptrdiff_t offset, BaseObject* value)
{
    verify_decorators_present<ON_STRONG_OOP_REF>();
    verify_decorators_absent<AS_NO_KEEPALIVE>();
    volatile zpointer* const p = field_addr(base, offset);
    store_barrier_heap_with_healing(p);
    const zpointer observed = Raw::atomic_xchg_in_heap(p, ZAddress::store_good(from_object(value)));
    assert_is_valid(observed);
    return to_object(ZPointer::uncolor_store_good(observed));
}

template<DecoratorSet decorators>
inline void ZBarrierSet::AccessBarrier<decorators>::oop_arraycopy_in_heap(zpointer* src, zpointer* dst, size_t length)
{
    oop_arraycopy_in_heap_no_check_cast(dst, src, length);
}

template<DecoratorSet decorators>
inline zaddress ZBarrierSet::AccessBarrier<decorators>::oop_copy_one_barriers(volatile zpointer* dst, volatile zpointer* src)
{
    store_barrier_heap_without_healing(dst);
    return ZBarrier::load_barrier_on_oop_field(src);
}

template<DecoratorSet decorators>
inline void ZBarrierSet::AccessBarrier<decorators>::oop_copy_one(volatile zpointer* dst, volatile zpointer* src)
{
    const zaddress obj = oop_copy_one_barriers(dst, src);
    Raw::store(dst, ZAddress::store_good(obj));
}

template<DecoratorSet decorators>
inline void ZBarrierSet::AccessBarrier<decorators>::oop_clear_one(volatile zpointer* dst)
{
    store_barrier_heap_without_healing(dst);
    Raw::store(dst, color_null());
}

template<DecoratorSet decorators>
inline void ZBarrierSet::AccessBarrier<decorators>::oop_arraycopy_in_heap_no_check_cast(
    zpointer* dst, zpointer* src, size_t length)
{
    // ZGC zBarrierSet.inline.hpp:395-424. These entry points permit overlap.
    if (src == dst || length == 0) { return; }
    const auto from = reinterpret_cast<uintptr_t>(src);
    const auto to = reinterpret_cast<uintptr_t>(dst);
    const size_t distance = from < to ? to - from : from - to;
    if (!ZVerifyOops && !(decorators & IS_DEST_UNINITIALIZED) &&
        (from | to) % alignof(zpointer) == 0) {
        if (distance / sizeof(zpointer) >= length || to < from) {
            ZArrayCopy::Disjoint<1, 0>(reinterpret_cast<std::byte*>(dst), reinterpret_cast<std::byte*>(src),
                                       length, oop_copy_one);
        } else {
            ZArrayCopy::Backward<1, 0>(reinterpret_cast<std::byte*>(dst), reinterpret_cast<std::byte*>(src),
                                       length, oop_copy_one);
        }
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

template<DecoratorSet decorators>
inline void ZBarrierSet::AccessBarrier<decorators>::struct_copy_one(MArray* layout, std::byte* dst, std::byte* src)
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
template<DecoratorSet decorators>
ALWAYS_INLINE inline bool ZBarrierSet::AccessBarrier<decorators>::try_copy_pairs(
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

template<DecoratorSet decorators>
inline void ZBarrierSet::AccessBarrier<decorators>::struct_arraycopy_in_heap_no_check_cast(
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
        if (twoWords) {
            const size_t ref = shared.slots[0];
            DCHECK(ref == 0 || ref == sizeof(zpointer));
            if (!overlap || to < from) {
                ZArrayCopy::DisjointPairs(dst, src, length * 2, ref / sizeof(zpointer), oop_copy_one);
            } else {
                ZArrayCopy::BackwardPairs(dst, src, length * 2, ref / sizeof(zpointer), oop_copy_one);
            }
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

namespace ZValueCopy {

// Extract the bitmask of reference slots within [rangeStart, rangeStart + size)
// from an inline ShortGCTib rooted at baseAddr. Semantics match
// GCTib::ForEachBitmapWordInRange (MClass.h:721-740, :884-902) bit-for-bit.
ALWAYS_INLINE inline uint64_t ExtractInlineTibMask(GCTib tib, uintptr_t baseAddr, uintptr_t rangeStart,
                                                   size_t size, size_t& leadBytes)
{
    const uintptr_t rangeEnd = rangeStart + size;
#ifdef __arm__
    constexpr uintptr_t kAlign = 4;
#else
    constexpr uintptr_t kAlign = sizeof(zpointer);
#endif
    const uintptr_t alignedStart = (rangeStart + (kAlign - 1)) & ~(kAlign - 1);
    if (UNLIKELY(alignedStart >= rangeEnd)) {
        leadBytes = 0;
        return 0;
    }
    const size_t startPos = (alignedStart - baseAddr) / sizeof(RefField<>);
    if (UNLIKELY(startPos >= sizeof(ArchUInt) * CHAR_BIT)) {
        leadBytes = 0;
        return 0;
    }
    leadBytes = alignedStart - rangeStart;
    uint64_t mask = static_cast<uint64_t>(tib.tag & ~SIGN_BIT) >> startPos;
    const size_t spanBytes = rangeEnd - alignedStart;
    const size_t endWords = (spanBytes + sizeof(RefField<>) - 1) / sizeof(RefField<>);
    if (endWords < 64) {
        mask &= (uint64_t{1} << endWords) - 1;
    }
    return mask;
}

// Fast atomic/overlap-safe primitive payload copy matching
// AccessInternal::value_copy_internal (zAccessBackend.hpp:53-60).
ALWAYS_INLINE inline void copy_primitive_fast(std::byte* dst, const std::byte* src, size_t size)
{
    if (UNLIKELY(size == 0 || dst == src)) {
        return;
    }
    const uintptr_t bits = reinterpret_cast<uintptr_t>(src) | reinterpret_cast<uintptr_t>(dst);
    if (LIKELY((bits & 7u) == 0)) {
        if (size == 8) {
            __atomic_store_n(reinterpret_cast<uint64_t*>(dst),
                             __atomic_load_n(reinterpret_cast<const uint64_t*>(src), __ATOMIC_RELAXED),
                             __ATOMIC_RELAXED);
            return;
        }
        if (size == 16) {
            auto* from = reinterpret_cast<const uint64_t*>(src);
            auto* to = reinterpret_cast<uint64_t*>(dst);
            if (std::less<>{}(src, dst)) {
                __atomic_store_n(to + 1, __atomic_load_n(from + 1, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
                __atomic_store_n(to, __atomic_load_n(from, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
            } else {
                __atomic_store_n(to, __atomic_load_n(from, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
                __atomic_store_n(to + 1, __atomic_load_n(from + 1, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
            }
            return;
        }
    }
    if (size == 4 && (bits & 3u) == 0) {
        __atomic_store_n(reinterpret_cast<uint32_t*>(dst),
                         __atomic_load_n(reinterpret_cast<const uint32_t*>(src), __ATOMIC_RELAXED),
                         __ATOMIC_RELAXED);
        return;
    }
    if (size == 1) {
        __atomic_store_n(reinterpret_cast<uint8_t*>(dst),
                         __atomic_load_n(reinterpret_cast<const uint8_t*>(src), __ATOMIC_RELAXED),
                         __ATOMIC_RELAXED);
        return;
    }
    if (size == 2 && (bits & 1u) == 0) {
        __atomic_store_n(reinterpret_cast<uint16_t*>(dst),
                         __atomic_load_n(reinterpret_cast<const uint16_t*>(src), __ATOMIC_RELAXED),
                         __ATOMIC_RELAXED);
        return;
    }
    AccessInternal::value_copy_internal(const_cast<std::byte*>(src), dst, size);
}

// Cold slow path for single oop slot copy when a load/store barrier triggers or
// ZVerifyOops is enabled. Kept out of line so hot generic RW entries stay leaf-like.
template<ValuePayload::Kind SrcKind, ValuePayload::Kind DstKind>
static ATTR_NO_INLINE void copy_oop_slot_slow(std::byte* dst, std::byte* src)
{
    using HeapBarrier = ZBarrierSet::AccessBarrier<IN_HEAP | ON_STRONG_OOP_REF>;
    using Raw = RawAccessBarrier<IN_HEAP | ON_STRONG_OOP_REF>;
    auto* const dstSlot = reinterpret_cast<volatile zpointer*>(dst);
    auto* const srcSlot = reinterpret_cast<volatile zpointer*>(src);
    if constexpr (SrcKind == ValuePayload::Kind::Heap && DstKind == ValuePayload::Kind::Heap) {
        HeapBarrier::oop_copy_one(dstSlot, srcSlot);
    } else if constexpr (SrcKind == ValuePayload::Kind::Uncolored && DstKind == ValuePayload::Kind::Heap) {
        ZBarrier::store_barrier_on_heap_oop_field(dstSlot, false);
        const zaddress value = safe(RootSlotAt(src).LoadPlain());
        Raw::store(dstSlot, ZAddress::store_good(value));
    } else if constexpr (SrcKind == ValuePayload::Kind::Heap && DstKind == ValuePayload::Kind::Uncolored) {
        const zaddress value = ZBarrier::load_barrier_on_oop_field(srcSlot);
        StorePlain(RootSlotAt(dst), value);
    } else if constexpr (SrcKind == ValuePayload::Kind::Uncolored && DstKind == ValuePayload::Kind::Uncolored) {
        StorePlain(RootSlotAt(dst), safe(RootSlotAt(src).LoadPlain()));
    } else {
        if constexpr (DstKind == ValuePayload::Kind::Heap) {
            ZBarrier::store_barrier_on_heap_oop_field(dstSlot, false);
        } else if constexpr (DstKind == ValuePayload::Kind::Native) {
            ZBarrier::store_barrier_on_native_oop_field(dstSlot, false);
        }
        const zaddress value = (SrcKind == ValuePayload::Kind::Uncolored) ?
            safe(RootSlotAt(src).LoadPlain()) :
            ZBarrier::load_barrier_on_oop_field(srcSlot);
        if constexpr (DstKind == ValuePayload::Kind::Uncolored) {
            StorePlain(RootSlotAt(dst), value);
        } else {
            Raw::store(dstSlot, ZAddress::store_good(value));
        }
    }
}

// Single reference slot copy across any combination of Heap/Native/Uncolored
// storage. Fast path checks ZGC load/store bad masks inline (matching
// zAddress.inline.hpp:528-591 and zBarrierSet.inline.hpp:498-501) and tail-calls
// copy_oop_slot_slow only when a barrier is required or ZVerifyOops is set.
template<ValuePayload::Kind SrcKind, ValuePayload::Kind DstKind>
ALWAYS_INLINE inline void copy_oop_slot(std::byte* dst, std::byte* src)
{
    using Raw = RawAccessBarrier<IN_HEAP | ON_STRONG_OOP_REF>;
    auto* const dstSlot = reinterpret_cast<volatile zpointer*>(dst);
    auto* const srcSlot = reinterpret_cast<volatile zpointer*>(src);
    if constexpr (SrcKind == ValuePayload::Kind::Heap && DstKind == ValuePayload::Kind::Heap) {
        if (LIKELY(!ZVerifyOops)) {
            const zpointer obs = Raw::load(srcSlot);
            const zpointer prev = Raw::load(dstSlot);
            if (LIKELY(((raw(obs) & ZPointerLoadBadMask) | (raw(prev) & ZPointerStoreBadMask)) == 0)) {
                const zpointer good = to_zpointer(
                    (raw(obs) & ~(ZPointerAllMetadataMask | ZPointerReservedMask)) | ZPointerStoreGoodMask);
                Raw::store(dstSlot, good);
                return;
            }
        }
        copy_oop_slot_slow<SrcKind, DstKind>(dst, src);
    } else if constexpr (SrcKind == ValuePayload::Kind::Uncolored && DstKind == ValuePayload::Kind::Heap) {
        if (LIKELY(!ZVerifyOops)) {
            const zpointer prev = Raw::load(dstSlot);
            if (LIKELY((raw(prev) & ZPointerStoreBadMask) == 0)) {
                const zaddress value = safe(RootSlotAt(src).LoadPlain());
                Raw::store(dstSlot, ZAddress::store_good(value));
                return;
            }
        }
        copy_oop_slot_slow<SrcKind, DstKind>(dst, src);
    } else if constexpr (SrcKind == ValuePayload::Kind::Heap && DstKind == ValuePayload::Kind::Uncolored) {
        if (LIKELY(!ZVerifyOops)) {
            const zpointer obs = Raw::load(srcSlot);
            if (LIKELY((raw(obs) & ZPointerLoadBadMask) == 0)) {
                StorePlain(RootSlotAt(dst), ZPointer::uncolor(obs));
                return;
            }
        }
        copy_oop_slot_slow<SrcKind, DstKind>(dst, src);
    } else if constexpr (SrcKind == ValuePayload::Kind::Uncolored && DstKind == ValuePayload::Kind::Uncolored) {
        StorePlain(RootSlotAt(dst), safe(RootSlotAt(src).LoadPlain()));
    } else {
        copy_oop_slot_slow<SrcKind, DstKind>(dst, src);
    }
}

// Multi-word and overlap-safe inline bitmap loop kept out-of-line so the 0/1/2-word
// fast paths stay leaf functions with zero callee-saved register spills.
template<ValuePayload::Kind SrcKind, ValuePayload::Kind DstKind>
static ATTR_NO_INLINE void copy_inline_bitmap_loop(std::byte* dst, std::byte* src, size_t size,
                                                   uint64_t refMask, size_t leadBytes)
{
    const uintptr_t srcAddr = reinterpret_cast<uintptr_t>(src);
    const uintptr_t dstAddr = reinterpret_cast<uintptr_t>(dst);
    const bool overlapRight = srcAddr < dstAddr && (dstAddr - srcAddr) < size;
    if (LIKELY(!overlapRight)) {
        size_t copied = 0;
        uint64_t bits = refMask;
        while (bits != 0) {
            const size_t bit = static_cast<size_t>(__builtin_ctzll(bits));
            bits &= bits - 1;
            const size_t offset = leadBytes + bit * sizeof(zpointer);
            CHECK(copied <= offset && offset + sizeof(zpointer) <= size);
            if (offset > copied) {
                copy_primitive_fast(dst + copied, src + copied, offset - copied);
            }
            copy_oop_slot<SrcKind, DstKind>(dst + offset, src + offset);
            copied = offset + sizeof(zpointer);
        }
        if (copied < size) {
            copy_primitive_fast(dst + copied, src + copied, size - copied);
        }
    } else {
        size_t cursor = size;
        uint64_t bits = refMask;
        while (bits != 0) {
            const size_t bit = 63u - static_cast<size_t>(__builtin_clzll(bits));
            bits &= ~(uint64_t{1} << bit);
            const size_t offset = leadBytes + bit * sizeof(zpointer);
            CHECK(offset + sizeof(zpointer) <= cursor);
            if (offset + sizeof(zpointer) < cursor) {
                copy_primitive_fast(dst + offset + sizeof(zpointer),
                                    src + offset + sizeof(zpointer),
                                    cursor - (offset + sizeof(zpointer)));
            }
            copy_oop_slot<SrcKind, DstKind>(dst + offset, src + offset);
            cursor = offset;
        }
        if (cursor > 0) {
            copy_primitive_fast(dst, src, cursor);
        }
    }
}

// Zero-ValuePayload value copy driven directly by an inline 63-bit ref bitmap.
// Specializes 0-ref, 1-word ref, and 2-word {ref,prim}/{prim,ref}/{ref,ref}
// payloads inline; larger or overlapping inline structs tail-call copy_inline_bitmap_loop.
template<ValuePayload::Kind SrcKind, ValuePayload::Kind DstKind>
ALWAYS_INLINE inline void copy_inline_bitmap(std::byte* dst, std::byte* src, size_t size,
                                             uint64_t refMask, size_t leadBytes)
{
    if (UNLIKELY(size == 0 || dst == src)) {
        return;
    }
    if (refMask == 0) {
        copy_primitive_fast(dst, src, size);
        return;
    }
    const uintptr_t srcAddr = reinterpret_cast<uintptr_t>(src);
    const uintptr_t dstAddr = reinterpret_cast<uintptr_t>(dst);
    if (LIKELY(leadBytes == 0)) {
        if (size == sizeof(zpointer) && refMask == 1u) {
            copy_oop_slot<SrcKind, DstKind>(dst, src);
            return;
        }
        if (size == 2 * sizeof(zpointer) && ((srcAddr | dstAddr) & (alignof(uint64_t) - 1)) == 0 &&
            !(srcAddr < dstAddr && (dstAddr - srcAddr) < size)) {
            if (refMask == 1u) {
                copy_oop_slot<SrcKind, DstKind>(dst, src);
                __atomic_store_n(reinterpret_cast<uint64_t*>(dst + sizeof(zpointer)),
                                 __atomic_load_n(reinterpret_cast<const uint64_t*>(src + sizeof(zpointer)),
                                                 __ATOMIC_RELAXED),
                                 __ATOMIC_RELAXED);
                return;
            }
            if (refMask == 2u) {
                __atomic_store_n(reinterpret_cast<uint64_t*>(dst),
                                 __atomic_load_n(reinterpret_cast<const uint64_t*>(src), __ATOMIC_RELAXED),
                                 __ATOMIC_RELAXED);
                copy_oop_slot<SrcKind, DstKind>(dst + sizeof(zpointer), src + sizeof(zpointer));
                return;
            }
            if (refMask == 3u) {
                copy_oop_slot<SrcKind, DstKind>(dst, src);
                copy_oop_slot<SrcKind, DstKind>(dst + sizeof(zpointer), src + sizeof(zpointer));
                return;
            }
        }
    }
    copy_inline_bitmap_loop<SrcKind, DstKind>(dst, src, size, refMask, leadBytes);
}

} // namespace ZValueCopy

// ZGC zBarrierSet.inline.hpp:473-519: primitive gap, oop_copy_one, trailer.
// Native and Uncolored are Cangjie headerless/global/stack value adaptations.
template<DecoratorSet decorators>
inline void ZBarrierSet::AccessBarrier<decorators>::value_copy_in_heap(
    const ValuePayload& src, const ValuePayload& dst)
{
    CHECK(src.size <= dst.size);
    if (UNLIKELY(src.size == 0 || src.address == dst.address)) {
        return;
    }
    const auto& offsets = src.offsets.empty() ? dst.offsets : src.offsets;
    if (!offsets.empty()) {
        const uintptr_t srcAddr = reinterpret_cast<uintptr_t>(src.address);
        const uintptr_t dstAddr = reinterpret_cast<uintptr_t>(dst.address);
        const bool overlapRight = srcAddr < dstAddr && (dstAddr - srcAddr) < src.size;
        auto copySlot = [&](size_t offset) {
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
        };
        if (LIKELY(!overlapRight)) {
            size_t copied = 0;
            for (size_t offset : offsets) {
                if (offset >= src.size) { break; }
                CHECK(copied <= offset && offset + sizeof(zpointer) <= src.size);
                if (offset > copied) {
                    ZValueCopy::copy_primitive_fast(dst.address + copied, src.address + copied, offset - copied);
                }
                copySlot(offset);
                copied = offset + sizeof(zpointer);
            }
            if (copied < src.size) {
                ZValueCopy::copy_primitive_fast(dst.address + copied, src.address + copied, src.size - copied);
            }
        } else {
            size_t count = offsets.size();
            while (count > 0 && offsets[count - 1] >= src.size) { --count; }
            size_t cursor = src.size;
            for (size_t i = count; i > 0; --i) {
                const size_t offset = offsets[i - 1];
                CHECK(offset + sizeof(zpointer) <= cursor);
                if (offset + sizeof(zpointer) < cursor) {
                    ZValueCopy::copy_primitive_fast(dst.address + offset + sizeof(zpointer),
                                                    src.address + offset + sizeof(zpointer),
                                                    cursor - (offset + sizeof(zpointer)));
                }
                copySlot(offset);
                cursor = offset;
            }
            if (cursor > 0) {
                ZValueCopy::copy_primitive_fast(dst.address, src.address, cursor);
            }
        }
    } else {
        ZValueCopy::copy_primitive_fast(dst.address, src.address, src.size);
    }
}

template<DecoratorSet decorators>
inline void ZBarrierSet::AccessBarrier<decorators>::oop_arraycopy_in_heap(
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

template<DecoratorSet decorators>
inline void ZBarrierSet::AccessBarrier<decorators>::value_arraycopy_in_heap(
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
