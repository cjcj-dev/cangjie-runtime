/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2027. All rights reserved.
 * Licensed under Apache-2.0 with Runtime Library Exception.
 */

// The iOS and macOS arms must reject the same time kinds. run.sh extracts process_time.inc from
// process_impl_macos.c and builds it with and without __ios__.
#include "check.h"
#include "process_ffi_unix.h"
#include <sys/resource.h>

static int queryFails;

#ifdef __ios__
static int FakeGetrusage(int who, struct rusage* usage)
{
    (void)who;
    usage->ru_utime = (struct timeval){.tv_sec = 1, .tv_usec = 500000};
    usage->ru_stime = (struct timeval){.tv_sec = 2, .tv_usec = 250000};
    return queryFails ? -1 : 0;
}
#define getrusage(who, usage) FakeGetrusage(who, usage)
#else
#define TICKS_TO_NANOSECONDS (1.0)
#define PROC_PIDTASKINFO 4
struct proc_taskinfo {
    uint64_t pti_total_user;
    uint64_t pti_total_system;
};
static int proc_pidinfo(int pid, int flavor, uint64_t arg, void* buffer, int size)
{
    (void)pid; (void)flavor; (void)arg;
    *(struct proc_taskinfo*)buffer = (struct proc_taskinfo){1500000000, 2250000000};
    return queryFails ? 0 : size;
}
#endif
#include "process_time.inc"

int main(void)
{
    CHECK(GetSystemTimeOrUserTime(1, TIMEKIND_USER), 1500);
    CHECK(GetSystemTimeOrUserTime(1, TIMEKIND_SYSTEM), 2250);
    CHECK(GetSystemTimeOrUserTime(1, TIMEKIND_CREATE), ERROR_GET_PROCESS_TIME_FAILED);
    CHECK(GetSystemTimeOrUserTime(1, TIMEKIND_EXIT), ERROR_GET_PROCESS_TIME_FAILED);
    CHECK(GetSystemTimeOrUserTime(1, -1), ERROR_GET_PROCESS_TIME_FAILED);
    queryFails = 1;
    CHECK(GetSystemTimeOrUserTime(1, TIMEKIND_USER), ERROR_GET_PROCESS_TIME_FAILED);
    return failures != 0;
}
