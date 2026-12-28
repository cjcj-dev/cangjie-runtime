// Linux, static stdlib:
// cc -c tcp_read_wait.c -o probe.o
// cjc -O2 tcp_read_wait.cj probe.o --link-option --wrap=recv --link-option --wrap=CJ_MRT_SockWaitRecvTimeout -o test
// For Linux x86-64 direct rt_net, compile probe.o with -DDIRECT_RT_NET and use
// --link-option --wrap=_CN6rt_net19netSockRecvNonBlockHlmji
// --link-option --wrap=_CN6rt_net22netSockWaitRecvTimeoutHlm --cfg direct_rt_net=on
import std.net.*

foreign func recvCallsBeforeWait(): Int32

@When[direct_rt_net == "on"]
const expectedCalls: Int32 = 1
@When[direct_rt_net != "on"]
const expectedCalls: Int32 = 2

private func checkPartialWrite(client: TcpSocket, peer: TcpSocket) {
    client.sendBufferSize = 4096
    client.writeTimeout = 5 * Duration.second
    peer.readTimeout = 5 * Duration.second
    let payload = Array<Byte>(1024 * 1024, { i => UInt8(i % 251) })
    let received = Array<Byte>(payload.size, repeat: 0)
    let writer = spawn { client.write(payload) }
    var offset = 0
    while (offset < received.size) {
        let count = peer.read(received[offset..])
        if (count == 0) {
            throw IllegalStateException("Unexpected EOF at ${offset}")
        }
        offset += count
    }
    writer.get()
    if (payload != received) {
        throw IllegalStateException("Corrupt payload after partial write")
    }
}

main() {
    try (server = TcpServerSocket(bindAt: IPSocketAddress(IPv4Address.localhost, 0))) {
        server.bind()
        try (client = TcpSocket(server.localAddress)) {
            client.connect()
            try (peer = server.accept()) {
                let buf = Array<Byte>(1, repeat: 0)
                peer.readTimeout = 20 * Duration.millisecond
                try {
                    peer.read(buf)
                    throw IllegalStateException("Expected a read timeout")
                } catch (_: SocketTimeoutException) {}
                let calls = unsafe { recvCallsBeforeWait() }
                if (calls != expectedCalls) {
                    throw IllegalStateException("Expected ${expectedCalls} receive calls before wait, got ${calls}")
                }
                client.write([42u8])
                if (peer.read(buf) != 1 || buf[0] != 42) {
                    throw IllegalStateException("Read after timeout failed")
                }
                checkPartialWrite(client, peer)
                client.close()
                if (peer.read(buf) != 0) {
                    throw IllegalStateException("Expected EOF after peer close")
                }
            }
        }
    }
}
