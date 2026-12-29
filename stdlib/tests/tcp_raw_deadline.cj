// Linux x86-64, static stdlib and direct rt_net:
// cc -c tcp_raw_deadline.c -o probe.o
// cjc -O2 tcp_raw_deadline.cj probe.o --link-option --wrap=CJ_TIME_MonotonicNow \
//   --link-option --wrap=_CN6rt_net19netSockSendNonBlockHlmji \
//   --link-option --wrap=_CN6rt_net18netSockRecvTimeoutHlmjim -o test
import std.net.*

foreign {
    func resetProbe(shortWrites: Int32): Unit
    func clockCalls(): Int32
    func recvCalls(): Int32
    func sendCalls(): Int32
}

private func check(ok: Bool, message: String) {
    if (!ok) { throw IllegalStateException(message) }
}

private unsafe func exercise(client: TcpSocket, peer: TcpSocket, ptr: CPointer<Byte>) {
    ptr.write(42)
    let limits: Array<?Duration> = [None, Duration.Max, 50 * Duration.millisecond, Int64.Max * Duration.nanosecond]
    for (limit in limits) {
        client.writeTimeout = limit
        peer.readTimeout = limit
        resetProbe(0)
        client.writeRaw(CPointer<Byte>(), 0)
        check(sendCalls() == 0 && clockCalls() == 0, "Empty write")
        client.writeRaw(ptr, 1)
        ptr.write(0)
        check(peer.readRaw(ptr, 1) == 1 && ptr.read() == 42, "Ready receive")
        check(clockCalls() == 0, "Ready I/O computed a std.time deadline")
        check(sendCalls() == 1 && recvCalls() == 1, "Expected one send and one native receive")
    }

    client.writeTimeout = Duration.millisecond
    resetProbe(1)
    try {
        client.writeRaw(ptr, 8)
        throw IllegalStateException("Repeated partial sends exceeded the deadline")
    } catch (_: SocketTimeoutException) {
        check(sendCalls() == 2 && clockCalls() > 0, "Start at first retry and never renew")
    } finally {
        resetProbe(0)
    }

    peer.readTimeout = Duration.Zero
    try {
        peer.readRaw(ptr, 1)
        throw IllegalStateException("Expected immediate timeout")
    } catch (_: SocketTimeoutException) {}
    check(recvCalls() == 1, "Split a native receive across multiple calls")
    peer.readTimeout = None
    client.close()
    check(peer.readRaw(ptr, 1) == 0, "Native EOF")
}

main() {
    try (server = TcpServerSocket(bindAt: IPSocketAddress(IPv4Address.localhost, 0))) {
        server.bind()
        try (client = TcpSocket(server.localAddress)) {
            client.connect()
            try (peer = server.accept()) {
                let ptr = LibC.malloc<Byte>(count: 8)
                check(ptr.isNotNull(), "Native allocation")
                try {
                    unsafe { exercise(client, peer, ptr) }
                } finally {
                    unsafe { LibC.free(ptr) }
                }
            }
        }
    }
    println("PASS raw TCP clocks, deadline, fused receive and EOF")
}
