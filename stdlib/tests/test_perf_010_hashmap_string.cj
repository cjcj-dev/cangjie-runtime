/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

// Regression and stress test for v0.0.10 P0 stdlib upgrades:
//  1) std.collection.HashMap 16-way aligned SWAR SwissTable + separated metadata arrays
//  2) std.core.String overlapping-word equality fast paths (0..64+ bytes, slices, UTF-8, const)

import std.collection.*

var gChecks: Int64 = 0
var gEqCalls: Int64 = 0

func check(cond: Bool, msg: String): Unit {
    gChecks++
    if (!cond) {
        println("FAIL: ${msg}")
        throw Exception("Assertion failed: ${msg}")
    }
}

struct CollidingKey <: Hashable & Equatable<CollidingKey> {
    public let id: Int64
    public let hc: Int64

    public init(id: Int64, hc: Int64) {
        this.id = id
        this.hc = hc
    }

    public func hashCode(): Int64 {
        return hc
    }

    public operator func ==(rhs: CollidingKey): Bool {
        gEqCalls++
        return this.id == rhs.id
    }

    public operator func !=(rhs: CollidingKey): Bool {
        return !(this == rhs)
    }
}

// 1. Test 16-slot group overflow, triangular probe wraparound, and deletion of every slot
//    across multi-group clusters (including cap=8 2-word sentinel group, cap=16, cap=32, cap=64).
func testSwissGroupOverflowAndWrap(): Unit {
    // cap=8: 2-word ctrl with word 1 permanently EMPTY; fill to threshold=6, verify misses never read OOB
    let m8 = HashMap<CollidingKey, Int64>(6)
    check(m8.capacity == 8, "cap8 initial capacity")
    for (i in 0..6) {
        check(m8.add(CollidingKey(i, 777), i * 100).isNone(), "cap8 add ${i}")
    }
    check(m8.capacity == 8 && m8.size == 6, "cap8 full at threshold 6")
    for (i in 0..6) {
        check(m8.get(CollidingKey(i, 777)) == Some(i * 100), "cap8 get ${i}")
        check(m8.contains(CollidingKey(i, 777)), "cap8 contains ${i}")
    }
    check(m8.get(CollidingKey(99, 777)).isNone(), "cap8 collision miss")
    check(!m8.contains(CollidingKey(99, 777)), "cap8 contains miss")

    // Overflow a single 16-slot group with 24 colliding keys in a cap=32 table, then delete in
    // reverse/middle/front order so DELETED tombstones must bridge probe chains across groups.
    let m32 = HashMap<CollidingKey, Int64>(24)
    check(m32.capacity == 32, "cap32 initial capacity")
    for (i in 0..24) {
        check(m32.add(CollidingKey(i, 42), i + 1).isNone(), "cap32 colliding add ${i}")
    }
    check(m32.size == 24 && m32.capacity == 32, "cap32 filled across both 16-slot groups")
    for (i in 0..24) {
        check(m32.get(CollidingKey(i, 42)) == Some(i + 1), "cap32 get ${i}")
    }
    check(m32.get(CollidingKey(25, 42)).isNone(), "cap32 miss on full probe chain")

    // Delete first 16 keys (filling group 0 with tombstones while group 1 still holds keys 16..23)
    for (i in 0..16) {
        check(m32.remove(CollidingKey(i, 42)) == Some(i + 1), "cap32 remove first group ${i}")
    }
    check(m32.size == 8, "cap32 size after removing first 16")
    for (i in 0..16) {
        check(m32.get(CollidingKey(i, 42)).isNone(), "cap32 deleted ${i} absent")
    }
    for (i in 16..24) {
        check(m32.get(CollidingKey(i, 42)) == Some(i + 1), "cap32 overflow survivor ${i} reachable across tombstones")
        check(m32.contains(CollidingKey(i, 42)), "cap32 overflow survivor ${i} contains")
    }
    // Re-insert into tombstone slots and verify no duplicate entries created
    for (i in 0..16) {
        check(m32.add(CollidingKey(i, 42), i + 1001).isNone(), "cap32 reinsert ${i}")
    }
    for (i in 16..24) {
        check(m32.add(CollidingKey(i, 42), i + 2001) == Some(i + 1), "cap32 overwrite survivor ${i}")
    }
    check(m32.size == 24, "cap32 size intact after tombstone reuse + overwrite")
    for (i in 0..16) {
        check(m32.get(CollidingKey(i, 42)) == Some(i + 1001), "cap32 verify reinsert ${i}")
    }
    for (i in 16..24) {
        check(m32.get(CollidingKey(i, 42)) == Some(i + 2001), "cap32 verify overwrite ${i}")
    }
}

