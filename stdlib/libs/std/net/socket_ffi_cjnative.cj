/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

/**
 * @file The file declares several ffi functions and classes.
 */
package std.net

import std.time.MonoTime

@When[backend == "cjnative" && os != "WASI" && arch != "wasm32"]
import rt_net.*

// Register the protocols before creating any sockets, including in static builds.
@When[backend == "cjnative" && os != "WASI" && arch != "wasm32"]
let _ = netTcpsockInit()
@When[backend == "cjnative" && os != "WASI" && arch != "wasm32"]
let _ = netUdpsockInit()
@When[backend == "cjnative" && os != "WASI" && arch != "wasm32"]
let _ = netRawsockInit()
@When[backend == "cjnative" && os != "WASI" && arch != "wasm32" && os != "Windows"]
let _ = netDomainsockInit()

@When[backend != "cjnative" || os == "WASI" || arch == "wasm32"]
foreign {
    func CJ_MRT_TcpsockInit(): Int32
    func CJ_MRT_UdpsockInit(): Int32
    func CJ_MRT_RawsockInit(): Int32
    func CJ_MRT_DomainsockInit(): Int32
}

@When[backend != "cjnative" || os == "WASI" || arch == "wasm32"]
let _ = unsafe { CJ_MRT_TcpsockInit() }
@When[backend != "cjnative" || os == "WASI" || arch == "wasm32"]
let _ = unsafe { CJ_MRT_UdpsockInit() }
@When[backend != "cjnative" || os == "WASI" || arch == "wasm32"]
let _ = unsafe { CJ_MRT_RawsockInit() }
@When[backend != "cjnative" || os == "WASI" || arch == "wasm32"]
let _ = unsafe { CJ_MRT_DomainsockInit() }

/**
 * SocketRuntime.create type
 */
const SOCK_STREAM: Int32 = 1
@When[os == "Windows" || os == "macOS" || os == "iOS"]
const SOCK_RDM: Int32 = 4
@When[os == "Windows" || os == "macOS" || os == "iOS"]
const SOCK_SEQPACKET: Int32 = 5

/* Error code in runtime */
const ERRNO_SOCK_ARG_INVALID: Int32 = 0x100C0000
const ERRNO_SOCK_NOT_SUPPORTED: Int32 = 0x100C0001
const ERRNO_SOCK_NOT_REGISTERED: Int32 = 0x100C0002
const ERRNO_SOCK_HANDLE_INVALID: Int32 = 0x100C0003
const ERRNO_SOCK_FD_NUM_OVER_LIMIT: Int32 = 0x100C0004
const ERRNO_SOCK_TIMEOUT: Int32 = 0x100C0005
const ERRNO_SOCK_CREATE: Int32 = 0x100C0006
const ERRNO_SOCK_EAGAIN: Int32 = 0x100C0007
const ERRNO_SOCK_CLOSED: Int32 = 269484036

/*
 * @throws SocketException while some system errors are happened.
 * @throws SocketException while malloc socket address is failed.
 */
func getAddress(handle: Int64, local!: Bool): SockAddr {
    var addr = SockAddr()
    let res = unsafe {
        let ptr = CPointer<SockAddr>(inout addr)
        if (local) { SocketRuntime.localAddrGet(handle, ptr) } else { SocketRuntime.peerAddrGet(handle, ptr) }
    }
    if (res < 0) {
        let errno: Int32 = unsafe { SocketRuntime.errnoGet() }
        unsafe { addr.free() }
        let msg = if (local) { "local" } else { "remote" }
        throw SocketException("Failed to obtain the ${msg} address: ${sockError(errno)}.")
    }
    return addr
}

func getLocalAddress(handle: Int64): SocketAddress {
    let addr = getAddress(handle, local: true)
    let local = unsafe { addr.toSocketAddress() }
    unsafe { addr.free() }
    return local
}

func getRemoteAddress(handle: Int64): SocketAddress {
    let addr = getAddress(handle, local: false)
    let local = unsafe { addr.toSocketAddress() }
    unsafe { addr.free() }
    return local
}

@When[os == "Linux"]
private const LINUX_EAGAIN: Int32 = 11

