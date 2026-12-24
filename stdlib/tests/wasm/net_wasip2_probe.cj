/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

import std.net.*

foreign {
    func checkArguments(): Unit
    func startWrites(zero: Bool): Unit
    func writeCalls(): Int32
}

func check(ok: Bool, what: String): Unit {
    if (!ok) {
        throw IllegalStateException(what)
    }
}

func scopedPeer(): Unit {
    let local = IPSocketAddress(IPv6Address.localhost, 0)
    try (receiver = UdpSocket(bindAt: local), sender = UdpSocket(bindAt: local)) {
        receiver.bind()
        sender.bind()
        sender.connect(receiver.localAddress)
        let remote = (sender.remoteAddress.getOrThrow() as IPSocketAddress).getOrThrow()
        check(remote.address.toString() == "fe80::1%3", "lost IPv6 scope")
        sender.send([42])
        let data = Array<Byte>(1, repeat: 0)
        receiver.receiveTimeout = Duration.second
        let (_, size) = receiver.receiveFrom(data)
        check(size == 1 && data[0] == 42, "connected send")
        try {
            sender.sendTo(IPSocketAddress("fe80::1%4", remote.port), [43])
            throw IllegalStateException("different scope accepted")
        } catch (_: SocketException) {}
    }
}

func writes(name: String): Unit {
    try (server = TcpServerSocket(bindAt: IPSocketAddress(IPv4Address.localhost, 0))) {
        server.bind()
        try (client = TcpSocket(server.localAddress)) {
            client.connect()
            try (peer = server.accept()) {
                let payload: Array<Byte> = [1, 2, 3, 4]
                unsafe { startWrites(name == "zero") }
                match (name) {
                    case "partial" =>
                        client.write(payload)
                        check(unsafe { writeCalls() } == 4, "expected four short writes")
                        let data = Array<Byte>(4, repeat: 0)
                        var offset = 0
                        while (offset < data.size) {
                            offset += peer.read(data[offset..])
                        }
                        check(data == payload, "short write offsets")
                    case "deadline" =>
                        client.writeTimeout = Duration.millisecond * 2
                        try {
                            client.write(payload)
                            throw IllegalStateException("write exceeded deadline")
                        } catch (_: SocketTimeoutException) {}
                        check(unsafe { writeCalls() } == 2, "expected two attempts before deadline")
                    case "zero" =>
                        client.write([])
                        try {
                            client.write(payload)
                            throw IllegalStateException("zero-progress write succeeded")
                        } catch (_: SocketException) {}
                        check(unsafe { writeCalls() } == 1, "retried zero-progress write")
                    case _ => throw IllegalArgumentException(name)
                }
            }
        }
    }
}

main(args: Array<String>): Int64 {
    let name = args[0]
    try {
        match (name) {
            case "scope" => scopedPeer()
            case "arguments" => unsafe { checkArguments() }
            case _ => writes(name)
        }
        println("PASS ${name}")
        return 0
    } catch (e: Exception) {
        println("FAIL ${name} ${e.message}")
        return 1
    }
}
