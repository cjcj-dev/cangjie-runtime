/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

#if defined(_WIN32) && defined(__MINGW64__)
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <netdb.h>
#include <sys/socket.h>
#include <sys/types.h>
#endif

#include <stdlib.h>
#include <string.h>

#define BUF_SIZE 200

#if defined(_WIN32) && defined(__MINGW64__)
extern char* CJ_SOCKET_GetErrMessage(int n)
{
    LPVOID lpMsgBuf = NULL;
    char* buffer = NULL;
    FormatMessage(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL,
        (DWORD)n, MAKELANGID(LANG_ENGLISH, SUBLANG_DEFAULT), (LPTSTR)&lpMsgBuf, 0, NULL);
    if (lpMsgBuf == NULL) {
        return NULL;
    }
    buffer = strdup((const char*)lpMsgBuf);
    LocalFree(lpMsgBuf);
    return buffer;
}
#else
extern char* CJ_SOCKET_GetErrMessage(int n)
{
    char* buf = (char*)malloc(BUF_SIZE * sizeof(char));
    if (buf == NULL) {
        return NULL;
    }
#if defined(_GNU_SOURCE) && defined(__GLIBC__)
    // GNU version of strerror_r returns char*, can be NULL on error
    if (strerror_r(n, buf, BUF_SIZE) == NULL) {
#else
    // POSIX version of strerror_r returns int (0 on success, error code on failure)
    if (strerror_r(n, buf, BUF_SIZE) != 0) {
#endif
        free(buf);
        return NULL;
    }

    return buf;
}
#endif

extern struct sockaddr* CJ_SOCKET_GetAddrFromAddrinfo(const struct addrinfo* info)
{
    return info->ai_addr;
}