@When[os == "Linux"]
@FastNative
foreign func CJ_SOCKET_WritevNonBlock(fd: Int32, first: CPointer<Byte>, len1: UInt32,
    second: CPointer<Byte>, len2: UInt32, error: CPointer<Int32>): Int32

@When[os == "Windows"]
private const WIN_WSAEWOULDBLOCK: Int32 = 10035
@When[os == "Windows"]
private const WIN_WSAENOTSOCK: Int32 = 10038

@When[os == "Windows"]
@FastNative
foreign func CJ_SOCKET_WritevNonBlock(sock: UInt64, first: CPointer<Byte>, len1: UInt32,
    second: CPointer<Byte>, len2: UInt32, error: CPointer<Int32>): Int32

// Pointers stay valid for the duration of each synchronous call. Only the native
// runtime takes addresses as UInt64. WASI uses the platform's C pointer width.
@When[backend == "cjnative" && os != "WASI" && arch != "wasm32"]
struct SocketRuntime {
    @Frozen
    static unsafe func create(domain: Int32, sockType: Int32, protocol: Int32, net: CString): Int64 {
        netSockCreate(domain, sockType, protocol, UInt64(net.getChars().toUIntNative()))
    }

    @Frozen
    static unsafe func bind(sock: Int64, addr: CPointer<SockAddr>, backlog: Int32): Int64 {
        netSockBind(sock, UInt64(addr.toUIntNative()), backlog)
    }

    @Frozen
    static unsafe func accept(sock: Int64, addr: CPointer<SockAddr>): Int64 {
        netSockAccept(sock, UInt64(addr.toUIntNative()))
    }

    @Frozen
    static unsafe func acceptTimeout(sock: Int64, addr: CPointer<SockAddr>, timeout: UInt64): Int64 {
        netSockAcceptTimeout(sock, UInt64(addr.toUIntNative()), timeout)
    }

    @Frozen
    static unsafe func connect(sock: Int64, localAddr: CPointer<SockAddr>, peerAddr: CPointer<SockAddr>): Int64 {
        netSockConnect(sock, UInt64(localAddr.toUIntNative()), UInt64(peerAddr.toUIntNative()))
    }

    @Frozen
    static unsafe func connectTimeout(sock: Int64, localAddr: CPointer<SockAddr>, peerAddr: CPointer<SockAddr>,
        timeout: UInt64): Int64 {
        netSockConnectTimeout(sock, UInt64(localAddr.toUIntNative()), UInt64(peerAddr.toUIntNative()), timeout)
    }

    @Frozen
    static unsafe func disconnect(sock: Int64, isIPv6: Bool): Int32 { netSockDisconnect(sock, isIPv6) }

    @Frozen
    static unsafe func close(sock: Int64): Int32 { netSockClose(sock) }

    @Frozen
    static unsafe func shutdown(sock: Int64): Int32 { netSockShutdown(sock) }

    @Frozen
    static unsafe func sendNonBlock(handle: Int64, buf: CPointer<UInt8>, len: UInt32, flags: Int32): Int32 {
        netSockSendNonBlock(handle, UInt64(buf.toUIntNative()), len, flags)
    }

    @When[os == "Linux"]
    @Frozen
    static unsafe func writevNonBlock(handle: Int64, first: CPointer<Byte>, len1: UInt32,
        second: CPointer<Byte>, len2: UInt32, error: CPointer<Int32>): Int32 {
        var rawErr = 0i32
        let n = CJ_SOCKET_WritevNonBlock(netSockFdGet(handle), first, len1, second, len2, CPointer<Int32>(inout rawErr))
        if (rawErr != 0) {
            // Only the legacy sendmsg fallback needs to set the coroutine's errno.
            let _ = netSockErrnoSet(if (rawErr == LINUX_EAGAIN) { ERRNO_SOCK_EAGAIN } else { rawErr })
        }
        error.write(0)
        return n
    }

