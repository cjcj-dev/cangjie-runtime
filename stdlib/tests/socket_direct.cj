// Linux. Run in a fresh working directory for the Unix socket paths.
import std.net.*

// std.net rejects empty sendTo payloads, but peers can send empty UDP packets.
foreign {
    func socket(domain: Int32, kind: Int32, protocol: Int32): Int32
    func sendto(fd: Int32, data: CPointer<Byte>, size: UIntNative, flags: Int32,
        addr: CPointer<Byte>, len: UInt32): IntNative
    func close(fd: Int32): Int32
}

func emptyPacket(rx: UdpSocket) {
    let address = rx.localAddress.getAddressBytes()
    let dst = [77u8]
    unsafe {
        let fd = socket(2, 2, 0) // AF_INET, SOCK_DGRAM
        check(fd >= 0, "UDP sender")
        try {
            let size = UInt32(address.size)
            let addr = acquireArrayRawData(address)
            let n = sendto(fd, CPointer<Byte>(), 0, 0, addr.pointer, size)
            releaseArrayRawData(addr)
            check(n == 0, "Empty send")
        } finally {
            close(fd)
        }
    }
    rx.receiveTimeout = Duration.second
    let (peer, n) = rx.receiveFrom(dst)
    check(n == 0 && dst[0] == 77 && peer.family == AddressFamily.INET, "Zero-length packet")
}

func check(ok: Bool, message: String) {
    if (!ok) { throw IllegalStateException(message) }
}

func expectTimeout(op: () -> Unit) {
    try {
        op()
        throw IllegalStateException("Expected timeout")
    } catch (_: SocketTimeoutException) {}
}

func packets(tx: DatagramSocket, rx: DatagramSocket) {
    let dst = Array<Byte>(6, repeat: 77)
    let window = dst[1..4]
    let dest = rx.localAddress
    for (timeout in [Duration.Zero, 10 * Duration.millisecond]) {
        rx.receiveTimeout = timeout
        expectTimeout { => rx.receiveFrom(window) }
    }
    try {
        tx.sendTo(dest, [])
        throw Exception("Empty sendTo")
    } catch (e: SocketException) {
        check(e.message.contains("empty payload"), "Wrong empty send error")
    }
    try {
        rx.receiveFrom([])
        throw Exception("Empty receive")
    } catch (_: IllegalArgumentException) {}
    rx.receiveTimeout = Duration.Zero
    let src: Array<Byte> = [0u8, 1, 2, 3, 4, 5, 6]
    tx.sendTo(dest, src[1..6])
    let (peer, n) = rx.receiveFrom(window)
    // Linux flags=0 returns the prefix length and discards the tail.
    check(n == 3 && dst == [77u8, 1, 2, 3, 77, 77], "Truncation or slice overrun")
    check(peer == tx.localAddress, "Wrong source address")
    rx.receiveTimeout = 3 * Duration.second
    let ready = spawn { rx.receiveFrom(window) }
    sleep(10 * Duration.millisecond)
    tx.sendTo(dest, [8u8])
    let (sender, count) = ready.get()
    check(sender == tx.localAddress && count == 1 && window[0] == 8, "Retry after wait")
    let blocked = spawn {
        try {
            rx.receiveFrom(window)
            throw Exception("Unexpected packet after close")
        } catch (_: SocketException) {}
    }
    sleep(10 * Duration.millisecond)
    rx.close()
    blocked.get()
}

