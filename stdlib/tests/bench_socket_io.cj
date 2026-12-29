// Linux. Compile once with -O2 --dy-std and switch libraries via LD_LIBRARY_PATH.
// Use a fresh working directory for each run.
import std.net.*
import std.time.*

func measure(name: String, size: Int64, body: () -> Int64) {
    let n = if (size <= 1024) { 40000 } else { 6000 }
    for (_ in 0..n / 10) { body() }
    var bytes = 0
    let start = MonoTime.now()
    for (_ in 0..n) { bytes += body() }
    let ns = (MonoTime.now() - start).toNanoseconds()
    if (bytes != n * size) { throw Exception("Short transfer") }
    println("${name} ${size} ${bytes} ${ns}")
}

func stream(name: String, sender: StreamingSocket, receiver: StreamingSocket) {
    for (size in [64, 61440]) {
        let data = Array<Byte>(size, repeat: 42)
        let dst = Array<Byte>(size, repeat: 0)
        measure(name, size) {
            sender.write(data)
            var pos = receiver.read(dst)
            while (pos < size) {
                let count = receiver.read(dst[pos..])
                if (count == 0) { throw Exception("EOF") }
                pos += count
            }
            pos
        }
        if (dst != data) { throw Exception("Stream data mismatch") }
    }
}

func packets(name: String, sender: DatagramSocket, receiver: DatagramSocket) {
    let dest = receiver.localAddress
    for (size in [64, 61440]) {
        let data = Array<Byte>(size, repeat: 42)
        let dst = Array<Byte>(size, repeat: 0)
        measure(name, size) {
            sender.sendTo(dest, data)
            let (_, count) = receiver.receiveFrom(dst)
            count
        }
        if (dst != data) { throw Exception("Packet data mismatch") }
    }
}

main() {
    let addr = IPSocketAddress(IPv4Address.localhost, 0)
    try (server = TcpServerSocket(bindAt: addr)) {
        server.bind()
        try (client = TcpSocket(server.localAddress)) {
            client.connect()
            try (peer = server.accept()) { stream("tcp", client, peer) }
        }
    }
    try (server = UnixServerSocket(bindAt: "stream.sock")) {
        server.bind()
        try (client = UnixSocket(server.localAddress)) {
            client.connect()
            try (peer = server.accept()) { stream("unix", client, peer) }
        }
    }
    try (tx = UdpSocket(bindAt: addr), rx = UdpSocket(bindAt: addr)) {
        tx.bind()
        rx.bind()
        packets("udp", tx, rx)
    }
    try (tx = UnixDatagramSocket(bindAt: "tx.sock"), rx = UnixDatagramSocket(bindAt: "rx.sock")) {
        tx.bind()
        rx.bind()
        packets("unix-dgram", tx, rx)
    }
}