    @When[os == "Windows"]
    @Frozen
    static unsafe func writevNonBlock(handle: Int64, first: CPointer<Byte>, len1: UInt32,
        second: CPointer<Byte>, len2: UInt32, error: CPointer<Int32>): Int32 {
        let rawSock = UInt64(handle) & 0xFFFF_FFFFu64
        let n = CJ_SOCKET_WritevNonBlock(rawSock, first, len1, second, len2, error)
        if (n >= 0) {
            return n
        }
        let wsaErr = error.read()
        if (wsaErr == WIN_WSAENOTSOCK) {
            error.write(0)
            return sendNonBlock(handle, first, len1, 0)
        }
        if (wsaErr == WIN_WSAEWOULDBLOCK) {
            error.write(ERRNO_SOCK_EAGAIN)
        }
        return -1
    }

    @When[os == "macOS" || os == "iOS"]
    @Frozen
    static unsafe func writevNonBlock(handle: Int64, first: CPointer<Byte>, len1: UInt32,
        second: CPointer<Byte>, len2: UInt32, error: CPointer<Int32>): Int32 {
        error.write(0)
        return netSockWritevNonBlock(
            netSockFdGet(handle),
            UInt64(first.toUIntNative()),
            len1,
            UInt64(second.toUIntNative()),
            len2
        )
    }

    // Only a caller-owned native window may stay live while the runtime parks.
    // rt_net selects the fused epoll loop or its stream/completion backend.
    @When[os == "Linux" && env != "android" && env != "ohos"]
    @Frozen
    static unsafe func recvTimeout(handle: Int64, buf: CPointer<Byte>, len: UInt32, timeout: UInt64): Int32 {
        netSockRecvTimeout(handle, UInt64(buf.toUIntNative()), len, 0, timeout)
    }

    @Frozen
    static unsafe func recvNonBlock(handle: Int64, buf: CPointer<UInt8>, len: UInt32, flags: Int32): Int32 {
        netSockRecvNonBlock(handle, UInt64(buf.toUIntNative()), len, flags)
    }

    @Frozen
    static unsafe func waitRecv(handle: Int64): Int32 { netSockWaitRecv(handle) }

    @Frozen
    static unsafe func waitRecvTimeout(handle: Int64, timeout: UInt64): Int32 {
        netSockWaitRecvTimeout(handle, timeout)
    }

    @Frozen
    static unsafe func waitSend(handle: Int64): Int32 { netSockWaitSend(handle) }

    @Frozen
    static unsafe func waitSendTimeout(handle: Int64, timeout: UInt64): Int32 {
        netSockWaitSendTimeout(handle, timeout)
    }

    @Frozen
    static unsafe func listen(sock: Int64, backlog: Int32): Int64 { netSockListen(sock, backlog) }

    @Frozen
    static unsafe func sendToNonBlock(sock: Int64, buf: CPointer<UInt8>, size: UInt32, flags: Int32,
        addr: CPointer<SockAddr>): Int32 {
        netSockSendtoNonBlock(sock, UInt64(buf.toUIntNative()), size, flags, UInt64(addr.toUIntNative()))
    }

    @Frozen
    static unsafe func recvFromNonBlock(sock: Int64, buf: CPointer<UInt8>, size: UInt32, flags: Int32,
        addr: CPointer<SockAddr>): Int32 {
        netSockRecvfromNonBlock(sock, UInt64(buf.toUIntNative()), size, flags, UInt64(addr.toUIntNative()))
    }

    @Frozen
    static unsafe func localAddrGet(sock: Int64, addr: CPointer<SockAddr>): Int32 {
        netSockLocalAddrGet(sock, UInt64(addr.toUIntNative()))
    }

    @Frozen
    static unsafe func peerAddrGet(sock: Int64, addr: CPointer<SockAddr>): Int32 {
        netSockPeerAddrGet(sock, UInt64(addr.toUIntNative()))
    }

    @Frozen
    static unsafe func errnoGet(): Int32 { netSockErrnoGet() }

    @Frozen
    static unsafe func keepAliveSet(sock: Int64, cfg: CPointer<SockKeepAliveCfgS>): Int32 {
        netSockKeepAliveSet(sock, UInt64(cfg.toUIntNative()))
    }

    @Frozen
    static unsafe func optionSet(sock: Int64, level: Int32, optname: Int32, optval: CPointer<Unit>,
        oplen: Int32): Int32 {
        netSockOptionSet(sock, level, optname, UInt64(optval.toUIntNative()), oplen)
    }

