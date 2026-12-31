/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

package std.net

import std.sync.*
import std.time.MonoTime

@When[backend == "cjnative"]
type ActualPlatformSocket = DopraOtherSocketImpl

@When[backend == "cjnative"]
type ActualTcpPlatformSocket = DopraTcpSocketImpl

// here we repeat the generic instantiation trick to avoid virtual invocation
// for read(), write() and accept()
// so the generic type parameter is also required here
// This type should be never used as generic argument, only as a super-type
abstract class DopraSocketImpl<Self> <: PlatformSocket<Self> where Self <: PlatformSocket<Self> {
    protected var address: ?SockAddr = None // reader-owned scratch for accept or receiveFrom
    private var isIPv6 = false
    protected DopraSocketImpl(protected var _handle: AtomicInt64) {}
    protected mut prop handle: Int64 {
        get() {
            _handle.load()
        }
        set(v) {
            _handle.store(v)
        }
    }
    public override func connect(
        localAddress: ?SocketAddress,
        address: SocketAddress,
        timeout: ?Duration
    ): Unit {
        let newHandle = unsafe {
            var cRemote = SockAddr(address)
            let cLocal = try {
                sockAddrOptional(localAddress)
            } catch (e: Exception) {
                cRemote.free()
                throw e
            }
            try {
                let remotePtr = CPointer<SockAddr>(inout cRemote)
                match (timeout) {
                    case None => SocketRuntime.connect(handle, cLocal, remotePtr)
                    case Some(timeout) =>
                        SocketRuntime.connectTimeout(handle, cLocal, remotePtr, toDopraTimeout(timeout))
                }
            } finally {
                cRemote.free()
                if (!cLocal.isNull()) {
                    cLocal.read().free()
                }
                LibC.free(cLocal)
            }
        }

        if (newHandle == -1) {
            socketProcessErrno(ErrnoLabel.Connect)
        }

        this.handle = newHandle
        onHandleReplaced(newHandle)
    }

    protected func onHandleReplaced(newHandle: Int64): Unit

    private unsafe func sockAddrOptional(addr: ?SocketAddress): CPointer<SockAddr> {
        match (addr) {
            case Some(addr) =>
                let ptr = LibC.malloc<SockAddr>()
                if (ptr.isNull()) {
                    throw SocketException("Memory malloc failed.")
                }
                ptr.write(SockAddr(addr))
                return ptr
            case None => return CPointer()
        }
    }

    public override func disconnect(): Unit {
        let rc = unsafe { SocketRuntime.disconnect(handle, isIPv6) }
        if (rc != 0) {
            throw SocketException("Socket disconnect() failed.")
        }
    }

    public override func bindListen(
        address: SocketAddress,
        backlogSize: ?Int32,
        ignoreAlreadyBound!: Bool
    ): Unit {
        match {
            case address.family == AddressFamily.INET6 => this.isIPv6 = true
            case _ => ()
        }
        unsafe {
            var cLocal = LibC.malloc<SockAddr>()
            if (cLocal.isNull()) {
                throw SocketException("Memory malloc failed.")
            }
            cLocal.write(SockAddr(address))

            let newHandle = try {
                SocketRuntime.bind(handle, cLocal, backlogSize ?? -1)
            } finally {
                if (cLocal.isNotNull()) {
                    let buffer = cLocal.read()
                    buffer.free()
                    LibC.free(cLocal)
                }
            }

            if (newHandle == -1) {
                if (isSocketErrorInvalidArgument(getSocketError()) && ignoreAlreadyBound) {
                    return
                }
                socketProcessErrno(ErrnoLabel.Bind)
            } else {
                this.handle = newHandle
                onHandleReplaced(newHandle)
            }
        }
    }

    protected func acceptImpl(timeout: ?Duration): (Int64, SocketNet) {
        var address = ensureAddress()

        unsafe {
            let addrPtr = CPointer<SockAddr>(inout address)
            let accepted = match (timeout) {
                case Some(timeout) => SocketRuntime.acceptTimeout(handle, addrPtr, toDopraTimeout(timeout))
                case None => SocketRuntime.accept(handle, addrPtr)
            }

            if (accepted == -1) {
                socketProcessErrno(ErrnoLabel.Accept)
            }

            let net = match {
                case address.family == AF_UNIX => SocketNet.UNIX
                case _ => SocketNet.TCP
            }

            return (accepted, net)
        }
    }

    protected func ensureAddress(): SockAddr {
        // SocketCommon excludes concurrent readers.
        match (this.address) {
            case Some(address) => address
            case None => createAddress() // slowpath
        }
    }

    private func createAddress(): SockAddr {
        let new = SockAddr()
        this.address = new
        new
    }

    public open override func shutdown(): Unit {
        // we don't need special synchronization here because nether shutdown
        // nor dispose are never invoked concurrently
        unsafe { SocketRuntime.shutdown(handle) }
    }

    public override func detectLocalAddress(): ?SocketAddress {
        getLocalAddress(handle)
    }

