// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

// Self-contained, header-only Annex-K subset replacing libboundscheck.
// Implements the exact *_s routines used by cangjie_runtime and stdlib C FFI
// with strict bounds validation, overlap detection, NUL-termination, and
// DSE-resistant memset_s, avoiding any external libboundscheck runtime link.

#ifndef CANGJIE_BASE_SECUREC_H
#define CANGJIE_BASE_SECUREC_H

#include <errno.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef EOK
#define EOK 0
#endif

#ifndef EINVAL
#define EINVAL 22
#endif

#ifndef EINVAL_AND_RESET
#define EINVAL_AND_RESET 150
#endif

#ifndef ERANGE
#define ERANGE 34
#endif

#ifndef ERANGE_AND_RESET
#define ERANGE_AND_RESET 162
#endif

#ifndef EOVERLAP_AND_RESET
#define EOVERLAP_AND_RESET 182
#endif

#ifndef SECUREC_MEM_MAX_LEN
#define SECUREC_MEM_MAX_LEN 0x7fffffffUL
#endif

#ifndef SECUREC_STRING_MAX_LEN
#define SECUREC_STRING_MAX_LEN 0x7fffffffUL
#endif

#if !defined(_WIN32) && !defined(_ERRNO_T_DEFINED) && !defined(__errno_t_defined) && !defined(_ERRNO_T) && \
    !defined(__STDC_LIB_EXT1__)
#define _ERRNO_T_DEFINED
#define __errno_t_defined
#define _ERRNO_T
typedef int errno_t;
#endif

#if defined(__GNUC__) || defined(__clang__)
#define CJ_SECUREC_PRINTF_ATTR(fmtIdx, argIdx) __attribute__((format(printf, fmtIdx, argIdx)))
#define CJ_SECUREC_SCANF_ATTR(fmtIdx, argIdx) __attribute__((format(scanf, fmtIdx, argIdx)))
#else
#define CJ_SECUREC_PRINTF_ATTR(fmtIdx, argIdx)
#define CJ_SECUREC_SCANF_ATTR(fmtIdx, argIdx)
#endif

