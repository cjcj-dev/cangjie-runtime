/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

package std.net

import std.sync.*

// here we have generic type parameter: it's important to keep it
// as we abuse generic instantiation to avoid virtual invocations
interface PlatformSocket<Self> where Self <: PlatformSocket<Self> {
    func write(buffer: Array<Byte>, timeout: ?Duration): Unit

    func read(buffer: Array<UInt8>, timeout: ?Duration): ?Int64

    func send(buffer: Array<Byte>, timeout: ?Duration, destination: SocketAddress): Int64

    func receiveFrom(buffer: Array<UInt8>, timeout: ?Duration): ?(SocketAddress, Int64)

    /**
     * Connect socket to the specified address, optionally binding it to a local address.
     * For negotiated protocols, the specified timeout is also considered
     */
    func connect(localAddress: ?SocketAddress, address: SocketAddress, timeout: ?Duration): Unit

    func disconnect(): Unit

    func bindListen(address: SocketAddress, backlogSize: ?Int32, ignoreAlreadyBound!: Bool): Unit

    func accept(timeout: ?Duration): ?Self

    func shutdown(): Unit

    func detectLocalAddress(): ?SocketAddress

    func detectRemoteAddress(): ?SocketAddress

    unsafe func getSocketOption(
        level: Int32,
        option: Int32,
        value: CPointer<Unit>,
        valueLength: CPointer<UIntNative>
    ): Unit

    unsafe func setSocketOption(
        level: Int32,
        option: Int32,
        value: CPointer<Unit>,
        valueLength: UIntNative
    ): Unit

    func getSocketOptionIntNative(
        level: Int32,
        option: Int32
    ): IntNative

    func setSocketOptionIntNative(
        level: Int32,
        option: Int32,
        value: IntNative
    ): Unit

    func setKeepAlive(config: ?SocketKeepAliveConfig): Bool

    /**
     * This is the terminal disposal function that should release resources.
     *
     * This is guaranteed to be invoked exactly once (unless process exit) and
     * no other member functions will be invoked for this instance.
     * It is also guaranteed that this function will be never invoked concurrently
     * with other member functions.
     */
    unsafe func dispose(): Unit

    static func create(
        net: SocketNet,
        kind: AddressFamily,
        mode: SocketMode
    ): Self
}

/**
 * This is a socket common implementation shared across different socket types.
 *
 * Here we have generic type parameter: it's important to keep it
 * as we abuse generic instantiation to avoid virtual invocations
 */
class SocketCommon<NS> <: Resource & ToString where NS <: PlatformSocket<NS> {
    internal var readTimeout_: ?Duration = None
    internal var writeTimeout_: ?Duration = None

    private var bindToDevice_: ?String = None
    private var keepAlive_: ?SocketKeepAliveConfig = None

    private let addressLock = NonReentrantReadWriteMutex()

    // the addresses should be guarded by the lock
    // these contains initial requested local/remote address
    // however after connect/bind/accept they are switched to None and after that
    // could be lazily detected to real local/remote address
    private var remoteAddress_ = ExternallyLockedLazy<?SocketAddress, SocketHolder<NS>>()
    private var localAddress_ = ExternallyLockedLazy<?SocketAddress, SocketHolder<NS>>()

    // Lock-free cache for connected remoteAddress to avoid read-lock acquisition on hot paths.
    // Populated and cleared exclusively under addressLock.writeMutex.
    private let cachedRemoteAddress = AtomicOptionReference<SocketAddress>()

    private SocketCommon(
        internal let holder: SocketHolder<NS>,
        let kind: AddressFamily
    ) {}

    private init(
        create: () -> NS,
        kind: AddressFamily
    ) {
        this(SocketHolder<NS>(create), kind)
    }

    init(
        net: SocketNet,
        kind: AddressFamily,
        mode: SocketMode
    ) {
        this(
            {=> NS.create(net, kind, mode)},
            kind
        )
    }

    private init(
        existing: NS,
        kind: AddressFamily
    ) {
        this(SocketHolder<NS>(acceptedSocket: existing), kind)
    }

    /**
     * A preconfigured local address to bind at if invoked before bind()
     * or a real local address on which the socket is actually bound.
     */
    mut prop localAddress: ?SocketAddress {
        get() {
            checkNotClosed()
            localAddress_.compute(addressLock, holder, lazyLocalAddress)
        }
        set(newAddress) {
            checkNotClosed()
            checkNotBound()
            localAddress_.putValue(addressLock, newAddress)
        }
    }

    private static func lazyLocalAddress(holder: SocketHolder<NS>): ?SocketAddress {
        holder.use<?SocketAddress> {
            socket, state =>
                state.ensureBound()
                socket.detectLocalAddress()
        } ?? SocketException.throwClosedException()
    }