    public override func detectRemoteAddress(): ?SocketAddress {
        getRemoteAddress(handle)
    }

    /**
     * Read the specified socket option writing the result to value buffer
     * of the specified valueLength (in bytes).
     * Before invoking this function valueLength should be initialized with the buffer size
     * After invoking this function valueLength will contain the actual result
     * size in bytes.
     *
     * Throws an exception if failed (when getsockopt returns -1).
     */
    public override unsafe func getSocketOption(
        level: Int32,
        option: Int32,
        value: CPointer<Unit>,
        valueLength: CPointer<UIntNative>
    ): Unit {
        if (valueLength.isNull()) {
            throw SocketException("Null pointer check failed.")
        }

        let length32 = LibC.malloc<Int32>()
        if (length32.isNull()) {
            throw SocketException("Failed to allocate memory.")
        }
        length32.write((Int32(valueLength.read())))

        let rc = SocketRuntime.optionGet(handle, level, option, value, length32)
        valueLength.write(UIntNative(length32.read()))
        LibC.free(length32)

        if (rc != 0) {
            let message = formatError(SocketRuntime.errnoGet())
            throw SocketException("Failed to get socket option '${option}': ${message}.")
        }
    }

    /**
     * Write the specified socket option from value buffer having valueLength
     * size in bytes.
     *
     * Throws an exception if failed (when setsockopt returns -1).
     */
    public override unsafe func setSocketOption(
        level: Int32,
        option: Int32,
        value: CPointer<Unit>,
        valueLength: UIntNative
    ): Unit {
        let rc = SocketRuntime.optionSet(handle, level, option, value, Int32(valueLength))
        if (rc != 0) {
            let message = formatError(SocketRuntime.errnoGet())
            throw SocketException("Failed to set socket option '${option}': ${message}.")
        }
    }

    /**
     * Read the specified socket option returning it's value as IntNative result.
     *
     * Throws an exception if failed (when getsockopt returns -1) or if the result
     * has size different from IntNative.
     */
    public override func getSocketOptionIntNative(
        level: Int32,
        option: Int32
    ): IntNative {
        unsafe {
            let rc = SocketRuntime.getOptionInt(handle, level, option)
            if (SocketRuntime.isOptionIntError(rc)) {
                let message = formatError(SocketRuntime.errnoGet())
                throw SocketException("Failed to get socket option '${option}': ${message}.")
            }
            return IntNative(rc)
        }
    }

    /**
     * Write a numeric IntNative value to the specified socket option.
     *
     * Throws an exception if failed (when setsockopt returns -1), for example
     * when the option size is different from IntNative.
     */
    public override func setSocketOptionIntNative(
        level: Int32,
        option: Int32,
        value: IntNative
    ): Unit {
        unsafe {
            let rc = SocketRuntime.setOptionInt(handle, level, option, Int32(value))
            if (rc != 0) {
                let message = formatError(SocketRuntime.errnoGet())
                throw SocketException("Failed to set socket option '${option}': ${message}.")
            }
        }
    }

    public override func setKeepAlive(config: ?SocketKeepAliveConfig): Bool {
        if (let Some(_) <- tryConfigureKeepAlive(config)) {
            return false
        }

        return true
    }

    private func tryConfigureKeepAlive(keepAliveConf: ?SocketKeepAliveConfig): ?Int32 {
        let cfg = match (keepAliveConf) {
            case Some(keepAliveConf) =>
                let idle = keepAliveConf.idle.toSeconds().toUInt32In(min: 1)
                let interval = keepAliveConf.interval.toSeconds().toUInt32In(min: 1)

                SockKeepAliveCfgS(keep_alive: 1, idle: idle, interval: interval, count: keepAliveConf.count)
            case None => SockKeepAliveCfgS(keep_alive: 0, idle: 0, interval: 0, count: 0)
        }

        unsafe {
            let pConfig = LibC.malloc<SockKeepAliveCfgS>()
            if (pConfig.isNull()) {
                throw SocketException("Failed to malloc SockKeepAliveCfgS.")
            }
            pConfig.write(cfg)
            let retCode = SocketRuntime.keepAliveSet(handle, pConfig)
            LibC.free(pConfig)

            if (retCode != 0) {
                return SocketRuntime.errnoGet()
            }
        }

        return None
    }

    // we can't make it abstract so we have to implement it
    // it should be never invoked
    public static redef func create(
        _: SocketNet,
        _: AddressFamily,
        _: SocketMode
    ): Self {
        throw Exception("Internal error: this method should never be invoked.")
    }

