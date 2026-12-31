/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

// std.net over wasi:sockets@0.3.0. Every wait goes through the waitable set of CjWasmWasip3.c, so other
// Cangjie threads run while one waits for a socket.
//
// The lowered functions and typed built-ins are core imports of module "cjcj:wasip3/sockets". Whoever encodes
// the component wires them; stdlib/tests/wasm/run_net_wasip3.sh has the complete table. Functions that are
// `async` in WIT are lowered with `async`, and stream and future reads are `async` built-ins.

#include "socket_buffer.h"
#include <arpa/inet.h>
#include <errno.h>
#include <limits.h>
#include <netinet/tcp.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

// std.net uses the Linux constants and address layout even on wasm32.
enum {
    CJ_INET = 2, CJ_INET6 = 10, CJ_STREAM = 1, CJ_DGRAM = 2, CJ_SOL_SOCKET = 1,
    CJ_INET_LEN = 16, CJ_INET6_LEN = 28,
    CJ_INVALID = 0x100C0000, CJ_UNSUPPORTED = 0x100C0001, CJ_BAD_HANDLE = 0x100C0003,
    CJ_FD_LIMIT = 0x100C0004, CJ_TIMEOUT = 0x100C0005, CJ_AGAIN = 0x100C0007
};

typedef struct SockAddr SockAddr;
_Static_assert(sizeof(SockAddr) == 8 && offsetof(SockAddr, addrLen) == 4, "std.net.SockAddr");

// CjWasmWasip3.h
enum { SUBTASK_RETURNED = 2, COMPLETED = 0, DROPPED = 1 };
enum { EVENT_SUBTASK = 1, EVENT_STREAM_READ = 2, EVENT_STREAM_WRITE = 3, EVENT_FUTURE_READ = 4 };
#define BLOCKED 0xffffffffu
typedef uint32_t (*Cancel)(uint32_t handle);
extern uint32_t cjw_wasip3_await_operation_until(uint32_t handle, uint32_t event, Cancel cancel, uint64_t deadline);
extern uint32_t cjw_wasip3_await_subtask_until(uint32_t status, uint64_t deadline);
extern void cjw_wasip3_interrupt(uint32_t handle);
extern uint64_t cjw_wasip3_monotonic_now(void);
extern int32_t cjw_wasip3_sleep_ns(uint64_t ns);
extern void cjw_wasip3_stream_u8_new(uint32_t* outRx, uint32_t* outTx);
extern void cjw_wasip3_stream_u8_close_readable(uint32_t rx);
extern void cjw_wasip3_stream_u8_close_writable(uint32_t tx);
extern void cjw_wasip3_release_end(uint32_t handle);
extern void cjw_call_with_cleanup(void (*call)(void*), void* data, void (*cleanup)(void*, bool));

// Canonical ABI layouts of the WIT types.
typedef struct {
    uint8_t v6;
    union {
        struct { uint16_t port; uint8_t ip[4]; } four;
        struct { uint16_t port; uint32_t flow; uint16_t ip[8]; uint32_t scope; } six;
    };
} WasiAddr;
typedef struct {
    uint8_t v6;
    union { uint8_t four[4]; uint16_t six[8]; };
} WasiIp;
typedef struct {
    uint8_t code;
    struct { uint8_t some; char* text; uint32_t len; } other;
} WasiError;
typedef struct {
    uint8_t failed;
    union { uint32_t handle; uint32_t word; uint8_t byte; WasiAddr addr; WasiError error; };
} Result;
typedef struct {
    uint8_t failed;
    union { uint64_t value; WasiError error; };
} Result64;
typedef struct {
    uint8_t failed;
    union { struct { uint8_t* data; uint32_t len; WasiAddr from; } packet; WasiError error; };
} Received;
typedef struct {
    uint8_t failed;
    union { struct { WasiIp* items; uint32_t len; } list; WasiError error; };
} Resolved;
typedef struct { uint32_t self; WasiAddr peer; } ConnectArgs;
typedef struct { uint32_t self; const void* data; uint32_t len; uint8_t hasPeer; WasiAddr peer; } SendArgs;
_Static_assert(sizeof(WasiAddr) == 32 && offsetof(WasiAddr, four.port) == 4 && offsetof(WasiAddr, four.ip) == 6 &&
    offsetof(WasiAddr, six.flow) == 8 && offsetof(WasiAddr, six.ip) == 12 && offsetof(WasiAddr, six.scope) == 28,
    "ip-socket-address");
_Static_assert(sizeof(WasiIp) == 18 && offsetof(WasiIp, six) == 2, "ip-address");
_Static_assert(sizeof(WasiError) == 16 && offsetof(WasiError, other.text) == 8, "error-code");
_Static_assert(offsetof(Result, error) == 4 && offsetof(Result64, error) == 8, "result");
_Static_assert(sizeof(Received) == 44 && offsetof(Received, packet.from) == 12, "udp-socket.receive");
_Static_assert(sizeof(ConnectArgs) == 36 && offsetof(SendArgs, peer) == 16, "parameters");

#define IMPORT(name) __attribute__((import_module("cjcj:wasip3/sockets"), import_name(name))) extern
#define FLAT_ADDR uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, \
    uint32_t, uint32_t, uint32_t