    /**
     * A preconfigured remote address to connect to if invoked before connect()
     * or a real local address to which the socket is connected.
     */
    mut prop remoteAddress: ?SocketAddress {
        get() {
            let s = holder.state
            s.ensureNotClosed()
            if (s.connected) {
                if (let Some(addr) <- cachedRemoteAddress.load()) {
                    return addr
                }
                return computeConnectedRemoteAddress()
            }
            remoteAddress_.compute(addressLock, holder, lazyRemoteAddress)
        }
        set(newAddress) {
            checkNotClosed()
            checkNotConnected()
            addressLock.writeMutex.lock()
            cachedRemoteAddress.store(None)
            remoteAddress_.directValue = newAddress
            addressLock.writeMutex.unlock()
        }
    }

    private func computeConnectedRemoteAddress(): ?SocketAddress {
        addressLock.writeMutex.lock()
        try {
            if (let Some(existing) <- remoteAddress_.directValue) {
                if (holder.state.connected) {
                    if (let Some(addr) <- existing) {
                        cachedRemoteAddress.store(addr)
                    }
                }
                return existing
            }
            let newValue = lazyRemoteAddress(holder)
            remoteAddress_.directValue = newValue
            if (holder.state.connected) {
                if (let Some(addr) <- newValue) {
                    cachedRemoteAddress.store(addr)
                }
            }
            return newValue
        } finally {
            addressLock.writeMutex.unlock()
        }
    }

    private static func lazyRemoteAddress(holder: SocketHolder<NS>): ?SocketAddress {
        holder.use<?SocketAddress> {
            socket, state =>
                if (!state.connected) {
                    return None
                }
                socket.detectRemoteAddress()
        } ?? SocketException.throwClosedException()
    }

    mut prop bindToDevice: ?String {
        get() {
            checkNotClosed()
            bindToDevice_
        }
        set(newDevice) {
            checkNotClosed()
            checkNotBound()
            bindToDevice_ = newDevice
        }
    }

    prop isBound: Bool {
        get() {
            holder.state.bound
        }
    }

    prop isConnected: Bool {
        get() {
            holder.state.connected
        }
    }

    // note that this is suitable only for some cases when races is not a problem
    func checkNotClosed() {
        holder.state.ensureNotClosed()
    }

    func checkNotBound() {
        holder.state.ensureNotBound()
    }

    func checkNotConnected() {
        holder.state.ensureNotConnected()
    }

    mut prop readTimeout: ?Duration {
        get() {
            checkNotClosed()
            readTimeout_
        }
        set(newTimeout) {
            checkNotClosed()
            readTimeout_ = newTimeout
        }
    }

    mut prop writeTimeout: ?Duration {
        get() {
            checkNotClosed()
            writeTimeout_
        }
        set(newTimeout) {
            checkNotClosed()
            writeTimeout_ = newTimeout
        }
    }

    mut prop keepAlive: ?SocketKeepAliveConfig {
        get() {
            checkNotClosed()
            keepAlive_
        }
        set(newValue) {
            holder.use<Unit> {
                socket, _ => if (socket.setKeepAlive(newValue)) {
                    keepAlive_ = newValue
                }
            } ?? SocketException.throwClosedException()
        }
    }

    // Native and vectored I/O use the same holder sessions as array I/O.
    @When[os == "Linux" || os == "Windows" || os == "macOS" || os == "iOS"]
    func readConnected(operation: (NS, ?Duration) -> Int64): Int64 {
        holder.read<Int64> { socket, state =>
            state.ensureConnected()
            operation(socket, readTimeout_)
        } ?? 0
    }

    @When[os == "Linux" || os == "Windows" || os == "macOS" || os == "iOS"]
    func writeConnected(operation: (NS, ?Duration) -> Unit): Unit {
        holder.write<Unit> { socket, state =>
            state.ensureConnected()
            operation(socket, writeTimeout_)
        } ?? SocketException.throwClosedException()
    }

    func write(payload: Array<Byte>): Unit {
        let h = holder
        let (socket, state) = h.startWriting() ?? SocketException.throwClosedException()
        try {
            state.ensureConnected()
            socket.write(payload, writeTimeout_)
        } finally {
            h.leaveWrite()
        }
    }

    func read(buffer: Array<Byte>): Int64 {
        if (buffer.isEmpty()) {
            emptyBufferException()
        }

        let h = holder
        let (socket, state) = h.startReading() ?? return 0
        try {
            state.ensureConnected()
            return socket.read(buffer, readTimeout_) ?? 0
        } finally {
            h.leaveRead()
        }
    }

