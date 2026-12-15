/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

// Differential verification test for Wave 6 Track R:
// 1. Pure-Cangjie wyhash bit-for-bit identity against C CJ_CORE_Wyhash (lengths 0..10000, slices, UTF-8)
// 2. SWAR 8-byte/32-byte String.isAscii() across lengths 0..130 + every single non-ASCII byte position + slice boundaries
// 3. Short-string indexOf / lastIndexOf / contains / lazySplit differential checks

import std.collection.*

foreign func CJ_CORE_Wyhash(data: CPointer<UInt8>, size: Int64, seed: UInt64, secret0: UInt64, secret1: UInt64): UInt64

const REF_SECRET0: UInt64 = 0xa0761d6478bd642fu64
const REF_SECRET1: UInt64 = 0xe7037ed1a0b428dbu64

@OverflowWrapping
func refMix(A: UInt64, B: UInt64): UInt64 {
    let ha: UInt64 = A >> 32
    let hb: UInt64 = B >> 32
    let la: UInt64 = UInt64(UInt32(A))
    let lb: UInt64 = UInt64(UInt32(B))
    let rh = ha * hb
    let rm0 = ha * lb
    let rm1 = hb * la
    let rl = la * lb
    let t = rl + (rm0 << 32)
    var c: UInt64 = if (t < rl) { 1 } else { 0 }
    let lo = t + (rm1 << 32)
    c += if (lo < t) { 1 } else { 0 }
    let hi = rh + (rm0 >> 32) + (rm1 >> 32) + c
    return lo ^ hi
}

@OverflowWrapping
func refWyhashC(s: String): Int64 {
    let bytes = s.toArray()
    let size = bytes.size
    let seed = refMix(REF_SECRET0, REF_SECRET1)
    if (size == 0) {
        return Int64(seed)
    }
    if (size < 4) {
        let a = (UInt64(bytes[0]) << 16) |
            (UInt64(bytes[size >> 1]) << 8) |
            UInt64(bytes[size - 1])
        return Int64(refMix(a ^ REF_SECRET1 ^ REF_SECRET0 ^ UInt64(size), seed ^ REF_SECRET1))
    }
    unsafe {
        let h = acquireArrayRawData<UInt8>(bytes)
        let res = CJ_CORE_Wyhash(h.pointer, size, seed, REF_SECRET0, REF_SECRET1)
        releaseArrayRawData(h)
        return Int64(res)
    }
}

@OverflowWrapping
func makeAsciiString(len: Int64, salt: Int64): String {
    let arr = Array<UInt8>(len, repeat: 0)
    var x: UInt64 = UInt64(salt) * 0x9e3779b97f4a7c15u64 + 0x123456789abcdef0u64
    for (i in 0..len) {
        x = x ^ (x << 13)
        x = x ^ (x >> 7)
        x = x ^ (x << 17)
        arr[i] = UInt8(32u64 + (x % 95u64))
    }
    return String.fromUtf8(arr)
}

@OverflowWrapping
func makeRawBytesString(len: Int64, salt: Int64): String {
    let arr = Array<UInt8>(len, repeat: 0)
    var x: UInt64 = UInt64(salt) * 0xbf58476d1ce4e5b9u64 + 0x94d049bb133111ebu64
    for (i in 0..len) {
        x = x ^ (x << 13)
        x = x ^ (x >> 7)
        x = x ^ (x << 17)
        arr[i] = UInt8(x & 0xffu64)
    }
    return unsafe { String.fromUtf8Unchecked(arr) }
}

func makeUtf8String(targetMinBytes: Int64, salt: Int64): String {
    let sb = StringBuilder()
    let pieces = ["a", "bc", "é", "中", "🚀", "Ω", "你好世界", "xyz123", "αβγδ"]
    var idx = salt
    while (sb.size < targetMinBytes) {
        sb.append(pieces[idx % pieces.size])
        idx += 7
    }
    return sb.toString()
}

func assertEqInt64(got: Int64, expected: Int64, msg: String): Unit {
    if (got != expected) {
        throw Exception("FAIL ${msg}: got=${got} expected=${expected}")
    }
}

func assertEqBool(got: Bool, expected: Bool, msg: String): Unit {
    if (got != expected) {
        throw Exception("FAIL ${msg}: got=${got} expected=${expected}")
    }
}

func assertEqOptInt64(got: Option<Int64>, expected: Option<Int64>, msg: String): Unit {
    let ok = match ((got, expected)) {
        case (None, None) => true
        case (Some(a), Some(b)) => a == b
        case _ => false
    }
    if (!ok) {
        throw Exception("FAIL ${msg}: got=${got} expected=${expected}")
    }
}