typedef void Create(uint32_t family, Result* out);
typedef void SetAddr(uint32_t self, FLAT_ADDR, Result* out);
typedef void Get(uint32_t self, Result* out);
typedef void Set(uint32_t self, uint32_t value, Result* out);
typedef void Get64(uint32_t self, Result64* out);
typedef void Set64(uint32_t self, uint64_t value, Result* out);
IMPORT("tcp-create") Create tcpCreate;
IMPORT("tcp-bind") SetAddr tcpBind;
IMPORT("tcp-connect") uint32_t tcpConnect(const ConnectArgs* args, Result* out);
IMPORT("tcp-listen") Get tcpListen;
IMPORT("tcp-send") uint32_t tcpSend(uint32_t self, uint32_t rx);
IMPORT("tcp-receive") void tcpReceive(uint32_t self, uint32_t out[2]);
IMPORT("tcp-get-local-address") Get tcpLocal;
IMPORT("tcp-get-remote-address") Get tcpRemote;
IMPORT("tcp-set-listen-backlog-size") Set64 tcpSetBacklog;
IMPORT("tcp-get-keep-alive-enabled") Get tcpGetKeepAlive;
IMPORT("tcp-set-keep-alive-enabled") Set tcpSetKeepAlive;
IMPORT("tcp-get-keep-alive-idle-time") Get64 tcpGetKeepIdle;
IMPORT("tcp-set-keep-alive-idle-time") Set64 tcpSetKeepIdle;
IMPORT("tcp-get-keep-alive-interval") Get64 tcpGetKeepInterval;
IMPORT("tcp-set-keep-alive-interval") Set64 tcpSetKeepInterval;
IMPORT("tcp-get-keep-alive-count") Get tcpGetKeepCount;
IMPORT("tcp-set-keep-alive-count") Set tcpSetKeepCount;
IMPORT("tcp-get-hop-limit") Get tcpGetHopLimit;
IMPORT("tcp-set-hop-limit") Set tcpSetHopLimit;
IMPORT("tcp-get-receive-buffer-size") Get64 tcpGetReceiveBuffer;
IMPORT("tcp-set-receive-buffer-size") Set64 tcpSetReceiveBuffer;
IMPORT("tcp-get-send-buffer-size") Get64 tcpGetSendBuffer;
IMPORT("tcp-set-send-buffer-size") Set64 tcpSetSendBuffer;
IMPORT("tcp-drop") void tcpDrop(uint32_t self);
IMPORT("udp-create") Create udpCreate;
IMPORT("udp-bind") SetAddr udpBind;
IMPORT("udp-connect") SetAddr udpConnect;
IMPORT("udp-disconnect") Get udpDisconnect;
IMPORT("udp-send") uint32_t udpSend(const SendArgs* args, Result* out);
IMPORT("udp-receive") uint32_t udpReceive(uint32_t self, Received* out);
IMPORT("udp-get-local-address") Get udpLocal;
IMPORT("udp-get-remote-address") Get udpRemote;
IMPORT("udp-get-unicast-hop-limit") Get udpGetHopLimit;
IMPORT("udp-set-unicast-hop-limit") Set udpSetHopLimit;
IMPORT("udp-get-receive-buffer-size") Get64 udpGetReceiveBuffer;
IMPORT("udp-set-receive-buffer-size") Set64 udpSetReceiveBuffer;
IMPORT("udp-get-send-buffer-size") Get64 udpGetSendBuffer;
IMPORT("udp-set-send-buffer-size") Set64 udpSetSendBuffer;
IMPORT("udp-drop") void udpDrop(uint32_t self);
IMPORT("resolve-addresses") uint32_t resolveAddresses(const char* name, uint32_t len, Resolved* out);
// stream<tcp-socket> and future<result<_, error-code>>
IMPORT("stream-tcp-read") uint32_t incomingRead(uint32_t rx, uint32_t* out, uint32_t count);
IMPORT("stream-tcp-cancel-read") uint32_t incomingCancel(uint32_t rx);
IMPORT("stream-tcp-drop-readable") void incomingDrop(uint32_t rx);
IMPORT("future-result-read") uint32_t doneRead(uint32_t rx, Result* out);
IMPORT("future-result-cancel-read") uint32_t doneCancel(uint32_t rx);
IMPORT("future-result-drop-readable") void doneDrop(uint32_t rx);
// The runtime's own built-ins, for transfers with a deadline.
#define RUNTIME_IMPORT(name) __attribute__((import_module("cjcj:wasip3/async"), import_name(name))) extern
RUNTIME_IMPORT("stream-u8-read") uint32_t bytesRead(uint32_t rx, void* dst, uint32_t len);
RUNTIME_IMPORT("stream-u8-cancel-read") uint32_t bytesCancelRead(uint32_t rx);
RUNTIME_IMPORT("stream-u8-write") uint32_t bytesWrite(uint32_t tx, const void* src, uint32_t len);
RUNTIME_IMPORT("stream-u8-cancel-write") uint32_t bytesCancelWrite(uint32_t tx);

// One direction of a socket. `busy` is the waitable a suspended thread waits for, `end` the stream, or 0.
typedef struct {
    uint32_t busy, end, done;
    bool shut; // drop `end` as soon as it is idle
    int error; // why `end` is gone; 0 is an orderly end
} Half;
typedef struct {
    uint32_t handle;
    bool tcp, v6, closed, listening, full;
    int noDelay, reuseAddress;
    Half rx, tx;
    // What a wait for readability took from the host: bytes, a datagram or a connection.
    uint8_t* ahead;
    uint32_t aheadOffset, aheadLen, accepted;
    bool hasAhead;
    WasiAddr aheadFrom;
} Socket;

enum { FIRST_FD = 3, READ_AHEAD = 16384, MAX_TRANSFER = (1 << 28) - 1, RETRY_NS = 1000000 };
static Socket** sockets; // indexed by fd - FIRST_FD
static uint32_t capacity;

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

static void freeError(const WasiError* error, uint8_t otherCode)
{
    if (error->code == otherCode && error->other.some && error->other.len) { free(error->other.text); }
}

static int toErrno(const WasiError* error)
{
    static const int codes[] = {EACCES, ENOTSUP, EINVAL, ENOMEM, ETIMEDOUT, EINVAL, EADDRNOTAVAIL, EADDRINUSE,
        EHOSTUNREACH, ECONNREFUSED, EPIPE, ECONNRESET, ECONNABORTED, EMSGSIZE, EIO};
    enum { OTHER = sizeof(codes) / sizeof(codes[0]) - 1 };
    freeError(error, OTHER);
    return codes[error->code < OTHER ? error->code : OTHER];
}

static int check(const Result* result)
{
    return result->failed ? fail(toErrno(&result->error)) : 0;
}

static int toFamily(int family)
{
    return family == CJ_INET || family == CJ_INET6 ? family == CJ_INET6 : fail(EAFNOSUPPORT);
}

