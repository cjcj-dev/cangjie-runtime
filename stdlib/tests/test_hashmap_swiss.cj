/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 */

import std.collection.*

func check(cond: Bool, msg: String): Unit {
    if (!cond) {
        throw Exception("ASSERTION FAILED: ${msg}")
    }
}

class ZeroHashKey <: Hashable & Equatable<ZeroHashKey> {
    let id: Int64

    init(id: Int64) {
        this.id = id
    }

    public func hashCode(): Int64 {
        return 0
    }

    public operator func ==(other: ZeroHashKey): Bool {
        return this.id == other.id
    }

    public operator func !=(other: ZeroHashKey): Bool {
        return this.id != other.id
    }
}

class PayloadObj {
    let tag: String
    let num: Int64
    init(tag: String, num: Int64) {
        this.tag = tag
        this.num = num
    }
}

func testBasicAndBoundaryCapacities(): Unit {
    // Empty, cap=0, cap=1, group boundaries 7, 8, 14, 15, 16
    let mEmpty = HashMap<Int64, String>()
    check(mEmpty.size == 0 && mEmpty.isEmpty(), "empty map size/isEmpty")
    check(mEmpty.get(1).isNone(), "empty get")
    check(!mEmpty.contains(1), "empty contains")
    check(mEmpty.remove(1).isNone(), "empty remove")
    check(mEmpty.toArray().size == 0, "empty toArray")
    check(mEmpty.keys().toArray().size == 0, "empty keys toArray")
    check(mEmpty.values().toArray().size == 0, "empty values toArray")
    check(mEmpty.toString() == "[]", "empty toString")
    var iterCount = 0
    for ((_, _) in mEmpty) {
        iterCount++
    }
    check(iterCount == 0, "empty iterator")

    var threwNone = false
    try {
        let _ = mEmpty[42]
    } catch (_: NoneValueException) {
        threwNone = true
    }
    check(threwNone, "empty [] throws NoneValueException")

    var threwNegCap = false
    try {
        let _ = HashMap<Int64, Int64>(-1)
    } catch (_: IllegalArgumentException) {
        threwNegCap = true
    }
    check(threwNegCap, "negative capacity throws IllegalArgumentException")

    var threwNegSize = false
    try {
        let _ = HashMap<Int64, Int64>(-1, {i => (i, i)})
    } catch (_: IllegalArgumentException) {
        threwNegSize = true
    }
    check(threwNegSize, "negative size throws IllegalArgumentException")

    for (cap in [0, 1, 2, 7, 8, 14, 15, 16, 32, 10000]) {
        let m = HashMap<Int64, Int64>(cap)
        check(m.isEmpty(), "cap=${cap} starts empty")
        for (i in 0..(cap + 5)) {
            check(m.add(i, i * 10).isNone(), "cap=${cap} add ${i}")
        }
        check(m.size == cap + 5, "cap=${cap} size")
        for (i in 0..(cap + 5)) {
            check(m.get(i) == Some(i * 10), "cap=${cap} get ${i}")
            check(m[i] == i * 10, "cap=${cap} [] ${i}")
        }
    }

    // Collection, Array, initElement constructors
    let arrPairs: Array<(Int64, String)> = [(1, "a"), (2, "b"), (3, "c"), (2, "B")]
    let mFromArr = HashMap<Int64, String>(arrPairs)
    check(mFromArr.size == 3 && mFromArr[2] == "B", "init(Array) deduplication")

    let listPairs = ArrayList<(Int64, String)>(arrPairs)
    let mFromCol = HashMap<Int64, String>(listPairs)
    check(mFromCol == mFromArr && !(mFromCol != mFromArr), "init(Collection) == init(Array)")

    let mFromFn = HashMap<Int64, Int64>(10, {i => (i, i * i)})
    check(mFromFn.size == 10 && mFromFn[9] == 81, "init(size, fn)")
}

