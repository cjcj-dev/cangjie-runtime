/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

package std.sort

const PDQ_INSERTION_THRESHOLD: Int64 = 24
const PDQ_UNGUARDED_INSERTION_THRESHOLD: Int64 = 32
const PDQ_NINTHER_THRESHOLD: Int64 = 128
const PDQ_PARTIAL_INSERTION_LIMIT: Int64 = 8
const PDQ_BLOCK_THRESHOLD: Int64 = 16
const RADIX_THRESHOLD_32: Int64 = 256
const RADIX_THRESHOLD_64: Int64 = 512
const BYTE_RANGE_THRESHOLD: Int64 = 1024

func tryPrimitiveUnstableSort<T>(data: Array<T>, descending: Bool): Bool where T <: Comparable<T> {
    if (let Some(concreteData) <- (data as Array<Int64>)) {
        primitiveSortInt64(concreteData, descending)
        return true
    }
    if (let Some(concreteData) <- (data as Array<Int32>)) {
        primitiveUnstableSortInt32(concreteData, descending)
        return true
    }
    if (let Some(concreteData) <- (data as Array<Float64>)) {
        primitiveUnstableSortFloat64(concreteData, descending)
        return true
    }
    if (let Some(concreteData) <- (data as Array<Float32>)) {
        primitiveUnstableSortFloat32(concreteData, descending)
        return true
    }
    if (let Some(concreteData) <- (data as Array<UInt64>)) {
        primitiveSortUInt64(concreteData, descending)
        return true
    }
    if (let Some(concreteData) <- (data as Array<UInt32>)) {
        primitiveSortUInt32(concreteData, descending)
        return true
    }
    if (let Some(concreteData) <- (data as Array<UInt8>)) {
        primitiveUnstableSortUInt8(concreteData, descending)
        return true
    }
    if (let Some(concreteData) <- (data as Array<Int8>)) {
        primitiveUnstableSortInt8(concreteData, descending)
        return true
    }
    if (let Some(concreteData) <- (data as Array<Int16>)) {
        primitiveUnstableSortInt16(concreteData, descending)
        return true
    }
    if (let Some(concreteData) <- (data as Array<UInt16>)) {
        primitiveUnstableSortUInt16(concreteData, descending)
        return true
    }
    if (let Some(concreteData) <- (data as Array<IntNative>)) {
        primitiveUnstableSortIntNative(concreteData, descending)
        return true
    }
    if (let Some(concreteData) <- (data as Array<UIntNative>)) {
        primitiveUnstableSortUIntNative(concreteData, descending)
        return true
    }
    if (let Some(concreteData) <- (data as Array<Float16>)) {
        primitiveUnstableSortFloat16(concreteData, descending)
        return true
    }
    if (let Some(concreteData) <- (data as Array<Rune>)) {
        primitiveUnstableSortRune(concreteData, descending)
        return true
    }
    if (let Some(strings) <- (data as Array<String>)) {
        return tryStringPrefixSort(strings, descending)
    }
    return false
}

// Equal integer values are bit-identical, so the shared integer paths
// may use the same in-place small sorts in both modes.
func tryPrimitiveStableSort<T>(data: Array<T>, descending: Bool): Bool where T <: Comparable<T> {
    if (let Some(concreteData) <- (data as Array<Int64>)) {
        primitiveSortInt64(concreteData, descending)
        return true
    }
    if (let Some(concreteData) <- (data as Array<Int32>)) {
        primitiveStableSortInt32(concreteData, descending)
        return true
    }
    if (let Some(concreteData) <- (data as Array<Float64>)) {
        primitiveStableSortFloat64(concreteData, descending)
        return true
    }
    if (let Some(concreteData) <- (data as Array<Float32>)) {
        primitiveStableSortFloat32(concreteData, descending)
        return true
    }
    if (let Some(concreteData) <- (data as Array<UInt64>)) {
        primitiveSortUInt64(concreteData, descending)
        return true
    }
    if (let Some(concreteData) <- (data as Array<UInt32>)) {
        primitiveSortUInt32(concreteData, descending)
        return true
    }
    if (let Some(concreteData) <- (data as Array<UInt8>)) {
        primitiveStableSortUInt8(concreteData, descending)
        return true
    }
    if (let Some(concreteData) <- (data as Array<Int8>)) {
        primitiveStableSortInt8(concreteData, descending)
        return true
    }
    if (let Some(concreteData) <- (data as Array<Int16>)) {
        primitiveStableSortInt16(concreteData, descending)
        return true
    }
    if (let Some(concreteData) <- (data as Array<UInt16>)) {
        primitiveStableSortUInt16(concreteData, descending)
        return true
    }
    if (let Some(concreteData) <- (data as Array<IntNative>)) {
        primitiveStableSortIntNative(concreteData, descending)
        return true
    }
    if (let Some(concreteData) <- (data as Array<UIntNative>)) {
        primitiveStableSortUIntNative(concreteData, descending)
        return true
    }
    if (let Some(concreteData) <- (data as Array<Float16>)) {
        primitiveStableSortFloat16(concreteData, descending)
        return true
    }
    if (let Some(concreteData) <- (data as Array<Rune>)) {
        primitiveStableSortRune(concreteData, descending)
        return true
    }
    if (let Some(strings) <- (data as Array<String>)) {
        return tryStringPrefixSort(strings, descending)
    }
    return false
}

// A big-endian, zero-padded prefix preserves lexicographic order for
// unequal prefixes. Ties (including embedded NULs) need full comparisons.
@OverflowWrapping
private func stringPrefix(s: String): UInt64 {
    if (s.size >= 4) {
        return (UInt64(s[0]) << 56) | (UInt64(s[1]) << 48) | (UInt64(s[2]) << 40) | (UInt64(s[3]) << 32)
    }
    var prefix = 0u64
    for (i in 0..s.size) {
        prefix |= UInt64(s[i]) << (56 - 8 * i)
    }
    return prefix
}

private func sortStringRun(data: Array<String>, descending: Bool): Unit {
    if (descending) {
        data.timSort({l: String, r: String => r.compare(l)})
    } else {
        data.timSort()
    }
}

@OverflowWrapping
private func tryStringPrefixSort(data: Array<String>, descending: Bool): Bool {
    let n = data.size
    if (n < RADIX_THRESHOLD_64 || n > Int64(UInt32.Max)) {
        return false
    }
    if (checkOrderStable(data, descending)) {
        return true
    }
    let first = stringPrefix(data[0])
    if (first == stringPrefix(data[n / 2]) && first == stringPrefix(data[n - 1])) {
        // A shared prefix offers little discrimination. Sort the original runs directly.
        sortStringRun(data, descending)
        return true
    }
    // Invert only the prefix for descending order. The low half orders
    // ties by original index, preserving stability during permutation.
    let mask = if (descending) { 0xFFFF_FFFF_0000_0000u64 } else { 0u64 }
    let keys = Array<UInt64>(n, {i => (stringPrefix(data[i]) ^ mask) | UInt64(i)})
    radixSortUInt64(keys, false)
    // Follow permutation cycles in place. A consumed key points to its
    // own slot, leaving the prefix intact for the tie scan.
    for (i in 0..n) {
        var src = Int64(keys[i] & 0xFFFF_FFFFu64)
        if (src == i) {
            continue
        }
        let saved = data[i]
        var dst = i
        while (src != i) {
            data[dst] = data[src]
            keys[dst] = (keys[dst] & 0xFFFF_FFFF_0000_0000u64) | UInt64(dst)
            dst = src
            src = Int64(keys[dst] & 0xFFFF_FFFFu64)
        }
        data[dst] = saved
        keys[dst] = (keys[dst] & 0xFFFF_FFFF_0000_0000u64) | UInt64(dst)
    }
    var begin = 0
    while (begin < n) {
        var end = begin + 1
        let prefix = keys[begin] >> 32
        while (end < n && keys[end] >> 32 == prefix) {
            end++
        }
        if (end > begin + 1) {
            sortStringRun(data[begin..end], descending)
        }
        begin = end
    }
    return true
}

// ============================================================================
// Common primitive helpers: pre-order checks, small sorts, stable merge sort
// ============================================================================

@OverflowWrapping
private func floorLog2(n: Int64): Int64 {
    var x = n
    var log: Int64 = 0
    while (x > 1) {
        x >>= 1
        log++
    }
    return log
}

@OverflowWrapping
private func checkOrderUnstable<T>(data: Array<T>, descending: Bool): Bool where T <: Comparable<T> {
    let n = data.size
    if (descending) {
        var i: Int64 = 0
        while (i + 1 < n && unsafe { data.getUnchecked(i) } >= unsafe { data.getUnchecked(i + 1) }) {
            i++
        }
        if (i + 1 == n) {
            return true
        }
        if (i == 0) {
            var j: Int64 = 0
            while (j + 1 < n && unsafe { data.getUnchecked(j) } <= unsafe { data.getUnchecked(j + 1) }) {
                j++
            }
            if (j + 1 == n) {
                data.reverseRange(0, n - 1)
                return true
            }
        }
    } else {
        var i: Int64 = 0
        while (i + 1 < n && unsafe { data.getUnchecked(i) } <= unsafe { data.getUnchecked(i + 1) }) {
            i++
        }
        if (i + 1 == n) {
            return true
        }
        if (i == 0) {
            var j: Int64 = 0
            while (j + 1 < n && unsafe { data.getUnchecked(j) } >= unsafe { data.getUnchecked(j + 1) }) {
                j++
            }
            if (j + 1 == n) {
                data.reverseRange(0, n - 1)
                return true
            }
        }
    }
    return false
}

@OverflowWrapping
private func checkOrderStable<T>(data: Array<T>, descending: Bool): Bool where T <: Comparable<T> {
    let n = data.size
    if (descending) {
        var i: Int64 = 0
        while (i + 1 < n && unsafe { data.getUnchecked(i) } >= unsafe { data.getUnchecked(i + 1) }) {
            i++
        }
        if (i + 1 == n) {
            return true
        }
        if (i == 0) {
            var j: Int64 = 0
            while (j + 1 < n && unsafe { data.getUnchecked(j) } < unsafe { data.getUnchecked(j + 1) }) {
                j++
            }
            if (j + 1 == n) {
                data.reverseRange(0, n - 1)
                return true
            }
        }
    } else {
        var i: Int64 = 0
        while (i + 1 < n && unsafe { data.getUnchecked(i) } <= unsafe { data.getUnchecked(i + 1) }) {
            i++
        }
        if (i + 1 == n) {
            return true
        }
        if (i == 0) {
            var j: Int64 = 0
            while (j + 1 < n && unsafe { data.getUnchecked(j) } > unsafe { data.getUnchecked(j + 1) }) {
                j++
            }
            if (j + 1 == n) {
                data.reverseRange(0, n - 1)
                return true
            }
        }
    }
    return false
}