// CJ buffers have no particular alignment. Their ports and flow labels are in network order.
static int toWasi(const SockAddr* src, WasiAddr* dest)
{
    uint16_t family;
    if (!src || !src->sockaddr || src->addrLen < sizeof(family)) {
        return fail(EINVAL);
    }
    const uint8_t* raw = (const uint8_t*)src->sockaddr;
    memcpy(&family, raw, sizeof(family));
    int v6 = toFamily(family);
    if (v6 < 0) {
        return -1;
    }
    if (src->addrLen != (v6 ? CJ_INET6_LEN : CJ_INET_LEN)) {
        return fail(EINVAL);
    }
    memset(dest, 0, sizeof(*dest));
    dest->v6 = v6;
    uint16_t port;
    memcpy(&port, raw + 2, sizeof(port));
    if (!v6) {
        dest->four.port = ntohs(port);
        memcpy(dest->four.ip, raw + 4, sizeof(dest->four.ip));
        return 0;
    }
    dest->six.port = ntohs(port);
    memcpy(&dest->six.flow, raw + 4, sizeof(uint32_t));
    dest->six.flow = ntohl(dest->six.flow);
    memcpy(dest->six.ip, raw + 8, sizeof(dest->six.ip));
    for (int i = 0; i < 8; ++i) { dest->six.ip[i] = ntohs(dest->six.ip[i]); }
    memcpy(&dest->six.scope, raw + 24, sizeof(uint32_t));
    return 0;
}

static void writeIpv6(uint8_t* dest, const uint16_t words[8])
{
    for (int i = 0; i < 8; ++i) {
        dest[2 * i] = words[i] >> 8;
        dest[2 * i + 1] = (uint8_t)words[i];
    }
}

static int fromWasi(const WasiAddr* src, SockAddr* dest)
{
    socklen_t len = src->v6 ? CJ_INET6_LEN : CJ_INET_LEN;
    if (!dest || !dest->sockaddr || dest->addrLen < len) {
        return fail(EINVAL);
    }
    uint8_t* raw = (uint8_t*)dest->sockaddr;
    uint16_t family = src->v6 ? CJ_INET6 : CJ_INET;
    uint16_t port = htons(src->v6 ? src->six.port : src->four.port);
    memset(raw, 0, len);
    memcpy(raw, &family, sizeof(family));
    memcpy(raw + 2, &port, sizeof(port));
    if (src->v6) {
        uint32_t flow = htonl(src->six.flow);
        memcpy(raw + 4, &flow, sizeof(flow));
        writeIpv6(raw + 8, src->six.ip);
        memcpy(raw + 24, &src->six.scope, sizeof(uint32_t));
    } else {
        memcpy(raw + 4, src->four.ip, sizeof(src->four.ip));
    }
    dest->addrLen = len;
    return 0;
}

static bool sameAddr(const WasiAddr* a, const WasiAddr* b)
{
    return a->v6 == b->v6 && (a->v6
        ? a->six.port == b->six.port && a->six.scope == b->six.scope && !memcmp(a->six.ip, b->six.ip, sizeof(a->six.ip))
        : a->four.port == b->four.port && !memcmp(a->four.ip, b->four.ip, sizeof(a->four.ip)));
}

static void setAddr(SetAddr* call, uint32_t self, const WasiAddr* a, Result* out)
{
    if (a->v6) {
        const uint16_t* ip = a->six.ip;
        call(self, 1, a->six.port, a->six.flow, ip[0], ip[1], ip[2], ip[3], ip[4], ip[5], ip[6], ip[7], a->six.scope,
            out);
    } else {
        const uint8_t* ip = a->four.ip;
        call(self, 0, a->four.port, ip[0], ip[1], ip[2], ip[3], 0, 0, 0, 0, 0, 0, out);
    }
}

// socket_buffer.c passes -1 as an unsigned timeout for an unlimited receive.
static uint64_t deadline(uint64_t timeout)
{
    if (timeout == UINT64_MAX) {
        return UINT64_MAX;
    }
    uint64_t now = cjw_wasip3_monotonic_now();
    return timeout >= UINT64_MAX - now ? UINT64_MAX - 1 : now + timeout;
}

static Socket* find(int64_t fd)
{
    Socket* s = fd >= FIRST_FD && fd - FIRST_FD < capacity ? sockets[fd - FIRST_FD] : NULL;
    if (!s) { fail(EBADF); }
    return s;
}

static int64_t addSocket(uint32_t handle, bool tcp, bool v6)
{
    uint32_t slot = 0;
    while (slot < capacity && sockets[slot]) { ++slot; }
    if (slot == capacity) {
        uint32_t size = capacity ? capacity * 2 : 16;
        Socket** grown = realloc(sockets, size * sizeof(*grown));
        if (grown) {
            memset(grown + capacity, 0, (size - capacity) * sizeof(*grown));
            sockets = grown;
            capacity = size;
        }
    }
    Socket* s = slot < capacity ? calloc(1, sizeof(*s)) : NULL;
    if (!s) {
        (tcp ? tcpDrop : udpDrop)(handle);
        return fail(ENOMEM);
    }
    // WASI enables address reuse for TCP itself and does not expose either option.
    *s = (Socket){.handle = handle, .tcp = tcp, .v6 = v6, .reuseAddress = tcp};
    sockets[slot] = s;
    return (int64_t)slot + FIRST_FD;
}

static void dropHalf(Half* half, void (*drop)(uint32_t))
{
    if (!half->shut || half->busy) { return; }
    if (half->end) { drop(half->end); }
    if (half->done) { doneDrop(half->done); }
    half->end = half->done = 0;
}

// Drops what is no longer needed, except handles that a suspended thread still waits for.
static void settle(Socket* s)
{
    dropHalf(&s->rx, s->listening ? incomingDrop : cjw_wasip3_stream_u8_close_readable);
    dropHalf(&s->tx, cjw_wasip3_stream_u8_close_writable);
    if (!s->closed || s->rx.busy || s->tx.busy) { return; }
    if (s->accepted) { tcpDrop(s->accepted); }
    (s->tcp ? tcpDrop : udpDrop)(s->handle);
    free(s->ahead);
    free(s);
}

