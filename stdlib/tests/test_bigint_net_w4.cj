/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

import std.math.numeric.*
import std.net.*
import std.sync.*

var gSeed: UInt64 = 0x9E37_79B9_7F4A_7C15u64

@OverflowWrapping
func nextRand64(): UInt64 {
    var x = gSeed
    x ^= x << 13
    x ^= x >> 7
    x ^= x << 17
    gSeed = x
    return x
}

func makeRandBigInt(bits: Int64, neg: Bool): BigInt {
    if (bits <= 0) {
        return BigInt(0)
    }
    let nBytes = (bits + 7) / 8
    let buf = Array<Byte>(nBytes, repeat: 0)
    var i = 0
    while (i < nBytes) {
        let r = nextRand64()
        var b = 0
        while (b < 8 && i < nBytes) {
            buf[i] = UInt8((r >> (b * 8)) & 0xFF)
            i++
            b++
        }
    }
    let extraBits = nBytes * 8 - bits
    if (extraBits > 0) {
        buf[0] = buf[0] & UInt8((1 << (8 - extraBits)) - 1)
    }
    // Ensure top bit is set half the time to exercise exact bit-length boundaries
    if ((nextRand64() & 1) == 1) {
        let topBit = 7 - extraBits
        buf[0] = buf[0] | UInt8(1 << topBit)
    }
    let mag = BigInt(true, buf)
    if (neg && mag != BigInt(0)) {
        return -mag
    }
    return mag
}

func assertEq(actual: BigInt, expected: BigInt, msg: String): Unit {
    if (actual != expected) {
        throw Exception("FAIL [${msg}]: actual=${actual}, expected=${expected}")
    }
}

func assertTrue(cond: Bool, msg: String): Unit {
    if (!cond) {
        throw Exception("FAIL [${msg}]")
    }
}

func checkDivInvariants(a: BigInt, b: BigInt, tag: String): Unit {
    let (q, r) = a.divAndMod(b)
    let qDiv = a / b
    let rMod = a % b
    if (q != qDiv) {
        throw Exception("FAIL [${tag}]: div != divAndMod.q: a=${a}, b=${b}, qDiv=${qDiv}, q=${q}")
    }
    if (r != rMod) {
        throw Exception("FAIL [${tag}]: mod != divAndMod.r: a=${a}, b=${b}, rMod=${rMod}, r=${r}")
    }
    let recon = q * b + r
    if (recon != a) {
        throw Exception("FAIL [${tag}]: q*b+r != a: a=${a}, b=${b}, q=${q}, r=${r}, recon=${recon}")
    }
    if (abs(r) >= abs(b)) {
        throw Exception("FAIL [${tag}]: |r| >= |b|: a=${a}, b=${b}, r=${r}")
    }
    if (r.sign != 0 && r.sign != a.sign) {
        throw Exception("FAIL [${tag}]: sign(r) != sign(a): a=${a}, b=${b}, r=${r}")
    }
    // Commutativity check on q * b
    if (q * b != b * q) {
        throw Exception("FAIL [${tag}]: mul not commutative: q=${q}, b=${b}")
    }
}

func testBigIntEdgeCases(): Unit {
    let zero = BigInt(0)
    let one = BigInt(1)
    let negOne = BigInt(-1)
    let u32Max = BigInt(0xFFFF_FFFFu64)
    let u32Pow = BigInt(0x1_0000_0000u64)
    let u64Max = BigInt(0xFFFF_FFFF_FFFF_FFFFu64)
    let pow64 = one << 64
    let pow96 = one << 96
    let pow128 = one << 128
    let pow192 = one << 192
    let pow256 = one << 256
    let pow512 = one << 512

    let edges = [
        zero, one, negOne, BigInt(2), BigInt(-2), BigInt(3), BigInt(10),
        u32Max, -u32Max, u32Pow, -u32Pow, u32Pow + one,
        u64Max, -u64Max, pow64, -pow64, pow64 - one, pow64 + one,
        pow96 - one, pow96, pow96 + one, -(pow96 - one),
        pow128 - one, pow128, pow128 + one, -(pow128 + one),
        pow192 - one, pow192, pow256 - one, pow256, pow512 - one, pow512
    ]

    // All edge-case pairs for +, -, *, /, %, divAndMod
    for (a in edges) {
        for (b in edges) {
            // Mul commutativity
            let p1 = a * b
            let p2 = b * a
            assertEq(p1, p2, "mul commutativity")

            // Add/Sub round-trip
            assertEq((a + b) - b, a, "add-sub roundtrip")
            assertEq((a - b) + b, a, "sub-add roundtrip")

            if (b != zero) {
                checkDivInvariants(a, b, "edge pair")
            }
        }
    }

    // Shift left small (0..33) and larger (34..100) vs power of 2
    let shiftBases = [zero, one, negOne, u32Max, u64Max, pow96 - one, -(pow128 + u64Max), pow256 - u32Max]
    for (x in shiftBases) {
        var pow2 = one
        for (s in 0..=70) {
            assertEq(x << s, x * pow2, "shiftLeft s=${s}")
            pow2 = pow2 + pow2
        }
    }
}