// Six layers, 19 comparisons. Use the first eight as a sorted prefix for
// insertion sort so the same network also covers intermediate slice sizes.
@OverflowWrapping
private func sort8Asc<T>(data: Array<T>, b: Int64): Unit where T <: Comparable<T> {
    sort2Asc(data, b, b + 2)
    sort2Asc(data, b + 1, b + 3)
    sort2Asc(data, b + 4, b + 6)
    sort2Asc(data, b + 5, b + 7)
    sort2Asc(data, b, b + 4)
    sort2Asc(data, b + 1, b + 5)
    sort2Asc(data, b + 2, b + 6)
    sort2Asc(data, b + 3, b + 7)
    sort2Asc(data, b, b + 1)
    sort2Asc(data, b + 2, b + 3)
    sort2Asc(data, b + 4, b + 5)
    sort2Asc(data, b + 6, b + 7)
    sort2Asc(data, b + 2, b + 4)
    sort2Asc(data, b + 3, b + 5)
    sort2Asc(data, b + 1, b + 4)
    sort2Asc(data, b + 3, b + 6)
    sort2Asc(data, b + 1, b + 2)
    sort2Asc(data, b + 3, b + 4)
    sort2Asc(data, b + 5, b + 6)
}

@OverflowWrapping
private func insertionSortAsc<T>(data: Array<T>, begin: Int64, end: Int64): Unit where T <: Comparable<T> {
    var i = begin + 1
    if (end - begin >= 7) {
        sort8Asc(data, begin)
        i = begin + 8
    }
    while (i <= end) {
        let key = unsafe { data.getUnchecked(i) }
        var j = i - 1
        var v = unsafe { data.getUnchecked(j) }
        if (v > key) {
            unsafe { data.setUnchecked(i, v) }
            j--
            while (j >= begin) {
                v = unsafe { data.getUnchecked(j) }
                if (v > key) {
                    unsafe { data.setUnchecked(j + 1, v) }
                    j--
                } else {
                    break
                }
            }
            unsafe { data.setUnchecked(j + 1, key) }
        }
        i++
    }
}

// Precondition: begin >= 1 and data[begin - 1] <= data[k] for all k in [begin, end].
@OverflowWrapping
private func insertionSortUnguardedAsc<T>(data: Array<T>, begin: Int64, end: Int64): Unit where T <: Comparable<T> {
    var i = begin + 1
    while (i <= end) {
        let key = unsafe { data.getUnchecked(i) }
        var j = i - 1
        var v = unsafe { data.getUnchecked(j) }
        if (v > key) {
            while (true) {
                unsafe { data.setUnchecked(j + 1, v) }
                j--
                v = unsafe { data.getUnchecked(j) }
                if (!(v > key)) {
                    break
                }
            }
            unsafe { data.setUnchecked(j + 1, key) }
        }
        i++
    }
}

@OverflowWrapping
private func insertionSortDesc<T>(data: Array<T>, begin: Int64, end: Int64): Unit where T <: Comparable<T> {
    var i = begin + 1
    while (i <= end) {
        let key = unsafe { data.getUnchecked(i) }
        var j = i - 1
        var v = unsafe { data.getUnchecked(j) }
        if (v < key) {
            unsafe { data.setUnchecked(i, v) }
            j--
            while (j >= begin) {
                v = unsafe { data.getUnchecked(j) }
                if (v < key) {
                    unsafe { data.setUnchecked(j + 1, v) }
                    j--
                } else {
                    break
                }
            }
            unsafe { data.setUnchecked(j + 1, key) }
        }
        i++
    }
}

// Precondition: begin >= 1 and data[begin - 1] >= data[k] for all k in [begin, end].
@OverflowWrapping
private func insertionSortUnguardedDesc<T>(data: Array<T>, begin: Int64, end: Int64): Unit where T <: Comparable<T> {
    var i = begin + 1
    while (i <= end) {
        let key = unsafe { data.getUnchecked(i) }
        var j = i - 1
        var v = unsafe { data.getUnchecked(j) }
        if (v < key) {
            while (true) {
                unsafe { data.setUnchecked(j + 1, v) }
                j--
                v = unsafe { data.getUnchecked(j) }
                if (!(v < key)) {
                    break
                }
            }
            unsafe { data.setUnchecked(j + 1, key) }
        }
        i++
    }
}

@OverflowWrapping
private func partialInsertionSortAsc<T>(data: Array<T>, begin: Int64, end: Int64): Bool where T <: Comparable<T> {
    var limit = PDQ_PARTIAL_INSERTION_LIMIT
    var i = begin + 1
    while (i <= end) {
        let key = unsafe { data.getUnchecked(i) }
        let prev = unsafe { data.getUnchecked(i - 1) }
        if (key < prev) {
            var j = i - 1
            unsafe { data.setUnchecked(i, prev) }
            j--
            while (j >= begin) {
                let v = unsafe { data.getUnchecked(j) }
                if (key < v) {
                    unsafe { data.setUnchecked(j + 1, v) }
                    j--
                } else {
                    break
                }
            }
            unsafe { data.setUnchecked(j + 1, key) }
            limit -= (i - (j + 1))
            if (limit < 0) {
                return false
            }
        }
        i++
    }
    return true
}

@OverflowWrapping
private func partialInsertionSortDesc<T>(data: Array<T>, begin: Int64, end: Int64): Bool where T <: Comparable<T> {
    var limit = PDQ_PARTIAL_INSERTION_LIMIT
    var i = begin + 1
    while (i <= end) {
        let key = unsafe { data.getUnchecked(i) }
        let prev = unsafe { data.getUnchecked(i - 1) }
        if (key > prev) {
            var j = i - 1
            unsafe { data.setUnchecked(i, prev) }
            j--
            while (j >= begin) {
                let v = unsafe { data.getUnchecked(j) }
                if (key > v) {
                    unsafe { data.setUnchecked(j + 1, v) }
                    j--
                } else {
                    break
                }
            }
            unsafe { data.setUnchecked(j + 1, key) }
            limit -= (i - (j + 1))
            if (limit < 0) {
                return false
            }
        }
        i++
    }
    return true
}

@OverflowWrapping
private func sort2Asc<T>(data: Array<T>, a: Int64, b: Int64): Unit where T <: Comparable<T> {
    unsafe {
        let va = data.getUnchecked(a)
        let vb = data.getUnchecked(b)
        let lt = vb < va
        data.setUnchecked(a, if (lt) { vb } else { va })
        data.setUnchecked(b, if (lt) { va } else { vb })
    }
}

@OverflowWrapping
private func sort3Asc<T>(data: Array<T>, a: Int64, b: Int64, c: Int64): Unit where T <: Comparable<T> {
    unsafe {
        var v0 = data.getUnchecked(a)
        var v1 = data.getUnchecked(b)
        var v2 = data.getUnchecked(c)
        var lt = v1 < v0
        var lo = if (lt) { v1 } else { v0 }
        var hi = if (lt) { v0 } else { v1 }
        v0 = lo
        v1 = hi
        lt = v2 < v1
        lo = if (lt) { v2 } else { v1 }
        hi = if (lt) { v1 } else { v2 }
        v1 = lo
        v2 = hi
        lt = v1 < v0
        lo = if (lt) { v1 } else { v0 }
        hi = if (lt) { v0 } else { v1 }
        v0 = lo
        v1 = hi
        data.setUnchecked(a, v0)
        data.setUnchecked(b, v1)
        data.setUnchecked(c, v2)
    }
}

@OverflowWrapping
private func sort4Asc<T>(data: Array<T>, begin: Int64): Unit where T <: Comparable<T> {
    unsafe {
        var v0 = data.getUnchecked(begin)
        var v1 = data.getUnchecked(begin + 1)
        var v2 = data.getUnchecked(begin + 2)
        var v3 = data.getUnchecked(begin + 3)
        // (0, 2) and (1, 3)
        var lt = v2 < v0
        var lo = if (lt) { v2 } else { v0 }
        var hi = if (lt) { v0 } else { v2 }
        v0 = lo
        v2 = hi
        lt = v3 < v1
        lo = if (lt) { v3 } else { v1 }
        hi = if (lt) { v1 } else { v3 }
        v1 = lo
        v3 = hi
        // (0, 1) and (2, 3)
        lt = v1 < v0
        lo = if (lt) { v1 } else { v0 }
        hi = if (lt) { v0 } else { v1 }
        v0 = lo
        v1 = hi
        lt = v3 < v2
        lo = if (lt) { v3 } else { v2 }
        hi = if (lt) { v2 } else { v3 }
        v2 = lo
        v3 = hi
        // (1, 2)
        lt = v2 < v1
        lo = if (lt) { v2 } else { v1 }
        hi = if (lt) { v1 } else { v2 }
        v1 = lo
        v2 = hi
        data.setUnchecked(begin, v0)
        data.setUnchecked(begin + 1, v1)
        data.setUnchecked(begin + 2, v2)
        data.setUnchecked(begin + 3, v3)
    }
}

@OverflowWrapping
private func sort5Asc<T>(data: Array<T>, begin: Int64): Unit where T <: Comparable<T> {
    unsafe {
        var v0 = data.getUnchecked(begin)
        var v1 = data.getUnchecked(begin + 1)
        var v2 = data.getUnchecked(begin + 2)
        var v3 = data.getUnchecked(begin + 3)
        var v4 = data.getUnchecked(begin + 4)
        // (0, 1), (3, 4), (2, 4), (2, 3), (1, 4), (0, 3), (0, 2), (1, 3), (1, 2)
        var lt = v1 < v0; var lo = if (lt) { v1 } else { v0 }; var hi = if (lt) { v0 } else { v1 }; v0 = lo; v1 = hi
        lt = v4 < v3; lo = if (lt) { v4 } else { v3 }; hi = if (lt) { v3 } else { v4 }; v3 = lo; v4 = hi
        lt = v4 < v2; lo = if (lt) { v4 } else { v2 }; hi = if (lt) { v2 } else { v4 }; v2 = lo; v4 = hi
        lt = v3 < v2; lo = if (lt) { v3 } else { v2 }; hi = if (lt) { v2 } else { v3 }; v2 = lo; v3 = hi
        lt = v4 < v1; lo = if (lt) { v4 } else { v1 }; hi = if (lt) { v1 } else { v4 }; v1 = lo; v4 = hi
        lt = v3 < v0; lo = if (lt) { v3 } else { v0 }; hi = if (lt) { v0 } else { v3 }; v0 = lo; v3 = hi
        lt = v2 < v0; lo = if (lt) { v2 } else { v0 }; hi = if (lt) { v0 } else { v2 }; v0 = lo; v2 = hi
        lt = v3 < v1; lo = if (lt) { v3 } else { v1 }; hi = if (lt) { v1 } else { v3 }; v1 = lo; v3 = hi
        lt = v2 < v1; lo = if (lt) { v2 } else { v1 }; hi = if (lt) { v1 } else { v2 }; v1 = lo; v2 = hi
        data.setUnchecked(begin, v0)
        data.setUnchecked(begin + 1, v1)
        data.setUnchecked(begin + 2, v2)
        data.setUnchecked(begin + 3, v3)
        data.setUnchecked(begin + 4, v4)
    }
}

