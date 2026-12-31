/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * Licensed under Apache-2.0 with Runtime Library Exception.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* Select the Arm32 scalar search after the host headers have been parsed. */
#ifdef FORCE_SCALAR
#undef __x86_64__
#undef __aarch64__
#define __arm__ 1
#endif
#include "string_SIMD.c"

static int failures;

static void Check(const char* name, const char* org, int64_t ol, const char* sub, int64_t sl, int64_t expected)
{
    int64_t actual = FastStrstr((const uint8_t*)org, ol, (const uint8_t*)sub, sl);
    if (actual != expected) {
        printf("FAIL %s: expected %lld, got %lld\n", name, (long long)expected, (long long)actual);
        failures++;
    }
}

int main(void)
{
    char org[80];
    char sub[80];
    char name[48];
    memset(sub, 'a', sizeof(sub));
    for (int sl = 2; sl <= 40; sl++) {
        for (int bad = 0; bad < sl; bad++) {
            memset(org, 'a', sizeof(org));
            org[bad] = 'X';
            snprintf(name, sizeof(name), "length %d mismatch at %d", sl, bad);
            Check(name, org, sl, sub, sl, -1);
            Check(name, org, bad + 1 + sl, sub, sl, bad + 1);
        }
    }
    Check("one byte after NUL", "x\0b", 3, "b", 1, 2);
    Check("NUL byte", "x\0b", 3, "\0", 1, 1);
    Check("one byte beyond length", "abc", 2, "c", 1, -1);
    return failures != 0;
}