func testWyhashDifferential(): Int64 {
    var checks: Int64 = 0

    // 1. Exact lengths 0..512 (ASCII and full 0..255 byte patterns)
    for (len in 0..=512) {
        let s1 = makeAsciiString(len, len + 1)
        assertEqInt64(s1.hashCode(), refWyhashC(s1), "wyhash ascii len=${len}")
        checks++

        let s2 = makeRawBytesString(len, len + 1000)
        assertEqInt64(s2.hashCode(), refWyhashC(s2), "wyhash raw len=${len}")
        checks++
    }

    // 2. Large lengths including 513, 1024, 2048, 4096, 8192, 10000
    let bigLens = [513, 520, 560, 1000, 1023, 1024, 1025, 2047, 2048, 4095, 4096, 4097, 8192, 10000]
    for (len in bigLens) {
        let s1 = makeAsciiString(len, len * 3 + 7)
        assertEqInt64(s1.hashCode(), refWyhashC(s1), "wyhash big ascii len=${len}")
        checks++

        let s2 = makeRawBytesString(len, len * 5 + 11)
        assertEqInt64(s2.hashCode(), refWyhashC(s2), "wyhash big raw len=${len}")
        checks++
    }

    // 3. Slices with nonzero start offsets 0..17 across lengths 0..128 + 256 + 1024
    let base = makeAsciiString(1200, 42)
    let sliceLens = [0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 15, 16, 17, 24, 31, 32, 33, 47, 48, 49, 63, 64, 65, 95, 96, 97, 128, 256, 1024]
    for (off in 0..=17) {
        for (len in sliceLens) {
            let sl = base[off..(off + len)]
            let expected = refWyhashC(sl)
            assertEqInt64(sl.hashCode(), expected, "wyhash slice off=${off} len=${len}")
            // Verify identical content with start=0 hashes identically to nonzero-start slice
            let copy = String.fromUtf8(sl.toArray())
            assertEqInt64(sl.hashCode(), copy.hashCode(), "wyhash slice-vs-copy off=${off} len=${len}")
            checks++
        }
    }

    // 4. Multi-byte UTF-8 strings (2-byte, 3-byte, 4-byte runes)
    for (t in 0..=80) {
        let u = makeUtf8String(t * 7, t + 1)
        assertEqInt64(u.hashCode(), refWyhashC(u), "wyhash utf8 t=${t} size=${u.size}")
        checks++
    }
    for (sz in [512, 1024, 4096]) {
        let u = makeUtf8String(sz, sz)
        assertEqInt64(u.hashCode(), refWyhashC(u), "wyhash big utf8 size=${u.size}")
        checks++
    }

    // 5. HashMap<String, Int64> consistency with sliced keys vs fresh keys
    let map = HashMap<String, Int64>()
    let backing = makeAsciiString(500, 777)
    for (i in 0..200) {
        let k = backing[i..(i + (i % 64) + 1)]
        map[k] = i
    }
    for (i in 0..200) {
        let kCopy = String.fromUtf8(backing[i..(i + (i % 64) + 1)].toArray())
        match (map.get(kCopy)) {
            case Some(v) => assertEqInt64(v, i, "HashMap lookup i=${i}")
            case None => throw Exception("FAIL HashMap missing key i=${i}")
        }
        checks++
    }

    return checks
}

func refIsAsciiBytes(s: String): Bool {
    let arr = s.toArray()
    for (b in arr) {
        if ((b & 0x80u8) != 0u8) {
            return false
        }
    }
    return true
}