    @Frozen
    static unsafe func optionGet(sock: Int64, level: Int32, optname: Int32, optval: CPointer<Unit>,
        oplen: CPointer<Int32>): Int32 {
        netSockOptionGet(sock, level, optname, UInt64(optval.toUIntNative()), UInt64(oplen.toUIntNative()))
    }

    @Frozen
    static unsafe func getOptionInt(sock: Int64, level: Int32, optname: Int32): Int32 {
        netGetOptionInt(sock, level, optname)
    }

    @Frozen
    static unsafe func isOptionIntError(result: Int32): Bool { result == -1 }

    @Frozen
    static unsafe func setOptionInt(sock: Int64, level: Int32, optname: Int32, optval: Int32): Int32 {
        netSetOptionInt(sock, level, optname, optval)
    }

    @Frozen
    static unsafe func rawAddressCreate(arr: CPointer<Byte>, size: UInt32): CPointer<SockAddr> {
        let addr = netRawAddressCreate(UInt64(arr.toUIntNative()), size)
        CPointer<SockAddr>(CPointer<UInt8>() + Int64(addr))
    }

    @Frozen
    static unsafe func rawAddressDestroy(addrPtr: CPointer<SockAddr>): Unit {
        let _ = netRawAddressDestroy(UInt64(addrPtr.toUIntNative()))
    }
}

@When[backend != "cjnative" || os == "WASI" || arch == "wasm32"]
foreign {
    func CJ_MRT_SockCreate(domain: Int32, sockType: Int32, protocol: Int32, net: CString): Int64
    func CJ_MRT_SockBind(sock: Int64, addr: CPointer<SockAddr>, backlog: Int32): Int64
    func CJ_MRT_SockAccept(sock: Int64, addr: CPointer<SockAddr>): Int64
    func CJ_MRT_SockAcceptTimeout(sock: Int64, addr: CPointer<SockAddr>, timeout: UInt64): Int64
    func CJ_MRT_SockConnect(sock: Int64, localAddr: CPointer<SockAddr>, peerAddr: CPointer<SockAddr>): Int64
    func CJ_MRT_SockConnectTimeout(sock: Int64, localAddr: CPointer<SockAddr>, peerAddr: CPointer<SockAddr>,
        timeout: UInt64): Int64
    func CJ_MRT_SockDisconnect(sock: Int64, isIPv6: Bool): Int32
    func CJ_MRT_SockClose(sock: Int64): Int32
    func CJ_MRT_SockShutdown(sock: Int64): Int32
    @FastNative
    func CJ_MRT_SockSendNonBlock(handle: Int64, buf: CPointer<UInt8>, len: UInt32, flags: Int32): Int32
    func CJ_MRT_SockRecvNonBlock(handle: Int64, buf: CPointer<UInt8>, len: UInt32, flags: Int32): Int32
    func CJ_MRT_SockWaitRecv(handle: Int64): Int32
    func CJ_MRT_SockWaitRecvTimeout(handle: Int64, timeout: UInt64): Int32
    func CJ_MRT_SockWaitSend(handle: Int64): Int32
    func CJ_MRT_SockWaitSendTimeout(handle: Int64, timeout: UInt64): Int32
    func CJ_MRT_SockListen(sock: Int64, backlog: Int32): Int64
    func CJ_MRT_SockSendtoNonBlock(sock: Int64, buf: CPointer<UInt8>, size: UInt32, flags: Int32,
        addr: CPointer<SockAddr>): Int32
    func CJ_MRT_SockRecvfromNonBlock(sock: Int64, buf: CPointer<UInt8>, size: UInt32, flags: Int32,
        addr: CPointer<SockAddr>): Int32
    func CJ_MRT_SockLocalAddrGet(sock: Int64, addr: CPointer<SockAddr>): Int32
    func CJ_MRT_SockPeerAddrGet(sock: Int64, addr: CPointer<SockAddr>): Int32
    func CJ_SockErrnoGet(): Int32
    func CJ_SockKeepAliveSet(sock: Int64, cfg: CPointer<SockKeepAliveCfgS>): Int32
    func CJ_SockOptionSet(sock: Int64, level: Int32, optname: Int32, optval: CPointer<Unit>, oplen: Int32): Int32
    func CJ_SockOptionGet(sock: Int64, level: Int32, optname: Int32, optval: CPointer<Unit>,
        oplen: CPointer<Int32>): Int32
    func CJ_GetOptionInt(sock: Int64, level: Int32, optname: Int32): Int32
    func CJ_SetOptionInt(sock: Int64, level: Int32, optname: Int32, optval: Int32): Int32
    func CJ_RawAddressCreate(arr: CPointer<Byte>, size: UInt32): CPointer<SockAddr>
    func CJ_RawAddressDestroy(addrPtr: CPointer<SockAddr>): Unit
}

