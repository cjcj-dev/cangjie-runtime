/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 */
import std.collection.*

var checks = 0

func check(ok: Bool, label: String) {
    checks++
    if (!ok) { throw IllegalStateException(label) }
}

class Key <: Hashable & Equatable<Key> {
    let id: Int64
    var callback: ?(() -> Unit) = None
    var hashes = 0

    init(id: Int64) { this.id = id }
    public func hashCode(): Int64 {
        hashes++
        // A cluster longer than two groups, plus unrelated home groups.
        return if (id < 64) { 42 } else { id }
    }
    public operator func ==(other: Key): Bool {
        if (let Some(action) <- callback) {
            callback = None
            action()
        }
        return id == other.id
    }
    public operator func !=(other: Key): Bool { !(this == other) }
}

func compareOrder(set: HashSet<Key>, map: HashMap<Key, Unit>) {
    check(set.size == map.size && set.capacity == map.capacity, "size or capacity")
    let items = set.toArray()
    let it = set.iterator()
    var i = 0
    for ((k, _) in map) {
        check(items[i] == k && it.next() == Some(k) && set.contains(k), "physical order")
        i++
    }
    check(i == items.size && it.next().isNone(), "iterator length")
}

func expectModification(action: () -> Unit) {
    try {
        action()
    } catch (_: ConcurrentModificationException) {
        checks++
        return
    }
    throw IllegalStateException("expected concurrent modification")
}

func setEdges() {
    let set = HashSet<Key>()
    let map = HashMap<Key, Unit>()
    for (i in 0..180) {
        check(set.add(Key(i)) && map.add(Key(i), ()).isNone(), "insert")
        compareOrder(set, map)
    }
    for (round in 0..8) {
        for (i in 0..180 where (i + round) % 3 == 0) {
            check(set.remove(Key(i)) && map.remove(Key(i)).isSome(), "remove")
        }
        compareOrder(set, map)
        for (i in 0..180) {
            check(set.add(Key(i)) == map.add(Key(i), ()).isNone(), "reuse tombstones")
        }
        compareOrder(set, map)
    }
    let stable = set.iterator()
    check(!set.add(Key(5)) && !set.remove(Key(999)), "no structural change")
    set.reserve(0)
    check(stable.next().isSome(), "duplicate invalidated iterator")
    set.reserve(500)
    map.reserve(500)
    expectModification { => stable.next(); () }
    compareOrder(set, map)
    let copy = set.clone()
    check(copy == set && copy.capacity < set.capacity, "compact clone")
    copy.clear()
    check(!set.isEmpty(), "clone alias")
    let exhausted = copy.iterator()
    check(exhausted.next().isNone(), "empty iterator")
    copy.clear()
    expectModification { => exhausted.next(); () }
    expectModification { =>
        set.removeIf { _ => set.add(Key(500)); true }
    }
    check(set.size == 181 && set.contains(Key(500)), "nested add")
    let probe = Key(3)
    probe.callback = { => set.clear(); set.add(Key(4)); () }
    check(set.add(probe) && probe.hashes == 1 && set.size == 2, "reentrant insertion")
    let victim = Key(4)
    victim.callback = { => set.reserve(2000) }
    check(set.remove(victim) && victim.hashes == 1 && set.contains(probe), "reentrant removal")
    let lookup = Key(8)
    lookup.callback = { => set.clear(); set.add(Key(8)); () }
    check(set.contains(lookup) && lookup.hashes == 1, "reentrant lookup")
    let array = Array<Key>(40, { i => Key(i % 34) })
    let unique = HashSet<Key>(array)
    compareOrder(unique, HashMap<Key, Unit>(Array<(Key, Unit)>(40, { i => (array[i], ()) })))
}

