// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#ifndef CANGJIE_STD_CHECKED_BUFFER_H
#define CANGJIE_STD_CHECKED_BUFFER_H

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

// Keep explicit clearing observable even if the buffer is about to be reused or freed.
static inline void CJStdClear(void* dest, size_t capacity)
{
    void* (*const volatile clear)(void*, int, size_t) = memset;
    (void)clear(dest, 0, capacity);
}

// Keep the native FFI's 2 GiB limit and clear a valid destination on copy failure.
// Compare address differences so neither range needs an unchecked end address.
static inline bool CJStdCopy(void* dest, size_t capacity, const void* src, size_t count)
{
    if (dest == NULL || capacity == 0 || capacity > INT32_MAX) {
        return false;
    }
    uintptr_t d = (uintptr_t)dest;
    uintptr_t s = (uintptr_t)src;
    uintptr_t distance = d < s ? s - d : d - s;
    if (src == NULL || count > capacity || (dest != src && distance < count)) {
        CJStdClear(dest, capacity);
        return false;
    }
    if (count != 0 && dest != src) {
        memcpy(dest, src, count);
    }
    return true;
}

// Preserve the terminated prefix and return -1 if the formatted output is truncated.
static inline int CJStdFormat(char* dest, size_t capacity, const char* format, ...)
{
    if (dest == NULL || capacity == 0 || capacity > INT32_MAX) {
        return -1;
    }
    if (format == NULL) {
        dest[0] = '\0';
        return -1;
    }
    va_list args;
    va_start(args, format);
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
#endif
    int length = vsnprintf(dest, capacity, format, args);
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif
    va_end(args);
    if (length < 0) {
        dest[0] = '\0';
        return -1;
    }
    return (size_t)length < capacity ? length : -1;
}

#endif // CANGJIE_STD_CHECKED_BUFFER_H