// 2. Test H2 SWAR borrow false-positive immunity and full 64-bit hash rejection:
//    distinct hashCodes whose mixed hashes differ must never invoke K.== even if H2 tags collide
//    or sit next to a matching lane with value 0x01 (SWAR subtraction borrow edge case).
func testSwarFingerprintAndHashRejection(): Unit {
    let m = HashMap<CollidingKey, Int64>(256)
    // Insert 180 keys with distinct hashCodes
    for (i in 0..180) {
        m.add(CollidingKey(i, i * 131 + 17), i)
    }
    gEqCalls = 0
    // Look up 500 absent keys with distinct hashCodes not in the map
    for (i in 1000..1500) {
        check(m.get(CollidingKey(i, i * 131 + 17)).isNone(), "distinct hash miss ${i}")
        check(!m.contains(CollidingKey(i, i * 131 + 17)), "distinct hash contains miss ${i}")
    }
    check(gEqCalls == 0, "full 64-bit hashes[] must reject all H2/SWAR-borrow collisions without calling K.== (got ${gEqCalls})")
}

// 3. Heavy tombstone churn + same-capacity cleanup rehash + resize transitions
func testTombstoneChurnAndResize(): Unit {
    let m = HashMap<Int64, String>()
    // Grow through every power of 2: 8 -> 16 -> 32 -> 64 -> 128 -> 256 -> 512
    for (i in 0..380) {
        check(m.add(i, "v_${i}").isNone(), "grow add ${i}")
    }
    check(m.size == 380 && m.capacity == 512, "grew to cap=512")

    // Delete 300 entries leaving 80 live, then churn 20,000 insert/remove pairs
    for (i in 0..300) {
        check(m.remove(i) == Some("v_${i}"), "shrink-prep remove ${i}")
    }
    check(m.size == 80, "size == 80 before churn")
    var nextKey: Int64 = 1000
    var oldestKey: Int64 = 300
    var maxCap: Int64 = m.capacity
    for (_ in 0..20000) {
        check(m.add(nextKey, "k_${nextKey}").isNone(), "churn add ${nextKey}")
        nextKey++
        if (oldestKey < 380) {
            check(m.remove(oldestKey) == Some("v_${oldestKey}"), "churn remove orig ${oldestKey}")
            oldestKey++
        } else {
            let rmKey = nextKey - 81
            check(m.remove(rmKey) == Some("k_${rmKey}"), "churn remove rolling ${rmKey}")
        }
        if (m.capacity > maxCap) {
            maxCap = m.capacity
        }
    }
    check(m.size == 80, "churn final size == 80")
    check(maxCap <= 512, "same-cap rehash must keep capacity <= 512 under tombstone churn (saw ${maxCap})")
    for (k in (nextKey - 80)..nextKey) {
        check(m.get(k) == Some("k_${k}"), "churn survivor ${k}")
    }

    // Exercise removeIf + iterator.remove + modCount fail-fast
    let itBefore = m.iterator()
    m.removeIf { k, _ => (k & 1) == 0 }
    check(m.size == 40, "removeIf removed 40 even keys")
    var threw = false
    try {
        let _ = itBefore.next()
    } catch (_: ConcurrentModificationException) {
        threw = true
    }
    check(threw, "iterator throws ConcurrentModificationException after removeIf")

    let it = m.iterator()
    var removedByIter: Int64 = 0
    while (let Some((k, _)) <- it.next()) {
        if (k % 3 == 0) {
            let r = it.remove()
            check(r.isSome(), "iterator.remove returns Some")
            removedByIter++
        }
    }
    check(m.size == 40 - removedByIter, "size matches after iterator.remove")
}

