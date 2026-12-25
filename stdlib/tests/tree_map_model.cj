/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 */

// Runs on native, wasm32-wasi and wasm32-js: prints TREE_MAP_FAILS=0 on success.
import std.collection.*

// Orders by descending id, so it also shows that the key's own compare is used.
class Down <: Comparable<Down> & Hashable {
    Down(let id: Int64) {}
    public func compare(o: Down): Ordering {
        o.id.compare(id)
    }
    public func hashCode(): Int64 {
        id
    }
    public operator func ==(o: Down): Bool {
        id == o.id
    }
    public operator func !=(o: Down): Bool {
        id != o.id
    }
    public operator func <(o: Down): Bool {
        id > o.id
    }
    public operator func >(o: Down): Bool {
        id < o.id
    }
    public operator func <=(o: Down): Bool {
        id >= o.id
    }
    public operator func >=(o: Down): Bool {
        id <= o.id
    }
}

var fails = 0

func check(ok: Bool, what: String): Unit {
    if (!ok) {
        fails++
        println("FAIL ${what}")
    }
}

// Compares TreeMap and TreeSet with a HashMap model through a fixed pseudo-random sequence.
func model<K, V>(name: String, range: Int64, key: (Int64) -> K, value: (Int64) -> V): Unit where K <: Comparable<K> &
    Hashable, V <: Equatable<V> {
    let map = TreeMap<K, V>()
    let set = TreeSet<K>()
    let expected = HashMap<K, V>()
    var seed: Int64 = 4242
    for (i in 0..8000) {
        seed = (seed * 1103515245 + 12345) & 0x7fffffff
        let k = key((seed >> 8) % range)
        let op = (seed >> 24) % 8
        // The first half mostly inserts, the second half mostly removes.
        if (op < 2 || (op < 6 && i < 4000)) {
            check(set.add(k) == !expected.contains(k), "${name} set add ${i}")
            check(map.add(k, value(i)) == expected.add(k, value(i)), "${name} add ${i}")
        } else {
            check(set.remove(k) == expected.contains(k), "${name} set remove ${i}")
            check(map.remove(k) == expected.remove(k), "${name} remove ${i}")
        }
        let probe = key((seed >> 4) % range)
        check(map.get(probe) == expected.get(probe), "${name} get ${i}")
        check(map.contains(probe) == expected.contains(probe), "${name} contains ${i}")
        check(set.contains(probe) == expected.contains(probe), "${name} set contains ${i}")
        check(map.size == expected.size && set.size == expected.size, "${name} size ${i}")
        check(map.isEmpty() == expected.isEmpty(), "${name} isEmpty ${i}")
        if (i % 199 == 0) {
            var n = 0
            var previous = None<K>
            let keys = set.iterator()
            for ((k, v) in map) {
                check(expected.get(k) == Some(v), "${name} iterated value ${i}")
                check((previous?.compare(k) ?? Ordering.LT) == Ordering.LT, "${name} iterated order ${i}")
                check(keys.next().getOrThrow().compare(k) == Ordering.EQ, "${name} set order ${i}")
                previous = k
                n++
            }
            check(n == expected.size && keys.next().isNone(), "${name} iterated length ${i}")
        }
    }
}

func ordered(): Unit {
    for (step in [1, -1]) {
        let map = TreeMap<Int64, Int64>()
        for (i in 0..5000) {
            map[i * step] = i
        }
        for (i in 0..5000) {
            check(map[i * step] == i, "ordered insert ${step} ${i}")
        }
        check(map.size == 5000, "ordered size ${step}")
    }
}

func throwsOnMisuse(): Unit {
    let map = TreeMap<String, Int64>()
    check(map.get("a").isNone() && !map.contains("a") && map.iterator().next().isNone(), "empty map")
    try {
        map["a"]
        check(false, "missing key")
    } catch (_: NoneValueException) {}
    map["a"] = 1
    map["b"] = 2
    let iter = map.iterator()
    map["a"] = 3
    check(iter.next().getOrThrow()[1] == 3, "replacing a value keeps iterators valid")
    map["c"] = 4
    try {
        iter.next()
        check(false, "iterator must detect modification")
    } catch (_: ConcurrentModificationException) {}
}

main(): Int64 {
    model<Int64, Int64>("Int64", 1500, {i => i}, {i => i})
    model<String, String>("String", 1500, {i => "k${i}"}, {i => "v${i}"})
    model<UInt8, Bool>("UInt8", 200, {i => UInt8(i)}, {i => i % 2 == 0})
    model<Down, String>("Down", 1500, {i => Down(i)}, {i => "v${i}"})
    ordered()
    throwsOnMisuse()
    println("TREE_MAP_FAILS=${fails}")
    fails
}