static void shut(Socket* s)
{
    s->rx.shut = s->tx.shut = true;
    if (s->rx.busy) { cjw_wasip3_interrupt(s->rx.busy); }
    if (s->tx.busy) { cjw_wasip3_interrupt(s->tx.busy); }
    settle(s);
}

typedef struct {
    Socket* socket;
    Half* half;
    uint32_t event;
    Cancel cancel;
    uint64_t end;
    uint32_t result;
    bool closed;
} Wait;

static void runWait(void* data)
{
    Wait* w = data;
    uint32_t handle = w->half->busy;
    w->result = w->event == EVENT_SUBTASK ? cjw_wasip3_await_subtask_until(handle << 4, w->end)
                                          : cjw_wasip3_await_operation_until(handle, w->event, w->cancel, w->end);
}

static void endWait(void* data, bool unwinding)
{
    (void)unwinding;
    Wait* w = data;
    w->half->busy = 0;
    w->closed = w->socket->closed;
    settle(w->socket);
}

// Waits for `handle` until `end`, then cancels the operation. CLOSED: another thread closed the socket, and
// `s` is gone. The operation may have completed even then.
#define CLOSED BLOCKED
static uint32_t await(Socket* s, Half* half, uint32_t handle, uint32_t event, Cancel cancel, uint64_t end)
{
    half->busy = handle;
    Wait w = {.socket = s, .half = half, .event = event, .cancel = cancel, .end = end};
    cjw_call_with_cleanup(runWait, &w, endWait);
    return w.closed ? CLOSED : w.result;
}

static uint32_t awaitCall(Socket* s, Half* half, uint32_t status, uint64_t end)
{
    return (status & 0xf) == SUBTASK_RETURNED ? SUBTASK_RETURNED
                                              : await(s, half, status >> 4, EVENT_SUBTASK, NULL, end);
}

static int cancelled(uint64_t end)
{
    return fail(end ? ETIMEDOUT : EAGAIN); // non-blocking operations pass 0
}

// The peer ended this direction. Its future tells why. Returns false if the socket was closed meanwhile.
static bool finish(Socket* s, Half* half)
{
    Result result = {0};
    uint32_t status = half->done ? doneRead(half->done, &result) : COMPLETED;
    if (status == BLOCKED) {
        status = await(s, half, half->done, EVENT_FUTURE_READ, doneCancel, UINT64_MAX);
    }
    int error = result.failed ? toErrno(&result.error) : 0;
    if (status == CLOSED) {
        return false;
    }
    half->error = error;
    half->shut = true;
    settle(s);
    return true;
}

static void startStreams(Socket* s)
{
    uint32_t rx;
    cjw_wasip3_stream_u8_new(&rx, &s->tx.end);
    cjw_wasip3_release_end(rx);
    s->tx.done = tcpSend(s->handle, rx);
    uint32_t received[2];
    tcpReceive(s->handle, received);
    s->rx.end = received[0];
    s->rx.done = received[1];
}

static uint32_t clamp(uint32_t len) { return len < MAX_TRANSFER ? len : MAX_TRANSFER; }

static int readTcp(Socket* s, void* buf, uint32_t len, uint64_t end)
{
    if (!s->rx.end) {
        return s->listening || !(s->rx.shut || s->rx.error) ? fail(ENOTCONN) : s->rx.error ? fail(s->rx.error) : 0;
    }
    if (s->listening) {
        return fail(ENOTCONN);
    }
    for (;;) {
        uint32_t result = bytesRead(s->rx.end, buf, clamp(len));
        if (result == BLOCKED) {
            result = await(s, &s->rx, s->rx.end, EVENT_STREAM_READ, bytesCancelRead, end);
            if (result == CLOSED) {
                return fail(EBADF);
            }
        }
        int count = (int)(result >> 4);
        if ((result & 0xf) == DROPPED && !finish(s, &s->rx)) {
            return count ? count : fail(EBADF);
        }
        if (count) {
            return count;
        }
        if (s->rx.shut) {
            return s->rx.error ? fail(s->rx.error) : 0;
        }
        if ((result & 0xf) != COMPLETED) {
            return cancelled(end);
        }
    }
}

static int writeTcp(Socket* s, const void* buf, uint32_t len, uint64_t end)
{
    if (!s->tx.end) {
        return fail(s->tx.error ? s->tx.error : s->tx.shut ? EPIPE : ENOTCONN);
    }
    if (!len) {
        return 0;
    }
    for (;;) {
        uint32_t result = bytesWrite(s->tx.end, buf, clamp(len));
        if (result == BLOCKED) {
            result = await(s, &s->tx, s->tx.end, EVENT_STREAM_WRITE, bytesCancelWrite, end);
            if (result == CLOSED) {
                return fail(EBADF);
            }
        }
        int count = (int)(result >> 4);
        if ((result & 0xf) == DROPPED && !finish(s, &s->tx)) {
            return count ? count : fail(EBADF);
        }
        if (count) {
            return count;
        }
        if (s->tx.shut) {
            return fail(s->tx.error ? s->tx.error : EPIPE);
        }
        if ((result & 0xf) != COMPLETED) {
            s->full = true;
            return cancelled(end);
        }
    }
}

static int receivePacket(Socket* s, Received* packet, uint64_t end)
{
    *packet = (Received){.failed = 1};
    uint32_t state = awaitCall(s, &s->rx, udpReceive(s->handle, packet), end);
    if (state == CLOSED) {
        if (packet->failed) { (void)toErrno(&packet->error); }
        else if (packet->packet.len) { free(packet->packet.data); }
        return fail(EBADF);
    }
    if (state != SUBTASK_RETURNED) {
        return s->rx.shut ? fail(EBADF) : cancelled(end);
    }
    return packet->failed ? fail(toErrno(&packet->error)) : 0;
}

