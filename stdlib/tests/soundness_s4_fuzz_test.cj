/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

// Lane S4 property-based boundary fuzzing and regression suite for stdlib fast-paths:
// - std.core.String & StringBuilder (non-zero-offset slices, ASCII/UTF-8, SWAR/SIMD boundaries)
// - std.collection.{ArrayList, HashMap} (size < capacity, Swiss-table tombstone/collision churn)
// - std.convert (Int/UInt/Float Min/Max, precision/width bounds, negNaN '0'-flag sign placement, snprintf differential)
// - std.math.numeric.BigInt (modPow Montgomery/binary, Karatsuba mul/sqr, bit shifts, divAndMod)
// - std.regex (BytePattern fast-path vs PCRE2 differential, Unicode vs byte mode, empty matches, >64 groups)
import std.collection.*
import std.convert.*
import std.math.*
import std.math.numeric.*
import std.regex.*

@C
foreign func CJ_FORMAT_Float64ToBuf(num: Float64, spec: UInt8, prec: Int32, buf: CPointer<UInt8>, bufSize: Int64): Int64

var failures: Int64 = 0
var checks: Int64 = 0

func check(cond: Bool, msg: String): Unit {
    checks += 1
    if (!cond) {
        println("FAIL: ${msg}")
        failures += 1
    }
}

class Rng {
    var state: UInt64
    init(seed: UInt64) {
        this.state = if (seed == 0u64) { 0x9E37_79B9_7F4A_7C15u64 } else { seed }
    }
    @OverflowWrapping
    func nextU64(): UInt64 {
        var x = state
        x ^= x << 13
        x ^= x >> 7
        x ^= x << 17
        state = x
        return x
    }
    func nextInt(bound: Int64): Int64 {
        return Int64(nextU64() % UInt64(bound))
    }
}

func makeSlicedString(s: String, padLeft: Int64, padRight: Int64): String {
    let sb = StringBuilder()
    for (i in 0..padLeft) {
        sb.append(Rune(UInt32(b'!' + UInt8(i % 20))))
    }
    sb.append(s)
    for (i in 0..padRight) {
        sb.append(Rune(UInt32(b'~' - UInt8(i % 20))))
    }
    let full = sb.toString()
    return full[padLeft..(padLeft + s.size)]
}

func makeSlicedBytes(arr: Array<UInt8>, padLeft: Int64, padRight: Int64): Array<UInt8> {
    let full = Array<UInt8>(padLeft + arr.size + padRight, repeat: 0xAAu8)
    for (i in 0..arr.size) {
        full[padLeft + i] = arr[i]
    }
    return full[padLeft..(padLeft + arr.size)]
}

func cRefFloat(v: Float64, specByte: UInt8, prec: Int64): String {
    let buf = Array<UInt8>(1024, repeat: 0u8)
    let n = unsafe {
        let h = acquireArrayRawData(buf)
        let r = CJ_FORMAT_Float64ToBuf(v, specByte, Int32(prec), h.pointer, buf.size)
        releaseArrayRawData(h)
        r
    }
    return String.fromUtf8(buf[0..n])
}

