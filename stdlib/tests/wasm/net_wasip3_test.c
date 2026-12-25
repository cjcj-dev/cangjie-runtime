/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

// Drives net_wasip3.c from Cangjie threads on the real runtime and host: run_net_wasip3.sh.
#include "CjWasmHeap.h"
#include "CjWasmObjectModel.h"
#include "CjWasmWasip3.h"
#include "socket_buffer.h"
#include <arpa/inet.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char* name;
    int8_t kind;
    uint8_t flags;
    uint16_t fields;
    uint32_t size;
    const void* tib;
    uint8_t rest[24];
    const void* component;
} Type;
static const Type leaf = {.name = "Leaf", .kind = CJW_KIND_CLASS};
extern void* CJ_MCC_NewObject(const void*, uint32_t);
extern void CJ_MRT_CjRuntimeInit(void);
extern void CJ_MRT_SetCommandLineArgs(int, const char**);
extern void CJ_MRT_CjRuntimeStart(int (*entry)(void));

extern int CJ_SockErrnoGet(void);
extern int64_t CJ_MRT_SockCreate(int, int, int, const char*);
extern int64_t CJ_MRT_SockBind(int64_t, const struct SockAddr*, int);
extern int64_t CJ_MRT_SockAcceptTimeout(int64_t, struct SockAddr*, uint64_t);
extern int64_t CJ_MRT_SockConnectTimeout(int64_t, const struct SockAddr*, const struct SockAddr*, uint64_t);
extern int CJ_MRT_SockLocalAddrGet(int64_t, struct SockAddr*);
extern int CJ_MRT_SockPeerAddrGet(int64_t, struct SockAddr*);
extern int CJ_MRT_SockWaitRecvTimeout(int64_t, uint64_t);
extern int CJ_MRT_SockWaitSendTimeout(int64_t, uint64_t);
extern int CJ_MRT_SockSendNonBlock(int64_t, const char*, unsigned, int);
extern int CJ_MRT_SockRecvNonBlock(int64_t, void*, unsigned, int);
extern int CJ_MRT_SockDisconnect(int64_t, bool);
extern int CJ_GetOptionInt(int64_t, int, int);
extern int CJ_SetOptionInt(int64_t, int, int, int);
extern int CJ_WasiGetAddrInfo(const char*, const char*, const struct addrinfo*, struct addrinfo**);
extern void CJ_WasiFreeAddrInfo(struct addrinfo*);

enum { INET = 2, STREAM = 1, DGRAM = 2, BAD_HANDLE = 0x100C0003, TIMEOUT = 0x100C0005, AGAIN = 0x100C0007 };
#define MS 1000000ULL
#define LIMIT (5000 * MS)

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s (socket error %#x)\n", __func__, __LINE__, #cond, CJ_SockErrnoGet()); \
        exit(1); \
    } \
} while (0)

typedef void (*Body)(void*, void*, void*);
static void* futures[4]; // registered roots

static void Start(int i, Body body)
{
    futures[i] = CJ_MCC_NewObject(&leaf, 48);
    CJ_MCC_FutureInit(futures[i]);
    CHECK(CJ_MCC_NewCJThread((void*)body, futures[i], NULL) != NULL);
}
static void Join(int i) { CJ_MCC_FutureWait(futures[i], INT64_MAX); CHECK(CJ_MCC_FutureIsComplete(futures[i])); }
#define THREAD(name) static void name(void* unit, void* future, void* ti)
#define DONE() do { (void)unit; (void)ti; CJ_MCC_FutureNotifyAll(future); } while (0)

// std.net's IPv4 layout: family, network-order port, address.
typedef struct {
    struct SockAddr ref;
    uint8_t raw[32];
} Addr;
static struct SockAddr* Out(Addr* a)
{
    a->ref = (struct SockAddr){.sockaddr = (void*)a->raw, .addrLen = sizeof(a->raw)};
    return &a->ref;
}
static struct SockAddr* Loopback(Addr* a, uint16_t port)
{
    const uint8_t raw[16] = {INET, 0, port >> 8, (uint8_t)port, 127, 0, 0, 1};
    memcpy(a->raw, raw, sizeof(raw));
    a->ref = (struct SockAddr){.sockaddr = (void*)a->raw, .addrLen = sizeof(raw)};
    return &a->ref;
}
static bool Same(const Addr* a, const Addr* b) { return a->ref.addrLen == b->ref.addrLen && !memcmp(a->raw, b->raw, 8); }

