// Parity, edge-case, and concurrency stress tests for std.convert, std.math.numeric.BigInt, and std.net.
import std.convert.*
import std.math.numeric.*
import std.net.*
import std.sync.*
import std.collection.*

@OverflowWrapping
func u64ToI64(x: UInt64): Int64 {
    return Int64(x)
}

func check(ok: Bool, msg: String): Unit {
    if (!ok) {
        throw IllegalStateException("ASSERT FAILED: " + msg)
    }
}

class SplitMix64 {
    var state: UInt64
    init(seed: UInt64) {
        state = seed
    }
    @OverflowWrapping
    func next(): UInt64 {
        state = state + 0x9E37_79B9_7F4A_7C15u64
        var z = state
        z = (z ^ (z >> 30)) * 0xBF58_476D_1CE4_E5B9u64
        z = (z ^ (z >> 27)) * 0x94D0_49BB_1331_11EBu64
        return z ^ (z >> 31)
    }
}

@OverflowWrapping
func fnvMix(hash: UInt64, s: String): UInt64 {
    var h = hash
    let raw = unsafe { s.rawData() }
    for (b in raw) {
        h ^= UInt64(b)
        h *= 0x1000_0000_01B3u64
    }
    h ^= 0xFFu64
    h *= 0x1000_0000_01B3u64
    return h
}

func makeRandomBigInt(rng: SplitMix64, limbs: Int64, neg: Bool): BigInt {
    if (limbs <= 0) {
        return BigInt(0)
    }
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
    // Ensure top byte non-zero so we actually test the requested limb count
    bytes[0] = bytes[0] | 0x80u8
    let mag = BigInt(true, bytes)
    return if (neg) { -mag } else { mag }
}