func fuzzStringAndBuilder(): Unit {
    let rng = Rng(0x1111_2222_3333_4444u64)

    for (len in 0..70) {
        let base = Array<UInt8>(len, repeat: b'a')
        for (i in 0..len) {
            base[i] = UInt8(0x20 + (i % 95))
        }
        let padL = 1 + (len % 17)
        let padR = 1 + ((len * 3) % 13)
        let sliced = makeSlicedBytes(base, padL, padR)
        let s = String.fromUtf8(sliced)
        check(s.size == len && s == String.fromUtf8(base), "fromUtf8 sliced len=${len}")

        if (len > 0) {
            let badPositions = [0, len / 2, len - 1, min(7, len - 1), min(15, len - 1), min(31, len - 1)]
            for (bp in badPositions) {
                let bad = base.clone()
                bad[bp] = 0xFFu8
                var threw = false
                try {
                    let _ = String.fromUtf8(makeSlicedBytes(bad, padL, padR))
                } catch (_: IllegalArgumentException) {
                    threw = true
                }
                check(threw, "fromUtf8 rejects 0xFF at pos=${bp} len=${len}")
            }
        }
    }

    let utf8Samples = [
        "", "a", "é", "中", "😀", "aé中😀b",
        "   hello,WORLD,123,é,中,😀   ",
        "AbCdEfGhIjKlMnOpQrStUvWxYz0123456789",
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaB",
        "ZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZz",
        "a,b,c,d,e,f,g,h,i,j,k,l,m,n,o,p,q,r,s,t,u,v,w,x,y,z,0,1,2,3,4,5,6,7,8,9",
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef,X,Y,Z",
        "\t\r\n  é中😀  \r\n\t",
        "x\0y\0z"
    ]
    for (raw in utf8Samples) {
        for (p in [0, 1, 7, 8, 15, 16, 31, 32, 33]) {
            let sl = makeSlicedString(raw, p, p + 5)
            check(sl == raw && sl.hashCode() == raw.hashCode(), "sliced eq/hash pad=${p}")
            check(sl.toAsciiLower() == raw.toAsciiLower(), "toAsciiLower sliced pad=${p}")
            check(sl.toAsciiUpper() == raw.toAsciiUpper(), "toAsciiUpper sliced pad=${p}")
            check(sl.trimAscii() == raw.trimAscii(), "trimAscii sliced pad=${p}")
            check(sl.trimAsciiStart() == raw.trimAsciiStart(), "trimAsciiStart sliced pad=${p}")
            check(sl.trimAsciiEnd() == raw.trimAsciiEnd(), "trimAsciiEnd sliced pad=${p}")

            for (delim in [",", "a", "é", "中", "😀", "ab", ""]) {
                let spRaw = raw.split(delim)
                check(sl.split(delim) == spRaw, "split('${delim}') sliced pad=${p}")
                for (maxSp in [-1, 0, 1, 2, 5, 35]) {
                    check(sl.split(delim, maxSp) == raw.split(delim, maxSp), "split maxSp=${maxSp}")
                    check(sl.split(delim, maxSp, removeEmpty: true) == raw.split(delim, maxSp, removeEmpty: true), "split rmEmpty")
                }
                check(sl.count(delim) == raw.count(delim), "count('${delim}')")
                check(sl.replace(delim, "!") == raw.replace(delim, "!"), "replace('${delim}','!')")
                check(sl.replace(delim, "XYZ") == raw.replace(delim, "XYZ"), "replace('${delim}','XYZ')")
                check(sl.replace(delim, "") == raw.replace(delim, ""), "replace('${delim}','')")
                check(sl.indexOf(delim) == raw.indexOf(delim), "indexOf('${delim}')")
                check(sl.lastIndexOf(delim) == raw.lastIndexOf(delim), "lastIndexOf('${delim}')")
            }
        }
    }

    let alphabet = [b'a', b'A', b'z', b'Z', b',', b' ', b'0', b'9', b'@', b'[', b'`', b'{']
    for (iter in 0..150) {
        let n = rng.nextInt(160)
        let bytes = Array<UInt8>(n, repeat: 0u8)
        for (i in 0..n) { bytes[i] = alphabet[rng.nextInt(alphabet.size)] }
        let s = String.fromUtf8(bytes)
        let sl = makeSlicedString(s, rng.nextInt(40), rng.nextInt(16))
        let targetByte = alphabet[rng.nextInt(alphabet.size)]
        for (from in [0, 1, n / 2, if (n > 0) { n - 1 } else { 0 }, n]) {
            var expected: ?Int64 = None
            var j = from
            while (j < n) {
                if (bytes[j] == targetByte) { expected = Some(j); break }
                j += 1
            }
            check(sl.indexOf(targetByte, from) == expected, "rand indexOf byte iter=${iter}")
        }
        let replByte = alphabet[rng.nextInt(alphabet.size)]
        let expectedRepl = bytes.clone()
        for (i in 0..n) { if (expectedRepl[i] == targetByte) { expectedRepl[i] = replByte } }
        check(sl.replace(String.fromUtf8([targetByte]), String.fromUtf8([replByte])) == String.fromUtf8(expectedRepl), "rand replace 1-byte")
        for (cnt in [0, 1, 2, 3, 7]) {
            let sbRef = StringBuilder()
            for (_ in 0..cnt) { sbRef.append(s) }
            check(sl * cnt == sbRef.toString(), "repeat sliced cnt=${cnt}")
        }
    }

    let sb = StringBuilder()
    for (v in [Int64.Min, Int64.Min + 1, -10000, -1, 0, 1, 9999, 10000, Int64.Max]) {
        sb.reset(); sb.append(v)
        check(sb.toString() == v.toString(), "SB Int64 ${v}")
    }
    for (v in [0u64, 1u64, 9999u64, 10000u64, UInt64.Max]) {
        sb.reset(); sb.append(v)
        check(sb.toString() == v.toString(), "SB UInt64 ${v}")
    }
    sb.reset()
    sb.appendFromUtf8(makeSlicedBytes("hello é 中 😀".toArray(), 7, 5))
    check(sb.toString() == "hello é 中 😀", "SB appendFromUtf8 sliced")
}