@OverflowWrapping
private func sort2Desc<T>(data: Array<T>, a: Int64, b: Int64): Unit where T <: Comparable<T> {
    unsafe {
        let va = data.getUnchecked(a)
        let vb = data.getUnchecked(b)
        let gt = vb > va
        data.setUnchecked(a, if (gt) { vb } else { va })
        data.setUnchecked(b, if (gt) { va } else { vb })
    }
}

@OverflowWrapping
private func sort3Desc<T>(data: Array<T>, a: Int64, b: Int64, c: Int64): Unit where T <: Comparable<T> {
    unsafe {
        var v0 = data.getUnchecked(a)
        var v1 = data.getUnchecked(b)
        var v2 = data.getUnchecked(c)
        var gt = v1 > v0
        var hi = if (gt) { v1 } else { v0 }
        var lo = if (gt) { v0 } else { v1 }
        v0 = hi
        v1 = lo
        gt = v2 > v1
        hi = if (gt) { v2 } else { v1 }
        lo = if (gt) { v1 } else { v2 }
        v1 = hi
        v2 = lo
        gt = v1 > v0
        hi = if (gt) { v1 } else { v0 }
        lo = if (gt) { v0 } else { v1 }
        v0 = hi
        v1 = lo
        data.setUnchecked(a, v0)
        data.setUnchecked(b, v1)
        data.setUnchecked(c, v2)
    }
}

@OverflowWrapping
private func sort4Desc<T>(data: Array<T>, begin: Int64): Unit where T <: Comparable<T> {
    unsafe {
        var v0 = data.getUnchecked(begin)
        var v1 = data.getUnchecked(begin + 1)
        var v2 = data.getUnchecked(begin + 2)
        var v3 = data.getUnchecked(begin + 3)
        var gt = v2 > v0; var hi = if (gt) { v2 } else { v0 }; var lo = if (gt) { v0 } else { v2 }; v0 = hi; v2 = lo
        gt = v3 > v1; hi = if (gt) { v3 } else { v1 }; lo = if (gt) { v1 } else { v3 }; v1 = hi; v3 = lo
        gt = v1 > v0; hi = if (gt) { v1 } else { v0 }; lo = if (gt) { v0 } else { v1 }; v0 = hi; v1 = lo
        gt = v3 > v2; hi = if (gt) { v3 } else { v2 }; lo = if (gt) { v2 } else { v3 }; v2 = hi; v3 = lo
        gt = v2 > v1; hi = if (gt) { v2 } else { v1 }; lo = if (gt) { v1 } else { v2 }; v1 = hi; v2 = lo
        data.setUnchecked(begin, v0)
        data.setUnchecked(begin + 1, v1)
        data.setUnchecked(begin + 2, v2)
        data.setUnchecked(begin + 3, v3)
    }
}

@OverflowWrapping
private func sort5Desc<T>(data: Array<T>, begin: Int64): Unit where T <: Comparable<T> {
    unsafe {
        var v0 = data.getUnchecked(begin)
        var v1 = data.getUnchecked(begin + 1)
        var v2 = data.getUnchecked(begin + 2)
        var v3 = data.getUnchecked(begin + 3)
        var v4 = data.getUnchecked(begin + 4)
        var gt = v1 > v0; var hi = if (gt) { v1 } else { v0 }; var lo = if (gt) { v0 } else { v1 }; v0 = hi; v1 = lo
        gt = v4 > v3; hi = if (gt) { v4 } else { v3 }; lo = if (gt) { v3 } else { v4 }; v3 = hi; v4 = lo
        gt = v4 > v2; hi = if (gt) { v4 } else { v2 }; lo = if (gt) { v2 } else { v4 }; v2 = hi; v4 = lo
        gt = v3 > v2; hi = if (gt) { v3 } else { v2 }; lo = if (gt) { v2 } else { v3 }; v2 = hi; v3 = lo
        gt = v4 > v1; hi = if (gt) { v4 } else { v1 }; lo = if (gt) { v1 } else { v4 }; v1 = hi; v4 = lo
        gt = v3 > v0; hi = if (gt) { v3 } else { v0 }; lo = if (gt) { v0 } else { v3 }; v0 = hi; v3 = lo
        gt = v2 > v0; hi = if (gt) { v2 } else { v0 }; lo = if (gt) { v0 } else { v2 }; v0 = hi; v2 = lo
        gt = v3 > v1; hi = if (gt) { v3 } else { v1 }; lo = if (gt) { v1 } else { v3 }; v1 = hi; v3 = lo
        gt = v2 > v1; hi = if (gt) { v2 } else { v1 }; lo = if (gt) { v1 } else { v2 }; v1 = hi; v2 = lo
        data.setUnchecked(begin, v0)
        data.setUnchecked(begin + 1, v1)
        data.setUnchecked(begin + 2, v2)
        data.setUnchecked(begin + 3, v3)
        data.setUnchecked(begin + 4, v4)
    }
}

@OverflowWrapping
private func swapUnchecked<T>(data: Array<T>, a: Int64, b: Int64): Unit {
    unsafe {
        let tmp = data.getUnchecked(a)
        data.setUnchecked(a, data.getUnchecked(b))
        data.setUnchecked(b, tmp)
    }
}

@OverflowWrapping
private func heapifyDesc<T>(data: Array<T>, begin: Int64, end: Int64, root: Int64): Unit where T <: Comparable<T> {
    var fi = root
    var si = (fi << 1) + 1
    while (begin + si <= end) {
        let s = if (begin + si + 1 <= end) {
            let s1 = unsafe { data.getUnchecked(begin + si) }
            let s2 = unsafe { data.getUnchecked(begin + si + 1) }
            if (s1 > s2) {
                si++
                s2
            } else {
                s1
            }
        } else {
            unsafe { data.getUnchecked(begin + si) }
        }
        let f = unsafe { data.getUnchecked(begin + fi) }
        if (f > s) {
            unsafe {
                data.setUnchecked(begin + fi, s)
                data.setUnchecked(begin + si, f)
            }
        } else {
            return
        }
        fi = si
        si = (fi << 1) + 1
    }
}

@OverflowWrapping
private func heapSortDesc<T>(data: Array<T>, begin: Int64, end: Int64): Unit where T <: Comparable<T> {
    let len = end - begin + 1
    var i = (len >> 1) - 1
    while (i >= 0) {
        heapifyDesc(data, begin, end, i)
        i--
    }
    i = end
    while (i > begin) {
        swapUnchecked(data, begin, i)
        heapifyDesc(data, begin, i - 1, 0)
        i--
    }
}

// ============================================================================
// Branchless pdqsort / BlockQuicksort (Ascending & Descending)
// ============================================================================

@OverflowWrapping
private func partitionLeftAsc<T>(data: Array<T>, begin: Int64, end: Int64): Int64 where T <: Comparable<T> {
    let pivot = unsafe { data.getUnchecked(begin) }
    var first = begin + 1
    var last = end + 1
    while (true) {
        while (first < last && !(pivot < unsafe { data.getUnchecked(first) })) {
            first++
        }
        while (first < last && pivot < unsafe { data.getUnchecked(last - 1) }) {
            last--
        }
        if (first >= last) {
            break
        }
        swapUnchecked(data, first, last - 1)
        first++
        last--
    }
    let pivotPos = first - 1
    unsafe {
        data.setUnchecked(begin, data.getUnchecked(pivotPos))
        data.setUnchecked(pivotPos, pivot)
    }
    return pivotPos
}

@OverflowWrapping
private func cyclicSwapBlock<T>(data: Array<T>, first: Int64, last: Int64, bufLInit: UInt64, bufRInit: UInt64,
    num: Int64): Unit {
    var bufL = bufLInit
    var bufR = bufRInit
    let firstL = first + Int64(bufL & 0xFu64)
    let firstR = last - 1 - Int64(bufR & 0xFu64)
    let tmp = unsafe { data.getUnchecked(firstL) }
    unsafe { data.setUnchecked(firstL, data.getUnchecked(firstR)) }
    bufL >>= 4
    bufR >>= 4
    var prevR = firstR
    var k: Int64 = 1
    while (k < num) {
        let lIdx = first + Int64(bufL & 0xFu64)
        let rIdx = last - 1 - Int64(bufR & 0xFu64)
        unsafe {
            data.setUnchecked(prevR, data.getUnchecked(lIdx))
            data.setUnchecked(lIdx, data.getUnchecked(rIdx))
        }
        prevR = rIdx
        bufL >>= 4
        bufR >>= 4
        k++
    }
    unsafe { data.setUnchecked(prevR, tmp) }
}

