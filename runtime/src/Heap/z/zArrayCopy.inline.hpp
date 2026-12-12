// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
#ifndef MRT_Z_ARRAY_COPY_INLINE_HPP
#define MRT_Z_ARRAY_COPY_INLINE_HPP

#include "Heap/z/zAddress.inline.hpp"

namespace MapleRuntime::ZArrayCopy {
using CopyRef = void (*)(volatile zpointer*, volatile zpointer*);

// stride and ref are in words. Both ranges are aligned and disjoint.
inline void Scalar(std::byte* dst, std::byte* src, size_t words, size_t stride, size_t ref, CopyRef copy)
{
    auto* to = reinterpret_cast<uintptr_t*>(dst);
    auto* from = reinterpret_cast<uintptr_t*>(src);
    for (size_t i = 0; i < words; i += stride) {
        copy(reinterpret_cast<zpointer*>(to + i + ref), reinterpret_cast<zpointer*>(from + i + ref));
        if (stride == 2) {
            const size_t primitive = i + 1 - ref;
            __atomic_store_n(to + primitive, __atomic_load_n(from + primitive, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
        }
    }
}

#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
template<size_t bytes> struct VectorType;
template<> struct VectorType<32> {
    typedef uintptr_t Type __attribute__((vector_size(32), aligned(8), may_alias));
};
template<> struct VectorType<64> {
    typedef uintptr_t Type __attribute__((vector_size(64), aligned(8), may_alias));
};

// zBarrierSetAssembler_x86.cpp:635-946. The volatile access captures each
// vector once. Only reference lanes participate in checking and recoloring.
template<size_t bytes>
__attribute__((always_inline)) inline void VectorCopy(std::byte* dst, std::byte* src, size_t words,
                                                      size_t stride, size_t ref, CopyRef copy)
{
    using Vector = typename VectorType<bytes>::Type;
    constexpr size_t lanes = bytes / sizeof(uintptr_t);
    constexpr size_t batch = 4 * lanes;
    const uintptr_t even = ref == 0 ? UINTPTR_MAX : 0;
    const uintptr_t odd = stride == 1 || ref == 1 ? UINTPTR_MAX : 0;
    Vector refs;
    for (size_t i = 0; i < lanes; i += 2) { refs[i] = even; refs[i + 1] = odd; }
    const Vector loadBad = refs & ZPointerLoadBadMask;
    const Vector storeBad = refs & ZPointerStoreBadMask;
    const Vector clear = refs & (ZPointerAllMetadataMask | ZPointerReservedMask);
    const Vector storeGood = refs & ZPointerStoreGoodMask;
    const Vector zero{};
    while (words >= batch) {
        auto* from = reinterpret_cast<const volatile Vector*>(src);
        auto* to = reinterpret_cast<volatile Vector*>(dst);
        const Vector s0 = from[0], s1 = from[1], s2 = from[2], s3 = from[3];
        const Vector previous = to[0] | to[1] | to[2] | to[3];
        const Vector bad = ((s0 | s1 | s2 | s3) & loadBad) | (previous & storeBad);
        if (LIKELY(__builtin_memcmp(&bad, &zero, bytes) == 0)) {
            to[0] = (s0 & ~clear) | storeGood;
            to[1] = (s1 & ~clear) | storeGood;
            to[2] = (s2 & ~clear) | storeGood;
            to[3] = (s3 & ~clear) | storeGood;
        } else {
            Scalar(dst, src, batch, stride, ref, copy);
        }
        words -= batch;
        dst += 4 * bytes;
        src += 4 * bytes;
    }
    Scalar(dst, src, words, stride, ref, copy);
}

template<size_t stride, size_t ref>
__attribute__((target("avx512f"))) inline void Avx512(std::byte* dst, std::byte* src, size_t words, CopyRef copy)
{
    VectorCopy<64>(dst, src, words, stride, ref, copy);
}

template<size_t stride, size_t ref>
__attribute__((target("avx2"))) inline void Avx2(std::byte* dst, std::byte* src, size_t words, CopyRef copy)
{
    VectorCopy<32>(dst, src, words, stride, ref, copy);
}
#endif

// Resolve the ISA once per layout. The alternating reference mask is constant
// even for copies too short to amortize building a vector of lane selectors.
template<size_t stride, size_t ref>
inline void Disjoint(std::byte* dst, std::byte* src, size_t words, CopyRef copy)
{
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
    static const auto dispatch = __builtin_cpu_supports("avx512f") ? Avx512<stride, ref> :
                                 __builtin_cpu_supports("avx2") ? Avx2<stride, ref> : nullptr;
    if (dispatch != nullptr) {
        dispatch(dst, src, words, copy);
        return;
    }
#endif
    Scalar(dst, src, words, stride, ref, copy);
}

inline void DisjointPairs(std::byte* dst, std::byte* src, size_t words, size_t ref, CopyRef copy)
{
    if (ref == 0) {
        Disjoint<2, 0>(dst, src, words, copy);
    } else {
        Disjoint<2, 1>(dst, src, words, copy);
    }
}
} // namespace MapleRuntime::ZArrayCopy
#endif
