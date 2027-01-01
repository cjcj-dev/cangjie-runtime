/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

/**
 * @file
 *
 * This file defines HashMap and related classes.
 */
package std.collection

// 16-way aligned SWAR SwissTable + Direct-Indexed SoA HashMap.
// Control-byte encoding (packed 8-per-UInt64 in ctrl: Array<UInt64>, 2 words per 16-slot group):
//   0x00..0x7F : occupied slot carrying 7-bit H2 fingerprint (high bit clear)
//   0x80       : EMPTY (never occupied, or cleared when its 16-slot group already has an EMPTY)
//   0xFE       : DELETED (tombstone; probes continue, inserts may reuse)
// Metadata separation (SoA):
//   ctrl   : Array<UInt64> (pointer-free; never scanned by ZGC)
//   hashes : Array<Int64>  (pointer-free; odd = live mixed hash, 0 = empty; never scanned by ZGC)
//   entries: Array<HashMapEntry<K, V>> (key + value co-located in one cache line & one ZGC barrier)
const HASHMAP_MIN_CAPACITY: Int64 = 8
const HASHMAP_MAX_CAPACITY: Int64 = 4611686018427387904
const HASHMAP_MAX_LOAD_LIMIT: Int64 = 3458764513820540928

const CTRL_EMPTY: UInt64 = 0x80u64
const CTRL_DELETED: UInt64 = 0xFEu64

const SWAR_ONES: UInt64 = 0x0101_0101_0101_0101u64
const SWAR_HIGH: UInt64 = 0x8080_8080_8080_8080u64
const SWAR_LANE_MUL: UInt64 = 0x0001_0203_0405_0607u64

@Frozen
@OverflowWrapping
func mixHash(hashCode: Int64): Int64 {
    let x = UInt64(hashCode)
    let h = ((x ^ (x >> 32)) * 0x9E3779B97F4A7C15u64) | 1u64
    return Int64(h)
}

@Frozen
@OverflowWrapping
func h2Tag(h: Int64): UInt64 {
    // Bit 0 is always 1 (live marker); bits 1..7 give 7 full fingerprint bits
    // disjoint from the top home-group bits for all practical capacities.
    return (UInt64(h) >> 1) & 0x7Fu64
}

@Frozen
@OverflowWrapping
func shiftForCap(cap: Int64): UInt64 {
    // cap is a power of 2 >= 8; compute 64 - log2(cap).
    var s: UInt64 = 64u64
    var c = cap
    if (c >= (1 << 32)) { s -= 32u64; c >>= 32 }
    if (c >= (1 << 16)) { s -= 16u64; c >>= 16 }
    if (c >= (1 << 8))  { s -= 8u64;  c >>= 8  }
    if (c >= (1 << 4))  { s -= 4u64;  c >>= 4  }
    if (c >= (1 << 2))  { s -= 2u64;  c >>= 2  }
    if (c >= (1 << 1))  { s -= 1u64 }
    return s
}

@Frozen
@OverflowWrapping
func maxLoadForCap(cap: Int64): Int64 {
    return cap - (cap >> 2)
}

// Smallest power-of-two capacity >= 8 with maxLoadForCap(cap) >= required (or 0 if required <= 0).
@Frozen
@OverflowWrapping
func tableSizeForCapacity(required: Int64): Int64 {
    if (required <= 0) {
        return 0
    }
    if (required <= 6) {
        return HASHMAP_MIN_CAPACITY
    }
    if (required >= HASHMAP_MAX_LOAD_LIMIT) {
        return HASHMAP_MAX_CAPACITY
    }
    // Smallest cap with cap * 3 / 4 >= required => cap >= ceil(required * 4 / 3) = required + ceil(required / 3).
    var n: Int64 = (required + ((required + 2) / 3)) - 1
    n |= n >> 1
    n |= n >> 2
    n |= n >> 4
    n |= n >> 8
    n |= n >> 16
    n |= n >> 32
    return n + 1
}

// 3-op SWAR zero-byte match returning 0x80 in matching byte lanes.
// Note: EMPTY (0x80) and DELETED (0xFE) always have bit 7 set in x = word ^ splat (since h2 <= 0x7F),
// so !x & SWAR_HIGH is strictly 0 for non-occupied lanes. Any rare inter-lane borrow false positive
// on an adjacent occupied lane is rejected by the full 64-bit hashes[s] == h check before K.==.
@Frozen
@OverflowWrapping
func swarMatchH2(word: UInt64, splat: UInt64): UInt64 {
    let x = word ^ splat
    return (x - SWAR_ONES) & !x & SWAR_HIGH
}

// Exact SWAR match for CTRL_EMPTY (0x80): bit 7 == 1 and bit 6 == 0 (excludes occupied and 0xFE).
// Returns 0x80 in each EMPTY byte lane.
@Frozen
@OverflowWrapping
func swarMatchEmpty(word: UInt64): UInt64 {
    return word & !(word << 1) & SWAR_HIGH
}

// Returns true iff any of the 16 control bytes across (w0, w1) is CTRL_EMPTY (0x80).
@Frozen
@OverflowWrapping
func swarHasEmpty2(w0: UInt64, w1: UInt64): Bool {
    return (((w0 & !(w0 << 1)) | (w1 & !(w1 << 1))) & SWAR_HIGH) != 0u64
}

// Exact SWAR match for CTRL_EMPTY (0x80) or CTRL_DELETED (0xFE): high bit set.
@Frozen
@OverflowWrapping
func swarMatchEmptyOrDeleted(word: UInt64): UInt64 {
    return word & SWAR_HIGH
}

// Index (0..7) of the lowest set 0x80 lane in a non-zero SWAR high-bit mask.
@Frozen
@OverflowWrapping
func swarFirstLane(mask: UInt64): Int64 {
    return Int64((((mask & (0u64 - mask)) >> 7) * SWAR_LANE_MUL) >> 56)
}

// Key/value payload co-located so a lookup hit loads both key and value under one ZGC barrier
// and one cache line, while metadata (ctrl + hashes) lives in pointer-free primitive arrays.
struct HashMapEntry<K, V> {
    public let key: K
    public let value: V

    @Frozen
    init(k: K, v: V) {
        key = k
        value = v
    }

    @When[local_mode_api == "on"]
    @Frozen
    exclave init(this @local!, k: K @local!, v: V @local!) {
        key = k
        value = v
    }

    @Frozen
    init() {
        key = unsafe { zeroValue<K>() }
        value = unsafe { zeroValue<V>() }
    }

    @When[local_mode_api == "on"]
    @Frozen
    exclave init(this @local!) {
        key = unsafe { zeroValue2<K>() }
        value = unsafe { zeroValue2<V>() }
    }
}

// Direct-indexed 16-way aligned SwissTable + separated pointer-free metadata (ctrl + hashes).
class HashMapTable<K, V> {
    let ctrl: Array<UInt64>
    let hashes: Array<Int64>
    let entries: Array<HashMapEntry<K, V>>
    let size: Int64
    // Precomputed shift+3 for direct 16-slot aligned word-pair index: g2 = (h >> g2Shift) & g2Mask.
    let g2Shift: UInt64
    let g2Mask: Int64

    // Remaining CTRL_EMPTY slots consumable before tombstone cleanup or growth rehash.
    var growthLeft: Int64 = 0

    @Frozen
    init(cap: Int64) {
        size = cap
        if (cap == 0) {
            g2Shift = 63u64
            g2Mask = 0
            ctrl = Array<UInt64>()
            hashes = Array<Int64>()
            entries = Array<HashMapEntry<K, V>>()
            return
        }
        if (cap == HASHMAP_MAX_CAPACITY) {
            throw IllegalMemoryException("HashMap capacity limit exceeded.")
        }
        let nw = if (cap == HASHMAP_MIN_CAPACITY) { 2 } else { cap >> 3 }
        g2Shift = if (cap == HASHMAP_MIN_CAPACITY) { 63u64 } else { shiftForCap(cap) + 3u64 }
        g2Mask = if (cap == HASHMAP_MIN_CAPACITY) { 0 } else { nw - 2 }
        ctrl = Array<UInt64>(nw, repeat: SWAR_HIGH)
        hashes = Array<Int64>(cap, repeat: 0)
        entries = Array<HashMapEntry<K, V>>(cap, repeat: HashMapEntry<K, V>())
        growthLeft = maxLoadForCap(cap)
    }

    @When[local_mode_api == "on"]
    @Frozen
    exclave init(this @local!, cap: Int64) {
        size = cap
        if (cap == 0) {
            g2Shift = 63u64
            g2Mask = 0
            ctrl = Array<UInt64>(0, repeat: SWAR_HIGH) @local!
            hashes = Array<Int64>(0, repeat: 0) @local!
            entries = Array<HashMapEntry<K, V>>(0, repeat: HashMapEntry<K, V>() @local!) @local!
            return
        }
        if (cap == HASHMAP_MAX_CAPACITY) {
            throw IllegalMemoryException("HashMap capacity limit exceeded.")
        }
        let nw = if (cap == HASHMAP_MIN_CAPACITY) { 2 } else { cap >> 3 }
        g2Shift = if (cap == HASHMAP_MIN_CAPACITY) { 63u64 } else { shiftForCap(cap) + 3u64 }
        g2Mask = if (cap == HASHMAP_MIN_CAPACITY) { 0 } else { nw - 2 }
        ctrl = Array<UInt64>(nw, repeat: SWAR_HIGH) @local!
        hashes = Array<Int64>(cap, repeat: 0) @local!
        entries = Array<HashMapEntry<K, V>>(cap, repeat: HashMapEntry<K, V>() @local!) @local!
        growthLeft = maxLoadForCap(cap)
    }

    @Frozen
    init(other: HashMapTable<K, V>) {
        size = other.size
        g2Shift = other.g2Shift
        g2Mask = other.g2Mask
        growthLeft = other.growthLeft
        ctrl = other.ctrl.clone()
        hashes = other.hashes.clone()
        entries = other.entries.clone()
    }

    @When[local_mode_api == "on"]
    @Frozen
    exclave init(this @local!, other: HashMapTable<K, V> @local!) {
        size = other.size
        g2Shift = other.g2Shift
        g2Mask = other.g2Mask
        growthLeft = other.growthLeft
        ctrl = other.ctrl.clone()
        hashes = other.hashes.clone()
        entries = other.entries.clone()
    }

    @When[local_mode_api == "on"]
    @Frozen
    exclave init(this @local?, other: HashMapTable<K, V> @local?) {
        size = other.size
        g2Shift = other.g2Shift
        g2Mask = other.g2Mask
        growthLeft = other.growthLeft
        ctrl = other.ctrl.clone()
        hashes = other.hashes.clone()
        entries = other.entries.clone()
    }

    @Frozen
    @OverflowWrapping
    func writeCtrlByte(idx: Int64, tag: UInt64): Unit {
        let wi = idx >> 3
        let sh = UInt64((idx & 7) << 3)
        let old = unsafe { ctrl.getUnchecked(wi) }
        unsafe { ctrl.setUnchecked(wi, (old & !(0xFFu64 << sh)) | (tag << sh)) }
    }

    @When[local_mode_api == "on"]
    @Frozen
    @OverflowWrapping
    exclave func writeCtrlByte(this @local!, idx: Int64, tag: UInt64): Unit {
        let wi = idx >> 3
        let sh = UInt64((idx & 7) << 3)
        let old = unsafe { ctrl.getUnchecked(wi) }
        unsafe { ctrl.setUnchecked(wi, (old & !(0xFFu64 << sh)) | (tag << sh)) }
    }

    @Frozen
    @OverflowWrapping
    func insertSlot(idx: Int64, h: Int64, k: K, v: V): Unit {
        let wi = idx >> 3
        let sh = UInt64((idx & 7) << 3)
        let old = unsafe { ctrl.getUnchecked(wi) }
        if (((old >> sh) & 0xFFu64) == CTRL_EMPTY) {
            growthLeft--
        }
        unsafe {
            ctrl.setUnchecked(wi, (old & !(0xFFu64 << sh)) | (h2Tag(h) << sh))
            hashes.setUnchecked(idx, h)
            entries.setUnchecked(idx, HashMapEntry<K, V>(k, v))
        }
    }

    @When[local_mode_api == "on"]
    @Frozen
    @OverflowWrapping
    exclave func insertSlot(this @local!, idx: Int64, h: Int64, k: K @local!, v: V @local!): Unit {
        let wi = idx >> 3
        let sh = UInt64((idx & 7) << 3)
        let old = unsafe { ctrl.getUnchecked(wi) }
        if (((old >> sh) & 0xFFu64) == CTRL_EMPTY) {
            growthLeft--
        }
        unsafe {
            ctrl.setUnchecked(wi, (old & !(0xFFu64 << sh)) | (h2Tag(h) << sh))
            hashes.setUnchecked(idx, h)
            entries.setUnchecked(idx, HashMapEntry<K, V>(k, v) @local!)
        }
    }

    // Aligned 16-slot group erasure: writes CTRL_EMPTY and refunds growthLeft iff the
    // slot's aligned 16-slot group already contains an EMPTY byte (no probe ever overflowed
    // this group); otherwise writes CTRL_DELETED. Zeroes key & value for prompt GC reclamation.
    @Frozen
    @OverflowWrapping
    func erase(idx: Int64): Unit {
        unsafe {
            hashes.setUnchecked(idx, 0)
            entries.setUnchecked(idx, HashMapEntry<K, V>())
        }
        let wi = idx >> 3
        let sh = UInt64((idx & 7) << 3)
        if (size == HASHMAP_MIN_CAPACITY) {
            let old = unsafe { ctrl.getUnchecked(0) }
            unsafe { ctrl.setUnchecked(0, (old & !(0xFFu64 << sh)) | (CTRL_EMPTY << sh)) }
            growthLeft++
            return
        }
        let g2 = wi & !1
        let w0 = unsafe { ctrl.getUnchecked(g2) }
        let w1 = unsafe { ctrl.getUnchecked(g2 + 1) }
        let old = if ((wi & 1) == 0) { w0 } else { w1 }
        let tag = if (swarHasEmpty2(w0, w1)) {
            growthLeft++
            CTRL_EMPTY
        } else {
            CTRL_DELETED
        }
        unsafe { ctrl.setUnchecked(wi, (old & !(0xFFu64 << sh)) | (tag << sh)) }
    }

    @When[local_mode_api == "on"]
    @Frozen
    @OverflowWrapping
    exclave func erase(this @local!, idx: Int64): Unit {
        unsafe {
            hashes.setUnchecked(idx, 0)
            entries.setUnchecked(idx, HashMapEntry<K, V>() @local!)
        }
        let wi = idx >> 3
        let sh = UInt64((idx & 7) << 3)
        if (size == HASHMAP_MIN_CAPACITY) {
            let old = unsafe { ctrl.getUnchecked(0) }
            unsafe { ctrl.setUnchecked(0, (old & !(0xFFu64 << sh)) | (CTRL_EMPTY << sh)) }
            growthLeft++
            return
        }
        let g2 = wi & !1
        let w0 = unsafe { ctrl.getUnchecked(g2) }
        let w1 = unsafe { ctrl.getUnchecked(g2 + 1) }
        let old = if ((wi & 1) == 0) { w0 } else { w1 }
        let tag = if (swarHasEmpty2(w0, w1)) {
            growthLeft++
            CTRL_EMPTY
        } else {
            CTRL_DELETED
        }
        unsafe { ctrl.setUnchecked(wi, (old & !(0xFFu64 << sh)) | (tag << sh)) }
    }
}

class HashMapKeyIterator<K, V> <: Iterator<K> where K <: Hashable & Equatable<K> {
    private let data: HashMap<K, V>
    private let hashesArr: Array<Int64>
    private let entriesArr: Array<HashMapEntry<K, V>>
    private let lockVersion: Int64
    private var index: Int64

    @Frozen
    init(map: HashMap<K, V>) {
        data = map
        hashesArr = map.slots.hashes
        entriesArr = map.slots.entries
        lockVersion = map.modCount
        index = 0
    }

    @Frozen
    @OverflowWrapping
    public func next(): Option<K> {
        if (lockVersion != data.modCount) {
            throw ConcurrentModificationException()
        }
        let hs = hashesArr
        let len = hs.size
        var i = index
        while (i < len) {
            let h = unsafe { hs.getUnchecked(i) }
            i++
            if ((h & 1) != 0) {
                index = i
                return Some(unsafe { entriesArr.getUnchecked(i - 1).key })
            }
        }
        index = len
        return Option<K>.None
    }
}

class HashMapValueIterator<K, V> <: Iterator<V> where K <: Hashable & Equatable<K> {
    private let data: HashMap<K, V>
    private let hashesArr: Array<Int64>
    private let entriesArr: Array<HashMapEntry<K, V>>
    private let lockVersion: Int64
    private var index: Int64

    @Frozen
    init(map: HashMap<K, V>) {
        data = map
        hashesArr = map.slots.hashes
        entriesArr = map.slots.entries
        lockVersion = map.modCount
        index = 0
    }

    @Frozen
    @OverflowWrapping
    public func next(): Option<V> {
        if (lockVersion != data.modCount) {
            throw ConcurrentModificationException()
        }
        let hs = hashesArr
        let len = hs.size
        var i = index
        while (i < len) {
            let h = unsafe { hs.getUnchecked(i) }
            i++
            if ((h & 1) != 0) {
                index = i
                return Some(unsafe { entriesArr.getUnchecked(i - 1).value })
            }
        }
        index = len
        return Option<V>.None
    }
}

/**
 * This class is a collection of K types of hashmap and is suitable for stripping key-value pair types.
 *
 * @since 0.24.2
 */
class HashMapKeys<K, V> <: EquatableCollection<K> where K <: Hashable & Equatable<K> {
    internal let map: HashMap<K, V>

    @Frozen
    init(m: HashMap<K, V>) {
        map = m
    }

    @Frozen
    public prop size: Int64 {
        get() {
            return map.size
        }
    }

    @Frozen
    public func isEmpty(): Bool {
        return map.isEmpty()
    }

    @Frozen
    public func contains(element: K): Bool {
        return map.contains(element)
    }

    @Frozen
    public func contains(all!: Collection<K>): Bool {
        return map.contains(all: all)
    }

    @Frozen
    public func iterator(): Iterator<K> {
        return HashMapKeyIterator<K, V>(map)
    }

    @Frozen
    @OverflowWrapping
    public func toArray(): Array<K> {
        let n = map.count
        if (n == 0) {
            return Array<K>()
        }
        let keys = Array<K>(n, repeat: unsafe { zeroValue<K>() })
        let ctrl = map.slots.ctrl
        let es = map.slots.entries
        var index = 0
        var wi = 0
        while (index < n) {
            var mask = !unsafe { ctrl.getUnchecked(wi) } & SWAR_HIGH
            while (mask != 0u64) {
                let slot = (wi << 3) + swarFirstLane(mask)
                unsafe { keys.setUnchecked(index, es.getUnchecked(slot).key) }
                index++
                mask &= mask - 1u64
            }
            wi++
        }
        return keys
    }
}

/**
 * This class is a collection of V types of hashmaps and is suitable for stripping key-value pair types.
 *
 * @since 0.24.2
 */
class HashMapValues<K, V> <: Collection<V> where K <: Hashable & Equatable<K> {
    private let map: HashMap<K, V>

    @Frozen
    init(m: HashMap<K, V>) {
        map = m
    }

    @Frozen
    public prop size: Int64 {
        get() {
            return map.size
        }
    }

    @Frozen
    public func isEmpty(): Bool {
        return map.isEmpty()
    }

    @Frozen
    public func iterator(): Iterator<V> {
        return HashMapValueIterator<K, V>(map)
    }

    @Frozen
    @OverflowWrapping
    public func toArray(): Array<V> {
        let n = map.count
        if (n == 0) {
            return Array<V>()
        }
        let values = Array<V>(n, repeat: unsafe { zeroValue<V>() })
        let ctrl = map.slots.ctrl
        let es = map.slots.entries
        var index = 0
        var wi = 0
        while (index < n) {
            var mask = !unsafe { ctrl.getUnchecked(wi) } & SWAR_HIGH
            while (mask != 0u64) {
                let slot = (wi << 3) + swarFirstLane(mask)
                unsafe { values.setUnchecked(index, es.getUnchecked(slot).value) }
                index++
                mask &= mask - 1u64
            }
            wi++
        }
        return values
    }
}

