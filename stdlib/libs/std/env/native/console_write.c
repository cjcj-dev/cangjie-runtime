/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include "securec.h"

#if defined(__wasi__)
#include <wasi/api.h>
#elif defined(WIN32)
#include <windows.h>
#include <wchar.h>
#else
#include <unistd.h>
#endif  // WIN32

extern void CJ_CONSOLE_Flush(int32_t fd)
{
    if (fd == 1) {
        fflush(stdout);
    } else {
        fflush(stderr);
    }
}

#if defined(__wasi__)
static bool WriteAll(__wasi_fd_t fd, const uint8_t* bytes, size_t size)
{
    while (size != 0) {
        __wasi_ciovec_t vec = {bytes, size};
        size_t written = 0;
        __wasi_errno_t error = __wasi_fd_write(fd, &vec, 1, &written);
        if (error == __WASI_ERRNO_INTR) {
            continue;
        }
        if (error != 0 || written == 0 || written > size) {
            return false;
        }
        bytes += written;
        size -= written;
    }
    return true;
}

extern bool CJ_CONSOLE_Write(int32_t fd, const uint8_t* str, int64_t len, bool newLine)
{
    uint8_t bytes[4096];
    if (fd < 0 || len < 0 || (uint64_t)len > SIZE_MAX) {
        return false;
    }
    for (size_t remaining = (size_t)len; remaining != 0;) {
        size_t chunk = remaining > sizeof(bytes) ? sizeof(bytes) : remaining;
        memcpy(bytes, str, chunk);
        if (!WriteAll((__wasi_fd_t)fd, bytes, chunk)) {
            return false;
        }
        str += chunk;
        remaining -= chunk;
    }
    return !newLine || WriteAll((__wasi_fd_t)fd, (const uint8_t*)"\n", 1);
}

#elif !defined(WIN32)
// Linux-like platform
extern void CJ_CONSOLE_Write(int32_t fd, const uint8_t* str, const int64_t len, bool newLine)
{
    (void)write(fd, str, (size_t)len);

    if (newLine) {
        (void)write(fd, "\n", 1);
    }
}

#else
// WIN32
// The Windows platform needs to determine whether to redirect to a file.
static void ConsoleWriteW(HANDLE fd, const uint8_t* str, const int64_t len, bool newLine)
{
    int wstrlen = MultiByteToWideChar(CP_UTF8, 0, str, len, NULL, 0);
    wchar_t* wstr = (wchar_t*)malloc(sizeof(wchar_t) * wstrlen);
    if (wstr == NULL) {
        return;
    }
    MultiByteToWideChar(CP_UTF8, 0, str, len, wstr, wstrlen);
    // win32 API
    (void)WriteConsoleW(fd, wstr, wstrlen, NULL, NULL);
    free(wstr);

    if (newLine) {
        (void)WriteConsoleW(fd, L"\n", 1, NULL, NULL);
    }
}

static void ConsoleWriteFile(HANDLE fd, const uint8_t* str, const int64_t len, bool newLine)
{
    (void)WriteFile(fd, str, len, NULL, NULL);
    if (newLine) {
        (void)WriteFile(fd, "\n", 1, NULL, NULL);
    }
}

extern void CJ_CONSOLE_Write(int32_t fd, const uint8_t* str, const int64_t len, bool newLine)
{
    HANDLE handler = NULL;
    if (fd == 1) {
        handler = GetStdHandle(STD_OUTPUT_HANDLE);
    } else {
        handler = GetStdHandle(STD_ERROR_HANDLE);
    }

    if (GetFileType(handler) == FILE_TYPE_CHAR) {
        // a character file, typically an LPT device or a console
        ConsoleWriteW(handler, str, len, newLine);
    } else {
        ConsoleWriteFile(handler, str, len, newLine);
    }
}
#endif