static int takeConnection(Socket* s, uint32_t* out, uint64_t end)
{
    if (s->accepted) {
        *out = s->accepted;
        s->accepted = 0;
        return 0;
    }
    if (!s->listening || !s->rx.end) {
        return fail(EINVAL);
    }
    *out = 0;
    uint32_t result = incomingRead(s->rx.end, out, 1);
    if (result == BLOCKED) {
        result = await(s, &s->rx, s->rx.end, EVENT_STREAM_READ, incomingCancel, end);
        if (result == CLOSED) {
            if (*out) { tcpDrop(*out); }
            return fail(EBADF);
        }
    }
    if ((result & 0xf) == DROPPED) {
        s->rx.shut = true;
        settle(s);
    }
    if (result >> 4) {
        return 0;
    }
    return s->rx.shut ? fail(EINVAL) : cancelled(end);
}

int CJ_MRT_TcpsockInit(void) { return 0; }
int CJ_MRT_UdpsockInit(void) { return 0; }
int CJ_MRT_RawsockInit(void) { return -1; }
int CJ_MRT_DomainsockInit(void) { return -1; }

int64_t CJ_MRT_SockCreate(int domain, int type, int protocol, const char* net)
{
    bool tcp = net && strcmp(net, "tcp") == 0 && type == CJ_STREAM && (!protocol || protocol == IPPROTO_TCP);
    bool udp = net && strcmp(net, "udp") == 0 && type == CJ_DGRAM && (!protocol || protocol == IPPROTO_UDP);
    if (!tcp && !udp) {
        return fail(ENOTSUP);
    }
    int v6 = toFamily(domain);
    if (v6 < 0) {
        return -1;
    }
    Result result;
    (tcp ? tcpCreate : udpCreate)(v6, &result);
    return check(&result) < 0 ? -1 : addSocket(result.handle, tcp, v6);
}

int64_t CJ_MRT_SockListen(int64_t sock, int backlog)
{
    Socket* s = find(sock);
    if (!s) {
        return -1;
    }
    if (!s->tcp || s->listening) {
        return fail(s->tcp ? EINVAL : ENOTSUP);
    }
    Result result;
    if (backlog > 0) {
        tcpSetBacklog(s->handle, backlog, &result);
        if (check(&result) < 0) {
            return -1;
        }
    }
    tcpListen(s->handle, &result);
    if (check(&result) < 0) {
        return -1;
    }
    s->listening = true;
    s->rx.end = result.handle;
    return sock;
}

int64_t CJ_MRT_SockBind(int64_t sock, const SockAddr* local, int backlog)
{
    Socket* s = find(sock);
    WasiAddr addr;
    Result result;
    if (!s || toWasi(local, &addr) < 0) {
        return -1;
    }
    setAddr(s->tcp ? tcpBind : udpBind, s->handle, &addr, &result);
    if (check(&result) < 0) {
        return -1;
    }
    return backlog < 0 ? sock : CJ_MRT_SockListen(sock, backlog);
}

int64_t CJ_MRT_SockAcceptTimeout(int64_t sock, SockAddr* peer, uint64_t timeout)
{
    Socket* s = find(sock);
    if (!s) {
        return -1;
    }
    if (s->rx.busy) {
        return fail(EALREADY);
    }
    bool v6 = s->v6;
    uint32_t handle;
    if (takeConnection(s, &handle, deadline(timeout)) < 0) {
        return -1;
    }
    Result result;
    tcpRemote(handle, &result);
    if (check(&result) < 0 || fromWasi(&result.addr, peer) < 0) {
        tcpDrop(handle);
        return -1;
    }
    int64_t fd = addSocket(handle, true, v6);
    if (fd >= 0) { startStreams(find(fd)); }
    return fd;
}

int64_t CJ_MRT_SockAccept(int64_t sock, SockAddr* peer)
{
    return CJ_MRT_SockAcceptTimeout(sock, peer, UINT64_MAX);
}

int64_t CJ_MRT_SockConnectTimeout(int64_t sock, const SockAddr* local, const SockAddr* peer, uint64_t timeout)
{
    uint64_t end = deadline(timeout);
    Socket* s = find(sock);
    ConnectArgs args;
    if (!s || toWasi(peer, &args.peer) < 0 || (local && CJ_MRT_SockBind(sock, local, -1) < 0)) {
        return -1;
    }
    Result result = {0};
    if (!s->tcp) {
        setAddr(udpConnect, s->handle, &args.peer, &result);
        return check(&result) < 0 ? -1 : sock;
    }
    if (s->tx.busy) {
        return fail(EALREADY);
    }
    if (s->tx.end) {
        return fail(EISCONN);
    }
    args.self = s->handle;
    uint32_t state = awaitCall(s, &s->tx, tcpConnect(&args, &result), end);
    if (state == CLOSED) {
        if (result.failed) { (void)toErrno(&result.error); }
        return fail(EBADF);
    }
    if (state != SUBTASK_RETURNED) {
        return fail(s->tx.shut ? EBADF : ETIMEDOUT);
    }
    if (check(&result) < 0) {
        return -1;
    }
    if (!s->tx.shut) { startStreams(s); }
    return sock;
}

int64_t CJ_MRT_SockConnect(int64_t sock, const SockAddr* local, const SockAddr* peer)
{
    return CJ_MRT_SockConnectTimeout(sock, local, peer, UINT64_MAX);
}

int CJ_MRT_SockDisconnect(int64_t sock, bool ipv6)
{
    (void)ipv6;
    Socket* s = find(sock);
    if (!s) {
        return -1;
    }
    if (s->tcp) {
        return fail(ENOTSUP);
    }
    Result result;
    udpDisconnect(s->handle, &result);
    return check(&result);
}

int CJ_MRT_SockShutdown(int64_t sock)
{
    Socket* s = find(sock);
    if (!s) {
        return -1;
    }
    shut(s);
    return 0;
}

int CJ_MRT_SockClose(int64_t sock)
{
    Socket* s = find(sock);
    if (!s) {
        return -1;
    }
    sockets[sock - FIRST_FD] = NULL;
    s->closed = true;
    shut(s);
    return 0;
}