    protected static func createSocket(
        net: SocketNet,
        kind: AddressFamily,
        mode: SocketMode
    ): Int64 {
        let sockType = match (mode) {
            case StreamingMode => SocketType.STREAM
            case DatagramMode => SocketType.DATAGRAM
            case SequentialMode => throw SocketException("SEQ_PACK is not supported.")
        }
        let domain = match {
            case kind == AddressFamily.INET => SocketDomain.IPV4
            case kind == AddressFamily.INET6 => SocketDomain.IPV6
            case kind == AddressFamily.UNIX => SocketDomain.UNIX
            case _ => throw SocketException("Unsupported kind: '${kind}'.")
        }
        // Runtime socket registry uses fixed keys ("tcp"/"udp"/"domain"), decoupled from toString().
        let netKey = match (net) { // cjlint-ignore !G.VAR.02
            case TCP => "tcp"
            case UDP => "udp"
            case UNIX => "domain"
        }
        unsafe {
            try (netName = LibC.mallocCString(netKey).asResource()) { // cjlint-ignore !G.VAR.02
                if (netName.value.isNull()) {
                    throw SocketException("MallocCString failed.")
                }
                let handle = SocketRuntime.create(domain.val, sockType.val, ProtocolType.Unspecified.val, netName.value)
                if (handle == -1) {
                    socketProcessErrno(ErrnoLabel.CreateSock)
                }

                return handle
            }
        }

        throw Exception("Internal error: unreachable!")
    }

    static func toDopraTimeout(timeout: Duration): UInt64 {
        UInt64(timeout.toNanoseconds()).atLeast(1) // timeout of zero is not allowed on Dopra
    }
}

// Keep Max distinct from an explicitly finite Int64.Max nanoseconds inside
// the transport. The public getters still expose the clamped duration.
func streamTimeout(timeout: ?Duration, label: String): ?Duration {
    if (timeout == Duration.Max) { return timeout }
    return timeout?.throwIfNegative(label).toNanosecondGranularity()
}

func visibleStreamTimeout(timeout: ?Duration): ?Duration {
    if (timeout == Duration.Max) { Some(MAX_TIMEOUT_DURATION) } else { timeout }
}

// Non-TCP streams include the first syscall in a finite budget. Max is
// clamped only when a retry is necessary.
private func initialDeadline(timeout: ?Duration): ?MonoTime {
    if (let Some(limit) <- timeout && limit < Duration.Max) {
        return MonoTime.now() + limit
    }
    return None
}

private func retryDeadline(timeout: ?Duration, deadline: ?MonoTime): ?MonoTime {
    // TCP starts the budget at the first short transfer or EAGAIN.
    // Every subsequent retry must use that same absolute deadline.
    if (deadline.isSome()) { return deadline }
    return initialDeadline(visibleStreamTimeout(timeout))
}

// Specialized version of socket impl for TCP. Should be never used for other types.
// Doesn't support send/receive, only read/write
class DopraTcpSocketImpl <: DopraSocketImpl<DopraTcpSocketImpl> {
    private init(_handle: AtomicInt64) {
        super(_handle)
    }

    @Frozen
    public override func write(buffer: Array<Byte>, timeout: ?Duration): Unit {
        let written = match (writeImpl(buffer, 0)) {
            case BytesTransferred(count) => Int64(count)
            case EOF | RetryAgain => 0
        }

        if (written == buffer.size) {
            return
        }

        writeSlowpath(buffer, retryDeadline(timeout, None), written)
    }

    @OverflowWrapping
    private func writeImpl(buffer: Array<Byte>, offset: Int64): DopraAsyncResult {
        let bytesRemaining = buffer.size - offset
        let batchSize = match {
            case bytesRemaining <= 0 => return DopraAsyncResult.BytesTransferred(0)
            case bytesRemaining > Int64(Int32.Max) => Int32.Max
            case _ => Int32(bytesRemaining)
        }

        unsafe {
            let handleTmp = handle
            let bufCp = acquireArrayRawData(buffer)
            let written = SocketRuntime.sendNonBlock(handleTmp, bufCp.pointer + offset, UInt32(batchSize), 0)
            releaseArrayRawData(bufCp)

            match {
                case written > 0 => BytesTransferred(UInt32(written))
                case written == 0 => throw SocketException("Failed to write: socket made no progress.")
                case SocketRuntime.errnoGet() == ERRNO_SOCK_EAGAIN => RetryAgain
                case _ => socketProcessErrno(ErrnoLabel.Write)
            }
        }
    }

    private func writeSlowpath(buffer: Array<Byte>, deadline: ?MonoTime, writtenBefore: Int64): Unit {
        var bytesWritten = writtenBefore
        // SEC-209: consecutive short writes can exhaust the budget without ever hitting EAGAIN.
        while (bytesWritten < buffer.size) {
            if (let Some(end) <- deadline) {
                remainingTimeout(end, ErrnoLabel.Write)
            }
            unsafe {
                match (writeImpl(buffer, bytesWritten)) {
                    case EOF => socketProcessErrno(ErrnoLabel.Write)
                    case BytesTransferred(count) =>
                        bytesWritten += Int64(count)
                        continue
                    case RetryAgain => ()
                }

                let waitCode = match (deadline) {
                    case None => SocketRuntime.waitSend(handle)
                    case Some(deadline) =>
                        SocketRuntime.waitSendTimeout(handle,
                            toDopraTimeout(remainingTimeout(deadline, ErrnoLabel.Write)))
                }

                if (waitCode == 0) {
                    continue
                } else {
                    socketProcessErrno(ErrnoLabel.Write)
                }
            }
        }
    }

