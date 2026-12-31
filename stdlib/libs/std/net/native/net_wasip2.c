/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

#include "socket_buffer.h"
#include <arpa/inet.h>
#include <errno.h>
#include <limits.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wasi/wasip2.h>

// std.net uses the Linux constants and address layout even on wasm32.
enum {
    CJ_INET = 2, CJ_INET6 = 10, CJ_STREAM = 1, CJ_DGRAM = 2, CJ_SOL_SOCKET = 1,
    CJ_INET_LEN = 16, CJ_INET6_LEN = 28,
    CJ_INVALID = 0x100C0000, CJ_UNSUPPORTED = 0x100C0001, CJ_BAD_HANDLE = 0x100C0003,
    CJ_FD_LIMIT = 0x100C0004, CJ_TIMEOUT = 0x100C0005, CJ_AGAIN = 0x100C0007
};

typedef struct SockAddr SockAddr;
typedef struct sockaddr_storage Address;

_Static_assert(sizeof(SockAddr) == 8 && offsetof(SockAddr, addrLen) == 4, "std.net.SockAddr");
_Static_assert(sizeof(struct sockaddr_in) == CJ_INET_LEN && offsetof(struct sockaddr_in, sin_addr) == 4,
    "WASI IPv4 layout");
_Static_assert(sizeof(struct sockaddr_in6) == 32 && offsetof(struct sockaddr_in6, sin6_addr) == 8 &&
    offsetof(struct sockaddr_in6, sin6_scope_id) == 24, "WASI IPv6 layout");

// This target is single threaded. Save the error before CJ frees its temporary buffers.
static int socketError;

static int fail(int error)
{
    switch (error) {
        case EINVAL: socketError = CJ_INVALID; break;
        case ENOTSUP:
        case EAFNOSUPPORT:
        case EPROTONOSUPPORT:
        case ENOPROTOOPT: socketError = CJ_UNSUPPORTED; break;
        case EBADF: socketError = CJ_BAD_HANDLE; break;
        case EMFILE:
        case ENFILE: socketError = CJ_FD_LIMIT; break;
        case ETIMEDOUT: socketError = CJ_TIMEOUT; break;
        case EAGAIN: socketError = CJ_AGAIN; break;
        default: socketError = error; break;
    }
    return -1;
}

int CJ_SockErrnoGet(void)
{
    return socketError;
}

char* CJ_SOCKET_GetErrMessage(int error)
{
    switch (error) {
        case CJ_INVALID: error = EINVAL; break;
        case CJ_UNSUPPORTED: error = ENOTSUP; break;
        case CJ_BAD_HANDLE: error = EBADF; break;
        case CJ_FD_LIMIT: error = EMFILE; break;
        case CJ_TIMEOUT: error = ETIMEDOUT; break;
        case CJ_AGAIN: error = EAGAIN; break;
    }
    return strdup(strerror(error));
}

static int wasiFamily(int family)
{
    switch (family) {
        case CJ_INET: return AF_INET;
        case CJ_INET6: return AF_INET6;
        default: return fail(EAFNOSUPPORT);
    }
}

// The port is already in network order. CJ buffers need not have WASI's 16-byte alignment.
static int toWasi(const SockAddr* src, Address* dest, socklen_t* size)
{
    uint16_t family;
    if (!src || !src->sockaddr || src->addrLen < sizeof(family)) {
        return fail(EINVAL);
    }
    memcpy(&family, src->sockaddr, sizeof(family));
    int native = wasiFamily(family);
    if (native < 0) {
        return -1;
    }
    if (src->addrLen != (family == CJ_INET ? CJ_INET_LEN : CJ_INET6_LEN)) {
        return fail(EINVAL);
    }
    memset(dest, 0, sizeof(*dest));
    memcpy(dest, src->sockaddr, src->addrLen);
    dest->ss_family = native;
    *size = native == AF_INET ? sizeof(struct sockaddr_in) : sizeof(struct sockaddr_in6);
    return 0;
}

static int fromWasi(const Address* src, socklen_t size, SockAddr* dest)
{
    uint16_t family;
    socklen_t len;
    if (src->ss_family == AF_INET && size == sizeof(struct sockaddr_in)) {
        family = CJ_INET;
        len = CJ_INET_LEN;
    } else if (src->ss_family == AF_INET6 && size == sizeof(struct sockaddr_in6)) {
        family = CJ_INET6;
        len = CJ_INET6_LEN;
    } else {
        return fail(EAFNOSUPPORT);
    }
    if (!dest || !dest->sockaddr || dest->addrLen < len) {
        return fail(EINVAL);
    }
    memcpy(dest->sockaddr, src, len);
    memcpy(dest->sockaddr, &family, sizeof(family));
    dest->addrLen = len;
    return 0;
}