func testDivFastPathAndBoundaryTies(): Unit {
    let one = BigInt(1)

    // Exercise ALL 32 leading-zero positions (lz = 0..31) for nA == nB, nA == nB + 1, nA == nB + 2
    for (baseBits in [96, 128, 256, 512, 2048]) {
        for (bitOff in 0..32) {
            let b = (one << (baseBits + bitOff)) + BigInt(0x1234_5678_9ABC_DEF1u64)
            for (qVal in [1u64, 2u64, 3u64, 4u64, 7u64, 9u64, 15u64, 0xFFFF_FFFFu64, 0x1_0000_0001u64, 0x3FFF_FFFF_FFFF_FFFFu64]) {
                let q = BigInt(qVal)
                let exact = q * b
                // Exact multiple (boundary tie!), exact - 1 (boundary tie!), exact + 1 (boundary tie!),
                // and midpoint exact + b/2 (fast-path hit!)
                for (delta in [BigInt(-1), BigInt(0), BigInt(1), b >> 1, b - one]) {
                    let a = exact + delta
                    if (a > BigInt(0)) {
                        checkDivInvariants(a, b, "boundary tie bits=${baseBits}+${bitOff} q=${qVal}")
                        checkDivInvariants(-a, b, "boundary tie negA")
                        checkDivInvariants(a, -b, "boundary tie negB")
                        checkDivInvariants(-a, -b, "boundary tie negAB")
                    }
                }
            }
        }
    }

    // Specific Knuth Algorithm D Step D6 add-back triggers:
    // Top limb = 0x8000_0000, lower limbs = 0xFFFF_FFFF, divisor size >= 3 limbs.
    // Dividend = (2^32 - 1) * V - 1 and similar vectors where qhat overestimates by 1!
    for (extraLimbs in [2, 3, 4, 8, 16]) {
        // V = 0x8000_0000 * 2^(32*extraLimbs) + (2^(32*extraLimbs) - 1)
        let shift = 32 * extraLimbs
        let v = (BigInt(0x8000_0000u64) << shift) + ((one << shift) - one)
        let qMax32 = BigInt(0xFFFF_FFFFu64)
        let u1 = qMax32 * v - one
        let u2 = qMax32 * v
        let u3 = qMax32 * v + one
        // Also multi-quotient-digit version to trigger add-back at middle j
        let u4 = ((BigInt(0xFFFF_FFFFu64) << 32) + BigInt(0xFFFF_FFFEu64)) * v + (v - one)
        let u5 = ((BigInt(0xFFFF_FFFFu64) << 64) + (BigInt(0xFFFF_FFFFu64) << 32) + BigInt(0xFFFF_FFFFu64)) * v - one
        for (u in [u1, u2, u3, u4, u5]) {
            checkDivInvariants(u, v, "knuth-addback extraLimbs=${extraLimbs}")
            checkDivInvariants(-u, v, "knuth-addback neg extraLimbs=${extraLimbs}")
        }
        // Classic Knuth TAOCP Vol 2 Ex 21: v = (b/2)*b^2 + (b-1)*b + (b-1), u = (b/2)*b^3 + (b-1)*b^2 + 0*b + 0
        let vClassic = (BigInt(0x8000_0000u64) << (shift + 32)) + (BigInt(0xFFFF_FFFFu64) << shift) + BigInt(0xFFFF_FFFFu64)
        let uClassic = (BigInt(0x8000_0000u64) << (shift + 64)) + (BigInt(0xFFFF_FFFFu64) << (shift + 32))
        checkDivInvariants(uClassic, vClassic, "knuth-taocp-classic extraLimbs=${extraLimbs}")
    }
}

