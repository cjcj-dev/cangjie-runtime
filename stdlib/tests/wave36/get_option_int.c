/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2027. All rights reserved.
 * Licensed under Apache-2.0 with Runtime Library Exception.
 */

// CJ_GetOptionInt returns -1 both for an error and for an option that holds -1. CJ_SockErrnoGet tells them
// apart: it is 0 after a success. run.sh extracts get_option_int.inc from net_wasip2.c or net_wasip3.c.
#include "check.h"
#include <errno.h>
#include <stdint.h>

int CJ_SockOptionGet(int64_t sock, int level, int option, void* value, int* len);
#include "get_option_int.inc"

static int optionError;
static int optionValue;
int CJ_SockOptionGet(int64_t sock, int level, int option, void* value, int* len)
{
    (void)sock; (void)level; (void)option;
    if (optionError != 0) {
        return fail(optionError);
    }
    *(int*)value = optionValue;
    *len = sizeof(int);
    return 0;
}

int main(void)
{
    optionError = EBADF;
    CHECK(CJ_GetOptionInt(3, 1, 9), -1);
    CHECK(CJ_SockErrnoGet(), CJ_BAD_HANDLE);

    // The error of the previous call must not turn the value into a failure.
    optionError = 0;
    optionValue = -1;
    CHECK(CJ_GetOptionInt(3, 1, 9), -1);
    CHECK(CJ_SockErrnoGet(), 0);

    optionValue = 42;
    CHECK(CJ_GetOptionInt(3, 1, 9), 42);
    CHECK(CJ_SockErrnoGet(), 0);

    optionError = ENOTSUP;
    CHECK(CJ_GetOptionInt(3, 1, 9), -1);
    CHECK(CJ_SockErrnoGet(), CJ_UNSUPPORTED);
    return failures != 0;
}