func stringEdges() {
    for (pad in 0..8) {
        let prefix = "x" * pad
        for (n in [0, 1, 7, 8, 9, 15, 16, 17, 23, 31, 32, 33, 63, 64, 65, 127, 128, 255, 256]) {
            for (pat in ["!", "!!", "jab", "abca", "abaaa", "aaabaa", "aaaaaaa!", "中🙂"]) {
                let text = (prefix + "a" * n + pat + "z")[pad..]
                let needle = ("?" + pat)[1..]
                check(text.indexOf(needle) == Some(n) && text.contains(needle), "needle")
                check(text.indexOf(needle, n + 1).isNone(), "start bound")
                check(text.indexOf(b'z', -1) == Some(n + pat.size), "byte")
                check(text.indexOf(b'z', text.size).isNone(), "byte end")
                let fields = text.split(needle)
                check(fields.size == 2 && fields[0].size == n && fields[1] == "z", "substring split")
            }
        }
        let dense = (prefix + "q" * pad + "," * 71 + "z")[pad..]
        for (limit in [1, 2, 31, 32, 33, 34, 71, 72]) {
            let fields = dense.split(",", limit)
            check(fields.size == limit && fields[limit - 1] == dense[(if (limit == 1) { 0 } else { pad + limit - 1 })..],
                "split limit")
        }
        check(dense.split(",").size == 72, "dense split")
        check(dense.split(",", removeEmpty: true).size == (if (pad == 0) { 1 } else { 2 }), "skip empty")
    }
}

func utf8Edges() {
    // Exhaust every leading byte and second byte. Use independent RFC 3629
    // ranges, with valid continuation bytes filling out the chosen width.
    for (a in 128..256) {
        for (b in 0..256) {
            let width = if (a < 224) { 2 } else if (a < 240) { 3 } else { 4 }
            let bytes = Array<Byte>(width, repeat: 0x80)
            bytes[0] = UInt8(a)
            bytes[1] = UInt8(b)
            let valid = a >= 194 && a <= 244 && b >= 128 && b <= 191 &&
                (a != 224 || b >= 160) && (a != 237 || b <= 159) &&
                (a != 240 || b >= 144) && (a != 244 || b <= 143)
            check(String.checkUtf8Encoding(bytes) == valid, "RFC 3629 prefix")
        }
    }
    for (offset in 0..40) {
        let text = "é" + "a" * offset + "🙂" + "z" * 64
        let bytes = ("!" + text + "x").toArray()[1..text.size + 1]
        check(String.checkUtf8Encoding(bytes) && String.fromUtf8(bytes) == text && !text.isAscii(), "mixed")
        check(text[2..2 + offset].isAscii(), "ASCII slice")
        for (j in 1..4) {
            let truncated = bytes[0..2 + offset + j]
            check(!String.checkUtf8Encoding(truncated), "truncated")
            let sb = StringBuilder("prefix")
            try {
                sb.appendFromUtf8(truncated)
                throw IllegalStateException("accepted truncated sequence")
            } catch (_: IllegalArgumentException) {
                check(sb.toString() == "prefix", "partial write")
            }
            let bad = bytes.clone()
            bad[2 + offset + j] = 0x7f
            check(!String.checkUtf8Encoding(bad), "invalid continuation")
            try {
                String.fromUtf8(bad)
                throw IllegalStateException("accepted invalid continuation")
            } catch (_: IllegalArgumentException) {}
        }
    }
}

func integerEdges() {
    let sb = StringBuilder(1)
    for (n in -101..258) {
        let previous = sb.toString()
        sb.append(n)
        sb.append(Int32(n))
        check(sb.toString()[previous.size..] == n.toString() + Int32(n).toString(), "signed digits")
        if (n >= 0) {
            let start = sb.size
            sb.append(UInt32(n))
            sb.append(UInt64(n))
            check(sb.toString()[start..] == UInt32(n).toString() + UInt64(n).toString(), "unsigned digits")
        }
    }
    let snapshot = sb.toString()
    sb.reset()
    sb.append(Int64.Min)
    sb.append(UInt64.Max)
    sb.append(Int32.Min)
    sb.append(UInt32.Max)
    let expected = "-922337203685477580818446744073709551615-21474836484294967295"
    check(sb.toString() == expected && snapshot.startsWith("-101-101"), "builder boundaries")
    check(Int64.Min.toString() + UInt64.Max.toString() + Int32.Min.toString() + UInt32.Max.toString() == expected,
        "integer boundaries")
}

main() {
    setEdges()
    stringEdges()
    utf8Edges()
    integerEdges()
    println("PASS Opt-3 ${checks} checks")
}