static int getAddr(int64_t sock, SockAddr* dest, Get* tcp, Get* udp)
{
    Socket* s = find(sock);
    if (!s) {
        return -1;
    }
    Result result;
    (s->tcp ? tcp : udp)(s->handle, &result);
    return check(&result) < 0 ? -1 : fromWasi(&result.addr, dest);
}

int CJ_MRT_SockLocalAddrGet(int64_t sock, SockAddr* dest) { return getAddr(sock, dest, tcpLocal, udpLocal); }
int CJ_MRT_SockPeerAddrGet(int64_t sock, SockAddr* dest) { return getAddr(sock, dest, tcpRemote, udpRemote); }

// A stream reports no readiness without data, so this takes some and the next receive returns it.
int CJ_MRT_SockWaitRecvTimeout(int64_t sock, uint64_t timeout)
{
    uint64_t end = deadline(timeout);
    Socket* s = find(sock);
    if (!s) {
        return -1;
    }
    if (s->hasAhead || s->accepted) {
        return 0;
    }
    if (s->rx.busy) {
        return fail(EALREADY);
    }
    if (s->listening) {
        uint32_t handle;
        if (takeConnection(s, &handle, end) < 0) {
            return -1;
        }
        s->accepted = handle;
        return 0;
    }
    if (!s->tcp) {
        Received packet;
        if (receivePacket(s, &packet, end) < 0) {
            return -1;
        }
        free(s->ahead);
        s->ahead = packet.packet.len ? packet.packet.data : NULL;
        s->aheadLen = packet.packet.len;
        s->aheadFrom = packet.packet.from;
        s->aheadOffset = 0;
        s->hasAhead = true;
        return 0;
    }
    if (!s->ahead && !(s->ahead = malloc(READ_AHEAD))) {
        return fail(ENOMEM);
    }
    int count = readTcp(s, s->ahead, READ_AHEAD, end);
    if (find(sock) != s) {
        return fail(EBADF);
    }
    if (count > 0) {
        s->aheadLen = count;
        s->aheadOffset = 0;
        s->hasAhead = true;
    }
    // The next receive reports an end or a connection error.
    return count < 0 && s->rx.end ? -1 : 0;
}

// Without data to write there is no event for writability either. Let the host and other threads run, then retry.
int CJ_MRT_SockWaitSendTimeout(int64_t sock, uint64_t timeout)
{
    uint64_t end = deadline(timeout);
    Socket* s = find(sock);
    if (!s) {
        return -1;
    }
    if (!s->full) {
        return 0;
    }
    uint64_t now = cjw_wasip3_monotonic_now();
    if (now >= end) {
        return fail(ETIMEDOUT);
    }
    s->full = false;
    (void)cjw_wasip3_sleep_ns(end - now < RETRY_NS ? end - now : RETRY_NS);
    return find(sock) ? 0 : -1;
}

int CJ_MRT_SockWaitRecv(int64_t sock) { return CJ_MRT_SockWaitRecvTimeout(sock, UINT64_MAX); }
int CJ_MRT_SockWaitSend(int64_t sock) { return CJ_MRT_SockWaitSendTimeout(sock, UINT64_MAX); }

static Socket* findForIo(int64_t sock, const void* buf, unsigned len, int flags)
{
    // The FFI passes UInt32 lengths, but byte counts are returned as signed int.
    if (len > INT_MAX || (len > 0 && !buf)) {
        fail(EINVAL);
        return NULL;
    }
    if (flags) {
        fail(ENOTSUP);
        return NULL;
    }
    return find(sock);
}

static int sendUntil(int64_t sock, const char* buf, unsigned len, int flags, const SockAddr* dest, uint64_t end)
{
    Socket* s = findForIo(sock, buf, len, flags);
    if (!s) {
        return -1;
    }
    if (s->tx.busy) {
        return fail(EALREADY);
    }
    if (s->tcp) {
        return writeTcp(s, buf, len, end);
    }
    SendArgs args = {.self = s->handle, .data = buf, .len = len, .hasPeer = dest != NULL};
    if (dest) {
        if (toWasi(dest, &args.peer) < 0) {
            return -1;
        }
        // UdpSocket.send passes the connected address. Never redirect a packet addressed to a different peer.
        Result remote;
        udpRemote(s->handle, &remote);
        if (remote.failed) {
            (void)toErrno(&remote.error);
        } else if (sameAddr(&remote.addr, &args.peer)) {
            args.hasPeer = 0;
        } else {
            return fail(EISCONN);
        }
    }
    Result result = {0};
    uint32_t state = awaitCall(s, &s->tx, udpSend(&args, &result), end);
    if (state == CLOSED) {
        if (result.failed) { (void)toErrno(&result.error); }
        return fail(EBADF);
    }
    if (state != SUBTASK_RETURNED) {
        s->full = true;
        return s->tx.shut ? fail(EBADF) : cancelled(end);
    }
    return check(&result) < 0 ? -1 : (int)len;
}

// `src` is NULL for a plain receive. With it, the result is the full datagram size even on truncation.
static int receiveUntil(int64_t sock, void* buf, unsigned len, int flags, SockAddr* src, uint64_t end)
{
    Socket* s = findForIo(sock, buf, len, flags);
    if (!s) {
        return -1;
    }
    if (s->rx.busy) {
        return fail(EALREADY);
    }
    if (s->tcp) {
        if (src && CJ_MRT_SockPeerAddrGet(sock, src) < 0) {
            return -1;
        }
        if (!len) {
            return 0;
        }
        if (!s->hasAhead) {
            return readTcp(s, buf, len, end);
        }
        uint32_t count = len < s->aheadLen - s->aheadOffset ? len : s->aheadLen - s->aheadOffset;
        memcpy(buf, s->ahead + s->aheadOffset, count);
        s->aheadOffset += count;
        s->hasAhead = s->aheadOffset < s->aheadLen;
        return (int)count;
    }
    Received packet;
    if (s->hasAhead) {
        packet.packet.data = s->ahead;
        packet.packet.len = s->aheadLen;
        packet.packet.from = s->aheadFrom;
        s->ahead = NULL;
        s->hasAhead = false;
    } else if (receivePacket(s, &packet, end) < 0) {
        return -1;
    }
    uint32_t size = packet.packet.len;
    uint32_t count = size < len ? size : len;
    if (count) { memcpy(buf, packet.packet.data, count); }
    if (size) { free(packet.packet.data); }
    if (!src) {
        return (int)count;
    }
    return fromWasi(&packet.packet.from, src) < 0 ? -1 : (int)size;
}