@OverflowWrapping
private func partitionRightBranchlessAsc<T>(data: Array<T>, begin: Int64, end: Int64): (Int64, Bool) where T <: Comparable<T> {
    let pivot = unsafe { data.getUnchecked(begin) }
    var first = begin + 1
    var last = end + 1

    while (first < last && unsafe { data.getUnchecked(first) } < pivot) {
        first++
    }
    while (first < last && !(unsafe { data.getUnchecked(last - 1) } < pivot)) {
        last--
    }
    let alreadyPartitioned = first >= last
    if (!alreadyPartitioned) {
        swapUnchecked(data, first, last - 1)
        first++
        last--

        if (last - first >= PDQ_BLOCK_THRESHOLD) {
            var bufL: UInt64 = 0u64
            var bufR: UInt64 = 0u64
            var numL: Int64 = 0
            var numR: Int64 = 0

            while (last - first >= 32) {
                if (numL == 0) {
                    bufL = 0u64
                    var shiftL: UInt64 = 0u64
                    var i: Int64 = 0
                    while (i < 16) {
                        let g0 = if (unsafe { data.getUnchecked(first + i) } < pivot) { 0u64 } else { 1u64 }
                        bufL |= (UInt64(i) & (0u64 - g0)) << shiftL
                        shiftL += g0 << 2
                        let g1 = if (unsafe { data.getUnchecked(first + i + 1) } < pivot) { 0u64 } else { 1u64 }
                        bufL |= (UInt64(i + 1) & (0u64 - g1)) << shiftL
                        shiftL += g1 << 2
                        let g2 = if (unsafe { data.getUnchecked(first + i + 2) } < pivot) { 0u64 } else { 1u64 }
                        bufL |= (UInt64(i + 2) & (0u64 - g2)) << shiftL
                        shiftL += g2 << 2
                        let g3 = if (unsafe { data.getUnchecked(first + i + 3) } < pivot) { 0u64 } else { 1u64 }
                        bufL |= (UInt64(i + 3) & (0u64 - g3)) << shiftL
                        shiftL += g3 << 2
                        i += 4
                    }
                    numL = Int64(shiftL >> 2)
                }
                if (numR == 0) {
                    bufR = 0u64
                    var shiftR: UInt64 = 0u64
                    var i: Int64 = 0
                    while (i < 16) {
                        let g0 = if (unsafe { data.getUnchecked(last - 1 - i) } < pivot) { 1u64 } else { 0u64 }
                        bufR |= (UInt64(i) & (0u64 - g0)) << shiftR
                        shiftR += g0 << 2
                        let g1 = if (unsafe { data.getUnchecked(last - 2 - i) } < pivot) { 1u64 } else { 0u64 }
                        bufR |= (UInt64(i + 1) & (0u64 - g1)) << shiftR
                        shiftR += g1 << 2
                        let g2 = if (unsafe { data.getUnchecked(last - 3 - i) } < pivot) { 1u64 } else { 0u64 }
                        bufR |= (UInt64(i + 2) & (0u64 - g2)) << shiftR
                        shiftR += g2 << 2
                        let g3 = if (unsafe { data.getUnchecked(last - 4 - i) } < pivot) { 1u64 } else { 0u64 }
                        bufR |= (UInt64(i + 3) & (0u64 - g3)) << shiftR
                        shiftR += g3 << 2
                        i += 4
                    }
                    numR = Int64(shiftR >> 2)
                }
                let num = if (numL < numR) { numL } else { numR }
                if (num > 0) {
                    cyclicSwapBlock(data, first, last, bufL, bufR, num)
                }
                numL -= num
                numR -= num
                if (numL == 0) {
                    first += 16
                } else {
                    bufL >>= UInt64(num << 2)
                }
                if (numR == 0) {
                    last -= 16
                } else {
                    bufR >>= UInt64(num << 2)
                }
            }

            // Branchless tail pass for remaining span (< 32 elements)
            if (numL > 0) {
                let rBlock = last - (first + 16)
                if (rBlock > 0) {
                    bufR = 0u64
                    var shiftR: UInt64 = 0u64
                    var i: Int64 = 0
                    while (i < rBlock) {
                        let g = if (unsafe { data.getUnchecked(last - 1 - i) } < pivot) { 1u64 } else { 0u64 }
                        bufR |= (UInt64(i) & (0u64 - g)) << shiftR
                        shiftR += g << 2
                        i++
                    }
                    numR = Int64(shiftR >> 2)
                    let num = if (numL < numR) { numL } else { numR }
                    if (num > 0) {
                        cyclicSwapBlock(data, first, last, bufL, bufR, num)
                    }
                    if (numL == num) {
                        first += 16
                    }
                    if (numR == num) {
                        last -= rBlock
                    }
                }
            } else if (numR > 0) {
                let lBlock = (last - 16) - first
                if (lBlock > 0) {
                    bufL = 0u64
                    var shiftL: UInt64 = 0u64
                    var i: Int64 = 0
                    while (i < lBlock) {
                        let g = if (unsafe { data.getUnchecked(first + i) } < pivot) { 0u64 } else { 1u64 }
                        bufL |= (UInt64(i) & (0u64 - g)) << shiftL
                        shiftL += g << 2
                        i++
                    }
                    numL = Int64(shiftL >> 2)
                    let num = if (numL < numR) { numL } else { numR }
                    if (num > 0) {
                        cyclicSwapBlock(data, first, last, bufL, bufR, num)
                    }
                    if (numL == num) {
                        first += lBlock
                    }
                    if (numR == num) {
                        last -= 16
                    }
                }
            } else {
                let rem = last - first
                if (rem >= 8) {
                    let lBlock = rem >> 1
                    let rBlock = rem - lBlock
                    bufL = 0u64
                    var shiftL: UInt64 = 0u64
                    var i: Int64 = 0
                    while (i < lBlock) {
                        let g = if (unsafe { data.getUnchecked(first + i) } < pivot) { 0u64 } else { 1u64 }
                        bufL |= (UInt64(i) & (0u64 - g)) << shiftL
                        shiftL += g << 2
                        i++
                    }
                    numL = Int64(shiftL >> 2)
                    bufR = 0u64
                    var shiftR: UInt64 = 0u64
                    i = 0
                    while (i < rBlock) {
                        let g = if (unsafe { data.getUnchecked(last - 1 - i) } < pivot) { 1u64 } else { 0u64 }
                        bufR |= (UInt64(i) & (0u64 - g)) << shiftR
                        shiftR += g << 2
                        i++
                    }
                    numR = Int64(shiftR >> 2)
                    let num = if (numL < numR) { numL } else { numR }
                    if (num > 0) {
                        cyclicSwapBlock(data, first, last, bufL, bufR, num)
                    }
                    if (numL == num) {
                        first += lBlock
                    }
                    if (numR == num) {
                        last -= rBlock
                    }
                }
            }
        }

        while (true) {
            while (first < last && unsafe { data.getUnchecked(first) } < pivot) {
                first++
            }
            while (first < last && !(unsafe { data.getUnchecked(last - 1) } < pivot)) {
                last--
            }
            if (first >= last) {
                break
            }
            swapUnchecked(data, first, last - 1)
            first++
            last--
        }
    }

    let pivotPos = first - 1
    unsafe {
        data.setUnchecked(begin, data.getUnchecked(pivotPos))
        data.setUnchecked(pivotPos, pivot)
    }
    return (pivotPos, alreadyPartitioned)
}

@OverflowWrapping
private func pdqSortLoopAsc<T>(data: Array<T>, beginInit: Int64, endInit: Int64, badAllowedInit: Int64,
    leftmostInit: Bool): Unit where T <: Comparable<T> {
    var begin = beginInit
    var end = endInit
    var badAllowed = badAllowedInit
    var leftmost = leftmostInit

    while (true) {
        let size = end - begin + 1
        let insLimit = if (leftmost) { PDQ_INSERTION_THRESHOLD } else { PDQ_UNGUARDED_INSERTION_THRESHOLD }
        if (size <= insLimit) {
            if (size == 2) {
                sort2Asc(data, begin, end)
            } else if (size == 3) {
                sort3Asc(data, begin, begin + 1, end)
            } else if (size == 4) {
                sort4Asc(data, begin)
            } else if (size == 5) {
                sort5Asc(data, begin)
            } else if (size > 5) {
                if (leftmost) {
                    insertionSortAsc(data, begin, end)
                } else {
                    insertionSortUnguardedAsc(data, begin, end)
                }
            }
            return
        }

        let s2 = size >> 1
        if (size >= PDQ_NINTHER_THRESHOLD) {
            sort3Asc(data, begin, begin + s2, end)
            sort3Asc(data, begin + 1, begin + (s2 - 1), end - 1)
            sort3Asc(data, begin + 2, begin + (s2 + 1), end - 2)
            sort3Asc(data, begin + (s2 - 1), begin + s2, begin + (s2 + 1))
            swapUnchecked(data, begin, begin + s2)
        } else {
            sort3Asc(data, begin + s2, begin, end)
        }

        if (!leftmost && !(unsafe { data.getUnchecked(begin - 1) } < unsafe { data.getUnchecked(begin) })) {
            begin = partitionLeftAsc(data, begin, end) + 1
            if (begin >= end) {
                return
            }
            continue
        }

        let (pivotPos, alreadyPartitioned) = partitionRightBranchlessAsc(data, begin, end)
        let lSize = pivotPos - begin
        let rSize = end - pivotPos
        let highlyUnbalanced = lSize < (size >> 3) || rSize < (size >> 3)

        if (highlyUnbalanced) {
            badAllowed--
            if (badAllowed == 0) {
                data.heapSort(begin, end)
                return
            }
            if (lSize >= PDQ_INSERTION_THRESHOLD) {
                swapUnchecked(data, begin, begin + (lSize >> 2))
                swapUnchecked(data, pivotPos - 1, pivotPos - (lSize >> 2))
                if (lSize > PDQ_NINTHER_THRESHOLD) {
                    swapUnchecked(data, begin + 1, begin + (lSize >> 2) + 1)
                    swapUnchecked(data, begin + 2, begin + (lSize >> 2) + 2)
                    swapUnchecked(data, pivotPos - 2, pivotPos - (lSize >> 2) - 1)
                    swapUnchecked(data, pivotPos - 3, pivotPos - (lSize >> 2) - 2)
                }
            }
            if (rSize >= PDQ_INSERTION_THRESHOLD) {
                swapUnchecked(data, pivotPos + 1, pivotPos + 1 + (rSize >> 2))
                swapUnchecked(data, end, end - (rSize >> 2))
                if (rSize > PDQ_NINTHER_THRESHOLD) {
                    swapUnchecked(data, pivotPos + 2, pivotPos + 2 + (rSize >> 2))
                    swapUnchecked(data, pivotPos + 3, pivotPos + 3 + (rSize >> 2))
                    swapUnchecked(data, end - 1, end - (rSize >> 2) - 1)
                    swapUnchecked(data, end - 2, end - (rSize >> 2) - 2)
                }
            }
        } else if (alreadyPartitioned &&
            (lSize <= 1 || partialInsertionSortAsc(data, begin, pivotPos - 1)) &&
            (rSize <= 1 || partialInsertionSortAsc(data, pivotPos + 1, end))) {
            return
        }

        if (lSize < rSize) {
            if (lSize > 1) {
                pdqSortLoopAsc(data, begin, pivotPos - 1, badAllowed, leftmost)
            }
            begin = pivotPos + 1
            leftmost = false
        } else {
            if (rSize > 1) {
                pdqSortLoopAsc(data, pivotPos + 1, end, badAllowed, false)
            }
            end = pivotPos - 1
        }
        if (begin >= end) {
            return
        }
    }
}

@OverflowWrapping
private func partitionLeftDesc<T>(data: Array<T>, begin: Int64, end: Int64): Int64 where T <: Comparable<T> {
    let pivot = unsafe { data.getUnchecked(begin) }
    var first = begin + 1
    var last = end + 1
    while (true) {
        while (first < last && !(pivot > unsafe { data.getUnchecked(first) })) {
            first++
        }
        while (first < last && pivot > unsafe { data.getUnchecked(last - 1) }) {
            last--
        }
        if (first >= last) {
            break
        }
        swapUnchecked(data, first, last - 1)
        first++
        last--
    }
    let pivotPos = first - 1
    unsafe {
        data.setUnchecked(begin, data.getUnchecked(pivotPos))
        data.setUnchecked(pivotPos, pivot)
    }
    return pivotPos
}