func runFormatParity(dumpMode: Bool): (Int64, UInt64) {
    var count: Int64 = 0
    var digest: UInt64 = 0xCBF2_9CE4_8422_2325u64
    let rng = SplitMix64(0x1234_5678_9ABC_DEF0u64)

    let intFmts: Array<String> = [
        "", "-", "+", "#", "0",
        "1", "8", "20", "-10", "+10", "010", "020",
        ".0", ".1", ".8", ".20", "12.6", "-12.6", "+12.6", "012.6", "0.5",
        "x", "X", "0x", "#x", "#X", "08x", "08X", "#10x", "#10X", "-12x", "+12X", "16.8x", "#16.8X",
        "o", "O", "#o", "#O", "012o", "#14O", "-12o", "+12o", "16.10o",
        "b", "B", "#b", "#B", "016b", "#18B", "-20b", "+20B", "064b", "#68B"
    ]

    let i64Vals = ArrayList<Int64>([
        0, 1, -1, 9, -9, 10, -10, 99, -99, 100, -100, 999, -999, 1000, -1000,
        255, -255, 256, -256, 65535, -65535, 65536, -65536,
        Int64(Int32.Min), Int64(Int32.Max), Int64.Min, Int64.Max,
        Int64.Min + 1, Int64.Max - 1,
        1_000_000_000, -1_000_000_000,
        1_000_000_000_000_000_000, -1_000_000_000_000_000_000
    ])
    for (_ in 0..80) {
        i64Vals.add(u64ToI64(rng.next()))
    }
    // Powers of 10 boundaries
    var p10: Int64 = 1
    for (_ in 0..18) {
        p10 *= 10
        i64Vals.add(p10 - 1)
        i64Vals.add(p10)
        i64Vals.add(p10 + 1)
        i64Vals.add(-p10)
    }

    for (v in i64Vals) {
        for (f in intFmts) {
            let s = v.format(f)
            if (dumpMode) { println("I64|${v}|${f}|${s}") }
            digest = fnvMix(digest, s)
            count += 1
        }
    }

    let u64Vals = ArrayList<UInt64>([
        0u64, 1u64, 9u64, 10u64, 99u64, 100u64, 0xFFFFu64, 0xFFFF_FFFFu64,
        0x7FFF_FFFF_FFFF_FFFFu64, 0x8000_0000_0000_0000u64, UInt64.Max, UInt64.Max - 1u64,
        9_999_999_999_999_999_999u64, 10_000_000_000_000_000_000u64
    ])
    for (_ in 0..60) {
        u64Vals.add(rng.next())
    }
    for (v in u64Vals) {
        for (f in intFmts) {
            let s = v.format(f)
            if (dumpMode) { println("U64|${v}|${f}|${s}") }
            digest = fnvMix(digest, s)
            count += 1
        }
    }

    // Int32, UInt32, Int16, UInt16, Int8, UInt8
    for (f in ["", "+8", "-8", "08x", "#10X", "016b", "08o", "10.6"]) {
        for (v in [Int32.Min, Int32(-12345), Int32(0), Int32(42), Int32.Max]) {
            let s = v.format(f)
            if (dumpMode) { println("I32|${v}|${f}|${s}") }
            digest = fnvMix(digest, s)
            count += 1
        }
        for (v in [UInt32(0), UInt32(42), UInt32(0xDEAD_BEEFu32), UInt32.Max]) {
            let s = v.format(f)
            if (dumpMode) { println("U32|${v}|${f}|${s}") }
            digest = fnvMix(digest, s)
            count += 1
        }
        for (v in [Int16.Min, Int16(-1), Int16(0), Int16.Max]) {
            let s = v.format(f)
            digest = fnvMix(digest, s)
            count += 1
        }
        for (v in [UInt16(0), UInt16(255), UInt16.Max]) {
            let s = v.format(f)
            digest = fnvMix(digest, s)
            count += 1
        }
        for (v in [Int8.Min, Int8(-1), Int8(0), Int8.Max]) {
            let s = v.format(f)
            digest = fnvMix(digest, s)
            count += 1
        }
        for (v in [UInt8(0), UInt8(127), UInt8.Max]) {
            let s = v.format(f)
            digest = fnvMix(digest, s)
            count += 1
        }
    }

    // Rune formatting
    for (r in [r'a', r'0', r'é', r'中', r'😀']) {
        for (f in ["", "-", "1", "5", "-5", "10", "-10"]) {
            let s = r.format(f)
            if (dumpMode) { println("RUNE|${r}|${f}|${s}") }
            digest = fnvMix(digest, s)
            count += 1
        }
    }

    // Invalid format string error parity
    let badIntFmts: Array<String> = ["00", "00x", "#010x", "abc", "10.", "100001", "10d", "--5", "+-5", "\n", "\u{001b}", "999999999999999999999999"]
    for (bf in badIntFmts) {
        var msg = ""
        try {
            let _ = 42.format(bf)
        } catch (e: IllegalArgumentException) {
            msg = e.message
        }
        check(!msg.isEmpty(), "expected IllegalArgumentException for Int64.format('${bf}')")
        if (dumpMode) { println("BADI|${bf}|${msg}") }
        digest = fnvMix(digest, msg)
        count += 1

        var umsg = ""
        try {
            let _ = 42u64.format(bf)
        } catch (e: IllegalArgumentException) {
            umsg = e.message
        }
        check(!umsg.isEmpty(), "expected IllegalArgumentException for UInt64.format('${bf}')")
        if (dumpMode) { println("BADU|${bf}|${umsg}") }
        digest = fnvMix(digest, umsg)
        count += 1
    }
    for (bf in ["05", "+5", "100001", "a", "--3"]) {
        var rmsg = ""
        try {
            let _ = r'x'.format(bf)
        } catch (e: IllegalArgumentException) {
            rmsg = e.message
        }
        check(!rmsg.isEmpty(), "expected IllegalArgumentException for Rune.format('${bf}')")
        if (dumpMode) { println("BADR|${bf}|${rmsg}") }
        digest = fnvMix(digest, rmsg)
        count += 1
    }

    // Float64 comprehensive parity
    let f64Vals = ArrayList<Float64>([
        0.0, -0.0, Float64.NaN, -Float64.NaN, Float64.Inf, -Float64.Inf,
        Float64.Max, -Float64.Max, Float64.MinNormal, -Float64.MinNormal,
        Float64.MinDenormal, -Float64.MinDenormal,
        1.0, -1.0, 0.5, -0.5, 1.5, 2.5, 3.5, 4.5, 0.25, 0.75, 0.125, 0.0625,
        0.1, 0.2, 0.3, 0.05, 0.15, 0.35, 1.005, 1.25, 1.35, 1.45, 2.55,
        9.9999999, -9.9999999, 99.9999999, 999.9999999, 999999.9999999,
        0.0001, 0.000099999999, 0.00009999999999999, 0.00001, 1e-4, 1e-5, 9.99999e-5,
        1e-6, 1e-7, 1e-10, 1e-15, 1e-16, 1e-50, 1e-100, 1e-200, 1e-307, 1e-308, 1e-320,
        1e4, 1e5, 1e6, 1e7, 1e10, 1e12, 1e13, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e22,
        1e50, 1e100, 1e200, 1e307, 1e308,
        3.141592653589793, -2.718281828459045, 123456.78901234567,
        Float64.fromBits(0x3FF0_0000_0000_0001u64),
        Float64.fromBits(0x3FEF_FFFF_FFFF_FFFFu64),
        Float64.fromBits(0x433F_FFFF_FFFF_FFFFu64),
        Float64.fromBits(0x4340_0000_0000_0000u64)
    ])
    // Add powers of 10 and neighbors across full exponent range
    var p = 1.0
    for (_ in 0..30) {
        f64Vals.add(p)
        f64Vals.add(Float64.fromBits(p.toBits() - 1u64))
        f64Vals.add(Float64.fromBits(p.toBits() + 1u64))
        p *= 10.0
    }
    var q = 1.0
    for (_ in 0..30) {
        q *= 0.1
        f64Vals.add(q)
        f64Vals.add(Float64.fromBits(q.toBits() - 1u64))
        f64Vals.add(Float64.fromBits(q.toBits() + 1u64))
    }
    // Add 300 pseudo-random finite & special floats across all exponents
    for (_ in 0..300) {
        let bits = rng.next()
        f64Vals.add(Float64.fromBits(bits))
    }

    let floatFmts: Array<String> = [
        "", ".0", ".1", ".2", ".3", ".4", ".5", ".6", ".8", ".10", ".12", ".15", ".16", ".18",
        "+12.2", "-12.2", "012.2", "#12.2", "+16.6", "-16.6", "016.6", "08.0", "+8.0",
        "e", "E", ".0e", ".1e", ".2e", ".4e", ".6e", ".10e", ".15e", ".16e",
        "+15.4e", "-15.4E", "015.4e", "#15.4e",
        "g", "G", ".0g", ".1g", ".2g", ".4g", ".6g", ".10g", ".15g", ".16g",
        "+15.6g", "-15.6G", "015.6g", "#15.6g"
    ]

    for (v in f64Vals) {
        let bits = v.toBits()
        for (f in floatFmts) {
            let s = v.format(f)
            if (dumpMode) { println("F64|${bits}|${f}|${s}") }
            digest = fnvMix(digest, s)
            count += 1
        }
    }

    // Float32 & Float16 spot checks
    for (f in ["", ".2", ".4e", ".4g", "010.3"]) {
        for (v in [Float32(0.0), Float32(-0.0), Float32(3.14159), Float32(-1234.5), Float32.Inf, Float32.NaN]) {
            let s = v.format(f)
            digest = fnvMix(digest, s)
            count += 1
        }
        for (v in [Float16(0.0), Float16(-0.0), Float16(1.5), Float16(-42.25)]) {
            let s = v.format(f)
            digest = fnvMix(digest, s)
            count += 1
        }
    }

    return (count, digest)
}