    private static func emptyBufferException(): Nothing {
        throw IllegalArgumentException("Buffer is empty.")
    }

    func send(payload: Array<Byte>, destination: SocketAddress): Int64 {
        let h = holder
        let (socket, state) = h.startWriting() ?? SocketException.throwClosedException()
        try {
            state.ensureBound()
            return socket.send(payload, writeTimeout_, destination)
        } finally {
            h.leaveWrite()
        }
    }

    func receiveFrom(buffer: Array<UInt8>): ?(SocketAddress, Int64) {
        if (buffer.isEmpty()) {
            throw IllegalArgumentException("Buffer is empty.")
        }

        let h = holder
        let (socket, state) = h.startReading() ?? return None
        try {
            state.ensureBound()
            return socket.receiveFrom(buffer, readTimeout_)
        } finally {
            h.leaveRead()
        }
    }

    func connect(
        timeout: ?Duration,
        shouldBeBound!: Bool = false,
        mayBeAlreadyConnected!: Bool = false
    ): Unit {
        timeout?.throwIfNegative("Timeout")
        holder.write<Unit> {
            socket, state =>
                if (state.failed) {
                    throw SocketException("Socket is already bound.")
                }
                if (shouldBeBound) {
                    state.ensureBindInvoked()
                }
                if (!mayBeAlreadyConnected) {
                    state.ensureNotConnected()
                }

                addressLock.writeMutex.lock() // we need this because we are touching local/remote address
                try {
                    connectImpl(socket, state, timeout)
                } catch (e: Exception) {
                    holder.markFailed()
                    throw e
                } finally {
                    addressLock.writeMutex.unlock()
                }
        } ?? SocketException.throwClosedException()
    }

    func connectToRemote(remote: SocketAddress): Unit {
        remoteAddress = remote
        try {
            connect(None, shouldBeBound: true)
        } catch (e: Exception) {
            remoteAddress = None
            throw e
        }
    }

    // should be only invoked under addressLock
    private func connectImpl(socket: NS, state: SocketState, timeout: ?Duration): Unit {
        cachedRemoteAddress.store(None)
        let address = remoteAddress_.directValue |> unwrapOption |> getOrFail<SocketAddress> {
            SocketException("No address specified to connect to.")
        }

        let bindAddress: ?SocketAddress = if (state.bound) {
            None
        } else {
            applyBindToDevice()
            localAddress_.directValue |> unwrapOption
        }
        socket.connect(bindAddress, address, timeout)

        if (!state.bound) {
            // even if we didn't do bind() explicitly in the if-block before
            // we are bound in connect() anyway
            // so we are marking a connected socket as bound
            holder.markBound()
        }
        holder.markConnected()
        localAddress_.clearWithoutLock()
        remoteAddress_.clearWithoutLock()
        cachedRemoteAddress.store(None)
    }

    func disconnect(): Unit {
        holder.write<Unit> {
            socket, state =>
                state.ensureBindInvoked()
                if (!state.connected) {
                    return
                }

                addressLock.writeMutex.lock() // we need this because we are touching local/remote address
                try {
                    let local = populateLocalAddressUnderLock(socket)
                    cachedRemoteAddress.store(None)
                    socket.disconnect()
                    holder.unmarkConnected()
                    remoteAddress_.clearWithoutLock()
                    cachedRemoteAddress.store(None)

                    if (let Some(before) <- local) {
                        restoreLocalAddress(socket, before)
                    }
                } catch (e: Exception) {
                    holder.markFailed()
                    throw e
                } finally {
                    addressLock.writeMutex.unlock()
                }
        } ?? SocketException.throwClosedException()
    }

    private func restoreLocalAddress(socket: NS, before: SocketAddress) {
        if (before.family == AddressFamily.UNIX) {
            return
        }

        localAddress_.directValue = before
        bindImpl(socket, None, bindRequired: true, ignoreAlreadyBound: true)
        localAddress_.directValue = None
    }

    private func populateLocalAddressUnderLock(socket: NS): ?SocketAddress {
        try {
            let address = socket.detectLocalAddress()
            localAddress_.directValue = address
            return address
        } catch (_) {
            return None
        }
    }