@OverflowWrapping
private func partitionRightBranchlessDesc<T>(data: Array<T>, begin: Int64, end: Int64): (Int64, Bool) where T <: Comparable<T> {
    let pivot = unsafe { data.getUnchecked(begin) }
    var first = begin + 1
    var last = end + 1

    while (first < last && unsafe { data.getUnchecked(first) } > pivot) {
        first++
    }
    while (first < last && !(unsafe { data.getUnchecked(last - 1) } > pivot)) {
        last--
    }
    let alreadyPartitioned = first >= last
    if (!alreadyPartitioned) {
        swapUnchecked(data, first, last - 1)
        first++
        last--

        if (last - first >= PDQ_BLOCK_THRESHOLD) {
            var bufL: UInt64 = 0u64
            var bufR: UInt64 = 0u64
            var numL: Int64 = 0
            var numR: Int64 = 0

            while (last - first >= 32) {
                if (numL == 0) {
                    bufL = 0u64
                    var shiftL: UInt64 = 0u64
                    var i: Int64 = 0
                    while (i < 16) {
                        let g0 = if (unsafe { data.getUnchecked(first + i) } > pivot) { 0u64 } else { 1u64 }
                        bufL |= (UInt64(i) & (0u64 - g0)) << shiftL
                        shiftL += g0 << 2
                        let g1 = if (unsafe { data.getUnchecked(first + i + 1) } > pivot) { 0u64 } else { 1u64 }
                        bufL |= (UInt64(i + 1) & (0u64 - g1)) << shiftL
                        shiftL += g1 << 2
                        let g2 = if (unsafe { data.getUnchecked(first + i + 2) } > pivot) { 0u64 } else { 1u64 }
                        bufL |= (UInt64(i + 2) & (0u64 - g2)) << shiftL
                        shiftL += g2 << 2
                        let g3 = if (unsafe { data.getUnchecked(first + i + 3) } > pivot) { 0u64 } else { 1u64 }
                        bufL |= (UInt64(i + 3) & (0u64 - g3)) << shiftL
                        shiftL += g3 << 2
                        i += 4
                    }
                    numL = Int64(shiftL >> 2)
                }
                if (numR == 0) {
                    bufR = 0u64
                    var shiftR: UInt64 = 0u64
                    var i: Int64 = 0
                    while (i < 16) {
                        let g0 = if (unsafe { data.getUnchecked(last - 1 - i) } > pivot) { 1u64 } else { 0u64 }
                        bufR |= (UInt64(i) & (0u64 - g0)) << shiftR
                        shiftR += g0 << 2
                        let g1 = if (unsafe { data.getUnchecked(last - 2 - i) } > pivot) { 1u64 } else { 0u64 }
                        bufR |= (UInt64(i + 1) & (0u64 - g1)) << shiftR
                        shiftR += g1 << 2
                        let g2 = if (unsafe { data.getUnchecked(last - 3 - i) } > pivot) { 1u64 } else { 0u64 }
                        bufR |= (UInt64(i + 2) & (0u64 - g2)) << shiftR
                        shiftR += g2 << 2
                        let g3 = if (unsafe { data.getUnchecked(last - 4 - i) } > pivot) { 1u64 } else { 0u64 }
                        bufR |= (UInt64(i + 3) & (0u64 - g3)) << shiftR
                        shiftR += g3 << 2
                        i += 4
                    }
                    numR = Int64(shiftR >> 2)
                }
                let num = if (numL < numR) { numL } else { numR }
                if (num > 0) {
                    cyclicSwapBlock(data, first, last, bufL, bufR, num)
                }
                numL -= num
                numR -= num
                if (numL == 0) {
                    first += 16
                } else {
                    bufL >>= UInt64(num << 2)
                }
                if (numR == 0) {
                    last -= 16
                } else {
                    bufR >>= UInt64(num << 2)
                }
            }

            // Branchless tail pass for remaining span (< 32 elements)
            if (numL > 0) {
                let rBlock = last - (first + 16)
                if (rBlock > 0) {
                    bufR = 0u64
                    var shiftR: UInt64 = 0u64
                    var i: Int64 = 0
                    while (i < rBlock) {
                        let g = if (unsafe { data.getUnchecked(last - 1 - i) } > pivot) { 1u64 } else { 0u64 }
                        bufR |= (UInt64(i) & (0u64 - g)) << shiftR
                        shiftR += g << 2
                        i++
                    }
                    numR = Int64(shiftR >> 2)
                    let num = if (numL < numR) { numL } else { numR }
                    if (num > 0) {
                        cyclicSwapBlock(data, first, last, bufL, bufR, num)
                    }
                    if (numL == num) {
                        first += 16
                    }
                    if (numR == num) {
                        last -= rBlock
                    }
                }
            } else if (numR > 0) {
                let lBlock = (last - 16) - first
                if (lBlock > 0) {
                    bufL = 0u64
                    var shiftL: UInt64 = 0u64
                    var i: Int64 = 0
                    while (i < lBlock) {
                        let g = if (unsafe { data.getUnchecked(first + i) } > pivot) { 0u64 } else { 1u64 }
                        bufL |= (UInt64(i) & (0u64 - g)) << shiftL
                        shiftL += g << 2
                        i++
                    }
                    numL = Int64(shiftL >> 2)
                    let num = if (numL < numR) { numL } else { numR }
                    if (num > 0) {
                        cyclicSwapBlock(data, first, last, bufL, bufR, num)
                    }
                    if (numL == num) {
                        first += lBlock
                    }
                    if (numR == num) {
                        last -= 16
                    }
                }
            } else {
                let rem = last - first
                if (rem >= 8) {
                    let lBlock = rem >> 1
                    let rBlock = rem - lBlock
                    bufL = 0u64
                    var shiftL: UInt64 = 0u64
                    var i: Int64 = 0
                    while (i < lBlock) {
                        let g = if (unsafe { data.getUnchecked(first + i) } > pivot) { 0u64 } else { 1u64 }
                        bufL |= (UInt64(i) & (0u64 - g)) << shiftL
                        shiftL += g << 2
                        i++
                    }
                    numL = Int64(shiftL >> 2)
                    bufR = 0u64
                    var shiftR: UInt64 = 0u64
                    i = 0
                    while (i < rBlock) {
                        let g = if (unsafe { data.getUnchecked(last - 1 - i) } > pivot) { 1u64 } else { 0u64 }
                        bufR |= (UInt64(i) & (0u64 - g)) << shiftR
                        shiftR += g << 2
                        i++
                    }
                    numR = Int64(shiftR >> 2)
                    let num = if (numL < numR) { numL } else { numR }
                    if (num > 0) {
                        cyclicSwapBlock(data, first, last, bufL, bufR, num)
                    }
                    if (numL == num) {
                        first += lBlock
                    }
                    if (numR == num) {
                        last -= rBlock
                    }
                }
            }
        }

        while (true) {
            while (first < last && unsafe { data.getUnchecked(first) } > pivot) {
                first++
            }
            while (first < last && !(unsafe { data.getUnchecked(last - 1) } > pivot)) {
                last--
            }
            if (first >= last) {
                break
            }
            swapUnchecked(data, first, last - 1)
            first++
            last--
        }
    }

    let pivotPos = first - 1
    unsafe {
        data.setUnchecked(begin, data.getUnchecked(pivotPos))
        data.setUnchecked(pivotPos, pivot)
    }
    return (pivotPos, alreadyPartitioned)
}

@OverflowWrapping
private func pdqSortLoopDesc<T>(data: Array<T>, beginInit: Int64, endInit: Int64, badAllowedInit: Int64,
    leftmostInit: Bool): Unit where T <: Comparable<T> {
    var begin = beginInit
    var end = endInit
    var badAllowed = badAllowedInit
    var leftmost = leftmostInit

    while (true) {
        let size = end - begin + 1
        let insLimit = if (leftmost) { PDQ_INSERTION_THRESHOLD } else { PDQ_UNGUARDED_INSERTION_THRESHOLD }
        if (size <= insLimit) {
            if (size == 2) {
                sort2Desc(data, begin, end)
            } else if (size == 3) {
                sort3Desc(data, begin, begin + 1, end)
            } else if (size == 4) {
                sort4Desc(data, begin)
            } else if (size == 5) {
                sort5Desc(data, begin)
            } else if (size > 5) {
                if (leftmost) {
                    insertionSortDesc(data, begin, end)
                } else {
                    insertionSortUnguardedDesc(data, begin, end)
                }
            }
            return
        }

        let s2 = size >> 1
        if (size >= PDQ_NINTHER_THRESHOLD) {
            sort3Desc(data, begin, begin + s2, end)
            sort3Desc(data, begin + 1, begin + (s2 - 1), end - 1)
            sort3Desc(data, begin + 2, begin + (s2 + 1), end - 2)
            sort3Desc(data, begin + (s2 - 1), begin + s2, begin + (s2 + 1))
            swapUnchecked(data, begin, begin + s2)
        } else {
            sort3Desc(data, begin + s2, begin, end)
        }

        if (!leftmost && !(unsafe { data.getUnchecked(begin - 1) } > unsafe { data.getUnchecked(begin) })) {
            begin = partitionLeftDesc(data, begin, end) + 1
            if (begin >= end) {
                return
            }
            continue
        }

        let (pivotPos, alreadyPartitioned) = partitionRightBranchlessDesc(data, begin, end)
        let lSize = pivotPos - begin
        let rSize = end - pivotPos
        let highlyUnbalanced = lSize < (size >> 3) || rSize < (size >> 3)

        if (highlyUnbalanced) {
            badAllowed--
            if (badAllowed == 0) {
                heapSortDesc(data, begin, end)
                return
            }
            if (lSize >= PDQ_INSERTION_THRESHOLD) {
                swapUnchecked(data, begin, begin + (lSize >> 2))
                swapUnchecked(data, pivotPos - 1, pivotPos - (lSize >> 2))
                if (lSize > PDQ_NINTHER_THRESHOLD) {
                    swapUnchecked(data, begin + 1, begin + (lSize >> 2) + 1)
                    swapUnchecked(data, begin + 2, begin + (lSize >> 2) + 2)
                    swapUnchecked(data, pivotPos - 2, pivotPos - (lSize >> 2) - 1)
                    swapUnchecked(data, pivotPos - 3, pivotPos - (lSize >> 2) - 2)
                }
            }
            if (rSize >= PDQ_INSERTION_THRESHOLD) {
                swapUnchecked(data, pivotPos + 1, pivotPos + 1 + (rSize >> 2))
                swapUnchecked(data, end, end - (rSize >> 2))
                if (rSize > PDQ_NINTHER_THRESHOLD) {
                    swapUnchecked(data, pivotPos + 2, pivotPos + 2 + (rSize >> 2))
                    swapUnchecked(data, pivotPos + 3, pivotPos + 3 + (rSize >> 2))
                    swapUnchecked(data, end - 1, end - (rSize >> 2) - 1)
                    swapUnchecked(data, end - 2, end - (rSize >> 2) - 2)
                }
            }
        } else if (alreadyPartitioned &&
            (lSize <= 1 || partialInsertionSortDesc(data, begin, pivotPos - 1)) &&
            (rSize <= 1 || partialInsertionSortDesc(data, pivotPos + 1, end))) {
            return
        }

        if (lSize < rSize) {
            if (lSize > 1) {
                pdqSortLoopDesc(data, begin, pivotPos - 1, badAllowed, leftmost)
            }
            begin = pivotPos + 1
            leftmost = false
        } else {
            if (rSize > 1) {
                pdqSortLoopDesc(data, pivotPos + 1, end, badAllowed, false)
            }
            end = pivotPos - 1
        }
        if (begin >= end) {
            return
        }
    }
}

@OverflowWrapping
private func pdqSortPrimitive<T>(data: Array<T>, descending: Bool): Unit where T <: Comparable<T> {
    if (checkOrderUnstable(data, descending)) {
        return
    }
    let badAllowed = floorLog2(data.size) + 1
    if (descending) {
        pdqSortLoopDesc(data, 0, data.size - 1, badAllowed, true)
    } else {
        pdqSortLoopAsc(data, 0, data.size - 1, badAllowed, true)
    }
}