func testCrudEntryViewAndViews(): Unit {
    let m = HashMap<String, Int64>()
    check(m.add("a", 1).isNone(), "add new")
    check(m.add("a", 2) == Some(1), "add overwrite")
    check(m.addIfAbsent("a", 99) == Some(2), "addIfAbsent present")
    check(m["a"] == 2, "addIfAbsent keeps old")
    check(m.addIfAbsent("b", 10).isNone(), "addIfAbsent absent")
    check(m["b"] == 10, "addIfAbsent inserted")
    check(m.replace("missing", 5).isNone(), "replace absent")
    check(m.replace("b", 20) == Some(10), "replace present")
    check(m["b"] == 20, "replace updated")

    m["c"] = 30
    check(m.contains("c") && m.contains(all: ["a", "b", "c"]) && !m.contains(all: ["a", "z"]), "contains/all")

    // entryView absent -> none -> insert -> update -> remove -> re-insert
    let vAbs = m.entryView("d")
    check(vAbs.key == "d" && vAbs.value.isNone(), "entryView absent initial")
    vAbs.value = None
    check(vAbs.value.isNone() && !m.contains("d"), "entryView absent set None")
    vAbs.value = Some(40)
    check(vAbs.value == Some(40) && m["d"] == 40 && m.size == 4, "entryView insert")
    vAbs.value = Some(41)
    check(vAbs.value == Some(41) && m["d"] == 41 && m.size == 4, "entryView update")
    vAbs.value = None
    check(vAbs.value.isNone() && !m.contains("d") && m.size == 3, "entryView remove")
    vAbs.value = Some(42)
    check(vAbs.value == Some(42) && m["d"] == 42 && m.size == 4, "entryView re-insert")

    // entryView concurrent modification detection
    let vLive = m.entryView("a")
    check(vLive.value == Some(2), "entryView present read")
    m["e"] = 50
    var threwCme = false
    try {
        let _ = vLive.value
    } catch (_: ConcurrentModificationException) {
        threwCme = true
    }
    check(threwCme, "entryView detects ConcurrentModificationException on get")

    var threwCmeSet = false
    try {
        vLive.value = Some(99)
    } catch (_: ConcurrentModificationException) {
        threwCmeSet = true
    }
    check(threwCmeSet, "entryView detects ConcurrentModificationException on set")

    // keys() / values() views
    let ks = m.keys()
    let vs = m.values()
    check(ks.size == 5 && !ks.isEmpty() && ks.contains("e") && !ks.contains("nope"), "keys view")
    check(vs.size == 5 && !vs.isEmpty(), "values view")
    check(ks.toArray().size == 5 && vs.toArray().size == 5, "keys/values toArray")
    var sumV: Int64 = 0
    for (v in vs) {
        sumV += v
    }
    check(sumV == 2 + 20 + 30 + 42 + 50, "values iterator sum")

    // clone independence
    let cloned = m.clone()
    check(cloned == m, "clone equals original")
    cloned["f"] = 60
    cloned.remove("a")
    check(cloned != m && m.contains("a") && !m.contains("f"), "clone independence")

    // remove(all:) and clear()
    cloned.remove(all: ["b", "c", "nonexistent"])
    check(cloned.size == 3 && !cloned.contains("b") && !cloned.contains("c"), "remove(all:)")
    cloned.clear()
    check(cloned.size == 0 && cloned.isEmpty() && !cloned.contains("d"), "clear()")
    cloned["reused"] = 777
    check(cloned.size == 1 && cloned["reused"] == 777, "reuse after clear")

    // toString non-empty
    let single = HashMap<Int64, Int64>([(1, 2)])
    check(single.toString() == "[(1, 2)]", "single toString")
}

