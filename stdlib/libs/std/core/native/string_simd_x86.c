/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 */

#include "core.h"

#if defined(__x86_64__)
#include <cpuid.h>
#include <immintrin.h>
#include <stdatomic.h>

// Check both CPU and OS support without depending on compiler-rt CPU dispatch.
__attribute__((target("xsave")))
static bool HasAvx2(void)
{
    unsigned int eax, ebx, ecx, edx;
    const unsigned int avxState = bit_AVX | bit_OSXSAVE;
    if (!__get_cpuid(1, &eax, &ebx, &ecx, &edx) || (ecx & avxState) != avxState) {
        return false;
    }
    // XCR0 must enable both XMM and YMM state before any AVX instruction.
    return (_xgetbv(0) & 6) == 6 && __get_cpuid_count(7, 0, &eax, &ebx, &ecx, &edx) && (ebx & bit_AVX2);
}

bool CJ_CORE_CanUseSIMD(void)
{
    static atomic_int supported = -1;
    int result = atomic_load_explicit(&supported, memory_order_relaxed);
    if (result < 0) {
        result = HasAvx2();
        atomic_store_explicit(&supported, result, memory_order_relaxed);
    }
    return result != 0;
}
#else
bool CJ_CORE_CanUseSIMD(void)
{
    return false;
}
#endif