// ============================================================================
// Native Descending Stable Merge Sort (for small primitive arrays & non-radix types)
// ============================================================================

@OverflowWrapping
private func mergeSortStableDesc<T>(data: Array<T>): Unit where T <: Comparable<T> {
    let n = data.size
    if (n <= 32) {
        insertionSortDesc(data, 0, n - 1)
        return
    }
    let runSize: Int64 = 32
    var i: Int64 = 0
    while (i < n) {
        let end = if (i + runSize - 1 < n) { i + runSize - 1 } else { n - 1 }
        insertionSortDesc(data, i, end)
        i += runSize
    }
    let buf = Array<T>(n, repeat: unsafe { data.getUnchecked(0) })
    var src = data
    var dst = buf
    var width = runSize
    var passes: Int64 = 0
    while (width < n) {
        var left: Int64 = 0
        while (left < n) {
            let mid = if (left + width < n) { left + width } else { n }
            let right = if (left + (width << 1) < n) { left + (width << 1) } else { n }
            if (mid == right) {
                src.copyTo(dst, left, left, mid - left)
            } else if (unsafe { src.getUnchecked(mid - 1) } >= unsafe { src.getUnchecked(mid) }) {
                src.copyTo(dst, left, left, right - left)
            } else {
                var p1 = left
                var p2 = mid
                var out = left
                while (p1 < mid && p2 < right) {
                    let v1 = unsafe { src.getUnchecked(p1) }
                    let v2 = unsafe { src.getUnchecked(p2) }
                    if (v1 >= v2) {
                        unsafe { dst.setUnchecked(out, v1) }
                        p1++
                    } else {
                        unsafe { dst.setUnchecked(out, v2) }
                        p2++
                    }
                    out++
                }
                if (p1 < mid) {
                    src.copyTo(dst, p1, out, mid - p1)
                } else if (p2 < right) {
                    src.copyTo(dst, p2, out, right - p2)
                }
            }
            left = right
        }
        let tmp = src
        src = dst
        dst = tmp
        width <<= 1
        passes++
    }
    if ((passes & 1) == 1) {
        buf.copyTo(data, 0, 0, n)
    }
}

// ============================================================================
// 8-bit LSD Radix Sort (stable & unstable, ascending & descending, size >= 256)
// ============================================================================

// If all keys share their upper bytes, count the low byte and emit the
// original values in bucket order. Reject wider inputs before modifying data.
@OverflowWrapping
private func tryByteRange<T>(data: Array<T>, descending: Bool, bits: (T) -> UInt64): Bool {
    let high = bits(unsafe { data.getUnchecked(0) }) >> 8
    if (bits(unsafe { data.getUnchecked(data.size / 2) }) >> 8 != high ||
        bits(unsafe { data.getUnchecked(data.size - 1) }) >> 8 != high) {
        return false
    }
    let counts = Array<Int64>(256, repeat: 0)
    let values = Array<T>(256, repeat: unsafe { data.getUnchecked(0) })
    for (i in 0..data.size) {
        let v = unsafe { data.getUnchecked(i) }
        let key = bits(v)
        if (key >> 8 != high) {
            return false
        }
        let bucket = Int64(key & 255u64)
        unsafe {
            counts.setUnchecked(bucket, counts.getUnchecked(bucket) + 1)
            values.setUnchecked(bucket, v)
        }
    }
    var pos = 0
    for (i in 0..256) {
        let bucket = if (descending) { 255 - i } else { i }
        let end = pos + counts[bucket]
        let v = values[bucket]
        while (pos < end) {
            unsafe { data.setUnchecked(pos, v) }
            pos++
        }
    }
    return true
}

@OverflowWrapping
private func radixSortInt64(data: Array<Int64>, descending: Bool): Unit {
    let n = data.size
    let xorMask: UInt64 = if (descending) { 0x7FFF_FFFF_FFFF_FFFFu64 } else { 0x8000_0000_0000_0000u64 }
    let counts = Array<Int64>(2048, repeat: 0)

    for (i in 0..n) {
        let k = UInt64(unsafe { data.getUnchecked(i) }) ^ xorMask
        unsafe {
            let b0 = Int64(k & 0xFFu64)
            counts.setUnchecked(b0, counts.getUnchecked(b0) + 1)
            let b1 = 256 + Int64((k >> 8) & 0xFFu64)
            counts.setUnchecked(b1, counts.getUnchecked(b1) + 1)
            let b2 = 512 + Int64((k >> 16) & 0xFFu64)
            counts.setUnchecked(b2, counts.getUnchecked(b2) + 1)
            let b3 = 768 + Int64((k >> 24) & 0xFFu64)
            counts.setUnchecked(b3, counts.getUnchecked(b3) + 1)
            let b4 = 1024 + Int64((k >> 32) & 0xFFu64)
            counts.setUnchecked(b4, counts.getUnchecked(b4) + 1)
            let b5 = 1280 + Int64((k >> 40) & 0xFFu64)
            counts.setUnchecked(b5, counts.getUnchecked(b5) + 1)
            let b6 = 1536 + Int64((k >> 48) & 0xFFu64)
            counts.setUnchecked(b6, counts.getUnchecked(b6) + 1)
            let b7 = 1792 + Int64((k >> 56) & 0xFFu64)
            counts.setUnchecked(b7, counts.getUnchecked(b7) + 1)
        }
    }

    let firstKey = UInt64(unsafe { data.getUnchecked(0) }) ^ xorMask
    var tmpOpt: Option<Array<Int64>> = None
    var src = data
    var dst = data
    var passesDone: Int64 = 0

    for (p in 0..8) {
        let shift = p << 3
        let base = p << 8
        let firstByte = Int64((firstKey >> shift) & 0xFFu64)
        if (unsafe { counts.getUnchecked(base + firstByte) } == n) {
            continue
        }
        if (passesDone == 0) {
            let tmp = Array<Int64>(n, repeat: 0)
            tmpOpt = Some(tmp)
            dst = tmp
        }
        var sum: Int64 = 0
        for (b in 0..256) {
            let c = unsafe { counts.getUnchecked(base + b) }
            unsafe { counts.setUnchecked(base + b, sum) }
            sum += c
        }
        for (i in 0..n) {
            let v = unsafe { src.getUnchecked(i) }
            let bucket = base + Int64(((UInt64(v) ^ xorMask) >> shift) & 0xFFu64)
            let pos = unsafe { counts.getUnchecked(bucket) }
            unsafe {
                counts.setUnchecked(bucket, pos + 1)
                dst.setUnchecked(pos, v)
            }
        }
        let swapTmp = src
        src = dst
        dst = swapTmp
        passesDone++
    }

    if ((passesDone & 1) == 1) {
        if (let Some(tmp) <- tmpOpt) {
            tmp.copyTo(data, 0, 0, n)
        }
    }
}

@OverflowWrapping
private func radixSortUInt64(data: Array<UInt64>, descending: Bool): Unit {
    let n = data.size
    let xorMask: UInt64 = if (descending) { 0xFFFF_FFFF_FFFF_FFFFu64 } else { 0u64 }
    let counts = Array<Int64>(2048, repeat: 0)

    for (i in 0..n) {
        let k = unsafe { data.getUnchecked(i) } ^ xorMask
        unsafe {
            let b0 = Int64(k & 0xFFu64)
            counts.setUnchecked(b0, counts.getUnchecked(b0) + 1)
            let b1 = 256 + Int64((k >> 8) & 0xFFu64)
            counts.setUnchecked(b1, counts.getUnchecked(b1) + 1)
            let b2 = 512 + Int64((k >> 16) & 0xFFu64)
            counts.setUnchecked(b2, counts.getUnchecked(b2) + 1)
            let b3 = 768 + Int64((k >> 24) & 0xFFu64)
            counts.setUnchecked(b3, counts.getUnchecked(b3) + 1)
            let b4 = 1024 + Int64((k >> 32) & 0xFFu64)
            counts.setUnchecked(b4, counts.getUnchecked(b4) + 1)
            let b5 = 1280 + Int64((k >> 40) & 0xFFu64)
            counts.setUnchecked(b5, counts.getUnchecked(b5) + 1)
            let b6 = 1536 + Int64((k >> 48) & 0xFFu64)
            counts.setUnchecked(b6, counts.getUnchecked(b6) + 1)
            let b7 = 1792 + Int64((k >> 56) & 0xFFu64)
            counts.setUnchecked(b7, counts.getUnchecked(b7) + 1)
        }
    }

    let firstKey = unsafe { data.getUnchecked(0) } ^ xorMask
    var tmpOpt: Option<Array<UInt64>> = None
    var src = data
    var dst = data
    var passesDone: Int64 = 0

    for (p in 0..8) {
        let shift = p << 3
        let base = p << 8
        let firstByte = Int64((firstKey >> shift) & 0xFFu64)
        if (unsafe { counts.getUnchecked(base + firstByte) } == n) {
            continue
        }
        if (passesDone == 0) {
            let tmp = Array<UInt64>(n, repeat: 0u64)
            tmpOpt = Some(tmp)
            dst = tmp
        }
        var sum: Int64 = 0
        for (b in 0..256) {
            let c = unsafe { counts.getUnchecked(base + b) }
            unsafe { counts.setUnchecked(base + b, sum) }
            sum += c
        }
        for (i in 0..n) {
            let v = unsafe { src.getUnchecked(i) }
            let bucket = base + Int64(((v ^ xorMask) >> shift) & 0xFFu64)
            let pos = unsafe { counts.getUnchecked(bucket) }
            unsafe {
                counts.setUnchecked(bucket, pos + 1)
                dst.setUnchecked(pos, v)
            }
        }
        let swapTmp = src
        src = dst
        dst = swapTmp
        passesDone++
    }

    if ((passesDone & 1) == 1) {
        if (let Some(tmp) <- tmpOpt) {
            tmp.copyTo(data, 0, 0, n)
        }
    }
}

