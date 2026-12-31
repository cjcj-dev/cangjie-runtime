/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2027. All rights reserved.
 * Licensed under Apache-2.0 with Runtime Library Exception.
 */

// The Preview 1 address helpers must accept a null address like the Preview 2 and 3 ones.
#include "check.h"
#include "net_wasi.c"
#include <sys/wait.h>
#include <unistd.h>

int main(void)
{
    char bytes[16] = {0};
    void* addr = CJ_RawAddressCreate(bytes, sizeof(bytes));
    CHECK(addr != NULL, 1);
    CHECK(CJ_RawAddressLenGet(addr), sizeof(bytes));
    CJ_RawAddressDestroy(addr);

    // A child reports the null dereference as a failure instead of ending the test.
    fflush(stdout);
    pid_t child = fork();
    if (child == 0) {
        void* volatile null = NULL;
        _exit(CJ_RawAddressLenGet(null) == 0 ? 0 : 1);
    }
    int status = -1;
    CHECK(waitpid(child, &status, 0), child);
    CHECK(status, 0);
    return failures != 0;
}
