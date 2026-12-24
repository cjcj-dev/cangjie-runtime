/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

import std.net.*
import std.time.MonoTime

func check(ok: Bool, what: String): Unit {
    if (!ok) {
        throw IllegalStateException(what)
    }
}

func expectTimeout(operation: () -> Unit): Unit {
    let start = MonoTime.now()
    try {
        operation()
    } catch (_: SocketTimeoutException) {
        check(MonoTime.now() - start >= Duration.millisecond * 10, "early timeout")
        return
    }
    throw IllegalStateException("expected SocketTimeoutException")
}

func tcp(ip: IPAddress): Unit {
    let local = IPSocketAddress(ip, 0)
    try (server = TcpServerSocket(bindAt: local)) {
        server.bind()
        check(server.reuseAddress && server.localAddress.size == local.size, "listen address")
        expectTimeout { => server.accept(timeout: Duration.millisecond * 10) }
        try (client = TcpSocket(server.localAddress, localAddress: local)) {
            client.connect(timeout: Duration.second * 3)
            try (peer = server.accept(timeout: Duration.second * 3)) {
                check(client.noDelay && peer.noDelay, "TCP_NODELAY")
                check(peer.remoteAddress == client.localAddress, "client address")
                check(client.remoteAddress == peer.localAddress, "server address")
                let buffer = Array<Byte>(1, repeat: 0)
                peer.readTimeout = Duration.millisecond * 10
                expectTimeout { => peer.read(buffer) }
                peer.readTimeout = Duration.second * 3
                client.readTimeout = Duration.second * 3
                client.write([0xA5])
                check(peer.read(buffer) == 1 && buffer[0] == 0xA5, "TCP request")
                peer.write([0x5A])
                check(client.read(buffer) == 1 && buffer[0] == 0x5A, "TCP response")
                peer.close()
                check(peer.isClosed() && client.read(buffer) == 0, "TCP close and EOF")
            }
        }
    }
}

func packet(receiver: UdpSocket, sender: UdpSocket, expected: Array<Byte>): Unit {
    let data = Array<Byte>(32, repeat: 0)
    let (src, size) = receiver.receiveFrom(data)
    check(src == sender.localAddress, "UDP source")
    check(size == expected.size && data[0..size] == expected, "UDP packet")
}

func udp(ip: IPAddress): Unit {
    let local = IPSocketAddress(ip, 0)
    try (receiver = UdpSocket(bindAt: local), sender = UdpSocket(bindAt: local)) {
        receiver.bind()
        sender.bind()
        receiver.receiveTimeout = Duration.millisecond * 10
        expectTimeout { => receiver.receiveFrom(Array<Byte>(1, repeat: 0)) }
        receiver.receiveTimeout = Duration.second * 3
        sender.sendTimeout = Duration.second * 3
        sender.sendTo(receiver.localAddress, [0, 255])
        sender.sendTo(receiver.localAddress, [7])
        packet(receiver, sender, [0, 255])
        packet(receiver, sender, [7])
        sender.connect(receiver.localAddress)
        sender.send([8])
        packet(receiver, sender, [8])
        sender.disconnect()
        sender.sendTo(receiver.localAddress, [9])
        packet(receiver, sender, [9])
        receiver.close()
        check(receiver.isClosed(), "UDP close")
    }
}

func dns(): Unit {
    let all = IPAddress.resolve("localhost")
    check(!all.isEmpty(), "localhost")
    for (ip in all) {
        check(ip == IPv4Address.localhost || ip == IPv6Address.localhost, "loopback address")
    }
    let v4 = IPAddress.resolve(AddressFamily.INET, "localhost")
    let v6 = IPAddress.resolve(AddressFamily.INET6, "localhost")
    // A host may synthesize ::1 only for explicit IPv6 queries.
    for (ip in all) {
        let filtered = if (ip.isIPv4()) { v4 } else { v6 }
        check(filtered.contains(ip), "missing address from family lookup")
    }
    for (ip in v4) {
        check(ip.isIPv4(), "IPv4 DNS")
    }
    for (ip in v6) {
        check(ip.isIPv6(), "IPv6 DNS")
    }
}

func truncated(): Unit {
    let local = IPSocketAddress(IPv4Address.localhost, 0)
    try (receiver = UdpSocket(bindAt: local), sender = UdpSocket(bindAt: local)) {
        receiver.bind()
        sender.bind()
        receiver.receiveTimeout = Duration.second * 3
        sender.sendTo(receiver.localAddress, [1, 2, 3])
        sender.sendTo(receiver.localAddress, [4])
        let data = Array<Byte>(1, repeat: 0)
        let (_, size) = receiver.receiveFrom(data)
        check(size == 3 && data[0] == 1, "truncated packet size and prefix")
        packet(receiver, sender, [4])
    }
}

func unsupported(): Unit {
    try {
        RawSocket(SocketDomain.IPV4, SocketType.STREAM, ProtocolType.Unspecified).close()
        throw IllegalStateException("raw socket accepted")
    } catch (e: SocketException) {
        check(e.message.contains("not supported"), e.message)
    }
    try (s = TcpServerSocket(bindAt: IPSocketAddress(IPv4Address.localhost, 0))) {
        try {
            s.reusePort = true
            throw IllegalStateException("unsupported option accepted")
        } catch (e: SocketException) {
            check(!e.message.isEmpty(), "missing option error")
        }
    }
}

func denied(): Unit {
    try (server = TcpServerSocket(bindAt: IPSocketAddress(IPv4Address.localhost, 0))) {
        server.bind()
    } catch (e: SocketException) {
        check(e.message.contains("Permission denied"), e.message)
        return
    }
    throw IllegalStateException("expected network denial")
}

main(args: Array<String>): Int64 {
    for (name in args) {
        try {
            match (name) {
                case "tcp4" => tcp(IPv4Address.localhost)
                case "tcp6" => tcp(IPv6Address.localhost)
                case "udp4" => udp(IPv4Address.localhost)
                case "udp6" => udp(IPv6Address.localhost)
                case "dns" => dns()
                case "truncated" => truncated()
                case "unsupported" => unsupported()
                case "denied" => denied()
                case _ => throw IllegalArgumentException(name)
            }
            println("PASS ${name}")
        } catch (e: Exception) {
            println("FAIL ${name} ${e.message}")
            return 1
        }
    }
    return if (args.isEmpty()) { 1 } else { 0 }
}