// socket_buffer.c passes -1 as an unsigned timeout for an unlimited receive.
static uint64_t deadline(uint64_t timeout)
{
    if (timeout == UINT64_MAX) {
        return UINT64_MAX;
    }
    uint64_t now = monotonic_clock_now();
    return timeout >= UINT64_MAX - now ? UINT64_MAX - 1 : now + timeout;
}

static int checkedFd(int64_t sock)
{
    return sock < 0 || sock > INT_MAX ? fail(EBADF) : (int)sock;
}

static int waitReady(int64_t sock, short events, uint64_t end)
{
    int fd = checkedFd(sock);
    if (fd < 0) {
        return -1;
    }
    struct pollfd pfd = {.fd = fd, .events = events};
    for (;;) {
        int millis = -1;
        if (end != UINT64_MAX) {
            uint64_t now = monotonic_clock_now();
            if (now >= end) {
                return fail(ETIMEDOUT);
            }
            uint64_t remaining = 1 + (end - now - 1) / 1000000;
            millis = remaining > INT_MAX ? INT_MAX : (int)remaining;
        }
        int rc = poll(&pfd, 1, millis);
        if (rc > 0) {
            return (pfd.revents & POLLNVAL) ? fail(EBADF) : 0;
        }
        if (rc < 0 && errno != EINTR) {
            return fail(errno);
        }
        // A clamped wait or an incomplete finish-connect can also return zero.
    }
}

int CJ_MRT_TcpsockInit(void) { return 0; }
int CJ_MRT_UdpsockInit(void) { return 0; }
int CJ_MRT_RawsockInit(void) { return -1; }
int CJ_MRT_DomainsockInit(void) { return -1; }

int64_t CJ_MRT_SockCreate(int domain, int type, int protocol, const char* net)
{
    int family = wasiFamily(domain);
    int kind;
    if (net && strcmp(net, "tcp") == 0 && type == CJ_STREAM && (!protocol || protocol == IPPROTO_TCP)) {
        kind = SOCK_STREAM;
    } else if (net && strcmp(net, "udp") == 0 && type == CJ_DGRAM && (!protocol || protocol == IPPROTO_UDP)) {
        kind = SOCK_DGRAM;
    } else {
        return fail(ENOTSUP);
    }
    if (family < 0) {
        return -1;
    }
    int fd = socket(family, kind | SOCK_NONBLOCK, protocol);
    return fd < 0 ? fail(errno) : fd;
}

int64_t CJ_MRT_SockListen(int64_t sock, int backlog)
{
    int fd = checkedFd(sock);
    if (fd < 0) {
        return -1;
    }
    return listen(fd, backlog) < 0 ? fail(errno) : sock;
}

int64_t CJ_MRT_SockBind(int64_t sock, const SockAddr* local, int backlog)
{
    int fd = checkedFd(sock);
    if (fd < 0) {
        return -1;
    }
    Address addr;
    socklen_t len;
    if (toWasi(local, &addr, &len) < 0) {
        return -1;
    }
    if (bind(fd, (struct sockaddr*)&addr, len) < 0) {
        return fail(errno);
    }
    return backlog < 0 ? sock : CJ_MRT_SockListen(fd, backlog);
}

int64_t CJ_MRT_SockAcceptTimeout(int64_t sock, SockAddr* peer, uint64_t timeout)
{
    int fd = checkedFd(sock);
    if (fd < 0) {
        return -1;
    }
    uint64_t end = deadline(timeout);
    for (;;) {
        Address addr = {0};
        socklen_t len = sizeof(addr);
        int accepted = accept4(fd, (struct sockaddr*)&addr, &len, SOCK_NONBLOCK);
        if (accepted >= 0) {
            if (fromWasi(&addr, len, peer) < 0) {
                close(accepted);
                return -1;
            }
            return accepted;
        }
        if (errno != EAGAIN) {
            return fail(errno);
        }
        if (waitReady(fd, POLLIN, end) < 0) {
            return -1;
        }
    }
}