@When[backend != "cjnative" || os == "WASI" || arch == "wasm32"]
struct SocketRuntime {
    static unsafe func create(domain: Int32, sockType: Int32, protocol: Int32, net: CString): Int64 {
        CJ_MRT_SockCreate(domain, sockType, protocol, net)
    }

    static unsafe func bind(sock: Int64, addr: CPointer<SockAddr>, backlog: Int32): Int64 {
        CJ_MRT_SockBind(sock, addr, backlog)
    }

    static unsafe func accept(sock: Int64, addr: CPointer<SockAddr>): Int64 { CJ_MRT_SockAccept(sock, addr) }

    static unsafe func acceptTimeout(sock: Int64, addr: CPointer<SockAddr>, timeout: UInt64): Int64 {
        CJ_MRT_SockAcceptTimeout(sock, addr, timeout)
    }

    static unsafe func connect(sock: Int64, localAddr: CPointer<SockAddr>, peerAddr: CPointer<SockAddr>): Int64 {
        CJ_MRT_SockConnect(sock, localAddr, peerAddr)
    }

    static unsafe func connectTimeout(sock: Int64, localAddr: CPointer<SockAddr>, peerAddr: CPointer<SockAddr>,
        timeout: UInt64): Int64 {
        CJ_MRT_SockConnectTimeout(sock, localAddr, peerAddr, timeout)
    }

    static unsafe func disconnect(sock: Int64, isIPv6: Bool): Int32 { CJ_MRT_SockDisconnect(sock, isIPv6) }

    static unsafe func close(sock: Int64): Int32 { CJ_MRT_SockClose(sock) }

    static unsafe func shutdown(sock: Int64): Int32 { CJ_MRT_SockShutdown(sock) }

    static unsafe func sendNonBlock(handle: Int64, buf: CPointer<UInt8>, len: UInt32, flags: Int32): Int32 {
        CJ_MRT_SockSendNonBlock(handle, buf, len, flags)
    }

    static unsafe func recvNonBlock(handle: Int64, buf: CPointer<UInt8>, len: UInt32, flags: Int32): Int32 {
        CJ_MRT_SockRecvNonBlock(handle, buf, len, flags)
    }

    static unsafe func waitRecv(handle: Int64): Int32 { CJ_MRT_SockWaitRecv(handle) }

    static unsafe func waitRecvTimeout(handle: Int64, timeout: UInt64): Int32 {
        CJ_MRT_SockWaitRecvTimeout(handle, timeout)
    }

    static unsafe func waitSend(handle: Int64): Int32 { CJ_MRT_SockWaitSend(handle) }

    static unsafe func waitSendTimeout(handle: Int64, timeout: UInt64): Int32 {
        CJ_MRT_SockWaitSendTimeout(handle, timeout)
    }

    static unsafe func listen(sock: Int64, backlog: Int32): Int64 { CJ_MRT_SockListen(sock, backlog) }

    static unsafe func sendToNonBlock(sock: Int64, buf: CPointer<UInt8>, size: UInt32, flags: Int32,
        addr: CPointer<SockAddr>): Int32 {
        CJ_MRT_SockSendtoNonBlock(sock, buf, size, flags, addr)
    }

    static unsafe func recvFromNonBlock(sock: Int64, buf: CPointer<UInt8>, size: UInt32, flags: Int32,
        addr: CPointer<SockAddr>): Int32 {
        CJ_MRT_SockRecvfromNonBlock(sock, buf, size, flags, addr)
    }