func testIteratorAndRemoveIf(): Unit {
    let m = HashMap<Int64, Int64>()
    for (i in 0..50) {
        m.add(i, i * 2)
    }
    let it = m.iterator()
    var removedCount = 0
    var seenCount = 0
    while (let Some((k, v)) <- it.next()) {
        seenCount++
        check(v == k * 2, "iterator kv match")
        if (k % 2 == 0) {
            let r = it.remove()
            match (r) {
                case Some((rk, rv)) => check(rk == k && rv == v, "iterator.remove returns pair")
                case None => check(false, "iterator.remove returned None")
            }
            // Double remove must return None
            check(it.remove().isNone(), "double iterator.remove returns None")
            removedCount++
        }
    }
    check(seenCount == 50 && removedCount == 25 && m.size == 25, "iterator remove counts")
    for (i in 0..50) {
        check(m.contains(i) == (i % 2 != 0), "post iterator.remove membership")
    }

    // Concurrent modification during iteration
    let it2 = m.iterator()
    check(it2.next().isSome(), "it2 first step")
    m.add(999, 1998)
    var threw = false
    try {
        let _ = it2.next()
    } catch (_: ConcurrentModificationException) {
        threw = true
    }
    check(threw, "iterator detects concurrent add")

    // removeIf normal + CME check
    m.removeIf { k, _ => k > 30 }
    for ((k, _) in m) {
        check(k <= 30, "removeIf removed k > 30")
    }
    var threwRemoveIf = false
    try {
        m.removeIf { _, _ =>
            m.add(5000, 1)
            false
        }
    } catch (_: ConcurrentModificationException) {
        threwRemoveIf = true
    }
    check(threwRemoveIf, "removeIf detects concurrent modification in predicate")
}

func testFunctionalHelpers(): Unit {
    let m = HashMap<Int64, Int64>()
    for (i in 1..=10) {
        m.add(i, i * 3)
    }
    let mv1 = m.mapValues { k, v => k + v }
    check(mv1.size == 10 && mv1[5] == 20, "mapValues(k, v)")
    let mv2 = m.mapValues { v => v + 1 }
    check(mv2.size == 10 && mv2[5] == 16, "mapValues(v)")
    let flt = m.filter { k, _ => k % 2 == 0 }
    check(flt.size == 5 && flt.contains(2) && !flt.contains(3), "filter")
    let sumBox: Array<Int64> = [0]
    m.forEach { _, v => sumBox[0] += v }
    check(sumBox[0] == 165, "forEach")
    check(m.all { k, v => v == k * 3 }, "all true")
    check(!m.all { k, _ => k < 5 }, "all false")
    check(m.any { k, _ => k == 7 }, "any true")
    check(!m.any { k, _ => k == 99 }, "any false")
    check(m.none { k, _ => k > 100 }, "none true")
    check(!m.none { k, _ => k == 1 }, "none false")
    check(m.fold(0) { acc, _, v => acc + v } == 165, "fold")
    check(m.reduce { a, b => a + b } == Some(165), "reduce")
    check(HashMap<Int64, Int64>().reduce { a, b => a + b }.isNone(), "empty reduce")
}

func testAdversarialCollisions(): Unit {
    let m = HashMap<ZeroHashKey, Int64>()
    let n = 2000
    for (i in 0..n) {
        check(m.add(ZeroHashKey(i), i * 7).isNone(), "collision add ${i}")
    }
    check(m.size == n, "collision size == 2000")
    for (i in 0..n) {
        check(m.get(ZeroHashKey(i)) == Some(i * 7), "collision get ${i}")
    }
    check(m.get(ZeroHashKey(n + 1)).isNone(), "collision miss")

    // Remove all even keys
    for (i in 0..n where i % 2 == 0) {
        check(m.remove(ZeroHashKey(i)) == Some(i * 7), "collision remove ${i}")
    }
    check(m.size == n / 2, "collision size after even remove")
    for (i in 0..n) {
        if (i % 2 == 0) {
            check(!m.contains(ZeroHashKey(i)), "collision removed absent ${i}")
        } else {
            check(m.get(ZeroHashKey(i)) == Some(i * 7), "collision odd intact ${i}")
        }
    }
    // Re-insert 500 keys
    for (i in 0..500) {
        check(m.add(ZeroHashKey(i * 2), i * 11).isNone(), "collision reinsert ${i}")
    }
    check(m.size == n / 2 + 500, "collision size after reinsert")
    for (i in 0..500) {
        check(m.get(ZeroHashKey(i * 2)) == Some(i * 11), "collision verify reinsert ${i}")
    }
}

