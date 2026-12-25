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

// Flat open-addressed HashMap constants.
// Slot hash encoding:
//   0        : EMPTY
//   non-zero : Knuth Fibonacci mixed hash with bit 0 set (top bits select home bucket via >> (shift & 63u64))
const HASHMAP_MIN_CAPACITY: Int64 = 8
const HASHMAP_MAX_CAPACITY: Int64 = 4611686018427387904
const HASHMAP_MAX_LOAD_LIMIT: Int64 = 3458764513820540928

@Frozen
@OverflowWrapping
func mixHash(hashCode: Int64): Int64 {
    let x = UInt64(hashCode)
    let h = ((x ^ (x >> 32)) * 0x9E3779B97F4A7C15u64) | 1u64
    return Int64(h)
}

@Frozen
@OverflowWrapping
func shiftForCap(cap: Int64): UInt64 {
    // cap is a power of 2 >= 4; compute 64 - log2(cap).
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

struct HashMapSlot<K, V> {
    public let hash: Int64
    public let key: K
    public let value: V

    @Frozen
    init(h: Int64, k: K, v: V) {
        hash = h
        key = k
        value = v
    }

    @When[local_mode_api == "on"]
    @Frozen
    exclave init(this @local!, h: Int64, k: K @local!, v: V @local!) {
        hash = h
        key = k
        value = v
    }

    @Frozen
    init() {
        hash = 0
        key = unsafe { zeroValue<K>() }
        value = unsafe { zeroValue<V>() }
    }

    @When[local_mode_api == "on"]
    @Frozen
    exclave init(this @local!) {
        hash = 0
        key = unsafe { zeroValue2<K>() }
        value = unsafe { zeroValue2<V>() }
    }
}

class HashMapKeyIterator<K, V> <: Iterator<K> where K <: Hashable & Equatable<K> {
    private let data: HashMap<K, V>
    private let slotsArr: Array<HashMapSlot<K, V>>
    private let lockVersion: Int64
    private var index: Int64

    @Frozen
    init(map: HashMap<K, V>) {
        data = map
        slotsArr = map.slots
        lockVersion = map.modCount
        index = 0
    }

    @Frozen
    @OverflowWrapping
    public func next(): Option<K> {
        if (lockVersion != data.modCount) {
            throw ConcurrentModificationException()
        }
        let arr = slotsArr
        let len = arr.size
        var i = index
        while (i < len) {
            let slot = unsafe { arr.getUnchecked(i) }
            i++
            if (slot.hash != 0) {
                index = i
                return Some(slot.key)
            }
        }
        index = len
        return Option<K>.None
    }
}

class HashMapValueIterator<K, V> <: Iterator<V> where K <: Hashable & Equatable<K> {
    private let data: HashMap<K, V>
    private let slotsArr: Array<HashMapSlot<K, V>>
    private let lockVersion: Int64
    private var index: Int64

    @Frozen
    init(map: HashMap<K, V>) {
        data = map
        slotsArr = map.slots
        lockVersion = map.modCount
        index = 0
    }

    @Frozen
    @OverflowWrapping
    public func next(): Option<V> {
        if (lockVersion != data.modCount) {
            throw ConcurrentModificationException()
        }
        let arr = slotsArr
        let len = arr.size
        var i = index
        while (i < len) {
            let slot = unsafe { arr.getUnchecked(i) }
            i++
            if (slot.hash != 0) {
                index = i
                return Some(slot.value)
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
        let slotsArr = map.slots
        let len = slotsArr.size
        var index = 0
        var i = 0
        while (i < len) {
            let slot = unsafe { slotsArr.getUnchecked(i) }
            if (slot.hash != 0) {
                unsafe { keys.setUnchecked(index, slot.key) }
                index++
            }
            i++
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
        let slotsArr = map.slots
        let len = slotsArr.size
        var index = 0
        var i = 0
        while (i < len) {
            let slot = unsafe { slotsArr.getUnchecked(i) }
            if (slot.hash != 0) {
                unsafe { values.setUnchecked(index, slot.value) }
                index++
            }
            i++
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
            if (value.isNone()) {
                if (lockVersion != map.version()) {
                    throw ConcurrentModificationException()
                }
                if (!_isAbsent) {
                    map.removeAtSlot(slotIndex)
                    lockVersion = map.version()
                    slotIndex = -1
                    _isAbsent = true
                }
            } else {
                setValue(value.getOrThrow())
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
            let slot = unsafe { map.slots.getUnchecked(slotIndex) }
            slot.value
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
            let slot = unsafe { map.slots.getUnchecked(slotIndex) }
            slot.value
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
            let slot = unsafe { map.slots.getUnchecked(slotIndex) }
            slot.value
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
            let slot = unsafe { map.slots.getUnchecked(slotIndex) }
            unsafe { map.slots.setUnchecked(slotIndex, HashMapSlot<K, V>(slot.hash, slot.key, v)) }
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
 * The hashmap is implemented based on flat open addressing with backward-shift deletion.
 *
 * @since 0.18.4
 */
public class HashMap<K, V> <: Map<K, V> where K <: Hashable & Equatable<K> {
    /* Number of live key-value pairs. */
    var count: Int64 = 0

    /* Maximum live entries allowed before doubling (75% of slots.size). */
    var threshold: Int64 = 0

    /* Right-shift (64 - log2(slots.size)) for Knuth Fibonacci top-bits bucket indexing. */
    var shift: UInt64 = 64u64

    /* Structural modification counter for fail-fast iterators and entry views. */
    var modCount: Int64 = 0

    /* Flat power-of-two slot array (0 when unallocated, else >= 4). */
    var slots: Array<HashMapSlot<K, V>>

    /**
     * Initializes an empty HashMap with lazy backing allocation.
     *
     * @since 0.18.4
     */
    @Frozen
    public init() {
        slots = Array<HashMapSlot<K, V>>()
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave init(this @local!) {
        slots = Array<HashMapSlot<K, V>>() @local!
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
            slots = Array<HashMapSlot<K, V>>()
        } else if (let Some(other) <- (elements as HashMap<K, V>) && other.slots.size == cap) {
            // The source table already has the size a rebuild would pick, so its slots are valid as they are.
            slots = other.slots.clone()
            count = other.count
            threshold = other.threshold
            shift = other.shift
        } else {
            slots = Array<HashMapSlot<K, V>>(cap, repeat: HashMapSlot<K, V>())
            threshold = maxLoadForCap(cap)
            shift = shiftForCap(cap)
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
                    slots = Array<HashMapSlot<K, V>>() @local!
                } else {
                    slots = Array<HashMapSlot<K, V>>(cap, repeat: HashMapSlot<K, V>() @local!) @local!
                    threshold = maxLoadForCap(cap)
                    shift = shiftForCap(cap)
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
                    slots = Array<HashMapSlot<K, V>>() @local!
                } else {
                    slots = Array<HashMapSlot<K, V>>(cap, repeat: HashMapSlot<K, V>() @local!) @local!
                    threshold = maxLoadForCap(cap)
                    shift = shiftForCap(cap)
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
                    slots = Array<HashMapSlot<K, V>>() @local!
                } else {
                    slots = Array<HashMapSlot<K, V>>(cap, repeat: HashMapSlot<K, V>() @local!) @local!
                    threshold = maxLoadForCap(cap)
                    shift = shiftForCap(cap)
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
                slots = map.slots.clone()
                count = map.count
                threshold = map.threshold
                shift = map.shift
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
            slots = Array<HashMapSlot<K, V>>()
        } else {
            slots = Array<HashMapSlot<K, V>>(cap, repeat: HashMapSlot<K, V>())
            threshold = maxLoadForCap(cap)
            shift = shiftForCap(cap)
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
            slots = Array<HashMapSlot<K, V>>() @local!
        } else {
            slots = Array<HashMapSlot<K, V>>(cap, repeat: HashMapSlot<K, V>() @local!) @local!
            threshold = maxLoadForCap(cap)
            shift = shiftForCap(cap)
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
            slots = Array<HashMapSlot<K, V>>()
        } else {
            slots = Array<HashMapSlot<K, V>>(cap, repeat: HashMapSlot<K, V>())
            threshold = maxLoadForCap(cap)
            shift = shiftForCap(cap)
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
            slots = Array<HashMapSlot<K, V>>() @local!
        } else {
            slots = Array<HashMapSlot<K, V>>(cap, repeat: HashMapSlot<K, V>() @local!) @local!
            threshold = maxLoadForCap(cap)
            shift = shiftForCap(cap)
        }
    }

    @Frozen
    @When[local_mode_api == "on"]
    private exclave init(this @local!, slots: Array<HashMapSlot<K, V>> @local!,
                         count: Int64, threshold: Int64, shift: UInt64, modCount: Int64) {
        this.slots = slots
        this.count = count
        this.threshold = threshold
        this.shift = shift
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
            slots = Array<HashMapSlot<K, V>>()
        } else {
            slots = Array<HashMapSlot<K, V>>(cap, repeat: HashMapSlot<K, V>())
            threshold = maxLoadForCap(cap)
            shift = shiftForCap(cap)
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
            slots = Array<HashMapSlot<K, V>>() @local!
        } else {
            slots = Array<HashMapSlot<K, V>>(cap, repeat: HashMapSlot<K, V>() @local!) @local!
            threshold = maxLoadForCap(cap)
            shift = shiftForCap(cap)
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
            slots = Array<HashMapSlot<K, V>>()
        } else {
            slots = other.slots.clone()
            count = other.count
            threshold = other.threshold
            shift = other.shift
        }
    }

    /**
     * Returns value associated with key, or None if not present.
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
        let mask = slotsArr.size - 1
        let savedMod = modCount
        var idx = Int64(UInt64(h) >> (shift & 63u64))
        while (true) {
            let slot = unsafe { slotsArr.getUnchecked(idx) }
            if (slot.hash == 0) {
                return None
            }
            if (slot.hash == h) {
                if (key == slot.key) {
                    if (modCount == savedMod) {
                        let fresh = unsafe { slotsArr.getUnchecked(idx) }
                        return Some(fresh.value)
                    }
                    return Some(slot.value)
                }
                if (modCount != savedMod) {
                    return getReentrant(h, key)
                }
            }
            idx = (idx + 1) & mask
        }
        return None
    }

    @Frozen
    @OverflowWrapping
    private func getReentrant(h: Int64, key: K): ?V {
        while (count > 0) {
            let savedMod = modCount
            let slotsArr = slots
            let mask = slotsArr.size - 1
            var idx = Int64(UInt64(h) >> (shift & 63u64))
            while (true) {
                let slot = unsafe { slotsArr.getUnchecked(idx) }
                if (slot.hash == 0) {
                    return None
                }
                if (slot.hash == h) {
                    if (key == slot.key) {
                        if (modCount == savedMod) {
                            let fresh = unsafe { slotsArr.getUnchecked(idx) }
                            return Some(fresh.value)
                        }
                        return Some(slot.value)
                    }
                    if (modCount != savedMod) {
                        break
                    }
                }
                idx = (idx + 1) & mask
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
        let mask = slotsArr.size - 1
        var idx = Int64(UInt64(h) >> (shift & 63u64))
        while (true) {
            let slot = unsafe { slotsArr.getUnchecked(idx) }
            if (slot.hash == 0) {
                return None
            }
            if (slot.hash == h && key == slot.key) {
                return slot.value
            }
            idx = (idx + 1) & mask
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
        let mask = slotsArr.size - 1
        var idx = Int64(UInt64(h) >> (shift & 63u64))
        while (true) {
            let slot = unsafe { slotsArr.getUnchecked(idx) }
            if (slot.hash == 0) {
                return None
            }
            if (slot.hash == h && key == slot.key) {
                return Some(slot.value)
            }
            idx = (idx + 1) & mask
        }
        return None
    }

    @Frozen
    private func allocateInitial(cap: Int64): Unit {
        slots = Array<HashMapSlot<K, V>>(cap, repeat: HashMapSlot<K, V>())
        threshold = maxLoadForCap(cap)
        shift = shiftForCap(cap)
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
        let mask = slotsArr.size - 1
        let savedMod = modCount
        let home = Int64(UInt64(h) >> (shift & 63u64))
        var idx = home
        while (true) {
            let slot = unsafe { slotsArr.getUnchecked(idx) }
            if (slot.hash == 0) {
                if (count >= threshold) {
                    return addGrowAndInsert(h, key, value)
                }
                unsafe { slotsArr.setUnchecked(idx, HashMapSlot<K, V>(h, key, value)) }
                count++
                modCount++
                return Option<V>.None
            }
            if (slot.hash == h) {
                if (key == slot.key) {
                    if (modCount != savedMod) {
                        return addReentrant(h, key, value)
                    }
                    let fresh = unsafe { slotsArr.getUnchecked(idx) }
                    let oldValue: Option<V> = Some(fresh.value)
                    unsafe { slotsArr.setUnchecked(idx, HashMapSlot<K, V>(h, fresh.key, value)) }
                    return oldValue
                }
                if (modCount != savedMod) {
                    return addReentrant(h, key, value)
                }
                if (idx == home && tryHomeSwapInsert(slotsArr, mask, idx, h, key, value)) {
                    return Option<V>.None
                }
            }
            idx = (idx + 1) & mask
        }
        return Option<V>.None
    }

    @Frozen
    @OverflowWrapping
    private func tryHomeSwapInsert(slotsArr: Array<HashMapSlot<K, V>>, mask: Int64, idx: Int64,
                                   h: Int64, key: K, value: V): Bool {
        let nextIdx = (idx + 1) & mask
        let nextSlot = unsafe { slotsArr.getUnchecked(nextIdx) }
        if (nextSlot.hash != 0) {
            return false
        }
        if (count >= threshold) {
            addGrowAndInsert(h, key, value)
            return true
        }
        let currentSlot = unsafe { slotsArr.getUnchecked(idx) }
        unsafe {
            slotsArr.setUnchecked(nextIdx, currentSlot)
            slotsArr.setUnchecked(idx, HashMapSlot<K, V>(h, key, value))
        }
        count++
        modCount++
        return true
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

    @Frozen
    @OverflowWrapping
    private func addReentrant(h: Int64, key: K, value: V): Option<V> {
        while (true) {
            if (slots.size == 0) {
                allocateInitial(HASHMAP_MIN_CAPACITY)
            }
            let savedMod = modCount
            let slotsArr = slots
            let mask = slotsArr.size - 1
            let home = Int64(UInt64(h) >> (shift & 63u64))
            var idx = home
            while (true) {
                let slot = unsafe { slotsArr.getUnchecked(idx) }
                if (slot.hash == 0) {
                    if (count >= threshold) {
                        return addGrowAndInsert(h, key, value)
                    }
                    unsafe { slotsArr.setUnchecked(idx, HashMapSlot<K, V>(h, key, value)) }
                    count++
                    modCount++
                    return Option<V>.None
                }
                if (slot.hash == h) {
                    if (key == slot.key) {
                        if (modCount != savedMod) {
                            break
                        }
                        let fresh = unsafe { slotsArr.getUnchecked(idx) }
                        let oldValue: Option<V> = Some(fresh.value)
                        unsafe { slotsArr.setUnchecked(idx, HashMapSlot<K, V>(h, fresh.key, value)) }
                        return oldValue
                    }
                    if (modCount != savedMod) {
                        break
                    }
                }
                idx = (idx + 1) & mask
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
            slots = Array<HashMapSlot<K, V>>(cap, repeat: HashMapSlot<K, V>() @local!) @local!
            threshold = maxLoadForCap(cap)
            shift = shiftForCap(cap)
        }
        let slotsArr = slots
        let mask = slotsArr.size - 1
        var idx = Int64(UInt64(h) >> (shift & 63u64))
        while (true) {
            let slot = unsafe { slotsArr.getUnchecked(idx) }
            if (slot.hash == 0) {
                if (count >= threshold) {
                    let oldCap = slotsArr.size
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
                unsafe { slotsArr.setUnchecked(idx, HashMapSlot<K, V>(h, key, value) @local!) }
                count++
                modCount++
                return Option<V>.None
            }
            if (slot.hash == h && lookupKey == slot.key) {
                let oldValue: Option<V> @local! = Option<V>.Some(slot.value) @local!
                unsafe { slotsArr.setUnchecked(idx, HashMapSlot<K, V>(h, slot.key, value) @local!) }
                return oldValue
            }
            idx = (idx + 1) & mask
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
        let mask = slotsArr.size - 1
        let savedMod = modCount
        var idx = Int64(UInt64(h) >> (shift & 63u64))
        while (true) {
            let slot = unsafe { slotsArr.getUnchecked(idx) }
            if (slot.hash == 0) {
                if (count >= threshold) {
                    return addGrowAndInsert(h, key, value)
                }
                unsafe { slotsArr.setUnchecked(idx, HashMapSlot<K, V>(h, key, value)) }
                count++
                modCount++
                return Option<V>.None
            }
            if (slot.hash == h) {
                if (key == slot.key) {
                    if (modCount == savedMod) {
                        let fresh = unsafe { slotsArr.getUnchecked(idx) }
                        return Some(fresh.value)
                    }
                    return Some(slot.value)
                }
                if (modCount != savedMod) {
                    return addIfAbsentReentrant(h, key, value)
                }
            }
            idx = (idx + 1) & mask
        }
        return Option<V>.None
    }

    @Frozen
    @OverflowWrapping
    private func addIfAbsentReentrant(h: Int64, key: K, value: V): ?V {
        while (true) {
            if (slots.size == 0) {
                allocateInitial(HASHMAP_MIN_CAPACITY)
            }
            let savedMod = modCount
            let slotsArr = slots
            let mask = slotsArr.size - 1
            var idx = Int64(UInt64(h) >> (shift & 63u64))
            while (true) {
                let slot = unsafe { slotsArr.getUnchecked(idx) }
                if (slot.hash == 0) {
                    if (count >= threshold) {
                        return addGrowAndInsert(h, key, value)
                    }
                    unsafe { slotsArr.setUnchecked(idx, HashMapSlot<K, V>(h, key, value)) }
                    count++
                    modCount++
                    return Option<V>.None
                }
                if (slot.hash == h) {
                    if (key == slot.key) {
                        if (modCount == savedMod) {
                            let fresh = unsafe { slotsArr.getUnchecked(idx) }
                            return Some(fresh.value)
                        }
                        return Some(slot.value)
                    }
                    if (modCount != savedMod) {
                        break
                    }
                }
                idx = (idx + 1) & mask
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
        let mask = slotsArr.size - 1
        let savedMod = modCount
        var idx = Int64(UInt64(h) >> (shift & 63u64))
        while (true) {
            let slot = unsafe { slotsArr.getUnchecked(idx) }
            if (slot.hash == 0) {
                return Option<V>.None
            }
            if (slot.hash == h) {
                if (key == slot.key) {
                    if (modCount != savedMod) {
                        return replaceReentrant(h, key, value)
                    }
                    let fresh = unsafe { slotsArr.getUnchecked(idx) }
                    let oldValue: Option<V> = Some(fresh.value)
                    unsafe { slotsArr.setUnchecked(idx, HashMapSlot<K, V>(h, fresh.key, value)) }
                    return oldValue
                }
                if (modCount != savedMod) {
                    return replaceReentrant(h, key, value)
                }
            }
            idx = (idx + 1) & mask
        }
        return Option<V>.None
    }

    @Frozen
    @OverflowWrapping
    private func replaceReentrant(h: Int64, key: K, value: V): ?V {
        while (count > 0) {
            let savedMod = modCount
            let slotsArr = slots
            let mask = slotsArr.size - 1
            var idx = Int64(UInt64(h) >> (shift & 63u64))
            while (true) {
                let slot = unsafe { slotsArr.getUnchecked(idx) }
                if (slot.hash == 0) {
                    return Option<V>.None
                }
                if (slot.hash == h) {
                    if (key == slot.key) {
                        if (modCount != savedMod) {
                            break
                        }
                        let fresh = unsafe { slotsArr.getUnchecked(idx) }
                        let oldValue: Option<V> = Some(fresh.value)
                        unsafe { slotsArr.setUnchecked(idx, HashMapSlot<K, V>(h, fresh.key, value)) }
                        return oldValue
                    }
                    if (modCount != savedMod) {
                        break
                    }
                }
                idx = (idx + 1) & mask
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
        let mask = slotsArr.size - 1
        var idx = Int64(UInt64(h) >> (shift & 63u64))
        while (true) {
            let slot = unsafe { slotsArr.getUnchecked(idx) }
            if (slot.hash == 0) {
                if (count >= threshold) {
                    addGrowAndInsert(h, key, value)
                    return
                }
                unsafe { slotsArr.setUnchecked(idx, HashMapSlot<K, V>(h, key, value)) }
                count++
                modCount++
                return
            }
            if (slot.hash == h && key == slot.key) {
                unsafe { slotsArr.setUnchecked(idx, HashMapSlot<K, V>(h, slot.key, value)) }
                return
            }
            idx = (idx + 1) & mask
        }
    }

    @When[local_mode_api == "on"]
    @Frozen
    @OverflowWrapping
    protected exclave func putWithoutResize(this @local!, key: K @local!, value: V @local!): Unit {
        let lookupKey: K @local? = key
        let h = mixHash(lookupKey.hashCode())
        if (slots.size == 0) {
            let cap = HASHMAP_MIN_CAPACITY
            slots = Array<HashMapSlot<K, V>>(cap, repeat: HashMapSlot<K, V>() @local!) @local!
            threshold = maxLoadForCap(cap)
            shift = shiftForCap(cap)
        }
        let slotsArr = slots
        let mask = slotsArr.size - 1
        var idx = Int64(UInt64(h) >> (shift & 63u64))
        while (true) {
            let slot = unsafe { slotsArr.getUnchecked(idx) }
            if (slot.hash == 0) {
                if (count >= threshold) {
                    let oldCap = slotsArr.size
                    if (oldCap >= HASHMAP_MAX_CAPACITY) {
                        if (count >= HASHMAP_MAX_CAPACITY - 1) {
                            throw IllegalMemoryException("HashMap capacity limit exceeded.")
                        }
                        insertAbsentFresh(h, key, value)
                        return
                    }
                    rehash(oldCap << 1)
                    insertAbsentFresh(h, key, value)
                    return
                }
                unsafe { slotsArr.setUnchecked(idx, HashMapSlot<K, V>(h, key, value) @local!) }
                count++
                modCount++
                return
            }
            if (slot.hash == h && lookupKey == slot.key) {
                unsafe { slotsArr.setUnchecked(idx, HashMapSlot<K, V>(h, slot.key, value) @local!) }
                return
            }
            idx = (idx + 1) & mask
        }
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
        while (count > 0) {
            let savedMod = modCount
            let slotsArr = slots
            let mask = slotsArr.size - 1
            var idx = Int64(UInt64(h) >> (shift & 63u64))
            while (true) {
                let slot = unsafe { slotsArr.getUnchecked(idx) }
                if (slot.hash == 0) {
                    return HashMapEntryView<K, V>(true, key, h, -1, this)
                }
                if (slot.hash == h) {
                    if (key == slot.key) {
                        if (modCount != savedMod) {
                            break
                        }
                        return HashMapEntryView<K, V>(false, key, h, idx, this)
                    }
                    if (modCount != savedMod) {
                        break
                    }
                }
                idx = (idx + 1) & mask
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
            slots = Array<HashMapSlot<K, V>>(cap, repeat: HashMapSlot<K, V>() @local!) @local!
            threshold = maxLoadForCap(cap)
            shift = shiftForCap(cap)
        }
        let slotsArr = slots
        let mask = slotsArr.size - 1
        var idx = Int64(UInt64(h) >> (shift & 63u64))
        while (true) {
            let slot = unsafe { slotsArr.getUnchecked(idx) }
            if (slot.hash == 0) {
                if (count >= threshold) {
                    let oldCap = slotsArr.size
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
                unsafe { slotsArr.setUnchecked(idx, HashMapSlot<K, V>(h, key, value) @local!) }
                count++
                modCount++
                return Option<V>.None
            }
            if (slot.hash == h && lookupKey == slot.key) {
                let existing: Option<V> @local! = Option<V>.Some(slot.value) @local!
                return existing
            }
            idx = (idx + 1) & mask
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
        let mask = slotsArr.size - 1
        var idx = Int64(UInt64(h) >> (shift & 63u64))
        while (true) {
            let slot = unsafe { slotsArr.getUnchecked(idx) }
            if (slot.hash == 0) {
                return Option<V>.None
            }
            if (slot.hash == h && lookupKey == slot.key) {
                let oldValue: Option<V> @local! = Option<V>.Some(slot.value) @local!
                unsafe { slotsArr.setUnchecked(idx, HashMapSlot<K, V>(h, slot.key, value) @local!) }
                return oldValue
            }
            idx = (idx + 1) & mask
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
        let mask = slotsArr.size - 1
        let savedMod = modCount
        var idx = Int64(UInt64(h) >> (shift & 63u64))
        while (true) {
            let slot = unsafe { slotsArr.getUnchecked(idx) }
            if (slot.hash == 0) {
                return None
            }
            if (slot.hash == h) {
                if (key == slot.key) {
                    if (modCount != savedMod) {
                        return removeReentrant(h, key)
                    }
                    let fresh = unsafe { slotsArr.getUnchecked(idx) }
                    let removedVal = fresh.value
                    removeAtSlot(idx)
                    return Some(removedVal)
                }
                if (modCount != savedMod) {
                    return removeReentrant(h, key)
                }
            }
            idx = (idx + 1) & mask
        }
        return None
    }

    @Frozen
    @OverflowWrapping
    private func removeReentrant(h: Int64, key: K): Option<V> {
        while (count > 0) {
            let savedMod = modCount
            let slotsArr = slots
            let mask = slotsArr.size - 1
            var idx = Int64(UInt64(h) >> (shift & 63u64))
            while (true) {
                let slot = unsafe { slotsArr.getUnchecked(idx) }
                if (slot.hash == 0) {
                    return None
                }
                if (slot.hash == h) {
                    if (key == slot.key) {
                        if (modCount != savedMod) {
                            break
                        }
                        let fresh = unsafe { slotsArr.getUnchecked(idx) }
                        let removedVal = fresh.value
                        removeAtSlot(idx)
                        return Some(removedVal)
                    }
                    if (modCount != savedMod) {
                        break
                    }
                }
                idx = (idx + 1) & mask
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
        let mask = slotsArr.size - 1
        var idx = Int64(UInt64(h) >> (shift & 63u64))
        while (true) {
            let slot = unsafe { slotsArr.getUnchecked(idx) }
            if (slot.hash == 0) {
                return Option<V>.None
            }
            if (slot.hash == h && key == slot.key) {
                let removedVal: V @local! = slot.value
                removeAtSlot(idx)
                return Option<V>.Some(removedVal) @local!
            }
            idx = (idx + 1) & mask
        }
        return Option<V>.None
    }

    @Frozen
    public func remove(all!: Collection<K>): Unit {
        for (key in all) {
            remove(key)
        }
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave func remove(this @local!, all!: Collection<K> @local?) {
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
        let slotsArr = slots
        let cap = slotsArr.size
        let mask = cap - 1
        // Start immediately after an empty slot so no cluster wraps across the traversal boundary.
        var start = 0
        while (start < cap) {
            let s0 = unsafe { slotsArr.getUnchecked(start) }
            if (s0.hash == 0) {
                break
            }
            start++
        }
        var lockVersion = modCount
        var step = 1
        while (step < cap) {
            let idx = (start + step) & mask
            let slot = unsafe { slotsArr.getUnchecked(idx) }
            if (slot.hash == 0) {
                step++
                continue
            }
            let shouldRemove = predicate(slot.key, slot.value)
            if (lockVersion != modCount) {
                throw ConcurrentModificationException("The predicate cannot contain a modify operation.")
            }
            if (shouldRemove) {
                removeAtSlot(idx)
                lockVersion = modCount
                // A later unvisited slot may have shifted into idx; re-check idx on next iteration.
            } else {
                step++
            }
        }
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave func removeIf(this @local!, predicate: ((K @local?, V @local?) -> Bool) @local?) {
        if (count == 0) {
            return
        }
        let slotsArr = slots
        let cap = slotsArr.size
        let mask = cap - 1
        var start = 0
        while (start < cap) {
            let s0 = unsafe { slotsArr.getUnchecked(start) }
            if (s0.hash == 0) {
                break
            }
            start++
        }
        var lockVersion = modCount
        var step = 1
        while (step < cap) {
            let idx = (start + step) & mask
            let slot = unsafe { slotsArr.getUnchecked(idx) }
            if (slot.hash == 0) {
                step++
                continue
            }
            let shouldRemove = predicate(slot.key, slot.value)
            if (lockVersion != modCount) {
                throw ConcurrentModificationException("The predicate cannot contain a modify operation.")
            }
            if (shouldRemove) {
                removeAtSlot(idx)
                lockVersion = modCount
            } else {
                step++
            }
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
            let slotsArr = slots
            let cap = slotsArr.size
            let emptySlot = HashMapSlot<K, V>()
            var i = 0
            while (i < cap) {
                let slot = unsafe { slotsArr.getUnchecked(i) }
                if (slot.hash != 0) {
                    unsafe { slotsArr.setUnchecked(i, emptySlot) }
                }
                i++
            }
            count = 0
        }
        modCount++
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave func clear(this @local!) {
        if (count > 0) {
            let slotsArr = slots
            let cap = slotsArr.size
            let emptySlot: HashMapSlot<K, V> @local! = HashMapSlot<K, V>() @local!
            var i = 0
            while (i < cap) {
                let slot = unsafe { slotsArr.getUnchecked(i) }
                if (slot.hash != 0) {
                    unsafe { slotsArr.setUnchecked(i, emptySlot) }
                }
                i++
            }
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
        let mask = slotsArr.size - 1
        let savedMod = modCount
        var idx = Int64(UInt64(h) >> (shift & 63u64))
        while (true) {
            let slot = unsafe { slotsArr.getUnchecked(idx) }
            if (slot.hash == 0) {
                return false
            }
            if (slot.hash == h) {
                if (key == slot.key) {
                    return true
                }
                if (modCount != savedMod) {
                    return containsReentrant(h, key)
                }
            }
            idx = (idx + 1) & mask
        }
        return false
    }

    @Frozen
    @OverflowWrapping
    private func containsReentrant(h: Int64, key: K): Bool {
        while (count > 0) {
            let savedMod = modCount
            let slotsArr = slots
            let mask = slotsArr.size - 1
            var idx = Int64(UInt64(h) >> (shift & 63u64))
            while (true) {
                let slot = unsafe { slotsArr.getUnchecked(idx) }
                if (slot.hash == 0) {
                    return false
                }
                if (slot.hash == h) {
                    if (key == slot.key) {
                        return true
                    }
                    if (modCount != savedMod) {
                        break
                    }
                }
                idx = (idx + 1) & mask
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
        let mask = slotsArr.size - 1
        var idx = Int64(UInt64(h) >> (shift & 63u64))
        while (true) {
            let slot = unsafe { slotsArr.getUnchecked(idx) }
            if (slot.hash == 0) {
                return false
            }
            if (slot.hash == h && key == slot.key) {
                return true
            }
            idx = (idx + 1) & mask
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
        let newSlots: Array<HashMapSlot<K, V>> @local! = slots.clone()
        HashMap<K, V>(newSlots, count, threshold, shift, modCount)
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
        let slotsArr = slots
        let len = slotsArr.size
        var i = 0
        while (i < len) {
            let slot = unsafe { slotsArr.getUnchecked(i) }
            if (slot.hash != 0) {
                newMap.putWithoutResize(slot.key, transform(slot.key, slot.value))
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
        let slotsArr = slots
        let len = slotsArr.size
        var i = 0
        while (i < len) {
            let slot = unsafe { slotsArr.getUnchecked(i) }
            if (slot.hash != 0) {
                let nv: R @local! = transform(slot.key, slot.value)
                newMap.putWithoutResize(slot.key, nv)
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
        let slotsArr = slots
        let len = slotsArr.size
        var i = 0
        while (i < len) {
            let slot = unsafe { slotsArr.getUnchecked(i) }
            if (slot.hash != 0) {
                newMap.putWithoutResize(slot.key, transform(slot.value))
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
        let slotsArr = slots
        let len = slotsArr.size
        var i = 0
        while (i < len) {
            let slot = unsafe { slotsArr.getUnchecked(i) }
            if (slot.hash != 0) {
                let nv: R @local! = transform(slot.value)
                newMap.putWithoutResize(slot.key, nv)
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
        let slotsArr = slots
        let len = slotsArr.size
        var i = 0
        while (i < len) {
            let slot = unsafe { slotsArr.getUnchecked(i) }
            if (slot.hash != 0 && predicate(slot.key, slot.value)) {
                newMap.putWithoutResize(slot.key, slot.value)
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
        let slotsArr = slots
        let len = slotsArr.size
        var i = 0
        while (i < len) {
            let slot = unsafe { slotsArr.getUnchecked(i) }
            if (slot.hash != 0 && predicate(slot.key, slot.value)) {
                newMap.putWithoutResize(slot.key, slot.value)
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
        let slotsArr = slots
        let len = slotsArr.size
        var i = 0
        while (i < len) {
            let slot = unsafe { slotsArr.getUnchecked(i) }
            if (slot.hash != 0) {
                action(slot.key, slot.value)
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
        let slotsArr = slots
        let len = slotsArr.size
        var i = 0
        while (i < len) {
            let slot = unsafe { slotsArr.getUnchecked(i) }
            if (slot.hash != 0) {
                action(slot.key, slot.value)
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
        let slotsArr = slots
        let len = slotsArr.size
        var i = 0
        while (i < len) {
            let slot = unsafe { slotsArr.getUnchecked(i) }
            if (slot.hash != 0 && !predicate(slot.key, slot.value)) {
                return false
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
        let slotsArr = slots
        let len = slotsArr.size
        var i = 0
        while (i < len) {
            let slot = unsafe { slotsArr.getUnchecked(i) }
            if (slot.hash != 0 && !predicate(slot.key, slot.value)) {
                return false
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
        let slotsArr = slots
        let len = slotsArr.size
        var i = 0
        while (i < len) {
            let slot = unsafe { slotsArr.getUnchecked(i) }
            if (slot.hash != 0 && predicate(slot.key, slot.value)) {
                return true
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
        let slotsArr = slots
        let len = slotsArr.size
        var i = 0
        while (i < len) {
            let slot = unsafe { slotsArr.getUnchecked(i) }
            if (slot.hash != 0 && predicate(slot.key, slot.value)) {
                return true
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
        let slotsArr = slots
        let len = slotsArr.size
        var i = 0
        while (i < len) {
            let slot = unsafe { slotsArr.getUnchecked(i) }
            if (slot.hash != 0 && predicate(slot.key, slot.value)) {
                return false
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
        let slotsArr = slots
        let len = slotsArr.size
        var i = 0
        while (i < len) {
            let slot = unsafe { slotsArr.getUnchecked(i) }
            if (slot.hash != 0) {
                result = operation(result, slot.key, slot.value)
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
        let slotsArr = slots
        let len = slotsArr.size
        var i = 0
        while (i < len) {
            let slot = unsafe { slotsArr.getUnchecked(i) }
            if (slot.hash != 0) {
                result = operation(result, slot.key, slot.value)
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
        let slotsArr = slots
        let len = slotsArr.size
        var i = 0
        var result = unsafe { zeroValue<V>() }
        while (i < len) {
            let slot = unsafe { slotsArr.getUnchecked(i) }
            i++
            if (slot.hash != 0) {
                result = slot.value
                break
            }
        }
        while (i < len) {
            let slot = unsafe { slotsArr.getUnchecked(i) }
            if (slot.hash != 0) {
                result = operation(result, slot.value)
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
        let slotsArr = slots
        let len = slotsArr.size
        var i = 0
        var result: V @local! = unsafe { zeroValue2<V>() }
        while (i < len) {
            let slot = unsafe { slotsArr.getUnchecked(i) }
            i++
            if (slot.hash != 0) {
                result = slot.value
                break
            }
        }
        while (i < len) {
            let slot = unsafe { slotsArr.getUnchecked(i) }
            if (slot.hash != 0) {
                result = operation(result, slot.value)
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
        let mask = slotsArr.size - 1
        let savedMod = modCount
        var idx = Int64(UInt64(h) >> (shift & 63u64))
        while (true) {
            let slot = unsafe { slotsArr.getUnchecked(idx) }
            if (slot.hash == 0) {
                throw NoneValueException("Value does not exist.")
            }
            if (slot.hash == h) {
                if (key == slot.key) {
                    if (modCount == savedMod) {
                        let fresh = unsafe { slotsArr.getUnchecked(idx) }
                        return fresh.value
                    }
                    return slot.value
                }
                if (modCount != savedMod) {
                    return match (getReentrant(h, key)) {
                        case Some(v) => v
                        case None => throw NoneValueException("Value does not exist.")
                    }
                }
            }
            idx = (idx + 1) & mask
        }
        throw NoneValueException("Value does not exist.")
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave operator func [](this @local!, key: K @local?): V @local! {
        if (count == 0) {
            throw NoneValueException("Value does not exist!\n")
        }
        let h = mixHash(key.hashCode())
        let slotsArr = slots
        let mask = slotsArr.size - 1
        var idx = Int64(UInt64(h) >> (shift & 63u64))
        while (true) {
            let slot = unsafe { slotsArr.getUnchecked(idx) }
            if (slot.hash == 0) {
                throw NoneValueException("Value does not exist!\n")
            }
            if (slot.hash == h && key == slot.key) {
                return slot.value
            }
            idx = (idx + 1) & mask
        }
        throw NoneValueException("Value does not exist!\n")
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave operator func [](this @local?, key: K @local?): V @local? {
        if (count == 0) {
            throw NoneValueException("Value does not exist!\n")
        }
        let h = mixHash(key.hashCode())
        let slotsArr = slots
        let mask = slotsArr.size - 1
        var idx = Int64(UInt64(h) >> (shift & 63u64))
        while (true) {
            let slot = unsafe { slotsArr.getUnchecked(idx) }
            if (slot.hash == 0) {
                throw NoneValueException("Value does not exist!\n")
            }
            if (slot.hash == h && key == slot.key) {
                return slot.value
            }
            idx = (idx + 1) & mask
        }
        throw NoneValueException("Value does not exist!\n")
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
        let slotsArr = slots
        let len = slotsArr.size
        var index = 0
        var i = 0
        while (i < len) {
            let slot = unsafe { slotsArr.getUnchecked(i) }
            if (slot.hash != 0) {
                unsafe { arr.setUnchecked(index, (slot.key, slot.value)) }
                index++
            }
            i++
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
        let slotsArr = slots
        let len = slotsArr.size
        var index = 0
        var i = 0
        while (i < len) {
            let slot = unsafe { slotsArr.getUnchecked(i) }
            if (slot.hash != 0) {
                let pair: (K, V) @local! = (slot.key, slot.value)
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

    // Rehashes into a fresh slot array of newCap (power of 2 >= 4) using cached slot.hash (zero key.hashCode() calls!).
    @Frozen
    @OverflowWrapping
    private func rehash(newCap: Int64): Unit {
        let newSlots = Array<HashMapSlot<K, V>>(newCap, repeat: HashMapSlot<K, V>())
        let newMask = newCap - 1
        let newShift = shiftForCap(newCap)
        let oldSlots = slots
        let oldCap = oldSlots.size
        if (oldCap > 0 && count > 0) {
            var i = 0
            while (i < oldCap) {
                let slot = unsafe { oldSlots.getUnchecked(i) }
                if (slot.hash != 0) {
                    var idx = Int64(UInt64(slot.hash) >> (newShift & 63u64))
                    while (true) {
                        let dst = unsafe { newSlots.getUnchecked(idx) }
                        if (dst.hash == 0) {
                            unsafe { newSlots.setUnchecked(idx, slot) }
                            break
                        }
                        idx = (idx + 1) & newMask
                    }
                }
                i++
            }
        }
        slots = newSlots
        threshold = maxLoadForCap(newCap)
        shift = newShift
        modCount++
    }

    @When[local_mode_api == "on"]
    @Frozen
    @OverflowWrapping
    private exclave func rehash(this @local!, newCap: Int64): Unit {
        let newSlots: Array<HashMapSlot<K, V>> @local! =
            Array<HashMapSlot<K, V>>(newCap, repeat: HashMapSlot<K, V>() @local!) @local!
        let newMask = newCap - 1
        let newShift = shiftForCap(newCap)
        let oldSlots = slots
        let oldCap = oldSlots.size
        if (oldCap > 0 && count > 0) {
            var i = 0
            while (i < oldCap) {
                let slot = unsafe { oldSlots.getUnchecked(i) }
                if (slot.hash != 0) {
                    var idx = Int64(UInt64(slot.hash) >> (newShift & 63u64))
                    while (true) {
                        let dst = unsafe { newSlots.getUnchecked(idx) }
                        if (dst.hash == 0) {
                            unsafe { newSlots.setUnchecked(idx, slot) }
                            break
                        }
                        idx = (idx + 1) & newMask
                    }
                }
                i++
            }
        }
        slots = newSlots
        threshold = maxLoadForCap(newCap)
        shift = newShift
        modCount++
    }

    // Copies this map into the table that re-inserting every entry would allocate, reusing the cached hashes.
    @Frozen
    @OverflowWrapping
    func compactClone(): HashMap<K, V> {
        let oldSlots = slots
        if (oldSlots.size == tableSizeForCapacity(count)) {
            return HashMap<K, V>(this)
        }
        let copy = HashMap<K, V>(count)
        if (count > 0) {
            var i = 0
            while (i < oldSlots.size) {
                let slot = unsafe { oldSlots.getUnchecked(i) }
                if (slot.hash != 0) {
                    copy.insertAbsentFresh(slot.hash, slot.key, slot.value)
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
        let mask = slotsArr.size - 1
        var idx = Int64(UInt64(h) >> (shift & 63u64))
        while (true) {
            let slot = unsafe { slotsArr.getUnchecked(idx) }
            if (slot.hash == 0) {
                unsafe { slotsArr.setUnchecked(idx, HashMapSlot<K, V>(h, key, value)) }
                count++
                modCount++
                return idx
            }
            idx = (idx + 1) & mask
        }
        return -1
    }

    @When[local_mode_api == "on"]
    @Frozen
    @OverflowWrapping
    private exclave func insertAbsentFresh(this @local!, h: Int64, key: K @local!, value: V @local!): Unit {
        let slotsArr = slots
        let mask = slotsArr.size - 1
        var idx = Int64(UInt64(h) >> (shift & 63u64))
        while (true) {
            let slot = unsafe { slotsArr.getUnchecked(idx) }
            if (slot.hash == 0) {
                unsafe { slotsArr.setUnchecked(idx, HashMapSlot<K, V>(h, key, value) @local!) }
                count++
                modCount++
                return
            }
            idx = (idx + 1) & mask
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
        return insertAbsentFresh(h, key, value)
    }

    // Backward-shift deletion (Knuth Algorithm R): preserves probe invariants with zero tombstones.
    @Frozen
    @OverflowWrapping
    func removeAtSlot(slotIdx: Int64): Unit {
        let slotsArr = slots
        let mask = slotsArr.size - 1
        var hole = slotIdx
        var cur = (hole + 1) & mask
        while (true) {
            let nextSlot = unsafe { slotsArr.getUnchecked(cur) }
            if (nextSlot.hash == 0) {
                unsafe { slotsArr.setUnchecked(hole, HashMapSlot<K, V>()) }
                break
            }
            let home = Int64(UInt64(nextSlot.hash) >> (shift & 63u64))
            if (((hole - home) & mask) < ((cur - home) & mask)) {
                unsafe { slotsArr.setUnchecked(hole, nextSlot) }
                hole = cur
            }
            cur = (cur + 1) & mask
        }
        count--
        modCount++
    }

    @When[local_mode_api == "on"]
    @Frozen
    @OverflowWrapping
    private exclave func removeAtSlot(this @local!, slotIdx: Int64): Unit {
        let slotsArr = slots
        let mask = slotsArr.size - 1
        var hole = slotIdx
        var cur = (hole + 1) & mask
        while (true) {
            let nextSlot = unsafe { slotsArr.getUnchecked(cur) }
            if (nextSlot.hash == 0) {
                unsafe { slotsArr.setUnchecked(hole, HashMapSlot<K, V>() @local!) }
                break
            }
            let home = Int64(UInt64(nextSlot.hash) >> (shift & 63u64))
            if (((hole - home) & mask) < ((cur - home) & mask)) {
                unsafe { slotsArr.setUnchecked(hole, nextSlot) }
                hole = cur
            }
            cur = (cur + 1) & mask
        }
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
        let slotsArr = map.slots
        let len = slotsArr.size
        var index = 0
        var i = 0
        while (i < len) {
            let slot = unsafe { slotsArr.getUnchecked(i) }
            if (slot.hash != 0) {
                let e: K @local! = slot.key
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
        let slotsArr = data.slots
        let len = slotsArr.size
        while (pos < len) {
            let slot = unsafe { slotsArr.getUnchecked(pos) }
            pos++
            if (slot.hash != 0) {
                let k: K @local! = slot.key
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
        let slotsArr = data.slots
        let len = slotsArr.size
        while (pos < len) {
            let slot = unsafe { slotsArr.getUnchecked(pos) }
            pos++
            if (slot.hash != 0) {
                let k: K @local? = slot.key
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
        let slotsArr = map.slots
        let len = slotsArr.size
        var index = 0
        var i = 0
        while (i < len) {
            let slot = unsafe { slotsArr.getUnchecked(i) }
            if (slot.hash != 0) {
                let e: V @local! = slot.value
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
        let slotsArr = data.slots
        let len = slotsArr.size
        while (pos < len) {
            let slot = unsafe { slotsArr.getUnchecked(pos) }
            pos++
            if (slot.hash != 0) {
                let v: V @local! = slot.value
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
        let slotsArr = data.slots
        let len = slotsArr.size
        while (pos < len) {
            let slot = unsafe { slotsArr.getUnchecked(pos) }
            pos++
            if (slot.hash != 0) {
                let v: V @local? = slot.value
                let r: Option<V> @local? = Option<V>.Some(v)
                return r
            }
        }
        return Option<V>.None
    }
}

public class HashMapIterator<K, V> <: Iterator<(K, V)> where K <: Hashable & Equatable<K> {
    private var lockVersion: Int64
    private let startOffset: Int64
    private var offset: Int64
    private var remaining: Int64
    private var lastIdx: Int64
    private let data: HashMap<K, V>
    private let slotsArr: Array<HashMapSlot<K, V>>
    private var isRemoved: Bool

    /**
     * Initialize the iterator and transfer the hashmap.
     *
     * @since 0.18.4
     */
    @Frozen
    public init(map: HashMap<K, V>) {
        isRemoved = true
        data = map
        let arr = map.slots
        slotsArr = arr
        lockVersion = map.version()
        let cnt = map.count
        remaining = cnt
        if (cnt == 0) {
            startOffset = 0
            offset = arr.size
        } else {
            let cap = arr.size
            var start = 0
            while (start < cap) {
                let s0 = unsafe { arr.getUnchecked(start) }
                if (s0.hash == 0) {
                    break
                }
                start++
            }
            startOffset = start
            offset = 1
        }
        lastIdx = -1
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave init(this @local!, map: HashMap<K, V> @local!) {
        isRemoved = true
        data = map
        let arr = map.slots
        slotsArr = arr
        lockVersion = map.version()
        let cnt = map.count
        remaining = cnt
        if (cnt == 0) {
            startOffset = 0
            offset = arr.size
        } else {
            let cap = arr.size
            var start = 0
            while (start < cap) {
                let s0 = unsafe { arr.getUnchecked(start) }
                if (s0.hash == 0) {
                    break
                }
                start++
            }
            startOffset = start
            offset = 1
        }
        lastIdx = -1
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave init(this @local?, map: HashMap<K, V> @local?) {
        isRemoved = true
        data = map
        let arr = map.slots
        slotsArr = arr
        lockVersion = map.version()
        let cnt = map.count
        remaining = cnt
        if (cnt == 0) {
            startOffset = 0
            offset = arr.size
        } else {
            let cap = arr.size
            var start = 0
            while (start < cap) {
                let s0 = unsafe { arr.getUnchecked(start) }
                if (s0.hash == 0) {
                    break
                }
                start++
            }
            startOffset = start
            offset = 1
        }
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
            isRemoved = true
            lastIdx = -1
            return Option<(K, V)>.None
        }
        let arr = slotsArr
        let cap = arr.size
        let mask = cap - 1
        var s = offset
        while (s < cap) {
            let idx = (startOffset + s) & mask
            let slot = unsafe { arr.getUnchecked(idx) }
            s++
            if (slot.hash != 0) {
                offset = s
                remaining--
                lastIdx = idx
                isRemoved = false
                return Some((slot.key, slot.value))
            }
        }
        offset = cap
        remaining = 0
        isRemoved = true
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
            isRemoved = true
            lastIdx = -1
            return Option<(K, V)>.None
        }
        let arr = slotsArr
        let cap = arr.size
        let mask = cap - 1
        var s = offset
        while (s < cap) {
            let idx = (startOffset + s) & mask
            let slot = unsafe { arr.getUnchecked(idx) }
            s++
            if (slot.hash != 0) {
                offset = s
                remaining--
                lastIdx = idx
                isRemoved = false
                return Option<(K, V)>.Some((slot.key, slot.value))
            }
        }
        offset = cap
        remaining = 0
        isRemoved = true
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
            isRemoved = true
            lastIdx = -1
            return Option<(K, V)>.None
        }
        let arr = slotsArr
        let cap = arr.size
        let mask = cap - 1
        var s = offset
        while (s < cap) {
            let idx = (startOffset + s) & mask
            let slot = unsafe { arr.getUnchecked(idx) }
            s++
            if (slot.hash != 0) {
                offset = s
                remaining--
                lastIdx = idx
                isRemoved = false
                return Some((slot.key, slot.value))
            }
        }
        offset = cap
        remaining = 0
        isRemoved = true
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
        if (isRemoved || data.count <= 0 || lastIdx < 0 || lastIdx >= slotsArr.size) {
            return None<(K, V)>
        }
        let slot = unsafe { slotsArr.getUnchecked(lastIdx) }
        if (slot.hash == 0) {
            return None<(K, V)>
        }
        data.removeAtSlot(lastIdx)
        // Because traversal starts after an empty slot (startOffset), any slot shifted into
        // lastIdx by backward-shift deletion came strictly from a later unvisited step.
        offset--
        isRemoved = true
        lockVersion = data.modCount
        return Some((slot.key, slot.value))
    }
}