#ifdef __cplusplus
extern "C" {
#endif

static inline void cj_securec_volatile_fill(void* dest, int c, size_t count)
{
    if (count == 0) {
        return;
    }
    /* Volatile function pointer prevents Dead Store Elimination (DSE) while
       preserving libc's vectorized memset implementation. */
    void* (*const volatile memsetFn)(void*, int, size_t) = memset;
    (void)memsetFn(dest, c, count);
}

static inline int cj_securec_regions_overlap(const void* a, size_t aLen, const void* b, size_t bLen)
{
    if (aLen == 0 || bLen == 0) {
        return 0;
    }
    uintptr_t aAddr = (uintptr_t)a;
    uintptr_t bAddr = (uintptr_t)b;
    if (aAddr < bAddr) {
        return (bAddr - aAddr) < aLen;
    }
    if (bAddr < aAddr) {
        return (aAddr - bAddr) < bLen;
    }
    return 1;
}

static inline errno_t cj_securec_memset_s(void* dest, size_t destMax, int c, size_t count)
{
    if (destMax > SECUREC_MEM_MAX_LEN) {
        return ERANGE;
    }
    if (dest == NULL) {
        return EINVAL;
    }
    if (count > destMax) {
        if (destMax == 0) {
            return ERANGE;
        }
        cj_securec_volatile_fill(dest, c, destMax);
        return ERANGE_AND_RESET;
    }
    cj_securec_volatile_fill(dest, c, count);
    return EOK;
}

static inline errno_t cj_securec_memcpy_s(void* dest, size_t destMax, const void* src, size_t count)
{
    if (destMax == 0 || destMax > SECUREC_MEM_MAX_LEN) {
        return ERANGE;
    }
    if (dest == NULL) {
        return EINVAL;
    }
    if (src == NULL) {
        cj_securec_volatile_fill(dest, 0, destMax);
        return EINVAL_AND_RESET;
    }
    if (count > destMax) {
        cj_securec_volatile_fill(dest, 0, destMax);
        return ERANGE_AND_RESET;
    }
    if (count == 0) {
        return EOK;
    }
    if (dest == src) {
        return EOK;
    }
    if (cj_securec_regions_overlap(dest, count, src, count)) {
        cj_securec_volatile_fill(dest, 0, destMax);
        return EOVERLAP_AND_RESET;
    }
    (void)memcpy(dest, src, count);
    return EOK;
}

static inline errno_t cj_securec_memmove_s(void* dest, size_t destMax, const void* src, size_t count)
{
    if (destMax == 0 || destMax > SECUREC_MEM_MAX_LEN) {
        return ERANGE;
    }
    if (dest == NULL) {
        return EINVAL;
    }
    if (src == NULL) {
        cj_securec_volatile_fill(dest, 0, destMax);
        return EINVAL_AND_RESET;
    }
    if (count > destMax) {
        cj_securec_volatile_fill(dest, 0, destMax);
        return ERANGE_AND_RESET;
    }
    if (count > 0) {
        (void)memmove(dest, src, count);
    }
    return EOK;
}

static inline size_t cj_securec_strnlen(const char* s, size_t maxLen)
{
    size_t len = 0;
    while (len < maxLen && s[len] != '\0') {
        ++len;
    }
    return len;
}

static inline errno_t cj_securec_strcpy_s(char* strDest, size_t destMax, const char* strSrc)
{
    if (destMax == 0 || destMax > SECUREC_STRING_MAX_LEN) {
        return ERANGE;
    }
    if (strDest == NULL) {
        return EINVAL;
    }
    if (strSrc == NULL) {
        strDest[0] = '\0';
        return EINVAL_AND_RESET;
    }
    size_t srcLen = cj_securec_strnlen(strSrc, destMax);
    if (srcLen >= destMax) {
        strDest[0] = '\0';
        return ERANGE_AND_RESET;
    }
    if (strDest == strSrc) {
        return EOK;
    }
    if (cj_securec_regions_overlap(strDest, srcLen + 1, strSrc, srcLen + 1)) {
        strDest[0] = '\0';
        return EOVERLAP_AND_RESET;
    }
    (void)memcpy(strDest, strSrc, srcLen + 1);
    return EOK;
}

static inline errno_t cj_securec_strncpy_s(char* strDest, size_t destMax, const char* strSrc, size_t count)
{
    if (destMax == 0 || destMax > SECUREC_STRING_MAX_LEN) {
        return ERANGE;
    }
    if (strDest == NULL) {
        return EINVAL;
    }
    if (strSrc == NULL) {
        strDest[0] = '\0';
        return EINVAL_AND_RESET;
    }
    if (count > SECUREC_STRING_MAX_LEN) {
        strDest[0] = '\0';
        return ERANGE_AND_RESET;
    }
    size_t scanLimit = count < destMax ? count : destMax;
    size_t copyLen = cj_securec_strnlen(strSrc, scanLimit);
    if (copyLen >= destMax) {
        strDest[0] = '\0';
        return ERANGE_AND_RESET;
    }
    if (strDest == strSrc) {
        strDest[copyLen] = '\0';
        return EOK;
    }
    if (copyLen > 0 && cj_securec_regions_overlap(strDest, copyLen + 1, strSrc, copyLen)) {
        strDest[0] = '\0';
        return EOVERLAP_AND_RESET;
    }
    if (copyLen > 0) {
        (void)memcpy(strDest, strSrc, copyLen);
    }
    strDest[copyLen] = '\0';
    return EOK;
}

static inline errno_t cj_securec_strcat_s(char* strDest, size_t destMax, const char* strSrc)
{
    if (destMax == 0 || destMax > SECUREC_STRING_MAX_LEN) {
        return ERANGE;
    }
    if (strDest == NULL) {
        return EINVAL;
    }
    if (strSrc == NULL) {
        strDest[0] = '\0';
        return EINVAL_AND_RESET;
    }
    size_t destLen = cj_securec_strnlen(strDest, destMax);
    if (destLen >= destMax) {
        strDest[0] = '\0';
        return EINVAL_AND_RESET;
    }
    size_t avail = destMax - destLen;
    size_t srcLen = cj_securec_strnlen(strSrc, avail);
    if (srcLen >= avail) {
        strDest[0] = '\0';
        return ERANGE_AND_RESET;
    }
    if (cj_securec_regions_overlap(strDest, destLen + srcLen + 1, strSrc, srcLen + 1)) {
        strDest[0] = '\0';
        return EOVERLAP_AND_RESET;
    }
    (void)memcpy(strDest + destLen, strSrc, srcLen + 1);
    return EOK;
}

static inline errno_t cj_securec_strncat_s(char* strDest, size_t destMax, const char* strSrc, size_t count)
{
    if (destMax == 0 || destMax > SECUREC_STRING_MAX_LEN) {
        return ERANGE;
    }
    if (strDest == NULL) {
        return EINVAL;
    }
    if (strSrc == NULL) {
        strDest[0] = '\0';
        return EINVAL_AND_RESET;
    }
    if (count > SECUREC_STRING_MAX_LEN) {
        strDest[0] = '\0';
        return ERANGE_AND_RESET;
    }
    size_t destLen = cj_securec_strnlen(strDest, destMax);
    if (destLen >= destMax) {
        strDest[0] = '\0';
        return EINVAL_AND_RESET;
    }
    size_t avail = destMax - destLen;
    size_t scanLimit = count < avail ? count : avail;
    size_t copyLen = cj_securec_strnlen(strSrc, scanLimit);
    if (copyLen >= avail) {
        strDest[0] = '\0';
        return ERANGE_AND_RESET;
    }
    if (copyLen > 0 && cj_securec_regions_overlap(strDest, destLen + copyLen + 1, strSrc, copyLen)) {
        strDest[0] = '\0';
        return EOVERLAP_AND_RESET;
    }
    if (copyLen > 0) {
        (void)memcpy(strDest + destLen, strSrc, copyLen);
    }
    strDest[destLen + copyLen] = '\0';
    return EOK;
}

static inline CJ_SECUREC_PRINTF_ATTR(3, 0) int cj_securec_vsprintf_s(
    char* strDest, size_t destMax, const char* format, va_list argList)
{
    if (strDest == NULL || destMax == 0 || destMax > SECUREC_STRING_MAX_LEN) {
        return -1;
    }
    if (format == NULL) {
        strDest[0] = '\0';
        return -1;
    }
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
#endif
    int ret = vsnprintf(strDest, destMax, format, argList);
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif
    if (ret < 0 || (size_t)ret >= destMax) {
        strDest[0] = '\0';
        return -1;
    }
    return ret;
}

static inline CJ_SECUREC_PRINTF_ATTR(3, 4) int cj_securec_sprintf_s(
    char* strDest, size_t destMax, const char* format, ...)
{
    va_list argList;
    va_start(argList, format);
    int ret = cj_securec_vsprintf_s(strDest, destMax, format, argList);
    va_end(argList);
    return ret;
}

static inline CJ_SECUREC_PRINTF_ATTR(4, 0) int cj_securec_vsnprintf_s(
    char* strDest, size_t destMax, size_t count, const char* format, va_list argList)
{
    if (strDest == NULL || destMax == 0 || destMax > SECUREC_STRING_MAX_LEN) {
        return -1;
    }
    if (format == NULL || (count > (SECUREC_STRING_MAX_LEN - 1) && count != (size_t)-1)) {
        strDest[0] = '\0';
        return -1;
    }
    if (count == (size_t)-1) {
        /* _TRUNCATE: cap at destMax - 1 so truncation preserves the NUL-terminated prefix. */
        count = destMax - 1;
    }
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
#endif
    int ret;
    if (destMax > count) {
        ret = vsnprintf(strDest, count + 1, format, argList);
        if (ret < 0) {
            strDest[0] = '\0';
            return -1;
        }
        if ((size_t)ret > count) {
            /* Match Huawei securec: keep truncated NUL-terminated output in dest, return -1. */
            return -1;
        }
    } else {
        ret = vsnprintf(strDest, destMax, format, argList);
        if (ret < 0 || (size_t)ret >= destMax) {
            strDest[0] = '\0';
            return -1;
        }
    }
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif
    return ret;
}

static inline CJ_SECUREC_PRINTF_ATTR(4, 5) int cj_securec_snprintf_s(
    char* strDest, size_t destMax, size_t count, const char* format, ...)
{
    va_list argList;
    va_start(argList, format);
    int ret = cj_securec_vsnprintf_s(strDest, destMax, count, format, argList);
    va_end(argList);
    return ret;
}

static inline char* cj_securec_strtok_s(char* strToken, const char* strDelimit, char** context)
{
    if (context == NULL || strDelimit == NULL) {
        return NULL;
    }
    if (strToken == NULL) {
        strToken = *context;
        if (strToken == NULL) {
            return NULL;
        }
    }
    strToken += strspn(strToken, strDelimit);
    if (*strToken == '\0') {
        *context = strToken;
        return NULL;
    }
    char* tokenEnd = strToken + strcspn(strToken, strDelimit);
    if (*tokenEnd != '\0') {
        *tokenEnd = '\0';
        *context = tokenEnd + 1;
    } else {
        *context = tokenEnd;
    }
    return strToken;
}

static inline int cj_securec_scanf_has_unsuppressed_buf_spec(const char* format)
{
    const char* p = format;
    while (*p != '\0') {
        if (*p != '%') {
            ++p;
            continue;
        }
        ++p;
        if (*p == '%') {
            ++p;
            continue;
        }
        int suppressed = 0;
        if (*p == '*') {
            suppressed = 1;
            ++p;
        }
        while (*p >= '0' && *p <= '9') {
            ++p;
        }
        if (*p == '$') {
            ++p;
            if (*p == '*') {
                suppressed = 1;
                ++p;
            }
            while (*p >= '0' && *p <= '9') {
                ++p;
            }
        }
        while (*p == 'h' || *p == 'l' || *p == 'j' || *p == 'z' || *p == 't' || *p == 'L' || *p == 'm') {
            ++p;
        }
        if (*p == '[') {
            if (!suppressed) {
                return 1;
            }
            ++p;
            if (*p == '^') {
                ++p;
            }
            if (*p == ']') {
                ++p;
            }
            while (*p != '\0' && *p != ']') {
                ++p;
            }
            if (*p == ']') {
                ++p;
            }
        } else if (*p == 'c' || *p == 's' || *p == 'C' || *p == 'S') {
            if (!suppressed) {
                return 1;
            }
            ++p;
        } else if (*p != '\0') {
            ++p;
        }
    }
    return 0;
}

static inline CJ_SECUREC_SCANF_ATTR(2, 3) int cj_securec_sscanf_s(const char* buffer, const char* format, ...)
{
    if (buffer == NULL || format == NULL || cj_securec_scanf_has_unsuppressed_buf_spec(format)) {
        return -1;
    }
    va_list argList;
    va_start(argList, format);
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
#endif
    int ret = vsscanf(buffer, format, argList);
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif
    va_end(argList);
    return ret;
}

#ifdef __cplusplus
}
#endif

// Map standard Annex-K names to the header-only implementations after system
// headers have been included, preventing symbol or declaration conflicts with
// Windows/MinGW CRT (sec_api headers) and macOS/C11 <string.h>.
#undef memset_s
#undef memcpy_s
#undef memmove_s
#undef strcpy_s
#undef strncpy_s
#undef strcat_s
#undef strncat_s
#undef vsprintf_s
#undef sprintf_s
#undef vsnprintf_s
#undef snprintf_s
#undef strtok_s
#undef sscanf_s

#define memset_s cj_securec_memset_s
#define memcpy_s cj_securec_memcpy_s
#define memmove_s cj_securec_memmove_s
#define strcpy_s cj_securec_strcpy_s
#define strncpy_s cj_securec_strncpy_s
#define strcat_s cj_securec_strcat_s
#define strncat_s cj_securec_strncat_s
#define vsprintf_s cj_securec_vsprintf_s
#define sprintf_s cj_securec_sprintf_s
#define vsnprintf_s cj_securec_vsnprintf_s
#define snprintf_s cj_securec_snprintf_s
#define strtok_s cj_securec_strtok_s
#define sscanf_s cj_securec_sscanf_s

#endif // CANGJIE_BASE_SECUREC_H