    public override func read(buffer: Array<UInt8>, timeout: ?Duration): ?Int64 {
        match (readImpl(buffer)) {
            case EOF => None
            case BytesTransferred(bytesRead) => Int64(bytesRead)
            case RetryAgain => readSlowpath(buffer, deadlineFrom(visibleStreamTimeout(timeout)))
        }
    }

    @OverflowWrapping
    private func readImpl(buffer: Array<UInt8>): DopraAsyncResult {
        unsafe {
            let handleTmp = handle
            let size: Int32 = if (buffer.size > Int64(Int32.Max)) {
                Int32.Max
            } else {
                Int32(buffer.size)
            }

            let bufCp = acquireArrayRawData(buffer)
            let result = SocketRuntime.recvNonBlock(handleTmp, bufCp.pointer, UInt32(size), 0)
            releaseArrayRawData(bufCp)

            match {
                case result > 0 => DopraAsyncResult.BytesTransferred(UInt32(result))
                case result == 0 => DopraAsyncResult.EOF
                case SocketRuntime.errnoGet() == ERRNO_SOCK_EAGAIN => DopraAsyncResult.RetryAgain
                case _ => socketProcessErrno(ErrnoLabel.Read)
            }
        }
    }

    private func readSlowpath(buffer: Array<UInt8>, deadline: ?MonoTime): ?Int64 {
        // read() already saw EAGAIN. Wait before each retry and charge all
        // waits to the same deadline, including spurious readiness events.
        while (true) {
            unsafe {
                let waitCode = match (deadline) {
                    case None => SocketRuntime.waitRecv(handle)
                    case Some(deadline) =>
                        SocketRuntime.waitRecvTimeout(handle,
                            toDopraTimeout(remainingTimeout(deadline, ErrnoLabel.Read)))
                }
                if (waitCode != 0) {
                    socketProcessErrno(ErrnoLabel.Read)
                }
            }
            match (readImpl(buffer)) {
                case EOF => break
                case BytesTransferred(count) => return Int64(count)
                case RetryAgain => ()
            }
        }
        return None
    }

    @When[os == "Linux" && env != "android" && env != "ohos" && arch != "wasm32"]
    unsafe func readRaw(ptr: CPointer<Byte>, size: Int64, timeout: ?Duration): Int64 {
        let len = UInt32(boundedSocketSize(size, Int64(Int32.Max)))
        let nanos = match (visibleStreamTimeout(timeout)) {
            case None => UInt64.Max
            case Some(limit) => UInt64(limit.toNanoseconds())
        }
        let n = SocketRuntime.recvTimeout(handle, ptr, len, nanos)
        if (n < 0) { socketProcessErrno(ErrnoLabel.Read) }
        return Int64(n)
    }

    @When[(os == "Linux" && (env == "android" || env == "ohos" || arch == "wasm32")) ||
        os == "Windows" || os == "macOS" || os == "iOS"]
    unsafe func readRaw(ptr: CPointer<Byte>, size: Int64, timeout: ?Duration): Int64 {
        let sock = handle
        let len = if (size > Int64(Int32.Max)) { UInt32(Int32.Max) } else { UInt32(size) }
        let n = SocketRuntime.recvNonBlock(sock, ptr, len, 0)
        if (n >= 0) { return Int64(n) }
        let errno = getSocketError()
        if (errno != ERRNO_SOCK_EAGAIN) { throwSocketErrno(ErrnoLabel.Read, errno) }
        let end = deadlineFrom(visibleStreamTimeout(timeout))
        while (true) {
            waitForRecv(sock, end)
            let count = SocketRuntime.recvNonBlock(sock, ptr, len, 0)
            if (count >= 0) { return Int64(count) }
            if (getSocketError() != ERRNO_SOCK_EAGAIN) { socketProcessErrno(ErrnoLabel.Read) }
        }
        return 0
    }

    // The caller holds the writer session for both the immediate send and
    // every retry. A complete first send needs no deadline.
    @When[os == "Linux" || os == "Windows" || os == "macOS" || os == "iOS"]
    unsafe func writeRaw(ptr: CPointer<Byte>, size: Int64, timeout: ?Duration): Unit {
        if (size == 0) { return }
        let sock = handle
        let len = UInt32(boundedSocketSize(size, Int64(Int32.Max)))
        var n = Int64(SocketRuntime.sendNonBlock(sock, ptr, len, 0))
        if (n == size) { return }

        var offset = 0
        var end = None<MonoTime>
        while (true) {
            if (n < 0) {
                let errno = getSocketError()
                if (errno != ERRNO_SOCK_EAGAIN) { throwSocketErrno(ErrnoLabel.Write, errno) }
                end = retryDeadline(timeout, end)
                waitAfterSendErrno(sock, end, errno)
            } else if (n == 0) {
                throw SocketException("Failed to write: socket made no progress.")
            } else {
                offset += n
                if (offset == size) { return }
                end = retryDeadline(timeout, end)
            }
            if (offset > 0) {
                if (let Some(limit) <- end) { remainingTimeout(limit, ErrnoLabel.Write) }
            }
            let remaining = UInt32(boundedSocketSize(size - offset, Int64(Int32.Max)))
            n = Int64(SocketRuntime.sendNonBlock(sock, ptr + offset, remaining, 0))
        }
    }