struct CollideKey <: Hashable & Equatable<CollideKey> {
    let id: Int64
    let bucket: Int64
    init(id: Int64, bucket: Int64) {
        this.id = id
        this.bucket = bucket
    }
    public func hashCode(): Int64 { return bucket }
    public operator func ==(other: CollideKey): Bool { return this.id == other.id }
    public operator func !=(other: CollideKey): Bool { return this.id != other.id }
}

func fuzzCollections(): Unit {
    for (cap in [0, 1, 2, 4, 8, 16, 32]) {
        for (sz in 0..=cap) {
            let list = ArrayList<Int64>(cap)
            for (i in 0..cap) { list.add(1000 + i) }
            while (list.size > sz) { let _ = list.remove(at: list.size - 1) }
            for (i in 0..sz) { list[i] = 10 + i }

            let cl = list.clone()
            check(cl.size == sz, "AL clone sz=${sz} cap=${cap}")
            check(list.toArray().size == sz, "AL toArray sz=${sz} cap=${cap}")
            check(list.slice(0..sz).size == sz, "AL slice sz=${sz} cap=${cap}")

            for (k in [0, 1, sz / 2, sz, sz + 3]) {
                let sk = list.skip(k)
                let expSk = if (k >= sz) { 0 } else { sz - k }
                check(sk.size == expSk, "AL.skip(${k}) sz=${sz} cap=${cap}")
                let tk = list.take(k)
                let expTk = if (k >= sz) { sz } else { k }
                check(tk.size == expTk, "AL.take(${k}) sz=${sz} cap=${cap}")
            }

            let inter = list.intersperse(-1)
            let expInter = if (sz <= 1) { sz } else { 2 * sz - 1 }
            check(inter.size == expInter, "AL.intersperse sz=${sz} cap=${cap}")

            // Self-insertion test when size < capacity
            let selfIns = list.clone()
            if (sz > 0) {
                selfIns.add(all: selfIns, at: sz / 2)
                check(selfIns.size == sz * 2, "AL self-insert sz=${sz}")
            }
        }
    }

    let rng = Rng(0xDEAD_BEEF_CAFE_BABEu64)
    for (mode in 0..3) {
        let hm = HashMap<CollideKey, Int64>()
        let refKeys = ArrayList<Int64>()
        let refVals = ArrayList<Int64>()
        let ops = if (mode == 2) { 2500 } else { 6000 }
        let keySpace = if (mode == 2) { 70 } else { 180 }

        for (step in 0..ops) {
            let op = rng.nextInt(100)
            let id = rng.nextInt(keySpace)
            let bucket = match (mode) {
                case 0 => id * 2654435761
                case 1 => id % 4
                case _ => 777
            }
            let k = CollideKey(id, bucket)
            var refIdx = -1
            for (i in 0..refKeys.size) {
                if (refKeys[i] == id) { refIdx = i; break }
            }

            if (op < 35) {
                let oldHm = hm.add(k, step)
                if (refIdx >= 0) {
                    check(oldHm == Some(refVals[refIdx]), "HM add old")
                    refVals[refIdx] = step
                } else {
                    check(oldHm.isNone(), "HM add new")
                    refKeys.add(id); refVals.add(step)
                }
            } else if (op < 48) {
                let res = hm.addIfAbsent(k, step + 100000)
                if (refIdx >= 0) {
                    check(res == Some(refVals[refIdx]), "HM addIfAbsent existing")
                } else {
                    check(res.isNone(), "HM addIfAbsent new")
                    refKeys.add(id); refVals.add(step + 100000)
                }
            } else if (op < 60) {
                let res = hm.replace(k, step + 200000)
                if (refIdx >= 0) {
                    check(res == Some(refVals[refIdx]), "HM replace existing")
                    refVals[refIdx] = step + 200000
                } else {
                    check(res.isNone(), "HM replace missing")
                }
            } else if (op < 82) {
                let res = hm.remove(k)
                if (refIdx >= 0) {
                    check(res == Some(refVals[refIdx]), "HM remove existing")
                    let _ = refKeys.remove(at: refIdx)
                    let _ = refVals.remove(at: refIdx)
                } else {
                    check(res.isNone(), "HM remove missing")
                }
            } else if (op < 90) {
                let ev = hm.entryView(k)
                if (refIdx >= 0) {
                    check(ev.value == Some(refVals[refIdx]), "HM entryView existing")
                    if ((step & 1) == 0) {
                        ev.value = Some(step + 300000)
                        refVals[refIdx] = step + 300000
                    } else {
                        ev.value = None
                        let _ = refKeys.remove(at: refIdx)
                        let _ = refVals.remove(at: refIdx)
                    }
                } else {
                    check(ev.value.isNone(), "HM entryView missing")
                    if ((step & 1) == 0) {
                        ev.value = Some(step + 400000)
                        refKeys.add(id); refVals.add(step + 400000)
                    }
                }
            } else if (op < 94) {
                let modMask = 1 + (step % 5)
                hm.removeIf({kk: CollideKey, _: Int64 => (kk.id % modMask) == 0})
                var i = refKeys.size - 1
                while (i >= 0) {
                    if ((refKeys[i] % modMask) == 0) {
                        let _ = refKeys.remove(at: i); let _ = refVals.remove(at: i)
                    }
                    i -= 1
                }
            } else if (op < 96) {
                hm.clear(); refKeys.clear(); refVals.clear()
            } else if (op < 98) {
                hm.reserve(rng.nextInt(128))
            } else {
                let cl = hm.clone()
                check(cl.size == refKeys.size, "HM clone size")
            }

            if ((step % 100) == 0 || step == ops - 1) {
                check(hm.size == refKeys.size, "HM size mode=${mode} step=${step}")
                var cnt = 0
                for ((ek, ev) in hm) {
                    cnt += 1
                    var found = false
                    for (i in 0..refKeys.size) {
                        if (refKeys[i] == ek.id) {
                            check(refVals[i] == ev, "HM iter val")
                            found = true; break
                        }
                    }
                    check(found, "HM iter ghost key")
                }
                check(cnt == refKeys.size, "HM iter count")
            }
        }
    }

    let hmIter = HashMap<Int64, Int64>([(1, 10), (2, 20), (3, 30)])
    let it = hmIter.iterator()
    let _ = it.next()
    hmIter.add(4, 40)
    var cme = false
    try { let _ = it.next() } catch (_: ConcurrentModificationException) { cme = true }
    check(cme, "HashMap iterator ConcurrentModificationException")
}

