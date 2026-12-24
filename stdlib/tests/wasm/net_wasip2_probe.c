/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

#include "socket_buffer.h"
#include <assert.h>
#include <limits.h>
#include <netinet/in.h>
#include <stdbool.h>
#include <unistd.h>

// Loopback has no zone. Report a scoped peer both to std.net and to the
// connected UDP EISCONN check, while keeping the actual connection local.
extern int __real_getpeername(int, struct sockaddr*, socklen_t*);

int __wrap_getpeername(int fd, struct sockaddr* addr, socklen_t* size)
{
    int rc = __real_getpeername(fd, addr, size);
    if (rc == 0 && addr->sa_family == AF_INET6) {
        struct sockaddr_in6* peer = (struct sockaddr_in6*)addr;
        peer->sin6_addr.s6_addr[0] = 0xfe;
        peer->sin6_addr.s6_addr[1] = 0x80;
        peer->sin6_scope_id = 3;
    }
    return rc;
}

static int calls;
static bool zeroFirst;
static bool shortWrites;

void startWrites(bool zero)
{
    calls = 0;
    zeroFirst = zero;
    shortWrites = true;
}

int writeCalls(void)
{
    return calls;
}

// Each send consumes one millisecond of the operation's timeout.
typedef struct {
    int64_t sec;
    int64_t nanosec;
} NativeClock;

NativeClock __wrap_CJ_TIME_MonotonicNow(void)
{
    return (NativeClock){1, calls * 1000000};
}

extern ssize_t __real_send(int, const void*, size_t, int);

ssize_t __wrap_send(int fd, const void* buf, size_t len, int flags)
{
    // wasi-libc can also return EINVAL. Verify rejection before entering libc.
    assert(len <= INT_MAX && (len == 0 || buf));
    if (shortWrites && len > 0) {
        if (++calls == 1 && zeroFirst) {
            return 0;
        }
        len = 1;
    }
    return __real_send(fd, buf, len, flags);
}

extern int CJ_WasiGetAddrInfo(const char*, const char*, const struct addrinfo*, struct addrinfo**);
extern int CJ_SockErrnoGet(void);
extern int CJ_MRT_SockWaitSendTimeout(int64_t, uint64_t);

static void checkInvalidBuffer(int fd, char* buf, unsigned len)
{
    const int invalid = 0x100C0000;
    struct sockaddr_storage storage = {.ss_family = 2}; // CJ_INET
    struct SockAddr addr = {&storage, 16};
    assert(CJ_MRT_SockSend(fd, buf, len, 0) == -1 && CJ_SockErrnoGet() == invalid);
    assert(CJ_MRT_SockRecv(fd, buf, len, 0) == -1 && CJ_SockErrnoGet() == invalid);
    assert(CJ_MRT_SockSendto(fd, buf, len, 0, &addr) == -1 && CJ_SockErrnoGet() == invalid);
    assert(CJ_MRT_SockRecvfromTimeout(fd, buf, len, 0, &addr, 0) == -1 && CJ_SockErrnoGet() == invalid);
}

void checkArguments(void)
{
    const int badHandle = 0x100C0003;
    assert(CJ_WasiGetAddrInfo("localhost", NULL, NULL, NULL) == EAI_FAIL);
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK, 0);
    assert(fd >= 0);
    char byte = 0;
    checkInvalidBuffer(fd, NULL, 1);
    checkInvalidBuffer(fd, &byte, UINT_MAX);

    // Both handles would alias the open socket after an unchecked cast.
    for (int sign = -1; sign <= 1; sign += 2) {
        int64_t alias = fd + sign * (1LL << 32);
        assert(CJ_MRT_SockWaitSendTimeout(alias, 0) == -1 && CJ_SockErrnoGet() == badHandle);
        assert(CJ_MRT_SockSend(alias, &byte, 1, 0) == -1 && CJ_SockErrnoGet() == badHandle);
        assert(CJ_MRT_SockClose(alias) == -1 && CJ_SockErrnoGet() == badHandle);
    }
    assert(close(fd) == 0);
}