    static unsafe func localAddrGet(sock: Int64, addr: CPointer<SockAddr>): Int32 {
        CJ_MRT_SockLocalAddrGet(sock, addr)
    }

    static unsafe func peerAddrGet(sock: Int64, addr: CPointer<SockAddr>): Int32 { CJ_MRT_SockPeerAddrGet(sock, addr) }

    static unsafe func errnoGet(): Int32 { CJ_SockErrnoGet() }

    static unsafe func keepAliveSet(sock: Int64, cfg: CPointer<SockKeepAliveCfgS>): Int32 {
        CJ_SockKeepAliveSet(sock, cfg)
    }

    static unsafe func optionSet(sock: Int64, level: Int32, optname: Int32, optval: CPointer<Unit>,
        oplen: Int32): Int32 {
        CJ_SockOptionSet(sock, level, optname, optval, oplen)
    }

    static unsafe func optionGet(sock: Int64, level: Int32, optname: Int32, optval: CPointer<Unit>,
        oplen: CPointer<Int32>): Int32 {
        CJ_SockOptionGet(sock, level, optname, optval, oplen)
    }

    static unsafe func getOptionInt(sock: Int64, level: Int32, optname: Int32): Int32 {
        CJ_GetOptionInt(sock, level, optname)
    }

    // Call this right after getOptionInt: an option can hold -1, and the error is 0 only after a success.
    static unsafe func isOptionIntError(result: Int32): Bool { result == -1 && CJ_SockErrnoGet() != 0 }

    static unsafe func setOptionInt(sock: Int64, level: Int32, optname: Int32, optval: Int32): Int32 {
        CJ_SetOptionInt(sock, level, optname, optval)
    }

    static unsafe func rawAddressCreate(arr: CPointer<Byte>, size: UInt32): CPointer<SockAddr> {
        CJ_RawAddressCreate(arr, size)
    }

    static unsafe func rawAddressDestroy(addrPtr: CPointer<SockAddr>): Unit { CJ_RawAddressDestroy(addrPtr) }
}

enum ErrnoLabel <: ToString {
    Accept | Connect | Read | Write | CreateSock | Bind | Listen

    public override func toString(): String {
        match (this) {
            case Accept => "accept"
            case Connect => "connect"
            case Read => "read data"
            case Write => "write data"
            case CreateSock => "create socket"
            case Bind => "bind"
            case Listen => "listen"
        }
    }
}

func getSocketError(): Int32 {
    unsafe { SocketRuntime.errnoGet() }
}

func socketProcessErrno(label: ErrnoLabel): Nothing {
    throwSocketErrno(label, getSocketError())
}

func throwSocketErrno(label: ErrnoLabel, errno: Int32): Nothing {
    // There is no EWOULDBLOCK/ ETIMEDOUT / EAGAIN in runtime, the socket is in NONBLOCK mode.
    if (errno == ERRNO_SOCK_TIMEOUT) {
        throw SocketTimeoutException("Failed to ${label}: ${label} timeout.")
    }

    if (errno == ERRNO_SOCK_CLOSED) {
        SocketException.throwClosedException()
    }
    throw SocketException("Failed to ${label} ${errno}: ${sockError(errno)}.")
}

// Preserve the former buffer window, including short reads into larger arrays.
@Frozen
func socketChunkSize(size: Int64): Int64 {
    boundedSocketSize(size, Int64(SOCK_WRITE_BUFFER_SIZE))
}

// Avoid allocating the variadic argument array of min() on every syscall.
@Frozen
func boundedSocketSize(size: Int64, limit: Int64): Int64 {
    if (size < limit) { size } else { limit }
}

// Report the syscall error before checking the deadline. Only EAGAIN
// permits a wait, and all retries consume the same operation budget.
func waitAfterSendError(sock: Int64, deadline: ?MonoTime): Unit {
    waitAfterSendErrno(sock, deadline, getSocketError())
}