func fuzzConvert(): Unit {
    // Regression for S4 BUG-S1: negative NaN with '0' zero-padding flag must place '-' before zeros, never '000000-nan'
    let negNaN64 = Float64.fromBits(0xFFF8_0000_0000_0000u64)
    let negNaN32 = Float32.fromBits(0xFFC0_0000u32)
    let negNaN16 = Float16.fromBits(0xFE00u16)
    for (sp in ["010", "010.2", "010g", "010G", "010e", "010E", "010.350"]) {
        let s64 = negNaN64.format(sp)
        let s32 = negNaN32.format(sp)
        let s16 = negNaN16.format(sp)
        check(!s64.contains("0-"), "negNaN64.format('${sp}') must not place zeros before '-': got '${s64}'")
        check(!s32.contains("0-"), "negNaN32.format('${sp}') must not place zeros before '-': got '${s32}'")
        check(!s16.contains("0-"), "negNaN16.format('${sp}') must not place zeros before '-': got '${s16}'")
        check(s64.size == 10, "negNaN64.format('${sp}') width 10: got '${s64}'")
    }
    check(!negNaN64.format("+").contains("+-"), "negNaN64 '+' no +-")
    check(!negNaN64.format("+8").contains("+-"), "negNaN64 '+8' no +-")

    // Positive controls for '0'-flag padding on finite/infinite floats
    check((-1.5).format("010.2") == "-000001.50", "(-1.5).format('010.2')")
    check((-1.5).format("010.6") == "-01.500000", "(-1.5).format('010.6')")
    check((-0.0).format("010.2") == "-000000.00", "(-0.0).format('010.2')")
    check((-Float64.Inf).format("010") == "-000000inf", "(-Inf).format('010')")
    check((Float64.Inf).format("010") == "0000000inf", "(Inf).format('010')")

    // Int/UInt extreme boundaries & overflow guards
    for (sp in ["-1.9223372036854775807", "+9223372036854775807", ".9223372036854775807x", "#.9223372036854775806x"]) {
        var t = false
        try { let _ = (-1i64).format(sp) } catch (_: Exception) { t = true }
        check(t, "Int64 overflow spec '${sp}' throws")
    }
    check(Int64.Min.format("") == "-9223372036854775808", "Int64.Min dec")
    check(Int64.Min.format("x") == "-8000000000000000", "Int64.Min hex")
    check(Int64.Min.format("#x") == "-0x8000000000000000", "Int64.Min #hex")
    check(Int64.Min.format("o") == "-1000000000000000000000", "Int64.Min oct")
    check(UInt64.Max.format("x") == "ffffffffffffffff", "UInt64.Max hex")

    // Differential Float64.format fast-path vs C snprintf across boundary floats and random floats
    let edgeFloats: Array<Float64> = [
        0.0, -0.0, 1.0, -1.0, 0.5, -0.5, 1.5, 2.5, 3.5, 0.05, 0.15, 0.00005, 0.0001,
        0.99995, 9.99995, 999999.999999, 1e-4, 1e-5, 1e-7, 1e-308, Float64.MinNormal, Float64.MinDenormal,
        1e6, 1e15, 1e20, 1e100, 1e308, Float64.Max,
        Float64.fromBits(0x3FE0_0000_0000_0001u64), Float64.fromBits(0x433F_FFFF_FFFF_FFFFu64),
        Float64.fromBits(0x42F0_0000_0000_0000u64), Float64.fromBits(0x3F00_0000_0000_0000u64)
    ]
    let specs: Array<(String, UInt8)> = [("", b'f'), ("e", b'e'), ("E", b'E'), ("g", b'g'), ("G", b'G')]
    for (v in edgeFloats) {
        for (prec in [0, 1, 2, 3, 4, 5, 6, 10, 15, 16]) {
            for ((cjSp, cSp) in specs) {
                if (cSp == b'f' && abs(v) > 1e100) { continue }
                let got = v.format(".${prec}${cjSp}")
                let exp = cRefFloat(v, cSp, prec)
                check(got == exp, "Float64 diff bits=0x${v.toBits().format("x")} fmt='.${prec}${cjSp}' got='${got}' exp='${exp}'")
            }
        }
    }
    let rng = Rng(0x2468_ACE0_1357_9BDFu64)
    for (_ in 0..500) {
        let rawBits = rng.nextU64()
        if (((rawBits >> 52) & 0x7FFu64) == 0x7FFu64) { continue }
        let v = Float64.fromBits(rawBits)
        for (prec in [0, 2, 4, 6, 15]) {
            for ((cjSp, cSp) in specs) {
                if (cSp == b'f' && abs(v) > 1e50) { continue }
                check(v.format(".${prec}${cjSp}") == cRefFloat(v, cSp, prec), "Float64 rand diff")
            }
        }
    }
}