func unixStream() {
    try (server = UnixServerSocket(bindAt: "stream.sock")) {
        server.bind()
        try (tx = UnixSocket(server.localAddress)) {
            tx.connect()
            try (rx = server.accept()) {
                let buf = Array<Byte>(4, repeat: 0)
                rx.readTimeout = Duration.Zero
                expectTimeout { => rx.read(buf) }
                tx.writeTimeout = Duration.Zero
                tx.write([])
                tx.write([1u8, 2, 3])
                check(rx.read(buf[1..]) == 3 && buf == [0u8, 1, 2, 3], "Unix stream slice")
                tx.writeTimeout = Duration.Max
                rx.readTimeout = Duration.Max
                let limit = Duration.nanosecond * Int64.Max
                check(tx.writeTimeout == limit && rx.readTimeout == limit, "Clamped stream timeouts")
                let pending = spawn { rx.read(buf) }
                sleep(10 * Duration.millisecond)
                tx.write([42u8])
                check(pending.get() == 1 && buf[0] == 42, "Stream retry with maximum timeout")
                tx.sendBufferSize = 4096
                tx.writeTimeout = 5 * Duration.second
                rx.readTimeout = 5 * Duration.second
                let src = Array<Byte>(512 * 1024, { i => UInt8(i % 251) })
                let dst = Array<Byte>(src.size, repeat: 0)
                let writer = spawn { tx.write(src) }
                var off = 0
                while (off < dst.size) {
                    let n = rx.read(dst[off..])
                    check(n > 0 && n <= 65536, "Unix stream read size")
                    off += n
                }
                writer.get()
                check(dst == src, "Partial stream write")
                tx.writeTimeout = 20 * Duration.millisecond
                expectTimeout { => tx.write(src) }
                tx.close()
                while (rx.read(dst) != 0) {}
                check(rx.read(buf) == 0, "Unix stream EOF")
            }
        }
    }
}

func unixBackpressure() {
    try (tx = UnixDatagramSocket(bindAt: "x"), rx = UnixDatagramSocket(bindAt: "y"),
        other = UnixDatagramSocket(bindAt: "longer-source.sock")) {
        tx.bind()
        rx.bind()
        other.bind()
        tx.sendBufferSize = 4096
        tx.sendTimeout = 20 * Duration.millisecond
        rx.receiveTimeout = Duration.second
        let data = Array<Byte>(2048, repeat: 42)
        let dst = Array<Byte>(data.size, repeat: 0)
        let dest = rx.localAddress
        var queued = 0
        try {
            while (queued < 128) {
                tx.sendTo(dest, data)
                queued++
            }
            throw Exception("Expected a full datagram queue")
        } catch (_: SocketTimeoutException) {}
        check(queued > 0, "Empty queue")
        let blocked = spawn {
            try {
                tx.sendTimeout = 5 * Duration.second
                tx.sendTo(dest, data)
                throw Exception("Unexpected write after close")
            } catch (_: SocketException) {}
        }
        sleep(10 * Duration.millisecond)
        tx.close()
        blocked.get()
        for (_ in 0..queued) {
            let (_, count) = rx.receiveFrom(dst)
            check(count == data.size && dst == data, "Packet after send timeout")
        }
        other.connect(dest)
        other.send([1u8])
        let (peer, count) = rx.receiveFrom(dst)
        check(peer == other.localAddress && count == 1, "Longer source address after short one")
    }
}

func rawDatagram() {
    let address = IPSocketAddress(IPv4Address.localhost, 0)
    let rx = RawSocket(SocketDomain.IPV4, SocketType.DATAGRAM, ProtocolType.UDP)
    let dst = Array<Byte>(2, repeat: 0)
    try {
        rx.bind(RawAddress(address.getAddressBytes()))
        rx.readTimeout = 20 * Duration.millisecond
        expectTimeout { => rx.receiveFrom(dst, 0) }
        let tx = RawSocket(SocketDomain.IPV4, SocketType.DATAGRAM, ProtocolType.UDP)
        try {
            tx.sendTo(rx.localAddress, [1u8, 2, 3, 4], 0)
            rx.readTimeout = Duration.second
            let (_, count) = rx.receiveFrom(dst, 32) // MSG_TRUNC
            check(count == 4 && dst == [1u8, 2], "Raw socket truncation")
        } finally { tx.close() }
    } finally { rx.close() }
}

main() {
    rawDatagram()
    unixStream()
    unixBackpressure()
    for (ip in [IPAddress.parse("127.0.0.1"), IPAddress.parse("::1")]) {
        let addr = IPSocketAddress(ip, 0)
        try (tx = UdpSocket(bindAt: addr), rx = UdpSocket(bindAt: addr)) {
            tx.bind()
            rx.bind()
            if (ip.isIPv4()) { emptyPacket(rx) }
            packets(tx, rx)
        }
    }
    try (tx = UnixDatagramSocket(bindAt: "tx.sock"), rx = UnixDatagramSocket(bindAt: "rx.sock")) {
        tx.bind()
        rx.bind()
        packets(tx, rx)
    }
}