func runBigIntParity(dumpMode: Bool): (Int64, UInt64) {
    var count: Int64 = 0
    var digest: UInt64 = 0xCBF2_9CE4_8422_2325u64
    let rng = SplitMix64(0xCAFE_BABE_DEAD_BEEFu64)

    // 1. Exhaustive limb-size matrix around and beyond Karatsuba thresholds (36 mul, 44 sqr)
    let sizes: Array<Int64> = [
        0, 1, 2, 3, 4, 8, 16, 31, 32, 35, 36, 48,
        64, 70, 71, 72, 73, 75, 76, 77, 96, 128, 144, 200, 256
    ]
    for (sa in sizes) {
        let a = makeRandomBigInt(rng, sa, false)
        let sq = a * a
        let sq2 = a ** 2u64
        check(sq == sq2, "a*a != a**2 for limbs=${sa}")
        if (sa > 0) {
            let (q, r) = sq.divAndMod(a)
            check(q == a && r == BigInt(0), "sq/a != a for limbs=${sa}")
            check(sqrt(sq) == a, "sqrt(a^2) != a for limbs=${sa}")
            check(sqrt(sq + a) == a, "sqrt(a^2+a) != a for limbs=${sa}")
        }
        digest = fnvMix(digest, sq.toString(radix: 16))
        count += 1

        // Also test all-ones and alternating limbs at each size
        if (sa > 0 && sa <= 128) {
            let allOnes = (BigInt(1) << (sa * 32)) - BigInt(1)
            let p1 = allOnes * allOnes
            let expected = (BigInt(1) << (sa * 64)) - (BigInt(2) << (sa * 32)) + BigInt(1)
            check(p1 == expected, "allOnes^2 mismatch for limbs=${sa}")
            check((allOnes ** 2u64) == expected, "allOnes**2 mismatch for limbs=${sa}")
            digest = fnvMix(digest, p1.toString(radix: 16))
            count += 1
        }
    }

    // 2. Balanced and unbalanced multiplication pairs + sign combinations + algebraic laws
    let pairSizes: Array<(Int64, Int64)> = [
        (1, 1), (2, 2), (3, 5), (16, 16), (34, 34), (35, 35), (36, 36), (37, 37),
        (36, 70), (36, 71), (36, 72), (36, 73), (36, 150), (150, 36),
        (40, 80), (40, 200), (200, 40), (35, 120), (120, 35),
        (48, 48), (64, 64), (71, 71), (72, 72), (73, 73), (72, 143), (72, 144), (72, 145),
        (72, 220), (220, 72), (96, 96), (128, 128), (200, 200), (256, 256), (80, 256), (256, 80)
    ]
    for ((sa, sb) in pairSizes) {
        let a = makeRandomBigInt(rng, sa, false)
        let b = makeRandomBigInt(rng, sb, false)
        let ab = a * b
        let ba = b * a
        check(ab == ba, "commutativity failed for (${sa}, ${sb})")
        let (q1, r1) = ab.divAndMod(b)
        check(q1 == a && r1 == BigInt(0), "(a*b)/b != a for (${sa}, ${sb})")
        let (q2, r2) = ab.divAndMod(a)
        check(q2 == b && r2 == BigInt(0), "(a*b)/a != b for (${sa}, ${sb})")
        // Sign checks
        check((-a) * b == -ab, "(-a)*b failed")
        check(a * (-b) == -ab, "a*(-b) failed")
        check((-a) * (-b) == ab, "(-a)*(-b) failed")
        // Distributivity check on a subset
        if (sa <= 128 && sb <= 128) {
            let c = makeRandomBigInt(rng, sa, false)
            check((a + c) * b == ab + c * b, "distributivity failed for (${sa}, ${sb})")
        }
        let hex = ab.toString(radix: 16)
        if (dumpMode) { println("MUL|${sa}|${sb}|${hex}") }
        digest = fnvMix(digest, hex)
        count += 1
    }

    // 3. Randomized stress across 400 random sizes from 1..100 limbs
    for (iter in 0..400) {
        let sa = Int64(rng.next() % 100u64) + 1
        let sb = Int64(rng.next() % 100u64) + 1
        let negA = (rng.next() & 1u64) != 0u64
        let negB = (rng.next() & 1u64) != 0u64
        let a = makeRandomBigInt(rng, sa, negA)
        let b = makeRandomBigInt(rng, sb, negB)
        let ab = a * b
        let (q, r) = ab.divAndMod(b)
        check(q == a && r == BigInt(0), "rand mul iter=${iter} (${sa},${sb})")
        digest = fnvMix(digest, ab.toString(radix: 16))
        count += 1
    }

    // 4. Comprehensive modPow tests (odd & even moduli, small & large up to 2048-bit, negative bases, zero collapse)
    let modLimbsList: Array<Int64> = [1, 2, 3, 4, 8, 16, 32, 48, 64]
    let expBitsList: Array<Int64> = [0, 1, 2, 3, 4, 5, 15, 16, 31, 32, 33, 64, 128]
    for (ml in modLimbsList) {
        let mOdd = makeRandomBigInt(rng, ml, false) | BigInt(1)
        let mEven = makeRandomBigInt(rng, ml, false) << 1
        let basePos = makeRandomBigInt(rng, ml + 1, false)
        let baseNeg = -basePos
        for (eb in expBitsList) {
            let exp = if (eb == 0) {
                BigInt(0)
            } else if (eb == 1) {
                BigInt(1)
            } else {
                let eLimbs = (eb + 31) / 32
                let rawE = makeRandomBigInt(rng, eLimbs, false)
                rawE >> (eLimbs * 32 - eb)
            }
            let rOdd = basePos.modPow(exp, m: mOdd)
            let rNegOdd = baseNeg.modPow(exp, m: mOdd)
            let rNegMod = basePos.modPow(exp, m: -mOdd)
            check(rOdd == rNegMod, "modPow negative modulus parity ml=${ml} eb=${eb}")
            if ((exp & BigInt(1)) == BigInt(1) && rOdd.sign != 0) {
                check(rNegOdd == -rOdd, "modPow negative base odd exp ml=${ml} eb=${eb}")
            } else {
                check(rNegOdd == rOdd, "modPow negative base even exp ml=${ml} eb=${eb}")
            }
            // Check algebraic consistency: base^(e1+e2) mod m == (base^e1 * base^e2) mod m
            if (eb >= 2) {
                let half = exp >> 1
                let rest = exp - half
                let lhs = rOdd
                let rhs = (basePos.modPow(half, m: mOdd) * basePos.modPow(rest, m: mOdd)) % mOdd
                check(lhs == rhs, "modPow split identity failed ml=${ml} eb=${eb}")
            }
            let hex = rOdd.toString(radix: 16)
            if (dumpMode) { println("MPOW|${ml}|${eb}|${hex}") }
            digest = fnvMix(digest, hex)
            count += 1

            if (eb <= 33 && mEven.sign != 0) {
                let rEven = basePos.modPow(exp, m: mEven)
                if (eb >= 2) {
                    let half = exp >> 1
                    let rest = exp - half
                    let rhs = (basePos.modPow(half, m: mEven) * basePos.modPow(rest, m: mEven)) % mEven
                    check(rEven == rhs, "modPow even split identity failed ml=${ml} eb=${eb}")
                }
                digest = fnvMix(digest, rEven.toString(radix: 16))
                count += 1
            }
        }
        // Multiple of m -> modPow must collapse to 0
        let mult = mOdd * BigInt(3)
        let rZero = mult.modPow(BigInt(5), m: mOdd)
        check(rZero == BigInt(0) && rZero.sign == 0, "modPow multiple of m not zero")
        let rZeroNeg = (-mult).modPow(BigInt(5), m: mOdd)
        check(rZeroNeg == BigInt(0) && rZeroNeg.sign == 0, "modPow neg multiple of m not zero")
        count += 2
    }

    // Fermat's Little Theorem check with known Mersenne prime 2^127 - 1 and 2^521 - 1
    let p127 = (BigInt(1) << 127) - BigInt(1)
    let p521 = (BigInt(1) << 521) - BigInt(1)
    check(BigInt(3).modPow(p127 - BigInt(1), m: p127) == BigInt(1), "FLT p127 failed")
    check(BigInt(5).modPow(p521 - BigInt(1), m: p521) == BigInt(1), "FLT p521 failed")
    count += 2

    // modPow with m = None
    let smallBase = makeRandomBigInt(rng, 40, false)
    let p3 = smallBase.modPow(BigInt(3))
    check(p3 == smallBase * smallBase * smallBase, "modPow m=None cube failed")
    check((smallBase ** 5u64) == p3 * smallBase * smallBase, "pow 5 failed")
    count += 2

    return (count, digest)
}

