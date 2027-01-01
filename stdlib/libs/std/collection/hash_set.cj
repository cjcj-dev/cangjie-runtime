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
 * This file defines HashSet and related classes.
 */
package std.collection

/**
 * This class implements the Set interface. The underlying structure is a hash table.
 * Iteration follows physical slot order. The set is unordered.
 * Please note that, this class is asynchronous. When multiple threads access this class
 * at the same time and at least one thread modifies it,it may cause thread insecureness.
 *
 * @see Collection
 * @see Set
 * @see HashMap
 *
 * @since 0.18.4
 */
public class HashSet<T> <: Set<T> where T <: Hashable & Equatable<T> {
    // Same aligned 16-slot groups, hash mixing and load policy as HashMap.
    // Only keys can contain references. The two metadata arrays are pointer-free.
    private var ctrl: Array<UInt64>
    private var hashes: Array<Int64>
    private var keys: Array<T>
    private var shift = 63u64
    private var groupMask: Int64 = 0
    private var growthLeft: Int64 = 0
    private var count: Int64 = 0
    var modCount: Int64 = 0

    /**
     * Constructs an empty set with lazy allocation and a load factor of 0.75.
     *
     * @since 0.18.4
     */
    @Frozen
    public init() {
        ctrl = Array<UInt64>()
        hashes = Array<Int64>()
        keys = Array<T>()
    }

    /**
     * Construct a HashSet with an incoming iterator for initialization.
     *
     * @param elements an incoming iterator is initialized.
     *
     * @since 0.18.4
     */
    @Frozen
    public init(elements: Collection<T>) {
        this()
        if (let Some(other) <- (elements as HashSet<T>)) {
            let cap = tableSizeForCapacity(other.count)
            if (cap == other.capacity) {
                ctrl = other.ctrl.clone()
                hashes = other.hashes.clone()
                keys = other.keys.clone()
                shift = other.shift
                groupMask = other.groupMask
                growthLeft = other.growthLeft
                count = other.count
            } else if (cap > 0) {
                rebuild(cap, other.hashes, other.keys, other.count)
            }
        } else {
            initialize(elements.size)
            for (i in elements) {
                insert(i, false)
            }
        }
    }

    /**
     * Construct a HashSet with an incoming array for initialization.
     *
     * @param elements an incoming array is initialized.
     *
     * @since 0.18.4
     */
    @Frozen
    public init(elements: Array<T>) {
        this()
        initialize(elements.size)
        for (i in elements) {
            insert(i, false)
        }
    }

    /**
     * Construct a HashSet with an incoming @p myCapacity for initialization.
     *
     * @param capacity myCapacity an incoming capacity is initialized.
     *
     * @since 0.18.4
     */
    @Frozen
    public init(capacity: Int64) {
        this()
        initialize(capacity)
    }

    @When[local_mode_api == "on"]
    @Frozen
    public exclave init(this @local!) {
        ctrl = Array<UInt64>(0, repeat: SWAR_HIGH) @local!
        hashes = Array<Int64>(0, repeat: 0) @local!
        keys = Array<T>(0, repeat: unsafe { zeroValue2<T>() }) @local!
    }

    @When[local_mode_api == "on"]
    @Frozen
    public exclave init(this @local!, capacity: Int64) {
        this()
        if (capacity < 0) {
            throw IllegalArgumentException("Invalid size of HashMap: ${capacity}.")
        }
        if (capacity > 0) {
            rebuildLocal(tableSizeForCapacity(capacity))
        }
    }

    /**
     * Constructs a hash map with an incoming size and an initial element for initialization.
     *
     * @param size the size of the incoming initial element.
     * @param initElement an incoming initElement is initialized.
     *
     * @since 0.18.4
     */
    @Frozen
    public init(size: Int64, initElement: (Int64) -> T) {
        this()
        if (size < 0) {
            throw IllegalArgumentException(invalidSizeMessage(size))
        }
        initialize(size)
        for (i in 0..size) {
            add(initElement(i))
        }
    }

