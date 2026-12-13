// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
#ifndef MRT_Z_ARRAY_COPY_INLINE_HPP
#define MRT_Z_ARRAY_COPY_INLINE_HPP

#include <algorithm>
#include <cstdint>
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
enum class X86Simd : uint8_t { NONE = 0, AVX2 = 1, AVX512F = 2 };

inline void Cpuid(uint32_t leaf, uint32_t subleaf, uint32_t& eax, uint32_t& ebx, uint32_t& ecx, uint32_t& edx)
{
    __asm__("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(leaf), "c"(subleaf));
}

// Query CPUID and XCR0 directly without <cpuid.h> or compiler-rt's ___cpu_model,
// which is unavailable when linking darwin-x64 with -nodefaultlibs.
__attribute__((noinline)) inline X86Simd DetectX86Simd()
{
    uint32_t eax = 0;
    uint32_t ebx = 0;
    uint32_t ecx = 0;
    uint32_t edx = 0;
    Cpuid(0u, 0u, eax, ebx, ecx, edx);
    if (eax < 7u) { return X86Simd::NONE; }
    Cpuid(1u, 0u, eax, ebx, ecx, edx);
    constexpr uint32_t kOsxsaveAvx = (1u << 27) | (1u << 28);
    if ((ecx & kOsxsaveAvx) != kOsxsaveAvx) { return X86Simd::NONE; }
    uint32_t xcr0Lo = 0;
    uint32_t xcr0Hi = 0;
    __asm__ volatile("xgetbv" : "=a"(xcr0Lo), "=d"(xcr0Hi) : "c"(0u));
    (void)xcr0Hi;
    constexpr uint32_t kXmmYmmState = 0x6u;
    if ((xcr0Lo & kXmmYmmState) != kXmmYmmState) { return X86Simd::NONE; }
    Cpuid(7u, 0u, eax, ebx, ecx, edx);
#if !defined(__APPLE__)
    // macOS lazily enables XCR0[7:5] on #UD and kernels before 21.3 (macOS 12.2,
    // while our deployment target is 12.0) do not preserve opmask registers across
    // signal return, so Darwin x86_64 caps SIMD array copy at AVX2.
    constexpr uint32_t kZmmState = 0xE6u;
    constexpr uint32_t kAvx512fBit = 1u << 16;
    if ((xcr0Lo & kZmmState) == kZmmState && (ebx & kAvx512fBit) != 0) {
        return X86Simd::AVX512F;
    }
#endif
    constexpr uint32_t kAvx2Bit = 1u << 5;
    if ((ebx & kAvx2Bit) != 0) {
        return X86Simd::AVX2;
    }
    return X86Simd::NONE;
}

// Constant-initialized cache (0 = unset, 1 = NONE, 2 = AVX2, 3 = AVX512F):
// avoids .init_array ordering issues and ___cxa_guard_* runtime symbols.
inline uint8_t gHostX86SimdCache = 0;

ALWAYS_INLINE inline X86Simd HostX86Simd()
{
    uint8_t cached = __atomic_load_n(&gHostX86SimdCache, __ATOMIC_RELAXED);
    if (UNLIKELY(cached == 0)) {
        cached = static_cast<uint8_t>(DetectX86Simd()) + 1u;
        __atomic_store_n(&gHostX86SimdCache, cached, __ATOMIC_RELAXED);
    }
    return static_cast<X86Simd>(cached - 1u);
}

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

constexpr size_t WideBatchVectors = 8;
constexpr size_t WideBatchBytes = WideBatchVectors * sizeof(VectorType<64>::Type);

// The regular dispatch initializes the cache on the first copy. A cold
// cache takes that path without bringing CPUID into the compiler entry.
ALWAYS_INLINE inline bool HasCachedAvx512()
{
    return __atomic_load_n(&gHostX86SimdCache, __ATOMIC_RELAXED) == static_cast<uint8_t>(X86Simd::AVX512F) + 1u;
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
    constexpr size_t vectors = bytes == 64 ? WideBatchVectors : 4;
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
    if constexpr (bytes == 64) {
        // Skip complete batches already holding the exact store-good result.
        // Equality after recoloring proves the old destination needs no
        // barrier, but the original source still needs a load-bad check.
        // On any difference the normal loop captures and checks both sides
        // afresh. Probe only at the start of the range. Once the prefix
        // matches, use one predicate per batch and independent reductions
        // for the two halves to shorten the dependency chains.
        bool checkPrefix = true;
        if (words > batch) {
            const Vector first = from[0];
            const Vector expected = (first & ~clear) | storeGood;
            checkPrefix = isClean((expected ^ to[0]) | (first & loadBad));
        }
        while (checkPrefix && words >= batch) {
            Vector observed[2]{};
            Vector changed[2]{};
#pragma GCC unroll 8
            for (size_t i = 0; i < vectors; ++i) {
                const size_t half = i / (vectors / 2);
                const Vector value = from[i];
                observed[half] |= value;
                changed[half] |= to[i] ^ ((value & ~clear) | storeGood);
            }
            const Vector bad = (observed[0] | observed[1]) & loadBad;
            if (!isClean(changed[0] | changed[1] | bad)) { break; }
            words -= batch;
            to += vectors;
            from += vectors;
        }
    }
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
__attribute__((noinline)) inline void CopyRemainder(std::byte* dst, std::byte* src, size_t words, CopyRef copy,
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

__attribute__((target("avx512f"))) inline void CopyPairBatch(std::byte* dst, std::byte* src, CopyRef copy)
{
    constexpr size_t words = WideBatchBytes / sizeof(uintptr_t);
    constexpr size_t lanes = words / WideBatchVectors;
    const size_t remaining = VectorCopy<64>(dst, src, words, 2, 0, IsClean);
    if (UNLIKELY(remaining != 0)) {
        // The full batch is still untouched. Retry one vector at a time,
        // with scalar barriers for groups containing a bad color.
        CopyRemainder<2, 0>(dst, src, words, copy, Avx512<2, 0>, lanes, words);
    }
}
#endif

template<size_t stride, size_t ref>
ALWAYS_INLINE inline void Disjoint(std::byte* dst, std::byte* src, size_t words, CopyRef copy)
{
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
    const X86Simd simd = HostX86Simd();
    if (LIKELY(simd != X86Simd::NONE)) {
        const bool wide = simd == X86Simd::AVX512F;
        const size_t remaining = LIKELY(wide) ? Avx512<stride, ref>(dst, src, words) : Avx2<stride, ref>(dst, src, words);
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
