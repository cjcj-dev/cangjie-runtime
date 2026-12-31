// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

package std.net.wave26

import std.net.*

private func check(ok: Bool, message: String) {
    if (!ok) { throw Exception(message) }
}

private func checkUnixAddresses() {
    let path = [0x80u8]
    let first = UnixSocketAddress(path)
    let same = UnixSocketAddress([0x80u8, 0])
    let other = UnixSocketAddress([0x81u8])
    check(first != other, "distinct non-UTF-8 paths")
    path[0] = 0x81
    check(first == same && first.hashCode() == same.hashCode(), "path bytes must be stable")
    check(first.getAddressBytes() == same.getAddressBytes(), "path bytes changed")
    check(UnixSocketAddress("é") == UnixSocketAddress("é".toArray()), "UTF-8 path")
    check(UnixSocketAddress([0u8, 1, 0, 2]) != UnixSocketAddress([0u8, 1, 0, 3]), "abstract names")
}

private func checkScope() {
    let plain = IPSocketAddress("fe80::1", 1234)
    let ip = IPv6Address(0xfe80u16, 0, 0, 0, 0, 0, 0, 1, scopeId: 0u32)
    check(ip.scopeId == Some(0u32) && ip.toString() == "fe80::1%0", "zero scope in text")
    let zero = IPSocketAddress(ip, 1234)
    check(IPSocketAddress.parse("[fe80::1%0]:1234") == zero, "explicit zero scope")
    check(plain.getAddressBytes() == zero.getAddressBytes(), "native default scope")
    let scoped = IPSocketAddress("fe80::1%7", 1234)
    for ((address, expected) in [(plain, plain), (zero, plain), (scoped, scoped)]) {
        let native = SockAddr(address)
        try {
            let decoded = unsafe { native.toSocketAddress() }
            check(decoded == expected, "native scope for ${address}: ${decoded}")
        } finally {
            unsafe { native.free() }
        }
    }
}

private func checkDisconnect() {
    let udp = UdpSocket(bindAt: IPSocketAddress(IPv4Address.localhost, 0))
    try {
        udp.disconnect()
        udp.disconnect()
        udp.bind()
        udp.disconnect()
        udp.connect(udp.localAddress)
        udp.disconnect()
        udp.disconnect()
        check(udp.remoteAddress.isNone(), "UDP peer retained")
    } finally {
        udp.close()
    }
    try {
        udp.disconnect()
        throw Exception("closed UDP socket accepted disconnect")
    } catch (_: SocketException) {}
}

@When[os != "Windows"]
private func checkUnixDisconnect() {
    try (socket = UnixDatagramSocket(bindAt: "unbound.sock")) {
        socket.disconnect()
        throw Exception("unbound Unix socket accepted disconnect")
    } catch (_: SocketException) {}
}

@When[os == "Windows"]
private func checkUnixDisconnect() {}

main() {
    checkUnixAddresses()
    checkScope()
    checkDisconnect()
    checkUnixDisconnect()
}
