/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 */

import std.collection.*
import std.collection.concurrent.*
import std.io.*
import std.objectpool.*
import std.sync.*

var totalChecks: Int64 = 0
var failedSections: Int64 = 0

func assertCond(ok: Bool, section: String, detail: String): Bool {
    totalChecks++
    if (!ok) {
        println("FAIL [${section}]: ${detail}")
        return false
    }
    return true
}

class PooledItem {
    var id: Int64
    var resets: Int64 = 0
    init(id: Int64) {
        this.id = id
    }
}

@When[arch == "x86_64" || arch == "aarch64" || arch == "arm"]
func runNativeAbqConcurrencyCheck(sec: String): Bool {
    var ok = true
    // Capacity 13 spans two 64-bit bit-packed state words (lanes 0..7 and 0..4)
    // so concurrent producers and consumers contend on adjacent bytes in the same AtomicUInt64!
    let q = ArrayBlockingQueue<Int64>(13)
    let producers = 4
    let consumers = 4
    let perProducer = 400
    let sumProduced = AtomicInt64(0)
    let sumConsumed = AtomicInt64(0)
    let countConsumed = AtomicInt64(0)

    let prodFuts = Array<Future<Unit>>(producers, {p =>
        spawn {
            for (i in 1..=perProducer) {
                let v = p * 10000 + i
                q.add(v)
                sumProduced.fetchAdd(v)
            }
        }
    })
    let consFuts = Array<Future<Unit>>(consumers, {_ =>
        spawn {
            for (_ in 0..perProducer) {
                let v = q.remove()
                sumConsumed.fetchAdd(v)
                countConsumed.fetchAdd(1)
            }
        }
    })
    for (f in prodFuts) {
        f.get()
    }
    for (f in consFuts) {
        f.get()
    }
    ok = assertCond(countConsumed.load() == producers * perProducer, sec, "mt countConsumed") && ok
    ok = assertCond(sumConsumed.load() == sumProduced.load(), sec, "mt sumConsumed==sumProduced") && ok
    ok = assertCond(q.size == 0 && (q.tryRemove() ?? -1) == -1, sec, "mt empty after drain") && ok
    return ok
}

@When[arch != "x86_64" && arch != "aarch64" && arch != "arm"]
func runNativeAbqConcurrencyCheck(_: String): Bool {
    return true
}

func testAbqBitpack(): Unit {
    let sec = "abq_bitpack"
    var ok = true

    // Test boundary capacities across 64-bit word edges: 1, 2, 7, 8, 9, 15, 16, 17
    let caps: Array<Int64> = [1, 2, 7, 8, 9, 15, 16, 17]
    for (cap in caps) {
        let q = ArrayBlockingQueue<Int64>(cap)
        ok = assertCond(q.capacity == cap && q.size == 0, sec, "init cap=${cap}") && ok
        ok = assertCond((q.peek() ?? -99) == -99, sec, "empty peek cap=${cap}") && ok
        ok = assertCond((q.tryRemove() ?? -99) == -99, sec, "empty tryRemove cap=${cap}") && ok

        // Run 5 full wrap-around rounds (exercises EVEN <-> ODD roundBit transitions in every lane 0..7!)
        var seq: Int64 = 1
        for (round in 0..5) {
            for (slot in 0..cap) {
                let v = seq
                seq++
                ok = assertCond(q.tryAdd(v), sec, "tryAdd cap=${cap} round=${round} slot=${slot}") && ok
            }
            ok = assertCond(!q.tryAdd(999999), sec, "full tryAdd false cap=${cap} round=${round}") && ok
            ok = assertCond(q.size == cap, sec, "full size cap=${cap} round=${round}") && ok
            let expectedHead = round * cap + 1
            ok = assertCond((q.peek() ?? -1) == expectedHead, sec, "peek head cap=${cap} round=${round}") && ok
            for (slot in 0..cap) {
                let want = round * cap + slot + 1
                let got = q.tryRemove() ?? -1
                ok = assertCond(got == want, sec, "tryRemove FIFO cap=${cap} round=${round} got=${got} want=${want}") && ok
            }
            ok = assertCond(q.size == 0 && (q.tryRemove() ?? -1) == -1, sec, "drained cap=${cap} round=${round}") && ok
        }
    }

    // Verify invalid capacity throws IllegalArgumentException
    var threwZero = false
    try {
        let _ = ArrayBlockingQueue<Int64>(0)
    } catch (_: IllegalArgumentException) {
        threwZero = true
    }
    ok = assertCond(threwZero, sec, "capacity 0 throws IllegalArgumentException") && ok

    ok = runNativeAbqConcurrencyCheck(sec) && ok

    if (ok) {
        println("PASS [${sec}]")
    } else {
        failedSections++
    }
}