static int64_t Open(bool tcp, Addr* bound, int backlog)
{
    int64_t s = CJ_MRT_SockCreate(INET, tcp ? STREAM : DGRAM, 0, tcp ? "tcp" : "udp");
    CHECK(s >= 0);
    Addr any;
    CHECK(CJ_MRT_SockBind(s, Loopback(&any, 0), backlog) == s);
    CHECK(CJ_MRT_SockLocalAddrGet(s, Out(bound)) == 0 && bound->ref.addrLen == 16);
    CHECK(bound->raw[0] == INET && (bound->raw[2] || bound->raw[3]) && bound->raw[4] == 127 && bound->raw[7] == 1);
    return s;
}
static int64_t Dial(Addr* to)
{
    int64_t s = CJ_MRT_SockCreate(INET, STREAM, 0, "tcp");
    CHECK(s >= 0);
    CHECK(CJ_MRT_SockConnectTimeout(s, NULL, &to->ref, LIMIT) == s);
    return s;
}
static int64_t Accept(int64_t listener, Addr* peer)
{
    int64_t s = CJ_MRT_SockAcceptTimeout(listener, Out(peer), LIMIT);
    CHECK(s >= 0);
    return s;
}

enum { TOTAL = 40000 };
static uint8_t source[TOTAL];
static int64_t listener, packets;
static Addr listenerAddr, packetsAddr, clientAddr, senderAddr;
static int started, finished;

// Three threads wait for TCP, UDP and DNS at once. The fourth, which starts last, satisfies the first two.
THREAD(TcpServer)
{
    ++started;
    Addr peer;
    int64_t s = Accept(listener, &peer);
    CHECK(Same(&peer, &clientAddr));
    static uint8_t sink[TOTAL];
    int done = 0, n;
    while ((n = CJ_MRT_SockRecvTimeout(s, (char*)sink + done, 7000, 0, LIMIT)) > 0) {
        done += n;
        CHECK(done <= TOTAL - 1);
        if (done > TOTAL - 7000) { break; }
    }
    while (done < TOTAL && (n = CJ_MRT_SockRecvTimeout(s, (char*)sink + done, TOTAL - done, 0, LIMIT)) > 0) { done += n; }
    CHECK(done == TOTAL && !memcmp(sink, source, TOTAL));
    char end = 0;
    CHECK(CJ_MRT_SockRecvTimeout(s, &end, 1, 0, LIMIT) == 0); // the client closed
    CHECK(CJ_MRT_SockClose(s) == 0);
    ++finished;
    DONE();
}
THREAD(UdpReceiver)
{
    ++started;
    char data[8];
    Addr from;
    CHECK(CJ_MRT_SockRecvfromTimeout(packets, data, sizeof(data), 0, Out(&from), LIMIT) == 5);
    CHECK(!memcmp(data, "first", 5) && Same(&from, &senderAddr));
    CHECK(CJ_MRT_SockRecvfromTimeout(packets, data, 2, 0, Out(&from), LIMIT) == 6); // truncated
    CHECK(!memcmp(data, "se", 2) && Same(&from, &senderAddr));
    ++finished;
    DONE();
}
THREAD(Resolver)
{
    ++started;
    struct addrinfo* list = NULL;
    CHECK(CJ_WasiGetAddrInfo("localhost", NULL, NULL, &list) == 0 && list);
    int v4 = 0;
    for (struct addrinfo* i = list; i; i = i->ai_next) {
        if (i->ai_family != INET) { continue; }
        CHECK(i->ai_addrlen == 16 && !memcmp((char*)i->ai_addr + 4, "\x7f\0\0\1", 4));
        ++v4;
    }
    CHECK(v4 > 0);
    CJ_WasiFreeAddrInfo(list);
    CHECK(CJ_WasiGetAddrInfo("name.invalid", NULL, NULL, &list) != 0 && !list);
    ++finished;
    DONE();
}
THREAD(Client)
{
    uint32_t waiting = cjw_wasip3_pending_waitables();
    fprintf(stderr, "waiting at once: %u host operations of %d threads\n", (unsigned)waiting, started);
    // Accept, receive and resolve, and the timers of the first two.
    CHECK(started == 3 && finished == 0 && waiting == 5);
    int64_t s = Dial(&listenerAddr);
    CHECK(CJ_MRT_SockLocalAddrGet(s, Out(&clientAddr)) == 0);
    Addr peer;
    CHECK(CJ_MRT_SockPeerAddrGet(s, Out(&peer)) == 0 && Same(&peer, &listenerAddr));
    for (int done = 0; done < TOTAL;) {
        int n = CJ_MRT_SockSendTimeout(s, (char*)source + done, TOTAL - done < 9000 ? TOTAL - done : 9000, 0, LIMIT);
        CHECK(n > 0);
        done += n;
    }
    CHECK(CJ_MRT_SockClose(s) == 0);
    int64_t u = Open(false, &senderAddr, -1);
    CHECK(CJ_SockSendtoTimeout(u, "first", 5, 0, &packetsAddr.ref, LIMIT) == 5);
    CHECK(CJ_MRT_SockSendto(u, "second", 6, 0, &packetsAddr.ref) == 6);
    CHECK(CJ_MRT_SockClose(u) == 0);
    DONE();
}
static void Concurrent(void)
{
    for (int i = 0; i < TOTAL; ++i) { source[i] = (uint8_t)(i * 31 + (i >> 8)); }
    uint64_t events = cjw_wasip3_completed_events();
    Start(0, TcpServer);
    Start(1, UdpReceiver);
    Start(2, Resolver);
    Start(3, Client);
    for (int i = 0; i < 4; ++i) { Join(i); }
    CHECK(finished == 3 && cjw_wasip3_completed_events() - events >= 3);
}