int CJ_MRT_SockSendNonBlock(int64_t sock, const char* buf, unsigned len, int flags)
{
    return sendUntil(sock, buf, len, flags, NULL, 0);
}

int CJ_MRT_SockSendtoNonBlock(int64_t sock, const char* buf, unsigned len, int flags, const SockAddr* dest)
{
    return sendUntil(sock, buf, len, flags, dest, 0);
}

int CJ_MRT_SockRecvNonBlock(int64_t sock, void* buf, unsigned len, int flags)
{
    return receiveUntil(sock, buf, len, flags, NULL, 0);
}

int CJ_MRT_SockRecvfromNonBlock(int64_t sock, void* buf, unsigned len, int flags, SockAddr* src)
{
    return receiveUntil(sock, buf, len, flags, src, 0);
}

int CJ_SockSendtoTimeout(int64_t sock, const char* buf, unsigned len, int flags, const SockAddr* dest, uint64_t timeout)
{
    return sendUntil(sock, buf, len, flags, dest, deadline(timeout));
}

int CJ_MRT_SockSendto(int64_t sock, const char* buf, unsigned len, int flags, const SockAddr* dest)
{
    return sendUntil(sock, buf, len, flags, dest, UINT64_MAX);
}

int CJ_MRT_SockSendTimeout(int64_t sock, const char* buf, unsigned len, int flags, uint64_t timeout)
{
    return sendUntil(sock, buf, len, flags, NULL, deadline(timeout));
}

int CJ_MRT_SockSend(int64_t sock, const char* buf, unsigned len, int flags)
{
    return sendUntil(sock, buf, len, flags, NULL, UINT64_MAX);
}

int CJ_MRT_SockRecvfromTimeout(int64_t sock, void* buf, unsigned len, int flags, SockAddr* src, uint64_t timeout)
{
    return receiveUntil(sock, buf, len, flags, src, deadline(timeout));
}

int CJ_MRT_SockRecvTimeout(int64_t sock, const char* buf, unsigned len, int flags, uint64_t timeout)
{
    return receiveUntil(sock, (void*)buf, len, flags, NULL, deadline(timeout));
}

int CJ_MRT_SockRecv(int64_t sock, const char* buf, unsigned len, int flags)
{
    return receiveUntil(sock, (void*)buf, len, flags, NULL, UINT64_MAX);
}

// The integer options of net_wasip2.c. wasi-libc numbers them like std.net, except for SOL_SOCKET.
typedef struct {
    int level, option;
    Get* get;
    Set* set;
    Get64* get64;
    Set64* set64;
    uint32_t scale; // host units per unit of the option
    uint8_t protocol; // of the socket
} Option;

static const Option options[] = {
    {CJ_SOL_SOCKET, SO_KEEPALIVE, tcpGetKeepAlive, tcpSetKeepAlive, NULL, NULL, 1, IPPROTO_TCP},
    {CJ_SOL_SOCKET, SO_RCVBUF, NULL, NULL, tcpGetReceiveBuffer, tcpSetReceiveBuffer, 1, IPPROTO_TCP},
    {CJ_SOL_SOCKET, SO_RCVBUF, NULL, NULL, udpGetReceiveBuffer, udpSetReceiveBuffer, 1, IPPROTO_UDP},
    {CJ_SOL_SOCKET, SO_SNDBUF, NULL, NULL, tcpGetSendBuffer, tcpSetSendBuffer, 1, IPPROTO_TCP},
    {CJ_SOL_SOCKET, SO_SNDBUF, NULL, NULL, udpGetSendBuffer, udpSetSendBuffer, 1, IPPROTO_UDP},
    {IPPROTO_TCP, TCP_KEEPIDLE, NULL, NULL, tcpGetKeepIdle, tcpSetKeepIdle, 1000000000, IPPROTO_TCP},
    {IPPROTO_TCP, TCP_KEEPINTVL, NULL, NULL, tcpGetKeepInterval, tcpSetKeepInterval, 1000000000, IPPROTO_TCP},
    {IPPROTO_TCP, TCP_KEEPCNT, tcpGetKeepCount, tcpSetKeepCount, NULL, NULL, 1, IPPROTO_TCP},
    {IPPROTO_IP, IP_TTL, tcpGetHopLimit, tcpSetHopLimit, NULL, NULL, 1, IPPROTO_TCP},
    {IPPROTO_IP, IP_TTL, udpGetHopLimit, udpSetHopLimit, NULL, NULL, 1, IPPROTO_UDP},
    {IPPROTO_IPV6, IPV6_UNICAST_HOPS, tcpGetHopLimit, tcpSetHopLimit, NULL, NULL, 1, IPPROTO_TCP},
    {IPPROTO_IPV6, IPV6_UNICAST_HOPS, udpGetHopLimit, udpSetHopLimit, NULL, NULL, 1, IPPROTO_UDP},
};

static const Option* findOption(const Socket* s, int level, int option)
{
    for (size_t i = 0; i < sizeof(options) / sizeof(options[0]); ++i) {
        const Option* o = &options[i];
        bool family = level == IPPROTO_IP ? !s->v6 : level == IPPROTO_IPV6 ? s->v6 : true;
        if (o->level == level && o->option == option && o->protocol == (s->tcp ? IPPROTO_TCP : IPPROTO_UDP) && family) {
            return o;
        }
    }
    fail(ENOTSUP);
    return NULL;
}

// Options without a host function that std.net still reads or sets. Returns NULL for any other option.
static int* localOption(Socket* s, int level, int option)
{
    if (level == CJ_SOL_SOCKET && option == SO_REUSEADDR) {
        return &s->reuseAddress;
    }
    return s->tcp && level == IPPROTO_TCP && option == TCP_NODELAY ? &s->noDelay : NULL;
}

