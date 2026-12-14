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

// stride and ref are in words. Both ranges are aligned and either disjoint or
// forward-overlapping (dst < src, distance % (stride * 8) == 0).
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

// Descending counterpart of Scalar for backward-overlapping ranges (dst > src).
inline void ScalarBackward(std::byte* dst, std::byte* src, size_t words, size_t stride, size_t ref, CopyRef copy)
{
    auto* to = reinterpret_cast<uintptr_t*>(dst);
    auto* from = reinterpret_cast<uintptr_t*>(src);
    for (size_t i = words; i > 0; i -= stride) {
        const size_t base = i - stride;
        copy(reinterpret_cast<zpointer*>(to + base + ref), reinterpret_cast<zpointer*>(from + base + ref));
        if (stride == 2) {
            const size_t primitive = base + 1 - ref;
            __atomic_store_n(to + primitive, __atomic_load_n(from + primitive, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
        }
    }
}

// Inline clean-color scalar fast path for short ranges and vector tails.
// Captures each source reference once before color testing so a concurrent
// store cannot slip past the barrier; only dirty slots invoke the slow CopyRef.
template<size_t stride, size_t ref, bool backward = false>
ALWAYS_INLINE inline void ScalarClean(std::byte* dst, std::byte* src, size_t words, CopyRef copy)
{
    const uintptr_t loadBad = ZPointerLoadBadMask;
    const uintptr_t storeBad = ZPointerStoreBadMask;
    const uintptr_t addrMask = ~(ZPointerAllMetadataMask | ZPointerReservedMask);
    const uintptr_t storeGood = ZPointerStoreGoodMask;
    auto* to = reinterpret_cast<uintptr_t*>(dst);
    auto* from = reinterpret_cast<uintptr_t*>(src);
    if constexpr (!backward) {
        for (size_t i = 0; i < words; i += stride) {
            const uintptr_t s = __atomic_load_n(from + i + ref, __ATOMIC_RELAXED);
            const uintptr_t d = __atomic_load_n(to + i + ref, __ATOMIC_RELAXED);
            if (UNLIKELY(((s & loadBad) | (d & storeBad)) != 0)) {
                copy(reinterpret_cast<zpointer*>(to + i + ref), reinterpret_cast<zpointer*>(from + i + ref));
            } else {
                __atomic_store_n(to + i + ref, (s & addrMask) | storeGood, __ATOMIC_RELAXED);
            }
            if constexpr (stride == 2) {
                const size_t primitive = i + 1 - ref;
                __atomic_store_n(to + primitive, __atomic_load_n(from + primitive, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
            }
        }
    } else {
        for (size_t i = words; i > 0; i -= stride) {
            const size_t base = i - stride;
            const uintptr_t s = __atomic_load_n(from + base + ref, __ATOMIC_RELAXED);
            const uintptr_t d = __atomic_load_n(to + base + ref, __ATOMIC_RELAXED);
            if (UNLIKELY(((s & loadBad) | (d & storeBad)) != 0)) {
                copy(reinterpret_cast<zpointer*>(to + base + ref), reinterpret_cast<zpointer*>(from + base + ref));
            } else {
                __atomic_store_n(to + base + ref, (s & addrMask) | storeGood, __ATOMIC_RELAXED);
            }
            if constexpr (stride == 2) {
                const size_t primitive = base + 1 - ref;
                __atomic_store_n(to + primitive, __atomic_load_n(from + primitive, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
            }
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

__attribute__((target("avx2"), always_inline)) inline bool IsCleanAvx2(const VectorType<32>::Type& bad)
{
    const auto bits = reinterpret_cast<__m256i>(bad);
    return _mm256_testz_si256(bits, bits) != 0;
}

constexpr size_t WideBatchVectors = 4;
constexpr size_t WideBatchBytes = WideBatchVectors * sizeof(VectorType<64>::Type);

template<size_t stride, size_t ref>
__attribute__((target("avx512f"), always_inline)) inline bool IsCleanAvx512(
    __m512i obs, __m512i prev, __m512i loadBad, __m512i storeBad)
{
    if constexpr (stride == 1) {
        const __mmask8 m1 = _mm512_test_epi64_mask(obs, loadBad);
        const __mmask8 m2 = _mm512_test_epi64_mask(prev, storeBad);
        return static_cast<__mmask8>(m1 | m2) == 0;
    } else {
        constexpr __mmask8 refMask = (ref == 0) ? __mmask8{0x55} : __mmask8{0xAA};
        const __mmask8 m1 = _mm512_mask_test_epi64_mask(refMask, obs, loadBad);
        const __mmask8 m2 = _mm512_mask_test_epi64_mask(refMask, prev, storeBad);
        return static_cast<__mmask8>(m1 | m2) == 0;
    }
}

template<size_t stride, size_t ref>
__attribute__((target("avx512f"), always_inline)) inline VectorType<64>::Type RecolorAvx512(
    __m512i v, __m512i addrMaskPair, __m512i storeGoodPair)
{
    // 0xEA = (A & B) | C where A=v, B=addrMaskPair, C=storeGoodPair.
    // On primitive lanes addrMaskPair is ~0 and storeGoodPair is 0, so a single
    // unmasked vpternlogq recolors reference lanes and leaves primitive lanes untouched.
    return reinterpret_cast<VectorType<64>::Type>(_mm512_ternarylogic_epi64(v, addrMaskPair, storeGoodPair, 0xEA));
}

template<size_t stride, size_t ref>
__attribute__((target("avx512f"), always_inline)) inline __m512i MakeAddrMaskPair512()
{
    constexpr long long kAddr = static_cast<long long>(~(ZPointerAllMetadataMask | ZPointerReservedMask));
    constexpr long long kKeep = static_cast<long long>(UINTPTR_MAX);
    if constexpr (stride == 1) {
        return _mm512_set1_epi64(kAddr);
    } else if constexpr (ref == 0) {
        return _mm512_set_epi64(kKeep, kAddr, kKeep, kAddr, kKeep, kAddr, kKeep, kAddr);
    } else {
        return _mm512_set_epi64(kAddr, kKeep, kAddr, kKeep, kAddr, kKeep, kAddr, kKeep);
    }
}

template<size_t stride, size_t ref>
__attribute__((target("avx512f"), always_inline)) inline __m512i MakeStoreGoodPair512(uintptr_t goodWord)
{
    const __m512i sgAll = _mm512_set1_epi64(static_cast<long long>(goodWord));
    if constexpr (stride == 1) {
        return sgAll;
    } else if constexpr (ref == 0) {
        return _mm512_unpacklo_epi64(sgAll, _mm512_setzero_si512());
    } else {
        return _mm512_unpacklo_epi64(_mm512_setzero_si512(), sgAll);
    }
}

template<size_t stride, size_t ref>
__attribute__((target("avx512f,avx2"), always_inline)) inline bool CopyOneYmm(
    std::byte* dst, std::byte* src, __m512i loadBad, __m512i storeBad,
    __m512i addrMaskPair, __m512i storeGoodPair)
{
    using Vec32 = VectorType<32>::Type;
    auto* f32 = reinterpret_cast<const volatile Vec32*>(src);
    auto* t32 = reinterpret_cast<volatile Vec32*>(dst);
    const __m256i c = reinterpret_cast<__m256i>(*f32);
    const __m256i d = reinterpret_cast<__m256i>(*t32);
    const __m256i bad = _mm256_or_si256(
        _mm256_and_si256(c, _mm512_castsi512_si256(loadBad)),
        _mm256_and_si256(d, _mm512_castsi512_si256(storeBad)));
    if constexpr (stride == 1) {
        if (UNLIKELY(_mm256_testz_si256(bad, bad) == 0)) { return false; }
    } else {
        const __m256i ref256 = (ref == 0)
            ? _mm256_set_epi64x(0, -1LL, 0, -1LL)
            : _mm256_set_epi64x(-1LL, 0, -1LL, 0);
        if (UNLIKELY(_mm256_testz_si256(bad, ref256) == 0)) { return false; }
    }
    *t32 = reinterpret_cast<Vec32>(_mm256_or_si256(
        _mm256_and_si256(c, _mm512_castsi512_si256(addrMaskPair)),
        _mm512_castsi512_si256(storeGoodPair)));
    return true;
}

template<size_t stride, size_t ref>
ALWAYS_INLINE inline bool CopyOneElementGpr(std::byte* dst, std::byte* src)
{
    auto* f = reinterpret_cast<uintptr_t*>(src);
    auto* t = reinterpret_cast<uintptr_t*>(dst);
    const uintptr_t s = __atomic_load_n(f + ref, __ATOMIC_RELAXED);
    const uintptr_t d = __atomic_load_n(t + ref, __ATOMIC_RELAXED);
    if (UNLIKELY(((s & ZPointerLoadBadMask) | (d & ZPointerStoreBadMask)) != 0)) { return false; }
    constexpr uintptr_t kAddrMask = ~(ZPointerAllMetadataMask | ZPointerReservedMask);
    if constexpr (stride == 2) {
        const uintptr_t p = __atomic_load_n(f + (1 - ref), __ATOMIC_RELAXED);
        __atomic_store_n(t + ref, (s & kAddrMask) | ZPointerStoreGoodMask, __ATOMIC_RELAXED);
        __atomic_store_n(t + (1 - ref), p, __ATOMIC_RELAXED);
    } else {
        __atomic_store_n(t, (s & kAddrMask) | ZPointerStoreGoodMask, __ATOMIC_RELAXED);
    }
    return true;
}

// zBarrierSetAssembler_x86.cpp:635-946. The volatile access captures each
// vector once. AVX-512 opmask restricts testing to reference lanes without
// unpacking loadBad/storeBad, balanced 3-input OR trees shorten the predicate
// chain, and pre-paired masks recolor each vector in one vpternlogq.
template<size_t stride, size_t ref, bool backward = false>
__attribute__((target("avx512f"), always_inline)) inline size_t VectorCopyAvx512(
    std::byte* dst, std::byte* src, size_t words)
{
    using Vector = VectorType<64>::Type;
    constexpr size_t lanes = 8;
    constexpr size_t vectors = WideBatchVectors;
    constexpr size_t batch = vectors * lanes;
    const __m512i loadBad = _mm512_set1_epi64(static_cast<long long>(ZPointerLoadBadMask));
    const __m512i storeBad = _mm512_set1_epi64(static_cast<long long>(ZPointerStoreBadMask));
    const __m512i addrMaskPair = MakeAddrMaskPair512<stride, ref>();
    const __m512i storeGoodPair = MakeStoreGoodPair512<stride, ref>(ZPointerStoreGoodMask);

    const volatile Vector* from = reinterpret_cast<const volatile Vector*>(src);
    volatile Vector* to = reinterpret_cast<volatile Vector*>(dst);
    while (words >= batch) {
        const volatile Vector* f = backward ? reinterpret_cast<const volatile Vector*>(src + (words - batch) * sizeof(uintptr_t)) : from;
        volatile Vector* t = backward ? reinterpret_cast<volatile Vector*>(dst + (words - batch) * sizeof(uintptr_t)) : to;
        const __m512i c0 = reinterpret_cast<__m512i>(f[0]);
        const __m512i d0 = reinterpret_cast<__m512i>(t[0]);
        const __m512i c1 = reinterpret_cast<__m512i>(f[1]);
        const __m512i d1 = reinterpret_cast<__m512i>(t[1]);
        const __m512i c2 = reinterpret_cast<__m512i>(f[2]);
        const __m512i d2 = reinterpret_cast<__m512i>(t[2]);
        const __m512i c3 = reinterpret_cast<__m512i>(f[3]);
        const __m512i d3 = reinterpret_cast<__m512i>(t[3]);

        const __m512i obs = _mm512_or_si512(_mm512_ternarylogic_epi64(c0, c1, c2, 0xFE), c3);
        const __m512i prev = _mm512_or_si512(_mm512_ternarylogic_epi64(d0, d1, d2, 0xFE), d3);

        const bool clean = IsCleanAvx512<stride, ref>(obs, prev, loadBad, storeBad);
        if (UNLIKELY(!clean)) { return words; }

        t[0] = RecolorAvx512<stride, ref>(c0, addrMaskPair, storeGoodPair);
        t[1] = RecolorAvx512<stride, ref>(c1, addrMaskPair, storeGoodPair);
        t[2] = RecolorAvx512<stride, ref>(c2, addrMaskPair, storeGoodPair);
        t[3] = RecolorAvx512<stride, ref>(c3, addrMaskPair, storeGoodPair);
        words -= batch;
        if constexpr (!backward) {
            to += vectors;
            from += vectors;
        }
    }
    while (words >= lanes) {
        const volatile Vector* f = backward ? reinterpret_cast<const volatile Vector*>(src + (words - lanes) * sizeof(uintptr_t)) : from;
        volatile Vector* t = backward ? reinterpret_cast<volatile Vector*>(dst + (words - lanes) * sizeof(uintptr_t)) : to;
        const __m512i captured = reinterpret_cast<__m512i>(*f);
        const __m512i prev = reinterpret_cast<__m512i>(*t);
        const bool clean = IsCleanAvx512<stride, ref>(captured, prev, loadBad, storeBad);
        if (UNLIKELY(!clean)) { break; }
        *t = RecolorAvx512<stride, ref>(captured, addrMaskPair, storeGoodPair);
        words -= lanes;
        if constexpr (!backward) {
            ++from;
            ++to;
        }
    }
    return words;
}

// zBarrierSetAssembler_x86.cpp:635-946. AVX2 path with 4-vector balanced tree.
template<size_t stride, size_t ref, bool backward = false>
__attribute__((target("avx2"), always_inline)) inline size_t VectorCopyAvx2(
    std::byte* dst, std::byte* src, size_t words)
{
    using Vector = VectorType<32>::Type;
    constexpr size_t lanes = 4;
    constexpr size_t vectors = 4;
    constexpr size_t batch = vectors * lanes;
    const uintptr_t even = ref == 0 ? UINTPTR_MAX : 0;
    const uintptr_t odd = stride == 1 || ref == 1 ? UINTPTR_MAX : 0;
    const Vector refs = {even, odd, even, odd};
    const Vector loadBad = refs & ZPointerLoadBadMask;
    const Vector storeBad = refs & ZPointerStoreBadMask;
    const Vector clear = refs & (ZPointerAllMetadataMask | ZPointerReservedMask);
    const Vector storeGood = refs & ZPointerStoreGoodMask;
    const volatile Vector* from = reinterpret_cast<const volatile Vector*>(src);
    volatile Vector* to = reinterpret_cast<volatile Vector*>(dst);
    while (words >= batch) {
        const volatile Vector* f = backward ? reinterpret_cast<const volatile Vector*>(src + (words - batch) * sizeof(uintptr_t)) : from;
        volatile Vector* t = backward ? reinterpret_cast<volatile Vector*>(dst + (words - batch) * sizeof(uintptr_t)) : to;
        const Vector c0 = f[0];
        const Vector d0 = t[0];
        const Vector c1 = f[1];
        const Vector d1 = t[1];
        const Vector c2 = f[2];
        const Vector d2 = t[2];
        const Vector c3 = f[3];
        const Vector d3 = t[3];
        const Vector obs = (c0 | c1) | (c2 | c3);
        const Vector prev = (d0 | d1) | (d2 | d3);
        if (UNLIKELY(!IsCleanAvx2((obs & loadBad) | (prev & storeBad)))) { return words; }
        t[0] = (c0 & ~clear) | storeGood;
        t[1] = (c1 & ~clear) | storeGood;
        t[2] = (c2 & ~clear) | storeGood;
        t[3] = (c3 & ~clear) | storeGood;
        words -= batch;
        if constexpr (!backward) {
            to += vectors;
            from += vectors;
        }
    }
    while (words >= lanes) {
        const volatile Vector* f = backward ? reinterpret_cast<const volatile Vector*>(src + (words - lanes) * sizeof(uintptr_t)) : from;
        volatile Vector* t = backward ? reinterpret_cast<volatile Vector*>(dst + (words - lanes) * sizeof(uintptr_t)) : to;
        const Vector captured = *f;
        const Vector bad = (captured & loadBad) | (*t & storeBad);
        if (UNLIKELY(!IsCleanAvx2(bad))) { break; }
        *t = (captured & ~clear) | storeGood;
        words -= lanes;
        if constexpr (!backward) {
            ++from;
            ++to;
        }
    }
    return words;
}

template<size_t stride, size_t ref>
__attribute__((target("avx512f"))) inline size_t Avx512(std::byte* dst, std::byte* src, size_t words)
{
    return VectorCopyAvx512<stride, ref, false>(dst, src, words);
}

template<size_t stride, size_t ref>
__attribute__((target("avx512f"))) inline size_t Avx512Backward(std::byte* dst, std::byte* src, size_t words)
{
    return VectorCopyAvx512<stride, ref, true>(dst, src, words);
}

template<size_t stride, size_t ref>
__attribute__((target("avx2"))) inline size_t Avx2(std::byte* dst, std::byte* src, size_t words)
{
    return VectorCopyAvx2<stride, ref, false>(dst, src, words);
}

template<size_t stride, size_t ref>
__attribute__((target("avx2"))) inline size_t Avx2Backward(std::byte* dst, std::byte* src, size_t words)
{
    return VectorCopyAvx2<stride, ref, true>(dst, src, words);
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

template<size_t stride, size_t ref>
__attribute__((noinline)) inline void CopyRemainderBackward(std::byte* dst, std::byte* src, size_t words, CopyRef copy,
                                                            VectorKernel kernel, size_t lanes, size_t batch)
{
    while (words != 0) {
        const size_t rejected = std::min(words, words >= batch ? batch : lanes);
        size_t pos = words;
        size_t left = rejected;
        while (left != 0) {
            const size_t count = std::min(lanes, left);
            pos -= count;
            left -= count;
            std::byte* d = dst + pos * sizeof(uintptr_t);
            std::byte* s = src + pos * sizeof(uintptr_t);
            if (count < lanes || kernel(d, s, count) != 0) {
                ScalarBackward(d, s, count, stride, ref, copy);
            }
        }
        words -= rejected;
        if (words == 0) { return; }
        words = kernel(dst, src, words);
    }
}

// Cold tail/remainder handlers kept out-of-line so Avx512Entry and Avx2Entry
// have zero non-tail calls, zero callee-saved register spills, and zero stack frame.
template<size_t stride, size_t ref, bool backward>
__attribute__((noinline)) inline void Avx512Fallback(
    std::byte* dst, std::byte* src, size_t words, CopyRef copy)
{
    if (LIKELY(words < 8)) {
        ScalarClean<stride, ref, backward>(dst, src, words, copy);
        return;
    }
    if constexpr (!backward) {
        CopyRemainder<stride, ref>(dst, src, words, copy,
                                   Avx512<stride, ref>, 8, WideBatchVectors * 8);
    } else {
        CopyRemainderBackward<stride, ref>(dst, src, words, copy,
                                           Avx512Backward<stride, ref>, 8, WideBatchVectors * 8);
    }
}

template<size_t stride, size_t ref, bool backward>
__attribute__((noinline)) inline void Avx2Fallback(
    std::byte* dst, std::byte* src, size_t words, CopyRef copy)
{
    if (LIKELY(words < 4)) {
        ScalarClean<stride, ref, backward>(dst, src, words, copy);
        return;
    }
    if constexpr (!backward) {
        CopyRemainder<stride, ref>(dst, src, words, copy,
                                   Avx2<stride, ref>, 4, 16);
    } else {
        CopyRemainderBackward<stride, ref>(dst, src, words, copy,
                                           Avx2Backward<stride, ref>, 4, 16);
    }
}

template<size_t stride, size_t ref, bool backward>
__attribute__((target("avx512f,avx2"), noinline)) inline void Avx512Entry(
    std::byte* dst, std::byte* src, size_t words, CopyRef copy);

// Handle word-aligned (+8 mod 16) pair arrays by peeling the single leading word
// so the interior (words - 2) is 16-byte aligned with flipped reference lane (1 - ref),
// then copying the single trailing word in ascending order (safe for forward overlap too).
template<size_t ref>
__attribute__((noinline)) inline void Avx512PairOdd8(
    std::byte* dst, std::byte* src, size_t words, CopyRef copy)
{
    auto* f = reinterpret_cast<uintptr_t*>(src);
    auto* t = reinterpret_cast<uintptr_t*>(dst);
    if constexpr (ref == 0) {
        const bool ok = CopyOneElementGpr<1, 0>(dst, src);
        if (UNLIKELY(!ok)) {
            return Avx512Fallback<2, 0, false>(dst, src, words, copy);
        }
        Avx512Entry<2, 1, false>(dst + sizeof(uintptr_t), src + sizeof(uintptr_t), words - 2, copy);
        __atomic_store_n(t + words - 1, __atomic_load_n(f + words - 1, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
    } else {
        __atomic_store_n(t, __atomic_load_n(f, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
        Avx512Entry<2, 0, false>(dst + sizeof(uintptr_t), src + sizeof(uintptr_t), words - 2, copy);
        std::byte* lastDst = dst + (words - 1) * sizeof(uintptr_t);
        std::byte* lastSrc = src + (words - 1) * sizeof(uintptr_t);
        const bool ok = CopyOneElementGpr<1, 0>(lastDst, lastSrc);
        if (UNLIKELY(!ok)) {
            copy(reinterpret_cast<zpointer*>(lastDst), reinterpret_cast<zpointer*>(lastSrc));
        }
    }
}

// Self-contained tail-callable AVX-512 entry point:
// 1. Aligns dst to a 32-byte boundary (peeling 8B/16B as needed) so 512-bit stores/loads
//    never straddle 32-byte/64-byte boundaries on double-pumped AVX-512 CPUs.
// 2. Runs 4-vector (256B) + 1-vector (64B) ZMM loops, then inline 32B YMM + 16B/8B GPR clean tails.
// 3. Zero non-tail calls on the clean path -> minimal spills; dirty colors tail-call Fallback.
template<size_t stride, size_t ref, bool backward>
__attribute__((target("avx512f,avx2"), noinline)) inline void Avx512Entry(
    std::byte* dst, std::byte* src, size_t words, CopyRef copy)
{
    if (UNLIKELY(words < 8)) {
        return Avx512Fallback<stride, ref, backward>(dst, src, words, copy);
    }

    // Peel head elements to 32-byte align dst (eliminates 32B/64B split penalty
    // for MArray payloads across all 8-byte alignments mod 64). Keep mask loads inside
    // the peel so the already-aligned path broadcasts masks directly from memory
    // without GPR-to-ZMM cross-domain latency or callee-saved register spills.
    if constexpr (!backward) {
        const uintptr_t dstAddr = reinterpret_cast<uintptr_t>(dst);
        if constexpr (stride == 1) {
            if (UNLIKELY((dstAddr & 8u) != 0)) {
                const bool ok = CopyOneElementGpr<1, 0>(dst, src);
                if (UNLIKELY(!ok)) { return Avx512Fallback<1, 0, false>(dst, src, words, copy); }
                dst += 8; src += 8; words -= 1;
            }
            if ((reinterpret_cast<uintptr_t>(dst) & 16u) != 0 && words >= 10) {
                const bool ok0 = CopyOneElementGpr<1, 0>(dst, src);
                if (UNLIKELY(!ok0)) { return Avx512Fallback<1, 0, false>(dst, src, words, copy); }
                const bool ok1 = CopyOneElementGpr<1, 0>(dst + 8, src + 8);
                if (UNLIKELY(!ok1)) { return Avx512Fallback<1, 0, false>(dst + 8, src + 8, words - 1, copy); }
                dst += 16; src += 16; words -= 2;
            }
        } else {
            if ((dstAddr & 8u) != 0 && words >= 10) {
                return Avx512PairOdd8<ref>(dst, src, words, copy);
            }
            if ((dstAddr & 31u) == 16u && words >= 10) {
                const bool ok = CopyOneElementGpr<2, ref>(dst, src);
                if (UNLIKELY(!ok)) { return Avx512Fallback<2, ref, false>(dst, src, words, copy); }
                dst += 16; src += 16; words -= 2;
            }
        }
    }

    const __m512i loadBad = _mm512_set1_epi64(static_cast<long long>(ZPointerLoadBadMask));
    const __m512i storeBad = _mm512_set1_epi64(static_cast<long long>(ZPointerStoreBadMask));
    const __m512i addrMaskPair = MakeAddrMaskPair512<stride, ref>();
    const __m512i storeGoodPair = MakeStoreGoodPair512<stride, ref>(ZPointerStoreGoodMask);

    // Optional 32B YMM peel to reach full 64-byte cache-line alignment for larger arrays
    // (avoids 64B split overhead across 32KB+ L1/L2 copies without adding latency to tiny copies).
    if constexpr (!backward) {
        if (words >= 128 && (reinterpret_cast<uintptr_t>(dst) & 63u) == 32u) {
            const bool ok = CopyOneYmm<stride, ref>(dst, src, loadBad, storeBad, addrMaskPair, storeGoodPair);
            if (UNLIKELY(!ok)) { return Avx512Fallback<stride, ref, false>(dst, src, words, copy); }
            dst += 32; src += 32; words -= 4;
        }
    }

    using Vector = VectorType<64>::Type;
    constexpr size_t lanes = 8;
    constexpr size_t vectors = WideBatchVectors;
    constexpr size_t batch = vectors * lanes;

    while (words >= batch) {
        const volatile Vector* f = reinterpret_cast<const volatile Vector*>(
            backward ? src + (words - batch) * sizeof(uintptr_t) : src);
        volatile Vector* t = reinterpret_cast<volatile Vector*>(
            backward ? dst + (words - batch) * sizeof(uintptr_t) : dst);
        const __m512i c0 = reinterpret_cast<__m512i>(f[0]);
        const __m512i d0 = reinterpret_cast<__m512i>(t[0]);
        const __m512i c1 = reinterpret_cast<__m512i>(f[1]);
        const __m512i d1 = reinterpret_cast<__m512i>(t[1]);
        const __m512i c2 = reinterpret_cast<__m512i>(f[2]);
        const __m512i d2 = reinterpret_cast<__m512i>(t[2]);
        const __m512i c3 = reinterpret_cast<__m512i>(f[3]);
        const __m512i d3 = reinterpret_cast<__m512i>(t[3]);

        const __m512i obs = _mm512_or_si512(_mm512_ternarylogic_epi64(c0, c1, c2, 0xFE), c3);
        const __m512i prev = _mm512_or_si512(_mm512_ternarylogic_epi64(d0, d1, d2, 0xFE), d3);
        const bool clean = IsCleanAvx512<stride, ref>(obs, prev, loadBad, storeBad);
        if (UNLIKELY(!clean)) {
            return Avx512Fallback<stride, ref, backward>(dst, src, words, copy);
        }
        t[0] = RecolorAvx512<stride, ref>(c0, addrMaskPair, storeGoodPair);
        t[1] = RecolorAvx512<stride, ref>(c1, addrMaskPair, storeGoodPair);
        t[2] = RecolorAvx512<stride, ref>(c2, addrMaskPair, storeGoodPair);
        t[3] = RecolorAvx512<stride, ref>(c3, addrMaskPair, storeGoodPair);
        words -= batch;
        if constexpr (!backward) {
            dst += batch * sizeof(uintptr_t);
            src += batch * sizeof(uintptr_t);
        }
    }
    while (words >= lanes) {
        const volatile Vector* f = reinterpret_cast<const volatile Vector*>(
            backward ? src + (words - lanes) * sizeof(uintptr_t) : src);
        volatile Vector* t = reinterpret_cast<volatile Vector*>(
            backward ? dst + (words - lanes) * sizeof(uintptr_t) : dst);
        const __m512i captured = reinterpret_cast<__m512i>(*f);
        const __m512i prev = reinterpret_cast<__m512i>(*t);
        const bool clean = IsCleanAvx512<stride, ref>(captured, prev, loadBad, storeBad);
        if (UNLIKELY(!clean)) {
            return Avx512Fallback<stride, ref, backward>(dst, src, words, copy);
        }
        *t = RecolorAvx512<stride, ref>(captured, addrMaskPair, storeGoodPair);
        words -= lanes;
        if constexpr (!backward) {
            dst += lanes * sizeof(uintptr_t);
            src += lanes * sizeof(uintptr_t);
        }
    }
    if (LIKELY(words == 0)) { return; }

    // Inline clean tail (< 8 words): 32B YMM + GPR elements without leaving the fast path.
    if (words >= 4) {
        std::byte* d = backward ? dst + (words - 4) * sizeof(uintptr_t) : dst;
        std::byte* s = backward ? src + (words - 4) * sizeof(uintptr_t) : src;
        const bool ok = CopyOneYmm<stride, ref>(d, s, loadBad, storeBad, addrMaskPair, storeGoodPair);
        if (UNLIKELY(!ok)) {
            return Avx512Fallback<stride, ref, backward>(dst, src, words, copy);
        }
        words -= 4;
        if constexpr (!backward) { dst += 32; src += 32; }
    }
    while (words >= stride) {
        std::byte* d = backward ? dst + (words - stride) * sizeof(uintptr_t) : dst;
        std::byte* s = backward ? src + (words - stride) * sizeof(uintptr_t) : src;
        const bool ok = CopyOneElementGpr<stride, ref>(d, s);
        if (UNLIKELY(!ok)) {
            return Avx512Fallback<stride, ref, backward>(dst, src, words, copy);
        }
        words -= stride;
        if constexpr (!backward) { dst += stride * 8; src += stride * 8; }
    }
}

template<size_t stride, size_t ref, bool backward>
__attribute__((target("avx2"), noinline)) inline void Avx2Entry(
    std::byte* dst, std::byte* src, size_t words, CopyRef copy)
{
    if (UNLIKELY(words < 4)) {
        return Avx2Fallback<stride, ref, backward>(dst, src, words, copy);
    }
    if constexpr (!backward && stride == 2) {
        if ((reinterpret_cast<uintptr_t>(dst) & 31u) == 16u && words >= 6) {
            const bool ok = CopyOneElementGpr<2, ref>(dst, src);
            if (UNLIKELY(!ok)) { return Avx2Fallback<2, ref, false>(dst, src, words, copy); }
            dst += 16; src += 16; words -= 2;
        }
    }
    const size_t remaining = VectorCopyAvx2<stride, ref, backward>(dst, src, words);
    if (LIKELY(remaining == 0)) { return; }
    if constexpr (!backward) {
        const size_t copied = (words - remaining) * sizeof(uintptr_t);
        if (LIKELY(remaining < 4)) {
            std::byte* td = dst + copied;
            std::byte* ts = src + copied;
            size_t rem = remaining;
            while (rem >= stride) {
                const bool ok = CopyOneElementGpr<stride, ref>(td, ts);
                if (UNLIKELY(!ok)) { return Avx2Fallback<stride, ref, false>(td, ts, rem, copy); }
                td += stride * 8; ts += stride * 8; rem -= stride;
            }
            return;
        }
        return Avx2Fallback<stride, ref, false>(dst + copied, src + copied, remaining, copy);
    } else {
        return Avx2Fallback<stride, ref, true>(dst, src, remaining, copy);
    }
}

template<size_t stride, size_t ref, bool backward>
__attribute__((noinline)) inline void DispatchSlow(
    std::byte* dst, std::byte* src, size_t words, CopyRef copy)
{
    const X86Simd simd = HostX86Simd();
    if (simd == X86Simd::AVX512F) {
        return Avx512Entry<stride, ref, backward>(dst, src, words, copy);
    }
    if (simd == X86Simd::AVX2) {
        return Avx2Entry<stride, ref, backward>(dst, src, words, copy);
    }
    ScalarClean<stride, ref, backward>(dst, src, words, copy);
}
#endif

template<size_t stride, size_t ref>
ALWAYS_INLINE inline void Disjoint(std::byte* dst, std::byte* src, size_t words, CopyRef copy)
{
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
    const uint8_t cached = __atomic_load_n(&gHostX86SimdCache, __ATOMIC_RELAXED);
    if (LIKELY(cached == static_cast<uint8_t>(X86Simd::AVX512F) + 1u)) {
        return Avx512Entry<stride, ref, false>(dst, src, words, copy);
    }
    if (LIKELY(cached == static_cast<uint8_t>(X86Simd::AVX2) + 1u)) {
        return Avx2Entry<stride, ref, false>(dst, src, words, copy);
    }
    return DispatchSlow<stride, ref, false>(dst, src, words, copy);
#else
    ScalarClean<stride, ref, false>(dst, src, words, copy);
#endif
}

template<size_t stride, size_t ref>
ALWAYS_INLINE inline void Backward(std::byte* dst, std::byte* src, size_t words, CopyRef copy)
{
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
    const uint8_t cached = __atomic_load_n(&gHostX86SimdCache, __ATOMIC_RELAXED);
    if (LIKELY(cached == static_cast<uint8_t>(X86Simd::AVX512F) + 1u)) {
        return Avx512Entry<stride, ref, true>(dst, src, words, copy);
    }
    if (LIKELY(cached == static_cast<uint8_t>(X86Simd::AVX2) + 1u)) {
        return Avx2Entry<stride, ref, true>(dst, src, words, copy);
    }
    return DispatchSlow<stride, ref, true>(dst, src, words, copy);
#else
    ScalarClean<stride, ref, true>(dst, src, words, copy);
#endif
}

ALWAYS_INLINE inline void DisjointPairs(std::byte* dst, std::byte* src, size_t words, size_t ref, CopyRef copy)
{
    if (ref == 0) {
        Disjoint<2, 0>(dst, src, words, copy);
    } else {
        Disjoint<2, 1>(dst, src, words, copy);
    }
}

ALWAYS_INLINE inline void BackwardPairs(std::byte* dst, std::byte* src, size_t words, size_t ref, CopyRef copy)
{
    if (ref == 0) {
        Backward<2, 0>(dst, src, words, copy);
    } else {
        Backward<2, 1>(dst, src, words, copy);
    }
}
} // namespace MapleRuntime::ZArrayCopy
#endif