int64_t CJ_MRT_SockAccept(int64_t sock, SockAddr* peer)
{
    return CJ_MRT_SockAcceptTimeout(sock, peer, UINT64_MAX);
}

int64_t CJ_MRT_SockConnectTimeout(int64_t sock, const SockAddr* local, const SockAddr* peer, uint64_t timeout)
{
    int fd = checkedFd(sock);
    if (fd < 0) {
        return -1;
    }
    uint64_t end = deadline(timeout);
    Address addr;
    socklen_t len;
    if (toWasi(peer, &addr, &len) < 0 || (local && CJ_MRT_SockBind(fd, local, -1) < 0)) {
        return -1;
    }
    if (connect(fd, (struct sockaddr*)&addr, len) == 0) {
        return sock;
    }
    if (errno != EINPROGRESS) {
        return fail(errno);
    }
    if (waitReady(fd, POLLOUT, end) < 0) {
        return -1;
    }
    int error;
    len = sizeof(error);
    if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &len) < 0) {
        return fail(errno);
    }
    return error ? fail(error) : sock;
}

int64_t CJ_MRT_SockConnect(int64_t sock, const SockAddr* local, const SockAddr* peer)
{
    return CJ_MRT_SockConnectTimeout(sock, local, peer, UINT64_MAX);
}

int CJ_MRT_SockDisconnect(int64_t sock, bool ipv6)
{
    int fd = checkedFd(sock);
    if (fd < 0) {
        return -1;
    }
    (void)ipv6;
    struct sockaddr addr = {.sa_family = AF_UNSPEC};
    return connect(fd, &addr, sizeof(addr)) < 0 ? fail(errno) : 0;
}

int CJ_MRT_SockShutdown(int64_t sock)
{
    int fd = checkedFd(sock);
    if (fd < 0) {
        return -1;
    }
    return shutdown(fd, SHUT_RDWR) < 0 ? fail(errno) : 0;
}

int CJ_MRT_SockClose(int64_t sock)
{
    int fd = checkedFd(sock);
    if (fd < 0) {
        return -1;
    }
    return close(fd) < 0 ? fail(errno) : 0;
}

int CJ_MRT_SockLocalAddrGet(int64_t sock, SockAddr* dest)
{
    int fd = checkedFd(sock);
    if (fd < 0) {
        return -1;
    }
    Address addr = {0};
    socklen_t len = sizeof(addr);
    return getsockname(fd, (struct sockaddr*)&addr, &len) < 0 ? fail(errno) : fromWasi(&addr, len, dest);
}

int CJ_MRT_SockPeerAddrGet(int64_t sock, SockAddr* dest)
{
    int fd = checkedFd(sock);
    if (fd < 0) {
        return -1;
    }
    Address addr = {0};
    socklen_t len = sizeof(addr);
    return getpeername(fd, (struct sockaddr*)&addr, &len) < 0 ? fail(errno) : fromWasi(&addr, len, dest);
}

int CJ_MRT_SockWaitRecvTimeout(int64_t sock, uint64_t timeout)
{
    return waitReady(sock, POLLIN, deadline(timeout));
}

int CJ_MRT_SockWaitSendTimeout(int64_t sock, uint64_t timeout)
{
    return waitReady(sock, POLLOUT, deadline(timeout));
}

int CJ_MRT_SockWaitRecv(int64_t sock) { return waitReady(sock, POLLIN, UINT64_MAX); }
int CJ_MRT_SockWaitSend(int64_t sock) { return waitReady(sock, POLLOUT, UINT64_MAX); }

static int checkedIoFd(int64_t sock, const void* buf, unsigned len)
{
    // The FFI passes UInt32 lengths, but byte counts are returned as signed int.
    if (len > INT_MAX || (len > 0 && !buf)) {
        return fail(EINVAL);
    }
    return checkedFd(sock);
}

int CJ_MRT_SockSendNonBlock(int64_t sock, const char* buf, unsigned len, int flags)
{
    int fd = checkedIoFd(sock, buf, len);
    if (fd < 0) {
        return -1;
    }
    int rc = send(fd, buf, len, flags);
    return rc < 0 ? fail(errno) : rc;
}

