/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2027. All rights reserved.
 * Licensed under Apache-2.0 with Runtime Library Exception.
 */

// std.time detects a clock failure through a negative nanosec.
#include "check.h"
#include <time.h>

static int clockResult;
static clockid_t clockUsed;
static int FakeClockGettime(clockid_t clock, struct timespec* now)
{
    clockUsed = clock;
    if (clockResult == 0) {
        now->tv_sec = 12;
        now->tv_nsec = 34;
    }
    return clockResult;
}
#define clock_gettime FakeClockGettime
#include "time.c"

static void Check(NativeClock (*read)(void), clockid_t clock)
{
    clockResult = 0;
    NativeClock now = read();
    CHECK(clockUsed, clock);
    CHECK(now.sec, 12);
    CHECK(now.nanosec, 34);
    clockResult = -1;
    now = read();
    CHECK(now.sec, 0);
    CHECK(now.nanosec, -1);
}

int main(void)
{
    Check(CJ_TIME_Now, CLOCK_REALTIME);
    Check(CJ_TIME_MonotonicNow, CLOCK_MONOTONIC);
    return failures != 0;
}
