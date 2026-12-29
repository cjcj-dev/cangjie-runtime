// Paired benchmark driver for std.convert, std.math.numeric.BigInt, and std.net optimizations.
import std.convert.*
import std.math.numeric.*
import std.net.*
import std.sync.*
import std.time.*
import std.runtime.*
import std.collection.*

class SplitMix64 {
    var state: UInt64
    init(seed: UInt64) { state = seed }
    @OverflowWrapping
    func next(): UInt64 {
        state = state + 0x9E37_79B9_7F4A_7C15u64
        var z = state
        z = (z ^ (z >> 30)) * 0xBF58_476D_1CE4_E5B9u64
        z = (z ^ (z >> 27)) * 0x94D0_49BB_1331_11EBu64
        return z ^ (z >> 31)
    }
}

func makeBig(rng: SplitMix64, limbs: Int64, odd: Bool): BigInt {
    let bytes = Array<Byte>(limbs * 4, repeat: 0u8)
    var i = 0
    while (i < bytes.size) {
        let w = rng.next()
        var k = 0
        while (k < 8 && i < bytes.size) {
            bytes[i] = UInt8((w >> UInt64(k * 8)) & 0xFFu64)
            i += 1
            k += 1
        }
    }
    bytes[0] = bytes[0] | 0x80u8
    if (odd) {
        bytes[bytes.size - 1] = bytes[bytes.size - 1] | 1u8
    }
    return BigInt(true, bytes)
}

@OverflowWrapping
func strCheck(s: String): Int64 {
    let raw = unsafe { s.rawData() }
    var h: Int64 = raw.size
    if (raw.size > 0) {
        h = (h * 31) + Int64(raw[0])
        h = (h * 31) + Int64(raw[raw.size - 1])
    }
    return h
}

func runBench(name: String, iters: Int64, warmIters: Int64, body: (Int64) -> Int64): Unit {
    let _ = body(warmIters)
    gc(heavy: true)
    let t0 = MonoTime.now()
    let cs = body(iters)
    let ns = (MonoTime.now() - t0).toNanoseconds()
    println("${name} ${iters} ${ns} ${cs}")
}

func benchConvert(): Unit {
    let ints: Array<Int64> = [0, 42, -123456, 9876543210, -9223372036854775807, 255, 65535, 1000000007]
    let uints: Array<UInt64> = [0u64, 0xDEAD_BEEFu64, 0x1234_5678_9ABC_DEF0u64, 42u64, 0xFFFF_FFFFu64, 1u64, 999999u64, 0xCAFE_BABEu64]
    let u32s: Array<UInt32> = [0u32, 42u32, 0xA5A5u32, 0xFFFFu32, 12345u32, 65535u32, 7u32, 32768u32]
    let floats: Array<Float64> = [0.0, 3.141592653589793, -12345.6789, 0.0001234567, 9876543.21098, -0.5, 42.125, 1.23456789e12]

    runBench("int64_fmt_dec", 200000, 20000) { n =>
        var acc: Int64 = 0
        for (i in 0..n) {
            let v = ints[i & 7]
            acc += strCheck(v.format("012"))
        }
        acc
    }

    runBench("int64_fmt_hex", 200000, 20000) { n =>
        var acc: Int64 = 0
        for (i in 0..n) {
            let v = uints[i & 7]
            acc += strCheck(v.format("#10X"))
        }
        acc
    }

    runBench("uint32_fmt_bin", 200000, 20000) { n =>
        var acc: Int64 = 0
        for (i in 0..n) {
            let v = u32s[i & 7]
            acc += strCheck(v.format("016b"))
        }
        acc
    }

    runBench("f64_fmt_f2", 200000, 20000) { n =>
        var acc: Int64 = 0
        for (i in 0..n) {
            let v = floats[i & 7]
            acc += strCheck(v.format(".2"))
        }
        acc
    }

    runBench("f64_fmt_f6_pad", 200000, 20000) { n =>
        var acc: Int64 = 0
        for (i in 0..n) {
            let v = floats[i & 7]
            acc += strCheck(v.format("014.6"))
        }
        acc
    }

    runBench("f64_fmt_f8", 200000, 20000) { n =>
        var acc: Int64 = 0
        for (i in 0..n) {
            let v = floats[i & 7]
            acc += strCheck(v.format(".8"))
        }
        acc
    }

    runBench("f64_fmt_e6", 200000, 20000) { n =>
        var acc: Int64 = 0
        for (i in 0..n) {
            let v = floats[i & 7]
            acc += strCheck(v.format(".6e"))
        }
        acc
    }

    runBench("f64_fmt_g6", 200000, 20000) { n =>
        var acc: Int64 = 0
        for (i in 0..n) {
            let v = floats[i & 7]
            acc += strCheck(v.format(".6g"))
        }
        acc
    }
}