THREAD(Echo)
{
    Addr peer;
    char data[4];
    int64_t s = Accept(listener, &peer);
    CHECK(CJ_MRT_SockRecvTimeout(s, data, sizeof(data), 0, LIMIT) == 4 && !memcmp(data, "ping", 4));
    CHECK(CJ_MRT_SockSendTimeout(s, "pong", 4, 0, LIMIT) == 4);
    CHECK(CJ_MRT_SockClose(s) == 0);
    DONE();
}
static void RequestResponse(void)
{
    int64_t s = Dial(&listenerAddr);
    CHECK(CJ_MRT_SockSend(s, "ping", 4, 0) == 4);
    Start(0, Echo);
    char data[8];
    CHECK(CJ_MRT_SockRecv(s, data, sizeof(data), 0) == 4 && !memcmp(data, "pong", 4));
    CHECK(CJ_MRT_SockRecv(s, data, sizeof(data), 0) == 0);
    CHECK(CJ_MRT_SockRecv(s, data, sizeof(data), 0) == 0);
    Join(0);
    CHECK(CJ_MRT_SockClose(s) == 0 && CJ_MRT_SockClose(s) == -1 && CJ_SockErrnoGet() == BAD_HANDLE);
}

#define TIMES_OUT(call) do { \
    uint64_t from = cjw_wasip3_monotonic_now(); \
    CHECK((call) == -1 && CJ_SockErrnoGet() == TIMEOUT); \
    uint64_t took = cjw_wasip3_monotonic_now() - from; \
    CHECK(took >= 20 * MS && took < 2000 * MS); \
} while (0)
// Cancelled operations leave their sockets usable.
static void Deadlines(void)
{
    Addr peer;
    char data[8];
    TIMES_OUT(CJ_MRT_SockAcceptTimeout(listener, Out(&peer), 20 * MS));
    TIMES_OUT(CJ_MRT_SockRecvfromTimeout(packets, data, 8, 0, Out(&peer), 20 * MS));
    int64_t client = Dial(&listenerAddr), server = Accept(listener, &peer);
    TIMES_OUT(CJ_MRT_SockRecvTimeout(server, data, 8, 0, 20 * MS));
    TIMES_OUT(CJ_MRT_SockWaitRecvTimeout(server, 20 * MS));
    CHECK(CJ_MRT_SockRecvNonBlock(server, data, 8, 0) == -1 && CJ_SockErrnoGet() == AGAIN);
    CHECK(CJ_MRT_SockSend(client, "abcdef", 6, 0) == 6);
    CHECK(CJ_MRT_SockWaitRecvTimeout(server, LIMIT) == 0);
    CHECK(CJ_MRT_SockRecvNonBlock(server, data, 4, 0) == 4 && !memcmp(data, "abcd", 4));
    CHECK(CJ_MRT_SockRecvTimeout(server, data, 8, 0, LIMIT) == 2 && !memcmp(data, "ef", 2));

    // Fill the connection until it pushes back, then drain it.
    int sent = 0, received = 0, n;
    while ((n = CJ_MRT_SockSendNonBlock(client, (char*)source, TOTAL, 0)) > 0) { sent += n; }
    CHECK(n == -1 && CJ_SockErrnoGet() == AGAIN && sent > 0);
    CHECK(CJ_MRT_SockWaitSendTimeout(client, LIMIT) == 0);
    static char sink[65536];
    while (received < sent && (n = CJ_MRT_SockRecvTimeout(server, sink, sizeof(sink), 0, LIMIT)) > 0) { received += n; }
    CHECK(received == sent);
    CHECK(CJ_MRT_SockWaitSendTimeout(client, LIMIT) == 0);
    CHECK(CJ_MRT_SockSendTimeout(client, "x", 1, 0, LIMIT) == 1);
    CHECK(CJ_MRT_SockRecvTimeout(server, data, 8, 0, LIMIT) == 1 && data[0] == 'x');
    CHECK(CJ_MRT_SockClose(client) == 0 && CJ_MRT_SockClose(server) == 0);
}

