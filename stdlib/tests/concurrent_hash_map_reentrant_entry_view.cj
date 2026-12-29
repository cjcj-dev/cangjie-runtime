import std.collection.concurrent.*

private struct Key <: Hashable & Equatable<Key> {
    Key(let id: Int64) {}
    public func hashCode(): Int64 { 7 }
    public operator func ==(other: Key): Bool { id == other.id }
    public operator func !=(other: Key): Bool { id != other.id }
}

private func check(map: ConcurrentHashMap<Key, Int64>, first: ?Int64, second: ?Int64, size: Int64) {
    if (map.get(Key(1)) != first || map.get(Key(2)) != second || map.size != size) {
        throw IllegalStateException("Expected (${first}, ${second}) size ${size}, got " +
            "(${map.get(Key(1))}, ${map.get(Key(2))}) size ${map.size}")
    }
}

main() {
    let map = ConcurrentHashMap<Key, Int64>(128)
    let a = Key(1)
    let b = Key(2)
    map.add(a, 1)
    map.entryView(a) { view =>
        map.add(b, 2)
        view.value = 3
    }
    check(map, 3, 2, 2)
    // Removing the first entry shifts the outer hit to index zero.
    map.entryView(b) { view =>
        map.remove(a)
        view.value = 4
    }
    check(map, None, 4, 1)
    map.entryView(a) { view =>
        map.remove(b)
        view.value = 5
    }
    check(map, 5, None, 1)
    map.entryView(a) { view =>
        map.add(b, 6)
        view.value = None
    }
    check(map, None, 6, 1)
    map.entryView(a) { _ => map.remove(b) }
    check(map, None, None, 0)
    map.entryView(a) { view =>
        map.add(b, 7)
        map.add(a, 8)
        view.value = 9
    }
    check(map, 9, 7, 2)
    map.entryView(a) { _ => map.remove(a) }
    check(map, 9, 7, 2)
    map.entryView(a) { view =>
        map.remove(a)
        view.value = None
    }
    check(map, None, 7, 1)
    map.entryView(a) { _ => map.add(a, 10) }
    check(map, None, 7, 1)
    // A nested insertion can move this bucket to a new generation. Never
    // replay the callback, even if its original cell is now frozen.
    let growing = ConcurrentHashMap<Key, Int64>(1, concurrencyLevel: 2)
    let calls = [0]
    growing.entryView(a) { view =>
        calls[0]++
        for (i in 2..34) { growing.add(Key(i), i) }
        view.value = 1
    }
    growing.entryView(a) { view =>
        calls[0]++
        for (i in 34..70) { growing.add(Key(i), i) }
        view.value = 100
    }
    check(growing, 100, 2, 69)
    if (calls[0] != 2) { throw IllegalStateException("Replayed callback") }
    for (i in 2..70) {
        if (growing[Key(i)] != i) { throw IllegalStateException("Lost sibling") }
    }
    // An untouched outer view still commits its original hit or miss after
    // migration, even if the nested operation changed the same key.
    let untouched = ConcurrentHashMap<Key, Int64>(1, concurrencyLevel: 2)
    untouched.add(a, 1)
    let hit = untouched.entryView(a) { _ =>
        calls[0]++
        untouched.remove(a)
        for (i in 2..34) { untouched.add(Key(i), i) }
    }
    check(untouched, 1, 2, 33)
    let miss = untouched.entryView(Key(0)) { _ =>
        calls[0]++
        untouched.add(Key(0), 0)
        for (i in 34..70) { untouched.add(Key(i), i) }
    }
    check(untouched, 1, 2, 69)
    if (calls[0] != 4 || hit != Some(1) || miss.isSome() || untouched.contains(Key(0))) {
        throw IllegalStateException("Incorrect untouched view after migration")
    }
    println("PASS reentrant entryView")
}