func benchBigInt(): Unit {
    let rng = SplitMix64(0xB2B2_1234_5678_9ABCu64)
    let a16 = makeBig(rng, 16, false)
    let b16 = makeBig(rng, 16, false)
    let a64 = makeBig(rng, 64, false)
    let b64 = makeBig(rng, 64, false)
    let a128 = makeBig(rng, 128, false)
    let b128 = makeBig(rng, 128, false)
    let a256 = makeBig(rng, 256, false)
    let b256 = makeBig(rng, 256, false)

    let base1024 = makeBig(rng, 32, false)
    let exp1024 = makeBig(rng, 32, true)
    let mod1024 = makeBig(rng, 32, true)

    let base2048 = makeBig(rng, 64, false)
    let exp2048 = makeBig(rng, 16, true) // 512-bit exponent for fast repeatable bench
    let mod2048 = makeBig(rng, 64, true)

    runBench("bigint_mul_512b", 50000, 5000) { n =>
        var acc: Int64 = 0
        for (_ in 0..n) {
            let p = a16 * b16
            acc += p.bitLen
        }
        acc
    }

    runBench("bigint_mul_2048b", 10000, 1000) { n =>
        var acc: Int64 = 0
        for (_ in 0..n) {
            let p = a64 * b64
            acc += p.bitLen
        }
        acc
    }

    runBench("bigint_mul_4096b", 4000, 400) { n =>
        var acc: Int64 = 0
        for (_ in 0..n) {
            let p = a128 * b128
            acc += p.bitLen
        }
        acc
    }

    runBench("bigint_mul_8192b", 1000, 100) { n =>
        var acc: Int64 = 0
        for (_ in 0..n) {
            let p = a256 * b256
            acc += p.bitLen
        }
        acc
    }

    runBench("bigint_modpow_1024b", 20, 2) { n =>
        var acc: Int64 = 0
        for (_ in 0..n) {
            let r = base1024.modPow(exp1024, m: mod1024)
            acc += r.bitLen
        }
        acc
    }

    runBench("bigint_modpow_2048b", 10, 1) { n =>
        var acc: Int64 = 0
        for (_ in 0..n) {
            let r = base2048.modPow(exp2048, m: mod2048)
            acc += r.bitLen
        }
        acc
    }
}

func benchNet(): Unit {
    try (server = TcpServerSocket(bindAt: IPSocketAddress(IPv4Address.localhost, 0))) {
        server.bind()
        try (client = TcpSocket(server.localAddress)) {
            client.connect()
            try (peer = server.accept()) {
                // Warm remoteAddress cache once
                let _ = client.remoteAddress

                runBench("net_remote_addr_1t", 1000000, 50000) { n =>
                    var acc: Int64 = 0
                    for (_ in 0..n) {
                        acc += client.remoteAddress.size
                    }
                    acc
                }

                // 8-thread contended remoteAddress benchmark
                let workers: Int64 = 8
                let perWorker: Int64 = 200000
                let totalOps = workers * perWorker
                // Warm
                for (_ in 0..10000) { let _ = client.remoteAddress }
                let ready = AtomicInt64(0)
                let go = AtomicBool(false)
                let futs = ArrayList<Future<Int64>>()
                for (_ in 0..workers) {
                    futs.add(spawn {
                        ready.fetchAdd(1)
                        while (!go.load()) {}
                        var s: Int64 = 0
                        for (_ in 0..perWorker) {
                            s += client.remoteAddress.size
                        }
                        s
                    })
                }
                while (ready.load() < workers) {}
                let t0 = MonoTime.now()
                go.store(true)
                var cs: Int64 = 0
                for (f in futs) { cs += f.get() }
                let ns = (MonoTime.now() - t0).toNanoseconds()
                println("net_remote_addr_8t ${totalOps} ${ns} ${cs}")

                // TCP loopback write/read hot path
                let bytes = Array<Byte>(64, repeat: 42u8)
                let buf = Array<Byte>(64, repeat: 0u8)
                runBench("net_tcp_rw_loop", 40000, 4000) { n =>
                    var acc: Int64 = 0
                    for (_ in 0..n) {
                        client.write(bytes)
                        var off = 0
                        while (off < buf.size) {
                            let r = peer.read(buf[off..])
                            if (r == 0) { throw Exception("EOF") }
                            off += r
                        }
                        acc += Int64(buf[63])
                    }
                    acc
                }
            }
        }
    }
}

main(args: Array<String>): Unit {
    let group = if (args.size > 0) { args[0] } else { "all" }
    if (group == "all" || group == "convert") { benchConvert() }
    if (group == "all" || group == "bigint") { benchBigInt() }
    if (group == "all" || group == "net") { benchNet() }
}