static int64_t shared;
static int interrupted;
THREAD(BlockedReader)
{
    char data[8];
    Addr from;
    int rc = interrupted ? CJ_MRT_SockRecvfromTimeout(shared, data, 8, 0, Out(&from), UINT64_MAX)
                         : CJ_MRT_SockRecv(shared, data, 8, 0);
    CHECK(rc == -1 && CJ_SockErrnoGet() == BAD_HANDLE);
    ++interrupted;
    DONE();
}
THREAD(Closer)
{
    CHECK(cjw_wasip3_pending_waitables() == 1);
    CHECK(CJ_MRT_SockClose(shared) == 0);
    DONE();
}
static void CloseWhileWaiting(void)
{
    Addr peer;
    int64_t client = Dial(&listenerAddr);
    shared = Accept(listener, &peer);
    Start(0, BlockedReader);
    Start(1, Closer);
    Join(0);
    Join(1);
    char data = 0;
    CHECK(CJ_MRT_SockRecvTimeout(client, &data, 1, 0, LIMIT) == 0); // the close reached the peer
    CHECK(CJ_MRT_SockClose(client) == 0);
    shared = Open(false, &peer, -1);
    Start(0, BlockedReader);
    Start(1, Closer);
    Join(0);
    Join(1);
    CHECK(interrupted == 2);
}

static void Details(void)
{
    char data[8];
    Addr addr, from;
    int64_t u = Open(false, &addr, -1);
    CHECK(CJ_MRT_SockConnectTimeout(u, NULL, &packetsAddr.ref, LIMIT) == u);
    CHECK(CJ_MRT_SockSend(u, "a", 1, 0) == 1 && CJ_MRT_SockSendto(u, "b", 1, 0, &packetsAddr.ref) == 1);
    CHECK(CJ_MRT_SockSendto(u, "c", 1, 0, &addr.ref) == -1); // connected to another peer
    CHECK(CJ_MRT_SockDisconnect(u, false) == 0);
    CHECK(CJ_MRT_SockSendto(u, "", 0, 0, &packetsAddr.ref) == 0);
    CHECK(CJ_MRT_SockRecvTimeout(packets, data, 8, 0, LIMIT) == 1 && data[0] == 'a');
    CHECK(CJ_MRT_SockWaitRecvTimeout(packets, LIMIT) == 0);
    CHECK(CJ_MRT_SockRecvfromTimeout(packets, data, 8, 0, Out(&from), LIMIT) == 1 && data[0] == 'b' && Same(&from, &addr));
    CHECK(CJ_MRT_SockRecvTimeout(packets, data, 8, 0, LIMIT) == 0);
    CHECK(CJ_MRT_SockClose(u) == 0);

    int64_t s = CJ_MRT_SockCreate(INET, STREAM, 0, "tcp");
    CHECK(CJ_SetOptionInt(s, 6, 1, 1) == 0 && CJ_GetOptionInt(s, 6, 1) == 1);   // TCP_NODELAY
    CHECK(CJ_SetOptionInt(s, 6, 4, 90) == 0 && CJ_GetOptionInt(s, 6, 4) == 90); // TCP_KEEPIDLE, in seconds
    CHECK(CJ_SetOptionInt(s, 6, 6, 5) == 0 && CJ_GetOptionInt(s, 6, 6) == 5);   // TCP_KEEPCNT
    CHECK(CJ_SetOptionInt(s, 1, 9, 1) == 0 && CJ_GetOptionInt(s, 1, 9) == 1);   // SO_KEEPALIVE
    CHECK(CJ_SetOptionInt(s, 0, 2, 33) == 0 && CJ_GetOptionInt(s, 0, 2) == 33); // IP_TTL
    CHECK(CJ_GetOptionInt(s, 1, 8) > 0 && CJ_GetOptionInt(s, 1, 3) == STREAM);  // SO_RCVBUF, SO_TYPE
    CHECK(CJ_SetOptionInt(s, 1, 13, 1) == -1);                                  // SO_LINGER
    int64_t closed = Open(true, &addr, -1);
    CHECK(CJ_MRT_SockClose(closed) == 0);
    CHECK(CJ_MRT_SockConnectTimeout(s, NULL, &addr.ref, LIMIT) == -1 && CJ_SockErrnoGet() == ECONNREFUSED);
    CHECK(CJ_MRT_SockClose(s) == 0);
}