/**
 * Class HashMapEntryView is a reference view of a key in a hashmap.
 * Thread safety is not guaranteed.
 */
class HashMapEntryView<K, V> <: MapEntryView<K, V> where K <: Hashable & Equatable<K> {
    private let map: HashMap<K, V>
    private let _key: K
    private let mixedHash: Int64
    private var slotIndex: Int64
    private var _isAbsent: Bool
    private var lockVersion: Int64

    @Frozen
    init(isAbsent: Bool, key: K, mixedHash: Int64, slotIndex: Int64, map: HashMap<K, V>) {
        this._isAbsent = isAbsent
        this._key = key
        this.mixedHash = mixedHash
        this.map = map
        this.slotIndex = slotIndex
        this.lockVersion = map.version()
    }

    @Frozen
    public prop key: K {
        get() {
            getKey()
        }
    }

    @When[local_mode_api == "on"]
    @Frozen
    public prop key: K @local! {
        get() {
            exclave { getKey() }
        }
    }

    @When[local_mode_api == "on"]
    @Frozen
    public prop key: K @local? {
        get() {
            exclave { getKey() }
        }
    }

    @Frozen
    public mut prop value: ?V {
        get() {
            getValue()
        }
        set(value) {
            if (let Some(v) <- value) {
                setValue(v)
            } else {
                if (lockVersion != map.version()) {
                    throw ConcurrentModificationException()
                }
                if (!_isAbsent) {
                    map.removeAtSlot(slotIndex)
                    lockVersion = map.version()
                    slotIndex = -1
                    _isAbsent = true
                }
            }
        }
    }
    @When[local_mode_api == "on"]
    @Frozen
    public mut prop value: ?V @local! {
        get() {
            exclave { getValue() }
        }
        set(_) {
            throw UnimplementedException("HashMapEntryView.value setter is unavailable on a local instance: " +
                "use HashMapLocalEntryView, which supports local writes.")
        }
    }
    @When[local_mode_api == "on"]
    @Frozen
    public mut prop value: ?V @local? {
        get() {
            exclave { getValue() }
        }
        set(_) {
            throw UnimplementedException("HashMapEntryView.value setter is unavailable on a local instance: " +
                "use HashMapLocalEntryView, which supports local writes.")
        }
    }

    @Frozen
    func getKey(): K {
        if (lockVersion != map.version()) {
            throw ConcurrentModificationException()
        }
        return _key
    }

    @When[local_mode_api == "on"]
    @Frozen
    exclave func getKey(this @local!): K @local! {
        if (lockVersion != map.version()) {
            throw ConcurrentModificationException()
        }
        return _key
    }

    @When[local_mode_api == "on"]
    @Frozen
    func getKey(this @local?): K @local? {
        if (lockVersion != map.version()) {
            throw ConcurrentModificationException()
        }
        return _key
    }

    @Frozen
    func getValue(): ?V {
        if (lockVersion != map.version()) {
            throw ConcurrentModificationException()
        }
        return if (_isAbsent) {
            None
        } else {
            unsafe { map.slots.entries.getUnchecked(slotIndex).value }
        }
    }
    @When[local_mode_api == "on"]
    @Frozen
    exclave func getValue(this @local!): ?V @local! {
        if (lockVersion != map.version()) {
            throw ConcurrentModificationException()
        }
        if (_isAbsent) {
            None
        } else {
            unsafe { map.slots.entries.getUnchecked(slotIndex).value }
        }
    }
    @When[local_mode_api == "on"]
    @Frozen
    exclave func getValue(this @local?): ?V @local? {
        if (lockVersion != map.version()) {
            throw ConcurrentModificationException()
        }
        if (_isAbsent) {
            None
        } else {
            unsafe { map.slots.entries.getUnchecked(slotIndex).value }
        }
    }

    @Frozen
    private func setValue(v: V) {
        if (lockVersion != map.version()) {
            throw ConcurrentModificationException()
        }
        if (_isAbsent) {
            slotIndex = map.insertAbsentWithHash(mixedHash, _key, v)
            lockVersion = map.modCount
            _isAbsent = false
        } else {
            let es = map.slots.entries
            let e = unsafe { es.getUnchecked(slotIndex) }
            unsafe { es.setUnchecked(slotIndex, HashMapEntry<K, V>(e.key, v)) }
        }
    }
}

/**
 * Local-mode reference view of a key in a HashMap.
 */
@When[local_mode_api == "on"]
class HashMapLocalEntryView<K, V> <: MapEntryView<K, V> where K <: Hashable & Equatable<K> {
    private let map: HashMap<K, V>
    private let _key: K
    private var lockVersion: Int64

    exclave init(this @local!, map: HashMap<K, V> @local!, key: K @local!) {
        this.map = map
        this._key = key
        this.lockVersion = map.version()
    }

    public prop key: K {
        get() {
            throw UnimplementedException("HashMapEntryView.key is unavailable on a local instance: " +
                "access it through a @local! or @local? receiver.")
        }
    }
    public mut prop value: ?V {
        get() {
            throw UnimplementedException("HashMapEntryView.value is unavailable on a local instance: " +
                "access it through a @local! or @local? receiver.")
        }
        set(_) {
            throw UnimplementedException("HashMapEntryView.value is unavailable on a local instance: " +
                "access it through a @local! or @local? receiver.")
        }
    }

    public prop key: K @local? {
        get() {
            exclave {
                if (lockVersion != map.version()) {
                    throw ConcurrentModificationException()
                }
                let k: K @local? = _key
                k
            }
        }
    }
    public mut prop value: ?V @local! {
        get() {
            exclave {
                if (lockVersion != map.version()) {
                    throw ConcurrentModificationException()
                }
                let v0: ?V @local! = map.get(_key)
                v0
            }
        }
        set(v) {
            exclave {
                if (lockVersion != map.version()) {
                    throw ConcurrentModificationException()
                }
                match (v) {
                    case Some(x) =>
                        let _: ?V @local? = map.add(_key, x)
                    case None =>
                        let _: ?V @local? = map.remove(_key)
                }
                lockVersion = map.version()
            }
        }
    }
}

/**
 * The hashmap is implemented as a 16-way aligned SWAR SwissTable with separated metadata arrays.
 *
 * @since 0.18.4
 */
public class HashMap<K, V> <: Map<K, V> where K <: Hashable & Equatable<K> {
    /* Number of live key-value pairs. */
    var count: Int64 = 0

    /* Maximum live entries allowed before doubling (75% of slots.size). */
    var threshold: Int64 = 0

    /* Structural modification counter for fail-fast iterators and entry views. */
    var modCount: Int64 = 0

    /* The index and its entries are replaced together on growth. */
    var slots: HashMapTable<K, V>