    @When[os == "Linux" || os == "Windows" || os == "macOS" || os == "iOS"]
    unsafe func writeRaw(first: CPointer<Byte>, len1: Int64, second: CPointer<Byte>, len2: Int64,
        timeout: ?Duration): Unit {
        let sock = handle
        writeAll(sock, len1, len2, timeout) { off1, n1, off2, n2, err =>
            unsafe {
                if (n1 == 0) {
                    SocketRuntime.sendNonBlock(sock, second + off2, n2, 0)
                } else if (n2 == 0) {
                    SocketRuntime.sendNonBlock(sock, first + off1, n1, 0)
                } else {
                    SocketRuntime.writevNonBlock(sock, first + off1, n1, second + off2, n2, err)
                }
            }
        }
    }

    @When[os == "Linux" || os == "Windows" || os == "macOS" || os == "iOS"]
    func writev(first: Array<Byte>, second: Array<Byte>, timeout: ?Duration): Unit {
        if (first.isEmpty()) { return write(second, timeout) }
        if (second.isEmpty()) { return write(first, timeout) }
        let sock = handle
        writeAll(sock, first.size, second.size, timeout) { off1, n1, off2, n2, err =>
            unsafe {
                if (n1 == 0) {
                    let b = acquireArrayRawData(second)
                    let n = SocketRuntime.sendNonBlock(sock, b.pointer + off2, n2, 0)
                    releaseArrayRawData(b)
                    n
                } else {
                    let a = acquireArrayRawData(first)
                    let b = acquireArrayRawData(second)
                    let n = SocketRuntime.writevNonBlock(sock, a.pointer + off1, n1, b.pointer + off2, n2, err)
                    releaseArrayRawData(b)
                    releaseArrayRawData(a)
                    n
                }
            }
        }
    }

    // Limit each result to Int32 and account for progress across the boundary
    // without adding the two user-supplied lengths. No pins survive submit().
    @When[os == "Linux" || os == "Windows" || os == "macOS" || os == "iOS"]
    private func writeAll(sock: Int64, len1: Int64, len2: Int64, timeout: ?Duration,
        submit: (Int64, UInt32, Int64, UInt32, CPointer<Int32>) -> Int32): Unit {
        var deadline = None<MonoTime>
        var off1 = 0
        var off2 = 0
        while (off1 < len1 || off2 < len2) {
            if (off1 != 0 || off2 != 0) {
                deadline = retryDeadline(timeout, deadline)
                if (let Some(end) <- deadline) { remainingTimeout(end, ErrnoLabel.Write) }
            }
            let n1 = boundedSocketSize(len1 - off1, Int64(Int32.Max))
            let n2 = boundedSocketSize(len2 - off2, Int64(Int32.Max) - n1)
            var err = 0i32
            let n = Int64(submit(off1, UInt32(n1), off2, UInt32(n2), unsafe { CPointer<Int32>(inout err) }))
            if (n < 0) {
                let errno = if (err != 0) { err } else { getSocketError() }
                if (errno != ERRNO_SOCK_EAGAIN) { throwSocketErrno(ErrnoLabel.Write, errno) }
                deadline = retryDeadline(timeout, deadline)
                waitAfterSendErrno(sock, deadline, errno)
            } else if (n == 0) {
                throw SocketException("Failed to write: socket made no progress.")
            } else if (n <= n1) {
                off1 += n
            } else {
                off1 += n1
                off2 += n - n1
            }
        }
    }

    public override func accept(timeout: ?Duration): ?DopraTcpSocketImpl {
        let (h, _) = acceptImpl(timeout)
        return DopraTcpSocketImpl(AtomicInt64(h))
    }

    public override func send(_: Array<Byte>, _: ?Duration, _: SocketAddress): Int64 {
        throw UnsupportedException()
    }

    public override func receiveFrom(_: Array<UInt8>, _: ?Duration): ?(SocketAddress, Int64) {
        throw UnsupportedException()
    }

    public override unsafe func dispose(): Unit {
        address?.free()
        SocketRuntime.close(handle)
        handle = -1
    }

    protected override func onHandleReplaced(_: Int64): Unit {}

    public static redef func create(
        net: SocketNet,
        kind: AddressFamily,
        mode: SocketMode
    ): DopraTcpSocketImpl {
        return DopraTcpSocketImpl(AtomicInt64(createSocket(net, kind, mode)))
    }
}