int CJ_MRT_SockSendtoNonBlock(int64_t sock, const char* buf, unsigned len, int flags, const SockAddr* dest)
{
    int fd = checkedIoFd(sock, buf, len);
    if (fd < 0) {
        return -1;
    }
    Address addr;
    socklen_t size;
    if (toWasi(dest, &addr, &size) < 0) {
        return -1;
    }
    int rc = sendto(fd, buf, len, flags, (struct sockaddr*)&addr, size);
    // UdpSocket.send passes the connected address. SDK 25 requires a null destination
    // in that state. Never redirect a packet addressed to a different peer.
    if (rc < 0 && errno == EISCONN) {
        Address peer = {0};
        socklen_t peerSize = sizeof(peer);
        if (getpeername(fd, (struct sockaddr*)&peer, &peerSize) < 0) {
            return fail(errno);
        }
        size_t fields = addr.ss_family == AF_INET ? 8 : CJ_INET6_LEN;
        if (peerSize != size || memcmp(&peer, &addr, fields) != 0) {
            return fail(EISCONN);
        }
        return CJ_MRT_SockSendNonBlock(fd, buf, len, flags);
    }
    return rc < 0 ? fail(errno) : rc;
}

int CJ_MRT_SockRecvNonBlock(int64_t sock, void* buf, unsigned len, int flags)
{
    int fd = checkedIoFd(sock, buf, len);
    if (fd < 0) {
        return -1;
    }
    int rc = recv(fd, buf, len, flags);
    return rc < 0 ? fail(errno) : rc;
}

int CJ_MRT_SockRecvfromNonBlock(int64_t sock, void* buf, unsigned len, int flags, SockAddr* src)
{
    int fd = checkedIoFd(sock, buf, len);
    if (fd < 0) {
        return -1;
    }
    Address addr = {0};
    socklen_t size = sizeof(addr);
    // UdpSocket.receiveFrom reports the full datagram size even on truncation.
    int rc = recvfrom(fd, buf, len, flags | MSG_TRUNC, (struct sockaddr*)&addr, &size);
    if (rc < 0) {
        return fail(errno);
    }
    return fromWasi(&addr, size, src) < 0 ? -1 : rc;
}

int CJ_SockSendtoTimeout(int64_t sock, const char* buf, unsigned len, int flags, const SockAddr* dest, uint64_t timeout)
{
    uint64_t end = deadline(timeout);
    for (;;) {
        int rc = dest ? CJ_MRT_SockSendtoNonBlock(sock, buf, len, flags, dest)
                      : CJ_MRT_SockSendNonBlock(sock, buf, len, flags);
        if (rc >= 0 || socketError != CJ_AGAIN || waitReady(sock, POLLOUT, end) < 0) {
            return rc;
        }
    }
}

int CJ_MRT_SockSendto(int64_t sock, const char* buf, unsigned len, int flags, const SockAddr* dest)
{
    return CJ_SockSendtoTimeout(sock, buf, len, flags, dest, UINT64_MAX);
}

int CJ_MRT_SockSendTimeout(int64_t sock, const char* buf, unsigned len, int flags, uint64_t timeout)
{
    return CJ_SockSendtoTimeout(sock, buf, len, flags, NULL, timeout);
}

int CJ_MRT_SockSend(int64_t sock, const char* buf, unsigned len, int flags)
{
    return CJ_MRT_SockSendTimeout(sock, buf, len, flags, UINT64_MAX);
}

int CJ_MRT_SockRecvfromTimeout(int64_t sock, void* buf, unsigned len, int flags, SockAddr* src, uint64_t timeout)
{
    uint64_t end = deadline(timeout);
    for (;;) {
        int rc = src ? CJ_MRT_SockRecvfromNonBlock(sock, buf, len, flags, src)
                     : CJ_MRT_SockRecvNonBlock(sock, buf, len, flags);
        if (rc >= 0 || socketError != CJ_AGAIN || waitReady(sock, POLLIN, end) < 0) {
            return rc;
        }
    }
}

int CJ_MRT_SockRecvTimeout(int64_t sock, const char* buf, unsigned len, int flags, uint64_t timeout)
{
    return CJ_MRT_SockRecvfromTimeout(sock, (void*)buf, len, flags, NULL, timeout);
}

int CJ_MRT_SockRecv(int64_t sock, const char* buf, unsigned len, int flags)
{
    return CJ_MRT_SockRecvTimeout(sock, buf, len, flags, UINT64_MAX);
}

