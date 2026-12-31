/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2027. All rights reserved.
 * Licensed under Apache-2.0 with Runtime Library Exception.
 */

#ifndef WAVE36_CHECK_H
#define WAVE36_CHECK_H

#include <stdio.h>

static int failures;

#define CHECK(actual, expected) do { \
    long long actual_ = (actual), expected_ = (expected); \
    if (actual_ != expected_) { \
        printf("FAIL %s:%d: %s: expected %lld, got %lld\n", __FILE__, __LINE__, #actual, expected_, actual_); \
        failures++; \
    } \
} while (0)

#endif
