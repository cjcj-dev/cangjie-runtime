// Linux. Run with both the original and the writev-capable rt_net.
import std.net.*

func check(ok: Bool, message: String) {
    if (!ok) { throw IllegalStateException(message) }
}

func readAll(peer: TcpSocket, data: Array<Byte>) {
    var pos = 0
    while (pos < data.size) {
        let n = peer.read(data[pos..])
        check(n > 0, "Unexpected EOF")
        pos += n
    }
}

func testNative(client: TcpSocket, peer: TcpSocket) {
    let size = 8200
    let src = LibC.malloc<Byte>(count: size)
    let dst = LibC.malloc<Byte>(count: size)
    unsafe {
        try {
            check(src.isNotNull() && dst.isNotNull(), "Native allocation")
            let empty = CPointer<Byte>()
            try {
                peer.readRaw(empty, 1)
                throw Exception("Null destination")
            } catch (_: IllegalArgumentException) {}
            try {
                peer.readRaw(dst, 0)
                throw Exception("Empty read")
            } catch (_: IllegalArgumentException) {}
            try {
                client.writev(src, 1, src, -1)
                throw Exception("Negative length")
            } catch (_: IllegalArgumentException) {}
            client.writeRaw(empty, 0)
            peer.readTimeout = 10 * Duration.millisecond
            try {
                peer.readRaw(dst, size)
                throw Exception("Missing timeout")
            } catch (_: SocketTimeoutException) {}
            peer.readTimeout = 5 * Duration.second
            for (i in 0..size) { src.write(i, UInt8(i % 251)) }
            client.writev(src, 8, src + 8, size - 8)
            var pos = 0
            while (pos < size) {
                let n = peer.readRaw(dst + pos, size - pos)
                check(n > 0, "Unexpected raw EOF")
                pos += n
            }
            for (i in 0..size) { check(dst.read(i) == UInt8(i % 251), "Raw vector mismatch") }
            client.writeRaw(src + 4, 2)
            client.writev(empty, 0, src + 6, 2)
            let bytes = Array<Byte>(4, repeat: 0)
            readAll(peer, bytes)
            check(bytes == [4u8, 5, 6, 7], "Raw write mismatch")
        } finally {
            LibC.free(dst)
            LibC.free(src)
        }
    }
}

func testPartial(client: TcpSocket, peer: TcpSocket) {
    client.sendBufferSize = 4096
    let data = Array<Byte>(1024 * 1024 + 2, { i => UInt8(i % 251) })
    let expected = data[1..data.size - 1]
    let dst = Array<Byte>(expected.size, repeat: 0)
    for (split in [8, 512 * 1024]) {
        client.writeTimeout = if (split == 8) { Duration.Max } else { 5 * Duration.second }
        if (split == 8) {
            check(client.writeTimeout == Duration.nanosecond * Int64.Max, "Clamped write timeout")
        }
        let writer = spawn { client.writev(expected[..split], expected[split..]) }
        sleep(10 * Duration.millisecond)
        readAll(peer, dst)
        writer.get()
        check(dst == expected, "Short write across vector boundary")
    }
    // Force the immediate native send to short-write. Exercise both
    // single-region forms with a source starting at a nonzero offset.
    let src = LibC.malloc<Byte>(count: data.size)
    unsafe {
        try {
            check(src.isNotNull(), "Native allocation")
            for (i in 0..data.size) { src.write(i, data[i]) }
            for (raw in [true, false]) {
                client.writeTimeout = if (raw) { Duration.Max } else { 5 * Duration.second }
                let writer = spawn {
                    unsafe {
                        if (raw) {
                            client.writeRaw(src + 1, expected.size)
                        } else {
                            client.writev(CPointer<Byte>(), 0, src + 1, expected.size)
                        }
                    }
                }
                try {
                    sleep(10 * Duration.millisecond)
                    readAll(peer, dst)
                } finally {
                    writer.get()
                }
                check(dst == expected, "Short native write resumed at the wrong offset")
            }
        } finally {
            LibC.free(src)
        }
    }
    client.writev([], [42u8])
    client.writev([43u8], [])
    let pair = Array<Byte>(2, repeat: 0)
    readAll(peer, pair)
    check(pair == [42u8, 43], "Empty vector")
    client.writeTimeout = 20 * Duration.millisecond
    try {
        client.writev(data, data)
        throw Exception("Blocked write did not time out")
    } catch (_: SocketTimeoutException) {}
}

main() {
    try (server = TcpServerSocket(bindAt: IPSocketAddress(IPv4Address.localhost, 0))) {
        server.bind()
        try (client = TcpSocket(server.localAddress)) {
            client.connect()
            try (peer = server.accept()) {
                testNative(client, peer)
                testPartial(client, peer)
                // Closing while a raw read is parked must release its holder
                // session before the native buffer is reclaimed.
                client.readTimeout = Duration.Max
                check(client.readTimeout == Duration.nanosecond * Int64.Max, "Clamped read timeout")
                let reader = spawn {
                    let dst = LibC.malloc<Byte>()
                    try {
                        check(unsafe { client.readRaw(dst, 1) } == 0, "Read during close")
                    } catch (_: SocketException) {
                    } finally {
                        unsafe { LibC.free(dst) }
                    }
                }
                sleep(10 * Duration.millisecond)
                client.close()
                reader.get()
                var b = 0u8
                unsafe {
                    check(client.readRaw(CPointer<Byte>(inout b), 1) == 0, "Closed read")
                    try {
                        client.writeRaw(CPointer<Byte>(inout b), 1)
                        throw Exception("Closed write")
                    } catch (_: SocketException) {}
                }
            }
        }
    }
}