// Only integer options implemented by wasi-libc 25 are exposed. The option
// numbers in this list match std.net, but SOL_SOCKET and some results differ.
static int optionLevel(int level, int option)
{
    switch (level) {
        case CJ_SOL_SOCKET:
            switch (option) {
                case SO_REUSEADDR:
                case SO_TYPE:
                case SO_ERROR:
                case SO_SNDBUF:
                case SO_RCVBUF:
                case SO_KEEPALIVE:
                case SO_ACCEPTCONN:
                case SO_PROTOCOL:
                case SO_DOMAIN: return SOL_SOCKET;
            }
            break;
        case IPPROTO_TCP:
            if (option == TCP_NODELAY || option == TCP_KEEPIDLE || option == TCP_KEEPINTVL || option == TCP_KEEPCNT) {
                return SOL_TCP;
            }
            break;
        case IPPROTO_IP:
            if (option == IP_TTL) {
                return SOL_IP;
            }
            break;
        case IPPROTO_IPV6:
            if (option == IPV6_UNICAST_HOPS) {
                return SOL_IPV6;
            }
            break;
    }
    return fail(ENOTSUP);
}

int CJ_SockOptionGet(int64_t sock, int level, int option, void* value, int* len)
{
    int fd = checkedFd(sock);
    if (fd < 0) {
        return -1;
    }
    if (!value || !len || *len < (int)sizeof(int)) {
        return fail(EINVAL);
    }
    int native = optionLevel(level, option);
    if (native < 0) {
        return -1;
    }
    int result;
    socklen_t size = sizeof(result);
    if (getsockopt(fd, native, option, &result, &size) < 0) {
        return fail(errno);
    }
    if (native == SOL_SOCKET && option == SO_TYPE) {
        result = result == SOCK_STREAM ? CJ_STREAM : CJ_DGRAM;
    } else if (native == SOL_SOCKET && option == SO_DOMAIN) {
        result = result == AF_INET ? CJ_INET : CJ_INET6;
    }
    memcpy(value, &result, sizeof(result));
    *len = sizeof(result);
    return 0;
}

int CJ_SockOptionSet(int64_t sock, int level, int option, const void* value, int len)
{
    int fd = checkedFd(sock);
    if (fd < 0) {
        return -1;
    }
    if (!value || len != sizeof(int)) {
        return fail(EINVAL);
    }
    int native = optionLevel(level, option);
    if (native < 0) {
        return -1;
    }
    int input;
    memcpy(&input, value, sizeof(input));
    return setsockopt(fd, native, option, &input, sizeof(input)) < 0 ? fail(errno) : 0;
}

// Returns the value, or -1 on failure. An option can also hold -1: CJ_SockErrnoGet is 0 only after a success.
int CJ_GetOptionInt(int64_t sock, int level, int option)
{
    int value = 0;
    int len = sizeof(value);
    if (CJ_SockOptionGet(sock, level, option, &value, &len) < 0) {
        return -1;
    }
    socketError = 0;
    return value;
}

int CJ_SetOptionInt(int64_t sock, int level, int option, int value)
{
    return CJ_SockOptionSet(sock, level, option, &value, sizeof(value));
}

typedef struct {
    uint32_t enabled;
    uint32_t idle;
    uint32_t interval;
    uint32_t count;
} KeepAlive;

int CJ_SockKeepAliveSet(int64_t sock, const KeepAlive* cfg)
{
    if (!cfg || cfg->idle > INT_MAX || cfg->interval > INT_MAX || cfg->count > INT_MAX) {
        return fail(EINVAL);
    }
    if (cfg->enabled && (CJ_SetOptionInt(sock, IPPROTO_TCP, TCP_KEEPIDLE, cfg->idle) < 0 ||
        CJ_SetOptionInt(sock, IPPROTO_TCP, TCP_KEEPINTVL, cfg->interval) < 0 ||
        CJ_SetOptionInt(sock, IPPROTO_TCP, TCP_KEEPCNT, cfg->count) < 0)) {
        return -1;
    }
    return CJ_SetOptionInt(sock, CJ_SOL_SOCKET, SO_KEEPALIVE, cfg->enabled);
}

SockAddr* CJ_RawAddressCreate(void* bytes, uint32_t len)
{
    // Raw sockets are rejected by SockCreate, including raw TCP/UDP handles.
    (void)bytes;
    (void)len;
    fail(ENOTSUP);
    return NULL;
}

uint32_t CJ_RawAddressLenGet(const SockAddr* addr) { return addr ? addr->addrLen : 0; }
void CJ_RawAddressDestroy(SockAddr* addr) { free(addr); }

