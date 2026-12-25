/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 */

// Runs on native, wasm32-wasi and wasm32-js: prints COLLECTION_BULK_FAILS=0 on success.
//   T1 TreeMap/TreeSet forward and backward from marks that are not keys
//   T2 HashSet/HashMap copy construction
//   T3 HashSet.add(all:) table sizing
import std.collection.*

var fails = 0

func check(name: String, ok: Bool): Unit {
    if (!ok) {
        fails++
        println("FAIL ${name}")
    }
}

// Counts comparisons and hash computations, and can be made to collide.
var compares = 0
var hashes = 0
// The set under observation and its capacity when the first key of a bulk operation is hashed.
var observed: ?HashSet<Key> = None
var capacityAtFirstHash = -1

class Key <: Comparable<Key> & Hashable {
    Key(let id: Int64, let bucket: Int64) {}
    public func compare(o: Key): Ordering {
        compares++
        id.compare(o.id)
    }
    public func hashCode(): Int64 {
        hashes++
        if (let Some(set) <- observed && capacityAtFirstHash < 0) {
            capacityAtFirstHash = set.capacity
        }
        bucket
    }
    public operator func ==(o: Key): Bool {
        compares++
        id == o.id
    }
    public operator func !=(o: Key): Bool {
        !(this == o)
    }
    public operator func <(o: Key): Bool {
        compares++
        id < o.id
    }
    public operator func >(o: Key): Bool {
        compares++
        id > o.id
    }
    public operator func <=(o: Key): Bool {
        !(this > o)
    }
    public operator func >=(o: Key): Bool {
        !(this < o)
    }
}

// Expected keys, computed from the sorted key list alone.
func expected(keys: ArrayList<Int64>, mark: Int64, inclusive: Bool, up: Bool): ArrayList<Int64> {
    let out = ArrayList<Int64>()
    for (k in keys where (if (up) { k > mark } else { k < mark }) || (inclusive && k == mark)) {
        out.add(k)
    }
    if (!up) {
        out.reverse()
    }
    return out
}

func drain(it: Iterator<(Int64, Int64)>): ArrayList<Int64> {
    let out = ArrayList<Int64>()
    for ((k, v) in it) {
        check("T1 value of ${k}", v == k * 10)
        out.add(k)
    }
    return out
}

func checkMarks(map: TreeMap<Int64, Int64>, keys: ArrayList<Int64>, lo: Int64, hi: Int64, tag: String): Unit {
    for (mark in lo..=hi) {
        for (inclusive in [true, false]) {
            check("T1 ${tag} forward ${mark} ${inclusive}",
                drain(map.forward(mark, inclusive: inclusive)) == expected(keys, mark, inclusive, true))
            check("T1 ${tag} backward ${mark} ${inclusive}",
                drain(map.backward(mark, inclusive: inclusive)) == expected(keys, mark, inclusive, false))
        }
    }
}

func testTree(): Unit {
    for (n in [0, 1, 2, 11, 12, 13, 150, 400]) {
        let map = TreeMap<Int64, Int64>()
        let keys = ArrayList<Int64>()
        for (i in 0..n) {
            // Every third integer is a key; insertion order is scrambled.
            let k = ((i * 7919) % n) * 3
            map.add(k, k * 10)
        }
        for (i in 0..n) {
            keys.add(i * 3)
        }
        checkMarks(map, keys, -2, n * 3 + 2, "n=${n}")
        // Delete a range so that nodes merge and gaps get wide.
        map.removeIf({k, _ => k % 2 == 0 || (k > 60 && k < 240)})
        keys.removeIf({k => k % 2 == 0 || (k > 60 && k < 240)})
        checkMarks(map, keys, -2, n * 3 + 2, "removed n=${n}")
    }

    let set = TreeSet<Int64>()
    for (i in 0..300) {
        set.add(i * 2)
    }
    check("T1 TreeSet forward", set.forward(301).next() == Some(302))
    check("T1 TreeSet backward", set.backward(301).next() == Some(300))

    let map = TreeMap<Int64, Int64>()
    for (i in 0..300) {
        map.add(i * 2, i)
    }
    let it = map.forward(301)
    map.add(1001, 0)
    var thrown = false
    try {
        it.next()
    } catch (_: ConcurrentModificationException) {
        thrown = true
    }
    check("T1 forward iterator detects modification", thrown)

    // The bound search must stay logarithmic: 4000 keys, far fewer comparisons than keys.
    let big = TreeMap<Key, Int64>()
    for (i in 0..4000) {
        big.add(Key(i * 2, i), i)
    }
    compares = 0
    big.forward(Key(4001, 0)).next()
    big.backward(Key(4001, 0)).next()
    check("T1 comparisons ${compares}", compares < 400)
}

func sameElements(a: HashSet<Int64>, b: HashSet<Int64>): Bool {
    a.size == b.size && a.contains(all: b) && b.contains(all: a)
}