    /**
     * Checks whether the mapping relationship corresponding to the specified key exists in this mapping.
     *
     * @param element key transfer the key to be judged.
     * @return bool returns true if exists; otherwise, false.
     *
     * @since 0.18.4
     */
    @Frozen
    @OverflowWrapping
    public func contains(element: T): Bool {
        if (count == 0) { return false }
        let h = mixHash(element.hashCode())
        let splat = h2Tag(h) * SWAR_ONES
        let controls = ctrl
        let mask = groupMask
        var group = Int64(UInt64(h) >> (shift & 63u64)) & mask
        var step = 0
        let version = modCount
        // Keep the read-only path independent of insertion and tombstone tracking.
        while (true) {
            let lo = unsafe { controls.getUnchecked(group) }
            let hi = unsafe { controls.getUnchecked(group + 1) }
            var left = swarMatchH2(lo, splat)
            var right = swarMatchH2(hi, splat)
            while (left != 0u64) {
                let slot = (group << 3) + swarFirstLane(left)
                left &= left - 1u64
                if (unsafe { hashes.getUnchecked(slot) } == h) {
                    if (element == unsafe { keys.getUnchecked(slot) }) { return true }
                    if (version != modCount) { return probe(element, h, false, true)[0] >= 0 }
                }
            }
            while (right != 0u64) {
                let slot = (group << 3) + 8 + swarFirstLane(right)
                right &= right - 1u64
                if (unsafe { hashes.getUnchecked(slot) } == h) {
                    if (element == unsafe { keys.getUnchecked(slot) }) { return true }
                    if (version != modCount) { return probe(element, h, false, true)[0] >= 0 }
                }
            }
            if (swarHasEmpty2(lo, hi)) { return false }
            step += 2
            group = (group + step) & mask
        }
        return false
    }

    @When[local_mode_api == "on"]
    @Frozen
    public exclave func contains(this @local!, element: T @local!): Bool {
        let key: T @local? = element
        return count != 0 && probeLocal(key, mixHash(key.hashCode()), false) >= 0
    }

    /**
     * Check whether the set is a subset of other.
     *
     * @param other a set of the set type.
     * @return bool returns true if it is a subset, false otherwise.
     *
     * @since 0.18.4
     */
    @Frozen
    public func subsetOf(other: ReadOnlySet<T>): Bool {
        for (i in this) {
            if (!other.contains(i)) {
                return false
            }
        }
        return true
    }

    /**
     * Checks whether the mapping relationship corresponding to the collection key exists in this mapping.
     *
     * @param elements keys transfer the collection key to be judged.
     * @return bool returns true if exists; otherwise, false.
     *
     * @since 0.18.4
     */
    @Frozen
    public func contains(all!: Collection<T>): Bool {
        for (key in all where !contains(key)) {
            return false
        }
        return true
    }

    /**
     * Add element operation. If the element already exists, it will not be added.
     *
     * @param element the key to put.
     * @return bool returns true if element is added; otherwise, false.
     *
     * @since 0.18.4
     */
    @Frozen
    public func add(element: T): Bool {
        return insert(element, true)
    }

    @When[local_mode_api == "on"]
    @Frozen
    @OverflowWrapping
    public exclave func add(this @local!, element: T @local!): Bool {
        let key: T @local? = element
        let h = mixHash(key.hashCode())
        if (hashes.size == 0) {
            rebuildLocal(HASHMAP_MIN_CAPACITY)
        }
        let found = probeLocal(key, h, true)
        if (found >= 0) { return false }
        var slot = !found
        let cap = hashes.size
        if (growthLeft == 0 && isEmptySlot(ctrl[slot >> 3], slot)) {
            rebuildLocal(nextSetCapacity(cap, count))
            slot = vacantSlotLocal(ctrl, h, shift, groupMask)
        }
        let wi = slot >> 3
        let word = ctrl[wi]
        if (isEmptySlot(word, slot)) { growthLeft-- }
        ctrl[wi] = withSetTag(word, slot, h2Tag(h))
        hashes[slot] = h
        keys[slot] = element
        count++
        modCount++
        return true
    }

    /**
     * Removes the key-value pair corresponding to the key based on the specified key from this mapping, if one exists.
     *
     * @param element key pass in the key to be deleted.
     *
     * @since 0.18.4
     */
    @Frozen
    public func remove(element: T): Bool {
        if (count == 0) { return false }
        let slot = probe(element, mixHash(element.hashCode()), false, false)[0]
        if (slot < 0) { return false }
        erase(slot)
        return true
    }

    /**
     * Transfer specified elements for traversal and assign values in sequence.
     * If you map a mapping that previously contained a key, the old value is replaced.
     *
     * @param elements the element passing in for traversal assignment.
     *
     * @since 0.18.4
     */
    @Frozen
    public func add(all!: Collection<T>): Unit {
        // A HashSet iterates in hash order. Growing step by step while inserting in that order piles every
        // element into the front of each smaller table and makes probing quadratic, so size the table first.
        // The result holds at least all.size elements, hence this never exceeds the capacity reached anyway.
        if (let Some(other) <- (all as HashSet<T>) && other.size > this.size) {
            this.reserve(other.size - this.size)
        }
        for (i in all) {
            this.add(i)
        }
    }

    /**
     * Add all elements from another local HashSet.
     */
    @When[local_mode_api == "on"]
    @Frozen
    public exclave func add(this @local!, all!: HashSet<T> @local!): Unit {
        for (k in all) {
            this.add(k)
        }
    }