func testIsAsciiExhaustive(): Int64 {
    var checks: Int64 = 0

    // 1. All pure-ASCII lengths 0..130, with slice offsets 0..7 AND poisoned guard bytes before/after slice!
    for (len in 0..=130) {
        for (off in 0..=7) {
            // Buffer layout: [0x80 guard bytes of length off+1][len ASCII bytes][0xFF guard bytes of length 16]
            let padLeft = off + 1
            let total = padLeft + len + 16
            let buf = Array<UInt8>(total, repeat: 0xFFu8)
            for (k in 0..len) {
                buf[padLeft + k] = UInt8((k % 127) + 1) // 0x01..0x7F (includes 0x7F boundary!)
            }
            // Note: slice uses ASCII guards? Wait: String[a..b] checks UTF-8 boundary on start/end!
            // Build with valid UTF-8 2-byte prefix/suffix ("é" = 0xC3 0xA9) so slicing is valid UTF-8,
            // AND still puts non-ASCII bytes immediately before start and immediately after end!
            let fullBuf = Array<UInt8>(off + 2 + len + 2 + 8, repeat: b'A')
            // Put 2-byte UTF-8 'é' right before slice start: indices [off, off+1]
            fullBuf[off] = 0xC3u8
            fullBuf[off + 1] = 0xA9u8
            let slStart = off + 2
            for (k in 0..len) {
                fullBuf[slStart + k] = UInt8((k % 128)) // 0x00..0x7F
            }
            // Put 2-byte UTF-8 'é' right after slice end
            fullBuf[slStart + len] = 0xC3u8
            fullBuf[slStart + len + 1] = 0xA9u8
            let fullStr = unsafe { String.fromUtf8Unchecked(fullBuf) }
            let sl = fullStr[slStart..(slStart + len)]
            assertEqBool(sl.isAscii(), true, "isAscii true len=${len} off=${off}")
            assertEqBool(sl.isAscii(), refIsAsciiBytes(sl), "isAscii ref true len=${len} off=${off}")
            checks++
        }
    }

    // 2. Non-ASCII byte (0x80 and 0xFF) at EVERY SINGLE POSITION 0..len-1 for EVERY length 1..130!
    // Plus nonzero slice offsets 0..7!
    for (len in 1..=130) {
        let baseArr = Array<UInt8>(len, repeat: b'x')
        for (pos in 0..len) {
            baseArr[pos] = 0x80u8
            let s = unsafe { String.fromUtf8Unchecked(baseArr) }
            assertEqBool(s.isAscii(), false, "isAscii false 0x80 len=${len} pos=${pos}")
            checks++

            baseArr[pos] = 0xFFu8
            let s2 = unsafe { String.fromUtf8Unchecked(baseArr) }
            assertEqBool(s2.isAscii(), false, "isAscii false 0xFF len=${len} pos=${pos}")
            checks++

            baseArr[pos] = b'x'
        }
        // Test nonzero slice offsets 1..7 with non-ASCII at start, mid, end
        let offPositions = [0, len / 2, len - 1]
        for (off in 1..=7) {
            for (pos in offPositions) {
                let buf = Array<UInt8>(off + len + 8, repeat: b'a')
                buf[off + pos] = 0xC3u8
                if (pos + 1 < len) {
                    buf[off + pos + 1] = 0xA9u8
                }
                let parent = unsafe { String.fromUtf8Unchecked(buf) }
                let sl = parent[off..(off + len)]
                assertEqBool(sl.isAscii(), false, "isAscii slice false len=${len} off=${off} pos=${pos}")
                checks++
            }
        }
    }

    // 3. Large lengths (256, 512, 1024, 4096) with non-ASCII at critical boundaries
    for (len in [256, 512, 1024, 4096]) {
        let buf = Array<UInt8>(len, repeat: b'z')
        let sAll = unsafe { String.fromUtf8Unchecked(buf) }
        assertEqBool(sAll.isAscii(), true, "isAscii big true len=${len}")
        checks++

        let probes = [0, 1, 7, 8, 15, 16, 31, 32, 33, 63, 64, len - 33, len - 32, len - 9, len - 8, len - 2, len - 1]
        for (p in probes) {
            buf[p] = 0x80u8
            let sBad = unsafe { String.fromUtf8Unchecked(buf) }
            assertEqBool(sBad.isAscii(), false, "isAscii big false len=${len} pos=${p}")
            buf[p] = b'z'
            checks++
        }
    }

    return checks
}

func refIndexOf(hay: String, needle: String, fromIndex: Int64): Option<Int64> {
    let h = hay.toArray()
    let n = needle.toArray()
    if (n.size == 0) {
        if (fromIndex < 0) { return Some(0) }
        if (fromIndex > h.size) { return None }
        return Some(fromIndex)
    }
    let start = if (fromIndex < 0) { 0 } else { fromIndex }
    if (start >= h.size || start + n.size > h.size) {
        return None
    }
    for (i in start..=(h.size - n.size)) {
        var ok = true
        for (j in 0..n.size) {
            if (h[i + j] != n[j]) {
                ok = false
                break
            }
        }
        if (ok) { return Some(i) }
    }
    return None
}

func refLastIndexOf(hay: String, needle: String, fromIndex: Int64): Option<Int64> {
    let h = hay.toArray()
    let n = needle.toArray()
    if (n.size == 0) {
        if (fromIndex > h.size) { return None }
        return Some(h.size)
    }
    let start = if (fromIndex < 0) { 0 } else { fromIndex }
    if (start >= h.size || start + n.size > h.size) {
        return None
    }
    var i = h.size - n.size
    while (i >= start) {
        var ok = true
        for (j in 0..n.size) {
            if (h[i + j] != n[j]) {
                ok = false
                break
            }
        }
        if (ok) { return Some(i) }
        i--
    }
    return None
}