    /**
     * Initializes an empty HashMap with lazy backing allocation.
     *
     * @since 0.18.4
     */
    @Frozen
    public init() {
        slots = HashMapTable<K, V>(0)
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave init(this @local!) {
        slots = HashMapTable<K, V>(0) @local!
    }

    /**
     * Initializes a HashMap with an incoming collection for initialization.
     *
     * @since 0.18.4
     */
    @Frozen
    public init(elements: Collection<(K, V)>) {
        let cap = tableSizeForCapacity(elements.size)
        if (cap == 0) {
            slots = HashMapTable<K, V>(0)
        } else if (let Some(other) <- (elements as HashMap<K, V>) && other.slots.size == cap) {
            slots = HashMapTable<K, V>(other.slots)
            count = other.count
            threshold = other.threshold
        } else {
            slots = HashMapTable<K, V>(cap)
            threshold = maxLoadForCap(cap)
            for (i in elements) {
                putWithoutResize(i[0], i[1])
            }
        }
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave init(this @local!, elements: Collection<(K, V)> @local!) {
        match (elements) {
            case arr: Array<(K, V)> =>
                let cap = tableSizeForCapacity(arr.size)
                if (cap == 0) {
                    slots = HashMapTable<K, V>(0) @local!
                } else {
                    slots = HashMapTable<K, V>(cap) @local!
                    threshold = maxLoadForCap(cap)
                    var i: Int64 = 0
                    while (i < arr.size) {
                        let pair: (K, V) @local! = arr[i]
                        putWithoutResize(pair[0], pair[1])
                        i++
                    }
                }
            case list: ArrayList<(K, V)> =>
                let listSize: Int64 = list.mySize
                let cap = tableSizeForCapacity(listSize)
                if (cap == 0) {
                    slots = HashMapTable<K, V>(0) @local!
                } else {
                    slots = HashMapTable<K, V>(cap) @local!
                    threshold = maxLoadForCap(cap)
                    var i: Int64 = 0
                    while (i < listSize) {
                        let pair: (K, V) @local! = list.myData[i]
                        putWithoutResize(pair[0], pair[1])
                        i++
                    }
                }
            case _ =>
                let src: Array<(K, V)> @local! = elements.toArray()
                let cap = tableSizeForCapacity(src.size)
                if (cap == 0) {
                    slots = HashMapTable<K, V>(0) @local!
                } else {
                    slots = HashMapTable<K, V>(cap) @local!
                    threshold = maxLoadForCap(cap)
                    var i: Int64 = 0
                    while (i < src.size) {
                        let pair: (K, V) @local! = src[i]
                        putWithoutResize(pair[0], pair[1])
                        i++
                    }
                }
        }
    }

    @Frozen
    @When[local_mode_api == "on"]
    public exclave init(this @local?, elements: Collection<(K, V)> @local?) {
        match (elements) {
            case map: HashMap<K, V> =>
                slots = HashMapTable<K, V>(map.slots)
                count = map.count
                threshold = map.threshold
                modCount = map.modCount
            case _ =>
                throw IllegalArgumentException("Unsupported collection type for @local? HashMap init.")
        }
    }

    /**
     * Initializes a hashmap with an incoming array for initialization.
     *
     * @since 0.18.4
     */
    @Frozen
    public init(elements: Array<(K, V)>) {
        let cap = tableSizeForCapacity(elements.size)
        if (cap == 0) {
            slots = HashMapTable<K, V>(0)
        } else {
            slots = HashMapTable<K, V>(cap)
            threshold = maxLoadForCap(cap)
            for (i in elements) {
                putWithoutResize(i[0], i[1])
            }
        }
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave init(this @local!, elements: Array<(K, V)> @local!) {
        let cap = tableSizeForCapacity(elements.size)
        if (cap == 0) {
            slots = HashMapTable<K, V>(0) @local!
        } else {
            slots = HashMapTable<K, V>(cap) @local!
            threshold = maxLoadForCap(cap)
            for ((k, v) in elements) {
                add(k, v)
            }
        }
    }

    @Frozen
    @When[local_mode_api == "on"]
    public exclave init(this @local?, elements: Array<(K, V)> @local?) {
        match (elements) { case _ => () }
        throw IllegalArgumentException("Unsupported element source for @local? HashMap init: use the @local! overload.")
    }

    /**
     * Initializes a HashMap with an incoming capacity for initialization.
     *
     * @throws IllegalArgumentException if capacity is less than zero
     * @since 0.18.4
     */
    @Frozen
    public init(capacity: Int64) {
        if (capacity < 0) {
            throw IllegalArgumentException(invalidCapacityMessage(capacity))
        }
        let cap = tableSizeForCapacity(capacity)
        if (cap == 0) {
            slots = HashMapTable<K, V>(0)
        } else {
            slots = HashMapTable<K, V>(cap)
            threshold = maxLoadForCap(cap)
        }
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave init(this @local!, capacity: Int64) {
        if (capacity < 0) {
            throw IllegalArgumentException("Invalid size of HashMap: ${capacity}.")
        }
        let cap = tableSizeForCapacity(capacity)
        if (cap == 0) {
            slots = HashMapTable<K, V>(0) @local!
        } else {
            slots = HashMapTable<K, V>(cap) @local!
            threshold = maxLoadForCap(cap)
        }
    }

    @Frozen
    @When[local_mode_api == "on"]
    private exclave init(this @local!, slots: HashMapTable<K, V> @local!,
                         count: Int64, threshold: Int64, modCount: Int64) {
        this.slots = slots
        this.count = count
        this.threshold = threshold
        this.modCount = modCount
    }

    /**
     * Initializes a hash map with an incoming size and an initial element for initialization.
     *
     * @throws IllegalArgumentException if size is less than zero
     * @since 0.18.4
     */
    @Frozen
    public init(size: Int64, initElement: (Int64) -> (K, V)) {
        if (size < 0) {
            throw IllegalArgumentException(invalidSizeMessage(size))
        }
        let cap = tableSizeForCapacity(size)
        if (cap == 0) {
            slots = HashMapTable<K, V>(0)
        } else {
            slots = HashMapTable<K, V>(cap)
            threshold = maxLoadForCap(cap)
            for (i in 0..size) {
                let element: (K, V) = initElement(i)
                add(element[0], element[1])
            }
        }
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave init(this @local!, size: Int64, initElement: (Int64) -> (K, V) @local!) {
        if (size < 0) {
            throw IllegalArgumentException("Invalid size of HashMap: ${size}.")
        }
        let cap = tableSizeForCapacity(size)
        if (cap == 0) {
            slots = HashMapTable<K, V>(0) @local!
        } else {
            slots = HashMapTable<K, V>(cap) @local!
            threshold = maxLoadForCap(cap)
            for (i in 0..size) {
                let element: (K, V) @local! = initElement(i)
                add(element[0], element[1])
            }
        }
    }

    @Frozen
    @When[local_mode_api == "on"]
    public exclave init(this @local?, size: Int64, initElement: (Int64) -> (K, V) @local?) {
        match (size) { case _ => () }
        match (initElement) { case _ => () }
        throw IllegalArgumentException("Unsupported element source for @local? HashMap init: use the @local! overload.")
    }

    @Frozen
    private init(other: HashMap<K, V>) {
        if (other.slots.size == 0) {
            slots = HashMapTable<K, V>(0)
        } else {
            slots = HashMapTable<K, V>(other.slots)
            count = other.count
            threshold = other.threshold
        }
    }

    /**
     * Returns value associated with key, or None if not present.
     * Loads only `ctrl` before probing (2 ZGC barriers on miss); on H2 hit, loads
     * `hashes` and `entries` once under a single check.
     *
     * @since 0.18.4
     */
    @Frozen
    @OverflowWrapping
    public func get(key: K): ?V {
        if (count == 0) {
            return None
        }
        let h = mixHash(key.hashCode())
        let slotsArr = slots
        let ctrl = slotsArr.ctrl
        let g2 = Int64(UInt64(h) >> (slotsArr.g2Shift & 63u64)) & slotsArr.g2Mask
        let splat = h2Tag(h) * SWAR_ONES
        let w0 = unsafe { ctrl.getUnchecked(g2) }
        let w1 = unsafe { ctrl.getUnchecked(g2 + 1) }
        var m0 = swarMatchH2(w0, splat)
        var m1 = swarMatchH2(w1, splat)
        if ((m0 | m1) == 0u64) {
            if (swarHasEmpty2(w0, w1)) {
                return None
            }
            return getOverflow(slotsArr, h, splat, g2, key)
        }
        let hs = slotsArr.hashes
        let es = slotsArr.entries
        let savedMod = modCount
        let base0 = g2 << 3
        while (m0 != 0u64) {
            let s = base0 | swarFirstLane(m0)
            m0 &= m0 - 1u64
            if (unsafe { hs.getUnchecked(s) } == h) {
                let e = unsafe { es.getUnchecked(s) }
                if (key == e.key) {
                    if (modCount == savedMod) {
                        return Some(unsafe { es.getUnchecked(s).value })
                    }
                    return Some(e.value)
                }
                if (modCount != savedMod) {
                    return getReentrant(h, key)
                }
            }
        }
        let base1 = base0 + 8
        while (m1 != 0u64) {
            let s = base1 | swarFirstLane(m1)
            m1 &= m1 - 1u64
            if (unsafe { hs.getUnchecked(s) } == h) {
                let e = unsafe { es.getUnchecked(s) }
                if (key == e.key) {
                    if (modCount == savedMod) {
                        return Some(unsafe { es.getUnchecked(s).value })
                    }
                    return Some(e.value)
                }
                if (modCount != savedMod) {
                    return getReentrant(h, key)
                }
            }
        }
        if (swarHasEmpty2(w0, w1)) {
            return None
        }
        return getOverflow(slotsArr, h, splat, g2, key)
    }

    @Frozen
    @OverflowWrapping
    private func getOverflow(slotsArr: HashMapTable<K, V>, h: Int64, splat: UInt64, startG2: Int64, key: K): ?V {
        let ctrl = slotsArr.ctrl
        let g2Mask = slotsArr.g2Mask
        var g2 = startG2
        var step2: Int64 = 0
        let savedMod = modCount
        while (true) {
            step2 += 2
            g2 = (g2 + step2) & g2Mask
            let w0 = unsafe { ctrl.getUnchecked(g2) }
            let w1 = unsafe { ctrl.getUnchecked(g2 + 1) }
            var m0 = swarMatchH2(w0, splat)
            var m1 = swarMatchH2(w1, splat)
            if ((m0 | m1) != 0u64) {
                let hs = slotsArr.hashes
                let es = slotsArr.entries
                let base0 = g2 << 3
                while (m0 != 0u64) {
                    let s = base0 | swarFirstLane(m0)
                    m0 &= m0 - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h) {
                        let e = unsafe { es.getUnchecked(s) }
                        if (key == e.key) {
                            if (modCount == savedMod) {
                                return Some(unsafe { es.getUnchecked(s).value })
                            }
                            return Some(e.value)
                        }
                        if (modCount != savedMod) {
                            return getReentrant(h, key)
                        }
                    }
                }
                let base1 = base0 + 8
                while (m1 != 0u64) {
                    let s = base1 | swarFirstLane(m1)
                    m1 &= m1 - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h) {
                        let e = unsafe { es.getUnchecked(s) }
                        if (key == e.key) {
                            if (modCount == savedMod) {
                                return Some(unsafe { es.getUnchecked(s).value })
                            }
                            return Some(e.value)
                        }
                        if (modCount != savedMod) {
                            return getReentrant(h, key)
                        }
                    }
                }
            }
            if (swarHasEmpty2(w0, w1)) {
                return None
            }
        }
        return None
    }

    @Frozen
    @OverflowWrapping
    private func getReentrant(h: Int64, key: K): ?V {
        let splat = h2Tag(h) * SWAR_ONES
        while (count > 0) {
            let savedMod = modCount
            let slotsArr = slots
            let cap = slotsArr.size
            let ctrl = slotsArr.ctrl
            var restart = false
            if (cap == HASHMAP_MIN_CAPACITY) {
                var m = swarMatchH2(unsafe { ctrl.getUnchecked(0) }, splat)
                if (m != 0u64) {
                    let hs = slotsArr.hashes
                    let es = slotsArr.entries
                    while (m != 0u64) {
                        let s = swarFirstLane(m)
                        m &= m - 1u64
                        if (unsafe { hs.getUnchecked(s) } == h) {
                            let e = unsafe { es.getUnchecked(s) }
                            if (key == e.key) {
                                if (modCount == savedMod) {
                                    return Some(unsafe { es.getUnchecked(s).value })
                                }
                                return Some(e.value)
                            }
                            if (modCount != savedMod) {
                                restart = true
                                break
                            }
                        }
                    }
                }
                if (restart) { continue }
                return None
            }
            let g2Mask = slotsArr.g2Mask
            var g2 = Int64(UInt64(h) >> (slotsArr.g2Shift & 63u64)) & g2Mask
            var step2: Int64 = 0
            while (true) {
                let w0 = unsafe { ctrl.getUnchecked(g2) }
                let w1 = unsafe { ctrl.getUnchecked(g2 + 1) }
                var m0 = swarMatchH2(w0, splat)
                var m1 = swarMatchH2(w1, splat)
                if ((m0 | m1) != 0u64) {
                    let hs = slotsArr.hashes
                    let es = slotsArr.entries
                    let base0 = g2 << 3
                    while (m0 != 0u64) {
                        let s = base0 | swarFirstLane(m0)
                        m0 &= m0 - 1u64
                        if (unsafe { hs.getUnchecked(s) } == h) {
                            let e = unsafe { es.getUnchecked(s) }
                            if (key == e.key) {
                                if (modCount == savedMod) {
                                    return Some(unsafe { es.getUnchecked(s).value })
                                }
                                return Some(e.value)
                            }
                            if (modCount != savedMod) {
                                restart = true
                                break
                            }
                        }
                    }
                    if (restart) { break }
                    let base1 = base0 + 8
                    while (m1 != 0u64) {
                        let s = base1 | swarFirstLane(m1)
                        m1 &= m1 - 1u64
                        if (unsafe { hs.getUnchecked(s) } == h) {
                            let e = unsafe { es.getUnchecked(s) }
                            if (key == e.key) {
                                if (modCount == savedMod) {
                                    return Some(unsafe { es.getUnchecked(s).value })
                                }
                                return Some(e.value)
                            }
                            if (modCount != savedMod) {
                                restart = true
                                break
                            }
                        }
                    }
                    if (restart) { break }
                }
                if (swarHasEmpty2(w0, w1)) {
                    return None
                }
                step2 += 2
                g2 = (g2 + step2) & g2Mask
            }
        }
        return None
    }

    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave func get(this @local!, key: K @local?): ?V @local! {
        if (count == 0) {
            return None
        }
        let h = mixHash(key.hashCode())
        let slotsArr = slots
        let cap = slotsArr.size
        let ctrl = slotsArr.ctrl
        let splat = h2Tag(h) * SWAR_ONES
        if (cap == HASHMAP_MIN_CAPACITY) {
            var m = swarMatchH2(unsafe { ctrl.getUnchecked(0) }, splat)
            if (m != 0u64) {
                let hs = slotsArr.hashes
                let es = slotsArr.entries
                while (m != 0u64) {
                    let s = swarFirstLane(m)
                    m &= m - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h) {
                        let e = unsafe { es.getUnchecked(s) }
                        if (key == e.key) {
                            return e.value
                        }
                    }
                }
            }
            return None
        }
        let g2Mask = slotsArr.g2Mask
        var g2 = Int64(UInt64(h) >> (slotsArr.g2Shift & 63u64)) & g2Mask
        var step2: Int64 = 0
        while (true) {
            let w0 = unsafe { ctrl.getUnchecked(g2) }
            let w1 = unsafe { ctrl.getUnchecked(g2 + 1) }
            var m0 = swarMatchH2(w0, splat)
            var m1 = swarMatchH2(w1, splat)
            if ((m0 | m1) != 0u64) {
                let hs = slotsArr.hashes
                let es = slotsArr.entries
                let base0 = g2 << 3
                while (m0 != 0u64) {
                    let s = base0 | swarFirstLane(m0)
                    m0 &= m0 - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h) {
                        let e = unsafe { es.getUnchecked(s) }
                        if (key == e.key) {
                            return e.value
                        }
                    }
                }
                let base1 = base0 + 8
                while (m1 != 0u64) {
                    let s = base1 | swarFirstLane(m1)
                    m1 &= m1 - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h) {
                        let e = unsafe { es.getUnchecked(s) }
                        if (key == e.key) {
                            return e.value
                        }
                    }
                }
            }
            if (swarHasEmpty2(w0, w1)) {
                return None
            }
            step2 += 2
            g2 = (g2 + step2) & g2Mask
        }
        return None
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave func get(this @local?, key: K @local?): Option<V> @local? {
        if (count == 0) {
            return None
        }
        let h = mixHash(key.hashCode())
        let slotsArr = slots
        let cap = slotsArr.size
        let ctrl = slotsArr.ctrl
        let splat = h2Tag(h) * SWAR_ONES
        if (cap == HASHMAP_MIN_CAPACITY) {
            var m = swarMatchH2(unsafe { ctrl.getUnchecked(0) }, splat)
            if (m != 0u64) {
                let hs = slotsArr.hashes
                let es = slotsArr.entries
                while (m != 0u64) {
                    let s = swarFirstLane(m)
                    m &= m - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h) {
                        let e = unsafe { es.getUnchecked(s) }
                        if (key == e.key) {
                            return Some(e.value)
                        }
                    }
                }
            }
            return None
        }
        let g2Mask = slotsArr.g2Mask
        var g2 = Int64(UInt64(h) >> (slotsArr.g2Shift & 63u64)) & g2Mask
        var step2: Int64 = 0
        while (true) {
            let w0 = unsafe { ctrl.getUnchecked(g2) }
            let w1 = unsafe { ctrl.getUnchecked(g2 + 1) }
            var m0 = swarMatchH2(w0, splat)
            var m1 = swarMatchH2(w1, splat)
            if ((m0 | m1) != 0u64) {
                let hs = slotsArr.hashes
                let es = slotsArr.entries
                let base0 = g2 << 3
                while (m0 != 0u64) {
                    let s = base0 | swarFirstLane(m0)
                    m0 &= m0 - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h) {
                        let e = unsafe { es.getUnchecked(s) }
                        if (key == e.key) {
                            return Some(e.value)
                        }
                    }
                }
                let base1 = base0 + 8
                while (m1 != 0u64) {
                    let s = base1 | swarFirstLane(m1)
                    m1 &= m1 - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h) {
                        let e = unsafe { es.getUnchecked(s) }
                        if (key == e.key) {
                            return Some(e.value)
                        }
                    }
                }
            }
            if (swarHasEmpty2(w0, w1)) {
                return None
            }
            step2 += 2
            g2 = (g2 + step2) & g2Mask
        }
        return None
    }

    @Frozen
    private func allocateInitial(cap: Int64): Unit {
        slots = HashMapTable<K, V>(cap)
        threshold = maxLoadForCap(cap)
    }

    /**
     * Associates the specified @p value with the specified @p key in this map.
     *
     * @since 0.18.4
     */
    @Frozen
    @OverflowWrapping
    public func add(key: K, value: V): Option<V> {
        let h = mixHash(key.hashCode())
        if (slots.size == 0) {
            allocateInitial(HASHMAP_MIN_CAPACITY)
        }
        let slotsArr = slots
        let cap = slotsArr.size
        let savedMod = modCount
        let ctrl = slotsArr.ctrl
        let tag = h2Tag(h)
        let splat = tag * SWAR_ONES
        if (cap == HASHMAP_MIN_CAPACITY) {
            let w0 = unsafe { ctrl.getUnchecked(0) }
            var m = swarMatchH2(w0, splat)
            var swapSlot: Int64 = -1
            if (m != 0u64) {
                let hs = slotsArr.hashes
                let es = slotsArr.entries
                while (m != 0u64) {
                    let s = swarFirstLane(m)
                    m &= m - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h) {
                        let e = unsafe { es.getUnchecked(s) }
                        if (key == e.key) {
                            if (modCount != savedMod) {
                                return addReentrant(h, key, value)
                            }
                            let fresh = unsafe { es.getUnchecked(s) }
                            let oldValue: Option<V> = Some(fresh.value)
                            unsafe { es.setUnchecked(s, HashMapEntry<K, V>(fresh.key, value)) }
                            return oldValue
                        }
                        if (modCount != savedMod) {
                            return addReentrant(h, key, value)
                        }
                        if (swapSlot < 0) {
                            swapSlot = s
                        }
                    }
                }
            }
            if (count >= threshold) {
                return addGrowAndInsert(h, key, value)
            }
            let target = swarFirstLane(swarMatchEmptyOrDeleted(w0))
            if (swapSlot >= 0) {
                let prev = unsafe { slotsArr.entries.getUnchecked(swapSlot) }
                slotsArr.insertSlot(target, h, prev.key, prev.value)
                unsafe { slotsArr.entries.setUnchecked(swapSlot, HashMapEntry<K, V>(key, value)) }
            } else {
                slotsArr.insertSlot(target, h, key, value)
            }
            count++
            modCount++
            return Option<V>.None
        }
        let g2Mask = slotsArr.g2Mask
        var g2 = Int64(UInt64(h) >> (slotsArr.g2Shift & 63u64)) & g2Mask
        var step2: Int64 = 0
        var firstTomb: Int64 = -1
        var swapSlot: Int64 = -1
        while (true) {
            let w0 = unsafe { ctrl.getUnchecked(g2) }
            let w1 = unsafe { ctrl.getUnchecked(g2 + 1) }
            var m0 = swarMatchH2(w0, splat)
            var m1 = swarMatchH2(w1, splat)
            if ((m0 | m1) != 0u64) {
                let hs = slotsArr.hashes
                let es = slotsArr.entries
                let base0 = g2 << 3
                while (m0 != 0u64) {
                    let s = base0 | swarFirstLane(m0)
                    m0 &= m0 - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h) {
                        let e = unsafe { es.getUnchecked(s) }
                        if (key == e.key) {
                            if (modCount != savedMod) {
                                return addReentrant(h, key, value)
                            }
                            let fresh = unsafe { es.getUnchecked(s) }
                            let oldValue: Option<V> = Some(fresh.value)
                            unsafe { es.setUnchecked(s, HashMapEntry<K, V>(fresh.key, value)) }
                            return oldValue
                        }
                        if (modCount != savedMod) {
                            return addReentrant(h, key, value)
                        }
                        if (swapSlot < 0) {
                            swapSlot = s
                        }
                    }
                }
                let base1 = base0 + 8
                while (m1 != 0u64) {
                    let s = base1 | swarFirstLane(m1)
                    m1 &= m1 - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h) {
                        let e = unsafe { es.getUnchecked(s) }
                        if (key == e.key) {
                            if (modCount != savedMod) {
                                return addReentrant(h, key, value)
                            }
                            let fresh = unsafe { es.getUnchecked(s) }
                            let oldValue: Option<V> = Some(fresh.value)
                            unsafe { es.setUnchecked(s, HashMapEntry<K, V>(fresh.key, value)) }
                            return oldValue
                        }
                        if (modCount != savedMod) {
                            return addReentrant(h, key, value)
                        }
                        if (swapSlot < 0) {
                            swapSlot = s
                        }
                    }
                }
            }
            let e0 = swarMatchEmpty(w0)
            let e1 = swarMatchEmpty(w1)
            if ((e0 | e1) != 0u64) {
                if (count >= threshold) {
                    return addGrowAndInsert(h, key, value)
                }
                if (firstTomb >= 0) {
                    if (swapSlot >= 0) {
                        let prev = unsafe { slotsArr.entries.getUnchecked(swapSlot) }
                        slotsArr.insertSlot(firstTomb, h, prev.key, prev.value)
                        unsafe { slotsArr.entries.setUnchecked(swapSlot, HashMapEntry<K, V>(key, value)) }
                    } else {
                        slotsArr.insertSlot(firstTomb, h, key, value)
                    }
                    count++
                    modCount++
                    return Option<V>.None
                }
                if (slotsArr.growthLeft <= 0) {
                    return addRehashAndInsert(h, key, value)
                }
                let target: Int64
                if (e0 != 0u64) {
                    let lane = swarFirstLane(e0)
                    let sh = UInt64(lane << 3)
                    target = (g2 << 3) | lane
                    unsafe { ctrl.setUnchecked(g2, (w0 & !(0xFFu64 << sh)) | (tag << sh)) }
                } else {
                    let lane = swarFirstLane(e1)
                    let sh = UInt64(lane << 3)
                    target = ((g2 + 1) << 3) | lane
                    unsafe { ctrl.setUnchecked(g2 + 1, (w1 & !(0xFFu64 << sh)) | (tag << sh)) }
                }
                slotsArr.growthLeft--
                unsafe {
                    slotsArr.hashes.setUnchecked(target, h)
                    if (swapSlot >= 0) {
                        let prev = slotsArr.entries.getUnchecked(swapSlot)
                        slotsArr.entries.setUnchecked(target, prev)
                        slotsArr.entries.setUnchecked(swapSlot, HashMapEntry<K, V>(key, value))
                    } else {
                        slotsArr.entries.setUnchecked(target, HashMapEntry<K, V>(key, value))
                    }
                }
                count++
                modCount++
                return Option<V>.None
            }
            if (firstTomb < 0) {
                let d0 = swarMatchEmptyOrDeleted(w0)
                if (d0 != 0u64) {
                    firstTomb = (g2 << 3) | swarFirstLane(d0)
                } else {
                    let d1 = swarMatchEmptyOrDeleted(w1)
                    if (d1 != 0u64) {
                        firstTomb = ((g2 + 1) << 3) | swarFirstLane(d1)
                    }
                }
            }
            step2 += 2
            g2 = (g2 + step2) & g2Mask
        }
        return Option<V>.None
    }

    @Frozen
    @OverflowWrapping
    private func addGrowAndInsert(h: Int64, key: K, value: V): Option<V> {
        let oldCap = slots.size
        if (oldCap >= HASHMAP_MAX_CAPACITY) {
            if (count >= HASHMAP_MAX_CAPACITY - 1) {
                throw IllegalMemoryException("HashMap capacity limit exceeded.")
            }
            insertAbsentFresh(h, key, value)
            return Option<V>.None
        }
        rehash(oldCap << 1)
        insertAbsentFresh(h, key, value)
        return Option<V>.None
    }

    // Tombstones exhausted growthLeft while count < threshold: clear tombstones at
    // the same capacity when at least cap/8 headroom remains, else double capacity.
    @Frozen
    @OverflowWrapping
    private func addRehashAndInsert(h: Int64, key: K, value: V): Option<V> {
        let oldCap = slots.size
        if (count > threshold - (oldCap >> 3) && oldCap < HASHMAP_MAX_CAPACITY) {
            rehash(oldCap << 1)
        } else {
            rehash(oldCap)
        }
        insertAbsentFresh(h, key, value)
        return Option<V>.None
    }

    @Frozen
    @OverflowWrapping
    private func addReentrant(h: Int64, key: K, value: V): Option<V> {
        let splat = h2Tag(h) * SWAR_ONES
        while (true) {
            if (slots.size == 0) {
                allocateInitial(HASHMAP_MIN_CAPACITY)
            }
            let savedMod = modCount
            let slotsArr = slots
            let cap = slotsArr.size
            let ctrl = slotsArr.ctrl
            var restart = false
            if (cap == HASHMAP_MIN_CAPACITY) {
                let w0 = unsafe { ctrl.getUnchecked(0) }
                var m = swarMatchH2(w0, splat)
                if (m != 0u64) {
                    let hs = slotsArr.hashes
                    let es = slotsArr.entries
                    while (m != 0u64) {
                        let s = swarFirstLane(m)
                        m &= m - 1u64
                        if (unsafe { hs.getUnchecked(s) } == h) {
                            let e = unsafe { es.getUnchecked(s) }
                            if (key == e.key) {
                                if (modCount != savedMod) {
                                    restart = true
                                    break
                                }
                                let fresh = unsafe { es.getUnchecked(s) }
                                let oldValue: Option<V> = Some(fresh.value)
                                unsafe { es.setUnchecked(s, HashMapEntry<K, V>(fresh.key, value)) }
                                return oldValue
                            }
                            if (modCount != savedMod) {
                                restart = true
                                break
                            }
                        }
                    }
                }
                if (restart) { continue }
                if (count >= threshold) {
                    return addGrowAndInsert(h, key, value)
                }
                let target = swarFirstLane(swarMatchEmptyOrDeleted(w0))
                slotsArr.insertSlot(target, h, key, value)
                count++
                modCount++
                return Option<V>.None
            }
            let g2Mask = slotsArr.g2Mask
            var g2 = Int64(UInt64(h) >> (slotsArr.g2Shift & 63u64)) & g2Mask
            var step2: Int64 = 0
            var firstTomb: Int64 = -1
            while (true) {
                let w0 = unsafe { ctrl.getUnchecked(g2) }
                let w1 = unsafe { ctrl.getUnchecked(g2 + 1) }
                var m0 = swarMatchH2(w0, splat)
                var m1 = swarMatchH2(w1, splat)
                if ((m0 | m1) != 0u64) {
                    let hs = slotsArr.hashes
                    let es = slotsArr.entries
                    let base0 = g2 << 3
                    while (m0 != 0u64) {
                        let s = base0 | swarFirstLane(m0)
                        m0 &= m0 - 1u64
                        if (unsafe { hs.getUnchecked(s) } == h) {
                            let e = unsafe { es.getUnchecked(s) }
                            if (key == e.key) {
                                if (modCount != savedMod) {
                                    restart = true
                                    break
                                }
                                let fresh = unsafe { es.getUnchecked(s) }
                                let oldValue: Option<V> = Some(fresh.value)
                                unsafe { es.setUnchecked(s, HashMapEntry<K, V>(fresh.key, value)) }
                                return oldValue
                            }
                            if (modCount != savedMod) {
                                restart = true
                                break
                            }
                        }
                    }
                    if (restart) { break }
                    let base1 = base0 + 8
                    while (m1 != 0u64) {
                        let s = base1 | swarFirstLane(m1)
                        m1 &= m1 - 1u64
                        if (unsafe { hs.getUnchecked(s) } == h) {
                            let e = unsafe { es.getUnchecked(s) }
                            if (key == e.key) {
                                if (modCount != savedMod) {
                                    restart = true
                                    break
                                }
                                let fresh = unsafe { es.getUnchecked(s) }
                                let oldValue: Option<V> = Some(fresh.value)
                                unsafe { es.setUnchecked(s, HashMapEntry<K, V>(fresh.key, value)) }
                                return oldValue
                            }
                            if (modCount != savedMod) {
                                restart = true
                                break
                            }
                        }
                    }
                    if (restart) { break }
                }
                let e0 = swarMatchEmpty(w0)
                let e1 = swarMatchEmpty(w1)
                if ((e0 | e1) != 0u64) {
                    if (count >= threshold) {
                        return addGrowAndInsert(h, key, value)
                    }
                    if (firstTomb >= 0) {
                        slotsArr.insertSlot(firstTomb, h, key, value)
                        count++
                        modCount++
                        return Option<V>.None
                    }
                    if (slotsArr.growthLeft <= 0) {
                        return addRehashAndInsert(h, key, value)
                    }
                    let target = if (e0 != 0u64) {
                        (g2 << 3) | swarFirstLane(e0)
                    } else {
                        ((g2 + 1) << 3) | swarFirstLane(e1)
                    }
                    slotsArr.insertSlot(target, h, key, value)
                    count++
                    modCount++
                    return Option<V>.None
                }
                if (firstTomb < 0) {
                    let d0 = swarMatchEmptyOrDeleted(w0)
                    if (d0 != 0u64) {
                        firstTomb = (g2 << 3) | swarFirstLane(d0)
                    } else {
                        let d1 = swarMatchEmptyOrDeleted(w1)
                        if (d1 != 0u64) {
                            firstTomb = ((g2 + 1) << 3) | swarFirstLane(d1)
                        }
                    }
                }
                step2 += 2
                g2 = (g2 + step2) & g2Mask
            }
        }
        return Option<V>.None
    }

    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave func add(this @local!, key: K @local!, value: V @local!): Option<V> @local! {
        let lookupKey: K @local? = key
        let h = mixHash(lookupKey.hashCode())
        if (slots.size == 0) {
            let cap = HASHMAP_MIN_CAPACITY
            slots = HashMapTable<K, V>(cap) @local!
            threshold = maxLoadForCap(cap)
        }
        let slotsArr = slots
        let cap = slotsArr.size
        let ctrl = slotsArr.ctrl
        let splat = h2Tag(h) * SWAR_ONES
        if (cap == HASHMAP_MIN_CAPACITY) {
            let w0 = unsafe { ctrl.getUnchecked(0) }
            var m = swarMatchH2(w0, splat)
            if (m != 0u64) {
                let hs = slotsArr.hashes
                let es = slotsArr.entries
                while (m != 0u64) {
                    let s = swarFirstLane(m)
                    m &= m - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h) {
                        let e = unsafe { es.getUnchecked(s) }
                        if (lookupKey == e.key) {
                            let oldValue: Option<V> @local! = Option<V>.Some(e.value) @local!
                            unsafe { es.setUnchecked(s, HashMapEntry<K, V>(e.key, value) @local!) }
                            return oldValue
                        }
                    }
                }
            }
            if (count >= threshold) {
                rehash(cap << 1)
                insertAbsentFresh(h, key, value)
                return Option<V>.None
            }
            let target = swarFirstLane(swarMatchEmptyOrDeleted(w0))
            slotsArr.insertSlot(target, h, key, value)
            count++
            modCount++
            return Option<V>.None
        }
        let g2Mask = slotsArr.g2Mask
        var g2 = Int64(UInt64(h) >> (slotsArr.g2Shift & 63u64)) & g2Mask
        var step2: Int64 = 0
        var firstTomb: Int64 = -1
        while (true) {
            let w0 = unsafe { ctrl.getUnchecked(g2) }
            let w1 = unsafe { ctrl.getUnchecked(g2 + 1) }
            var m0 = swarMatchH2(w0, splat)
            var m1 = swarMatchH2(w1, splat)
            if ((m0 | m1) != 0u64) {
                let hs = slotsArr.hashes
                let es = slotsArr.entries
                let base0 = g2 << 3
                while (m0 != 0u64) {
                    let s = base0 | swarFirstLane(m0)
                    m0 &= m0 - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h) {
                        let e = unsafe { es.getUnchecked(s) }
                        if (lookupKey == e.key) {
                            let oldValue: Option<V> @local! = Option<V>.Some(e.value) @local!
                            unsafe { es.setUnchecked(s, HashMapEntry<K, V>(e.key, value) @local!) }
                            return oldValue
                        }
                    }
                }
                let base1 = base0 + 8
                while (m1 != 0u64) {
                    let s = base1 | swarFirstLane(m1)
                    m1 &= m1 - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h) {
                        let e = unsafe { es.getUnchecked(s) }
                        if (lookupKey == e.key) {
                            let oldValue: Option<V> @local! = Option<V>.Some(e.value) @local!
                            unsafe { es.setUnchecked(s, HashMapEntry<K, V>(e.key, value) @local!) }
                            return oldValue
                        }
                    }
                }
            }
            let e0 = swarMatchEmpty(w0)
            let e1 = swarMatchEmpty(w1)
            if ((e0 | e1) != 0u64) {
                if (count >= threshold) {
                    if (cap >= HASHMAP_MAX_CAPACITY) {
                        if (count >= HASHMAP_MAX_CAPACITY - 1) {
                            throw IllegalMemoryException("HashMap capacity limit exceeded.")
                        }
                        insertAbsentFresh(h, key, value)
                        return Option<V>.None
                    }
                    rehash(cap << 1)
                    insertAbsentFresh(h, key, value)
                    return Option<V>.None
                }
                if (firstTomb >= 0) {
                    slotsArr.insertSlot(firstTomb, h, key, value)
                    count++
                    modCount++
                    return Option<V>.None
                }
                if (slotsArr.growthLeft <= 0) {
                    if (count > threshold - (cap >> 3) && cap < HASHMAP_MAX_CAPACITY) {
                        rehash(cap << 1)
                    } else {
                        rehash(cap)
                    }
                    insertAbsentFresh(h, key, value)
                    return Option<V>.None
                }
                let target = if (e0 != 0u64) {
                    (g2 << 3) | swarFirstLane(e0)
                } else {
                    ((g2 + 1) << 3) | swarFirstLane(e1)
                }
                slotsArr.insertSlot(target, h, key, value)
                count++
                modCount++
                return Option<V>.None
            }
            if (firstTomb < 0) {
                let d0 = swarMatchEmptyOrDeleted(w0)
                if (d0 != 0u64) {
                    firstTomb = (g2 << 3) | swarFirstLane(d0)
                } else {
                    let d1 = swarMatchEmptyOrDeleted(w1)
                    if (d1 != 0u64) {
                        firstTomb = ((g2 + 1) << 3) | swarFirstLane(d1)
                    }
                }
            }
            step2 += 2
            g2 = (g2 + step2) & g2Mask
        }
        return Option<V>.None
    }

    /**
     * Associates the specified value with the specified key in this map if the key is absent.
     *
     * @since 0.59.3
     */
    @Frozen
    @OverflowWrapping
    public func addIfAbsent(key: K, value: V): ?V {
        let h = mixHash(key.hashCode())
        if (slots.size == 0) {
            allocateInitial(HASHMAP_MIN_CAPACITY)
        }
        let slotsArr = slots
        let cap = slotsArr.size
        let savedMod = modCount
        let ctrl = slotsArr.ctrl
        let splat = h2Tag(h) * SWAR_ONES
        if (cap == HASHMAP_MIN_CAPACITY) {
            let w0 = unsafe { ctrl.getUnchecked(0) }
            var m = swarMatchH2(w0, splat)
            if (m != 0u64) {
                let hs = slotsArr.hashes
                let es = slotsArr.entries
                while (m != 0u64) {
                    let s = swarFirstLane(m)
                    m &= m - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h) {
                        let e = unsafe { es.getUnchecked(s) }
                        if (key == e.key) {
                            if (modCount == savedMod) {
                                return Some(unsafe { es.getUnchecked(s).value })
                            }
                            return Some(e.value)
                        }
                        if (modCount != savedMod) {
                            return addIfAbsentReentrant(h, key, value)
                        }
                    }
                }
            }
            if (count >= threshold) {
                return addGrowAndInsert(h, key, value)
            }
            let target = swarFirstLane(swarMatchEmptyOrDeleted(w0))
            slotsArr.insertSlot(target, h, key, value)
            count++
            modCount++
            return Option<V>.None
        }
        let g2Mask = slotsArr.g2Mask
        var g2 = Int64(UInt64(h) >> (slotsArr.g2Shift & 63u64)) & g2Mask
        var step2: Int64 = 0
        var firstTomb: Int64 = -1
        while (true) {
            let w0 = unsafe { ctrl.getUnchecked(g2) }
            let w1 = unsafe { ctrl.getUnchecked(g2 + 1) }
            var m0 = swarMatchH2(w0, splat)
            var m1 = swarMatchH2(w1, splat)
            if ((m0 | m1) != 0u64) {
                let hs = slotsArr.hashes
                let es = slotsArr.entries
                let base0 = g2 << 3
                while (m0 != 0u64) {
                    let s = base0 | swarFirstLane(m0)
                    m0 &= m0 - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h) {
                        let e = unsafe { es.getUnchecked(s) }
                        if (key == e.key) {
                            if (modCount == savedMod) {
                                return Some(unsafe { es.getUnchecked(s).value })
                            }
                            return Some(e.value)
                        }
                        if (modCount != savedMod) {
                            return addIfAbsentReentrant(h, key, value)
                        }
                    }
                }
                let base1 = base0 + 8
                while (m1 != 0u64) {
                    let s = base1 | swarFirstLane(m1)
                    m1 &= m1 - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h) {
                        let e = unsafe { es.getUnchecked(s) }
                        if (key == e.key) {
                            if (modCount == savedMod) {
                                return Some(unsafe { es.getUnchecked(s).value })
                            }
                            return Some(e.value)
                        }
                        if (modCount != savedMod) {
                            return addIfAbsentReentrant(h, key, value)
                        }
                    }
                }
            }
            let e0 = swarMatchEmpty(w0)
            let e1 = swarMatchEmpty(w1)
            if ((e0 | e1) != 0u64) {
                if (count >= threshold) {
                    return addGrowAndInsert(h, key, value)
                }
                if (firstTomb >= 0) {
                    slotsArr.insertSlot(firstTomb, h, key, value)
                    count++
                    modCount++
                    return Option<V>.None
                }
                if (slotsArr.growthLeft <= 0) {
                    return addRehashAndInsert(h, key, value)
                }
                let target = if (e0 != 0u64) {
                    (g2 << 3) | swarFirstLane(e0)
                } else {
                    ((g2 + 1) << 3) | swarFirstLane(e1)
                }
                slotsArr.insertSlot(target, h, key, value)
                count++
                modCount++
                return Option<V>.None
            }
            if (firstTomb < 0) {
                let d0 = swarMatchEmptyOrDeleted(w0)
                if (d0 != 0u64) {
                    firstTomb = (g2 << 3) | swarFirstLane(d0)
                } else {
                    let d1 = swarMatchEmptyOrDeleted(w1)
                    if (d1 != 0u64) {
                        firstTomb = ((g2 + 1) << 3) | swarFirstLane(d1)
                    }
                }
            }
            step2 += 2
            g2 = (g2 + step2) & g2Mask
        }
        return Option<V>.None
    }

    @Frozen
    @OverflowWrapping
    private func addIfAbsentReentrant(h: Int64, key: K, value: V): ?V {
        let splat = h2Tag(h) * SWAR_ONES
        while (true) {
            if (slots.size == 0) {
                allocateInitial(HASHMAP_MIN_CAPACITY)
            }
            let savedMod = modCount
            let slotsArr = slots
            let cap = slotsArr.size
            let ctrl = slotsArr.ctrl
            var restart = false
            if (cap == HASHMAP_MIN_CAPACITY) {
                let w0 = unsafe { ctrl.getUnchecked(0) }
                var m = swarMatchH2(w0, splat)
                if (m != 0u64) {
                    let hs = slotsArr.hashes
                    let es = slotsArr.entries
                    while (m != 0u64) {
                        let s = swarFirstLane(m)
                        m &= m - 1u64
                        if (unsafe { hs.getUnchecked(s) } == h) {
                            let e = unsafe { es.getUnchecked(s) }
                            if (key == e.key) {
                                if (modCount == savedMod) {
                                    return Some(unsafe { es.getUnchecked(s).value })
                                }
                                return Some(e.value)
                            }
                            if (modCount != savedMod) {
                                restart = true
                                break
                            }
                        }
                    }
                }
                if (restart) { continue }
                if (count >= threshold) {
                    return addGrowAndInsert(h, key, value)
                }
                let target = swarFirstLane(swarMatchEmptyOrDeleted(w0))
                slotsArr.insertSlot(target, h, key, value)
                count++
                modCount++
                return Option<V>.None
            }
            let g2Mask = slotsArr.g2Mask
            var g2 = Int64(UInt64(h) >> (slotsArr.g2Shift & 63u64)) & g2Mask
            var step2: Int64 = 0
            var firstTomb: Int64 = -1
            while (true) {
                let w0 = unsafe { ctrl.getUnchecked(g2) }
                let w1 = unsafe { ctrl.getUnchecked(g2 + 1) }
                var m0 = swarMatchH2(w0, splat)
                var m1 = swarMatchH2(w1, splat)
                if ((m0 | m1) != 0u64) {
                    let hs = slotsArr.hashes
                    let es = slotsArr.entries
                    let base0 = g2 << 3
                    while (m0 != 0u64) {
                        let s = base0 | swarFirstLane(m0)
                        m0 &= m0 - 1u64
                        if (unsafe { hs.getUnchecked(s) } == h) {
                            let e = unsafe { es.getUnchecked(s) }
                            if (key == e.key) {
                                if (modCount == savedMod) {
                                    return Some(unsafe { es.getUnchecked(s).value })
                                }
                                return Some(e.value)
                            }
                            if (modCount != savedMod) {
                                restart = true
                                break
                            }
                        }
                    }
                    if (restart) { break }
                    let base1 = base0 + 8
                    while (m1 != 0u64) {
                        let s = base1 | swarFirstLane(m1)
                        m1 &= m1 - 1u64
                        if (unsafe { hs.getUnchecked(s) } == h) {
                            let e = unsafe { es.getUnchecked(s) }
                            if (key == e.key) {
                                if (modCount == savedMod) {
                                    return Some(unsafe { es.getUnchecked(s).value })
                                }
                                return Some(e.value)
                            }
                            if (modCount != savedMod) {
                                restart = true
                                break
                            }
                        }
                    }
                    if (restart) { break }
                }
                let e0 = swarMatchEmpty(w0)
                let e1 = swarMatchEmpty(w1)
                if ((e0 | e1) != 0u64) {
                    if (count >= threshold) {
                        return addGrowAndInsert(h, key, value)
                    }
                    if (firstTomb >= 0) {
                        slotsArr.insertSlot(firstTomb, h, key, value)
                        count++
                        modCount++
                        return Option<V>.None
                    }
                    if (slotsArr.growthLeft <= 0) {
                        return addRehashAndInsert(h, key, value)
                    }
                    let target = if (e0 != 0u64) {
                        (g2 << 3) | swarFirstLane(e0)
                    } else {
                        ((g2 + 1) << 3) | swarFirstLane(e1)
                    }
                    slotsArr.insertSlot(target, h, key, value)
                    count++
                    modCount++
                    return Option<V>.None
                }
                if (firstTomb < 0) {
                    let d0 = swarMatchEmptyOrDeleted(w0)
                    if (d0 != 0u64) {
                        firstTomb = (g2 << 3) | swarFirstLane(d0)
                    } else {
                        let d1 = swarMatchEmptyOrDeleted(w1)
                        if (d1 != 0u64) {
                            firstTomb = ((g2 + 1) << 3) | swarFirstLane(d1)
                        }
                    }
                }
                step2 += 2
                g2 = (g2 + step2) & g2Mask
            }
        }
        return Option<V>.None
    }

    /**
     * Replaces the value associated with @p key to @p value if present.
     *
     * @since 0.59.3
     */
    @Frozen
    @OverflowWrapping
    public func replace(key: K, value: V): ?V {
        if (count == 0) {
            return Option<V>.None
        }
        let h = mixHash(key.hashCode())
        let slotsArr = slots
        let cap = slotsArr.size
        let savedMod = modCount
        let ctrl = slotsArr.ctrl
        let splat = h2Tag(h) * SWAR_ONES
        if (cap == HASHMAP_MIN_CAPACITY) {
            var m = swarMatchH2(unsafe { ctrl.getUnchecked(0) }, splat)
            if (m != 0u64) {
                let hs = slotsArr.hashes
                let es = slotsArr.entries
                while (m != 0u64) {
                    let s = swarFirstLane(m)
                    m &= m - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h) {
                        let e = unsafe { es.getUnchecked(s) }
                        if (key == e.key) {
                            if (modCount != savedMod) {
                                return replaceReentrant(h, key, value)
                            }
                            let fresh = unsafe { es.getUnchecked(s) }
                            let oldValue: Option<V> = Some(fresh.value)
                            unsafe { es.setUnchecked(s, HashMapEntry<K, V>(fresh.key, value)) }
                            return oldValue
                        }
                        if (modCount != savedMod) {
                            return replaceReentrant(h, key, value)
                        }
                    }
                }
            }
            return Option<V>.None
        }
        let g2Mask = slotsArr.g2Mask
        var g2 = Int64(UInt64(h) >> (slotsArr.g2Shift & 63u64)) & g2Mask
        var step2: Int64 = 0
        while (true) {
            let w0 = unsafe { ctrl.getUnchecked(g2) }
            let w1 = unsafe { ctrl.getUnchecked(g2 + 1) }
            var m0 = swarMatchH2(w0, splat)
            var m1 = swarMatchH2(w1, splat)
            if ((m0 | m1) != 0u64) {
                let hs = slotsArr.hashes
                let es = slotsArr.entries
                let base0 = g2 << 3
                while (m0 != 0u64) {
                    let s = base0 | swarFirstLane(m0)
                    m0 &= m0 - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h) {
                        let e = unsafe { es.getUnchecked(s) }
                        if (key == e.key) {
                            if (modCount != savedMod) {
                                return replaceReentrant(h, key, value)
                            }
                            let fresh = unsafe { es.getUnchecked(s) }
                            let oldValue: Option<V> = Some(fresh.value)
                            unsafe { es.setUnchecked(s, HashMapEntry<K, V>(fresh.key, value)) }
                            return oldValue
                        }
                        if (modCount != savedMod) {
                            return replaceReentrant(h, key, value)
                        }
                    }
                }
                let base1 = base0 + 8
                while (m1 != 0u64) {
                    let s = base1 | swarFirstLane(m1)
                    m1 &= m1 - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h) {
                        let e = unsafe { es.getUnchecked(s) }
                        if (key == e.key) {
                            if (modCount != savedMod) {
                                return replaceReentrant(h, key, value)
                            }
                            let fresh = unsafe { es.getUnchecked(s) }
                            let oldValue: Option<V> = Some(fresh.value)
                            unsafe { es.setUnchecked(s, HashMapEntry<K, V>(fresh.key, value)) }
                            return oldValue
                        }
                        if (modCount != savedMod) {
                            return replaceReentrant(h, key, value)
                        }
                    }
                }
            }
            if (swarHasEmpty2(w0, w1)) {
                return Option<V>.None
            }
            step2 += 2
            g2 = (g2 + step2) & g2Mask
        }
        return Option<V>.None
    }

    @Frozen
    @OverflowWrapping
    private func replaceReentrant(h: Int64, key: K, value: V): ?V {
        let splat = h2Tag(h) * SWAR_ONES
        while (count > 0) {
            let savedMod = modCount
            let slotsArr = slots
            let cap = slotsArr.size
            let ctrl = slotsArr.ctrl
            var restart = false
            if (cap == HASHMAP_MIN_CAPACITY) {
                var m = swarMatchH2(unsafe { ctrl.getUnchecked(0) }, splat)
                if (m != 0u64) {
                    let hs = slotsArr.hashes
                    let es = slotsArr.entries
                    while (m != 0u64) {
                        let s = swarFirstLane(m)
                        m &= m - 1u64
                        if (unsafe { hs.getUnchecked(s) } == h) {
                            let e = unsafe { es.getUnchecked(s) }
                            if (key == e.key) {
                                if (modCount != savedMod) {
                                    restart = true
                                    break
                                }
                                let fresh = unsafe { es.getUnchecked(s) }
                                let oldValue: Option<V> = Some(fresh.value)
                                unsafe { es.setUnchecked(s, HashMapEntry<K, V>(fresh.key, value)) }
                                return oldValue
                            }
                            if (modCount != savedMod) {
                                restart = true
                                break
                            }
                        }
                    }
                }
                if (restart) { continue }
                return Option<V>.None
            }
            let g2Mask = slotsArr.g2Mask
            var g2 = Int64(UInt64(h) >> (slotsArr.g2Shift & 63u64)) & g2Mask
            var step2: Int64 = 0
            while (true) {
                let w0 = unsafe { ctrl.getUnchecked(g2) }
                let w1 = unsafe { ctrl.getUnchecked(g2 + 1) }
                var m0 = swarMatchH2(w0, splat)
                var m1 = swarMatchH2(w1, splat)
                if ((m0 | m1) != 0u64) {
                    let hs = slotsArr.hashes
                    let es = slotsArr.entries
                    let base0 = g2 << 3
                    while (m0 != 0u64) {
                        let s = base0 | swarFirstLane(m0)
                        m0 &= m0 - 1u64
                        if (unsafe { hs.getUnchecked(s) } == h) {
                            let e = unsafe { es.getUnchecked(s) }
                            if (key == e.key) {
                                if (modCount != savedMod) {
                                    restart = true
                                    break
                                }
                                let fresh = unsafe { es.getUnchecked(s) }
                                let oldValue: Option<V> = Some(fresh.value)
                                unsafe { es.setUnchecked(s, HashMapEntry<K, V>(fresh.key, value)) }
                                return oldValue
                            }
                            if (modCount != savedMod) {
                                restart = true
                                break
                            }
                        }
                    }
                    if (restart) { break }
                    let base1 = base0 + 8
                    while (m1 != 0u64) {
                        let s = base1 | swarFirstLane(m1)
                        m1 &= m1 - 1u64
                        if (unsafe { hs.getUnchecked(s) } == h) {
                            let e = unsafe { es.getUnchecked(s) }
                            if (key == e.key) {
                                if (modCount != savedMod) {
                                    restart = true
                                    break
                                }
                                let fresh = unsafe { es.getUnchecked(s) }
                                let oldValue: Option<V> = Some(fresh.value)
                                unsafe { es.setUnchecked(s, HashMapEntry<K, V>(fresh.key, value)) }
                                return oldValue
                            }
                            if (modCount != savedMod) {
                                restart = true
                                break
                            }
                        }
                    }
                    if (restart) { break }
                }
                if (swarHasEmpty2(w0, w1)) {
                    return Option<V>.None
                }
                step2 += 2
                g2 = (g2 + step2) & g2Mask
            }
        }
        return Option<V>.None
    }

    @Frozen
    @OverflowWrapping
    protected func putWithoutResize(key: K, value: V): Unit {
        let h = mixHash(key.hashCode())
        if (slots.size == 0) {
            allocateInitial(HASHMAP_MIN_CAPACITY)
        }
        let slotsArr = slots
        let cap = slotsArr.size
        let ctrl = slotsArr.ctrl
        let splat = h2Tag(h) * SWAR_ONES
        if (cap == HASHMAP_MIN_CAPACITY) {
            let w0 = unsafe { ctrl.getUnchecked(0) }
            var m = swarMatchH2(w0, splat)
            if (m != 0u64) {
                let hs = slotsArr.hashes
                let es = slotsArr.entries
                while (m != 0u64) {
                    let s = swarFirstLane(m)
                    m &= m - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h) {
                        let e = unsafe { es.getUnchecked(s) }
                        if (key == e.key) {
                            unsafe { es.setUnchecked(s, HashMapEntry<K, V>(e.key, value)) }
                            return
                        }
                    }
                }
            }
            if (count >= threshold) {
                addGrowAndInsert(h, key, value)
                return
            }
            let target = swarFirstLane(swarMatchEmptyOrDeleted(w0))
            slotsArr.insertSlot(target, h, key, value)
            count++
            modCount++
            return
        }
        let g2Mask = slotsArr.g2Mask
        var g2 = Int64(UInt64(h) >> (slotsArr.g2Shift & 63u64)) & g2Mask
        var step2: Int64 = 0
        var firstTomb: Int64 = -1
        while (true) {
            let w0 = unsafe { ctrl.getUnchecked(g2) }
            let w1 = unsafe { ctrl.getUnchecked(g2 + 1) }
            var m0 = swarMatchH2(w0, splat)
            var m1 = swarMatchH2(w1, splat)
            if ((m0 | m1) != 0u64) {
                let hs = slotsArr.hashes
                let es = slotsArr.entries
                let base0 = g2 << 3
                while (m0 != 0u64) {
                    let s = base0 | swarFirstLane(m0)
                    m0 &= m0 - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h) {
                        let e = unsafe { es.getUnchecked(s) }
                        if (key == e.key) {
                            unsafe { es.setUnchecked(s, HashMapEntry<K, V>(e.key, value)) }
                            return
                        }
                    }
                }
                let base1 = base0 + 8
                while (m1 != 0u64) {
                    let s = base1 | swarFirstLane(m1)
                    m1 &= m1 - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h) {
                        let e = unsafe { es.getUnchecked(s) }
                        if (key == e.key) {
                            unsafe { es.setUnchecked(s, HashMapEntry<K, V>(e.key, value)) }
                            return
                        }
                    }
                }
            }
            let e0 = swarMatchEmpty(w0)
            let e1 = swarMatchEmpty(w1)
            if ((e0 | e1) != 0u64) {
                if (count >= threshold) {
                    addGrowAndInsert(h, key, value)
                    return
                }
                if (firstTomb >= 0) {
                    slotsArr.insertSlot(firstTomb, h, key, value)
                    count++
                    modCount++
                    return
                }
                if (slotsArr.growthLeft <= 0) {
                    addRehashAndInsert(h, key, value)
                    return
                }
                let target = if (e0 != 0u64) {
                    (g2 << 3) | swarFirstLane(e0)
                } else {
                    ((g2 + 1) << 3) | swarFirstLane(e1)
                }
                slotsArr.insertSlot(target, h, key, value)
                count++
                modCount++
                return
            }
            if (firstTomb < 0) {
                let d0 = swarMatchEmptyOrDeleted(w0)
                if (d0 != 0u64) {
                    firstTomb = (g2 << 3) | swarFirstLane(d0)
                } else {
                    let d1 = swarMatchEmptyOrDeleted(w1)
                    if (d1 != 0u64) {
                        firstTomb = ((g2 + 1) << 3) | swarFirstLane(d1)
                    }
                }
            }
            step2 += 2
            g2 = (g2 + step2) & g2Mask
        }
    }

    @When[local_mode_api == "on"]
    @Frozen
    @OverflowWrapping
    protected exclave func putWithoutResize(this @local!, key: K @local!, value: V @local!): Unit {
        let _ = add(key, value)
    }

    /**
     * A view of a single entry in a hashmap, which can be empty or has a value.
     *
     * @since 0.45.1
     */
    @Frozen
    @OverflowWrapping
    public func entryView(key: K): MapEntryView<K, V> {
        let h = mixHash(key.hashCode())
        if (count == 0) {
            return HashMapEntryView<K, V>(true, key, h, -1, this)
        }
        let splat = h2Tag(h) * SWAR_ONES
        while (count > 0) {
            let savedMod = modCount
            let slotsArr = slots
            let cap = slotsArr.size
            let ctrl = slotsArr.ctrl
            var restart = false
            if (cap == HASHMAP_MIN_CAPACITY) {
                var m = swarMatchH2(unsafe { ctrl.getUnchecked(0) }, splat)
                if (m != 0u64) {
                    let hs = slotsArr.hashes
                    let es = slotsArr.entries
                    while (m != 0u64) {
                        let s = swarFirstLane(m)
                        m &= m - 1u64
                        if (unsafe { hs.getUnchecked(s) } == h) {
                            if (key == unsafe { es.getUnchecked(s).key }) {
                                if (modCount != savedMod) {
                                    restart = true
                                    break
                                }
                                return HashMapEntryView<K, V>(false, key, h, s, this)
                            }
                            if (modCount != savedMod) {
                                restart = true
                                break
                            }
                        }
                    }
                }
                if (restart) { continue }
                return HashMapEntryView<K, V>(true, key, h, -1, this)
            }
            let g2Mask = slotsArr.g2Mask
            var g2 = Int64(UInt64(h) >> (slotsArr.g2Shift & 63u64)) & g2Mask
            var step2: Int64 = 0
            while (true) {
                let w0 = unsafe { ctrl.getUnchecked(g2) }
                let w1 = unsafe { ctrl.getUnchecked(g2 + 1) }
                var m0 = swarMatchH2(w0, splat)
                var m1 = swarMatchH2(w1, splat)
                if ((m0 | m1) != 0u64) {
                    let hs = slotsArr.hashes
                    let es = slotsArr.entries
                    let base0 = g2 << 3
                    while (m0 != 0u64) {
                        let s = base0 | swarFirstLane(m0)
                        m0 &= m0 - 1u64
                        if (unsafe { hs.getUnchecked(s) } == h) {
                            if (key == unsafe { es.getUnchecked(s).key }) {
                                if (modCount != savedMod) {
                                    restart = true
                                    break
                                }
                                return HashMapEntryView<K, V>(false, key, h, s, this)
                            }
                            if (modCount != savedMod) {
                                restart = true
                                break
                            }
                        }
                    }
                    if (restart) { break }
                    let base1 = base0 + 8
                    while (m1 != 0u64) {
                        let s = base1 | swarFirstLane(m1)
                        m1 &= m1 - 1u64
                        if (unsafe { hs.getUnchecked(s) } == h) {
                            if (key == unsafe { es.getUnchecked(s).key }) {
                                if (modCount != savedMod) {
                                    restart = true
                                    break
                                }
                                return HashMapEntryView<K, V>(false, key, h, s, this)
                            }
                            if (modCount != savedMod) {
                                restart = true
                                break
                            }
                        }
                    }
                    if (restart) { break }
                }
                if (swarHasEmpty2(w0, w1)) {
                    return HashMapEntryView<K, V>(true, key, h, -1, this)
                }
                step2 += 2
                g2 = (g2 + step2) & g2Mask
            }
        }
        return HashMapEntryView<K, V>(true, key, h, -1, this)
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave func entryView(this @local!, key: K @local!): MapEntryView<K, V> @local! {
        HashMapLocalEntryView<K, V>(this, key) @local!
    }

    @Frozen
    @When[local_mode_api == "on"]
    public exclave func entryView(this @local?, key: K @local!): MapEntryView<K, V> @local? {
        match (key) { case _ => () }
        throw UnimplementedException("HashMap.entryView() with a @local? receiver is unavailable: " +
            "a shared local reference cannot be promoted to the owned reference a view must hold.")
    }

    /**
     * Transfer specified elements for traversal and assign values in sequence.
     *
     * @since 0.18.4
     */
    @Frozen
    public func add(all!: Collection<(K, V)>): Unit {
        let need = all.size
        if (need > 0) {
            let room = threshold - count
            if (need > room) {
                let required = if (count >= HASHMAP_MAX_LOAD_LIMIT || need > HASHMAP_MAX_LOAD_LIMIT - count) {
                    HASHMAP_MAX_LOAD_LIMIT
                } else {
                    count + need
                }
                let newCap = tableSizeForCapacity(required)
                if (newCap > slots.size) {
                    rehash(newCap)
                }
            }
        }
        for ((k, v) in all) {
            add(k, v)
        }
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave func add(this @local!, all!: Collection<(K, V)> @local!) {
        for ((k, v) in all) {
            add(k, v)
        }
    }

    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave func addIfAbsent(this @local!, key: K @local!, value: V @local!): ?V @local! {
        let lookupKey: K @local? = key
        let h = mixHash(lookupKey.hashCode())
        if (slots.size == 0) {
            let cap = HASHMAP_MIN_CAPACITY
            slots = HashMapTable<K, V>(cap) @local!
            threshold = maxLoadForCap(cap)
        }
        let slotsArr = slots
        let cap = slotsArr.size
        let ctrl = slotsArr.ctrl
        let splat = h2Tag(h) * SWAR_ONES
        if (cap == HASHMAP_MIN_CAPACITY) {
            let w0 = unsafe { ctrl.getUnchecked(0) }
            var m = swarMatchH2(w0, splat)
            if (m != 0u64) {
                let hs = slotsArr.hashes
                let es = slotsArr.entries
                while (m != 0u64) {
                    let s = swarFirstLane(m)
                    m &= m - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h) {
                        let e = unsafe { es.getUnchecked(s) }
                        if (lookupKey == e.key) {
                            let existing: Option<V> @local! = Option<V>.Some(e.value) @local!
                            return existing
                        }
                    }
                }
            }
            if (count >= threshold) {
                rehash(cap << 1)
                insertAbsentFresh(h, key, value)
                return Option<V>.None
            }
            let target = swarFirstLane(swarMatchEmptyOrDeleted(w0))
            slotsArr.insertSlot(target, h, key, value)
            count++
            modCount++
            return Option<V>.None
        }
        let g2Mask = slotsArr.g2Mask
        var g2 = Int64(UInt64(h) >> (slotsArr.g2Shift & 63u64)) & g2Mask
        var step2: Int64 = 0
        var firstTomb: Int64 = -1
        while (true) {
            let w0 = unsafe { ctrl.getUnchecked(g2) }
            let w1 = unsafe { ctrl.getUnchecked(g2 + 1) }
            var m0 = swarMatchH2(w0, splat)
            var m1 = swarMatchH2(w1, splat)
            if ((m0 | m1) != 0u64) {
                let hs = slotsArr.hashes
                let es = slotsArr.entries
                let base0 = g2 << 3
                while (m0 != 0u64) {
                    let s = base0 | swarFirstLane(m0)
                    m0 &= m0 - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h) {
                        let e = unsafe { es.getUnchecked(s) }
                        if (lookupKey == e.key) {
                            let existing: Option<V> @local! = Option<V>.Some(e.value) @local!
                            return existing
                        }
                    }
                }
                let base1 = base0 + 8
                while (m1 != 0u64) {
                    let s = base1 | swarFirstLane(m1)
                    m1 &= m1 - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h) {
                        let e = unsafe { es.getUnchecked(s) }
                        if (lookupKey == e.key) {
                            let existing: Option<V> @local! = Option<V>.Some(e.value) @local!
                            return existing
                        }
                    }
                }
            }
            let e0 = swarMatchEmpty(w0)
            let e1 = swarMatchEmpty(w1)
            if ((e0 | e1) != 0u64) {
                if (count >= threshold) {
                    if (cap >= HASHMAP_MAX_CAPACITY) {
                        if (count >= HASHMAP_MAX_CAPACITY - 1) {
                            throw IllegalMemoryException("HashMap capacity limit exceeded.")
                        }
                        insertAbsentFresh(h, key, value)
                        return Option<V>.None
                    }
                    rehash(cap << 1)
                    insertAbsentFresh(h, key, value)
                    return Option<V>.None
                }
                if (firstTomb >= 0) {
                    slotsArr.insertSlot(firstTomb, h, key, value)
                    count++
                    modCount++
                    return Option<V>.None
                }
                if (slotsArr.growthLeft <= 0) {
                    if (count > threshold - (cap >> 3) && cap < HASHMAP_MAX_CAPACITY) {
                        rehash(cap << 1)
                    } else {
                        rehash(cap)
                    }
                    insertAbsentFresh(h, key, value)
                    return Option<V>.None
                }
                let target = if (e0 != 0u64) {
                    (g2 << 3) | swarFirstLane(e0)
                } else {
                    ((g2 + 1) << 3) | swarFirstLane(e1)
                }
                slotsArr.insertSlot(target, h, key, value)
                count++
                modCount++
                return Option<V>.None
            }
            if (firstTomb < 0) {
                let d0 = swarMatchEmptyOrDeleted(w0)
                if (d0 != 0u64) {
                    firstTomb = (g2 << 3) | swarFirstLane(d0)
                } else {
                    let d1 = swarMatchEmptyOrDeleted(w1)
                    if (d1 != 0u64) {
                        firstTomb = ((g2 + 1) << 3) | swarFirstLane(d1)
                    }
                }
            }
            step2 += 2
            g2 = (g2 + step2) & g2Mask
        }
        return Option<V>.None
    }

    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave func replace(this @local!, key: K @local!, value: V @local!): ?V @local! {
        if (count == 0) {
            return Option<V>.None
        }
        let lookupKey: K @local? = key
        let h = mixHash(lookupKey.hashCode())
        let slotsArr = slots
        let cap = slotsArr.size
        let ctrl = slotsArr.ctrl
        let splat = h2Tag(h) * SWAR_ONES
        if (cap == HASHMAP_MIN_CAPACITY) {
            var m = swarMatchH2(unsafe { ctrl.getUnchecked(0) }, splat)
            if (m != 0u64) {
                let hs = slotsArr.hashes
                let es = slotsArr.entries
                while (m != 0u64) {
                    let s = swarFirstLane(m)
                    m &= m - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h) {
                        let e = unsafe { es.getUnchecked(s) }
                        if (lookupKey == e.key) {
                            let oldValue: Option<V> @local! = Option<V>.Some(e.value) @local!
                            unsafe { es.setUnchecked(s, HashMapEntry<K, V>(e.key, value) @local!) }
                            return oldValue
                        }
                    }
                }
            }
            return Option<V>.None
        }
        let g2Mask = slotsArr.g2Mask
        var g2 = Int64(UInt64(h) >> (slotsArr.g2Shift & 63u64)) & g2Mask
        var step2: Int64 = 0
        while (true) {
            let w0 = unsafe { ctrl.getUnchecked(g2) }
            let w1 = unsafe { ctrl.getUnchecked(g2 + 1) }
            var m0 = swarMatchH2(w0, splat)
            var m1 = swarMatchH2(w1, splat)
            if ((m0 | m1) != 0u64) {
                let hs = slotsArr.hashes
                let es = slotsArr.entries
                let base0 = g2 << 3
                while (m0 != 0u64) {
                    let s = base0 | swarFirstLane(m0)
                    m0 &= m0 - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h) {
                        let e = unsafe { es.getUnchecked(s) }
                        if (lookupKey == e.key) {
                            let oldValue: Option<V> @local! = Option<V>.Some(e.value) @local!
                            unsafe { es.setUnchecked(s, HashMapEntry<K, V>(e.key, value) @local!) }
                            return oldValue
                        }
                    }
                }
                let base1 = base0 + 8
                while (m1 != 0u64) {
                    let s = base1 | swarFirstLane(m1)
                    m1 &= m1 - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h) {
                        let e = unsafe { es.getUnchecked(s) }
                        if (lookupKey == e.key) {
                            let oldValue: Option<V> @local! = Option<V>.Some(e.value) @local!
                            unsafe { es.setUnchecked(s, HashMapEntry<K, V>(e.key, value) @local!) }
                            return oldValue
                        }
                    }
                }
            }
            if (swarHasEmpty2(w0, w1)) {
                return Option<V>.None
            }
            step2 += 2
            g2 = (g2 + step2) & g2Mask
        }
        return Option<V>.None
    }

    /**
     * Removes the key-value pair corresponding to the key based on the specified key from this mapping, if one exists.
     *
     * @since 0.18.4
     */
    @Frozen
    @OverflowWrapping
    public func remove(key: K): Option<V> {
        if (count == 0) {
            return None
        }
        let h = mixHash(key.hashCode())
        let slotsArr = slots
        let cap = slotsArr.size
        let savedMod = modCount
        let ctrl = slotsArr.ctrl
        let splat = h2Tag(h) * SWAR_ONES
        if (cap == HASHMAP_MIN_CAPACITY) {
            var m = swarMatchH2(unsafe { ctrl.getUnchecked(0) }, splat)
            if (m != 0u64) {
                let hs = slotsArr.hashes
                let es = slotsArr.entries
                while (m != 0u64) {
                    let s = swarFirstLane(m)
                    m &= m - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h) {
                        let e = unsafe { es.getUnchecked(s) }
                        if (key == e.key) {
                            if (modCount != savedMod) {
                                return removeReentrant(h, key)
                            }
                            let removedVal = unsafe { es.getUnchecked(s).value }
                            removeAtSlot(s)
                            return Some(removedVal)
                        }
                        if (modCount != savedMod) {
                            return removeReentrant(h, key)
                        }
                    }
                }
            }
            return None
        }
        let g2Mask = slotsArr.g2Mask
        var g2 = Int64(UInt64(h) >> (slotsArr.g2Shift & 63u64)) & g2Mask
        var step2: Int64 = 0
        while (true) {
            let w0 = unsafe { ctrl.getUnchecked(g2) }
            let w1 = unsafe { ctrl.getUnchecked(g2 + 1) }
            var m0 = swarMatchH2(w0, splat)
            var m1 = swarMatchH2(w1, splat)
            if ((m0 | m1) != 0u64) {
                let hs = slotsArr.hashes
                let es = slotsArr.entries
                let base0 = g2 << 3
                while (m0 != 0u64) {
                    let s = base0 | swarFirstLane(m0)
                    m0 &= m0 - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h) {
                        let e = unsafe { es.getUnchecked(s) }
                        if (key == e.key) {
                            if (modCount != savedMod) {
                                return removeReentrant(h, key)
                            }
                            let removedVal = unsafe { es.getUnchecked(s).value }
                            removeAtSlot(s)
                            return Some(removedVal)
                        }
                        if (modCount != savedMod) {
                            return removeReentrant(h, key)
                        }
                    }
                }
                let base1 = base0 + 8
                while (m1 != 0u64) {
                    let s = base1 | swarFirstLane(m1)
                    m1 &= m1 - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h) {
                        let e = unsafe { es.getUnchecked(s) }
                        if (key == e.key) {
                            if (modCount != savedMod) {
                                return removeReentrant(h, key)
                            }
                            let removedVal = unsafe { es.getUnchecked(s).value }
                            removeAtSlot(s)
                            return Some(removedVal)
                        }
                        if (modCount != savedMod) {
                            return removeReentrant(h, key)
                        }
                    }
                }
            }
            if (swarHasEmpty2(w0, w1)) {
                return None
            }
            step2 += 2
            g2 = (g2 + step2) & g2Mask
        }
        return None
    }

    @Frozen
    @OverflowWrapping
    private func removeReentrant(h: Int64, key: K): Option<V> {
        let splat = h2Tag(h) * SWAR_ONES
        while (count > 0) {
            let savedMod = modCount
            let slotsArr = slots
            let cap = slotsArr.size
            let ctrl = slotsArr.ctrl
            var restart = false
            if (cap == HASHMAP_MIN_CAPACITY) {
                var m = swarMatchH2(unsafe { ctrl.getUnchecked(0) }, splat)
                if (m != 0u64) {
                    let hs = slotsArr.hashes
                    let es = slotsArr.entries
                    while (m != 0u64) {
                        let s = swarFirstLane(m)
                        m &= m - 1u64
                        if (unsafe { hs.getUnchecked(s) } == h) {
                            let e = unsafe { es.getUnchecked(s) }
                            if (key == e.key) {
                                if (modCount != savedMod) {
                                    restart = true
                                    break
                                }
                                let removedVal = unsafe { es.getUnchecked(s).value }
                                removeAtSlot(s)
                                return Some(removedVal)
                            }
                            if (modCount != savedMod) {
                                restart = true
                                break
                            }
                        }
                    }
                }
                if (restart) { continue }
                return None
            }
            let g2Mask = slotsArr.g2Mask
            var g2 = Int64(UInt64(h) >> (slotsArr.g2Shift & 63u64)) & g2Mask
            var step2: Int64 = 0
            while (true) {
                let w0 = unsafe { ctrl.getUnchecked(g2) }
                let w1 = unsafe { ctrl.getUnchecked(g2 + 1) }
                var m0 = swarMatchH2(w0, splat)
                var m1 = swarMatchH2(w1, splat)
                if ((m0 | m1) != 0u64) {
                    let hs = slotsArr.hashes
                    let es = slotsArr.entries
                    let base0 = g2 << 3
                    while (m0 != 0u64) {
                        let s = base0 | swarFirstLane(m0)
                        m0 &= m0 - 1u64
                        if (unsafe { hs.getUnchecked(s) } == h) {
                            let e = unsafe { es.getUnchecked(s) }
                            if (key == e.key) {
                                if (modCount != savedMod) {
                                    restart = true
                                    break
                                }
                                let removedVal = unsafe { es.getUnchecked(s).value }
                                removeAtSlot(s)
                                return Some(removedVal)
                            }
                            if (modCount != savedMod) {
                                restart = true
                                break
                            }
                        }
                    }
                    if (restart) { break }
                    let base1 = base0 + 8
                    while (m1 != 0u64) {
                        let s = base1 | swarFirstLane(m1)
                        m1 &= m1 - 1u64
                        if (unsafe { hs.getUnchecked(s) } == h) {
                            let e = unsafe { es.getUnchecked(s) }
                            if (key == e.key) {
                                if (modCount != savedMod) {
                                    restart = true
                                    break
                                }
                                let removedVal = unsafe { es.getUnchecked(s).value }
                                removeAtSlot(s)
                                return Some(removedVal)
                            }
                            if (modCount != savedMod) {
                                restart = true
                                break
                            }
                        }
                    }
                    if (restart) { break }
                }
                if (swarHasEmpty2(w0, w1)) {
                    return None
                }
                step2 += 2
                g2 = (g2 + step2) & g2Mask
            }
        }
        return None
    }

    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave func remove(this @local!, key: K @local?): Option<V> @local! {
        if (count == 0) {
            return Option<V>.None
        }
        let h = mixHash(key.hashCode())
        let slotsArr = slots
        let cap = slotsArr.size
        let ctrl = slotsArr.ctrl
        let splat = h2Tag(h) * SWAR_ONES
        if (cap == HASHMAP_MIN_CAPACITY) {
            var m = swarMatchH2(unsafe { ctrl.getUnchecked(0) }, splat)
            if (m != 0u64) {
                let hs = slotsArr.hashes
                let es = slotsArr.entries
                while (m != 0u64) {
                    let s = swarFirstLane(m)
                    m &= m - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h) {
                        let e = unsafe { es.getUnchecked(s) }
                        if (key == e.key) {
                            let removedVal: V @local! = e.value
                            removeAtSlot(s)
                            return Option<V>.Some(removedVal) @local!
                        }
                    }
                }
            }
            return Option<V>.None
        }
        let g2Mask = slotsArr.g2Mask
        var g2 = Int64(UInt64(h) >> (slotsArr.g2Shift & 63u64)) & g2Mask
        var step2: Int64 = 0
        while (true) {
            let w0 = unsafe { ctrl.getUnchecked(g2) }
            let w1 = unsafe { ctrl.getUnchecked(g2 + 1) }
            var m0 = swarMatchH2(w0, splat)
            var m1 = swarMatchH2(w1, splat)
            if ((m0 | m1) != 0u64) {
                let hs = slotsArr.hashes
                let es = slotsArr.entries
                let base0 = g2 << 3
                while (m0 != 0u64) {
                    let s = base0 | swarFirstLane(m0)
                    m0 &= m0 - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h) {
                        let e = unsafe { es.getUnchecked(s) }
                        if (key == e.key) {
                            let removedVal: V @local! = e.value
                            removeAtSlot(s)
                            return Option<V>.Some(removedVal) @local!
                        }
                    }
                }
                let base1 = base0 + 8
                while (m1 != 0u64) {
                    let s = base1 | swarFirstLane(m1)
                    m1 &= m1 - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h) {
                        let e = unsafe { es.getUnchecked(s) }
                        if (key == e.key) {
                            let removedVal: V @local! = e.value
                            removeAtSlot(s)
                            return Option<V>.Some(removedVal) @local!
                        }
                    }
                }
            }
            if (swarHasEmpty2(w0, w1)) {
                return Option<V>.None
            }
            step2 += 2
            g2 = (g2 + step2) & g2Mask
        }
        return Option<V>.None
    }

    @Frozen
    public func remove(all!: Collection<K>): Unit {
        if (let view: HashMapKeys<K, V> <- all && refEq(this, view.map)) {
            if (!isEmpty()) { clear() }
            return
        }
        for (key in all) {
            remove(key)
        }
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave func remove(this @local!, all!: Collection<K> @local?) {
        if (let view: HashMapKeysLocal<K, V> <- all && refEq(this, view.map)) {
            if (!isEmpty()) { clear() }
            return
        }
        for (key in all) {
            remove(key)
        }
    }

    /**
     * Transfer a lambda expression and delete the corresponding key value if the condition is met.
     *
     * @since 0.18.4
     */
    @Frozen
    @OverflowWrapping
    public func removeIf(predicate: (K, V) -> Bool): Unit {
        if (count == 0) {
            return
        }
        let hs = slots.hashes
        let es = slots.entries
        var lockVersion = modCount
        var i = 0
        while (i < hs.size) {
            let h = unsafe { hs.getUnchecked(i) }
            if ((h & 1) != 0) {
                let e = unsafe { es.getUnchecked(i) }
                let shouldRemove = predicate(e.key, e.value)
                if (lockVersion != modCount) {
                    throw ConcurrentModificationException("The predicate cannot contain a modify operation.")
                }
                if (shouldRemove) {
                    removeAtSlot(i)
                    lockVersion = modCount
                }
            }
            i++
        }
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave func removeIf(this @local!, predicate: ((K @local?, V @local?) -> Bool) @local?) {
        if (count == 0) {
            return
        }
        let hs = slots.hashes
        let es = slots.entries
        var lockVersion = modCount
        var i = 0
        while (i < hs.size) {
            let h = unsafe { hs.getUnchecked(i) }
            if ((h & 1) != 0) {
                let e = unsafe { es.getUnchecked(i) }
                let shouldRemove = predicate(e.key, e.value)
                if (lockVersion != modCount) {
                    throw ConcurrentModificationException("The predicate cannot contain a modify operation.")
                }
                if (shouldRemove) {
                    removeAtSlot(i)
                    lockVersion = modCount
                }
            }
            i++
        }
    }

    /**
     * Clear all key-value pairs.
     *
     * @since 0.18.4
     */
    @Frozen
    @OverflowWrapping
    public func clear(): Unit {
        if (count > 0) {
            slots.ctrl.fill(SWAR_HIGH)
            slots.hashes.fill(0)
            slots.entries.fill(HashMapEntry<K, V>())
            slots.growthLeft = threshold
            count = 0
        }
        modCount++
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave func clear(this @local!) {
        if (count > 0) {
            slots.ctrl.fill(SWAR_HIGH)
            slots.hashes.fill(0)
            slots.entries.fill(HashMapEntry<K, V>() @local!)
            slots.growthLeft = threshold
            count = 0
        }
        modCount++
    }

    /**
     * Reserves capacity for at least additional more elements to be inserted in this hashmap.
     *
     * @since 0.18.4
     */
    @Frozen
    public func reserve(additional: Int64): Unit {
        if (additional <= 0) {
            return
        }
        let required = if (count >= HASHMAP_MAX_LOAD_LIMIT || HASHMAP_MAX_LOAD_LIMIT - count < additional) {
            HASHMAP_MAX_LOAD_LIMIT
        } else {
            count + additional
        }
        if (required <= threshold) {
            return
        }
        rehash(tableSizeForCapacity(required))
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave func reserve(this @local!, additional: Int64) {
        if (additional <= 0) {
            return
        }
        let required = if (count >= HASHMAP_MAX_LOAD_LIMIT || HASHMAP_MAX_LOAD_LIMIT - count < additional) {
            HASHMAP_MAX_LOAD_LIMIT
        } else {
            count + additional
        }
        if (required <= threshold) {
            return
        }
        rehash(tableSizeForCapacity(required))
    }

    @Frozen
    public prop capacity: Int64 {
        get() {
            return slots.size
        }
    }

    @Frozen
    @When[local_mode_api == "on"]
    public prop capacity: Int64 @local? {
        get() {
            return slots.size
        }
    }

    @Frozen
    public func contains(all!: Collection<K>): Bool {
        for (key in all where !contains(key)) {
            return false
        }
        return true
    }
    @Frozen
    @When[local_mode_api == "on"]
    public func contains(this @local?, all!: Collection<K> @local?): Bool {
        for (key in all) {
            if (!contains(key)) {
                return false
            }
        }
        return true
    }

    /**
     * Checks whether the mapping relationship corresponding to the specified key exists in this mapping.
     *
     * @since 0.18.4
     */
    @Frozen
    @OverflowWrapping
    public func contains(key: K): Bool {
        if (count == 0) {
            return false
        }
        let h = mixHash(key.hashCode())
        let slotsArr = slots
        let ctrl = slotsArr.ctrl
        let g2 = Int64(UInt64(h) >> (slotsArr.g2Shift & 63u64)) & slotsArr.g2Mask
        let splat = h2Tag(h) * SWAR_ONES
        let w0 = unsafe { ctrl.getUnchecked(g2) }
        let w1 = unsafe { ctrl.getUnchecked(g2 + 1) }
        var m0 = swarMatchH2(w0, splat)
        var m1 = swarMatchH2(w1, splat)
        if ((m0 | m1) == 0u64) {
            if (swarHasEmpty2(w0, w1)) {
                return false
            }
            return containsOverflow(slotsArr, h, splat, g2, key)
        }
        let hs = slotsArr.hashes
        let es = slotsArr.entries
        let savedMod = modCount
        let base0 = g2 << 3
        while (m0 != 0u64) {
            let s = base0 | swarFirstLane(m0)
            m0 &= m0 - 1u64
            if (unsafe { hs.getUnchecked(s) } == h) {
                if (key == unsafe { es.getUnchecked(s).key }) {
                    return true
                }
                if (modCount != savedMod) {
                    return containsReentrant(h, key)
                }
            }
        }
        let base1 = base0 + 8
        while (m1 != 0u64) {
            let s = base1 | swarFirstLane(m1)
            m1 &= m1 - 1u64
            if (unsafe { hs.getUnchecked(s) } == h) {
                if (key == unsafe { es.getUnchecked(s).key }) {
                    return true
                }
                if (modCount != savedMod) {
                    return containsReentrant(h, key)
                }
            }
        }
        if (swarHasEmpty2(w0, w1)) {
            return false
        }
        return containsOverflow(slotsArr, h, splat, g2, key)
    }

    @Frozen
    @OverflowWrapping
    private func containsOverflow(slotsArr: HashMapTable<K, V>, h: Int64, splat: UInt64, startG2: Int64, key: K): Bool {
        let ctrl = slotsArr.ctrl
        let g2Mask = slotsArr.g2Mask
        var g2 = startG2
        var step2: Int64 = 0
        let savedMod = modCount
        while (true) {
            step2 += 2
            g2 = (g2 + step2) & g2Mask
            let w0 = unsafe { ctrl.getUnchecked(g2) }
            let w1 = unsafe { ctrl.getUnchecked(g2 + 1) }
            var m0 = swarMatchH2(w0, splat)
            var m1 = swarMatchH2(w1, splat)
            if ((m0 | m1) != 0u64) {
                let hs = slotsArr.hashes
                let es = slotsArr.entries
                let base0 = g2 << 3
                while (m0 != 0u64) {
                    let s = base0 | swarFirstLane(m0)
                    m0 &= m0 - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h) {
                        if (key == unsafe { es.getUnchecked(s).key }) {
                            return true
                        }
                        if (modCount != savedMod) {
                            return containsReentrant(h, key)
                        }
                    }
                }
                let base1 = base0 + 8
                while (m1 != 0u64) {
                    let s = base1 | swarFirstLane(m1)
                    m1 &= m1 - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h) {
                        if (key == unsafe { es.getUnchecked(s).key }) {
                            return true
                        }
                        if (modCount != savedMod) {
                            return containsReentrant(h, key)
                        }
                    }
                }
            }
            if (swarHasEmpty2(w0, w1)) {
                return false
            }
        }
        return false
    }

    @Frozen
    @OverflowWrapping
    private func containsReentrant(h: Int64, key: K): Bool {
        let splat = h2Tag(h) * SWAR_ONES
        while (count > 0) {
            let savedMod = modCount
            let slotsArr = slots
            let cap = slotsArr.size
            let ctrl = slotsArr.ctrl
            var restart = false
            if (cap == HASHMAP_MIN_CAPACITY) {
                var m = swarMatchH2(unsafe { ctrl.getUnchecked(0) }, splat)
                if (m != 0u64) {
                    let hs = slotsArr.hashes
                    let es = slotsArr.entries
                    while (m != 0u64) {
                        let s = swarFirstLane(m)
                        m &= m - 1u64
                        if (unsafe { hs.getUnchecked(s) } == h) {
                            if (key == unsafe { es.getUnchecked(s).key }) {
                                return true
                            }
                            if (modCount != savedMod) {
                                restart = true
                                break
                            }
                        }
                    }
                }
                if (restart) { continue }
                return false
            }
            let g2Mask = slotsArr.g2Mask
            var g2 = Int64(UInt64(h) >> (slotsArr.g2Shift & 63u64)) & g2Mask
            var step2: Int64 = 0
            while (true) {
                let w0 = unsafe { ctrl.getUnchecked(g2) }
                let w1 = unsafe { ctrl.getUnchecked(g2 + 1) }
                var m0 = swarMatchH2(w0, splat)
                var m1 = swarMatchH2(w1, splat)
                if ((m0 | m1) != 0u64) {
                    let hs = slotsArr.hashes
                    let es = slotsArr.entries
                    let base0 = g2 << 3
                    while (m0 != 0u64) {
                        let s = base0 | swarFirstLane(m0)
                        m0 &= m0 - 1u64
                        if (unsafe { hs.getUnchecked(s) } == h) {
                            if (key == unsafe { es.getUnchecked(s).key }) {
                                return true
                            }
                            if (modCount != savedMod) {
                                restart = true
                                break
                            }
                        }
                    }
                    if (restart) { break }
                    let base1 = base0 + 8
                    while (m1 != 0u64) {
                        let s = base1 | swarFirstLane(m1)
                        m1 &= m1 - 1u64
                        if (unsafe { hs.getUnchecked(s) } == h) {
                            if (key == unsafe { es.getUnchecked(s).key }) {
                                return true
                            }
                            if (modCount != savedMod) {
                                restart = true
                                break
                            }
                        }
                    }
                    if (restart) { break }
                }
                if (swarHasEmpty2(w0, w1)) {
                    return false
                }
                step2 += 2
                g2 = (g2 + step2) & g2Mask
            }
        }
        return false
    }

    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public func contains(this @local?, key: K @local?): Bool {
        if (count == 0) {
            return false
        }
        let h = mixHash(key.hashCode())
        let slotsArr = slots
        let cap = slotsArr.size
        let ctrl = slotsArr.ctrl
        let splat = h2Tag(h) * SWAR_ONES
        if (cap == HASHMAP_MIN_CAPACITY) {
            var m = swarMatchH2(unsafe { ctrl.getUnchecked(0) }, splat)
            if (m != 0u64) {
                let hs = slotsArr.hashes
                let es = slotsArr.entries
                while (m != 0u64) {
                    let s = swarFirstLane(m)
                    m &= m - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h && key == unsafe { es.getUnchecked(s).key }) {
                        return true
                    }
                }
            }
            return false
        }
        let g2Mask = slotsArr.g2Mask
        var g2 = Int64(UInt64(h) >> (slotsArr.g2Shift & 63u64)) & g2Mask
        var step2: Int64 = 0
        while (true) {
            let w0 = unsafe { ctrl.getUnchecked(g2) }
            let w1 = unsafe { ctrl.getUnchecked(g2 + 1) }
            var m0 = swarMatchH2(w0, splat)
            var m1 = swarMatchH2(w1, splat)
            if ((m0 | m1) != 0u64) {
                let hs = slotsArr.hashes
                let es = slotsArr.entries
                let base0 = g2 << 3
                while (m0 != 0u64) {
                    let s = base0 | swarFirstLane(m0)
                    m0 &= m0 - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h && key == unsafe { es.getUnchecked(s).key }) {
                        return true
                    }
                }
                let base1 = base0 + 8
                while (m1 != 0u64) {
                    let s = base1 | swarFirstLane(m1)
                    m1 &= m1 - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h && key == unsafe { es.getUnchecked(s).key }) {
                        return true
                    }
                }
            }
            if (swarHasEmpty2(w0, w1)) {
                return false
            }
            step2 += 2
            g2 = (g2 + step2) & g2Mask
        }
        return false
    }

    @Frozen
    public func clone(): HashMap<K, V> {
        return HashMap<K, V>(this)
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave func clone(this @local!): HashMap<K, V> @local! {
        let newSlots: HashMapTable<K, V> @local! = HashMapTable<K, V>(slots) @local!
        HashMap<K, V>(newSlots, count, threshold, modCount)
    }

    @Frozen
    public func keys(): EquatableCollection<K> {
        return HashMapKeys<K, V>(this)
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave func keys(this @local!): EquatableCollection<K> @local! {
        HashMapKeysLocal<K, V>(this) @local!
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave func keys(this @local?): EquatableCollection<K> @local? {
        HashMapKeysLocal<K, V>(this) @local?
    }

    @Frozen
    public func values(): Collection<V> {
        return HashMapValues<K, V>(this)
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave func values(this @local!): Collection<V> @local! {
        HashMapValuesLocal<K, V>(this) @local!
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave func values(this @local?): Collection<V> @local? {
        HashMapValuesLocal<K, V>(this) @local?
    }

    @When[env != "ohos"]
    @OverflowWrapping
    public func mapValues<R>(transform: (K, V) -> R): HashMap<K, R> {
        var newMap = HashMap<K, R>(this.count)
        if (this.count == 0) {
            return newMap
        }
        let hs = slots.hashes
        let es = slots.entries
        let len = hs.size
        var i = 0
        while (i < len) {
            if ((unsafe { hs.getUnchecked(i) } & 1) != 0) {
                let e = unsafe { es.getUnchecked(i) }
                newMap.putWithoutResize(e.key, transform(e.key, e.value))
            }
            i++
        }
        return newMap
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave func mapValues<R>(this @local!, transform: ((K @local?, V @local?) -> R @local!) @local?):
        HashMap<K, R> @local! {
        let newMap: HashMap<K, R> @local! = HashMap<K, R>(this.count) @local!
        if (this.count == 0) {
            return newMap
        }
        let hs = slots.hashes
        let es = slots.entries
        let len = hs.size
        var i = 0
        while (i < len) {
            if ((unsafe { hs.getUnchecked(i) } & 1) != 0) {
                let e = unsafe { es.getUnchecked(i) }
                let nv: R @local! = transform(e.key, e.value)
                newMap.putWithoutResize(e.key, nv)
            }
            i++
        }
        newMap
    }

    @When[env != "ohos"]
    @OverflowWrapping
    public func mapValues<R>(transform: (V) -> R): HashMap<K, R> {
        var newMap = HashMap<K, R>(this.count)
        if (this.count == 0) {
            return newMap
        }
        let hs = slots.hashes
        let es = slots.entries
        let len = hs.size
        var i = 0
        while (i < len) {
            if ((unsafe { hs.getUnchecked(i) } & 1) != 0) {
                let e = unsafe { es.getUnchecked(i) }
                newMap.putWithoutResize(e.key, transform(e.value))
            }
            i++
        }
        return newMap
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave func mapValues<R>(this @local!, transform: ((V @local?) -> R @local!) @local?):
        HashMap<K, R> @local! {
        let newMap: HashMap<K, R> @local! = HashMap<K, R>(this.count) @local!
        if (this.count == 0) {
            return newMap
        }
        let hs = slots.hashes
        let es = slots.entries
        let len = hs.size
        var i = 0
        while (i < len) {
            if ((unsafe { hs.getUnchecked(i) } & 1) != 0) {
                let e = unsafe { es.getUnchecked(i) }
                let nv: R @local! = transform(e.value)
                newMap.putWithoutResize(e.key, nv)
            }
            i++
        }
        newMap
    }

    @When[env != "ohos"]
    @OverflowWrapping
    public func filter(predicate: (K, V) -> Bool): HashMap<K, V> {
        var newMap = HashMap<K, V>(this.count)
        if (this.count == 0) {
            return newMap
        }
        let hs = slots.hashes
        let es = slots.entries
        let len = hs.size
        var i = 0
        while (i < len) {
            if ((unsafe { hs.getUnchecked(i) } & 1) != 0) {
                let e = unsafe { es.getUnchecked(i) }
                if (predicate(e.key, e.value)) {
                    newMap.putWithoutResize(e.key, e.value)
                }
            }
            i++
        }
        return newMap
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave func filter(this @local!, predicate: ((K @local?, V @local?) -> Bool) @local?):
        HashMap<K, V> @local! {
        let newMap: HashMap<K, V> @local! = HashMap<K, V>(this.count) @local!
        if (this.count == 0) {
            return newMap
        }
        let hs = slots.hashes
        let es = slots.entries
        let len = hs.size
        var i = 0
        while (i < len) {
            if ((unsafe { hs.getUnchecked(i) } & 1) != 0) {
                let e = unsafe { es.getUnchecked(i) }
                if (predicate(e.key, e.value)) {
                    newMap.putWithoutResize(e.key, e.value)
                }
            }
            i++
        }
        newMap
    }

    @When[env != "ohos"]
    @Frozen
    @OverflowWrapping
    public func forEach(action: (K, V) -> Unit): Unit {
        if (count == 0) {
            return
        }
        let hs = slots.hashes
        let es = slots.entries
        let len = hs.size
        var i = 0
        while (i < len) {
            if ((unsafe { hs.getUnchecked(i) } & 1) != 0) {
                let e = unsafe { es.getUnchecked(i) }
                action(e.key, e.value)
            }
            i++
        }
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public func forEach(this @local?, action: ((K @local?, V @local?) -> Unit) @local?) {
        if (count == 0) {
            return
        }
        let hs = slots.hashes
        let es = slots.entries
        let len = hs.size
        var i = 0
        while (i < len) {
            if ((unsafe { hs.getUnchecked(i) } & 1) != 0) {
                let e = unsafe { es.getUnchecked(i) }
                action(e.key, e.value)
            }
            i++
        }
    }

    @When[env != "ohos"]
    @OverflowWrapping
    public func all(predicate: (K, V) -> Bool): Bool {
        if (count == 0) {
            return true
        }
        let hs = slots.hashes
        let es = slots.entries
        let len = hs.size
        var i = 0
        while (i < len) {
            if ((unsafe { hs.getUnchecked(i) } & 1) != 0) {
                let e = unsafe { es.getUnchecked(i) }
                if (!predicate(e.key, e.value)) {
                    return false
                }
            }
            i++
        }
        return true
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public func all(this @local?, predicate: ((K @local?, V @local?) -> Bool) @local?): Bool {
        if (count == 0) {
            return true
        }
        let hs = slots.hashes
        let es = slots.entries
        let len = hs.size
        var i = 0
        while (i < len) {
            if ((unsafe { hs.getUnchecked(i) } & 1) != 0) {
                let e = unsafe { es.getUnchecked(i) }
                if (!predicate(e.key, e.value)) {
                    return false
                }
            }
            i++
        }
        return true
    }

    @When[env != "ohos"]
    @OverflowWrapping
    public func any(predicate: (K, V) -> Bool): Bool {
        if (count == 0) {
            return false
        }
        let hs = slots.hashes
        let es = slots.entries
        let len = hs.size
        var i = 0
        while (i < len) {
            if ((unsafe { hs.getUnchecked(i) } & 1) != 0) {
                let e = unsafe { es.getUnchecked(i) }
                if (predicate(e.key, e.value)) {
                    return true
                }
            }
            i++
        }
        return false
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public func any(this @local?, predicate: ((K @local?, V @local?) -> Bool) @local?): Bool {
        if (count == 0) {
            return false
        }
        let hs = slots.hashes
        let es = slots.entries
        let len = hs.size
        var i = 0
        while (i < len) {
            if ((unsafe { hs.getUnchecked(i) } & 1) != 0) {
                let e = unsafe { es.getUnchecked(i) }
                if (predicate(e.key, e.value)) {
                    return true
                }
            }
            i++
        }
        return false
    }

    @When[env != "ohos"]
    @OverflowWrapping
    public func none(predicate: (K, V) -> Bool): Bool {
        return !any(predicate)
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public func none(this @local?, predicate: ((K @local?, V @local?) -> Bool) @local?): Bool {
        if (count == 0) {
            return true
        }
        let hs = slots.hashes
        let es = slots.entries
        let len = hs.size
        var i = 0
        while (i < len) {
            if ((unsafe { hs.getUnchecked(i) } & 1) != 0) {
                let e = unsafe { es.getUnchecked(i) }
                if (predicate(e.key, e.value)) {
                    return false
                }
            }
            i++
        }
        return true
    }

    @When[env != "ohos"]
    @OverflowWrapping
    public func fold<R>(initial: R, operation: (R, K, V) -> R): R {
        var result: R = initial
        if (count == 0) {
            return result
        }
        let hs = slots.hashes
        let es = slots.entries
        let len = hs.size
        var i = 0
        while (i < len) {
            if ((unsafe { hs.getUnchecked(i) } & 1) != 0) {
                let e = unsafe { es.getUnchecked(i) }
                result = operation(result, e.key, e.value)
            }
            i++
        }
        return result
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave func fold<R>(this @local!, initial: R @local!,
        operation: ((R @local!, K @local?, V @local?) -> R @local!) @local?): R @local! {
        var result: R @local! = initial
        if (count == 0) {
            return result
        }
        let hs = slots.hashes
        let es = slots.entries
        let len = hs.size
        var i = 0
        while (i < len) {
            if ((unsafe { hs.getUnchecked(i) } & 1) != 0) {
                let e = unsafe { es.getUnchecked(i) }
                result = operation(result, e.key, e.value)
            }
            i++
        }
        result
    }

    @When[env != "ohos"]
    @OverflowWrapping
    public func reduce(operation: (V, V) -> V): Option<V> {
        if (count == 0) {
            return None<V>
        }
        let hs = slots.hashes
        let es = slots.entries
        let len = hs.size
        var i = 0
        var result = unsafe { zeroValue<V>() }
        while (i < len) {
            let h = unsafe { hs.getUnchecked(i) }
            i++
            if ((h & 1) != 0) {
                result = unsafe { es.getUnchecked(i - 1).value }
                break
            }
        }
        while (i < len) {
            if ((unsafe { hs.getUnchecked(i) } & 1) != 0) {
                result = operation(result, unsafe { es.getUnchecked(i).value })
            }
            i++
        }
        return Some(result)
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave func reduce(this @local!, operation: ((V @local!, V @local?) -> V @local!) @local?):
        Option<V> @local! {
        if (count == 0) {
            return Option<V>.None
        }
        let hs = slots.hashes
        let es = slots.entries
        let len = hs.size
        var i = 0
        var result: V @local! = unsafe { zeroValue2<V>() }
        while (i < len) {
            let h = unsafe { hs.getUnchecked(i) }
            i++
            if ((h & 1) != 0) {
                result = unsafe { es.getUnchecked(i - 1).value }
                break
            }
        }
        while (i < len) {
            if ((unsafe { hs.getUnchecked(i) } & 1) != 0) {
                result = operation(result, unsafe { es.getUnchecked(i).value })
            }
            i++
        }
        Option<V>.Some(result) @local!
    }

    @Frozen
    @OverflowWrapping
    public operator func [](key: K): V {
        if (count == 0) {
            throw NoneValueException("Value does not exist.")
        }
        let h = mixHash(key.hashCode())
        let slotsArr = slots
        let cap = slotsArr.size
        let savedMod = modCount
        let ctrl = slotsArr.ctrl
        let splat = h2Tag(h) * SWAR_ONES
        if (cap == HASHMAP_MIN_CAPACITY) {
            var m = swarMatchH2(unsafe { ctrl.getUnchecked(0) }, splat)
            if (m != 0u64) {
                let hs = slotsArr.hashes
                let es = slotsArr.entries
                while (m != 0u64) {
                    let s = swarFirstLane(m)
                    m &= m - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h) {
                        let e = unsafe { es.getUnchecked(s) }
                        if (key == e.key) {
                            if (modCount == savedMod) {
                                return unsafe { es.getUnchecked(s).value }
                            }
                            return e.value
                        }
                        if (modCount != savedMod) {
                            return match (getReentrant(h, key)) {
                                case Some(v) => v
                                case None => throw NoneValueException("Value does not exist.")
                            }
                        }
                    }
                }
            }
            throw NoneValueException("Value does not exist.")
        }
        let g2Mask = slotsArr.g2Mask
        var g2 = Int64(UInt64(h) >> (slotsArr.g2Shift & 63u64)) & g2Mask
        var step2: Int64 = 0
        while (true) {
            let w0 = unsafe { ctrl.getUnchecked(g2) }
            let w1 = unsafe { ctrl.getUnchecked(g2 + 1) }
            var m0 = swarMatchH2(w0, splat)
            var m1 = swarMatchH2(w1, splat)
            if ((m0 | m1) != 0u64) {
                let hs = slotsArr.hashes
                let es = slotsArr.entries
                let base0 = g2 << 3
                while (m0 != 0u64) {
                    let s = base0 | swarFirstLane(m0)
                    m0 &= m0 - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h) {
                        let e = unsafe { es.getUnchecked(s) }
                        if (key == e.key) {
                            if (modCount == savedMod) {
                                return unsafe { es.getUnchecked(s).value }
                            }
                            return e.value
                        }
                        if (modCount != savedMod) {
                            return match (getReentrant(h, key)) {
                                case Some(v) => v
                                case None => throw NoneValueException("Value does not exist.")
                            }
                        }
                    }
                }
                let base1 = base0 + 8
                while (m1 != 0u64) {
                    let s = base1 | swarFirstLane(m1)
                    m1 &= m1 - 1u64
                    if (unsafe { hs.getUnchecked(s) } == h) {
                        let e = unsafe { es.getUnchecked(s) }
                        if (key == e.key) {
                            if (modCount == savedMod) {
                                return unsafe { es.getUnchecked(s).value }
                            }
                            return e.value
                        }
                        if (modCount != savedMod) {
                            return match (getReentrant(h, key)) {
                                case Some(v) => v
                                case None => throw NoneValueException("Value does not exist.")
                            }
                        }
                    }
                }
            }
            if (swarHasEmpty2(w0, w1)) {
                throw NoneValueException("Value does not exist.")
            }
            step2 += 2
            g2 = (g2 + step2) & g2Mask
        }
        throw NoneValueException("Value does not exist.")
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave operator func [](this @local!, key: K @local?): V @local! {
        match (get(key)) {
            case Some(v) => v
            case None => throw NoneValueException("Value does not exist!\n")
        }
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave operator func [](this @local?, key: K @local?): V @local? {
        match (get(key)) {
            case Some(v) => v
            case None => throw NoneValueException("Value does not exist!\n")
        }
    }

    @Frozen
    public operator func [](key: K, value!: V): Unit {
        add(key, value)
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave operator func [](this @local!, key: K @local!, value!: V @local!): Unit {
        add(key, value)
    }

    @Frozen
    public prop size: Int64 {
        get() {
            return count
        }
    }
    @Frozen
    @When[local_mode_api == "on"]
    public prop size: Int64 @local? {
        get() {
            return count
        }
    }

    @Frozen
    public func iterator(): HashMapIterator<K, V> {
        return HashMapIterator<K, V>(this)
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave func iterator(this @local!): HashMapIterator<K, V> @local! {
        return HashMapIterator<K, V>(this)
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave func iterator(this @local?): HashMapIterator<K, V> @local? {
        return HashMapIterator<K, V>(this)
    }

    @Frozen
    public func isEmpty(): Bool {
        return count == 0
    }
    @Frozen
    @When[local_mode_api == "on"]
    public func isEmpty(this @local?): Bool {
        return count == 0
    }

    @Frozen
    func version(): Int64 {
        return modCount
    }
    @When[local_mode_api == "on"]
    @Frozen
    func version(this @local!): Int64 {
        return modCount
    }
    @When[local_mode_api == "on"]
    @Frozen
    func version(this @local?): Int64 {
        return modCount
    }

    @Frozen
    @OverflowWrapping
    public func toArray(): Array<(K, V)> {
        let n = count
        if (n == 0) {
            return Array<(K, V)>()
        }
        let arr = Array<(K, V)>(n, repeat: unsafe { (zeroValue<K>(), zeroValue<V>()) })
        // Both EMPTY and DELETED have the high bit set. Drain live lanes in
        // ascending order, matching the iterator without loading any hashes.
        let ctrl = slots.ctrl
        let es = slots.entries
        var index = 0
        var wi = 0
        while (index < n) {
            var mask = !unsafe { ctrl.getUnchecked(wi) } & SWAR_HIGH
            while (mask != 0u64) {
                let slot = (wi << 3) + swarFirstLane(mask)
                let e = unsafe { es.getUnchecked(slot) }
                unsafe { arr.setUnchecked(index, (e.key, e.value)) }
                index++
                mask &= mask - 1u64
            }
            wi++
        }
        return arr
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave func toArray(this @local!): Array<(K, V)> @local! {
        let n = count
        let arr: Array<(K, V)> @local! =
            Array<(K, V)>(n, repeat: unsafe { (zeroValue2<K>(), zeroValue2<V>()) }) @local!
        if (n == 0) {
            return arr
        }
        let hs = slots.hashes
        let es = slots.entries
        let len = hs.size
        var index = 0
        var i = 0
        while (i < len) {
            if ((unsafe { hs.getUnchecked(i) } & 1) != 0) {
                let e = unsafe { es.getUnchecked(i) }
                let pair: (K, V) @local! = (e.key, e.value)
                arr[index] = pair
                index++
            }
            i++
        }
        arr
    }

    @Frozen
    @When[local_mode_api == "on"]
    public exclave func toArray(this @local?): Array<(K, V)> @local? {
        throw UnimplementedException("HashMap.toArray() is unavailable for a @local? receiver; " +
            "call it on the @local! form.")
    }

    // Rebuild the aligned 16-way SwissTable index in one pass using cached hashes.
    @Frozen
    @OverflowWrapping
    private func rehash(newCap: Int64): Unit {
        let newSlots = HashMapTable<K, V>(newCap)
        let newCtrl = newSlots.ctrl
        let newHashes = newSlots.hashes
        let newEntries = newSlots.entries
        let oldHashes = slots.hashes
        let oldEntries = slots.entries
        let oldLen = oldHashes.size
        var i: Int64 = 0
        if (newCap == HASHMAP_MIN_CAPACITY) {
            var pos: Int64 = 0
            var w0: UInt64 = SWAR_HIGH
            while (i < oldLen) {
                let h = unsafe { oldHashes.getUnchecked(i) }
                if ((h & 1) != 0) {
                    let sh = UInt64(pos << 3)
                    w0 = (w0 & !(0xFFu64 << sh)) | (h2Tag(h) << sh)
                    unsafe {
                        newHashes.setUnchecked(pos, h)
                        newEntries.setUnchecked(pos, oldEntries.getUnchecked(i))
                    }
                    pos++
                }
                i++
            }
            unsafe { newCtrl.setUnchecked(0, w0) }
        } else {
            let newMask = newSlots.g2Mask
            let newShift = newSlots.g2Shift
            var moved: Int64 = 0
            while (moved < count) {
                let h = unsafe { oldHashes.getUnchecked(i) }
                if ((h & 1) != 0) {
                    var g2 = Int64(UInt64(h) >> (newShift & 63u64)) & newMask
                    var step2: Int64 = 0
                    var s: Int64 = 0
                    let tag = h2Tag(h)
                    while (true) {
                        let w0 = unsafe { newCtrl.getUnchecked(g2) }
                        let e0 = swarMatchEmptyOrDeleted(w0)
                        if (e0 != 0u64) {
                            let lane = swarFirstLane(e0)
                            let sh = UInt64(lane << 3)
                            unsafe { newCtrl.setUnchecked(g2, (w0 & !(0xFFu64 << sh)) | (tag << sh)) }
                            s = (g2 << 3) | lane
                            break
                        }
                        let w1 = unsafe { newCtrl.getUnchecked(g2 + 1) }
                        let e1 = swarMatchEmptyOrDeleted(w1)
                        if (e1 != 0u64) {
                            let lane = swarFirstLane(e1)
                            let sh = UInt64(lane << 3)
                            unsafe { newCtrl.setUnchecked(g2 + 1, (w1 & !(0xFFu64 << sh)) | (tag << sh)) }
                            s = ((g2 + 1) << 3) | lane
                            break
                        }
                        step2 += 2
                        g2 = (g2 + step2) & newMask
                    }
                    unsafe {
                        newHashes.setUnchecked(s, h)
                        newEntries.setUnchecked(s, oldEntries.getUnchecked(i))
                    }
                    moved++
                }
                i++
            }
        }
        newSlots.growthLeft = maxLoadForCap(newCap) - count
        slots = newSlots
        threshold = maxLoadForCap(newCap)
        modCount++
    }

    @When[local_mode_api == "on"]
    @Frozen
    @OverflowWrapping
    private exclave func rehash(this @local!, newCap: Int64): Unit {
        let newSlots: HashMapTable<K, V> @local! = HashMapTable<K, V>(newCap) @local!
        let newCtrl = newSlots.ctrl
        let oldHashes = slots.hashes
        let oldEntries = slots.entries
        let oldLen = oldHashes.size
        var i: Int64 = 0
        if (newCap == HASHMAP_MIN_CAPACITY) {
            var pos: Int64 = 0
            while (i < oldLen) {
                let h = unsafe { oldHashes.getUnchecked(i) }
                if ((h & 1) != 0) {
                    newSlots.writeCtrlByte(pos, h2Tag(h))
                    unsafe {
                        newSlots.hashes.setUnchecked(pos, h)
                        newSlots.entries.setUnchecked(pos, oldEntries.getUnchecked(i))
                    }
                    pos++
                }
                i++
            }
        } else {
            let newMask = newSlots.g2Mask
            let newShift = newSlots.g2Shift
            var moved: Int64 = 0
            while (moved < count) {
                let h = unsafe { oldHashes.getUnchecked(i) }
                if ((h & 1) != 0) {
                    var g2 = Int64(UInt64(h) >> (newShift & 63u64)) & newMask
                    var step2: Int64 = 0
                    var s: Int64 = 0
                    let tag = h2Tag(h)
                    while (true) {
                        let w0 = unsafe { newCtrl.getUnchecked(g2) }
                        let e0 = swarMatchEmptyOrDeleted(w0)
                        if (e0 != 0u64) {
                            let lane = swarFirstLane(e0)
                            let sh = UInt64(lane << 3)
                            unsafe { newCtrl.setUnchecked(g2, (w0 & !(0xFFu64 << sh)) | (tag << sh)) }
                            s = (g2 << 3) | lane
                            break
                        }
                        let w1 = unsafe { newCtrl.getUnchecked(g2 + 1) }
                        let e1 = swarMatchEmptyOrDeleted(w1)
                        if (e1 != 0u64) {
                            let lane = swarFirstLane(e1)
                            let sh = UInt64(lane << 3)
                            unsafe { newCtrl.setUnchecked(g2 + 1, (w1 & !(0xFFu64 << sh)) | (tag << sh)) }
                            s = ((g2 + 1) << 3) | lane
                            break
                        }
                        step2 += 2
                        g2 = (g2 + step2) & newMask
                    }
                    unsafe {
                        newSlots.hashes.setUnchecked(s, h)
                        newSlots.entries.setUnchecked(s, oldEntries.getUnchecked(i))
                    }
                    moved++
                }
                i++
            }
        }
        newSlots.growthLeft = maxLoadForCap(newCap) - count
        slots = newSlots
        threshold = maxLoadForCap(newCap)
        modCount++
    }

    // Copies this map into the table that re-inserting every entry would allocate, reusing the cached hashes.
    @Frozen
    @OverflowWrapping
    func compactClone(): HashMap<K, V> {
        if (slots.size == tableSizeForCapacity(count)) {
            return HashMap<K, V>(this)
        }
        let copy = HashMap<K, V>(count)
        if (count > 0) {
            let oldHashes = slots.hashes
            let oldEntries = slots.entries
            let len = oldHashes.size
            var i = 0
            while (i < len) {
                let h = unsafe { oldHashes.getUnchecked(i) }
                if ((h & 1) != 0) {
                    let e = unsafe { oldEntries.getUnchecked(i) }
                    copy.insertAbsentFresh(h, e.key, e.value)
                }
                i++
            }
        }
        return copy
    }

    @Frozen
    @OverflowWrapping
    private func insertAbsentFresh(h: Int64, key: K, value: V): Int64 {
        let slotsArr = slots
        let cap = slotsArr.size
        let ctrl = slotsArr.ctrl
        if (cap == HASHMAP_MIN_CAPACITY) {
            let target = swarFirstLane(swarMatchEmptyOrDeleted(unsafe { ctrl.getUnchecked(0) }))
            slotsArr.insertSlot(target, h, key, value)
            count++
            modCount++
            return target
        }
        let g2Mask = slotsArr.g2Mask
        var g2 = Int64(UInt64(h) >> (slotsArr.g2Shift & 63u64)) & g2Mask
        var step2: Int64 = 0
        while (true) {
            let e0 = swarMatchEmptyOrDeleted(unsafe { ctrl.getUnchecked(g2) })
            if (e0 != 0u64) {
                let target = (g2 << 3) | swarFirstLane(e0)
                slotsArr.insertSlot(target, h, key, value)
                count++
                modCount++
                return target
            }
            let e1 = swarMatchEmptyOrDeleted(unsafe { ctrl.getUnchecked(g2 + 1) })
            if (e1 != 0u64) {
                let target = ((g2 + 1) << 3) | swarFirstLane(e1)
                slotsArr.insertSlot(target, h, key, value)
                count++
                modCount++
                return target
            }
            step2 += 2
            g2 = (g2 + step2) & g2Mask
        }
        return -1
    }

    @When[local_mode_api == "on"]
    @Frozen
    @OverflowWrapping
    private exclave func insertAbsentFresh(this @local!, h: Int64, key: K @local!, value: V @local!): Unit {
        let slotsArr = slots
        let cap = slotsArr.size
        let ctrl = slotsArr.ctrl
        if (cap == HASHMAP_MIN_CAPACITY) {
            let target = swarFirstLane(swarMatchEmptyOrDeleted(unsafe { ctrl.getUnchecked(0) }))
            slotsArr.insertSlot(target, h, key, value)
            count++
            modCount++
            return
        }
        let g2Mask = slotsArr.g2Mask
        var g2 = Int64(UInt64(h) >> (slotsArr.g2Shift & 63u64)) & g2Mask
        var step2: Int64 = 0
        while (true) {
            let e0 = swarMatchEmptyOrDeleted(unsafe { ctrl.getUnchecked(g2) })
            if (e0 != 0u64) {
                let target = (g2 << 3) | swarFirstLane(e0)
                slotsArr.insertSlot(target, h, key, value)
                count++
                modCount++
                return
            }
            let e1 = swarMatchEmptyOrDeleted(unsafe { ctrl.getUnchecked(g2 + 1) })
            if (e1 != 0u64) {
                let target = ((g2 + 1) << 3) | swarFirstLane(e1)
                slotsArr.insertSlot(target, h, key, value)
                count++
                modCount++
                return
            }
            step2 += 2
            g2 = (g2 + step2) & g2Mask
        }
    }

    @Frozen
    @OverflowWrapping
    func insertAbsentWithHash(h: Int64, key: K, value: V): Int64 {
        if (slots.size == 0) {
            allocateInitial(HASHMAP_MIN_CAPACITY)
            return insertAbsentFresh(h, key, value)
        }
        if (count >= threshold) {
            let oldCap = slots.size
            if (oldCap >= HASHMAP_MAX_CAPACITY) {
                if (count >= HASHMAP_MAX_CAPACITY - 1) {
                    throw IllegalMemoryException("HashMap capacity limit exceeded.")
                }
                return insertAbsentFresh(h, key, value)
            }
            rehash(oldCap << 1)
            return insertAbsentFresh(h, key, value)
        }
        if (slots.growthLeft <= 0) {
            let oldCap = slots.size
            if (count > threshold - (oldCap >> 3) && oldCap < HASHMAP_MAX_CAPACITY) {
                rehash(oldCap << 1)
            } else {
                rehash(oldCap)
            }
            return insertAbsentFresh(h, key, value)
        }
        return insertAbsentFresh(h, key, value)
    }

    @Frozen
    @OverflowWrapping
    func removeAtSlot(slotIdx: Int64): Unit {
        slots.erase(slotIdx)
        count--
        modCount++
    }

    @When[local_mode_api == "on"]
    @Frozen
    @OverflowWrapping
    private exclave func removeAtSlot(this @local!, slotIdx: Int64): Unit {
        slots.erase(slotIdx)
        count--
        modCount++
    }
}

extend<K, V> HashMap<K, V> <: ToString where V <: ToString, K <: ToString {
    @Frozen
    public func toString(): String {
        if (size == 0) {
            return "[]"
        }
        let sb = StringBuilder("[")
        let it = iterator()
        var tmp: (K, V) = it.next().getOrThrow()
        while (let Some(next) <- it.next()) {
            sb.append(r'(')
            sb.append(tmp[0])
            unsafe { sb.appendFromUtf8Unchecked(", ".toArray()) }
            sb.append(tmp[1])
            unsafe { sb.appendFromUtf8Unchecked("), ".toArray()) }
            tmp = next
        }
        sb.append(r'(')
        sb.append(tmp[0])
        unsafe { sb.appendFromUtf8Unchecked(", ".toArray()) }
        sb.append(tmp[1])
        unsafe { sb.appendFromUtf8Unchecked(")]".toArray()) }
        return sb.toString()
    }

    @Frozen
    @When[local_mode_api == "on"]
    public exclave func toString(this @local?): String @local! {
        let builder: StringBuilder @local! = StringBuilder() @local!
        builder.append("[")
        var first = true
        for ((k, v) in this) {
            if (!first) {
                builder.append(", ")
            }
            first = false
            builder.append("(")
            builder.append(k)
            builder.append(", ")
            builder.append(v)
            builder.append(")")
        }
        builder.append("]")
        let view: StringBuilder @local? = builder
        return view.toString()
    }
}

extend<K, V> HashMap<K, V> <: Equatable<HashMap<K, V>> where V <: Equatable<V> {
    @Frozen
    public operator func ==(right: HashMap<K, V>): Bool {
        if (refEq(this, right)) {
            return true
        }
        if (size != right.size) {
            return false
        }
        for ((leftKey, leftValue) in this) {
            var a = match (right.get(leftKey)) {
                case Some(v) => v
                case None => return false
            }
            if (a != leftValue) {
                return false
            }
        }
        return true
    }

    @Frozen
    @When[local_mode_api == "on"]
    public operator func ==(this @local?, right: HashMap<K, V> @local?): Bool {
        if (this.size != right.size) {
            return false
        }
        for ((k, v) in this) {
            match (right.get(k)) {
                case Some(rv) =>
                    if (v != rv) {
                        return false
                    }
                case None =>
                    return false
            }
        }
        return true
    }

    @Frozen
    public operator func !=(right: HashMap<K, V>): Bool {
        return !(this == right)
    }
}

@When[local_mode_api == "on"]
class HashMapKeysLocal<K, V> <: EquatableCollection<K> where K <: Hashable & Equatable<K> {
    internal let map: HashMap<K, V>

    @When[local_mode_api == "on"]
    @Frozen
    exclave init(this @local!, m: HashMap<K, V> @local!) {
        map = m
    }

    @When[local_mode_api == "on"]
    @Frozen
    exclave init(this @local?, m: HashMap<K, V> @local?) {
        map = m
    }

    @Frozen
    public prop size: Int64 {
        get() {
            map.size
        }
    }

    @Frozen
    public func isEmpty(): Bool {
        map.isEmpty()
    }

    @When[local_mode_api == "on"]
    @Frozen
    public func isEmpty(this @local?): Bool {
        map.isEmpty()
    }

    @Frozen
    public func contains(element: K): Bool {
        map.contains(element)
    }

    @Frozen
    public func contains(all!: Collection<K>): Bool {
        map.contains(all: all)
    }

    @When[local_mode_api == "on"]
    @Frozen
    public func contains(this @local?, element: K @local?): Bool {
        map.contains(element)
    }

    @When[local_mode_api == "on"]
    @Frozen
    public func contains(this @local?, all!: Collection<K> @local?): Bool {
        map.contains(all: all)
    }

    @Frozen
    public func iterator(): Iterator<K> {
        HashMapKeyIterator<K, V>(map)
    }

    @When[local_mode_api == "on"]
    @Frozen
    public exclave func iterator(this @local!): Iterator<K> @local! {
        HashMapKeysIteratorLocal<K, V>(map) @local!
    }

    @When[local_mode_api == "on"]
    @Frozen
    public exclave func iterator(this @local?): Iterator<K> @local? {
        HashMapKeysIteratorLocal<K, V>(map) @local?
    }

    @When[local_mode_api == "on"]
    @Frozen
    @OverflowWrapping
    public exclave func toArray(this @local!): Array<K> @local! {
        let n: Int64 = map.count
        let arr: Array<K> @local! = Array<K>(n, repeat: unsafe { zeroValue2<K>() }) @local!
        if (n == 0) {
            return arr
        }
        let hs = map.slots.hashes
        let es = map.slots.entries
        let len = hs.size
        var index = 0
        var i = 0
        while (i < len) {
            if ((unsafe { hs.getUnchecked(i) } & 1) != 0) {
                let e: K @local! = unsafe { es.getUnchecked(i).key }
                arr[index] = e
                index++
            }
            i++
        }
        arr
    }

    @When[local_mode_api == "on"]
    @Frozen
    public exclave func toArray(this @local?): Array<K> @local? {
        throw UnimplementedException("HashMap.keys(...).toArray() is unavailable for a @local? receiver; " +
            "call it on the @local! form.")
    }
}

@When[local_mode_api == "on"]
class HashMapKeysIteratorLocal<K, V> <: Iterator<K> where K <: Hashable & Equatable<K> {
    private let data: HashMap<K, V>
    private var pos: Int64 = 0
    private let lockVersion: Int64

    @When[local_mode_api == "on"]
    @Frozen
    exclave init(this @local!, d: HashMap<K, V> @local!) {
        data = d
        pos = 0
        lockVersion = d.version()
    }

    @When[local_mode_api == "on"]
    @Frozen
    exclave init(this @local?, d: HashMap<K, V> @local?) {
        data = d
        pos = 0
        lockVersion = d.version()
    }

    @When[local_mode_api == "on"]
    @Frozen
    public func next(): Option<K> {
        throw UnimplementedException("Use the local-mode overload of 'next'.")
    }

    @When[local_mode_api == "on"]
    @Frozen
    @OverflowWrapping
    public exclave func next(this @local!): Option<K> @local! {
        if (lockVersion != data.version()) {
            throw ConcurrentModificationException()
        }
        let hs = data.slots.hashes
        let es = data.slots.entries
        let len = hs.size
        while (pos < len) {
            let h = unsafe { hs.getUnchecked(pos) }
            pos++
            if ((h & 1) != 0) {
                let k: K @local! = unsafe { es.getUnchecked(pos - 1).key }
                return Option<K>.Some(k) @local!
            }
        }
        return Option<K>.None
    }

    @When[local_mode_api == "on"]
    @Frozen
    @OverflowWrapping
    public exclave func next(this @local?): Option<K> @local? {
        if (lockVersion != data.version()) {
            throw ConcurrentModificationException()
        }
        let hs = data.slots.hashes
        let es = data.slots.entries
        let len = hs.size
        while (pos < len) {
            let h = unsafe { hs.getUnchecked(pos) }
            pos++
            if ((h & 1) != 0) {
                let k: K @local? = unsafe { es.getUnchecked(pos - 1).key }
                let r: Option<K> @local? = Option<K>.Some(k)
                return r
            }
        }
        return Option<K>.None
    }
}

@When[local_mode_api == "on"]
class HashMapValuesLocal<K, V> <: Collection<V> where K <: Hashable & Equatable<K> {
    private let map: HashMap<K, V>

    @When[local_mode_api == "on"]
    @Frozen
    exclave init(this @local!, m: HashMap<K, V> @local!) {
        map = m
    }

    @When[local_mode_api == "on"]
    @Frozen
    exclave init(this @local?, m: HashMap<K, V> @local?) {
        map = m
    }

    @Frozen
    public prop size: Int64 {
        get() {
            map.size
        }
    }

    @Frozen
    public func isEmpty(): Bool {
        map.isEmpty()
    }

    @When[local_mode_api == "on"]
    @Frozen
    public func isEmpty(this @local?): Bool {
        map.isEmpty()
    }

    @Frozen
    public func iterator(): Iterator<V> {
        HashMapValueIterator<K, V>(map)
    }

    @When[local_mode_api == "on"]
    @Frozen
    public exclave func iterator(this @local!): Iterator<V> @local! {
        HashMapValuesIteratorLocal<K, V>(map) @local!
    }

    @When[local_mode_api == "on"]
    @Frozen
    public exclave func iterator(this @local?): Iterator<V> @local? {
        HashMapValuesIteratorLocal<K, V>(map) @local?
    }

    @When[local_mode_api == "on"]
    @Frozen
    @OverflowWrapping
    public exclave func toArray(this @local!): Array<V> @local! {
        let n: Int64 = map.count
        let arr: Array<V> @local! = Array<V>(n, repeat: unsafe { zeroValue2<V>() }) @local!
        if (n == 0) {
            return arr
        }
        let hs = map.slots.hashes
        let es = map.slots.entries
        let len = hs.size
        var index = 0
        var i = 0
        while (i < len) {
            if ((unsafe { hs.getUnchecked(i) } & 1) != 0) {
                let e: V @local! = unsafe { es.getUnchecked(i).value }
                arr[index] = e
                index++
            }
            i++
        }
        arr
    }

    @When[local_mode_api == "on"]
    @Frozen
    public exclave func toArray(this @local?): Array<V> @local? {
        throw UnimplementedException("HashMap.values(...).toArray() is unavailable for a @local? receiver; " +
            "call it on the @local! form.")
    }
}

@When[local_mode_api == "on"]
class HashMapValuesIteratorLocal<K, V> <: Iterator<V> where K <: Hashable & Equatable<K> {
    private let data: HashMap<K, V>
    private var pos: Int64 = 0
    private let lockVersion: Int64

    @When[local_mode_api == "on"]
    @Frozen
    exclave init(this @local!, d: HashMap<K, V> @local!) {
        data = d
        pos = 0
        lockVersion = d.version()
    }

    @When[local_mode_api == "on"]
    @Frozen
    exclave init(this @local?, d: HashMap<K, V> @local?) {
        data = d
        pos = 0
        lockVersion = d.version()
    }

    @When[local_mode_api == "on"]
    @Frozen
    public func next(): Option<V> {
        throw UnimplementedException("Use the local-mode overload of 'next'.")
    }

    @When[local_mode_api == "on"]
    @Frozen
    @OverflowWrapping
    public exclave func next(this @local!): Option<V> @local! {
        if (lockVersion != data.version()) {
            throw ConcurrentModificationException()
        }
        let hs = data.slots.hashes
        let es = data.slots.entries
        let len = hs.size
        while (pos < len) {
            let h = unsafe { hs.getUnchecked(pos) }
            pos++
            if ((h & 1) != 0) {
                let v: V @local! = unsafe { es.getUnchecked(pos - 1).value }
                return Option<V>.Some(v) @local!
            }
        }
        return Option<V>.None
    }

    @When[local_mode_api == "on"]
    @Frozen
    @OverflowWrapping
    public exclave func next(this @local?): Option<V> @local? {
        if (lockVersion != data.version()) {
            throw ConcurrentModificationException()
        }
        let hs = data.slots.hashes
        let es = data.slots.entries
        let len = hs.size
        while (pos < len) {
            let h = unsafe { hs.getUnchecked(pos) }
            pos++
            if ((h & 1) != 0) {
                let v: V @local? = unsafe { es.getUnchecked(pos - 1).value }
                let r: Option<V> @local? = Option<V>.Some(v)
                return r
            }
        }
        return Option<V>.None
    }
}

public class HashMapIterator<K, V> <: Iterator<(K, V)> where K <: Hashable & Equatable<K> {
    private var lockVersion: Int64
    private var offset: Int64
    private var remaining: Int64
    private var lastIdx: Int64
    private let data: HashMap<K, V>
    private let hashesArr: Array<Int64>
    private let entriesArr: Array<HashMapEntry<K, V>>

    /**
     * Initialize the iterator and transfer the hashmap.
     *
     * @since 0.18.4
     */
    @Frozen
    public init(map: HashMap<K, V>) {
        data = map
        hashesArr = map.slots.hashes
        entriesArr = map.slots.entries
        lockVersion = map.version()
        remaining = map.count
        offset = 0
        lastIdx = -1
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave init(this @local!, map: HashMap<K, V> @local!) {
        data = map
        hashesArr = map.slots.hashes
        entriesArr = map.slots.entries
        lockVersion = map.version()
        remaining = map.count
        offset = 0
        lastIdx = -1
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave init(this @local?, map: HashMap<K, V> @local?) {
        data = map
        hashesArr = map.slots.hashes
        entriesArr = map.slots.entries
        lockVersion = map.version()
        remaining = map.count
        offset = 0
        lastIdx = -1
    }

    /**
     * Iterates the next element.
     *
     * @throws ConcurrentModificationException if lockVersion is not equal to "data.version()".
     * @since 0.18.4
     */
    @Frozen
    @OverflowWrapping
    public func next(): ?(K, V) {
        if (lockVersion != data.modCount) {
            throw ConcurrentModificationException()
        }
        if (remaining <= 0) {
            lastIdx = -1
            return Option<(K, V)>.None
        }
        let hs = hashesArr
        let cap = hs.size
        var s = offset
        while (s < cap) {
            let h = unsafe { hs.getUnchecked(s) }
            s++
            if ((h & 1) != 0) {
                offset = s
                remaining--
                lastIdx = s - 1
                let e = unsafe { entriesArr.getUnchecked(s - 1) }
                return Some((e.key, e.value))
            }
        }
        offset = cap
        remaining = 0
        lastIdx = -1
        return Option<(K, V)>.None
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave func next(this @local!): ?(K, V) @local! {
        if (lockVersion != data.version()) {
            throw ConcurrentModificationException()
        }
        if (remaining <= 0) {
            lastIdx = -1
            return Option<(K, V)>.None
        }
        let hs = hashesArr
        let cap = hs.size
        var s = offset
        while (s < cap) {
            let h = unsafe { hs.getUnchecked(s) }
            s++
            if ((h & 1) != 0) {
                offset = s
                remaining--
                lastIdx = s - 1
                let e = unsafe { entriesArr.getUnchecked(s - 1) }
                return Option<(K, V)>.Some((e.key, e.value))
            }
        }
        offset = cap
        remaining = 0
        lastIdx = -1
        return Option<(K, V)>.None
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave func next(this @local?): ?(K, V) @local? {
        if (lockVersion != data.version()) {
            throw ConcurrentModificationException()
        }
        if (remaining <= 0) {
            lastIdx = -1
            return Option<(K, V)>.None
        }
        let hs = hashesArr
        let cap = hs.size
        var s = offset
        while (s < cap) {
            let h = unsafe { hs.getUnchecked(s) }
            s++
            if ((h & 1) != 0) {
                offset = s
                remaining--
                lastIdx = s - 1
                let e = unsafe { entriesArr.getUnchecked(s - 1) }
                return Some((e.key, e.value))
            }
        }
        offset = cap
        remaining = 0
        lastIdx = -1
        return Option<(K, V)>.None
    }

    /**
     * Remove the element returned by the next function of this iterator.
     *
     * @throws ConcurrentModificationException if lockVersion is not equal to "data.version()".
     * @since 0.24.1
     */
    @Frozen
    public func remove(): Option<(K, V)> {
        if (lockVersion != data.modCount) {
            throw ConcurrentModificationException()
        }
        if (data.count <= 0 || lastIdx < 0 || lastIdx >= hashesArr.size) {
            return None<(K, V)>
        }
        let h = unsafe { hashesArr.getUnchecked(lastIdx) }
        if ((h & 1) == 0) {
            return None<(K, V)>
        }
        let e = unsafe { entriesArr.getUnchecked(lastIdx) }
        // Slots never shift on deletion; unvisited entries keep their positions.
        data.removeAtSlot(lastIdx)
        lastIdx = -1
        lockVersion = data.modCount
        return Some((e.key, e.value))
    }
}
