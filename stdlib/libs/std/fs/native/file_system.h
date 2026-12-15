/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

#ifndef CANGJIE_FS_FILE_SYSTEM_H
#define CANGJIE_FS_FILE_SYSTEM_H

#if defined(_WIN32) && defined(__MINGW64__)
#if !defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0600
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#ifndef _CRT_RAND_S
#define _CRT_RAND_S
#endif
#endif

#ifndef _MSC_BUILD
#include "securec.h"
#else
#define EOK 0
#endif

#ifndef _LARGEFILE_SOURCE
#define _LARGEFILE_SOURCE
#endif

#ifndef _LARGEFILE64_SOURCE
#define _LARGEFILE64_SOURCE
#endif

#ifndef _FILE_OFFSET_BITS
#define _FILE_OFFSET_BITS 64
#endif

#define __USE_XOPEN_EXTENDED 500

#define ERRNO_EINVAL (-2)
#define ERRNO_EPERM (-4)
#define ERRNO_ESTAT (-3)
#define DEFFILEMODE (S_IRUSR | S_IWUSR | S_IRGRP | S_IWGRP | S_IROTH | S_IWOTH)                                // 0666
#define DEF_DIR_MODE (S_IRUSR | S_IWUSR | S_IXUSR | S_IRGRP | S_IWGRP | S_IXGRP | S_IROTH | S_IWOTH | S_IXOTH) // 0777
#define BUF_SIZE (1024)

#define CJ_RDONLY 0
#define CJ_WRONLY 1
#define CJ_APPEND 2
#define CJ_RDWT 3

#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <libgen.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#if defined(_WIN32) && defined(__MINGW64__)
#include <direct.h>
#include <fileapi.h>
#include <io.h>
#include <tchar.h>
#include <windows.h>
#define SLASH (char)'\\'
#define MAX_PATH_LEN 260
#else // UNIX
#if defined(__APPLE__)
#define MAX_PATH_LEN 1024
#else
#define MAX_PATH_LEN 4096
#endif
#define SLASH (char)'/'
#endif // defined(_WIN32) && defined(__MINGW64__)

typedef struct {
    int64_t rtnCode;
    char* msg;
} FsError;

typedef struct {
#if defined(_WIN32) && defined(__MINGW64__)
    HANDLE fd;
#else
    intptr_t fd;
#endif
    char* msg;
} FsInfo;

static int8_t Chmod(const char* cPath, mode_t mask)
{
#if defined(_WIN32) && defined(__MINGW64__)
    int res = _chmod(cPath, mask);
#elif defined(__wasi__)
    // Preview 1 has no file permission mutation operation.
    (void)cPath;
    (void)mask;
    errno = ENOTSUP;
    int res = -1;
#else
    int res = chmod(cPath, mask);
#endif
    if (res == -1 && errno == EPERM) {
        return ERRNO_EPERM;
    }
    if (res == 0) {
        return 1;
    }
    return 0;
}

extern FsError* GetDefaultResult(void)
{
    static FsError g_fsSuccessResult = {0, NULL};
    return &g_fsSuccessResult;
}

static inline void FreeFsError(FsError* err)
{
    if (err != NULL && err != GetDefaultResult()) {
        free(err);
    }
}

extern FsInfo* GetDefaultFsResult(void)
{
    FsInfo* result = (FsInfo*)malloc(sizeof(FsInfo));
    if (result == NULL) {
        return NULL;
    }
#if defined(_WIN32) && defined(__MINGW64__)
    result->fd = NULL;
#else
    result->fd = -1;
#endif
    result->msg = NULL;
    return result;
}

extern int CJ_FS_ErrnoGet(void)
{
    return errno;
}

#endif // CANGJIE_FS_FILE_SYSTEM_H