    func bind(backlogSize: ?Int32): Unit {
        if (let Some(backlogSize) <- backlogSize) {
            if (backlogSize < 0) {
                throw IllegalArgumentException("Backlog size cannot be negative, got '${backlogSize}'.")
            }
        }

        holder.write<Unit> {
            socket, state =>
                state.ensureNotBound()
                if (state.failed) {
                    throw SocketException("Socket is already bound.")
                }

                addressLock.writeMutex.lock() // we need this because we are touching local/remote address
                try {
                    bindImpl(socket, backlogSize, bindRequired: true)
                    holder.markBound()
                    localAddress_.clearWithoutLock()
                } catch (e: Exception) {
                    holder.markFailed()
                    throw e
                } finally {
                    addressLock.writeMutex.unlock()
                }
        } ?? SocketException.throwClosedException()
    }

    // should be only invoked under addressLock
    // doesn't mark as bound: should be done outside
    private func bindImpl(
        socket: NS,
        backlogSize: ?Int32,
        bindRequired!: Bool,
        ignoreAlreadyBound!: Bool = false
    ): Unit {
        applyBindToDevice()

        if (let Some(localAddress) <- (localAddress_.directValue |> unwrapOption)) {
            socket.bindListen(localAddress, backlogSize, ignoreAlreadyBound: ignoreAlreadyBound)
        } else if (bindRequired) {
            throw SocketException("No local address specified for bind.")
        }
    }

    func accept(timeout: ?Duration): ?SocketCommon<NS> {
        let accepted = holder.read {
            socket: NS, state: SocketState =>
                state.ensureBound()
                socket.accept(timeout?.throwIfNegative("Timeout"))
        } |> unwrapOption

        if (let Some(accepted) <- accepted) {
            return SocketCommon<NS>(accepted, kind)
        }

        return None
    }

    unsafe func getSocketOption(
        level: Int32,
        option: Int32,
        value: CPointer<Unit>,
        valueLength: CPointer<UIntNative>
    ): Unit {
        holder.use<Unit> {
            socket, _ => socket.getSocketOption(level, option, value, valueLength)
        } ?? SocketException.throwClosedException()
    }

    unsafe func setSocketOption(
        level: Int32,
        option: Int32,
        value: CPointer<Unit>,
        valueLength: UIntNative
    ): Unit {
        holder.use<Unit> {
            socket, _ => socket.setSocketOption(level, option, value, valueLength)
        } ?? SocketException.throwClosedException()
    }

    func getSocketOptionIntNative(
        level: Int32,
        option: Int32
    ): IntNative {
        holder.use<IntNative> {
            socket, _ => socket.getSocketOptionIntNative(level, option)
        } ?? SocketException.throwClosedException()
    }

    func setSocketOptionIntNative(
        level: Int32,
        option: Int32,
        value: IntNative
    ): Unit {
        holder.use<Unit> {
            socket, _ => socket.setSocketOptionIntNative(level, option, value)
        } ?? SocketException.throwClosedException()
    }

    func getSocketOptionBool(
        level: Int32,
        option: Int32
    ): Bool {
        getSocketOptionIntNative(level, option) != 0
    }

    func setSocketOptionBool(
        level: Int32,
        option: Int32,
        value: Bool
    ): Unit {
        setSocketOptionIntNative(level, option, if (value) {
            1
        } else {
            0
        })
    }

    func getSendBufferSize(): Int64 {
        Int64(getSocketOptionIntNative(SOL_SOCKET, SOCK_SNDBUF))
    }

    func setSendBufferSize(newSize: Int64): Unit {
        if (newSize <= 0) {
            throw IllegalArgumentException("Invalid send buffer size: must be positive, got '${newSize}'.")
        }
        setSocketOptionIntNative(SOL_SOCKET, SOCK_SNDBUF, IntNative(newSize))
    }

    func getReceiveBufferSize(): Int64 {
        Int64(getSocketOptionIntNative(SOL_SOCKET, SOCK_RCVBUF))
    }

    func setReceiveBufferSize(newSize: Int64): Unit {
        if (newSize <= 0) {
            throw IllegalArgumentException("Invalid receive buffer size: must be positive, got '${newSize}'.")
        }
        setSocketOptionIntNative(SOL_SOCKET, SOCK_RCVBUF, IntNative(newSize))
    }

    public override func isClosed(): Bool {
        holder.isClosed()
    }

    public override func close(): Unit {
        holder.close()
    }