// SocketHolder keeps the descriptor alive through each read/write session. Only
// the non-blocking syscall borrows array storage, never a readiness wait.
@When[os == "Linux" || os == "macOS" || os == "iOS"]
class DopraOtherSocketImpl <: DopraSocketImpl<DopraOtherSocketImpl> {
    private init(_handle: AtomicInt64) {
        super(_handle)
    }

    public override func write(buffer: Array<Byte>, timeout: ?Duration): Unit {
        var deadline = initialDeadline(timeout)
        let immediate = timeout == Duration.Zero
        let sock = handle
        var offset = 0
        while (offset < buffer.size) {
            // A zero timeout still permits consecutive successful non-blocking writes.
            if (!immediate) {
                if (let Some(end) <- deadline) { remainingTimeout(end, ErrnoLabel.Write) }
            }
            let size = UInt32(socketChunkSize(buffer.size - offset))
            let n = unsafe {
                let data = acquireArrayRawData(buffer)
                let rc = SocketRuntime.sendNonBlock(sock, data.pointer + offset, size, 0)
                releaseArrayRawData(data)
                rc
            }
            if (n > 0) {
                offset += Int64(n)
                if (offset < buffer.size) { deadline = retryDeadline(timeout, deadline) }
            } else if (n == 0) {
                SocketException.throwClosedException()
            } else {
                let errno = getSocketError()
                deadline = retryDeadline(timeout, deadline)
                waitAfterSendErrno(sock, deadline, errno)
            }
        }
    }

    public override func read(buffer: Array<Byte>, timeout: ?Duration): ?Int64 {
        var deadline = initialDeadline(timeout)
        let sock = handle
        let size = UInt32(socketChunkSize(buffer.size))
        while (true) {
            let n = unsafe {
                let data = acquireArrayRawData(buffer)
                let rc = SocketRuntime.recvNonBlock(sock, data.pointer, size, 0)
                releaseArrayRawData(data)
                rc
            }
            if (n >= 0) { return Int64(n) }
            if (getSocketError() != ERRNO_SOCK_EAGAIN) { socketProcessErrno(ErrnoLabel.Read) }
            deadline = retryDeadline(timeout, deadline)
            waitForRecv(sock, deadline)
        }
        return None
    }

    public override func receiveFrom(buffer: Array<Byte>, timeout: ?Duration): ?(SocketAddress, Int64) {
        let deadline = deadlineFrom(timeout)
        let sock = handle
        let size = UInt32(socketChunkSize(buffer.size))
        // The exclusive reader owns the address scratch space. Pass a fresh
        // copy of its capacity each time, since recvfrom overwrites socklen_t.
        let storage = ensureAddress()
        unsafe { setFamily(storage.ptr, 0) }
        while (true) {
            var addr = storage
            let n = unsafe {
                let source = CPointer<SockAddr>(inout addr)
                let data = acquireArrayRawData(buffer)
                let rc = SocketRuntime.recvFromNonBlock(sock, data.pointer, size, 0, source)
                releaseArrayRawData(data)
                rc
            }
            // Zero is a valid datagram. Preserve the runtime's count on truncation.
            if (n >= 0) { return (unsafe { addr.toSocketAddress() }, Int64(n)) }
            waitAfterRecvError(sock, deadline)
        }
        return None
    }

    public override func send(buffer: Array<Byte>, timeout: ?Duration, destination: SocketAddress): Int64 {
        if (buffer.isEmpty()) {
            throw SocketException("Cannot send an empty payload to a datagram socket.")
        }
        if (sendAddress.isNull()) { sendAddress = SockAddr().ptr }
        var addr = SockAddr(destination, sendAddress)
        let deadline = deadlineFrom(timeout)
        let sock = handle
        let size = UInt32(boundedSocketSize(buffer.size, Int64(Int32.Max)))
        while (true) {
            let n = unsafe {
                let dest = CPointer<SockAddr>(inout addr)
                let data = acquireArrayRawData(buffer)
                let rc = SocketRuntime.sendToNonBlock(sock, data.pointer, size, 0, dest)
                releaseArrayRawData(data)
                rc
            }
            if (n >= 0) { return Int64(n) }
            waitAfterSendError(sock, deadline)
        }
        return 0
    }

    // A writer can run concurrently with a reader. Keep their scratch buffers separate.
    private var sendAddress = CPointer<Unit>()

    public override func accept(timeout: ?Duration): ?DopraOtherSocketImpl {
        let (h, _) = acceptImpl(timeout)
        return DopraOtherSocketImpl(AtomicInt64(h))
    }

    public override unsafe func dispose(): Unit {
        LibC.free(sendAddress)
        address?.free()
        SocketRuntime.close(handle)
        handle = -1
    }

    protected override func onHandleReplaced(_: Int64): Unit {}

    public static redef func create(net: SocketNet, kind: AddressFamily, mode: SocketMode): DopraOtherSocketImpl {
        return DopraOtherSocketImpl(AtomicInt64(createSocket(net, kind, mode)))
    }
}