func makeRandBigInt(rng: Rng, bits: Int64, allowNeg: Bool): BigInt {
    if (bits == 0) { return BigInt(0) }
    let byteLen = (bits + 7) / 8
    let bytes = Array<UInt8>(byteLen + 1, repeat: 0u8)
    for (i in 1..=byteLen) { bytes[i] = UInt8(rng.nextU64() & 0xFFu64) }
    let remBits = bits % 8
    if (remBits != 0) { bytes[1] &= UInt8((1 << remBits) - 1) }
    var x = BigInt(bytes)
    if (allowNeg && (rng.nextU64() & 1u64) == 1u64) { x = -x }
    return x
}

func refModPowSmall(base: BigInt, exp: Int64, mod: BigInt): BigInt {
    var acc = BigInt(1)
    for (_ in 0..exp) { acc = (acc * base) % mod }
    return acc % mod
}

func fuzzBigInt(): Unit {
    let rng = Rng(0x5555_6666_7777_8888u64)
    var divZero = false
    try { let _ = BigInt(2).modPow(BigInt(3), m: Some(BigInt(0))) } catch (_: ArithmeticException) { divZero = true }
    check(divZero, "BigInt modPow m=0 throws")
    var negExp = false
    try { let _ = BigInt(2).modPow(BigInt(-1), m: Some(BigInt(5))) } catch (_: IllegalArgumentException) { negExp = true }
    check(negExp, "BigInt modPow n<0 throws")

    for (b in [BigInt(0), BigInt(1), BigInt(-1), BigInt(2), BigInt(-2)]) {
        for (e in [BigInt(0), BigInt(1), BigInt(2), BigInt(3)]) {
            for (m in [BigInt(1), BigInt(-1)]) {
                check(b.modPow(e, m: Some(m)) == BigInt(0), "BigInt mod +-1 == 0")
            }
        }
    }

    for (mBits in [16, 64, 65, 128, 256, 512]) {
        for (isOdd in [false, true]) {
            for (negMod in [false, true]) {
                var m = makeRandBigInt(rng, mBits, false) | (BigInt(1) << (mBits - 1))
                m = if (isOdd) { m | BigInt(1) } else { m & (!BigInt(1)) }
                if (negMod) { m = -m }
                let b = makeRandBigInt(rng, mBits + 16, true)
                let e = rng.nextInt(38)
                check(b.modPow(BigInt(e), m: Some(m)) == refModPowSmall(b, e, m), "modPow diff mBits=${mBits}")
                let a = makeRandBigInt(rng, mBits + 8, true)
                let e1 = makeRandBigInt(rng, 80, false) + BigInt(33)
                let e2 = makeRandBigInt(rng, 80, false) + BigInt(33)
                check(a.modPow(e1 + e2, m: Some(m)) == (a.modPow(e1, m: Some(m)) * a.modPow(e2, m: Some(m))) % m, "modPow exp identity")
            }
        }
    }

    // Karatsuba unbalanced & all-ones + Montgomery > Karatsuba threshold
    let m2048 = (makeRandBigInt(rng, 2048, false) | (BigInt(1) << 2047)) | BigInt(1)
    let a2048 = makeRandBigInt(rng, 2048, false)
    let eA = makeRandBigInt(rng, 65, false) + BigInt(32)
    let eB = makeRandBigInt(rng, 65, false) + BigInt(32)
    check(a2048.modPow(eA + eB, m: Some(m2048)) == (a2048.modPow(eA, m: Some(m2048)) * a2048.modPow(eB, m: Some(m2048))) % m2048, "modPow 2048-bit Montgomery")

    let allOnes1 = (BigInt(1) << 2048) - BigInt(1)
    let allOnes2 = (BigInt(1) << 5000) - BigInt(1)
    check(allOnes1 * allOnes2 == ((BigInt(1) << 7048) - (BigInt(1) << 5000)) - (BigInt(1) << 2048) + BigInt(1), "Karatsuba all-ones")
    check((allOnes1 ** 2u64) == (BigInt(1) << 4096) - (BigInt(1) << 2049) + BigInt(1), "Karatsuba sqr all-ones")

    for (x in [BigInt(0), BigInt(1), BigInt(-1), BigInt(Int64.Min), -((BigInt(1) << 128) - BigInt(1))]) {
        for (s in [0, 1, 32, 63, 64, 65, 128]) {
            check(((x << s) >> s) == x, "BigInt shift round-trip")
        }
    }
    for (iter in 0..100) {
        let a = makeRandBigInt(rng, rng.nextInt(512), true)
        var b = makeRandBigInt(rng, 1 + rng.nextInt(256), true)
        if (b == BigInt(0)) { b = BigInt(1) }
        let (q, r) = a.divAndMod(b)
        check(q * b + r == a && abs(r) < abs(b), "BigInt divAndMod iter=${iter}")
    }
}