func naiveFind(hay: String, pat: String, fromIdx: Int64): Int64 {
    if (pat.size == 0) {
        if (fromIdx < 0) { return 0 }
        if (fromIdx > hay.size) { return -1 }
        return fromIdx
    }
    let start = if (fromIdx < 0) { 0 } else { fromIdx }
    if (pat.size > hay.size || start > hay.size - pat.size) {
        return -1
    }
    for (i in start..=(hay.size - pat.size)) {
        if (hay[i..(i + pat.size)] == pat) {
            return i
        }
    }
    return -1
}

func naiveRFind(hay: String, pat: String, fromIdx: Int64): Int64 {
    if (pat.size == 0) {
        if (fromIdx > hay.size) { return -1 }
        return hay.size
    }
    let start = if (fromIdx < 0) { 0 } else { fromIdx }
    if (pat.size > hay.size || start > hay.size - pat.size) {
        return -1
    }
    var i = hay.size - pat.size
    while (i >= start) {
        if (hay[i..(i + pat.size)] == pat) {
            return i
        }
        i--
    }
    return -1
}

func testStringSubstrSplitReplace(): Unit {
    let sec = "string_substr_split_replace"
    var ok = true

    // 1. Adversarial long-prefix / long-suffix / interior-mismatch / periodic patterns
    let a2048 = "a" * 2048
    let patEnd = ("a" * 512) + "b"
    let patStart = "b" + ("a" * 512)
    let patMid = ("a" * 256) + "b" + ("a" * 256)
    ok = assertCond((a2048.indexOf(patEnd) ?? -1) == -1, sec, "absent patEnd") && ok
    ok = assertCond((a2048.indexOf(patStart) ?? -1) == -1, sec, "absent patStart") && ok
    ok = assertCond((a2048.indexOf(patMid) ?? -1) == -1, sec, "absent patMid") && ok

    let withMid = ("a" * 900) + patMid + ("a" * 400)
    ok = assertCond((withMid.indexOf(patMid) ?? -1) == 900, sec, "hit patMid at 900") && ok
    ok = assertCond((withMid.lastIndexOf(patMid) ?? -1) == 900, sec, "lastIndexOf patMid at 900") && ok

    let periodic = ("ab" * 1024) + "ac" + ("ab" * 200)
    let patPeriodic = ("ab" * 300) + "ac"
    let wantPeriodic = 2 * (1024 - 300)
    ok = assertCond((periodic.indexOf(patPeriodic) ?? -1) == wantPeriodic, sec, "periodic forward") && ok
    ok = assertCond((periodic.lastIndexOf(patPeriodic) ?? -1) == wantPeriodic, sec, "periodic backward") && ok

    // 2. Sliced string views (start > 0 and end < backing.size) to guard against OOB vector loads!
    let padded = "XXXX--alpha--beta--gamma--XXXX"
    let sliced = padded[4..(padded.size - 4)] // "--alpha--beta--gamma--"
    ok = assertCond((sliced.indexOf("alpha") ?? -1) == 2, sec, "sliced indexOf") && ok
    ok = assertCond((sliced.lastIndexOf("--") ?? -1) == sliced.size - 2, sec, "sliced lastIndexOf") && ok
    ok = assertCond(sliced.count("--") == 4, sec, "sliced count") && ok

    let spAll = sliced.split("--", removeEmpty: false)
    ok = assertCond(spAll.size == 5 && spAll[0] == "" && spAll[1] == "alpha" && spAll[3] == "gamma" && spAll[4] == "", sec, "sliced split keepEmpty") && ok
    let spRem = sliced.split("--", removeEmpty: true)
    ok = assertCond(spRem.size == 3 && spRem[0] == "alpha" && spRem[1] == "beta" && spRem[2] == "gamma", sec, "sliced split removeEmpty") && ok
    let spRem2 = sliced.split("--", 2, removeEmpty: true)
    ok = assertCond(spRem2.size == 2 && spRem2[0] == "alpha" && spRem2[1] == "beta--gamma--", sec, "sliced split maxSplits=2 truncated") && ok
    let spRemExact = "--a--b--".split("--", 2, removeEmpty: true)
    ok = assertCond(spRemExact.size == 2 && spRemExact[0] == "a" && spRemExact[1] == "b", sec, "split maxSplits==segCount strips trailing") && ok
    let spRemOne = "--a--".split("--", 1, removeEmpty: true)
    ok = assertCond(spRemOne.size == 1 && spRemOne[0] == "--a--", sec, "split maxSplits=1 non-empty returns [this]") && ok
    let spRemOnly = "----".split("--", 1, removeEmpty: true)
    ok = assertCond(spRemOnly.size == 0, sec, "split maxSplits=1 all-delim returns []") && ok

    // 3. > 32 segments spill path (exercises VArray<Int64, $32> -> doubling Array<Int64> grow fallback!)
    let sb = StringBuilder()
    for (k in 0..80) {
        if (k > 0) {
            sb.append("::")
        }
        sb.append("item_${k}")
    }
    let manyStr = sb.toString()
    let manyParts = manyStr.split("::")
    ok = assertCond(manyParts.size == 80 && manyParts[0] == "item_0" && manyParts[31] == "item_31" &&
        manyParts[32] == "item_32" && manyParts[79] == "item_79", sec, "split >32 stack-to-heap spill") && ok

    // LazySplit parity across > 32 segments and > 64 bytes
    let lazyParts = ArrayList<String>()
    for (part in manyStr.lazySplit("::")) {
        lazyParts.add(part)
    }
    ok = assertCond(lazyParts.size == 80 && lazyParts[32] == "item_32" && lazyParts[79] == "item_79", sec, "lazySplit >32 spill") && ok

    // Replace across > 32 matches (shrinking, same-size, growing, and 0-match identity)
    let repGrow = manyStr.replace("::", "<=>")
    ok = assertCond(repGrow.count("<=>") == 79 && repGrow.count("::") == 0, sec, "replace >32 grow") && ok
    let repBack = repGrow.replace("<=>", "::")
    ok = assertCond(repBack == manyStr, sec, "replace >32 round-trip") && ok
    let repEmpty = manyStr.replace("::", "")
    ok = assertCond(repEmpty.size == manyStr.size - 79 * 2, sec, "replace >32 to empty") && ok
    let repNone = manyStr.replace("NOT_PRESENT_XYZ", "!!!")
    ok = assertCond(repNone == manyStr, sec, "replace 0-match") && ok

    // Differential sweep on boundary haystack/pattern lengths around SIMD 32/64/128 edges
    let samples: Array<(String, String)> = [
        ("abracadabra", "abra"),
        ("aaaaaa", "aa"),
        ("xyz" * 45, "zxy"),
        (("0123456789abcdef" * 9) + "NEEDLE_32B_0123456789ABCDEFGHIJK!", "NEEDLE_32B_0123456789ABCDEFGHIJK!")
    ]
    for ((h, p) in samples) {
        for (st in [0, 1, h.size / 2, h.size]) {
            let gf = h.indexOf(p, st) ?? -1
            let wf = naiveFind(h, p, st)
            ok = assertCond(gf == wf, sec, "diff indexOf st=${st} gf=${gf} wf=${wf}") && ok
            let gb = h.lastIndexOf(p, st) ?? -1
            let wb = naiveRFind(h, p, st)
            ok = assertCond(gb == wb, sec, "diff lastIndexOf st=${st} gb=${gb} wb=${wb}") && ok
        }
    }

    if (ok) {
        println("PASS [${sec}]")
    } else {
        failedSections++
    }
}

