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
    // GNU version of strerror_r returns char* which may point to a static string
    // rather than buf. Copy into buf so the caller can always free() the result.
    const char* msg = strerror_r(n, buf, BUF_SIZE);
    if (msg == NULL) {
        free(buf);
        return NULL;
    }
    if (msg != buf) {
        size_t len = strlen(msg);
        if (len >= BUF_SIZE) {
            len = BUF_SIZE - 1;
        }
        memcpy(buf, msg, len);
        buf[len] = '\0';
    }
#else
    // POSIX version of strerror_r returns int (0 on success, error code on failure)
    if (strerror_r(n, buf, BUF_SIZE) != 0) {
        free(buf);
        return NULL;
    }
#endif

    return buf;
}
#endif

extern struct sockaddr* CJ_SOCKET_GetAddrFromAddrinfo(const struct addrinfo* info)
{
    return info->ai_addr;
}

#if defined(__linux__)
#include <errno.h>
#include <stdint.h>
#include <sys/uio.h>

// S1's leaf rt_net entry takes a raw fd and two borrowed spans. A weak
// reference lets the same std.net image load with pre-S1 runtimes.
extern int32_t netSockWritevNonBlock(int32_t, uint64_t, uint32_t, uint64_t, uint32_t)
    __asm__("_CN6rt_net21netSockWritevNonBlockHimjmj") __attribute__((weak));

int32_t CJ_SOCKET_WritevNonBlock(int32_t fd, const void* first, uint32_t len1,
    const void* second, uint32_t len2, int32_t* error)
{
    if (netSockWritevNonBlock != NULL) {
        return netSockWritevNonBlock(fd, (uintptr_t)first, len1, (uintptr_t)second, len2);
    }

    // Match rt_net's sendmsg flags and EINTR policy. Save errno before
    // returning to managed code, where it is translated to socket errno.
    struct iovec iov[2] = {{(void*)first, len1}, {(void*)second, len2}};
    struct msghdr msg = {.msg_iov = iov, .msg_iovlen = 2};
    ssize_t n;
    do {
        n = sendmsg(fd, &msg, MSG_DONTWAIT | MSG_NOSIGNAL);
    } while (n < 0 && errno == EINTR);
    if (n < 0) {
        *error = errno;
    }
    return (int32_t)n;
}
#elif defined(_WIN32)
#include <stdint.h>
#ifndef _WINSOCK2API_
#include <winsock2.h>
#endif

int32_t CJ_SOCKET_WritevNonBlock(uint64_t sock, const void* first, uint32_t len1,
    const void* second, uint32_t len2, int32_t* error)
{
    WSABUF bufs[2];
    bufs[0].buf = (CHAR*)first;
    bufs[0].len = (ULONG)len1;
    bufs[1].buf = (CHAR*)second;
    bufs[1].len = (ULONG)len2;
    DWORD sent = 0;
    if (WSASend((SOCKET)sock, bufs, 2, &sent, 0, NULL, NULL) == 0) {
        *error = 0;
        return (int32_t)sent;
    }
    *error = (int32_t)WSAGetLastError();
    return -1;
}
#endif
