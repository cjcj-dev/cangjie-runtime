// Run in a private directory for the UNIX-domain socket paths.
import std.net.*

func checkPacket(send: (Array<Byte>) -> Unit, receiver: DatagramSocket, limit: Int64): Bool {
    let packet = Array<Byte>(limit, { i => UInt8(i % 251) })
    let received = Array<Byte>(limit, repeat: 0)
    send(packet)
    let (_, size) = receiver.receiveFrom(received)
    if (size != limit || packet != received) { return false }
    try {
        send(Array<Byte>(limit + 1, repeat: 0))
    } catch (e: SocketException) {
        return e.message.contains("${limit} bytes in a single send")
    }
    return false
}

func checkUdp(address: IPAddress, limit: Int64): Bool {
    let local = IPSocketAddress(address, 0)
    var valid = false
    try (receiver = UdpSocket(bindAt: local), sender = UdpSocket(bindAt: local)) {
        receiver.bind()
        sender.bind()
        receiver.receiveTimeout = Duration.second * 5
        if (!checkPacket({ p => sender.sendTo(receiver.localAddress, p) }, receiver, limit)) { return false }
        sender.connect(receiver.localAddress)
        valid = checkPacket({ p => sender.send(p) }, receiver, limit)
    }
    return valid
}

main(): Int64 {
    if (!checkUdp(IPv4Address.localhost, 65507)) { return 1 }
    if (!checkUdp(IPv6Address.localhost, 65527)) { return 2 }
    try (receiver = UnixDatagramSocket(bindAt: "receiver.sock"), sender = UnixDatagramSocket(bindAt: "sender.sock")) {
        receiver.bind()
        sender.bind()
        receiver.receiveTimeout = Duration.second * 5
        if (!checkPacket({ p => sender.sendTo(receiver.localAddress, p) }, receiver, 65536)) { return 3 }
        sender.connect(receiver.localAddress)
        if (!checkPacket({ p => sender.send(p) }, receiver, 65536)) { return 4 }
    }
    return 0
}