    /**
     * Traverse the set of transferred keys and delete them based on the traversal result.
     *
     * @param elements keys pass in the collection to traverse.
     *
     * @since 0.18.4
     */
    @Frozen
    public func remove(all!: Collection<T>): Unit {
        if (let set: HashSet<T> <- all && refEq(this, set)) {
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
     * @param predicate transfer a lambda expression for judgment.
     *
     * @since 0.18.4
     */
    @Frozen
    public func removeIf(predicate: (T) -> Bool): Unit {
        var version = modCount
        var i = 0
        while (i < hashes.size && count > 0) {
            if (unsafe { hashes.getUnchecked(i) } != 0) {
                let drop = predicate(unsafe { keys.getUnchecked(i) })
                if (version != modCount) {
                    throw ConcurrentModificationException("The predicate cannot contain a modify operation.")
                }
                if (drop) {
                    erase(i)
                    version = modCount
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
            ctrl.fill(SWAR_HIGH)
            hashes.fill(0)
            keys.fill(unsafe { zeroValue<T>() })
            growthLeft = maxLoadForCap(hashes.size)
            count = 0
        }
        modCount++
    }

    /**
     * Retain only duplicate T.
     * Removes all elements from this collection that are not contained
     * in the specified collection. This function depends on the contains function.
     * Please note that. If the incoming interface is a subtype of a malicious implementation.
     * We do not guarantee the correctness of results for retaining duplicate elements.
     *
     * @param elements collections to be saved.
     *
     * @since 0.18.4
     */
    @Frozen
    public func retain(all!: Set<T>): Unit {
        removeIf { key => !all.contains(key) }
    }

    /**
     * Clone of hashset.
     *
     * @return a clone value of HashSet.
     *
     * @since 0.18.4
     */
    @Frozen
    public func clone(): HashSet<T> {
        return HashSet<T>(this)
    }

    /**
     * Ensure that there is sufficient capacity. additional indicates the quantity to be added.
     * If the additional parameter is negative, the hash map does not change.
     * If the additional parameter plus the size of the hashset is smaller than the capacity of the  array, the hashset does not change.
     *
     * @param additional size of the increment.
     *
     * @since 0.18.4
     */
    @Frozen
    public func reserve(additional: Int64): Unit {
        if (additional <= 0 || additional <= maxLoadForCap(hashes.size) - count) {
            return
        }
        let required = if (additional > HASHMAP_MAX_LOAD_LIMIT - count) {
            HASHMAP_MAX_LOAD_LIMIT
        } else {
            count + additional
        }
        rebuild(tableSizeForCapacity(required), hashes, keys, count)
    }

    /**
     * @description Maps all elements of type T in the current HashSet to elements of type R using the transform function, and returns them as a new HashSet.
     * 
     * @param transform The mapping closure to apply to each element.
     * @returns A new HashSet containing the transformed elements from the original HashSet.
     */
    @When[env != "ohos"]
    @OverflowWrapping
    public func map<R>(transform: (T) -> R): HashSet<R> where R <: Hashable & Equatable<R> {
        var result: HashSet<R> = HashSet<R>(this.size)
        if (count == 0) {
            return result
        }
        let hs = hashes
        let es = keys
        let len = hs.size
        var i = 0
        while (i < len) {
            if ((unsafe { hs.getUnchecked(i) } & 1) != 0) {
                result.add(transform(unsafe { es.getUnchecked(i) }))
            }
            i++
        }
        return result
    }

    /**
     * @description Returns a new HashSet<T> containing elements that satisfy the filtering condition.
     * 
     * @param predicate the given condition.
     * @returns a new HashSet containing elements that satisfy the filtering condition.
     */
    @When[env != "ohos"]
    @OverflowWrapping
    public func filter(predicate: (T) -> Bool): HashSet<T> {
        var result: HashSet<T> = HashSet<T>(this.size)
        if (count == 0) {
            return result
        }
        let hs = hashes
        let es = keys
        let len = hs.size
        var i = 0
        while (i < len) {
            if ((unsafe { hs.getUnchecked(i) } & 1) != 0) {
                let k = unsafe { es.getUnchecked(i) }
                if (predicate(k)) {
                    result.add(k)
                }
            }
            i++
        }
        return result
    }

    /**
     * @description Performs filtering and mapping operations simultaneously, returning a new HashSet.
     * 
     * @param transform the given mapping function.
     * @returns a new HashSet after filtering and mapping.
     */
    @When[env != "ohos"]
    @OverflowWrapping
    public func filterMap<R>(transform: (T) -> Option<R>): HashSet<R> where R <: Hashable & Equatable<R> {
        var result: HashSet<R> = HashSet<R>(this.size)
        if (count == 0) {
            return result
        }
        let hs = hashes
        let es = keys
        let len = hs.size
        var i = 0
        while (i < len) {
            if ((unsafe { hs.getUnchecked(i) } & 1) != 0) {
                match (transform(unsafe { es.getUnchecked(i) })) {
                    case Some(v) => result.add(v)
                    case None => ()
                }
            }
            i++
        }
        return result
    }

    /**
     * @description Iterates over all elements and performs the given operation.
     * 
     * @param action the given operation function.
     */
    @When[env != "ohos"]
    @OverflowWrapping
    public func forEach(action: (T) -> Unit): Unit {
        if (count == 0) {
            return
        }
        let hs = hashes
        let es = keys
        let len = hs.size
        var i = 0
        while (i < len) {
            if ((unsafe { hs.getUnchecked(i) } & 1) != 0) {
                action(unsafe { es.getUnchecked(i) })
            }
            i++
        }
    }

    /**
     * @description Determine whether all elements in the HashSet satisfy the condition.
     * 
     * @param predicate the given condition.
     * @returns true if all elements in the HashSet satisfy the condition, otherwise returns false.
     */
    @When[env != "ohos"]
    @OverflowWrapping
    public func all(predicate: (T) -> Bool): Bool {
        if (count == 0) {
            return true
        }
        let hs = hashes
        let es = keys
        let len = hs.size
        var i = 0
        while (i < len) {
            if ((unsafe { hs.getUnchecked(i) } & 1) != 0 && !predicate(unsafe { es.getUnchecked(i) })) {
                return false
            }
            i++
        }
        return true
    }

    /**
     * @description Determine whether there is any element in the HashSet that satisfies the condition.
     * 
     * @param predicate the given condition.
     * @returns Whether there is any element that satisfies the condition.
     */
    @When[env != "ohos"]
    @OverflowWrapping
    public func any(predicate: (T) -> Bool): Bool {
        if (count == 0) {
            return false
        }
        let hs = hashes
        let es = keys
        let len = hs.size
        var i = 0
        while (i < len) {
            if ((unsafe { hs.getUnchecked(i) } & 1) != 0 && predicate(unsafe { es.getUnchecked(i) })) {
                return true
            }
            i++
        }
        return false
    }

    /**
     * @description Determine whether all elements in the HashSet do not satisfy the condition.
     * 
     * @param predicate the given condition.
     * @returns Whether all elements in the current HashSet do not satisfy the condition.
     */
    @When[env != "ohos"]
    @OverflowWrapping
    public func none(predicate: (T) -> Bool): Bool {
        return !any(predicate)
    }

    /**
     * @description Computes from left to right using the specified initial value.
     * 
     * @param initial the given initial value of type R.
     * @param operation the given computation function.
     * @returns the final computed value.
     */
    @When[env != "ohos"]
    @OverflowWrapping
    public func fold<R>(initial: R, operation: (R, T) -> R): R {
        var result: R = initial
        if (count == 0) {
            return result
        }
        let hs = hashes
        let es = keys
        let len = hs.size
        var i = 0
        while (i < len) {
            if ((unsafe { hs.getUnchecked(i) } & 1) != 0) {
                result = operation(result, unsafe { es.getUnchecked(i) })
            }
            i++
        }
        return result
    }

    /**
     * @description Compute from left to right using the first element as the initial value.
     * 
     * @param operation the given computation function.
     * @returns the final computed value.
     */
    @When[env != "ohos"]
    @OverflowWrapping
    public func reduce(operation: (T, T) -> T): Option<T> {
        if (count == 0) {
            return None<T>
        }
        let hs = hashes
        let es = keys
        let len = hs.size
        var i = 0
        var result: T = unsafe { zeroValue<T>() }
        while (i < len) {
            let h = unsafe { hs.getUnchecked(i) }
            i++
            if ((h & 1) != 0) {
                result = unsafe { es.getUnchecked(i - 1) }
                break
            }
        }
        while (i < len) {
            if ((unsafe { hs.getUnchecked(i) } & 1) != 0) {
                result = operation(result, unsafe { es.getUnchecked(i) })
            }
            i++
        }
        return Some(result)
    }

    /**
     * Returns the capacity of the hashSet.
     *
     * @return the capacity of the hashSet.
     *
     * @since 0.18.4
     */
    @Frozen
    public prop capacity: Int64 {
        get() {
            return hashes.size
        }
    }

    /**
     * Returns iterator of hashSet.
     *
     * @return iterator of Keys.
     *
     * @since 0.18.4
     */
    @Frozen
    public func iterator(): Iterator<T> {
        return HashSetIterator<T>(this, hashes, keys)
    }

    @When[local_mode_api == "on"]
    @Frozen
    public exclave func iterator(this @local!): Iterator<T> @local! {
        return HashSetIterator<T>(this, hashes, keys) @local!
    }

    /**
     * Returns sizes of key-value.
     *
     * @return sizes of key-value.
     *
     * @since 0.18.4
     */
    @Frozen
    public prop size: Int64 {
        get() {
            return count
        }
    }

    /**
     * Check whether the size is empty. If yes, true is returned. Otherwise, false is returned.
     *
     * @return bool if yes, true is returned. Otherwise, false is returned.
     *
     * @since 0.18.4
     */
    @Frozen
    public func isEmpty(): Bool {
        return count == 0
    }

    @When[local_mode_api == "on"]
    @Frozen
    public func isEmpty(this @local?): Bool {
        return count == 0
    }

    /**
     * Returns the element in this HashSet as an Array.
     *
     * @throws IndexOutOfBoundsException if "mySize" is out of bound.
     */
    @Frozen
    @OverflowWrapping
    public func toArray(): Array<T> {
        let result = Array<T>(count, repeat: unsafe { zeroValue<T>() })
        var index = 0
        var wi = 0
        while (index < count) {
            var mask = !unsafe { ctrl.getUnchecked(wi) } & SWAR_HIGH
            while (mask != 0u64) {
                unsafe { result.setUnchecked(index, keys.getUnchecked((wi << 3) + swarFirstLane(mask))) }
                index++
                mask &= mask - 1u64
            }
            wi++
        }
        return result
    }

    @When[local_mode_api == "on"]
    @Frozen
    public exclave func toArray(this @local!): Array<T> @local! {
        let result = Array<T>(count, repeat: unsafe { zeroValue2<T>() }) @local!
        var index = 0
        for (key in this) {
            result[index] = key
            index++
        }
        return result
    }

    /**
     * Computes the intersection of this set and another set.
     * Returns a new set containing only the elements that are present in both sets.
     *
     * - Parameter other: Another set to intersect with.
     * - Returns: A new `HashSet` containing elements common to both sets.
     *
     * Example:
     * ```
     * let set1 = HashSet([1, 2, 3])
     * let set2 = HashSet([2, 3, 4])
     * let result = set1 & set2 // result is [2, 3]
     * ```
     */
    @Frozen
    public operator func &(other: ReadOnlySet<T>): HashSet<T> {
        let result = HashSet<T>(this.size)
        for (key in this where other.contains(key)) {
            result.add(key)
        }
        return result
    }

    /**
     * Computes the union of this set and another set.
     * Returns a new set containing all unique elements from both sets.
     *
     * - Parameter other: Another set to unite with.
     * - Returns: A new `HashSet` containing all unique elements from both sets.
     *
     * Example:
     * ```
     * let set1 = HashSet([1, 2, 3])
     * let set2 = HashSet([3, 4, 5])
     * let result = set1 | set2 // result is [1, 2, 3, 4, 5]
     * ```
     */
    @Frozen
    public operator func |(other: ReadOnlySet<T>): HashSet<T> {
        let result = this.clone()
        result.add(all: other)
        return result
    }

    /**
     * Computes the difference of this set and another set.
     * Returns a new set containing elements that are present in this set but not in the other set.
     *
     * - Parameter other: Another set to subtract from this set.
     * - Returns: A new `HashSet` containing elements unique to this set.
     *
     * Example:
     * ```
     * let set1 = HashSet([1, 2, 3])
     * let set2 = HashSet([3, 4, 5])
     * let result = set1 - set2 // result is [1, 2]
     * ```
     */
    @Frozen
    public operator func -(other: ReadOnlySet<T>): HashSet<T> {
        let result = HashSet<T>(this.size)
        for (key in this where !other.contains(key)) {
            result.add(key)
        }
        return result
    }

    @Frozen
    private func initialize(capacity: Int64): Unit {
        if (capacity < 0) {
            throw IllegalArgumentException(invalidCapacityMessage(capacity))
        }
        if (capacity > 0) {
            rebuild(tableSizeForCapacity(capacity), hashes, keys, 0)
        }
    }

    // A hit returns its slot. On a miss the complement encodes the insertion
    // slot. For ordinary add, remember the first unequal key with the same
    // full hash so the newest collision remains at the head, as in HashMap.
    @Frozen
    @OverflowWrapping
    private func probe(key: T, h: Int64, inserting: Bool, readOnly: Bool): (Int64, Int64) {
        let splat = h2Tag(h) * SWAR_ONES
        let initial = modCount
        while (true) {
            let version = modCount
            let controls = ctrl
            let mask = groupMask
            var group = Int64(UInt64(h) >> (shift & 63u64)) & mask
            var step = 0
            var tomb = -1
            var head = -1
            while (true) {
                let lo = unsafe { controls.getUnchecked(group) }
                let hi = unsafe { controls.getUnchecked(group + 1) }
                var left = swarMatchH2(lo, splat)
                var right = swarMatchH2(hi, splat)
                while ((left | right) != 0u64) {
                    let slot = firstSetSlot(group, left, right)
                    if (left != 0u64) { left &= left - 1u64 } else { right &= right - 1u64 }
                    if (unsafe { hashes.getUnchecked(slot) } == h) {
                        let equal = key == unsafe { keys.getUnchecked(slot) }
                        // A successful contains requires no further slot access.
                        if (readOnly && equal) { return (slot, -1) }
                        if (modCount != version) { break }
                        if (equal) { return (slot, -1) }
                        if (inserting && head < 0 && initial == version) { head = slot }
                    }
                }
                if (modCount != version) { break }
                if (swarHasEmpty2(lo, hi)) {
                    if (!inserting) { return (-1, -1) }
                    let target = if (tomb >= 0) { tomb } else {
                        firstSetSlot(group, swarMatchEmpty(lo), swarMatchEmpty(hi))
                    }
                    return (!target, head)
                }
                if (inserting && tomb < 0 && ((lo | hi) & SWAR_HIGH) != 0u64) {
                    tomb = firstSetSlot(group, lo & SWAR_HIGH, hi & SWAR_HIGH)
                }
                step += 2
                group = (group + step) & mask
            }
            // Equality changed the table. Discard every candidate and restart
            // from the new home group without invoking hashCode a second time.
        }
        return (-1, -1)
    }

    @Frozen
    @OverflowWrapping
    private func insert(key: T, swapHead: Bool): Bool {
        let h = mixHash(key.hashCode())
        if (hashes.size == 0) {
            rebuild(HASHMAP_MIN_CAPACITY, hashes, keys, 0)
        }
        let group = Int64(UInt64(h) >> (shift & 63u64)) & groupMask
        let lo = unsafe { ctrl.getUnchecked(group) }
        let hi = unsafe { ctrl.getUnchecked(group + 1) }
        let splat = h2Tag(h) * SWAR_ONES
        if (growthLeft > 0 && (swarMatchH2(lo, splat) | swarMatchH2(hi, splat)) == 0u64 &&
            swarHasEmpty2(lo, hi)) {
            let target = firstSetSlot(group, swarMatchEmpty(lo), swarMatchEmpty(hi))
            let wi = target >> 3
            let old = if (wi == group) { lo } else { hi }
            unsafe {
                ctrl.setUnchecked(wi, withSetTag(old, target, h2Tag(h)))
                hashes.setUnchecked(target, h)
                keys.setUnchecked(target, key)
            }
            growthLeft--
            count++
            modCount++
            return true
        }
        let (found, head) = probe(key, h, true, false)
        if (found >= 0) { return false }
        var slot = !found
        let grow = growthLeft == 0 && isEmptySlot(unsafe { ctrl.getUnchecked(slot >> 3) }, slot)
        if (grow) {
            rebuild(nextSetCapacity(hashes.size, count), hashes, keys, count)
            slot = vacantSlot(ctrl, h, shift, groupMask)
        }
        let wi = slot >> 3
        let word = unsafe { ctrl.getUnchecked(wi) }
        if (isEmptySlot(word, slot)) { growthLeft-- }
        unsafe {
            ctrl.setUnchecked(wi, withSetTag(word, slot, h2Tag(h)))
            hashes.setUnchecked(slot, h)
            if (swapHead && !grow && head >= 0) {
                keys.setUnchecked(slot, keys.getUnchecked(head))
                keys.setUnchecked(head, key)
            } else {
                keys.setUnchecked(slot, key)
            }
        }
        count++
        modCount++
        return true
    }

    @Frozen
    @OverflowWrapping
    private func erase(slot: Int64): Unit {
        let wi = slot >> 3
        let group = wi & !1
        // A group that was full may have displaced keys in later groups.
        let lo = unsafe { ctrl.getUnchecked(group) }
        let hi = unsafe { ctrl.getUnchecked(group + 1) }
        let tag = if (swarHasEmpty2(lo, hi)) {
            growthLeft++
            CTRL_EMPTY
        } else {
            CTRL_DELETED
        }
        let old = if (wi == group) { lo } else { hi }
        unsafe {
            ctrl.setUnchecked(wi, withSetTag(old, slot, tag))
            hashes.setUnchecked(slot, 0)
            keys.setUnchecked(slot, zeroValue<T>())
        }
        count--
        modCount++
    }

    @Frozen
    @OverflowWrapping
    private func rebuild(cap: Int64, oldHashes: Array<Int64>, oldKeys: Array<T>, n: Int64): Unit {
        if (cap == HASHMAP_MAX_CAPACITY) {
            throw IllegalMemoryException("HashMap capacity limit exceeded.")
        }
        // Pad an eight-slot table with an always-empty second control word.
        // Its six-key load limit guarantees a free lane in the first word.
        let words = if (cap == HASHMAP_MIN_CAPACITY) { 2 } else { cap >> 3 }
        let newShift = if (cap == HASHMAP_MIN_CAPACITY) { 63u64 } else { shiftForCap(cap) + 3u64 }
        let controls = Array<UInt64>(words, repeat: SWAR_HIGH)
        let mixed = Array<Int64>(cap, repeat: 0)
        let payload = Array<T>(cap, repeat: unsafe { zeroValue<T>() })
        var moved = 0
        var i = 0
        while (moved < n) {
            let h = unsafe { oldHashes.getUnchecked(i) }
            if (h != 0) {
                let slot = vacantSlot(controls, h, newShift, words - 2)
                let wi = slot >> 3
                unsafe {
                    controls.setUnchecked(wi, withSetTag(controls.getUnchecked(wi), slot, h2Tag(h)))
                    mixed.setUnchecked(slot, h)
                    payload.setUnchecked(slot, oldKeys.getUnchecked(i))
                }
                moved++
            }
            i++
        }
        ctrl = controls
        hashes = mixed
        keys = payload
        shift = newShift
        groupMask = words - 2
        growthLeft = maxLoadForCap(cap) - n
        count = n
        modCount++
    }

    @When[local_mode_api == "on"]
    @Frozen
    @OverflowWrapping
    private func probeLocal(this @local?, key: T @local?, h: Int64, inserting: Bool): Int64 {
        let splat = h2Tag(h) * SWAR_ONES
        while (true) {
            let version = modCount
            let controls = ctrl
            let mask = groupMask
            var group = Int64(UInt64(h) >> (shift & 63u64)) & mask
            var step = 0
            var tomb = -1
            while (true) {
                let lo = unsafe { controls.getUnchecked(group) }
                let hi = unsafe { controls.getUnchecked(group + 1) }
                var left = swarMatchH2(lo, splat)
                var right = swarMatchH2(hi, splat)
                while ((left | right) != 0u64) {
                    let slot = firstSetSlot(group, left, right)
                    if (left != 0u64) { left &= left - 1u64 } else { right &= right - 1u64 }
                    if (unsafe { hashes.getUnchecked(slot) } == h) {
                        let equal = key == unsafe { keys.getUnchecked(slot) }
                        // A successful contains requires no further slot access.
                        if (!inserting && equal) { return slot }
                        if (modCount != version) { break }
                        if (equal) { return slot }
                    }
                }
                if (modCount != version) { break }
                if (swarHasEmpty2(lo, hi)) {
                    if (!inserting) { return -1 }
                    let target = if (tomb >= 0) { tomb } else {
                        firstSetSlot(group, swarMatchEmpty(lo), swarMatchEmpty(hi))
                    }
                    return !target
                }
                if (inserting && tomb < 0 && ((lo | hi) & SWAR_HIGH) != 0u64) {
                    tomb = firstSetSlot(group, lo & SWAR_HIGH, hi & SWAR_HIGH)
                }
                step += 2
                group = (group + step) & mask
            }
            // Equality changed the table. Discard every candidate and restart
            // from the new home group without invoking hashCode a second time.
        }
        return -1
    }

    @When[local_mode_api == "on"]
    @Frozen
    @OverflowWrapping
    private exclave func rebuildLocal(this @local!, cap: Int64): Unit {
        let n = count
        if (cap == HASHMAP_MAX_CAPACITY) {
            throw IllegalMemoryException("HashMap capacity limit exceeded.")
        }
        // Pad an eight-slot table with an always-empty second control word.
        // Its six-key load limit guarantees a free lane in the first word.
        let words = if (cap == HASHMAP_MIN_CAPACITY) { 2 } else { cap >> 3 }
        let newShift = if (cap == HASHMAP_MIN_CAPACITY) { 63u64 } else { shiftForCap(cap) + 3u64 }
        let controls = Array<UInt64>(words, repeat: SWAR_HIGH) @local!
        let mixed = Array<Int64>(cap, repeat: 0) @local!
        let payload = Array<T>(cap, repeat: unsafe { zeroValue2<T>() }) @local!
        var moved = 0
        var i = 0
        while (moved < n) {
            let h = unsafe { hashes.getUnchecked(i) }
            if (h != 0) {
                let slot = vacantSlotLocal(controls, h, newShift, words - 2)
                let wi = slot >> 3
                unsafe {
                    controls.setUnchecked(wi, withSetTag(controls.getUnchecked(wi), slot, h2Tag(h)))
                    mixed.setUnchecked(slot, h)
                    payload.setUnchecked(slot, keys.getUnchecked(i))
                }
                moved++
            }
            i++
        }
        ctrl = controls
        hashes = mixed
        keys = payload
        shift = newShift
        groupMask = words - 2
        growthLeft = maxLoadForCap(cap) - n
        modCount++
    }
}
/**
 * Defines the HashSet inherits the Equalable method and determines whether = = and! = methods.
 *
 * @since 0.18.4
 */
extend<T> HashSet<T> <: Equatable<HashSet<T>> {
    /** overloaded determination equal function. */
    @Frozen
    public operator func ==(other: HashSet<T>): Bool {
        if (this.size != other.size) {
            return false
        }
        for (key in other where !this.contains(key)) {
            return false
        }
        return true
    }

    /** overloaded determination unequal function. */
    @Frozen
    public operator func !=(other: HashSet<T>): Bool {
        return !(this == other)
    }
}

extend<T> HashSet<T> <: ToString where T <: ToString {
    @Frozen
    public func toString(): String {
        return collectionToString<HashSet<T>, T>(this)
    }
}

@Frozen
@OverflowWrapping
func firstSetSlot(group: Int64, lo: UInt64, hi: UInt64): Int64 {
    return (group << 3) + if (lo != 0u64) { swarFirstLane(lo) } else { 8 + swarFirstLane(hi) }
}

@Frozen
func isEmptySlot(word: UInt64, slot: Int64): Bool {
    return ((word >> UInt64((slot & 7) << 3)) & 0xffu64) == CTRL_EMPTY
}

@Frozen
func withSetTag(word: UInt64, slot: Int64, tag: UInt64): UInt64 {
    let bits = UInt64((slot & 7) << 3)
    return (word & !(0xffu64 << bits)) | (tag << bits)
}

@Frozen
func nextSetCapacity(cap: Int64, count: Int64): Int64 {
    // Reclaim tombstones in place when at least cap/8 headroom remains.
    return if (count > maxLoadForCap(cap) - (cap >> 3)) { cap << 1 } else { cap }
}

@Frozen
@OverflowWrapping
func vacantSlot(ctrl: Array<UInt64>, h: Int64, shift: UInt64, mask: Int64): Int64 {
    var group = Int64(UInt64(h) >> (shift & 63u64)) & mask
    var step = 0
    while (true) {
        let lo = unsafe { ctrl.getUnchecked(group) } & SWAR_HIGH
        let hi = unsafe { ctrl.getUnchecked(group + 1) } & SWAR_HIGH
        if ((lo | hi) != 0u64) { return firstSetSlot(group, lo, hi) }
        step += 2
        group = (group + step) & mask
    }
    return -1
}

@When[local_mode_api == "on"]
@Frozen
@OverflowWrapping
func vacantSlotLocal(ctrl: Array<UInt64> @local?, h: Int64, shift: UInt64, mask: Int64): Int64 {
    var group = Int64(UInt64(h) >> (shift & 63u64)) & mask
    var step = 0
    while (true) {
        let lo = unsafe { ctrl.getUnchecked(group) } & SWAR_HIGH
        let hi = unsafe { ctrl.getUnchecked(group + 1) } & SWAR_HIGH
        if ((lo | hi) != 0u64) { return firstSetSlot(group, lo, hi) }
        step += 2
        group = (group + step) & mask
    }
    return -1
}

// Scan the live mixed hashes in slot order. Check the version on every
// next(), including calls after exhaustion and after a resize.
class HashSetIterator<T> <: Iterator<T> where T <: Hashable & Equatable<T> {
    private let owner: HashSet<T>
    private let hashes: Array<Int64>
    private let keys: Array<T>
    private let version: Int64
    private var index: Int64 = 0

    @Frozen
    init(owner: HashSet<T>, hashes: Array<Int64>, keys: Array<T>) {
        this.owner = owner
        this.hashes = hashes
        this.keys = keys
        version = owner.modCount
    }

    @When[local_mode_api == "on"]
    @Frozen
    exclave init(this @local!, owner: HashSet<T> @local!, hashes: Array<Int64> @local!, keys: Array<T> @local!) {
        this.owner = owner
        this.hashes = hashes
        this.keys = keys
        version = owner.modCount
    }

    @Frozen
    @OverflowWrapping
    public func next(): Option<T> {
        if (version != owner.modCount) { throw ConcurrentModificationException() }
        let hs = hashes
        var i = index
        while (i < hs.size) {
            if (unsafe { hs.getUnchecked(i) } != 0) {
                index = i + 1
                return Option<T>.Some(unsafe { keys.getUnchecked(i) })
            }
            i++
        }
        index = i
        return Option<T>.None
    }

    @When[local_mode_api == "on"]
    @Frozen
    @OverflowWrapping
    public exclave func next(this @local!): Option<T> @local! {
        if (version != owner.modCount) { throw ConcurrentModificationException() }
        let hs = hashes
        var i = index
        while (i < hs.size) {
            if (unsafe { hs.getUnchecked(i) } != 0) {
                index = i + 1
                return Option<T>.Some(unsafe { keys.getUnchecked(i) }) @local!
            }
            i++
        }
        index = i
        return Option<T>.None
    }

    @When[local_mode_api == "on"]
    @Frozen
    @OverflowWrapping
    public exclave func next(this @local?): Option<T> @local? {
        if (version != owner.modCount) { throw ConcurrentModificationException() }
        let hs = hashes
        while (index < hs.size) {
            let slot = index
            index++
            if (unsafe { hs.getUnchecked(slot) } != 0) {
                let key: T @local? = unsafe { keys.getUnchecked(slot) }
                let item: Option<T> @local? = Option<T>.Some(key)
                return item
            }
        }
        return Option<T>.None
    }
}