// 4. EntryView lifecycle across absent, present, overwrite, delete, re-insert, resize & CME
func testEntryViewThorough(): Unit {
    let m = HashMap<String, Int64>()
    for (i in 0..40) {
        let k = "ev_key_${i}"
        let v = m.entryView(k)
        check(v.value.isNone(), "entryView absent ${i}")
        v.value = Some(i * 10)
        check(v.value == Some(i * 10) && m[k] == i * 10, "entryView insert ${i}")
        v.value = Some(i * 10 + 5)
        check(v.value == Some(i * 10 + 5) && m[k] == i * 10 + 5, "entryView update ${i}")
        if (i % 3 == 0) {
            v.value = None
            check(v.value.isNone() && !m.contains(k), "entryView remove ${i}")
            v.value = Some(i * 100)
            check(v.value == Some(i * 100) && m[k] == i * 100, "entryView reinsert ${i}")
        }
    }
    check(m.size == 40, "entryView final size == 40")

    let stale = m.entryView("ev_key_1")
    m.clear()
    var cme = false
    try {
        let _ = stale.value
    } catch (_: ConcurrentModificationException) {
        cme = true
    }
    check(cme, "entryView detects clear() CME")
}

// Helper to build a string of exact byte length `len` at a non-zero backing slice offset
func makeSlicedString(bytes: Array<Byte>, padLeft: Int64, padRight: Int64): String {
    let total = padLeft + bytes.size + padRight
    let buf = Array<Byte>(total, repeat: 0xAAu8)
    for (i in 0..padLeft) {
        buf[i] = UInt8(65 + (i % 26))
    }
    for (i in 0..bytes.size) {
        buf[padLeft + i] = bytes[i]
    }
    for (i in 0..padRight) {
        buf[padLeft + bytes.size + i] = UInt8(97 + (i % 26))
    }
    let full = unsafe { String.fromUtf8Unchecked(buf) }
    return full[padLeft..(padLeft + bytes.size)]
}

// 5. Exhaustive String.== / != / startsWith / endsWith across EVERY length 0..64 + 127..256,
//    non-zero slice offsets, differing at EVERY single byte position 0..len-1, and UTF-8.
func testStringEqualityExhaustive(): Unit {
    let lengths = ArrayList<Int64>()
    for (len in 0..=64) {
        lengths.add(len)
    }
    lengths.add(65)
    lengths.add(95)
    lengths.add(96)
    lengths.add(127)
    lengths.add(128)
    lengths.add(129)
    lengths.add(256)

    for (len in lengths) {
        let raw = Array<Byte>(len, { i => UInt8(48 + (i * 13 + 5) % 74) })
        // Distinct backing arrays and asymmetric padding to catch any OOB read or offset bug
        let s1 = makeSlicedString(raw, 0, 0)
        let s2 = makeSlicedString(raw, 3, 5)
        let s3 = makeSlicedString(raw, 17, 1)
        check(s1 == s2 && !(s1 != s2), "len=${len} equal s1==s2")
        check(s2 == s3 && s1 == s3, "len=${len} equal s2==s3")
        check(s1 == s1, "len=${len} reflexive")
        check(s1.startsWith(s2) && s1.endsWith(s2), "len=${len} startsWith/endsWith equal")

        // Differing length must never be equal
        let longer = s1 + "x"
        check(!(s1 == longer) && (s1 != longer), "len=${len} vs len+1")
        if (len > 0) {
            let shorter = s1[0..(len - 1)]
            check(!(s1 == shorter) && (s1 != shorter), "len=${len} vs len-1")
        }

        // Flip EVERY single byte position 0..len-1 and verify inequality!
        for (pos in 0..len) {
            let mutated = raw.clone()
            mutated[pos] = if (mutated[pos] == 120u8) { 121u8 } else { mutated[pos] + 1u8 }
            let m0 = makeSlicedString(mutated, 0, 0)
            let mOff = makeSlicedString(mutated, 5, 7)
            check(!(s1 == m0) && (s1 != m0), "len=${len} diff at pos=${pos} (offset 0)")
            check(!(s2 == mOff) && (s2 != mOff), "len=${len} diff at pos=${pos} (sliced)")
            check(!s1.startsWith(m0) && !s1.endsWith(m0), "len=${len} startsWith/endsWith diff pos=${pos}")
        }
    }

    // UTF-8 multibyte strings across 1..3, 4..7, 8..16, 17..31, 32..64 byte buckets
    let utf8Samples: Array<(String, String)> = [
        ("é", "è"),                                            // 2 B
        ("中", "文"),                                          // 3 B
        ("🙂", "🙃"),                                         // 4 B
        ("é🙂", "é🙃"),                                       // 6 B
        ("中文测试", "中文测验"),                              // 12 B
        ("hello世界🙂!", "hello世界🙃!"),                      // 16 B
        ("prefix_中文测试_🙂_tail", "prefix_中文测试_🙃_tail"), // 27 B
        ("0123456789abcdef中文测试🙂0123456789abcdef", "0123456789abcdef中文测试🙃0123456789abcdef") // 48 B
    ]
    for ((a, b) in utf8Samples) {
        let aCopy = unsafe { String.fromUtf8Unchecked(a.toArray().clone()) }
        check(a == aCopy && !(a != aCopy), "utf8 equal '${a}' (size=${a.size})")
        check(!(a == b) && (a != b), "utf8 not equal '${a}' vs '${b}' (size=${a.size})")
        check(a.startsWith(aCopy) && a.endsWith(aCopy), "utf8 startsWith/endsWith '${a}'")
    }
}