@When[os != "Linux" && os != "macOS" && os != "iOS"]
class DopraOtherSocketImpl <: DopraSocketImpl<DopraOtherSocketImpl> {
    private let socketBufferPtr: SocketBufferPtr

    private init(
        socketBufferPtr: SocketBufferPtr,
        _handle: AtomicInt64
    ) {
        super(_handle)
        this.socketBufferPtr = socketBufferPtr
    }

    public override func write(buffer: Array<Byte>, timeout: ?Duration): Unit {
        // SEC-209 fix: one deadline for the whole write call, computed once by deadlineFrom.
        // Retries of SocketBuffers.write below get the remaining time of this deadline
        // instead of a full fresh timeout, so a peer that drains data slowly cannot extend
        // a single write call indefinitely (Slowloris DoS). Duration.Zero keeps a
        // non-blocking attempt for every call: each retry either makes progress or throws.
        let budget = visibleStreamTimeout(timeout)
        writeBuffered(buffer, deadlineFrom(budget), budget?.toNanoseconds() ?? -1)
    }

    private func writeBuffered(buffer: Array<Byte>, deadline: ?MonoTime, firstTimeoutNano: Int64): Unit {
        let writeSize = buffer.size
        var writeToBufferSize: Int64 = 0
        while (writeToBufferSize < writeSize) {
            let bufferOnceSize: Int64 = if (writeSize - writeToBufferSize < Int64(SOCK_WRITE_BUFFER_SIZE)) {
                writeSize - writeToBufferSize
            } else {
                Int64(SOCK_WRITE_BUFFER_SIZE)
            }
            var copyLen: Int32 = 0
            unsafe {
                let bufCp = acquireArrayRawData(buffer)
                // bufCp.pointer copy to socketBufferPtr
                copyLen = SocketBuffers.copyIn(socketBufferPtr, bufCp.pointer + writeToBufferSize,
                    Int64(SOCK_WRITE_BUFFER_SIZE), Int32(bufferOnceSize))
                releaseArrayRawData(bufCp)
            }
            if (copyLen == 0) {
                SocketException.throwClosedException()
            } else if (copyLen < 0) {
                throw SocketException("Failed to write data: socket copy error.")
            }
            writeToBufferSize += bufferOnceSize
            var bufferSentSize: Int64 = 0
            while (bufferSentSize < bufferOnceSize) {
                // Duration.Zero (timeoutNano == 0) keeps a non-blocking attempt on every call;
                // finite timeouts consume their remaining budget from the shared deadline.
                let timeoutNano = if (firstTimeoutNano == 0) {
                    0
                } else {
                    remainingTimeoutNanos(deadline, ErrnoLabel.Write)
                }
                let writeLen = unsafe {
                    SocketBuffers.write(socketBufferPtr, UIntNative(bufferSentSize),
                        Int32(bufferOnceSize - bufferSentSize), timeoutNano, 0)
                }
                if (writeLen == 0) {
                    SocketException.throwClosedException()
                } else if (writeLen < 0) {
                    socketProcessErrno(ErrnoLabel.Write)
                }
                bufferSentSize += Int64(writeLen)
            }
        }
    }

    public override func read(buffer: Array<UInt8>, timeout: ?Duration): ?Int64 {
        let timeoutNano = visibleStreamTimeout(timeout)?.toNanoseconds() ?? -1
        let readLen: Int32 = unsafe {
            SocketBuffers.read(socketBufferPtr, 0, Int32(boundedSocketSize(buffer.size, Int64(Int32.Max))),
                timeoutNano, 0)
        }
        if (readLen < 0) {
            socketProcessErrno(ErrnoLabel.Read)
        }
        if (readLen == 0) {
            return 0
        } else {
            var copyLen: Int32 = 0
            unsafe {
                let bufCp = acquireArrayRawData(buffer)
                // socketBufferPtr copy to bufCp.pointer
                copyLen = SocketBuffers.copyOut(socketBufferPtr, bufCp.pointer, buffer.size, readLen)
                releaseArrayRawData(bufCp)
            }
            if (copyLen == 0) {
                return None
            } else if (copyLen < 0) {
                throw SocketException("Failed to read data: socket copy error.")
            }
            return Int64(copyLen)
        }
    }

    public override func accept(timeout: ?Duration): ?DopraOtherSocketImpl {
        let (h, net) = acceptImpl(timeout)
        let buffer = try {
            createBuffer(h, net)
        } catch (e: Exception) {
            unsafe { SocketRuntime.close(h) }
            throw e
        }
        return DopraOtherSocketImpl(buffer, AtomicInt64(h))
    }