func testTombstoneThrashing(): Unit {
    let m = HashMap<Int64, Int64>()
    let window: Int64 = 100
    for (i in 0..window) {
        m.add(i, i)
    }
    let initialCap = m.capacity
    var maxCapSeen = initialCap
    // 100,000 insert + remove cycles keeping live size strictly == 100
    for (i in window..(window + 100000)) {
        let oldKey = i - window
        check(m.remove(oldKey) == Some(oldKey), "thrash remove ${oldKey}")
        check(m.add(i, i).isNone(), "thrash add ${i}")
        if (m.capacity > maxCapSeen) {
            maxCapSeen = m.capacity
        }
    }
    check(m.size == window, "thrash final size == 100")
    // Capacity must stay strictly bounded (<= 256 for 100 live items!)
    check(maxCapSeen <= 512, "thrash capacity bounded (saw ${maxCapSeen})")
    for (i in 100000..(100000 + window)) {
        check(m.get(i) == Some(i), "thrash final lookup ${i}")
    }
    check(m.get(0).isNone() && m.get(99999).isNone(), "thrash evicted keys absent")
}

func testStridedKeysAndAnyValues(): Unit {
    for (stride in [64, 4096]) {
        let m = HashMap<Int64, Int64>()
        for (k in 0..5000) {
            m.add(k * stride, k)
        }
        check(m.size == 5000, "stride ${stride} size")
        for (k in 0..5000) {
            check(m.get(k * stride) == Some(k), "stride ${stride} get ${k}")
        }
        check(m.get(5000 * stride).isNone(), "stride ${stride} miss")
    }

    // String keys + Any / class values (FileSystem1 / tagcloud pattern)
    let anyMap = HashMap<String, Any>()
    for (i in 0..200) {
        anyMap["file-${i}"] = PayloadObj("tag-${i}", i)
    }
    check(anyMap.size == 200, "anyMap size")
    for (i in 0..200) {
        let obj = (anyMap["file-${i}"] as PayloadObj).getOrThrow()
        check(obj.num == i && obj.tag == "tag-${i}", "anyMap payload ${i}")
    }
    for (i in 0..100) {
        check(anyMap.remove("file-${i}").isSome(), "anyMap remove ${i}")
    }
    check(anyMap.size == 100, "anyMap size after remove")
    anyMap.reserve(500)
    check(anyMap.capacity >= 500, "reserve grew capacity")
    for (i in 100..200) {
        let obj = (anyMap["file-${i}"] as PayloadObj).getOrThrow()
        check(obj.num == i, "anyMap post-reserve payload ${i}")
    }
}

func testHashSetComplete(): Unit {
    let s = HashSet<Int64>()
    check(s.isEmpty() && s.size == 0, "empty HashSet")
    for (i in 1..=20) {
        check(s.add(i), "HashSet add ${i}")
    }
    check(!s.add(5), "HashSet duplicate add returns false")
    check(s.size == 20 && s.contains(10) && !s.contains(99), "HashSet contains")

    // All functional methods updated in hash_set.cj
    let doubled = s.map { x => x * 2 }
    check(doubled.size == 20 && doubled.contains(40) && !doubled.contains(1), "HashSet.map")

    let evens = s.filter { x => x % 2 == 0 }
    check(evens.size == 10 && evens.contains(2) && !evens.contains(3), "HashSet.filter")

    let fmapped = s.filterMap<Int64> { x: Int64 => if (x <= 5) { Some(x * 100) } else { None } }
    check(fmapped.size == 5 && fmapped.contains(500) && !fmapped.contains(600), "HashSet.filterMap")

    let sumBox: Array<Int64> = [0]
    s.forEach { x => sumBox[0] += x }
    check(sumBox[0] == 210, "HashSet.forEach")

    check(s.all { x => x >= 1 && x <= 20 }, "HashSet.all true")
    check(!s.all { x => x < 10 }, "HashSet.all false")
    check(s.any { x => x == 15 }, "HashSet.any true")
    check(!s.any { x => x == 99 }, "HashSet.any false")
    check(s.none { x => x > 100 }, "HashSet.none true")
    check(!s.none { x => x == 1 }, "HashSet.none false")
    check(s.fold(0) { acc, x => acc + x } == 210, "HashSet.fold")
    check(s.reduce { a, b => a + b } == Some(210), "HashSet.reduce")
    check(HashSet<Int64>().reduce { a, b => a + b }.isNone(), "empty HashSet.reduce")

    // Set operations, retain, remove, clone, init(Array)
    let s2 = HashSet<Int64>([15, 16, 17, 18, 19, 20, 21, 22])
    let inter = s & s2
    let union = s | s2
    let diff = s - s2
    check(inter.size == 6 && union.size == 22 && diff.size == 14, "HashSet & | -")
    check(inter.subsetOf(s) && inter.subsetOf(s2), "HashSet.subsetOf")

    let cloned = s.clone()
    check(cloned == s, "HashSet.clone ==")
    cloned.retain(all: s2)
    check(cloned == inter, "HashSet.retain")
    check(cloned.remove(15) && !cloned.remove(15), "HashSet.remove")
    cloned.clear()
    check(cloned.isEmpty(), "HashSet.clear")
}