func testRandomizedStress(): Unit {
    // 12,000 randomized pairs spanning 1..16000 bits, including 500-limb numbers
    for (iter in 0..12000) {
        let mode = iter % 8
        let bitsA: Int64
        let bitsB: Int64
        if (mode == 0) {
            // Same bit size (hits O(1) div fast path frequently)
            let b = 65 + Int64(nextRand64() % 1024)
            bitsA = b + Int64(nextRand64() % 5)
            bitsB = b
        } else if (mode == 1) {
            // Large multi-limb / small 1-limb or 2-limb
            bitsA = 65 + Int64(nextRand64() % 2048)
            bitsB = 1 + Int64(nextRand64() % 64)
        } else if (mode == 2) {
            // Large / medium (multi-step Knuth D)
            bitsA = 200 + Int64(nextRand64() % 2000)
            bitsB = 65 + Int64(nextRand64() % 500)
        } else if (mode == 3) {
            // Small x Small
            bitsA = 1 + Int64(nextRand64() % 128)
            bitsB = 1 + Int64(nextRand64() % 128)
        } else if (mode == 4) {
            // Very large up to ~16000 bits (~500 limbs) every 40th iter
            if (iter % 40 == 4) {
                bitsA = 8000 + Int64(nextRand64() % 8000)
                bitsB = 4000 + Int64(nextRand64() % 4000)
            } else {
                bitsA = 100 + Int64(nextRand64() % 600)
                bitsB = 100 + Int64(nextRand64() % 600)
            }
        } else if (mode == 5) {
            // Exact multiple +/- 1
            let b = makeRandBigInt(65 + Int64(nextRand64() % 512), (nextRand64() & 1) == 1)
            if (b == BigInt(0)) {
                continue
            }
            let q = makeRandBigInt(1 + Int64(nextRand64() % 256), (nextRand64() & 1) == 1)
            let d = Int64(nextRand64() % 3) - 1
            let a = q * b + BigInt(d)
            checkDivInvariants(a, b, "rand-exact iter=${iter}")
            continue
        } else if (mode == 6) {
            // Distributivity & associativity of mul
            let x = makeRandBigInt(1 + Int64(nextRand64() % 400), (nextRand64() & 1) == 1)
            let y = makeRandBigInt(1 + Int64(nextRand64() % 400), (nextRand64() & 1) == 1)
            let z = makeRandBigInt(1 + Int64(nextRand64() % 400), (nextRand64() & 1) == 1)
            assertEq((x + y) * z, x * z + y * z, "mul-distrib iter=${iter}")
            assertEq((x * y) * z, x * (y * z), "mul-assoc iter=${iter}")
            continue
        } else {
            bitsA = 65 + Int64(nextRand64() % 400)
            bitsB = 65 + Int64(nextRand64() % 400)
        }
        let a = makeRandBigInt(bitsA, (nextRand64() & 1) == 1)
        let b = makeRandBigInt(bitsB, (nextRand64() & 1) == 1)
        if (b != BigInt(0)) {
            checkDivInvariants(a, b, "rand iter=${iter} mode=${mode}")
        }
    }
}

func testPiDigits100(): Unit {
    var accum = BigInt(0)
    var denom = BigInt(1)
    var numer = BigInt(1)
    let ten = BigInt(10)
    let three = BigInt(3)
    let four = BigInt(4)
    var k: Int64 = 0
    let sb = StringBuilder()

    for (_ in 1..=100) {
        var d: Int64 = 0
        while (true) {
            while (true) {
                k++
                let y2 = BigInt(k * 2 + 1)
                let bigk = BigInt(k)
                accum = (accum + (numer << 1)) * y2
                denom = denom * y2
                numer = numer * bigk
                if (accum > numer) {
                    break
                }
            }
            let d3 = ((three * numer + accum) / denom).toInt64()
            let d4 = ((four * numer + accum) / denom).toInt64()
            if (d3 == d4) {
                d = d3
                break
            }
        }
        sb.append(Rune(UInt32(d) + UInt32(48)))
        accum = (accum - denom * BigInt(d)) * ten
        numer = numer * ten
    }
    let expected = "3141592653589793238462643383279502884197169399375105820974944592307816406286208998628034825342117067"
    let actual = sb.toString()
    if (actual != expected) {
        throw Exception("FAIL [pidigits100]: actual=${actual}, expected=${expected}")
    }
}