func testCopy(): Unit {
    for (n in [0, 1, 6, 7, 12, 13, 1000]) {
        let src = HashSet<Int64>()
        for (i in 0..n) {
            src.add(i * 31)
        }
        let copy = HashSet<Int64>(src)
        check("T2 set equal ${n}", sameElements(copy, src))
        check("T2 set capacity ${n}", copy.capacity == HashSet<Int64>(n).capacity)
        // The copy owns its table: neither side sees the other's changes.
        copy.add(-1)
        check("T2 set source unchanged by add ${n}", !src.contains(-1) && src.size == n)
        src.remove(0)
        check("T2 set copy unchanged by remove ${n}", copy.contains(0) == (n > 0))
        for (i in 0..200) {
            copy.add(1000000 + i)
        }
        check("T2 set copy grows ${n}", copy.size == n + 201)

        let m = HashMap<Int64, String>()
        for (i in 0..n) {
            m.add(i, "v${i}")
        }
        let mc = HashMap<Int64, String>(m)
        check("T2 map equal ${n}", mc == m && mc.capacity == HashMap<Int64, String>(n).capacity)
        mc[0] = "changed"
        check("T2 map source unchanged ${n}", m.get(0) == (if (n > 0) { Some("v0") } else { None<String> }))
    }

    // A sparse source table is compacted, exactly as re-inserting the elements would do.
    let sparse = HashSet<Int64>(4096)
    for (i in 0..100) {
        sparse.add(i)
    }
    let compact = HashSet<Int64>(sparse)
    check("T2 sparse equal", sameElements(compact, sparse))
    check("T2 sparse capacity", compact.capacity == HashSet<Int64>(100).capacity)
    let emptied = HashSet<Int64>(64)
    check("T2 emptied", HashSet<Int64>(emptied).isEmpty() && HashSet<Int64>(emptied).capacity == 0)
    let sparseMap = HashMap<Int64, Int64>(4096)
    sparseMap.add(1, 2)
    check("T2 sparse map", HashMap<Int64, Int64>(sparseMap).capacity == HashMap<Int64, Int64>(1).capacity)

    // Colliding hashes: every key shares one of three hash codes, in dense and in sparse tables.
    for (capacity in [0, 1024]) {
        let src = HashSet<Key>(capacity)
        for (i in 0..60) {
            src.add(Key(i, i % 3))
        }
        hashes = 0
        let copy = HashSet<Key>(src)
        check("T2 set copy reuses cached hashes ${hashes}", hashes == 0)
        for (i in 0..60 where i % 2 == 0) {
            copy.remove(Key(i, i % 3))
        }
        var ok = copy.size == 30 && src.size == 60
        for (i in 0..60) {
            ok = ok && src.contains(Key(i, i % 3)) && copy.contains(Key(i, i % 3)) == (i % 2 == 1)
        }
        check("T2 collisions ${capacity}", ok)
    }

    let keyed = HashMap<Key, Int64>()
    for (i in 0..60) {
        keyed.add(Key(i, i % 3), i)
    }
    hashes = 0
    let keyedCopy = HashMap<Key, Int64>(keyed)
    check("T2 map copy reuses cached hashes ${hashes}", hashes == 0)
    check("T2 map collisions", keyedCopy.size == 60 && keyedCopy.get(Key(59, 2)) == Some(59))

    let src = HashSet<Int64>([1, 2, 3])
    let copy = HashSet<Int64>(src)
    let it = copy.iterator()
    it.next()
    copy.add(99)
    var thrown = false
    try {
        it.next()
    } catch (_: ConcurrentModificationException) {
        thrown = true
    }
    check("T2 copy iterator detects modification", thrown)
}

func testAddAll(): Unit {
    for (n in [0, 1, 6, 7, 5000]) {
        let src = HashSet<Int64>()
        for (i in 0..n) {
            src.add(i * 7)
        }
        let dst = HashSet<Int64>()
        dst.add(all: src)
        check("T3 equal ${n}", sameElements(dst, src))
        // Sizing up front must not allocate more than growing on demand does.
        check("T3 capacity ${n}", dst.capacity == src.capacity)
        dst.add(all: dst)
        check("T3 self ${n}", sameElements(dst, src))
        let mixed = HashSet<Int64>([-1, 0, 7])
        mixed.add(all: src)
        check("T3 overlap ${n}", mixed.contains(-1) && mixed.contains(all: src))
        let fromList = HashSet<Int64>()
        fromList.add(all: src.toArray())
        check("T3 array source ${n}", sameElements(fromList, src))
    }
    // The source iterates in hash order, so the table must have its final size before the first element
    // arrives; growing on the way makes probing quadratic.
    let keys = HashSet<Key>()
    for (i in 0..5000) {
        keys.add(Key(i, i))
    }
    let target = HashSet<Key>()
    observed = target
    target.add(all: keys)
    observed = None
    check("T3 sized before inserting ${capacityAtFirstHash}", capacityAtFirstHash == keys.capacity)
    check("T3 final capacity", target.capacity == keys.capacity && target.size == 5000)
    let list = HashSet<Int64>([1, 2, 3])
    list.add(all: ArrayList<Int64>([3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3]))
    check("T3 duplicates do not inflate capacity", list.size == 3 && list.capacity == 8)
}

main(): Int64 {
    testTree()
    testCopy()
    testAddAll()
    println("COLLECTION_BULK_FAILS=${fails}")
    return if (fails == 0) { 0 } else { 1 }
}
