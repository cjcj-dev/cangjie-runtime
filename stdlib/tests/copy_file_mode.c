// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
// Linux: clang copy_file_mode.c -Wl,--wrap=write -Wl,--wrap=ftruncate -o check-copy
// Run in a private writable directory.
#include "../libs/std/fs/native/file_system_unix.c"
#include <assert.h>

static bool copying;
static bool failWrite;
static int truncations;
static int writes;

static void CheckInProgress(int fd)
{
    struct stat info;
    assert(fstat(fd, &info) == 0);
    assert((info.st_mode & (S_ISUID | S_ISGID)) == 0);
    assert((fcntl(fd, F_GETFD) & FD_CLOEXEC) != 0);
}

int __real_ftruncate(int fd, off_t size);
int __wrap_ftruncate(int fd, off_t size)
{
    if (copying) {
        CheckInProgress(fd);
        ++truncations;
    }
    return __real_ftruncate(fd, size);
}

ssize_t __real_write(int fd, const void* buf, size_t count);
ssize_t __wrap_write(int fd, const void* buf, size_t count)
{
    if (copying) {
        CheckInProgress(fd);
        ++writes;
        if (failWrite) {
            errno = EIO;
            return -1;
        }
    }
    return __real_write(fd, buf, count);
}

int main(void)
{
    char src[] = "src-XXXXXX";
    char dst[] = "dst-XXXXXX";
    int fd = mkstemp(src);
    int old = mkstemp(dst);
    assert(fd >= 0 && old >= 0);
    assert(write(fd, "data", 4) == 4);
    assert(fchmod(fd, 06755) == 0 && fchmod(old, 06777) == 0);
    close(fd);
    close(old);
    struct stat info;
    mode_t mask = umask(0077);
    copying = true;
    assert(CJ_FS_CopyREF(src, dst) == GetDefaultResult());
    assert(stat(dst, &info) == 0 && (info.st_mode & 07777) == 06755);
    assert(unlink(dst) == 0);
    assert(CJ_FS_CopySTREAM(src, dst) == GetDefaultResult());
    assert(stat(dst, &info) == 0 && (info.st_mode & 07777) == 06700);
    failWrite = true;
    FsError* err = CJ_FS_CopyREF(src, dst);
    copying = false;
    assert(err != NULL && err->rtnCode != 0);
    FreeFsError(err);
    assert(stat(dst, &info) == 0 && (info.st_mode & 06000) == 0);
    assert(truncations == 2 && writes == 3);
    umask(mask);
    assert(unlink(src) == 0 && unlink(dst) == 0);
    return 0;
}