@OverflowWrapping
private func radixSortInt32(data: Array<Int32>, descending: Bool, stable: Bool): Unit {
    if (stable) {
        if (checkOrderStable(data, descending)) {
            return
        }
    } else {
        if (checkOrderUnstable(data, descending)) {
            return
        }
    }
    let n = data.size
    let xorMask: UInt32 = if (descending) { 0x7FFF_FFFFu32 } else { 0x8000_0000u32 }
    let counts = Array<Int64>(1024, repeat: 0)

    for (i in 0..n) {
        let k = UInt32(unsafe { data.getUnchecked(i) }) ^ xorMask
        unsafe {
            let b0 = Int64(k & 0xFFu32)
            counts.setUnchecked(b0, counts.getUnchecked(b0) + 1)
            let b1 = 256 + Int64((k >> 8) & 0xFFu32)
            counts.setUnchecked(b1, counts.getUnchecked(b1) + 1)
            let b2 = 512 + Int64((k >> 16) & 0xFFu32)
            counts.setUnchecked(b2, counts.getUnchecked(b2) + 1)
            let b3 = 768 + Int64((k >> 24) & 0xFFu32)
            counts.setUnchecked(b3, counts.getUnchecked(b3) + 1)
        }
    }

    let firstKey = UInt32(unsafe { data.getUnchecked(0) }) ^ xorMask
    var tmpOpt: Option<Array<Int32>> = None
    var src = data
    var dst = data
    var passesDone: Int64 = 0

    for (p in 0..4) {
        let shift = p << 3
        let base = p << 8
        let firstByte = Int64((firstKey >> shift) & 0xFFu32)
        if (unsafe { counts.getUnchecked(base + firstByte) } == n) {
            continue
        }
        if (passesDone == 0) {
            let tmp = Array<Int32>(n, repeat: 0i32)
            tmpOpt = Some(tmp)
            dst = tmp
        }
        var sum: Int64 = 0
        for (b in 0..256) {
            let c = unsafe { counts.getUnchecked(base + b) }
            unsafe { counts.setUnchecked(base + b, sum) }
            sum += c
        }
        for (i in 0..n) {
            let v = unsafe { src.getUnchecked(i) }
            let bucket = base + Int64(((UInt32(v) ^ xorMask) >> shift) & 0xFFu32)
            let pos = unsafe { counts.getUnchecked(bucket) }
            unsafe {
                counts.setUnchecked(bucket, pos + 1)
                dst.setUnchecked(pos, v)
            }
        }
        let swapTmp = src
        src = dst
        dst = swapTmp
        passesDone++
    }

    if ((passesDone & 1) == 1) {
        if (let Some(tmp) <- tmpOpt) {
            tmp.copyTo(data, 0, 0, n)
        }
    }
}

@OverflowWrapping
private func radixSortUInt32(data: Array<UInt32>, descending: Bool): Unit {
    let n = data.size
    let xorMask: UInt32 = if (descending) { 0xFFFF_FFFFu32 } else { 0u32 }
    let counts = Array<Int64>(1024, repeat: 0)

    for (i in 0..n) {
        let k = unsafe { data.getUnchecked(i) } ^ xorMask
        unsafe {
            let b0 = Int64(k & 0xFFu32)
            counts.setUnchecked(b0, counts.getUnchecked(b0) + 1)
            let b1 = 256 + Int64((k >> 8) & 0xFFu32)
            counts.setUnchecked(b1, counts.getUnchecked(b1) + 1)
            let b2 = 512 + Int64((k >> 16) & 0xFFu32)
            counts.setUnchecked(b2, counts.getUnchecked(b2) + 1)
            let b3 = 768 + Int64((k >> 24) & 0xFFu32)
            counts.setUnchecked(b3, counts.getUnchecked(b3) + 1)
        }
    }

    let firstKey = unsafe { data.getUnchecked(0) } ^ xorMask
    var tmpOpt: Option<Array<UInt32>> = None
    var src = data
    var dst = data
    var passesDone: Int64 = 0

    for (p in 0..4) {
        let shift = p << 3
        let base = p << 8
        let firstByte = Int64((firstKey >> shift) & 0xFFu32)
        if (unsafe { counts.getUnchecked(base + firstByte) } == n) {
            continue
        }
        if (passesDone == 0) {
            let tmp = Array<UInt32>(n, repeat: 0u32)
            tmpOpt = Some(tmp)
            dst = tmp
        }
        var sum: Int64 = 0
        for (b in 0..256) {
            let c = unsafe { counts.getUnchecked(base + b) }
            unsafe { counts.setUnchecked(base + b, sum) }
            sum += c
        }
        for (i in 0..n) {
            let v = unsafe { src.getUnchecked(i) }
            let bucket = base + Int64(((v ^ xorMask) >> shift) & 0xFFu32)
            let pos = unsafe { counts.getUnchecked(bucket) }
            unsafe {
                counts.setUnchecked(bucket, pos + 1)
                dst.setUnchecked(pos, v)
            }
        }
        let swapTmp = src
        src = dst
        dst = swapTmp
        passesDone++
    }

    if ((passesDone & 1) == 1) {
        if (let Some(tmp) <- tmpOpt) {
            tmp.copyTo(data, 0, 0, n)
        }
    }
}

@OverflowWrapping
private func float64ToRadixKey(v: Float64, descMask: UInt64): UInt64 {
    let bits = v.toBits()
    let mask = UInt64(Int64(bits) >> 63) | 0x8000_0000_0000_0000u64
    return (bits ^ mask) ^ descMask
}

@OverflowWrapping
private func float32ToRadixKey(v: Float32, descMask: UInt32): UInt32 {
    let bits = v.toBits()
    let mask = UInt32(Int32(bits) >> 31) | 0x8000_0000u32
    return (bits ^ mask) ^ descMask
}

@OverflowWrapping
private func hasFloat64NaN(data: Array<Float64>): Bool {
    for (i in 0..data.size) {
        let v = unsafe { data.getUnchecked(i) }
        if (v != v) {
            return true
        }
    }
    return false
}

@OverflowWrapping
private func hasFloat32NaN(data: Array<Float32>): Bool {
    for (i in 0..data.size) {
        let v = unsafe { data.getUnchecked(i) }
        if (v != v) {
            return true
        }
    }
    return false
}

@OverflowWrapping
private func hasFloat16NaN(data: Array<Float16>): Bool {
    for (i in 0..data.size) {
        let v = unsafe { data.getUnchecked(i) }
        if (v != v) {
            return true
        }
    }
    return false
}

@OverflowWrapping
private func tryRadixSortFloat64(data: Array<Float64>, descending: Bool, stable: Bool): Bool {
    let n = data.size
    let descMask: UInt64 = if (descending) { 0xFFFF_FFFF_FFFF_FFFFu64 } else { 0u64 }
    let counts = Array<Int64>(2048, repeat: 0)
    var hasPosZero = false
    var hasNegZero = false

    for (i in 0..n) {
        let v = unsafe { data.getUnchecked(i) }
        let bits = v.toBits()
        if ((bits & 0x7FF0_0000_0000_0000u64) == 0x7FF0_0000_0000_0000u64 &&
            (bits & 0x000F_FFFF_FFFF_FFFFu64) != 0u64) {
            return false
        }
        if (stable) {
            if (bits == 0u64) {
                hasPosZero = true
            } else if (bits == 0x8000_0000_0000_0000u64) {
                hasNegZero = true
            }
        }
        let mask = UInt64(Int64(bits) >> 63) | 0x8000_0000_0000_0000u64
        let k = (bits ^ mask) ^ descMask
        unsafe {
            let b0 = Int64(k & 0xFFu64)
            counts.setUnchecked(b0, counts.getUnchecked(b0) + 1)
            let b1 = 256 + Int64((k >> 8) & 0xFFu64)
            counts.setUnchecked(b1, counts.getUnchecked(b1) + 1)
            let b2 = 512 + Int64((k >> 16) & 0xFFu64)
            counts.setUnchecked(b2, counts.getUnchecked(b2) + 1)
            let b3 = 768 + Int64((k >> 24) & 0xFFu64)
            counts.setUnchecked(b3, counts.getUnchecked(b3) + 1)
            let b4 = 1024 + Int64((k >> 32) & 0xFFu64)
            counts.setUnchecked(b4, counts.getUnchecked(b4) + 1)
            let b5 = 1280 + Int64((k >> 40) & 0xFFu64)
            counts.setUnchecked(b5, counts.getUnchecked(b5) + 1)
            let b6 = 1536 + Int64((k >> 48) & 0xFFu64)
            counts.setUnchecked(b6, counts.getUnchecked(b6) + 1)
            let b7 = 1792 + Int64((k >> 56) & 0xFFu64)
            counts.setUnchecked(b7, counts.getUnchecked(b7) + 1)
        }
    }
    if (stable && hasPosZero && hasNegZero) {
        return false
    }

    let firstKey = float64ToRadixKey(unsafe { data.getUnchecked(0) }, descMask)
    var tmpOpt: Option<Array<Float64>> = None
    var src = data
    var dst = data
    var passesDone: Int64 = 0

    for (p in 0..8) {
        let shift = p << 3
        let base = p << 8
        let firstByte = Int64((firstKey >> shift) & 0xFFu64)
        if (unsafe { counts.getUnchecked(base + firstByte) } == n) {
            continue
        }
        if (passesDone == 0) {
            let tmp = Array<Float64>(n, repeat: 0.0)
            tmpOpt = Some(tmp)
            dst = tmp
        }
        var sum: Int64 = 0
        for (b in 0..256) {
            let c = unsafe { counts.getUnchecked(base + b) }
            unsafe { counts.setUnchecked(base + b, sum) }
            sum += c
        }
        for (i in 0..n) {
            let v = unsafe { src.getUnchecked(i) }
            let bucket = base + Int64((float64ToRadixKey(v, descMask) >> shift) & 0xFFu64)
            let pos = unsafe { counts.getUnchecked(bucket) }
            unsafe {
                counts.setUnchecked(bucket, pos + 1)
                dst.setUnchecked(pos, v)
            }
        }
        let swapTmp = src
        src = dst
        dst = swapTmp
        passesDone++
    }

    if ((passesDone & 1) == 1) {
        if (let Some(tmp) <- tmpOpt) {
            tmp.copyTo(data, 0, 0, n)
        }
    }
    return true
}

@OverflowWrapping
private func tryRadixSortFloat32(data: Array<Float32>, descending: Bool, stable: Bool): Bool {
    let n = data.size
    let descMask: UInt32 = if (descending) { 0xFFFF_FFFFu32 } else { 0u32 }
    let counts = Array<Int64>(1024, repeat: 0)
    var hasPosZero = false
    var hasNegZero = false

    for (i in 0..n) {
        let v = unsafe { data.getUnchecked(i) }
        let bits = v.toBits()
        if ((bits & 0x7F80_0000u32) == 0x7F80_0000u32 && (bits & 0x007F_FFFFu32) != 0u32) {
            return false
        }
        if (stable) {
            if (bits == 0u32) {
                hasPosZero = true
            } else if (bits == 0x8000_0000u32) {
                hasNegZero = true
            }
        }
        let mask = UInt32(Int32(bits) >> 31) | 0x8000_0000u32
        let k = (bits ^ mask) ^ descMask
        unsafe {
            let b0 = Int64(k & 0xFFu32)
            counts.setUnchecked(b0, counts.getUnchecked(b0) + 1)
            let b1 = 256 + Int64((k >> 8) & 0xFFu32)
            counts.setUnchecked(b1, counts.getUnchecked(b1) + 1)
            let b2 = 512 + Int64((k >> 16) & 0xFFu32)
            counts.setUnchecked(b2, counts.getUnchecked(b2) + 1)
            let b3 = 768 + Int64((k >> 24) & 0xFFu32)
            counts.setUnchecked(b3, counts.getUnchecked(b3) + 1)
        }
    }
    if (stable && hasPosZero && hasNegZero) {
        return false
    }

    let firstKey = float32ToRadixKey(unsafe { data.getUnchecked(0) }, descMask)
    var tmpOpt: Option<Array<Float32>> = None
    var src = data
    var dst = data
    var passesDone: Int64 = 0

    for (p in 0..4) {
        let shift = p << 3
        let base = p << 8
        let firstByte = Int64((firstKey >> shift) & 0xFFu32)
        if (unsafe { counts.getUnchecked(base + firstByte) } == n) {
            continue
        }
        if (passesDone == 0) {
            let tmp = Array<Float32>(n, repeat: 0.0f32)
            tmpOpt = Some(tmp)
            dst = tmp
        }
        var sum: Int64 = 0
        for (b in 0..256) {
            let c = unsafe { counts.getUnchecked(base + b) }
            unsafe { counts.setUnchecked(base + b, sum) }
            sum += c
        }
        for (i in 0..n) {
            let v = unsafe { src.getUnchecked(i) }
            let bucket = base + Int64((float32ToRadixKey(v, descMask) >> shift) & 0xFFu32)
            let pos = unsafe { counts.getUnchecked(bucket) }
            unsafe {
                counts.setUnchecked(bucket, pos + 1)
                dst.setUnchecked(pos, v)
            }
        }
        let swapTmp = src
        src = dst
        dst = swapTmp
        passesDone++
    }

    if ((passesDone & 1) == 1) {
        if (let Some(tmp) <- tmpOpt) {
            tmp.copyTo(data, 0, 0, n)
        }
    }
    return true
}