    public override func receiveFrom(buffer: Array<UInt8>, timeout: ?Duration): ?(SocketAddress, Int64) {
        if (buffer.size == 0) {
            throw SocketException("The buffer is empty.")
        }
        let (address, readLen) = unsafe {
            var addr = SockAddr()
            try {
                let timeoutNano = timeout?.toNanoseconds() ?? -1
                let r = SocketBuffers.recvFrom(socketBufferPtr, 0,
                    Int32(boundedSocketSize(buffer.size, Int64(Int32.Max))), timeoutNano,
                    CPointer<SockAddr>(inout addr), 0)
                if (r < 0) {
                    socketProcessErrno(ErrnoLabel.Read)
                }
                // Can not get address if timeout
                (addr.toSocketAddress(), r)
            } finally {
                addr.free()
            }
        }

        var copyLen: Int32 = 0
        unsafe {
            let bufCp = acquireArrayRawData(buffer)

            // socketBufferPtr copy to bufCp.pointer
            // MSG_TRUNC can report the original datagram size. Only its prefix was received.
            let copied = Int32(min(Int64(readLen), buffer.size))
            copyLen = SocketBuffers.copyOut(socketBufferPtr, bufCp.pointer, buffer.size, copied)
            releaseArrayRawData(bufCp)
            if (copyLen < 0) {
                throw SocketException("Failed to receive data: socket copy error.")
            }
        }

        return (address, Int64(readLen))
    }

    /**
     * Sends the buffer content as a datagram to the specified destination.
     *
     * @throws SocketException if the payload is empty, if the socket is already
     *         closed, or if the data cannot be sent.
     */
    public override func send(buffer: Array<Byte>, timeout: ?Duration, destination: SocketAddress): Int64 {
        if (buffer.size == 0) {
            // Reject an empty payload explicitly. Otherwise it reaches SocketBuffers.copyIn,
            // which returns 0 for an empty copy size, a value indistinguishable from a closed
            // socket, and would be misreported as "Socket is already closed".
            throw SocketException("Cannot send an empty payload to a datagram socket.")
        }
        let sendLen = Int32(boundedSocketSize(buffer.size, Int64(Int32.Max)))
        var copyLen: Int32 = 0
        unsafe {
            let bufCp = acquireArrayRawData(buffer)
            // bufCp.pointer copy to socketBufferPtr
            copyLen = SocketBuffers.copyIn(socketBufferPtr, bufCp.pointer, Int64(SOCK_WRITE_BUFFER_SIZE),
                sendLen)
            releaseArrayRawData(bufCp)
        }
        if (copyLen == 0) {
            SocketException.throwClosedException()
        } else if (copyLen < 0) {
            throw SocketException("Failed to write data: socket copy error.")
        } else {
            let writeLen = unsafe {
                var addr = SockAddr(destination)

                let timeoutNano = timeout?.toNanoseconds() ?? -1
                let r = SocketBuffers.sendTo(socketBufferPtr, 0, sendLen, timeoutNano,
                    CPointer<SockAddr>(inout addr), 0)
                addr.free()
                r
            }

            if (writeLen < 0) {
                socketProcessErrno(ErrnoLabel.Write)
            }

            return Int64(writeLen)
        }
    }

    public override unsafe func dispose(): Unit {
        address?.free()
        SocketBuffers.close(socketBufferPtr, handle)
    }

    public static redef func create(
        net: SocketNet,
        kind: AddressFamily,
        mode: SocketMode
    ): DopraOtherSocketImpl {
        let handle = createSocket(net, kind, mode)
        let buffer = try {
            createBuffer(handle, net)
        } catch (e: Exception) {
            unsafe { SocketRuntime.close(handle) }
            throw e
        }

        return DopraOtherSocketImpl(buffer, AtomicInt64(handle))
    }

    private static func createBuffer(handle: Int64, net: SocketNet): SocketBufferPtr {
        // Both buffer sizes must be SOCK_WRITE_BUFFER_SIZE for UDP/UNIX:
        // - wBufSize: the stream write loop chunks payloads by SOCK_WRITE_BUFFER_SIZE
        //   and SocketBuffers.copyIn rejects copyLen larger than wBufSize.
        // - rBufSize: a 65536-byte datagram can now be sent as a single packet,
        //   but the buffer caps each recv at rBufSize, and POSIX
        //   recv silently discards the tail of a truncated datagram.
        let readBufferSize = match (net) {
            case TCP => SOCK_READ_BUFFER_SIZE
            case UDP | UNIX => SOCK_WRITE_BUFFER_SIZE
        }
        let writeBufferSize = SOCK_WRITE_BUFFER_SIZE

        let buffer = unsafe { SocketBuffers.create(handle, readBufferSize, writeBufferSize) }
        if (buffer.isNull()) {
            throw SocketException("Failed to create socket buffer.")
        }

        return buffer
    }

    protected override func onHandleReplaced(newHandle: Int64): Unit {
        // A concurrent receiveFrom may hold a buffer reference. Atomically update
        // only the handle so that a stale reference count cannot free the buffer.
        unsafe { SocketBuffers.setHandle(socketBufferPtr, newHandle) }
    }
}

enum DopraAsyncResult {
    | BytesTransferred(UInt32)
    | RetryAgain
    | EOF
}
