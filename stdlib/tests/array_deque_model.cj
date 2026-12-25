/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 */

// Runs on native, wasm32-wasi and wasm32-js: prints ARRAY_DEQUE_FAILS=0 on success.
import std.collection.*

struct Pair <: Equatable<Pair> {
    Pair(let a: Int64, let b: String) {}
    public operator func ==(o: Pair): Bool {
        a == o.a && b == o.b
    }
    public operator func !=(o: Pair): Bool {
        !(this == o)
    }
}

var fails = 0

func check(ok: Bool, what: String): Unit {
    if (!ok) {
        fails++
        println("FAIL ${what}")
    }
}

// Compares ArrayDeque with an ArrayList model through a fixed pseudo-random sequence.
func model<T>(name: String, capacity: Int64, make: (Int64) -> T): Unit where T <: Equatable<T> {
    let deque = ArrayDeque<T>(capacity)
    let list = ArrayList<T>()
    var seed: Int64 = 12345
    for (i in 0..6000) {
        seed = (seed * 1103515245 + 12345) & 0x7fffffff
        let op = (seed >> 16) % 8
        let value = make(i)
        // The first half mostly grows, the second half mostly drains.
        if (op < 2 || (op == 2 && i < 3000)) {
            deque.addLast(value)
            list.add(value)
        } else if (op == 3 || (op == 4 && i < 3000)) {
            deque.addFirst(value)
            list.add(value, at: 0)
        } else if (op < 6) {
            let got = deque.removeFirst()
            check(got == (if (list.size == 0) { None<T> } else { Some(list.remove(at: 0)) }),
                "${name} removeFirst ${i}")
        } else {
            let got = deque.removeLast()
            check(got == (if (list.size == 0) { None<T> } else { Some(list.remove(at: list.size - 1)) }),
                "${name} removeLast ${i}")
        }
        check(deque.size == list.size && deque.isEmpty() == (list.size == 0), "${name} size ${i}")
        check(deque.first == list.first && deque.last == list.last, "${name} ends ${i}")
        if (i % 97 == 0) {
            check(deque.toArray() == list.toArray(), "${name} toArray ${i}")
            var n = 0
            for (v in deque) {
                check(v == list[n], "${name} iterator ${i}")
                n++
            }
            check(n == list.size, "${name} iterator length ${i}")
        }
    }
}

func growAcrossWrap(): Unit {
    let deque = ArrayDeque<Int64>(8)
    let capacity = deque.capacity
    for (i in 0..capacity / 2) {
        deque.addLast(i)
    }
    for (_ in 0..capacity / 2) {
        deque.removeFirst()
    }
    for (i in 0..capacity * 3) {
        deque.addLast(i)
    }
    check(deque.capacity > capacity, "grown")
    for (i in 0..capacity * 3) {
        check(deque.removeFirst() == Some(i), "order after grow ${i}")
    }
    check(deque.removeFirst().isNone() && deque.removeLast().isNone(), "drained")
    deque.reserve(1000)
    check(deque.capacity >= 1000, "reserve")
    deque.addFirst(1)
    deque.clear()
    check(deque.isEmpty() && deque.first.isNone() && deque.last.isNone(), "clear")
}

func throwsOnMisuse(): Unit {
    let deque = ArrayDeque<String>()
    deque.addLast("a")
    deque.addLast("b")
    for (mutate in [{=> deque.addFirst("x")}, {=> deque.addLast("y")}, {=> deque.removeFirst(); ()},
        {=> deque.removeLast(); ()}, {=> deque.clear()}]) {
        let iter = deque.iterator()
        mutate()
        try {
            iter.next()
            check(false, "iterator must detect modification")
        } catch (_: ConcurrentModificationException) {}
    }
    try {
        ArrayDeque<Int64>(-1)
        check(false, "negative capacity")
    } catch (_: IllegalArgumentException) {}
}

func queue(): Unit {
    let queue = ArrayQueue<Int64>()
    for (i in 0..1000) {
        queue.add(i)
        queue.add(-i)
        check(queue.peek() == queue.remove(), "queue head ${i}")
    }
    check(queue.size == 1000 && !queue.isEmpty() && queue.toArray().size == 1000, "queue size")
    queue.clear()
    check(queue.isEmpty() && queue.remove().isNone() && queue.peek().isNone(), "queue clear")
}

main(): Int64 {
    model<Int64>("Int64", 0, {i => i})
    model<UInt8>("UInt8", 1, {i => UInt8(i & 0xff)})
    model<String>("String", 3, {i => "s${i}"})
    model<Pair>("Pair", 16, {i => Pair(i, "p${i}")})
    growAcrossWrap()
    throwsOnMisuse()
    queue()
    println("ARRAY_DEQUE_FAILS=${fails}")
    fails
}
