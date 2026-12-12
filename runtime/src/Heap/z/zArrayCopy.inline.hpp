// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
#ifndef MRT_Z_ARRAY_COPY_INLINE_HPP
#define MRT_Z_ARRAY_COPY_INLINE_HPP

#include <algorithm>
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
#include <immintrin.h>
#endif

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

// Keep the barrier predicate in registers. A byte comparison of the vector's
// object representation can spill an unaligned 64-byte temporary to the stack.
__attribute__((target("avx512f"), always_inline)) inline bool IsClean(const VectorType<64>::Type& bad)
{
    const auto bits = reinterpret_cast<__m512i>(bad);
    return _mm512_test_epi64_mask(bits, bits) == 0;
}

__attribute__((target("avx2"), always_inline)) inline bool IsClean(const VectorType<32>::Type& bad)
{
    const auto bits = reinterpret_cast<__m256i>(bad);
    return _mm256_testz_si256(bits, bits) != 0;
}

// zBarrierSetAssembler_x86.cpp:635-946. The volatile access captures each
// vector once. Only reference lanes participate in checking and recoloring.
// Pass the predicate from the ISA-specific caller so it is inlined there.
template<size_t bytes>
__attribute__((always_inline)) inline size_t VectorCopy(std::byte* dst, std::byte* src, size_t words,
    size_t stride, size_t ref, bool (*isClean)(const typename VectorType<bytes>::Type&))
{
    using Vector = typename VectorType<bytes>::Type;
    constexpr size_t lanes = bytes / sizeof(uintptr_t);
    // AVX-512 has enough registers to capture eight cache lines across
    // one barrier predicate. AVX2 keeps the four-vector register budget.
    constexpr size_t vectors = bytes == 64 ? 8 : 4;
    constexpr size_t batch = vectors * lanes;
    const uintptr_t even = ref == 0 ? UINTPTR_MAX : 0;
    const uintptr_t odd = stride == 1 || ref == 1 ? UINTPTR_MAX : 0;
    Vector refs;
    for (size_t i = 0; i < lanes; i += 2) { refs[i] = even; refs[i + 1] = odd; }
    const Vector loadBad = refs & ZPointerLoadBadMask;
    const Vector storeBad = refs & ZPointerStoreBadMask;
    const Vector clear = refs & (ZPointerAllMetadataMask | ZPointerReservedMask);
    const Vector storeGood = refs & ZPointerStoreGoodMask;
    // GCC drops the typedef's aligned(8) when deducing auto*.
    const volatile Vector* from = reinterpret_cast<const volatile Vector*>(src);
    volatile Vector* to = reinterpret_cast<volatile Vector*>(dst);
    while (words >= batch) {
        Vector captured[vectors];
        Vector observed{};
        Vector previous{};
#pragma GCC unroll 8
        for (size_t i = 0; i < vectors; ++i) {
            captured[i] = from[i];
            observed |= captured[i];
            previous |= to[i];
        }
        if (UNLIKELY(!isClean((observed & loadBad) | (previous & storeBad)))) { return words; }
#pragma GCC unroll 8
        for (size_t i = 0; i < vectors; ++i) {
            to[i] = (captured[i] & ~clear) | storeGood;
        }
        words -= batch;
        to += vectors;
        from += vectors;
    }
    while (words >= lanes) {
        const Vector captured = *from;
        const Vector bad = (captured & loadBad) | (*to & storeBad);
        if (!isClean(bad)) { break; }
        *to = (captured & ~clear) | storeGood;
        words -= lanes;
        ++from;
        ++to;
    }
    return words;
}

template<size_t stride, size_t ref>
__attribute__((target("avx512f"))) inline size_t Avx512(std::byte* dst, std::byte* src, size_t words)
{
    return VectorCopy<64>(dst, src, words, stride, ref, IsClean);
}

template<size_t stride, size_t ref>
__attribute__((target("avx2"))) inline size_t Avx2(std::byte* dst, std::byte* src, size_t words)
{
    return VectorCopy<32>(dst, src, words, stride, ref, IsClean);
}

// Recover a dirty group with scalar barriers, then resume SIMD. Keep the
// scalar calls out of the clean path for short reference-array copies.
using VectorKernel = size_t (*)(std::byte*, std::byte*, size_t);

template<size_t stride, size_t ref>
inline void CopyRemainder(std::byte* dst, std::byte* src, size_t words, CopyRef copy,
                          VectorKernel kernel, size_t lanes, size_t batch)
{
    while (words != 0) {
        // Recheck just the rejected batch in vector-sized groups. A bad
        // lane takes the scalar barriers without sending the rest of the
        // batch through them.
        const size_t rejected = std::min(words, words >= batch ? batch : lanes);
        for (size_t i = 0; i < rejected; i += lanes) {
            const size_t count = std::min(lanes, rejected - i);
            if (count < lanes || kernel(dst, src, count) != 0) {
                Scalar(dst, src, count, stride, ref, copy);
            }
            src += count * sizeof(uintptr_t);
            dst += count * sizeof(uintptr_t);
        }
        words -= rejected;
        if (words == 0) { return; }
        const size_t remaining = kernel(dst, src, words);
        const size_t copied = (words - remaining) * sizeof(uintptr_t);
        src += copied;
        dst += copied;
        words = remaining;
    }
}
#endif

template<size_t stride, size_t ref>
ALWAYS_INLINE inline void Disjoint(std::byte* dst, std::byte* src, size_t words, CopyRef copy)
{
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
    // CPU feature bits are initialized at process startup. A direct call
    // avoids both the local static guard and an indirect branch.
    const bool wide = __builtin_cpu_supports("avx512f");
    if (wide || __builtin_cpu_supports("avx2")) {
        const size_t remaining = wide ? Avx512<stride, ref>(dst, src, words) : Avx2<stride, ref>(dst, src, words);
        if (LIKELY(remaining == 0)) { return; }
        const size_t copied = (words - remaining) * sizeof(uintptr_t);
        CopyRemainder<stride, ref>(dst + copied, src + copied, remaining, copy,
                                   wide ? Avx512<stride, ref> : Avx2<stride, ref>,
                                   wide ? 8 : 4, wide ? 64 : 16);
        return;
    }
#endif
    Scalar(dst, src, words, stride, ref, copy);
}

ALWAYS_INLINE inline void DisjointPairs(std::byte* dst, std::byte* src, size_t words, size_t ref, CopyRef copy)
{
    if (ref == 0) {
        Disjoint<2, 0>(dst, src, words, copy);
    } else {
        Disjoint<2, 1>(dst, src, words, copy);
    }
}
} // namespace MapleRuntime::ZArrayCopy
#endif