func testTcpSocketZeroClosure(): Unit {
    // 1. Loopback multi-packet read/write (1000 round-trips + variable payload sizes)
    let server = TcpServerSocket(bindAt: IPSocketAddress(IPv4Address.localhost, 0))
    server.reuseAddress = true
    server.bind()
    let port = (server.localAddress as IPSocketAddress).getOrThrow().port

    let serverFut = spawn {
        let conn = server.accept()
        let buf = Array<Byte>(256, repeat: 0)
        for (i in 0..1000) {
            let expectedLen = if (i % 10 == 0) { 128 } else { 16 }
            var total = 0
            while (total < expectedLen) {
                let n = conn.read(buf[total..expectedLen])
                if (n <= 0) {
                    throw Exception("FAIL [tcp-echo]: unexpected EOF on server at iter=${i}")
                }
                total += n
            }
            conn.write(buf[0..expectedLen])
        }
        conn.close()
    }

    let client = TcpSocket("127.0.0.1", port)
    client.noDelay = true
    client.connect()
    let sendBuf = Array<Byte>(128, { i => UInt8((i * 7 + 3) & 0xFF) })
    let recvBuf = Array<Byte>(128, repeat: 0)
    for (i in 0..1000) {
        let len = if (i % 10 == 0) { 128 } else { 16 }
        sendBuf[0] = UInt8(i & 0xFF)
        client.write(sendBuf[0..len])
        var total = 0
        while (total < len) {
            let n = client.read(recvBuf[total..len])
            if (n <= 0) {
                throw Exception("FAIL [tcp-echo]: unexpected EOF on client at iter=${i}")
            }
            total += n
        }
        for (k in 0..len) {
            if (recvBuf[k] != sendBuf[k]) {
                throw Exception("FAIL [tcp-echo]: payload mismatch at iter=${i} idx=${k}")
            }
        }
    }
    client.close()
    serverFut.get()

    // 2. Empty buffer throws IllegalArgumentException, closed read returns 0, closed write throws SocketException
    var gotEmptyErr = false
    try {
        client.read(Array<Byte>())
    } catch (_: IllegalArgumentException) {
        gotEmptyErr = true
    }
    assertTrue(gotEmptyErr, "empty read buffer must throw IllegalArgumentException")

    let closedRead = client.read(Array<Byte>(16, repeat: 0))
    assertTrue(closedRead == 0, "read on closed socket must return 0, got ${closedRead}")

    var gotClosedWriteErr = false
    try {
        client.write(Array<Byte>(16, repeat: 1))
    } catch (_: SocketException) {
        gotClosedWriteErr = true
    }
    assertTrue(gotClosedWriteErr, "write on closed socket must throw SocketException")

    // 3. Read timeout test
    let s2Fut = spawn {
        let conn = server.accept()
        sleep(Duration.millisecond * 300)
        conn.close()
    }
    let c2 = TcpSocket("127.0.0.1", port)
    c2.connect()
    c2.readTimeout = Duration.millisecond * 50
    var gotTimeout = false
    try {
        c2.read(Array<Byte>(16, repeat: 0))
    } catch (_: SocketTimeoutException) {
        gotTimeout = true
    }
    assertTrue(gotTimeout, "readTimeout must throw SocketTimeoutException")
    c2.close()
    s2Fut.get()

    // 4. Concurrent close while reader is blocked in read()
    let s3Ready = SyncCounter(1)
    let s3Fut = spawn {
        let conn = server.accept()
        s3Ready.dec()
        sleep(Duration.millisecond * 200)
        conn.close()
    }
    let c3 = TcpSocket("127.0.0.1", port)
    c3.connect()
    s3Ready.waitUntilZero()
    let closerFut = spawn {
        sleep(Duration.millisecond * 30)
        c3.close()
    }
    var concDone = false
    try {
        let r = c3.read(Array<Byte>(16, repeat: 0))
        // Either returns 0 or throws SocketException on concurrent close
        concDone = (r == 0)
    } catch (_: SocketException) {
        concDone = true
    }
    assertTrue(concDone, "concurrent close during read must return 0 or throw SocketException")
    closerFut.get()
    s3Fut.get()
    server.close()
}