func testWriterAndPrintDigits(): Unit {
    let sec = "writer_print_digits"
    var ok = true

    let baos = ByteBuffer()
    let sw = StringWriter(baos)

    let i64Specials: Array<Int64> = [
        Int64.Min, Int64.Min + 1, -1_000_000_000_000_000_000, -999_999_999,
        -100, -99, -10, -9, -1, 0, 1, 9, 10, 99, 100, 999_999_999,
        1_000_000_000_000_000_000, Int64.Max - 1, Int64.Max
    ]
    for (v in i64Specials) {
        baos.clear()
        sw.write(v)
        sw.flush()
        let got = String.fromUtf8(readToEnd(baos))
        let want = "${v}"
        ok = assertCond(got == want, sec, "StringWriter Int64 got='${got}' want='${want}'") && ok
    }

    let u64Specials: Array<UInt64> = [
        0u64, 1u64, 9u64, 10u64, 99u64, 100u64, 999_999_999u64,
        4_294_967_295u64, 4_294_967_296u64, 10_000_000_000_000_000_000u64,
        UInt64.Max - 1u64, UInt64.Max
    ]
    for (u in u64Specials) {
        baos.clear()
        sw.write(u)
        sw.flush()
        let got = String.fromUtf8(readToEnd(baos))
        let want = "${u}"
        ok = assertCond(got == want, sec, "StringWriter UInt64 got='${got}' want='${want}'") && ok
    }

    let f64Specials: Array<Float64> = [
        0.0, -0.0, 1.0, -1.0, 3.141592653589793, -273.15,
        0.0000004, 0.0000006, 0.0000015, 999999.9999999,
        1e15, -1e15, 1e30, -1e100, Float64.Inf, -Float64.Inf, Float64.NaN,
        Float64.fromBits(0xFFF8_0000_0000_0001u64) // negative NaN -> "nan"
    ]
    for (f in f64Specials) {
        baos.clear()
        sw.write(f)
        sw.flush()
        let got = String.fromUtf8(readToEnd(baos))
        let want = f.toString()
        ok = assertCond(got == want, sec, "StringWriter Float64 got='${got}' want='${want}'") && ok
    }

    // Verify Bool & Rune & mixed buffer-boundary flushes across > 8 KiB in StringWriter
    baos.clear()
    let expectedSb = StringBuilder()
    for (idx in 0..350) {
        let v = Int64(idx * 1234567 - 200000000)
        sw.write(v)
        sw.write(r':')
        sw.write((idx & 1) == 0)
        sw.writeln(UInt64(idx) * 9876543210123u64)
        expectedSb.append(v)
        expectedSb.append(r':')
        expectedSb.append((idx & 1) == 0)
        expectedSb.append(UInt64(idx) * 9876543210123u64)
        expectedSb.append(r'\n')
    }
    sw.flush()
    let bulkGot = String.fromUtf8(readToEnd(baos))
    ok = assertCond(bulkGot == expectedSb.toString(), sec, "StringWriter >8KiB multi-flush stream parity") && ok

    if (ok) {
        println("PASS [${sec}]")
    } else {
        failedSections++
    }
}

