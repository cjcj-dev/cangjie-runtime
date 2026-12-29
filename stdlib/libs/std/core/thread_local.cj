/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

package std.core

class ThreadLocalKey <: Hashable {
    // Magic number for Fibonacci Hashing
    // The value is (2^64) / (1 - 0.618)
    static const ALPHA = 0x61c8864680b583eb
    static let CURR = AtomicInt64(0)
    static func nextHash(): Int64 {
        return CURR.fetchAdd(ALPHA)
    }

    let code: Int64 = nextHash()

    func equals(another: ThreadLocalKey): Bool {
        return code == another.hashCode()
    }

    public func hashCode(): Int64 {
        return code
    }
}

let EMPTY_KEY = ThreadLocalKey()
let DELETED_KEY = ThreadLocalKey()

/**
 * ThreadLocal is used to provide thread-local variables.
 */
public class ThreadLocal<T> {
    let key: ThreadLocalKey = ThreadLocalKey()

    /**
     * Return the value of this thread-local variable in the current thread.
     */
    public func get(): ?T {
        let map: ThreadLocalMap = getThreadLocalMap()
        return map.get(tlKey: key)
    }

    /**
     * Set the current thread's thread-local variable with the value parameter.
     * If None is passed as the parameter, the value of this thread-local variable
     * will be removed from the current thread.
     */
    public func set(value: ?T): Unit {
        let map: ThreadLocalMap = getThreadLocalMap()
        match (value) {
            case Some(v) => map.set(tlKey: key, value: v)
            case None => map.remove(tlKey: key)
        }
    }
}

func getThreadLocalMap(): ThreadLocalMap {
    let thread = Thread.currentThread
    return match (thread._threadLocalMap) {
        case Some(map) => map
        case None =>
            let map = ThreadLocalMap()
            thread._threadLocalMap = map
            map
    }
}

struct Entry {
    let tlKey: ThreadLocalKey
    let boxedValue: Object

    init(k: ThreadLocalKey, v: Object) {
        tlKey = k
        boxedValue = v
    }

    func isValid(): Bool {
        return !tlKey.equals(EMPTY_KEY) && !tlKey.equals(DELETED_KEY)
    }
}

let EMPTY_ENTRY = Entry(EMPTY_KEY, EMPTY_KEY)
let DELETED_ENTRY = Entry(DELETED_KEY, DELETED_KEY)

class ThreadLocalMap {
    private static let DEFAULT_CAPACITY: Int64 = 16

    // Keep both regions in the existing array. The prefix grows on demand
    // from 16 to 64. Only higher ordinals need a power-of-two hash suffix.
    private static const DIRECT_LIMIT = 64
    var entries: Array<Entry>
    var size: Int64 = 0 // occupied hash slots, including tombstones

    init() {
        entries = Array<Entry>(DEFAULT_CAPACITY, repeat: EMPTY_ENTRY)
    }

    // ALPHA is odd. Its inverse modulo 2^64 recovers the allocation
    // ordinal, with the first two ordinals reserved for the sentinels.
    @OverflowWrapping
    private static func ordinal(key: ThreadLocalKey): UInt64 {
        return UInt64(key.code) * 0x0e217c1e66c88cc3u64
    }

    @OverflowWrapping
    func get<T>(tlKey!: ThreadLocalKey): Option<T> {
        let arr = entries
        let id = ordinal(tlKey)
        if (id < UInt64(DIRECT_LIMIT)) {
            if (id >= UInt64(arr.size)) { return None }
            let entry = arr[Int64(id)]
            if (!refEq(entry.tlKey, tlKey)) { return None }
            return Some((entry.boxedValue as Box<T>).getOrThrow().value)
        }
        if (arr.size <= DIRECT_LIMIT) { return None }
        let mask = arr.size - DIRECT_LIMIT - 1
        var index = tlKey.code & mask
        while (true) {
            let entry = arr[DIRECT_LIMIT + index]
            if (refEq(entry.tlKey, tlKey)) {
                return Some((entry.boxedValue as Box<T>).getOrThrow().value)
            }
            if (refEq(entry.tlKey, EMPTY_KEY)) { return None }
            index = (index + 1) & mask
        }
        return None
    }

