// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
// Linux: link with ../libs/std/fs/native/file_system_unix.c and run in a private directory.
#include "../libs/std/process/native/process_ffi_unix.c"
#include <assert.h>

extern intptr_t CJ_FS_CreateTempFile(char* path);

static void checkCloexec(int fd)
{
    int flags = fcntl(fd, F_GETFD);
    assert(flags >= 0 && (flags & FD_CLOEXEC) != 0);
}

int main(void)
{
    char path[] = "fd-XXXXXX";
    int input = (int)CJ_FS_CreateTempFile(path);
    assert(input >= 0);
    assert(unlink(path) == 0);
    checkCloexec(input);
    assert(write(input, "ok\n", 3) == 3 && lseek(input, 0, SEEK_SET) == 0);

    // An unrelated non-CLOEXEC descriptor must also be absent after exec.
    int extra = fcntl(input, F_DUPFD, 100);
    assert(extra >= 100);
    char script[128];
    snprintf(script, sizeof(script), "test ! -e /proc/self/fd/%d && read line && echo \"$line\"", extra);
    char* args[] = {"/bin/sh", "-c", script};
    ProcessStartInfo start = {.command = args[0], .arguments = args, .argSize = 3,
        .stdIn = input, .stdOut = -1, .stdErr = -1};
    ProcessRtnData* child = CJ_OS_StartProcess(&start);
    assert(child && child->errCode == 0 && child->pid > 0);
    checkCloexec(input);
    checkCloexec(child->stdOut);
    checkCloexec(child->stdErr);
    assert(CJ_OS_WaitSubProcessExit(child->pid) == 0);
    char output[4];
    assert(read(child->stdOut, output, sizeof(output)) == 3 && memcmp(output, "ok\n", 3) == 0);
    assert(read(child->stdOut, output, sizeof(output)) == 0);
    close(child->stdOut);
    close(child->stdErr);
    CJ_OS_FreeProcessRtnData(child);

    start.command = "/nonexistent-stdlib-test/command";
    child = CJ_OS_StartProcess(&start);
    assert(child && child->errCode == ENOENT);
    CJ_OS_FreeProcessRtnData(child);
    checkCloexec(input);
    close(input);
    close(extra);
    return 0;
}
