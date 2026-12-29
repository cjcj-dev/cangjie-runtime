// Compile once with cjc -O2 --dy-std. Run with each library set on LD_LIBRARY_PATH.
import std.time.*
import std.net.*
import std.unicode.*

func measure(name: String, count: Int64, body: (Int64) -> Int64) {
    let warm = body(count / 10)
    let begin = MonoTime.now()
    let check = body(count)
    let ns = (MonoTime.now() - begin).toNanoseconds()
    println("${name} ${ns} ${count} ${check + warm}")
}

func tcpBench() {
    try (server = TcpServerSocket(bindAt: IPSocketAddress(IPv4Address.localhost, 0))) {
        server.bind()
        try (client = TcpSocket(server.localAddress)) {
            client.connect()
            try (peer = server.accept()) {
                let bytes = Array<Byte>(64, repeat: 42)
                let buf = Array<Byte>(64, repeat: 0)
                measure("tcp", 60000) { n =>
                    var sum = 0
                    for (_ in 0..n) {
                        client.write(bytes)
                        var off = peer.read(buf)
                        while (off < buf.size) {
                            let read = peer.read(buf[off..])
                            if (read == 0) { throw Exception("EOF") }
                            off += read
                        }
                        sum += Int64(buf[63])
                    }
                    sum
                }
            }
        }
    }
}

main(args: Array<String>) {
    if (args.size > 0) {
        tcpBench()
        return
    }
    let line = "Content-Type: text/plain; charset=UTF-8\r\n"
    let ascii = (line * 6).toArray()
    let mixed = ((line + "é中文😀") * 5).toArray()
    for ((name, data) in [("ascii", ascii), ("mixed", mixed)]) {
        measure(name, 250000) { n =>
            var sum = 0
            for (_ in 0..n) { sum += String.fromUtf8(data).size }
            sum
        }
    }
    measure("append", 2400000) { n =>
        var sum = 0
        for (_ in 0..n / 100) {
            let sb = StringBuilder(4200)
            for (_ in 0..100) { sb.append(line) }
            sum += sb.size
        }
        sum
    }
    measure("int64", 2000000) { n =>
        var sum = 0
        for (i in 0..n / 100) {
            let sb = StringBuilder(2048)
            for (j in 0..100) { sb.append((i - 10000) * 12345678901 + j) }
            sum += sb.size
        }
        sum
    }
    measure("uint64", 2000000) { n =>
        var sum = 0
        for (i in 0..n / 100) {
            let sb = StringBuilder(2048)
            for (j in 0..100) { sb.append(UInt64(i) * 9876543210987u64 + UInt64(j)) }
            sum += sb.size
        }
        sum
    }
    measure("int32", 2000000) { n =>
        var sum = 0
        for (i in 0..n / 100) {
            let sb = StringBuilder(2048)
            for (j in 0..100) { sb.append(Int32((i - 10000) * 100001 + j)) }
            sum += sb.size
        }
        sum
    }
    measure("uint32", 2000000) { n =>
        var sum = 0
        for (i in 0..n / 100) {
            let sb = StringBuilder(2048)
            for (j in 0..100) { sb.append(UInt32(i * 100001 + j)) }
            sum += sb.size
        }
        sum
    }
    let lower = line.toAsciiLower()
    let multilingual = "你好世界 déjà vu, grüße, κόσμος!"
    measure("unchangedUtf8", 200000) { n =>
        var sum = 0
        for (_ in 0..n) { sum += multilingual.toLower().size }
        sum
    }
    let clean = line.trimAscii()
    measure("trimClean", 1500000) { n =>
        var sum = 0
        for (_ in 0..n) { sum += clean.trimAscii().size }
        sum
    }
    let words = "alpha,beta,gamma,delta,epsilon,zeta,eta,theta"
    measure("asciiLower", 750000) { n =>
        var sum = 0
        for (_ in 0..n) { sum += (line.toAsciiLower().size) }
        sum
    }
    measure("asciiUpper", 750000) { n =>
        var sum = 0
        for (_ in 0..n) { sum += (line.toAsciiUpper().size) }
        sum
    }
    measure("same", 1500000) { n =>
        var sum = 0
        for (_ in 0..n) { sum += (lower.toAsciiLower().size) }
        sum
    }
    measure("lower", 750000) { n =>
        var sum = 0
        for (_ in 0..n) { sum += (line.toLower().size) }
        sum
    }
    measure("upper", 750000) { n =>
        var sum = 0
        for (_ in 0..n) { sum += (line.toUpper().size) }
        sum
    }
    measure("sameLower", 1500000) { n =>
        var sum = 0
        for (_ in 0..n) { sum += (lower.toLower().size) }
        sum
    }
    measure("trim", 1500000) { n =>
        var sum = 0
        for (_ in 0..n) { sum += (line.trimAscii().size) }
        sum
    }
    measure("unicodeTrim", 1500000) { n =>
        var sum = 0
        for (_ in 0..n) { sum += (line.trim().size) }
        sum
    }
    measure("isAscii", 1500000) { n =>
        var sum = 0
        for (_ in 0..n) { sum += (if (line.isAscii()) { 1 } else { 0 }) }
        sum
    }
    measure("split", 150000) { n =>
        var sum = 0
        for (_ in 0..n) { sum += (words.split(",").size) }
        sum
    }
    measure("replace", 400000) { n =>
        var sum = 0
        for (_ in 0..n) { sum += (words.replace(",", "/").size) }
        sum
    }
    measure("index", 1800000) { n =>
        var sum = 0
        for (_ in 0..n) { sum += (line.indexOf(b'8') ?? -1) }
        sum
    }
    measure("contains", 1800000) { n =>
        var sum = 0
        for (_ in 0..n) { sum += (if (line.contains("!")) { 1 } else { 0 }) }
        sum
    }
    for ((name, ip) in [("v4", "192.168.123.254"), ("v6", "2001:db8:1234:5678::abcd:1")]) {
        let addr = IPAddress.parse(ip)
        measure(name + "parse", 200000) { n =>
            var sum = 0
            for (_ in 0..n) { sum += IPAddress.parse(ip).size }
            sum
        }
        measure(name + "format", 100000) { n =>
            var sum = 0
            for (_ in 0..n) { sum += addr.toString().size }
            sum
        }
    }
}