    func set<T>(tlKey!: ThreadLocalKey, value!: T): Unit {
        let id = ordinal(tlKey)
        if (id < UInt64(DIRECT_LIMIT)) {
            if (id >= UInt64(entries.size)) {
                growPrefix(if (id < 32) { 32 } else { DIRECT_LIMIT })
            }
            entries[Int64(id)] = Entry(tlKey, Box<T>(value))
            return
        }
        if (entries.size <= DIRECT_LIMIT) {
            growPrefix(DIRECT_LIMIT + DEFAULT_CAPACITY)
        }
        let index = findIndexToInsert(tlKey, entries)
        if (refEq(entries[index].tlKey, EMPTY_KEY)) {
            size += 1
        }
        entries[index] = Entry(tlKey, Box<T>(value))
        if (needResize()) {
            resize()
        }
    }

    func remove(tlKey!: ThreadLocalKey): Unit {
        let id = ordinal(tlKey)
        if (id < UInt64(DIRECT_LIMIT)) {
            if (id < UInt64(entries.size) && refEq(entries[Int64(id)].tlKey, tlKey)) {
                entries[Int64(id)] = EMPTY_ENTRY
            }
        } else if (let Some(index) <- findEntry(tlKey)) {
            entries[index] = DELETED_ENTRY
        }
    }

    private func growPrefix(capacity: Int64): Unit {
        let next = Array<Entry>(capacity, repeat: EMPTY_ENTRY)
        entries.copyTo(next, 0, 0, entries.size)
        entries = next
    }

    private func findEntry(tlKey: ThreadLocalKey): Option<Int64> {
        let arr = entries
        if (arr.size <= DIRECT_LIMIT) { return None }
        let mask = arr.size - DIRECT_LIMIT - 1
        var index = tlKey.code & mask
        while (true) {
            let key = arr[DIRECT_LIMIT + index].tlKey
            if (refEq(key, EMPTY_KEY)) { return None }
            if (refEq(key, tlKey)) { return Some(DIRECT_LIMIT + index) }
            index = (index + 1) & mask
        }
        return None
    }

    internal func findIndexToInsert(tlKey: ThreadLocalKey, arr: Array<Entry>): Int64 {
        let mask = arr.size - DIRECT_LIMIT - 1
        var index = tlKey.code & mask
        var deleted = -1
        while (true) {
            let slot = DIRECT_LIMIT + index
            let key = arr[slot].tlKey
            if (refEq(key, tlKey)) { return slot }
            if (refEq(key, EMPTY_KEY)) {
                return if (deleted >= 0) { deleted } else { slot }
            }
            // A tombstone does not end a probe chain. An existing key
            // farther along must be replaced in place.
            if (deleted < 0 && refEq(key, DELETED_KEY)) { deleted = slot }
            index = (index + 1) & mask
        }
        return -1
    }

    internal func needResize(): Bool {
        return size > (((entries.size - DIRECT_LIMIT) * 3) >> 2)
    }

    internal func resize(): Unit {
        var live = 0
        for (i in DIRECT_LIMIT..entries.size) {
            if (entries[i].isValid()) { live++ }
        }
        // Compact in place of doubling when most occupied slots are stale.
        let capacity = entries.size - DIRECT_LIMIT
        let nextCapacity = if (live <= capacity / 2) { capacity } else { capacity * 2 }
        let next = Array<Entry>(DIRECT_LIMIT + nextCapacity, repeat: EMPTY_ENTRY)
        entries.copyTo(next, 0, 0, DIRECT_LIMIT)
        for (i in DIRECT_LIMIT..entries.size) {
            let entry = entries[i]
            if (entry.isValid()) {
                next[findIndexToInsert(entry.tlKey, next)] = entry
            }
        }
        size = live
        entries = next
    }
}