@When[arch == "x86_64" || arch == "aarch64" || arch == "arm"]
func runNativeObjectPoolConcurrencyCheck(sec: String): Bool {
    let created = AtomicInt64(0)
    let pool = ObjectPool<PooledItem>(
        { =>
            let id = created.fetchAdd(1)
            PooledItem(id)
        },
        resetFunc: Some({ item: PooledItem =>
            item.resets += 1
            item
        })
    )
    let workers = 8
    let iters = 300
    let okCount = AtomicInt64(0)
    let futs = Array<Future<Unit>>(workers, {_ =>
        spawn {
            let tid = Thread.currentThread.id
            if (tid >= 0) {
                for (_ in 0..iters) {
                    let obj = pool.get()
                    let prevResets = obj.resets
                    pool.put(obj)
                    if (prevResets >= 1 && obj.id >= 0) {
                        okCount.fetchAdd(1)
                    }
                }
            }
        }
    })
    for (f in futs) {
        f.get()
    }
    var ok = true
    ok = assertCond(okCount.load() == workers * iters, sec, "mt ObjectPool worker iterations") && ok
    // Reuse across 2400 get/put pairs across 8 threads must allocate far fewer than 2400 objects
    ok = assertCond(created.load() <= workers * 4, sec, "mt ObjectPool high reuse created=${created.load()}") && ok
    return ok
}

@When[arch != "x86_64" && arch != "aarch64" && arch != "arm"]
func runNativeObjectPoolConcurrencyCheck(_: String): Bool {
    return true
}

func testObjectPoolTid(): Unit {
    let sec = "objectpool_tid"
    var ok = true

    let mainId1 = Thread.currentThread.id
    let mainId2 = Thread.currentThread.id
    ok = assertCond(mainId1 >= 0 && mainId1 == mainId2, sec, "Thread.currentThread.id stable & non-negative") && ok

    let allocCount = AtomicInt64(0)
    let pool = ObjectPool<PooledItem>(
        { =>
            let next = allocCount.fetchAdd(1) + 1
            PooledItem(next)
        },
        resetFunc: Some({ item: PooledItem =>
            item.resets += 1
            item
        })
    )

    let a = pool.get()
    ok = assertCond(allocCount.load() == 1 && a.id == 1 && a.resets == 1, sec, "first get allocates & resets") && ok
    pool.put(a)
    let b = pool.get()
    ok = assertCond(allocCount.load() == 1 && b.id == 1 && b.resets == 2, sec, "same CJThread reuses pooled object without new alloc") && ok
    let c = pool.get()
    ok = assertCond(allocCount.load() == 2 && c.id == 2 && c.resets == 1, sec, "second live get allocates second object") && ok
    pool.put(b)
    pool.put(c)

    ok = runNativeObjectPoolConcurrencyCheck(sec) && ok

    if (ok) {
        println("PASS [${sec}]")
    } else {
        failedSections++
    }
}

main(): Int64 {
    testAbqBitpack()
    testStringSubstrSplitReplace()
    testWriterAndPrintDigits()
    testObjectPoolTid()
    println("SUMMARY checks=${totalChecks} failed_sections=${failedSections}")
    return if (failedSections == 0) { 0 } else { 1 }
}
