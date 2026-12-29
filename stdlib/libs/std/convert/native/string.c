/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

#include <stdint.h>
#include <stdlib.h>
#include "../../checked_buffer.h"

#define BUFFER_SIZE 1024

static inline unsigned char* GetFormatString(const char* temp, const size_t size)
{
    unsigned char* ret = (unsigned char*)malloc(size);
    if (ret == NULL) {
        return NULL;
    }
    if (!CJStdCopy(ret, size, temp, size)) {
        free(ret);
        return NULL;
    }
    return ret;
}

extern unsigned char* CJ_FORMAT_Float64Formatter(const double num, const char* format)
{
    if (format == NULL) {
        return NULL;
    }
    char temp[BUFFER_SIZE];
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
#endif
    int size = snprintf(temp, BUFFER_SIZE, format, num);
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif
    if (size <= 0) {
        return NULL;
    }
    if ((size_t)size < BUFFER_SIZE) {
        return GetFormatString(temp, (size_t)size + 1);
    }
    size_t needed = (size_t)size + 1;
    unsigned char* ret = (unsigned char*)malloc(needed);
    if (ret == NULL) {
        return NULL;
    }
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
#endif
    int written = snprintf((char*)ret, needed, format, num);
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif
    if (written <= 0 || (size_t)written >= needed) {
        free(ret);
        return NULL;
    }
    return ret;
}

extern int64_t CJ_FORMAT_Float64ToBuf(
    const double num, const uint8_t spec, const int32_t prec, uint8_t* buf, const int64_t bufSize)
{
    if (buf == NULL || bufSize <= 0 || bufSize > INT32_MAX || prec < 0 || prec > 350) {
        return -1;
    }
    int size;
    switch (spec) {
        case 'f':
            size = snprintf((char*)buf, (size_t)bufSize, "%.*f", (int)prec, num);
            break;
        case 'e':
            size = snprintf((char*)buf, (size_t)bufSize, "%.*e", (int)prec, num);
            break;
        case 'E':
            size = snprintf((char*)buf, (size_t)bufSize, "%.*E", (int)prec, num);
            break;
        case 'g':
            size = snprintf((char*)buf, (size_t)bufSize, "%.*g", (int)prec, num);
            break;
        case 'G':
            size = snprintf((char*)buf, (size_t)bufSize, "%.*G", (int)prec, num);
            break;
        default:
            return -1;
    }
    return size > 0 ? (int64_t)size : -1;
}