struct CustomHashKey <: Hashable & Equatable<CustomHashKey> {
    public let id: Int64
    public let hc: Int64
    public init(id: Int64, hc: Int64) {
        this.id = id
        this.hc = hc
    }
    public func hashCode(): Int64 {
        return hc
    }
    public operator func ==(rhs: CustomHashKey): Bool {
        return this.id == rhs.id
    }
    public operator func !=(rhs: CustomHashKey): Bool {
        return this.id != rhs.id
    }
}

class LyingSizeCollection <: Collection<Int64> {
    private let items: Array<Int64>
    private let reportedSize: Int64
    public init(items: Array<Int64>, reportedSize: Int64) {
        this.items = items
        this.reportedSize = reportedSize
    }
    public prop size: Int64 {
        get() { reportedSize }
    }
    public func isEmpty(): Bool {
        reportedSize == 0
    }
    public func iterator(): Iterator<Int64> {
        items.iterator()
    }
}

class ReentrantMutKey <: Hashable & Equatable<ReentrantMutKey> {
    public let id: Int64
    public let hc: Int64
    public var onEq: ?(() -> Unit)
    public init(id: Int64, hc: Int64, onEq!: ?(() -> Unit) = None) {
        this.id = id
        this.hc = hc
        this.onEq = onEq
    }
    public func hashCode(): Int64 {
        return hc
    }
    public operator func ==(rhs: ReentrantMutKey): Bool {
        match (onEq) {
            case Some(cb) =>
                onEq = None
                cb()
            case None => ()
        }
        return this.id == rhs.id
    }
    public operator func !=(rhs: ReentrantMutKey): Bool {
        return !(this == rhs)
    }
}

func testWrapAroundClusterRemoval(): Unit {
    // cap=8: hc=3 -> home=6 (cap-2), hc=8 -> home=7 (cap-1), hc=5 -> home=0
    // Test remove() at every position of a cluster wrapping across slots 6 -> 7 -> 0 -> 1 -> 2 -> 3
    let keys8 = [
        CustomHashKey(1, 3), CustomHashKey(2, 3),
        CustomHashKey(3, 8), CustomHashKey(4, 8),
        CustomHashKey(5, 5), CustomHashKey(6, 5)
    ]
    for (delIdx in 0..keys8.size) {
        let m = HashMap<CustomHashKey, Int64>(6)
        check(m.capacity == 8, "wrap8 capacity")
        for (i in 0..keys8.size) {
            m.add(keys8[i], (i + 1) * 10)
        }
        check(m.remove(keys8[delIdx]) == Some((delIdx + 1) * 10), "wrap8 remove ${delIdx}")
        check(m.size == keys8.size - 1, "wrap8 size after remove ${delIdx}")
        check(m.get(keys8[delIdx]).isNone(), "wrap8 deleted key gone ${delIdx}")
        for (i in 0..keys8.size) {
            if (i != delIdx) {
                check(m.get(keys8[i]) == Some((i + 1) * 10), "wrap8 survivor ${i} after del ${delIdx}")
            }
        }
    }

    // cap=16: hc=16 -> home=14 (cap-2), hc=8 -> home=15 (cap-1), hc=13 -> home=0
    let keys16 = ArrayList<CustomHashKey>()
    for (i in 0..4) { keys16.add(CustomHashKey(100 + i, 16)) }
    for (i in 0..4) { keys16.add(CustomHashKey(200 + i, 8)) }
    for (i in 0..4) { keys16.add(CustomHashKey(300 + i, 13)) }
    let m16 = HashMap<CustomHashKey, Int64>(12)
    check(m16.capacity == 16, "wrap16 capacity")
    for (i in 0..keys16.size) {
        m16.add(keys16[i], i + 1)
    }
    // removeIf removing even indices across the wrapped cluster
    m16.removeIf { k, _ => k.id % 2 == 0 }
    check(m16.size == 6, "wrap16 removeIf size")
    for (i in 0..keys16.size) {
        if (keys16[i].id % 2 == 0) {
            check(m16.get(keys16[i]).isNone(), "wrap16 removeIf deleted ${i}")
        } else {
            check(m16.get(keys16[i]) == Some(i + 1), "wrap16 removeIf survivor ${i}")
        }
    }

    // HashMapIterator.remove() across wrapped cluster (first, last, double remove, remove before next, remove all)
    let mi = HashMap<CustomHashKey, Int64>(6)
    for (i in 0..keys8.size) {
        mi.add(keys8[i], i + 1)
    }
    let it = mi.iterator()
    check(it.remove().isNone(), "wrap iter remove before next")
    var removedCount = 0
    let seen = HashSet<Int64>()
    while (let Some((k, v)) <- it.next()) {
        check(!seen.contains(k.id), "wrap iter no duplicate ${k.id}")
        seen.add(k.id)
        let r1 = it.remove()
        check(r1.isSome(), "wrap iter remove ${k.id}")
        check(it.remove().isNone(), "wrap iter double remove ${k.id}")
        removedCount++
        check(v > 0, "wrap iter positive val")
    }
    check(removedCount == keys8.size && mi.isEmpty(), "wrap iter removed all")
}

