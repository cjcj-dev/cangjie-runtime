/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

extern intptr_t CJ_FS_CreateTempFile(char* path);
extern bool CJ_FS_CreateTempDir(char* path);
// file_system.h defines the success singleton, so only mirror its ABI here.
typedef struct {
    int64_t rtnCode;
    char* msg;
} FsError;
extern FsError* GetDefaultResult(void);
extern FsError* CJ_FS_CopyREF(char* source, char* destination);
extern int8_t CJ_FS_SetWritable(const char* path, bool writable);

#define CHECK(expr) do { if (!(expr)) return __LINE__; } while (0)

int fs_invalid(void)
{
    char shortName[] = "XXXXX";
    char badSuffix[] = "tmp-XXXXXY";
    CHECK(CJ_FS_CreateTempFile(NULL) == -1 && errno == EINVAL);
    errno = 0;
    CHECK(CJ_FS_CreateTempFile(shortName) == -1 && errno == EINVAL);
    errno = 0;
    CHECK(CJ_FS_CreateTempFile(badSuffix) == -1 && errno == EINVAL);
    char missing[] = "/test/missing/XXXXXX";
    CHECK(CJ_FS_CreateTempFile(missing) == -1 && errno == ENOENT);
    return 0;
}

int fs_pair(int exhaust)
{
    char first[] = "/test/tmp-XXXXXX";
    char second[] = "/test/tmp-XXXXXX";
    int fd = CJ_FS_CreateTempFile(first);
    CHECK(fd >= 0 && strcmp(first, second) != 0);
    size_t prefix = sizeof("/test/tmp-") - 1;
    CHECK(strncmp(first, second, prefix) == 0 && strlen(first) == strlen(second));
    for (size_t i = prefix; first[i]; ++i) {
        CHECK(isalnum((unsigned char)first[i]));
    }
    CHECK(write(fd, "1", 1) == 1);
    int other = CJ_FS_CreateTempFile(second);
    if (exhaust) {
        CHECK(other == -1 && errno == EEXIST);
    } else {
        CHECK(other >= 0 && strcmp(first, second) != 0);
        CHECK(write(other, "2", 1) == 1 && close(other) == 0);
        CHECK(unlink(second) == 0);
    }
    char byte;
    CHECK(lseek(fd, 0, SEEK_SET) == 0 && read(fd, &byte, 1) == 1 && byte == '1');
    CHECK(close(fd) == 0 && unlink(first) == 0);
    return 0;
}

int fs_directory(void)
{
    char path[] = "/test/dir-XXXXXX";
    struct stat info;
    CHECK(CJ_FS_CreateTempDir(path));
    CHECK(stat(path, &info) == 0 && S_ISDIR(info.st_mode));
    CHECK(rmdir(path) == 0);
    return 0;
}

int fs_copy(void)
{
    char source[] = "/test/src-XXXXXX";
    char dest[] = "/test/dst";
    int fd = CJ_FS_CreateTempFile(source);
    CHECK(fd >= 0 && write(fd, "x", 1) == 1 && close(fd) == 0);
    CHECK(CJ_FS_SetWritable(source, false) == 0 && errno == ENOTSUP);
    CHECK(CJ_FS_CopyREF(source, dest) == GetDefaultResult());
    char byte;
    fd = open(dest, O_RDONLY);
    CHECK(fd >= 0 && read(fd, &byte, 1) == 1 && byte == 'x');
    CHECK(close(fd) == 0 && unlink(source) == 0 && unlink(dest) == 0);
    return 0;
}