static void Ipv6(void)
{
    static const uint8_t loopback[28] = {10, [23] = 1}; // family, port, flow label, address, scope
    Addr any, addr, from;
    char data[8];
    int64_t s[2];
    for (int i = 0; i < 2; ++i) {
        s[i] = CJ_MRT_SockCreate(10, i ? STREAM : DGRAM, 0, i ? "tcp" : "udp");
        memcpy(any.raw, loopback, sizeof(loopback));
        any.ref = (struct SockAddr){.sockaddr = (void*)any.raw, .addrLen = sizeof(loopback)};
        CHECK(s[i] >= 0 && CJ_MRT_SockBind(s[i], &any.ref, i ? 1 : -1) == s[i]);
        CHECK(CJ_MRT_SockLocalAddrGet(s[i], Out(&addr)) == 0 && addr.ref.addrLen == 28);
        CHECK(addr.raw[0] == 10 && (addr.raw[2] || addr.raw[3]) && !memcmp(addr.raw + 8, loopback + 8, 16));
        if (!i) {
            CHECK(CJ_MRT_SockSendto(s[0], "six", 3, 0, &addr.ref) == 3);
            CHECK(CJ_MRT_SockRecvfromTimeout(s[0], data, 8, 0, Out(&from), LIMIT) == 3 && !memcmp(data, "six", 3));
            CHECK(from.ref.addrLen == 28 && !memcmp(from.raw, addr.raw, 28));
        }
    }
    int64_t client = CJ_MRT_SockCreate(10, STREAM, 0, "tcp");
    CHECK(CJ_MRT_SockConnectTimeout(client, NULL, &addr.ref, LIMIT) == client);
    int64_t server = Accept(s[1], &from);
    CHECK(CJ_MRT_SockSend(client, "6", 1, 0) == 1 && CJ_MRT_SockRecv(server, data, 8, 0) == 1 && data[0] == '6');
    CHECK(CJ_MRT_SockClose(client) == 0 && CJ_MRT_SockClose(server) == 0);
    CHECK(CJ_MRT_SockClose(s[0]) == 0 && CJ_MRT_SockClose(s[1]) == 0);
}

static int Entry(void)
{
    for (int i = 0; i < 4; ++i) { cjw_add_root(&futures[i]); }
    listener = Open(true, &listenerAddr, 16);
    packets = Open(false, &packetsAddr, -1);
#define RUN(test) do { test(); fprintf(stderr, "ok %s\n", #test); } while (0)
    RUN(Concurrent);
    RUN(RequestResponse);
    RUN(Deadlines);
    RUN(CloseWhileWaiting);
    RUN(Details);
    RUN(Ipv6);
    CHECK(CJ_MRT_SockClose(listener) == 0 && CJ_MRT_SockClose(packets) == 0);
    CHECK(cjw_wasip3_pending_waitables() == 0);
    fprintf(stderr, "PASS net_wasip3\n");
    return 0;
}

// What cjcj emits.
void Main(int argc, const char** argv) __asm__("main");
void Main(int argc, const char** argv)
{
    CJ_MRT_CjRuntimeInit();
    CJ_MRT_SetCommandLineArgs(argc, argv);
    CJ_MRT_CjRuntimeStart(Entry);
}