func testAddAllRehashCME(): Unit {
    // Case A: need > threshold with all-duplicate keys
    let m = HashMap<Int64, Int64>()
    m.add(1, 10)
    m.add(2, 20)
    m.add(3, 30)
    let ev = m.entryView(1)
    let it = m.iterator()
    m.add(all: [(1, 100), (2, 200), (3, 300), (1, 101), (2, 201), (3, 301), (1, 102)])
    check(m.size == 3 && m[1] == 102 && m[2] == 201 && m[3] == 301, "addAll dup values")
    var evCme = false
    try { let _ = ev.value } catch (_: ConcurrentModificationException) { evCme = true }
    check(evCme, "P0-1 entryView CME after add(all:) rehash with duplicate keys")
    var itCme = false
    try { let _ = it.next() } catch (_: ConcurrentModificationException) { itCme = true }
    check(itCme, "P0-1 iterator CME after add(all:) rehash with duplicate keys")

    // Case B: count + need > threshold when need <= threshold
    let m2 = HashMap<Int64, Int64>()
    for (i in 1..=5) { m2.add(i, i) }
    check(m2.capacity == 8, "addAll caseB cap=8")
    let ev2 = m2.entryView(2)
    let it2 = m2.iterator()
    m2.add(all: [(1, 11), (2, 22), (3, 33)])
    check(m2.capacity >= 16, "addAll caseB pre-resized on count+need > threshold")
    var ev2Cme = false
    try { let _ = ev2.value } catch (_: ConcurrentModificationException) { ev2Cme = true }
    check(ev2Cme, "P0-1 caseB entryView CME")
    var it2Cme = false
    try { let _ = it2.next() } catch (_: ConcurrentModificationException) { it2Cme = true }
    check(it2Cme, "P0-1 caseB iterator CME")
}