    public override func toString(): String {
        var state = match (holder.state.nativeState) {
            case SocketNotCreated => return "unconnected, unbound"
            case SocketPrepared => ""
            case SocketClosing => "closing"
            case SocketDisposed => return "closed"
        }

        var local: ?SocketAddress = None
        var remote: ?SocketAddress = None

        addressLock.readMutex.lock()
        try {
            if (holder.state.bound) {
                local = (localAddress_.directValue |> unwrapOption) ?? holder.use<?SocketAddress> {
                    socket, _ => socket.detectLocalAddress()
                } ?? return "closing"
            }
            if (holder.state.connected) {
                remote = cachedRemoteAddress.load() ?? (remoteAddress_.directValue |> unwrapOption) ?? holder.use<?SocketAddress> {
                    socket, _ => socket.detectRemoteAddress()
                } ?? return "closing"
            }
        } finally {
            addressLock.readMutex.unlock()
        }

        let addressPart = match ((local, remote)) {
            case (Some(local), Some(remote)) => "${local} -> ${remote}"
            case (Some(local), None) => "bound at ${local}"
            case (None, Some(remote)) => "? -> ${remote}"
            case (None, None) => "unconnected, unbound"
        }

        return if (state.isEmpty()) {
            addressPart
        } else {
            state + ", " + addressPart
        }
    }

    private func applyBindToDevice() {
        if (OS == OS_WINDOWS) {
            return
        }

        unsafe {
            let bindToDevice = bindToDevice_ ?? return ()
            try (s = LibC.mallocCString(bindToDevice).asResource()) {
                if (s.value.isNull()) {
                    throw SocketException("MallocCString failed.")
                }
                setSocketOption(
                    SOL_SOCKET,
                    SOCK_BINDTODEVICE,
                    CPointer(s.value.getChars()),
                    UIntNative(s.value.size())
                )
            }
        }
    }
}

// this is a specialized lazy implementation
// the main goal was to keep it as small as possible
// so we don't keep fields other than 'value'
struct ExternallyLockedLazy<T, Arg> {
    private var value: ?T = None

    // provide should never cause recursion otherwise self-lock will occur
    mut func compute(lock: NonReentrantReadWriteMutex, arg: Arg, provider: (Arg) -> T): T {
        if (let Some(value) <- tryGet(lock)) {
            return value
        }
        return doCompute(lock, arg, provider)
    }

    mut prop directValue: ?T {
        get() {
            value
        }
        set(newValue) {
            value = newValue
        }
    }

    mut func clearWithoutLock(): Unit {
        value = None
    }

    mut func putValue(lock: NonReentrantReadWriteMutex, value: T): Unit {
        lock.writeMutex.lock()
        this.value = value
        lock.writeMutex.unlock()
    }

    private func tryGet(lock: NonReentrantReadWriteMutex): ?T {
        lock.readMutex.lock()
        try {
            if (let Some(value) <- value) {
                return value
            }
        } finally {
            lock.readMutex.unlock()
        }
        return None
    }

    private mut func doCompute(lock: NonReentrantReadWriteMutex, arg: Arg, provider: (Arg) -> T): T {
        lock.writeMutex.lock()
        try {
            if (let Some(value) <- value) {
                return value
            }
            let newValue = provider(arg)
            this.value = newValue
            return newValue
        } finally {
            lock.writeMutex.unlock()
        }
    }
}

// Keep the TCP session across all retries without capturing buffers in a
// callback. As for array I/O, close waits for the last session to leave.
@When[os == "Linux" || os == "Windows" || os == "macOS" || os == "iOS"]
extend SocketCommon<ActualTcpPlatformSocket> {
    unsafe func readConnectedRaw(ptr: CPointer<Byte>, size: Int64): Int64 {
        let h = holder
        let (socket, state) = h.startReading() ?? return 0
        try {
            state.ensureConnected()
            return socket.readRaw(ptr, size, readTimeout_)
        } finally {
            h.leaveRead()
        }
    }

    unsafe func writeConnectedRaw(ptr: CPointer<Byte>, size: Int64): Unit {
        let h = holder
        let (socket, state) = h.startWriting() ?? SocketException.throwClosedException()
        try {
            state.ensureConnected()
            socket.writeRaw(ptr, size, writeTimeout_)
        } finally {
            h.leaveWrite()
        }
    }

    unsafe func writeConnectedRaw(first: CPointer<Byte>, len1: Int64, second: CPointer<Byte>, len2: Int64): Unit {
        if (len2 == 0) { return writeConnectedRaw(first, len1) }
        if (len1 == 0) { return writeConnectedRaw(second, len2) }
        let h = holder
        let (socket, state) = h.startWriting() ?? SocketException.throwClosedException()
        try {
            state.ensureConnected()
            socket.writeRaw(first, len1, second, len2, writeTimeout_)
        } finally {
            h.leaveWrite()
        }
    }

    func writeConnectedV(first: Array<Byte>, second: Array<Byte>): Unit {
        let h = holder
        let (socket, state) = h.startWriting() ?? SocketException.throwClosedException()
        try {
            state.ensureConnected()
            socket.writev(first, second, writeTimeout_)
        } finally {
            h.leaveWrite()
        }
    }
}