// SDK 25 getaddrinfo does not drop its resolve-address-stream. Use its public
// wasi:sockets bindings so the stream and pollables have explicit lifetimes.
// Only address lookups (no service or canonical name) are requested by dns.cj.
_Static_assert(sizeof(struct addrinfo) == 32 && offsetof(struct addrinfo, ai_addrlen) == 16 &&
    offsetof(struct addrinfo, ai_addr) == 20 && offsetof(struct addrinfo, ai_canonname) == 24 &&
    offsetof(struct addrinfo, ai_next) == 28, "std.net.AddrInfo");

typedef struct {
    struct addrinfo info;
    Address addr;
} LookupResult;

struct sockaddr* CJ_SOCKET_GetAddrFromAddrinfo(const struct addrinfo* info)
{
    return info->ai_addr;
}

void CJ_WasiFreeAddrInfo(struct addrinfo* result)
{
    while (result) {
        struct addrinfo* next = result->ai_next;
        free(result);
        result = next;
    }
}

static int resolve(ip_name_lookup_borrow_resolve_address_stream_t stream, int family, struct addrinfo** tail)
{
    for (;;) {
        ip_name_lookup_option_ip_address_t item;
        ip_name_lookup_error_code_t error;
        if (!ip_name_lookup_method_resolve_address_stream_resolve_next_address(stream, &item, &error)) {
            if (error != NETWORK_ERROR_CODE_WOULD_BLOCK) {
                return EAI_FAIL;
            }
            poll_own_pollable_t ready = ip_name_lookup_method_resolve_address_stream_subscribe(stream);
            poll_method_pollable_block(poll_borrow_pollable(ready));
            poll_pollable_drop_own(ready);
            continue;
        }
        if (!item.is_some) {
            return 0;
        }
        bool v4 = item.val.tag == NETWORK_IP_ADDRESS_IPV4;
        if (family != AF_UNSPEC && family != (v4 ? AF_INET : AF_INET6)) {
            continue;
        }
        LookupResult* node = calloc(1, sizeof(*node));
        if (!node) {
            return EAI_MEMORY;
        }
        node->info.ai_family = node->addr.ss_family = v4 ? CJ_INET : CJ_INET6;
        node->info.ai_socktype = CJ_STREAM;
        node->info.ai_addrlen = v4 ? CJ_INET_LEN : CJ_INET6_LEN;
        node->info.ai_addr = (struct sockaddr*)&node->addr;
        if (v4) {
            network_ipv4_address_t ip = item.val.val.ipv4;
            uint8_t bytes[] = {ip.f0, ip.f1, ip.f2, ip.f3};
            memcpy((char*)&node->addr + 4, bytes, sizeof(bytes));
        } else {
            network_ipv6_address_t ip = item.val.val.ipv6;
            uint16_t words[] = {htons(ip.f0), htons(ip.f1), htons(ip.f2), htons(ip.f3),
                htons(ip.f4), htons(ip.f5), htons(ip.f6), htons(ip.f7)};
            memcpy((char*)&node->addr + 8, words, sizeof(words));
        }
        *tail = &node->info;
        tail = &node->info.ai_next;
    }
}

int CJ_WasiGetAddrInfo(const char* host, const char* service, const struct addrinfo* hints, struct addrinfo** result)
{
    if (!result) {
        return EAI_FAIL;
    }
    *result = NULL;
    if (!host) {
        return EAI_NONAME;
    }
    if (service) {
        return EAI_SERVICE;
    }
    int family = hints && hints->ai_family ? wasiFamily(hints->ai_family) : AF_UNSPEC;
    if (family < 0) {
        return EAI_FAMILY;
    }
    wasip2_string_t name = {.ptr = (uint8_t*)host, .len = strlen(host)};
    network_own_network_t network = instance_network_instance_network();
    ip_name_lookup_own_resolve_address_stream_t stream;
    ip_name_lookup_error_code_t error;
    int rc = EAI_FAIL;
    if (ip_name_lookup_resolve_addresses(network_borrow_network(network), &name, &stream, &error)) {
        rc = resolve(ip_name_lookup_borrow_resolve_address_stream(stream), family, result);
        ip_name_lookup_resolve_address_stream_drop_own(stream);
    }
    network_network_drop_own(network);
    if (rc != 0) {
        CJ_WasiFreeAddrInfo(*result);
        *result = NULL;
    }
    return rc;
}
