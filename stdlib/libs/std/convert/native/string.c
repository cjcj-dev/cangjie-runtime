/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

#ifndef _MSC_BUILD
#include "securec.h"
#else
#define EOK 0
#include <stdio.h>
#endif

#include <stdint.h>
#include <stdlib.h>

#define BUFFER_SIZE 512

static inline unsigned char* GetFormatString(const char* temp, const size_t size)
{
    if (size > BUFFER_SIZE) {
        return NULL;
    }
    unsigned char* ret = (unsigned char*)malloc(size);
    if (ret == NULL) {
        return NULL;
    }
    memcpy_s(ret, size, temp, size);
    return ret;
}

extern unsigned char* CJ_FORMAT_Float64Formatter(const double num, const char* format)
{
    char temp[BUFFER_SIZE];
    int size = snprintf_s(temp, BUFFER_SIZE, BUFFER_SIZE - 1, format, num);
    if (size <= 0) {
        return NULL;
    }
    return GetFormatString(temp, (size_t)(size + 1));
}

extern int64_t CJ_FORMAT_Float64ToBuf(
    const double num, const uint8_t spec, const int32_t prec, uint8_t* buf, const int64_t bufSize)
{
    if (buf == NULL || bufSize <= 0 || prec < 0 || prec > 350) {
        return -1;
    }
    if (spec != 'f' && spec != 'e' && spec != 'E' && spec != 'g' && spec != 'G') {
        return -1;
    }
    char fmt[16];
    int fmtLen = snprintf_s(fmt, sizeof(fmt), sizeof(fmt) - 1, "%%.%d%c", (int)prec, (char)spec);
    if (fmtLen <= 0) {
        return -1;
    }
    size_t cap = (size_t)bufSize;
    if (cap > BUFFER_SIZE) {
        cap = BUFFER_SIZE;
    }
    int size = snprintf_s((char*)buf, cap, cap - 1, fmt, num);
    if (size <= 0 || (size_t)size >= cap) {
        return -1;
    }
    return (int64_t)size;
}