func fuzzRegex(): Unit {
    let fastPatterns = [#"\w+"#, "a", "ab", "a.", "ab.", "ab*", "aa*", "abc0*", "foo_bar"]
    let subjects = [
        "", "a", "ab", "a\nb", "aé", "aéa中a😀",
        "hello world foo_bar_123 abc0000",
        "x" * 64 + "ab", "x" * 65 + "ab", "a" * 1200
    ]
    for (pat in fastPatterns) {
        let rFast = Regex(pat)
        let rSlow = Regex("(?:" + pat + ")")
        for (rawSub in subjects) {
            let sub = makeSlicedString(rawSub, 5, 7)
            check(rFast.matches(sub) == rSlow.matches(sub), "regex matches pat='${pat}'")
            let fa1 = rFast.findAll(sub)
            let fa2 = rSlow.findAll(sub)
            check(fa1.size == fa2.size, "regex findAll count pat='${pat}'")
            for (i in 0..min(fa1.size, fa2.size)) {
                check(fa1[i].matchPosition().start == fa2[i].matchPosition().start && fa1[i].matchPosition().end == fa2[i].matchPosition().end, "regex findAll pos")
            }
        }
    }
    if (let Some(md) <- Regex("a.", [RegexFlag.Unicode]).find("aé")) {
        check(md.matchString() == "aé", "Unicode a. matches full UTF-8 codepoint")
    } else {
        check(false, "Unicode a. on aé")
    }
    for (pat in ["", "a*", "(?=.)", "(?!x)", "^", "$"]) {
        let rx = Regex(pat, [RegexFlag.Unicode])
        let all = rx.findAll("aé中😀b")
        for (m in all) { let _ = m.matchString() }
        let _ = rx.replaceAll("aé中😀b", "|")
        let _ = rx.split("aé中😀b")
    }
    let patSb = StringBuilder()
    let subjSb = StringBuilder()
    for (_ in 0..70) { patSb.append("(a)"); subjSb.append("a") }
    let m70 = Regex(patSb.toString()).find(makeSlicedString(subjSb.toString(), 9, 9), group: true)
    check(m70.isSome(), "regex 70 capture groups")
    if (let Some(md) <- m70) {
        check(md.groupCount() == 70 && md.matchString(70) == "a", "regex 70 groups value")
    }
}

main(): Int64 {
    fuzzStringAndBuilder()
    fuzzCollections()
    fuzzConvert()
    fuzzBigInt()
    fuzzRegex()
    if (failures > 0) {
        println("STDLIB_S4_FUZZ_FAIL: ${failures} failures out of ${checks} checks")
        return 1
    }
    println("STDLIB_S4_FUZZ_PASS: all ${checks} checks passed!")
    return 0
}
