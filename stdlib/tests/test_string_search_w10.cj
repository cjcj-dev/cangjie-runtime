/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 */

// Differential test of the String substring search family against a byte-by-byte reference.

import std.collection.*

var totalChecks: Int64 = 0
var failures: Int64 = 0

func check(ok: Bool, section: String, detail: () -> String): Unit {
    totalChecks++
    if (!ok) {
        failures++
        if (failures <= 40) {
            println("FAIL [${section}]: ${detail()}")
        }
    }
}

class Rng {
    var s: UInt64
    init(seed: UInt64) {
        s = seed
    }
    func below(n: Int64): Int64 {
        s ^= s << 13
        s ^= s >> 7
        s ^= s << 17
        return Int64((s >> 11) % UInt64(n))
    }
}

func matchesAt(h: Array<Byte>, n: Array<Byte>, at: Int64): Bool {
    for (j in 0..n.size) {
        if (h[at + j] != n[j]) {
            return false
        }
    }
    return true
}

func refIndex(h: Array<Byte>, n: Array<Byte>, from: Int64): Int64 {
    var i = if (from < 0) { 0 } else { from }
    while (i + n.size <= h.size) {
        if (matchesAt(h, n, i)) {
            return i
        }
        i++
    }
    return -1
}

func refLast(h: Array<Byte>, n: Array<Byte>, from: Int64): Int64 {
    let low = if (from < 0) { 0 } else { from }
    var i = h.size - n.size
    while (i >= low) {
        if (matchesAt(h, n, i)) {
            return i
        }
        i--
    }
    return -1
}

func refCount(h: Array<Byte>, n: Array<Byte>): Int64 {
    var c = 0
    var i = refIndex(h, n, 0)
    while (i >= 0) {
        c++
        i = refIndex(h, n, i + n.size)
    }
    return c
}

// Checks every search entry point for a non-empty needle.
func verify(section: String, h: String, n: String, froms: Array<Int64>): Unit {
    let hb = h.toArray()
    let nb = n.toArray()
    let inputs = {=> "hay.size=${h.size} needle.size=${n.size} needle='${n}'"}
    let first = refIndex(hb, nb, 0)
    let last = refLast(hb, nb, 0)
    let cnt = refCount(hb, nb)
    let gotFirst = h.indexOf(n) ?? -1
    let gotLast = h.lastIndexOf(n) ?? -1
    let gotCount = h.count(n)
    check(gotFirst == first, section, {=> "indexOf ${gotFirst} != ${first} ${inputs()}"})
    check(gotLast == last, section, {=> "lastIndexOf ${gotLast} != ${last} ${inputs()}"})
    check(h.contains(n) == (first >= 0), section, {=> "contains ${inputs()}"})
    check(gotCount == cnt, section, {=> "count ${gotCount} != ${cnt} ${inputs()}"})
    check(h.startsWith(n) == (nb.size <= hb.size && matchesAt(hb, nb, 0)), section, {=> "startsWith ${inputs()}"})
    check(h.endsWith(n) == (nb.size <= hb.size && matchesAt(hb, nb, hb.size - nb.size)), section,
        {=> "endsWith ${inputs()}"})
    let parts = h.split(n)
    check(parts.size == cnt + 1 || h.size == 0, section, {=> "split.size ${parts.size} != ${cnt + 1} ${inputs()}"})
    check(h.replace(n, "<>").size == h.size + cnt * (2 - n.size), section, {=> "replace ${inputs()}"})
    check(h.replace(n, n) == h, section, {=> "replace identity ${inputs()}"})
    for (from in froms) {
        let f = if (from >= h.size) { -1 } else { refIndex(hb, nb, from) }
        let l = if (from >= h.size) { -1 } else { refLast(hb, nb, from) }
        let gf = h.indexOf(n, from) ?? -1
        let gl = h.lastIndexOf(n, from) ?? -1
        check(gf == f, section, {=> "indexOf(from=${from}) ${gf} != ${f} ${inputs()}"})
        check(gl == l, section, {=> "lastIndexOf(from=${from}) ${gl} != ${l} ${inputs()}"})
    }
}

func randomText(rng: Rng, size: Int64, alphabet: Array<Rune>): String {
    let sb = StringBuilder()
    for (_ in 0..size) {
        sb.append(alphabet[rng.below(alphabet.size)])
    }
    return sb.toString()
}

func repeated(unit: String, times: Int64): String {
    let sb = StringBuilder()
    for (_ in 0..times) {
        sb.append(unit)
    }
    return sb.toString()
}

func testEmpty(): Unit {
    let s = "ab中"
    check(s.indexOf("") == Some(0), "empty", {=> "indexOf"})
    check(s.indexOf("", -3) == Some(0), "empty", {=> "indexOf from<0"})
    check(s.indexOf("", 5) == Some(5), "empty", {=> "indexOf from==size"})
    check(s.indexOf("", 6).isNone(), "empty", {=> "indexOf from>size"})
    check(s.lastIndexOf("") == Some(5), "empty", {=> "lastIndexOf"})
    check(s.lastIndexOf("", 6).isNone(), "empty", {=> "lastIndexOf from>size"})
    check(s.contains(""), "empty", {=> "contains"})
    check(s.count("") == 4, "empty", {=> "count is code points + 1"})
    check("".indexOf("").isSome() && "".contains("") && "".count("") == 1, "empty", {=> "empty in empty"})
    for (n in ["a", "ab", "abcdefghi"]) {
        check("".indexOf(n).isNone() && "".lastIndexOf(n).isNone() && !"".contains(n) && "".count(n) == 0, "empty",
            {=> "'${n}' in empty"})
    }
}