// 6. Compile-time `const` evaluation of String.== across every length bucket
const CONST_EQ_0: Bool = ("" == "") && !("" == "a")
const CONST_EQ_1: Bool = ("a" == "a") && !("a" == "b")
const CONST_EQ_2: Bool = ("ab" == "ab") && !("ab" == "ac")
const CONST_EQ_3: Bool = ("abc" == "abc") && !("abc" == "axc")
const CONST_EQ_4: Bool = ("abcd" == "abcd") && !("abcd" == "abce")
const CONST_EQ_7: Bool = ("abcdefg" == "abcdefg") && !("abcdefg" == "abcXefg")
const CONST_EQ_8: Bool = ("12345678" == "12345678") && !("12345678" == "12345679")
const CONST_EQ_12: Bool = ("1234567890ab" == "1234567890ab") && !("1234567890ab" == "1234567890ac")
const CONST_EQ_16: Bool = ("0123456789abcdef" == "0123456789abcdef") && !("0123456789abcdef" == "0123456789abcde0")
const CONST_EQ_20: Bool = ("0123456789abcdefghij" == "0123456789abcdefghij") && !("0123456789abcdefghij" == "0123456789abcXefghij")
const CONST_EQ_31: Bool = ("0123456789abcdefghijklmnopqrstu" == "0123456789abcdefghijklmnopqrstu") && !("0123456789abcdefghijklmnopqrstu" == "0123456789abcdefghijklmnopqrstv")
const CONST_EQ_32: Bool = ("0123456789abcdefghijklmnopqrstuv" == "0123456789abcdefghijklmnopqrstuv") && !("0123456789abcdefghijklmnopqrstuv" == "0123456789abcdefghijklmnopqrstuw")
const CONST_EQ_48: Bool = ("0123456789abcdef0123456789abcdef0123456789abcdef" == "0123456789abcdef0123456789abcdef0123456789abcdef") && !("0123456789abcdef0123456789abcdef0123456789abcdef" == "0123456789abcdef0123456789abcdef0123456789abcde0")
const CONST_EQ_64: Bool = ("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef" == "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef") && !("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef" == "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcde0")

func testConstStringEquality(): Unit {
    check(CONST_EQ_0, "const eq 0")
    check(CONST_EQ_1, "const eq 1")
    check(CONST_EQ_2, "const eq 2")
    check(CONST_EQ_3, "const eq 3")
    check(CONST_EQ_4, "const eq 4")
    check(CONST_EQ_7, "const eq 7")
    check(CONST_EQ_8, "const eq 8")
    check(CONST_EQ_12, "const eq 12")
    check(CONST_EQ_16, "const eq 16")
    check(CONST_EQ_20, "const eq 20")
    check(CONST_EQ_31, "const eq 31")
    check(CONST_EQ_32, "const eq 32")
    check(CONST_EQ_48, "const eq 48")
    check(CONST_EQ_64, "const eq 64")
}

main(): Int64 {
    testSwissGroupOverflowAndWrap()
    testSwarFingerprintAndHashRejection()
    testTombstoneChurnAndResize()
    testEntryViewThorough()
    testStringEqualityExhaustive()
    testConstStringEquality()
    println("TEST_PERF_010_HASHMAP_STRING PASS checks=${gChecks}")
    return 0
}
