/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2027. All rights reserved.
 * Licensed under Apache-2.0 with Runtime Library Exception.
 */

// CJ_OS_ProcessorCount must stay positive when sysconf fails.
#include "check.h"
#include <unistd.h>

static long processors;
static long FakeSysconf(int name)
{
    (void)name;
    return processors;
}
#define sysconf FakeSysconf
#include "runtime_ffi.c"

int main(void)
{
    processors = -1;
    CHECK(CJ_OS_ProcessorCount(), 1);
    processors = 0;
    CHECK(CJ_OS_ProcessorCount(), 1);
    processors = 1;
    CHECK(CJ_OS_ProcessorCount(), 1);
    processors = 8;
    CHECK(CJ_OS_ProcessorCount(), 8);
    return failures != 0;
}