func testPutWithoutResizeOverflowAndEmpty(): Unit {
    // Case A: mapValues callback inserts into `this` without resizing `this`, overflowing newMap's initial capacity
    let m = HashMap<Int64, Int64>(12)
    check(m.capacity == 16, "mapValues source cap=16")
    m.add(1, 10)
    m.add(2, 20)
    let injected: Array<Bool> = [false]
    let mapped = m.mapValues<Int64> { _, v =>
        if (!injected[0]) {
            injected[0] = true
            for (k in 100..109) {
                m.add(k, k)
            }
        }
        v * 2
    }
    check(mapped.size >= 2 && mapped[1] == 20 && mapped[2] == 40, "P0-2 mapValues overflow safe")

    // Case B: filter callback inserts into `this` without resizing `this`, overflowing newMap's initial capacity
    let m2 = HashMap<Int64, Int64>(12)
    m2.add(1, 10)
    m2.add(2, 20)
    let injected2: Array<Bool> = [false]
    let filtered = m2.filter { _, _ =>
        if (!injected2[0]) {
            injected2[0] = true
            for (k in 200..209) {
                m2.add(k, k)
            }
        }
        true
    }
    check(filtered.size >= 2 && filtered[1] == 10 && filtered[2] == 20, "P0-2 filter overflow safe")

    // Case C: HashSet(Collection) with under-reporting Collection (size == 0 yielding 20 items)
    let lying0 = LyingSizeCollection(Array<Int64>(20, { i => i + 1 }), 0)
    let hs0 = HashSet<Int64>(lying0)
    check(hs0.size == 20, "P0-2 HashSet(lying size=0) size")
    for (i in 1..=20) {
        check(hs0.contains(i), "P0-2 HashSet(lying size=0) contains ${i}")
    }

    // Case D: HashSet(Collection) with small under-reported size (size == 1 yielding 20 items)
    let lying1 = LyingSizeCollection(Array<Int64>(20, { i => i + 100 }), 1)
    let hs1 = HashSet<Int64>(lying1)
    check(hs1.size == 20, "P0-2 HashSet(lying size=1) size")
    for (i in 100..120) {
        check(hs1.contains(i), "P0-2 HashSet(lying size=1) contains ${i}")
    }
}

func testReentrantInPlaceUpdateFreshReads(): Unit {
    // Case A: tryHomeSwapInsert must NOT roll back an in-place replace made during colliding K.==
    let m = HashMap<ReentrantMutKey, Int64>()
    let k1 = ReentrantMutKey(1, 77)
    m.add(k1, 100)
    let k2 = ReentrantMutKey(2, 77, onEq: Some({ =>
        let _ = m.replace(ReentrantMutKey(1, 77), 999)
    }))
    check(m.add(k2, 200).isNone(), "P0-3 colliding add returns None")
    check(m.get(ReentrantMutKey(1, 77)) == Some(999), "P0-3 tryHomeSwapInsert preserved in-place replace")
    check(m.get(ReentrantMutKey(2, 77)) == Some(200), "P0-3 tryHomeSwapInsert inserted k2")

    // Case B: add() hit path returns fresh value after in-place replace in ==
    let k1Add = ReentrantMutKey(1, 77, onEq: Some({ =>
        let _ = m.replace(ReentrantMutKey(1, 77), 888)
    }))
    check(m.add(k1Add, 300) == Some(888), "P0-3 add hit returns fresh value")
    check(m.get(ReentrantMutKey(1, 77)) == Some(300), "P0-3 add hit stored new value")

    // Case C: addIfAbsent() hit path returns fresh value after in-place replace in ==
    let k1Aia = ReentrantMutKey(1, 77, onEq: Some({ =>
        let _ = m.replace(ReentrantMutKey(1, 77), 777)
    }))
    check(m.addIfAbsent(k1Aia, 400) == Some(777), "P0-3 addIfAbsent hit returns fresh value")

    // Case D: replace() hit path returns fresh value after in-place replace in ==
    let k1Rep = ReentrantMutKey(1, 77, onEq: Some({ =>
        let _ = m.replace(ReentrantMutKey(1, 77), 666)
    }))
    check(m.replace(k1Rep, 500) == Some(666), "P0-3 replace hit returns fresh value")
    check(m.get(ReentrantMutKey(1, 77)) == Some(500), "P0-3 replace stored new value")

    // Case E: remove() hit path returns fresh value after in-place replace in ==
    let k1Rem = ReentrantMutKey(1, 77, onEq: Some({ =>
        let _ = m.replace(ReentrantMutKey(1, 77), 555)
    }))
    check(m.remove(k1Rem) == Some(555), "P0-3 remove hit returns fresh value")
    check(!m.contains(ReentrantMutKey(1, 77)), "P0-3 removed key gone")
}