func waitAfterSendErrno(sock: Int64, deadline: ?MonoTime, errno: Int32): Unit {
    if (errno != ERRNO_SOCK_EAGAIN) { throwSocketErrno(ErrnoLabel.Write, errno) }
    let rc = unsafe {
        match (deadline) {
            case None => SocketRuntime.waitSend(sock)
            case Some(end) =>
                SocketRuntime.waitSendTimeout(sock, UInt64(remainingTimeout(end, ErrnoLabel.Write).toNanoseconds()))
        }
    }
    if (rc != 0) { socketProcessErrno(ErrnoLabel.Write) }
}

func waitAfterRecvError(sock: Int64, deadline: ?MonoTime): Unit {
    if (getSocketError() != ERRNO_SOCK_EAGAIN) { socketProcessErrno(ErrnoLabel.Read) }
    waitForRecv(sock, deadline)
}

func waitForRecv(sock: Int64, deadline: ?MonoTime): Unit {
    let rc = unsafe {
        match (deadline) {
            case None => SocketRuntime.waitRecv(sock)
            case Some(end) =>
                SocketRuntime.waitRecvTimeout(sock, UInt64(remainingTimeout(end, ErrnoLabel.Read).toNanoseconds()))
        }
    }
    if (rc != 0) { socketProcessErrno(ErrnoLabel.Read) }
}

/**
 * Returns the remaining time until the deadline.
 * Throws SocketTimeoutException when the deadline has already passed.
 *
 * SEC-209 fix: the timeout of a single socket operation must cap the total duration of the
 * whole operation. Slow-path loops must pass the remaining time of one fixed deadline to
 * every wait, instead of passing a full fresh timeout on each EAGAIN iteration — otherwise
 * a peer that drains data slowly can extend the operation indefinitely (Slowloris DoS).
 */
func remainingTimeout(deadline: MonoTime, label: ErrnoLabel): Duration {
    let remain = deadline - MonoTime.now()
    if (remain <= Duration.Zero) {
        throw SocketTimeoutException("Failed to ${label}: ${label} timeout.")
    }
    return remain
}

/**
 * Returns the remaining time in nanoseconds until the deadline, or -1 when no deadline is
 * set (means wait indefinitely, keeping the existing behavior). Throws SocketTimeoutException
 * when the deadline has already passed.
 */
func remainingTimeoutNanos(deadline: ?MonoTime, label: ErrnoLabel): Int64 {
    match (deadline) {
        case None => -1
        case Some(deadline) => remainingTimeout(deadline, label).toNanoseconds()
    }
}

/**
 * Converts a raw nanosecond timeout (-1 means no timeout) into a deadline anchored at now.
 */
func deadlineFromNanos(timeout: Int64): ?MonoTime {
    if (timeout < 0) {
        return None
    }
    return Some(MonoTime.now() + Duration.nanosecond * timeout)
}

/**
 * Converts an optional timeout into a deadline anchored at now. None stays None
 * (means wait indefinitely, keeping the existing behavior).
 */
func deadlineFrom(timeout: ?Duration): ?MonoTime {
    match (timeout) {
        case Some(timeout) => Some(MonoTime.now() + timeout)
        case None => None
    }
}

func sockError(errno: Int32): String {
    if (errno == 0) {
        return ""
    }
    return match {
        case errno == ERRNO_SOCK_ARG_INVALID => "socket input parameter invalid"
        case errno == ERRNO_SOCK_NOT_SUPPORTED => "socket not supported"
        case errno == ERRNO_SOCK_NOT_REGISTERED => "socket not registered"
        case errno == ERRNO_SOCK_HANDLE_INVALID => "socket handle invalid"
        case errno == ERRNO_SOCK_FD_NUM_OVER_LIMIT => "socket fd number over limit"
        case errno == ERRNO_SOCK_CREATE => "wrong combination of domain, type and protocol"
        case _ => formatError(errno)
    }
}

@When[os != "Windows"]
const ERRNO_EINVAL: Int32 = 0x16
@When[os == "Windows"]
const ERRNO_EINVAL: Int32 = 0x2726

func isSocketErrorInvalidArgument(errno: Int32): Bool {
    errno == ERRNO_SOCK_ARG_INVALID || errno == ERRNO_EINVAL
}
