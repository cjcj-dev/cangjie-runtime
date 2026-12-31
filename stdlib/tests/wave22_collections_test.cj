/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 */

import std.collection.*
import std.collection.concurrent.ConcurrentHashMap

private func check(ok: Bool, message: String): Unit {
    if (!ok) { throw Exception(message) }
}

private func trees(): Unit {
    let map = TreeMap<Int64, Int64>()
    check(map.reduce({a, _ => a}).isNone(), "empty reduce")
    for (i in 0..12) { map.add(i, i) }
    check(map.reduce({a, _ => a}) == Some(0), "reduce starts at the first key")
    // Cross multiple internal nodes with values in reverse key order.
    for (i in 0..144) { map.add(143 - i, i) }
    let last = map.reduce { previous, next =>
        check(next == previous - 1, "reduce skipped or reordered a value")
        next
    }
    check(last == Some(0), "reduce ends at the last key")

    let set = TreeSet<Int64>(144, {i => i})
    let keys: Collection<Int64> = set
    set.remove(all: keys)
    check(set.isEmpty() && set.iterator().next().isNone(), "remove all from self")
    set.remove(all: set)
    check(set.add(1) && set.size == 1, "reuse after self removal")
}

private func lists(): Unit {
    let list = ArrayList<Int64>([1, 2, 3])
    let it = list.iterator()
    try {
        list.removeIf { value =>
            if (value == 3) { throw IllegalStateException("stop") }
            value == 1
        }
        throw Exception("predicate exception lost")
    } catch (e: IllegalStateException) {
        check(e.message == "stop", "wrong predicate exception")
    }
    check(list.toArray() == [1, 2, 3], "failed removeIf changed the list")
    try {
        it.next()
        throw Exception("stale iterator after failed removeIf")
    } catch (_: ConcurrentModificationException) {}

    let many = ArrayList<Int64>(130, {i => i})
    many.removeIf { value => value % 2 == 1 }
    check(many.toArray() == Array<Int64>(65, {i => i * 2}), "compaction across word boundaries")

    many.removeIf { value => value > 128 }
    many.removeIf { value => value == 128 }
    check(many.size == 64 && many.last == Some(126), "remove only the last element")
    many.removeIf {_ => true}
    check(many.isEmpty(), "remove every element")

    for (bounds in [-1..-1, 0..=-1, 0..=Int64.Max]) {
        try {
            list.remove(bounds)
            throw Exception("invalid range accepted")
        } catch (_: IndexOutOfBoundsException) {}
    }
    check(list.slice(Range<Int64>(-1, 2, 1, false, true, false)).toArray() == [1, 2], "omitted start")
    list.remove(Range<Int64>(1, Int64.Max, 1, true, false, true))
    check(list.toArray() == [1], "omitted closed end")
}

private func reserve(): Unit {
    let deque = ArrayDeque<Int64>()
    deque.reserve(8)
    let capacity = deque.capacity
    for (i in 0..8) { deque.addFirst(i) }
    check(deque.capacity == capacity, "reserve missed the spare slot")
    // Force the minimum requested capacity to exceed geometric growth.
    deque.addLast(8)
    deque.reserve(50)
    let grown = deque.capacity
    for (i in 0..50) { deque.addLast(i) }
    check(deque.capacity == grown && deque.size == 59, "reserve with wrapped elements")
    for (i in 0..8) { check(deque.removeFirst() == Some(7 - i), "order after reserve") }
    check(deque.removeFirst() == Some(8), "wrapped tail after reserve")
}

private struct Key <: Hashable & Equatable<Key> {
    Key(let id: Int64) {}
    public func hashCode(): Int64 { 7 }
    public operator func ==(other: Key): Bool { id == other.id }
    public operator func !=(other: Key): Bool { id != other.id }
}

private func callbacks(): Unit {
    let a = Key(1)
    let b = Key(2)
    let map = ConcurrentHashMap<Key, Int64>(128)
    map.add(a, 1)
    let replaced = map.replace(a, {v: Int64 => map.add(b, 2); v + 1})
    check(replaced == Some(1) && map[a] == 2 && map[b] == 2 && map.size == 2, "replace lost sibling")
    map.remove(b)
    let removed = map.remove(a, {_ => map.add(b, 3); true})
    check(removed == Some(2) && !map.contains(a) && map[b] == 3 && map.size == 1, "remove lost sibling")

    map.add(a, 4)
    check(map.remove(a, {_ => map.remove(b); false}).isNone(), "rejected remove")
    check(map.size == 1 && !map.contains(b) && map[a] == 4, "rejected remove restored sibling")
    check(map.replace(a, {_ => map.remove(a); false}, {v => v}).isNone(), "rejected replace")
    check(map.size == 0 && !map.contains(a), "rejected replace restored key")

    map.add(a, 5)
    try {
        map.replace(a, {v: Int64 =>
            map.add(b, v)
            throw IllegalStateException("stop")
        })
        throw Exception("replace swallowed callback exception")
    } catch (_: IllegalStateException) {}
    check(map[a] == 5 && map[b] == 5 && map.size == 2, "throwing replace lost nested write")

    let growing = ConcurrentHashMap<Key, Int64>(1, concurrencyLevel: 2)
    growing.add(a, 1)
    let calls = [0, 0, 0]
    let old = growing.replace(a, {_ =>
        calls[0]++
        for (i in 2..34) { growing.add(Key(i), i) }
        true
    }, {v =>
        calls[1]++
        for (i in 34..70) { growing.add(Key(i), i) }
        v + 100
    })
    check(old == Some(1) && growing[a] == 101 && growing.size == 69, "replace during resize")
    let deleted = growing.remove(a, {_ =>
        calls[2]++
        for (i in 70..145) { growing.add(Key(i), i) }
        growing.remove(a)
        true
    })
    check(deleted == Some(101) && !growing.contains(a) && growing.size == 143, "nested removal counted twice")
    check(calls == [1, 1, 1], "callback replayed")
    for (i in 2..145) { check(growing[Key(i)] == i, "lost colliding key ${i}") }
}

main() {
    trees()
    lists()
    reserve()
    callbacks()
    println("PASS wave22 collections")
}