func testModPowZeroCollapse(): Unit {
    let cases = [
        ((BigInt(1) << 64).modPow(BigInt(3), m: BigInt(1) << 128), "2^64 modPow 3 mod 2^128"),
        ((BigInt(1) << 65).modPow(BigInt(3), m: BigInt(1) << 128), "2^65 modPow 3 mod 2^128"),
        ((BigInt(1) << 70).modPow(BigInt(5), m: BigInt(1) << 128), "2^70 modPow 5 mod 2^128"),
        ((BigInt(1) << 96).modPow(BigInt(7), m: BigInt(1) << 192), "2^96 modPow 7 mod 2^192"),
        ((-(BigInt(1) << 64)).modPow(BigInt(3), m: BigInt(1) << 128), "(-2^64) modPow 3 mod 2^128")
    ]
    for ((r, label) in cases) {
        assertTrue(r == BigInt(0), "${label}: r == 0 failed (got ${r}, sign=${r.sign})")
        assertTrue(r.sign == 0, "${label}: r.sign == 0 failed (got ${r.sign})")
        assertTrue(r.toString() == "0", "${label}: r.toString() == \"0\" failed (got ${r.toString()})")
        var gotArith1 = false
        try {
            let _ = BigInt(10) / r
        } catch (_: ArithmeticException) {
            gotArith1 = true
        }
        assertTrue(gotArith1, "${label}: BigInt(10) / r must throw ArithmeticException")
        var gotArith2 = false
        try {
            let _ = (BigInt(1) << 128) / r
        } catch (_: ArithmeticException) {
            gotArith2 = true
        }
        assertTrue(gotArith2, "${label}: (2^128) / r must throw ArithmeticException")
    }
}

func testUdpSocketZeroClosure(): Unit {
    let recvSock = UdpSocket(bindAt: IPSocketAddress(IPv4Address.localhost, 0))
    recvSock.bind()
    let recvAddr = recvSock.localAddress

    let sendSock = UdpSocket(bindAt: IPSocketAddress(IPv4Address.localhost, 0))
    sendSock.bind()

    let payload = Array<Byte>(32, { i => UInt8((i * 11 + 5) & 0xFF) })
    let recvBuf = Array<Byte>(64, repeat: 0)
    for (iter in 0..50) {
        payload[0] = UInt8(iter & 0xFF)
        sendSock.sendTo(recvAddr, payload)
        let (_, n) = recvSock.receiveFrom(recvBuf)
        assertTrue(n == payload.size, "udp receiveFrom len mismatch: expected ${payload.size}, got ${n}")
        for (k in 0..payload.size) {
            if (recvBuf[k] != payload[k]) {
                throw Exception("FAIL [udp-echo]: payload mismatch at iter=${iter} idx=${k}")
            }
        }
    }

    var gotEmptyUdp = false
    try {
        let _ = recvSock.receiveFrom(Array<Byte>())
    } catch (_: IllegalArgumentException) {
        gotEmptyUdp = true
    }
    assertTrue(gotEmptyUdp, "udp empty receiveFrom buffer must throw IllegalArgumentException")

    recvSock.close()
    sendSock.close()

    var gotClosedUdpSend = false
    try {
        sendSock.sendTo(recvAddr, payload)
    } catch (_: SocketException) {
        gotClosedUdpSend = true
    }
    assertTrue(gotClosedUdpSend, "udp sendTo on closed socket must throw SocketException")
}

main(): Int64 {
    testBigIntEdgeCases()
    println("PASS: testBigIntEdgeCases")
    testDivFastPathAndBoundaryTies()
    println("PASS: testDivFastPathAndBoundaryTies")
    testRandomizedStress()
    println("PASS: testRandomizedStress (12000 cases)")
    testPiDigits100()
    println("PASS: testPiDigits100")
    testModPowZeroCollapse()
    println("PASS: testModPowZeroCollapse")
    testTcpSocketZeroClosure()
    println("PASS: testTcpSocketZeroClosure")
    testUdpSocketZeroClosure()
    println("PASS: testUdpSocketZeroClosure")
    println("ALL_TESTS_PASSED")
    return 0
}