func runNetStress(): Int64 {
    var checks: Int64 = 0

    // 1. TCP remoteAddress lifecycle (pre-connect, connected, repeated, closed)
    try (server = TcpServerSocket(bindAt: IPSocketAddress(IPv4Address.localhost, 0))) {
        server.bind()
        let srvAddr = server.localAddress
        try (client = TcpSocket(srvAddr)) {
            check(client.remoteAddress == srvAddr, "pre-connect remoteAddress")
            client.connect()
            try (peer = server.accept()) {
                let cRem = client.remoteAddress
                let pRem = peer.remoteAddress
                check(cRem == srvAddr, "post-connect client remoteAddress")
                check(pRem == client.localAddress, "accepted peer remoteAddress")
                for (_ in 0..2000) {
                    check(client.remoteAddress == cRem, "cached client remoteAddress")
                    check(peer.remoteAddress == pRem, "cached peer remoteAddress")
                }
                checks += 4

                // Multi-threaded concurrent remoteAddress reads + toString
                let barrier = AtomicInt64(0)
                let futs = ArrayList<Future<Unit>>()
                for (_ in 0..8) {
                    futs.add(spawn {
                        barrier.fetchAdd(1)
                        while (barrier.load() < 8) {}
                        for (i in 0..5000) {
                            let a = client.remoteAddress
                            check(a == cRem, "concurrent client remoteAddress")
                            let b = peer.remoteAddress
                            check(b == pRem, "concurrent peer remoteAddress")
                            if ((i & 255) == 0) {
                                let _ = client.toString()
                            }
                        }
                    })
                }
                for (f in futs) {
                    f.get()
                }
                checks += 1
            }
            client.close()
            var threw = false
            try {
                let _ = client.remoteAddress
            } catch (_: SocketException) {
                threw = true
            }
            check(threw, "closed TcpSocket.remoteAddress must throw SocketException")
            checks += 1
        }
    }

    // 2. UDP remoteAddress connect -> cache -> disconnect -> reconnect to different peer
    try (peerA = UdpSocket(bindAt: IPSocketAddress(IPv4Address.localhost, 0)),
         peerB = UdpSocket(bindAt: IPSocketAddress(IPv4Address.localhost, 0)),
         udp = UdpSocket(bindAt: IPSocketAddress(IPv4Address.localhost, 0))) {
        peerA.bind()
        peerB.bind()
        udp.bind()
        let addrA = peerA.localAddress
        let addrB = peerB.localAddress
        check(addrA != addrB, "distinct UDP peer addresses")
        check(udp.remoteAddress.isNone(), "initial UDP remoteAddress must be None")

        udp.connect(addrA)
        for (_ in 0..500) {
            check(udp.remoteAddress == Some(addrA), "UDP connected to A")
        }
        udp.disconnect()
        check(udp.remoteAddress.isNone(), "UDP disconnected must clear cached remoteAddress")

        udp.connect(addrB)
        for (_ in 0..500) {
            check(udp.remoteAddress == Some(addrB), "UDP reconnected to B must not return stale A")
        }
        udp.disconnect()
        check(udp.remoteAddress.isNone(), "UDP second disconnect")

        // Concurrent readers during connect/disconnect/reconnect cycles
        let stop = AtomicBool(false)
        let readerFuts = ArrayList<Future<Unit>>()
        for (_ in 0..4) {
            readerFuts.add(spawn {
                while (!stop.load()) {
                    if (let Some(a) <- udp.remoteAddress) {
                        check(a == addrA || a == addrB, "UDP concurrent remoteAddress invalid")
                    }
                }
            })
        }
        for (i in 0..100) {
            udp.connect(if ((i & 1) == 0) { addrA } else { addrB })
            let _ = udp.remoteAddress
            udp.disconnect()
        }
        stop.store(true)
        for (f in readerFuts) {
            f.get()
        }
        checks += 6
    }

    // 3. SocketHolder multi-threaded concurrent read + write + use + double-close stress (150 rounds)
    try (server = TcpServerSocket(bindAt: IPSocketAddress(IPv4Address.localhost, 0))) {
        server.bind()
        let srvAddr = server.localAddress
        for (round in 0..150) {
            let client = TcpSocket(srvAddr)
            client.connect()
            let peer = server.accept()

            let started = AtomicInt64(0)
            let stopEcho = AtomicBool(false)

            // Peer echoes back so client read & write run concurrently in full duplex
            let echoFut = spawn {
                let buf = Array<Byte>(256, repeat: 0u8)
                try {
                    while (!stopEcho.load()) {
                        let n = peer.read(buf)
                        if (n <= 0) { break }
                        peer.write(buf[0..n])
                    }
                } catch (_: Exception) {}
            }

            let readerFut = spawn {
                started.fetchAdd(1)
                let buf = Array<Byte>(256, repeat: 0u8)
                try {
                    while (!client.isClosed()) {
                        let n = client.read(buf)
                        if (n == 0) { break }
                    }
                } catch (_: SocketException) {}
            }

            let writerFut = spawn {
                started.fetchAdd(1)
                let payload = Array<Byte>(64, repeat: 0x5Au8)
                try {
                    while (!client.isClosed()) {
                        client.write(payload)
                    }
                } catch (_: SocketException) {}
            }

            let optFut = spawn {
                started.fetchAdd(1)
                try {
                    while (!client.isClosed()) {
                        let _ = client.remoteAddress
                        let _ = client.noDelay
                    }
                } catch (_: SocketException) {}
            }

            while (started.load() < 3) {}
            // Vary closing timing across rounds
            if ((round & 3) == 0) {
                sleep(Duration.microsecond * 200)
            } else if ((round & 3) == 1) {
                sleep(Duration.microsecond * 50)
            }

            // Concurrent double-close from two threads simultaneously
            let closer1 = spawn { client.close() }
            let closer2 = spawn { client.close() }
            closer1.get()
            closer2.get()

            stopEcho.store(true)
            peer.close()
            readerFut.get()
            writerFut.get()
            optFut.get()
            echoFut.get()

            check(client.isClosed(), "client must be closed after round ${round}")
            check(client.read(Array<Byte>(8, repeat: 0u8)) == 0, "read on closed socket must return 0")
            var writeThrew = false
            try {
                client.write(Array<Byte>(4, repeat: 1u8))
            } catch (_: SocketException) {
                writeThrew = true
            }
            check(writeThrew, "write on closed socket must throw SocketException")
        }
        checks += 150
    }

    // 4. Concurrent double-read exclusion check
    try (server = TcpServerSocket(bindAt: IPSocketAddress(IPv4Address.localhost, 0))) {
        server.bind()
        try (client = TcpSocket(server.localAddress)) {
            client.connect()
            try (peer = server.accept()) {
                client.readTimeout = Duration.millisecond * 200
                let entered = AtomicBool(false)
                let r1 = spawn {
                    entered.store(true)
                    try {
                        let _ = client.read(Array<Byte>(16, repeat: 0u8))
                    } catch (_: Exception) {}
                }
                while (!entered.load()) {}
                sleep(Duration.millisecond * 20)
                var gotConcurrentReadErr = false
                try {
                    let _ = client.read(Array<Byte>(16, repeat: 0u8))
                } catch (_: IllegalStateException) {
                    gotConcurrentReadErr = true
                }
                check(gotConcurrentReadErr, "concurrent read must throw IllegalStateException")
                client.close()
                r1.get()
                checks += 1
            }
        }
    }

    return checks
}

main(args: Array<String>): Unit {
    let dumpMode = args.size > 0 && args[0] == "--dump"
    let (fmtCount, fmtDigest) = runFormatParity(dumpMode)
    let (bigCount, bigDigest) = runBigIntParity(dumpMode)
    if (dumpMode) {
        println("SUMMARY|fmt=${fmtCount}:${fmtDigest}|big=${bigCount}:${bigDigest}")
        return
    }
    let netChecks = runNetStress()
    println("ALL_B2_TESTS_PASSED fmt_cases=${fmtCount} fmt_digest=${fmtDigest} bigint_cases=${bigCount} bigint_digest=${bigDigest} net_checks=${netChecks}")
}