static bool constantOption(const Socket* s, int level, int option, int* value)
{
    if (level != CJ_SOL_SOCKET) {
        return false;
    }
    switch (option) {
        case SO_TYPE: *value = s->tcp ? CJ_STREAM : CJ_DGRAM; return true;
        case SO_ERROR: *value = 0; return true; // every call reports its own error
        case SO_ACCEPTCONN: *value = s->listening; return true;
        case SO_PROTOCOL: *value = s->tcp ? IPPROTO_TCP : IPPROTO_UDP; return true;
        case SO_DOMAIN: *value = s->v6 ? CJ_INET6 : CJ_INET; return true;
    }
    return false;
}

static int getOption(Socket* s, int level, int option, int* value)
{
    const int* local = localOption(s, level, option);
    if (local) { *value = *local; }
    if (local || constantOption(s, level, option, value)) {
        return 0;
    }
    const Option* o = findOption(s, level, option);
    if (!o) {
        return -1;
    }
    if (o->get64) {
        Result64 result;
        o->get64(s->handle, &result);
        if (result.failed) {
            return fail(toErrno(&result.error));
        }
        uint64_t scaled = result.value / o->scale;
        *value = scaled > INT_MAX ? INT_MAX : (int)scaled;
        return 0;
    }
    Result result = {0};
    o->get(s->handle, &result);
    if (check(&result) < 0) {
        return -1;
    }
    // The hop limit and the keep-alive flag are single bytes.
    uint32_t word = option == TCP_KEEPCNT && level == IPPROTO_TCP ? result.word : result.byte;
    *value = word > INT_MAX ? INT_MAX : (int)word;
    return 0;
}

int CJ_SockOptionGet(int64_t sock, int level, int option, void* value, int* len)
{
    Socket* s = find(sock);
    if (!s) {
        return -1;
    }
    if (!value || !len || *len < (int)sizeof(int)) {
        return fail(EINVAL);
    }
    int result;
    if (getOption(s, level, option, &result) < 0) {
        return -1;
    }
    memcpy(value, &result, sizeof(result));
    *len = sizeof(result);
    return 0;
}

int CJ_SockOptionSet(int64_t sock, int level, int option, const void* value, int len)
{
    Socket* s = find(sock);
    if (!s) {
        return -1;
    }
    if (!value || len != sizeof(int)) {
        return fail(EINVAL);
    }
    int input;
    memcpy(&input, value, sizeof(input));
    int* local = localOption(s, level, option);
    if (local) {
        *local = input != 0;
        return 0;
    }
    const Option* o = findOption(s, level, option);
    if (!o) {
        return -1;
    }
    bool hops = level == IPPROTO_IP || level == IPPROTO_IPV6;
    if (option == SO_KEEPALIVE && level == CJ_SOL_SOCKET) { input = input != 0; }
    if (input < 0 || (hops && input > UINT8_MAX)) {
        return fail(EINVAL);
    }
    Result result;
    if (o->set64) { o->set64(s->handle, (uint64_t)input * o->scale, &result); }
    else { o->set(s->handle, input, &result); }
    return check(&result);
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

// Only address lookups (no service or canonical name) are requested by dns.cj.
_Static_assert(sizeof(struct addrinfo) == 32 && offsetof(struct addrinfo, ai_addrlen) == 16 &&
    offsetof(struct addrinfo, ai_addr) == 20 && offsetof(struct addrinfo, ai_canonname) == 24 &&
    offsetof(struct addrinfo, ai_next) == 28, "std.net.AddrInfo");

typedef struct {
    struct addrinfo info;
    struct sockaddr_storage addr;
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

static int lookupError(const WasiError* error)
{
    // access-denied, invalid-argument, name-unresolvable, temporary and permanent failure, other
    static const int codes[] = {EAI_FAIL, EAI_NONAME, EAI_NONAME, EAI_AGAIN, EAI_FAIL, EAI_FAIL};
    enum { OTHER = sizeof(codes) / sizeof(codes[0]) - 1 };
    freeError(error, OTHER);
    return codes[error->code < OTHER ? error->code : OTHER];
}

static int collect(const WasiIp* items, uint32_t count, int family, struct addrinfo** tail)
{
    for (uint32_t i = 0; i < count; ++i) {
        const WasiIp* ip = &items[i];
        if (family && family != (ip->v6 ? CJ_INET6 : CJ_INET)) {
            continue;
        }
        LookupResult* node = calloc(1, sizeof(*node));
        if (!node) {
            return EAI_MEMORY;
        }
        node->info.ai_family = ip->v6 ? CJ_INET6 : CJ_INET;
        node->info.ai_socktype = CJ_STREAM;
        node->info.ai_addrlen = ip->v6 ? CJ_INET6_LEN : CJ_INET_LEN;
        node->info.ai_addr = (struct sockaddr*)&node->addr;
        uint16_t type = node->info.ai_family;
        memcpy(&node->addr, &type, sizeof(type));
        if (ip->v6) { writeIpv6((uint8_t*)&node->addr + 8, ip->six); }
        else { memcpy((char*)&node->addr + 4, ip->four, sizeof(ip->four)); }
        *tail = &node->info;
        tail = &node->info.ai_next;
    }
    return 0;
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
    int family = hints ? hints->ai_family : 0;
    if (family && toFamily(family) < 0) {
        return EAI_FAMILY;
    }
    Resolved found;
    uint32_t status = resolveAddresses(host, strlen(host), &found);
    if (cjw_wasip3_await_subtask_until(status, UINT64_MAX) != SUBTASK_RETURNED) {
        return EAI_FAIL;
    }
    if (found.failed) {
        return lookupError(&found.error);
    }
    int rc = collect(found.list.items, found.list.len, family, result);
    if (found.list.len) { free(found.list.items); }
    if (rc != 0) {
        CJ_WasiFreeAddrInfo(*result);
        *result = NULL;
    }
    return rc;
}