// ============================================================================
// Concrete per-type primitive sort entry points
// ============================================================================

private func primitiveUnstableSortInt8(data: Array<Int8>, descending: Bool): Unit {
    pdqSortPrimitive(data, descending)
}

private func primitiveStableSortInt8(data: Array<Int8>, descending: Bool): Unit {
    if (descending) {
        mergeSortStableDesc(data)
    } else {
        data.timSort()
    }
}

private func primitiveUnstableSortInt16(data: Array<Int16>, descending: Bool): Unit {
    pdqSortPrimitive(data, descending)
}

private func primitiveStableSortInt16(data: Array<Int16>, descending: Bool): Unit {
    if (descending) {
        mergeSortStableDesc(data)
    } else {
        data.timSort()
    }
}

private func primitiveUnstableSortInt32(data: Array<Int32>, descending: Bool): Unit {
    if (data.size >= RADIX_THRESHOLD_32) {
        radixSortInt32(data, descending, false)
    } else {
        pdqSortPrimitive(data, descending)
    }
}

private func primitiveStableSortInt32(data: Array<Int32>, descending: Bool): Unit {
    if (data.size >= RADIX_THRESHOLD_32) {
        radixSortInt32(data, descending, true)
    } else if (descending) {
        mergeSortStableDesc(data)
    } else {
        data.timSort()
    }
}

@OverflowWrapping
private func primitiveSortInt64(data: Array<Int64>, descending: Bool): Unit {
    if (data.size >= RADIX_THRESHOLD_64) {
        if (checkOrderUnstable(data, descending)) {
            return
        }
        if (data.size >= BYTE_RANGE_THRESHOLD && tryByteRange(data, descending, {v: Int64 => UInt64(v)})) {
            return
        }
        radixSortInt64(data, descending)
    } else {
        pdqSortPrimitive(data, descending)
    }
}

private func primitiveUnstableSortIntNative(data: Array<IntNative>, descending: Bool): Unit {
    pdqSortPrimitive(data, descending)
}

private func primitiveStableSortIntNative(data: Array<IntNative>, descending: Bool): Unit {
    if (descending) {
        mergeSortStableDesc(data)
    } else {
        data.timSort()
    }
}

private func primitiveUnstableSortUInt8(data: Array<UInt8>, descending: Bool): Unit {
    pdqSortPrimitive(data, descending)
}

private func primitiveStableSortUInt8(data: Array<UInt8>, descending: Bool): Unit {
    if (descending) {
        mergeSortStableDesc(data)
    } else {
        data.timSort()
    }
}

private func primitiveUnstableSortUInt16(data: Array<UInt16>, descending: Bool): Unit {
    pdqSortPrimitive(data, descending)
}

private func primitiveStableSortUInt16(data: Array<UInt16>, descending: Bool): Unit {
    if (descending) {
        mergeSortStableDesc(data)
    } else {
        data.timSort()
    }
}

@OverflowWrapping
private func primitiveSortUInt32(data: Array<UInt32>, descending: Bool): Unit {
    if (data.size >= RADIX_THRESHOLD_32) {
        if (checkOrderUnstable(data, descending)) {
            return
        }
        if (data.size >= BYTE_RANGE_THRESHOLD && tryByteRange(data, descending, {v: UInt32 => UInt64(v)})) {
            return
        }
        radixSortUInt32(data, descending)
    } else {
        pdqSortPrimitive(data, descending)
    }
}

@OverflowWrapping
private func primitiveSortUInt64(data: Array<UInt64>, descending: Bool): Unit {
    if (data.size >= RADIX_THRESHOLD_64) {
        if (checkOrderUnstable(data, descending)) {
            return
        }
        if (data.size >= BYTE_RANGE_THRESHOLD && tryByteRange(data, descending, {v: UInt64 => v})) {
            return
        }
        radixSortUInt64(data, descending)
    } else {
        pdqSortPrimitive(data, descending)
    }
}

private func primitiveUnstableSortUIntNative(data: Array<UIntNative>, descending: Bool): Unit {
    pdqSortPrimitive(data, descending)
}

private func primitiveStableSortUIntNative(data: Array<UIntNative>, descending: Bool): Unit {
    if (descending) {
        mergeSortStableDesc(data)
    } else {
        data.timSort()
    }
}

// NaN compares false against every value, so no Float array containing NaN may reach the pdq, merge
// or TimSort loops directly. The comparator entry points partition NaN first: to the tail when
// ascending, to the head when descending, and stably for the stable sorts.

private func primitiveUnstableSortFloat16(data: Array<Float16>, descending: Bool): Unit {
    if (hasFloat16NaN(data)) {
        if (descending) {
            unstableSortArray(data, {l: Float16, r: Float16 => r.compare(l)})
        } else {
            unstableSortArray(data, {l: Float16, r: Float16 => l.compare(r)})
        }
        return
    }
    pdqSortPrimitive(data, descending)
}

private func primitiveStableSortFloat16(data: Array<Float16>, descending: Bool): Unit {
    if (hasFloat16NaN(data)) {
        if (descending) {
            stableSortArray(data, {l: Float16, r: Float16 => r.compare(l)})
        } else {
            stableSortArray(data, {l: Float16, r: Float16 => l.compare(r)})
        }
        return
    }
    if (descending) {
        mergeSortStableDesc(data)
    } else {
        data.timSort()
    }
}

// Only for natural floating-point order. Keep the NaN payloads and
// the relative order of both groups, even for mixed signed zeros.
@OverflowWrapping
private func groupNaNs<T>(data: Array<T>, descending: Bool): Array<T> where T <: Comparable<T> {
    var count = 0
    for (i in 0..data.size) {
        let v = data[i]
        if (v != v) {
            count++
        }
    }
    let n = data.size
    if (count == n) {
        return data[0..0]
    }
    // Buffer only the smaller group. Scan forwards when the other group
    // moves left, backwards when it moves right to avoid clobbering input.
    let saveNaNs = count <= n - count
    let saved = Array<T>(if (saveNaNs) { count } else { n - count }, repeat: data[0])
    if (descending == saveNaNs) {
        var dst = n
        var pos = saved.size
        for (i in n - 1..=0 : -1) {
            let v = data[i]
            if ((v != v) == saveNaNs) {
                pos--
                saved[pos] = v
            } else {
                dst--
                data[dst] = v
            }
        }
        saved.copyTo(data, 0, 0, saved.size)
    } else {
        var dst = 0
        var pos = 0
        for (i in 0..n) {
            let v = data[i]
            if ((v != v) == saveNaNs) {
                saved[pos] = v
                pos++
            } else {
                data[dst] = v
                dst++
            }
        }
        saved.copyTo(data, 0, dst, saved.size)
    }
    return if (descending) { data[count..n] } else { data[0..n - count] }
}

private func primitiveUnstableSortFloat32(data: Array<Float32>, descending: Bool): Unit {
    if (data.size >= RADIX_THRESHOLD_32 && checkOrderUnstable(data, descending)) {
        return
    }
    if (data.size >= RADIX_THRESHOLD_32 && tryRadixSortFloat32(data, descending, false)) {
        return
    }
    if (hasFloat32NaN(data)) {
        let numbers = groupNaNs(data, descending)
        if (numbers.size > 1) {
            primitiveUnstableSortFloat32(numbers, descending)
        }
        return
    }
    pdqSortPrimitive(data, descending)
}

private func primitiveStableSortFloat32(data: Array<Float32>, descending: Bool): Unit {
    if (data.size >= RADIX_THRESHOLD_32 && checkOrderStable(data, descending)) {
        return
    }
    if (data.size >= RADIX_THRESHOLD_32 && tryRadixSortFloat32(data, descending, true)) {
        return
    }
    if (hasFloat32NaN(data)) {
        let numbers = groupNaNs(data, descending)
        if (numbers.size > 1) {
            primitiveStableSortFloat32(numbers, descending)
        }
        return
    }
    if (descending) {
        mergeSortStableDesc(data)
    } else {
        data.timSort()
    }
}

private func primitiveUnstableSortFloat64(data: Array<Float64>, descending: Bool): Unit {
    if (data.size >= RADIX_THRESHOLD_64 && checkOrderUnstable(data, descending)) {
        return
    }
    if (data.size >= RADIX_THRESHOLD_64 && tryRadixSortFloat64(data, descending, false)) {
        return
    }
    if (hasFloat64NaN(data)) {
        let numbers = groupNaNs(data, descending)
        if (numbers.size > 1) {
            primitiveUnstableSortFloat64(numbers, descending)
        }
        return
    }
    pdqSortPrimitive(data, descending)
}

private func primitiveStableSortFloat64(data: Array<Float64>, descending: Bool): Unit {
    if (data.size >= RADIX_THRESHOLD_64 && checkOrderStable(data, descending)) {
        return
    }
    if (data.size >= RADIX_THRESHOLD_64 && tryRadixSortFloat64(data, descending, true)) {
        return
    }
    if (hasFloat64NaN(data)) {
        let numbers = groupNaNs(data, descending)
        if (numbers.size > 1) {
            primitiveStableSortFloat64(numbers, descending)
        }
        return
    }
    if (descending) {
        mergeSortStableDesc(data)
    } else {
        data.timSort()
    }
}

private func primitiveUnstableSortRune(data: Array<Rune>, descending: Bool): Unit {
    pdqSortPrimitive(data, descending)
}

private func primitiveStableSortRune(data: Array<Rune>, descending: Bool): Unit {
    if (descending) {
        mergeSortStableDesc(data)
    } else {
        data.timSort()
    }
}