func testIteratorRemoveAfterExhaustion(): Unit {
    let m = HashMap<Int64, Int64>([(1, 10), (2, 20), (3, 30)])
    let it = m.iterator()
    check(it.remove().isNone(), "P1-1 remove before first next returns None")
    var count = 0
    while (let Some(_) <- it.next()) {
        count++
    }
    check(count == 3, "P1-1 iterated 3 elements")
    check(it.next().isNone(), "P1-1 extra next is None")
    check(it.remove().isNone(), "P1-1 remove after exhaustion returns None")
    check(m.size == 3 && m[1] == 10 && m[2] == 20 && m[3] == 30, "P1-1 map untouched after exhausted remove")
}

func testFingerprintAndLongProbes(): Unit {
    // Both hashes mix to bucket 1023 at capacity 1024 and differ only in bit 40.
    // A fingerprint match alone must not invoke user equality.
    let m = HashMap<ReentrantMutKey, Int64>(700)
    let first = ReentrantMutKey(0, 37396)
    m.add(first, 0)
    let alias = ReentrantMutKey(1, -3995604361252417260, onEq: Some({ => throw Exception("unexpected equality") }))
    check(m.get(alias).isNone(), "different full hashes")
    m.add(alias, 1)
    alias.onEq = None
    for (i in 2..600) {
        m.add(ReentrantMutKey(i, 37396), i)
    }
    // The cluster wraps and exceeds the largest distance that fits in one byte.
    check(m.remove(first) == Some(0), "long probe head")
    check(m.remove(alias) == Some(1), "long probe alias")
    let it = m.iterator()
    let seen = Array<Bool>(600, repeat: false)
    while (let Some((k, v)) <- it.next()) {
        check(!seen[v] && k.id == v, "long probe duplicate")
        seen[v] = true
        if (v % 3 == 0) {
            check(it.remove().getOrThrow()[1] == v, "remove from long cluster")
        }
    }
    let copy = m.clone()
    for (i in 2..600) {
        let key = ReentrantMutKey(i, 37396)
        check(seen[i] && m.contains(key) == (i % 3 != 0), "long probe survivor")
        if (i % 3 == 0) {
            copy.entryView(key).value = Some(i)
        }
    }
    check(copy.size == 598 && m.size == 399, "independent holes after clone")
    m.reserve(2000)
    for (i in 2..600) {
        let key = ReentrantMutKey(i, 37396)
        check(copy.get(key) == Some(i) && m.contains(key) == (i % 3 != 0), "rehash with holes")
    }
}

func testViewVersions(): Unit {
    let m = HashMap<Int64, Int64>([(1, 10)])
    let keys: EquatableCollection<Int64> = m.keys()
    let values = m.values()
    let keyIt = keys.iterator()
    let valueIt = values.iterator()
    let it = m.iterator()
    let entry = m.entryView(1)
    m.reserve(1)
    m[1] = 99
    check(it.next().getOrThrow()[1] == 99 && valueIt.next() == Some(99), "overwrite keeps iterators live")
    check(keyIt.next() == Some(1) && entry.value == Some(99), "overwrite keeps views live")
    m.reserve(10000)
    var caught = 0
    try { let _ = it.remove() } catch (_: ConcurrentModificationException) { caught++ }
    try { let _ = keyIt.next() } catch (_: ConcurrentModificationException) { caught++ }
    try { let _ = valueIt.next() } catch (_: ConcurrentModificationException) { caught++ }
    try { let _ = entry.key } catch (_: ConcurrentModificationException) { caught++ }
    m.clear()
    let empty = m.iterator()
    m.clear()
    try { let _ = empty.next() } catch (_: ConcurrentModificationException) { caught++ }
    check(caught == 5 && keys.isEmpty() && values.isEmpty(), "stale iterators and live collections")
}

main(): Int64 {
    testBasicAndBoundaryCapacities()
    testCrudEntryViewAndViews()
    testIteratorAndRemoveIf()
    testFunctionalHelpers()
    testAdversarialCollisions()
    testTombstoneThrashing()
    testStridedKeysAndAnyValues()
    testHashSetComplete()
    testWrapAroundClusterRemoval()
    testAddAllRehashCME()
    testPutWithoutResizeOverflowAndEmpty()
    testReentrantInPlaceUpdateFreshReads()
    testIteratorRemoveAfterExhaustion()
    testFingerprintAndLongProbes()
    testViewVersions()
    println("TEST_HASHMAP_SWISS PASS all=15")
    return 0
}