func testIndexOfAndSplitDifferential(): Int64 {
    var checks: Int64 = 0
    let haystacks = [
        "",
        "a",
        "ab",
        "aaaaaab",
        "ababababac",
        "hello world, hello cangjie!",
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef", // exact 64 bytes
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef!", // 65 bytes
        "prefix_alpha_beta_gamma_delta_epsilon_zeta_eta_theta_iota_kappa_lambda_mu_nu_xi", // > 64 bytes
        "你好世界abc你好🚀世界xyz"
    ]
    let needles = ["", "a", "b", "ab", "ba", "aaab", "aba", "hello", "cangjie!", "def", "def!", "0123456789abcdef", "你好", "🚀", "nope", "z"]

    for (hRaw in haystacks) {
        // Test both whole string and nonzero-offset slice (when ASCII len >= 4)
        let variants = if (hRaw.isAscii() && hRaw.size >= 4) {
            [hRaw, ("ZZZ" + hRaw + "QQQ")[3..(3 + hRaw.size)]]
        } else {
            [hRaw]
        }
        for (h in variants) {
            for (nRaw in needles) {
                let nVariants = if (nRaw.isAscii() && nRaw.size >= 1) {
                    [nRaw, ("__" + nRaw + "__")[2..(2 + nRaw.size)]]
                } else {
                    [nRaw]
                }
                for (n in nVariants) {
                    assertEqOptInt64(h.indexOf(n), refIndexOf(h, n, 0), "indexOf h='${h}' n='${n}'")
                    assertEqOptInt64(h.lastIndexOf(n), refLastIndexOf(h, n, 0), "lastIndexOf h='${h}' n='${n}'")
                    assertEqBool(h.contains(n), refIndexOf(h, n, 0).isSome(), "contains h='${h}' n='${n}'")
                    checks += 3

                    let froms = [-2, 0, 1, h.size / 2, h.size - 1, h.size, h.size + 2]
                    for (f in froms) {
                        assertEqOptInt64(h.indexOf(n, f), refIndexOf(h, n, f), "indexOf2 hLen=${h.size} n='${n}' f=${f}")
                        assertEqOptInt64(h.lastIndexOf(n, f), refLastIndexOf(h, n, f), "lastIndexOf2 hLen=${h.size} n='${n}' f=${f}")
                        checks += 2
                    }
                }
            }
        }
    }

    // lazySplit differential against split()
    let splitCases = [
        ("a,b,c", ","),
        (",a,,b,", ","),
        (",,,", ","),
        ("no_sep_here", ","),
        ("a::b::::c::", "::"),
        ("::start::mid::end::", "::"),
        ("0123456789--0123456789--0123456789--0123456789", "--"),
        ("a/b/c/d/e/f/g/h/i/j/k/l/m/n/o/p/q/r/s/t/u/v/w/x/y/z", "/")
    ]
    for ((s, sep) in splitCases) {
        for (remEmpty in [false, true]) {
            for (maxS in [-1, 0, 1, 2, 4, 10]) {
                let eager = if (maxS < 0) { s.split(sep, removeEmpty: remEmpty) } else { s.split(sep, maxS, removeEmpty: remEmpty) }
                let lazyIt = if (maxS < 0) { s.lazySplit(sep, removeEmpty: remEmpty) } else { s.lazySplit(sep, maxS, removeEmpty: remEmpty) }
                let lazyList = ArrayList<String>()
                for (item in lazyIt) {
                    lazyList.add(item)
                }
                assertEqInt64(lazyList.size, eager.size, "lazySplit len s='${s}' sep='${sep}' rem=${remEmpty} max=${maxS}")
                for (k in 0..eager.size) {
                    if (lazyList[k] != eager[k]) {
                        throw Exception("FAIL lazySplit elem k=${k} s='${s}' sep='${sep}': got='${lazyList[k]}' exp='${eager[k]}'")
                    }
                }
                checks++
            }
        }
    }

    return checks
}

main(): Int64 {
    let c1 = testWyhashDifferential()
    let c2 = testIsAsciiExhaustive()
    let c3 = testIndexOfAndSplitDifferential()
    println("PASS test_hash_ascii_w6: wyhash_checks=${c1} isAscii_checks=${c2} indexOf_split_checks=${c3}")
    return 0
}