// Every short haystack length against every short needle length, as slices of a longer buffer: a match that
// straddles either end of the slice must not be reported.
func testShortSlices(): Unit {
    let rng = Rng(0x1234567u64)
    for (round in 0..12) {
        let buf = randomText(rng, 96, [r'a', r'b'])
        for (size in 0..=33) {
            let start = 1 + rng.below(24)
            let h = buf[start..start + size]
            for (len in 1..=12) {
                let at = start + rng.below(size + 8) - 4
                let n = if (at >= 0 && round % 2 == 0) { buf[at..at + len] } else { randomText(rng, len, [r'a', r'b']) }
                verify("short", h, n, [-1, 0, 1, size / 2, size - len, size - 1, size, size + 1])
            }
        }
    }
}

// One match at every offset around the 8/32/128/256-byte stage boundaries.
func testEveryOffset(): Unit {
    for (len in [1, 2, 3, 4, 5, 7, 8, 9, 15, 16, 17, 31, 32, 33, 64, 65]) {
        let n = repeated("xyzw", len / 4 + 1)[0..len]
        for (at in 0..300) {
            let h = repeated("-", at) + n + repeated("-", (at * 7) % 300)
            verify("offset", h, n, [at - 1, at, at + 1])
        }
    }
}

func testRandom(): Unit {
    let rng = Rng(0x9E3779B97F4A7C15u64)
    let alphabets = [[r'a', r'b'], [r'a', r'b', r'c', r'd'], [r'e', r't', r'a', r' ', r'o', r'n', r'z', r'q', r'k']]
    for (alphabet in alphabets) {
        for (size in [40, 127, 128, 129, 255, 256, 270, 500, 3000]) {
            let buf = randomText(rng, size + 40, alphabet)
            for (len in [1, 2, 3, 4, 5, 6, 7, 8, 11, 16, 23, 32, 40, 64, 100]) {
                let start = rng.below(20)
                let h = buf[start..start + size]
                let from = rng.below(size)
                verify("random", h, randomText(rng, len, alphabet), [from])
                if (len <= size) {
                    let at = start + rng.below(size - len + 1)
                    verify("random-hit", h, buf[at..at + len], [from, at - start, at - start + 1])
                }
            }
        }
    }
}

// Inputs that match at almost every position and drive every hand-over between the search stages.
func testPeriodic(): Unit {
    for (size in [64, 300, 5000]) {
        let a = repeated("a", size)
        for (len in [2, 3, 5, 8, 9, 16, 31, 32, 33, 63, 64, 65, 200]) {
            let run = repeated("a", len - 1)
            for (n in [run + "b", "b" + run, run[0..len / 2] + "b" + run[len / 2..], run + "a"]) {
                for (h in [a, a + n, n + a, a + n + a, a + n + a + n + a]) {
                    verify("periodic", h, n, [size - 1, size, size + 1])
                }
            }
        }
        // The needle differs from the text only at bytes the initial probes do not look at.
        let ab = repeated("abcabcabd", size / 9 + 1)
        for (n in ["abcabcabcabd", "abcabdabcabcabdabd", "abcabcabdabcabcabdabcabcabe"]) {
            for (h in [ab, ab + n, ab + n + ab]) {
                verify("periodic", h, n, [1, ab.size - 1, ab.size, ab.size + 1])
            }
        }
    }
}

// A single match placed after a varying number of near misses, so that it lands on each candidate that a stage
// may hand over.
func testHandOver(): Unit {
    let n = "aabaaaaaaaac"
    let near = "aabaaaaaaaad"
    let mixed = "abbaaaabaaac"
    for (k in 0..120) {
        let pre = repeated(near, k)
        let pad = repeated("a", k)
        let post = repeated(mixed, 120 - k)
        for (h in [pre + n + post, pad + n + post, repeated("x", 300) + pre + n + pad + post, post + pad + n + pre]) {
            verify("handover", h, n, [pre.size, pre.size + 1])
        }
    }
}

func testUtf8(): Unit {
    let rng = Rng(77u64)
    let alphabet = [r'é', r'中', r'文', r'\u{1F600}', r'a', r'\u{0}']
    for (size in [5, 20, 60, 400]) {
        for (_ in 0..12) {
            let h = randomText(rng, size, alphabet)
            for (len in 1..=6) {
                verify("utf8", h, randomText(rng, len, alphabet), [0, 1, h.size / 2, h.size - 1])
            }
        }
    }
    let s = repeated("日本語テキスト", 50) + "検索" + repeated("日本語テキスト", 50)
    verify("utf8", s, "検索", [1049, 1050, 1051])
    verify("utf8", s, "語テ", [0, 7])
}

func testCount(): Unit {
    check("aaaaa".count("aa") == 2, "count", {=> "non-overlapping aa"})
    check("abababa".count("aba") == 2, "count", {=> "non-overlapping aba"})
    check(repeated("a", 1001).count("aaaa") == 250, "count", {=> "non-overlapping aaaa"})
    check(repeated("abcd", 1000).count("abcd") == 1000, "count", {=> "dense"})
}

main(): Int64 {
    testEmpty()
    testShortSlices()
    testEveryOffset()
    testRandom()
    testPeriodic()
    testHandOver()
    testUtf8()
    testCount()
    println("checks=${totalChecks} failures=${failures}")
    if (failures != 0) {
        println("STRING_SEARCH_W10: FAIL")
        return 1
    }
    println("STRING_SEARCH_W10: PASS")
    return 0
}
