import std.collection.concurrent.*
import std.collection.MapEntryView

private func check(ok: Bool, message: String) {
    if (!ok) { throw IllegalStateException(message) }
}

private class Item {
    Item(let id: Int64) {}
}

private class Key <: Hashable & Equatable<Key> {
    Key(let id: Int64) {}
    public func hashCode(): Int64 { 7 }
    public operator func ==(other: Key): Bool { id == other.id }
    public operator func !=(other: Key): Bool { id != other.id }
}

// Equality deliberately ignores the payload, both as a key and as a value.
private struct Record <: Hashable & Equatable<Record> {
    Record(let id: Int64, let payload: Item) {}
    public func hashCode(): Int64 { id }
    public operator func ==(other: Record): Bool { id == other.id }
    public operator func !=(other: Record): Bool { id != other.id }
}

main() {
    let map = ConcurrentHashMap<Key, Item>()
    let key = Key(1)
    let equalKey = Key(1)
    let a = Item(1)
    let b = Item(1)
    check(map.entryView(key, { e => check(e.value.isNone(), "missing") }).isNone(), "absent result")
    let inserted = map.entryView(key) { e => e.value = a }
    check(refEq(inserted.getOrThrow(), a) && map.size == 1, "insert")
    let calls = [0]
    let same = map.entryView(key) { e =>
        calls[0]++
        e.value = e.value
    }
    check(calls[0] == 1 && refEq(same.getOrThrow(), a) && refEq(map[key], a), "identical reference")
    map.entryView(equalKey) { e => check(refEq(e.key, equalKey), "view key") }
    check(refEq(map.iterator().next().getOrThrow()[0], key), "untouched key")
    map.entryView(equalKey) { e => e.value = e.value }
    check(refEq(map.iterator().next().getOrThrow()[0], equalKey), "replacement key")
    let changed = map.entryView(equalKey) { e => e.value = b }
    check(refEq(changed.getOrThrow(), b) && refEq(map[key], b), "distinct reference")
    map.entryView(equalKey) { outer =>
        map.entryView(equalKey) { inner => inner.value = a }
        check(refEq(map[key], a), "inner commit")
        outer.value = outer.value
    }
    check(refEq(map[key], b), "outer commit")
    let captured = [None<MapEntryView<Key, Item>>]
    map.entryView(equalKey) { e =>
        captured[0] = Some(e)
        map.entryView(equalKey) { inner => inner.value = a }
    }
    check(refEq(map[key], b), "outer commit without setter")
    captured[0].getOrThrow().value = a
    check(refEq(map[key], b), "escaped view changed the committed value")
    let collision = Key(2)
    map.entryView(collision) { e =>
        check(e.value.isNone(), "colliding miss")
        e.value = a
    }
    check(map.size == 2 && refEq(map[collision], a), "colliding insertion")
    map.entryView(collision) { e => e.value = None }
    check(map.size == 1 && refEq(map[key], b), "colliding deletion")
    try {
        map.entryView(key) { e =>
            e.value = None
            throw IllegalArgumentException("rollback")
        }
        throw IllegalStateException("lost exception")
    } catch (_: IllegalArgumentException) {}
    check(map.size == 1 && refEq(map[key], b), "rollback")
    let remove = spawn { map.entryView(key) { e => e.value = None } }
    check(remove.get().isNone() && map.isEmpty() && map.get(key).isNone(), "unlock and remove")

    let first = Record(1, a)
    let second = Record(1, b)
    let records = ConcurrentHashMap<String, Record>()
    records.add("x", first)
    records.entryView("x") { e => e.value = second }
    check(refEq(records["x"].payload, b), "equal struct value")
    let keys = ConcurrentHashMap<Record, Item>()
    keys.add(first, a)
    keys.entryView(second) { e => e.value = e.value }
    check(refEq(keys.iterator().next().getOrThrow()[0].payload, b), "equal struct key")

    let strings = ConcurrentHashMap<String, Item>(1, concurrencyLevel: 2)
    for (i in 0..1024) {
        strings.entryView("key-${i}") { e => e.value = a }
        strings.entryView("key-${i}") { e => e.value = e.value }
    }
    check(strings.size == 1024, "resize size")
    for (i in 0..1024) { check(refEq(strings["key-${i}"], a), "resize entry") }
    println("PASS entryView")
}
