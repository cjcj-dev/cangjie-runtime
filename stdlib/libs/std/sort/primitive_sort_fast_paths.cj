/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

package std.sort

const PDQ_INSERTION_THRESHOLD: Int64 = 24
const PDQ_NINTHER_THRESHOLD: Int64 = 128
const PDQ_PARTIAL_INSERTION_LIMIT: Int64 = 8
const RADIX_THRESHOLD_32: Int64 = 256
const RADIX_THRESHOLD_64: Int64 = 512

func tryPrimitiveUnstableSort<T>(data: Array<T>, descending: Bool): Bool where T <: Comparable<T> {
    if (let Some(concreteData) <- (data as Array<Int64>)) {
        primitiveUnstableSortInt64(concreteData, descending)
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
        primitiveUnstableSortUInt64(concreteData, descending)
        return true
    }
    if (let Some(concreteData) <- (data as Array<UInt32>)) {
        primitiveUnstableSortUInt32(concreteData, descending)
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
    return false
}

func tryPrimitiveStableSort<T>(data: Array<T>, descending: Bool): Bool where T <: Comparable<T> {
    if (let Some(concreteData) <- (data as Array<Int64>)) {
        primitiveStableSortInt64(concreteData, descending)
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
        primitiveStableSortUInt64(concreteData, descending)
        return true
    }
    if (let Some(concreteData) <- (data as Array<UInt32>)) {
        primitiveStableSortUInt32(concreteData, descending)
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
    return false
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

@OverflowWrapping
private func insertionSortAsc<T>(data: Array<T>, begin: Int64, end: Int64): Unit where T <: Comparable<T> {
    var i = begin + 1
    while (i <= end) {
        let key = unsafe { data.getUnchecked(i) }
        var j = i - 1
        while (j >= begin) {
            let v = unsafe { data.getUnchecked(j) }
            if (v > key) {
                unsafe { data.setUnchecked(j + 1, v) }
                j--
            } else {
                break
            }
        }
        unsafe { data.setUnchecked(j + 1, key) }
        i++
    }
}

@OverflowWrapping
private func insertionSortDesc<T>(data: Array<T>, begin: Int64, end: Int64): Unit where T <: Comparable<T> {
    var i = begin + 1
    while (i <= end) {
        let key = unsafe { data.getUnchecked(i) }
        var j = i - 1
        while (j >= begin) {
            let v = unsafe { data.getUnchecked(j) }
            if (v < key) {
                unsafe { data.setUnchecked(j + 1, v) }
                j--
            } else {
                break
            }
        }
        unsafe { data.setUnchecked(j + 1, key) }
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
        if (vb < va) {
            data.setUnchecked(a, vb)
            data.setUnchecked(b, va)
        }
    }
}

@OverflowWrapping
private func sort3Asc<T>(data: Array<T>, a: Int64, b: Int64, c: Int64): Unit where T <: Comparable<T> {
    sort2Asc(data, a, b)
    sort2Asc(data, b, c)
    sort2Asc(data, a, b)
}

@OverflowWrapping
private func sort2Desc<T>(data: Array<T>, a: Int64, b: Int64): Unit where T <: Comparable<T> {
    unsafe {
        let va = data.getUnchecked(a)
        let vb = data.getUnchecked(b)
        if (vb > va) {
            data.setUnchecked(a, vb)
            data.setUnchecked(b, va)
        }
    }
}

@OverflowWrapping
private func sort3Desc<T>(data: Array<T>, a: Int64, b: Int64, c: Int64): Unit where T <: Comparable<T> {
    sort2Desc(data, a, b)
    sort2Desc(data, b, c)
    sort2Desc(data, a, b)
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

        if (last - first >= 64) {
            var offsetsL = VArray<UInt8, $32>(repeat: 0u8)
            var offsetsR = VArray<UInt8, $32>(repeat: 0u8)
            var numL: Int64 = 0
            var numR: Int64 = 0
            var startL: Int64 = 0
            var startR: Int64 = 0

            while (last - first >= 64) {
                if (numL == 0) {
                    startL = 0
                    var i: Int64 = 0
                    while (i < 32) {
                        offsetsL[numL] = UInt8(i)
                        numL += if (unsafe { data.getUnchecked(first + i) } < pivot) { 0 } else { 1 }
                        offsetsL[numL] = UInt8(i + 1)
                        numL += if (unsafe { data.getUnchecked(first + i + 1) } < pivot) { 0 } else { 1 }
                        offsetsL[numL] = UInt8(i + 2)
                        numL += if (unsafe { data.getUnchecked(first + i + 2) } < pivot) { 0 } else { 1 }
                        offsetsL[numL] = UInt8(i + 3)
                        numL += if (unsafe { data.getUnchecked(first + i + 3) } < pivot) { 0 } else { 1 }
                        i += 4
                    }
                }
                if (numR == 0) {
                    startR = 0
                    var i: Int64 = 0
                    while (i < 32) {
                        offsetsR[numR] = UInt8(i + 1)
                        numR += if (unsafe { data.getUnchecked(last - 1 - i) } < pivot) { 1 } else { 0 }
                        offsetsR[numR] = UInt8(i + 2)
                        numR += if (unsafe { data.getUnchecked(last - 2 - i) } < pivot) { 1 } else { 0 }
                        offsetsR[numR] = UInt8(i + 3)
                        numR += if (unsafe { data.getUnchecked(last - 3 - i) } < pivot) { 1 } else { 0 }
                        offsetsR[numR] = UInt8(i + 4)
                        numR += if (unsafe { data.getUnchecked(last - 4 - i) } < pivot) { 1 } else { 0 }
                        i += 4
                    }
                }
                let num = if (numL < numR) { numL } else { numR }
                var k: Int64 = 0
                while (k < num) {
                    let lIdx = first + Int64(offsetsL[startL + k])
                    let rIdx = last - Int64(offsetsR[startR + k])
                    swapUnchecked(data, lIdx, rIdx)
                    k++
                }
                numL -= num
                numR -= num
                startL += num
                startR += num
                if (numL == 0) {
                    first += 32
                }
                if (numR == 0) {
                    last -= 32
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
        if (size <= PDQ_INSERTION_THRESHOLD) {
            if (size == 2) {
                sort2Asc(data, begin, end)
            } else if (size == 3) {
                sort3Asc(data, begin, begin + 1, end)
            } else if (size > 3) {
                insertionSortAsc(data, begin, end)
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

        if (last - first >= 64) {
            var offsetsL = VArray<UInt8, $32>(repeat: 0u8)
            var offsetsR = VArray<UInt8, $32>(repeat: 0u8)
            var numL: Int64 = 0
            var numR: Int64 = 0
            var startL: Int64 = 0
            var startR: Int64 = 0

            while (last - first >= 64) {
                if (numL == 0) {
                    startL = 0
                    var i: Int64 = 0
                    while (i < 32) {
                        offsetsL[numL] = UInt8(i)
                        numL += if (unsafe { data.getUnchecked(first + i) } > pivot) { 0 } else { 1 }
                        offsetsL[numL] = UInt8(i + 1)
                        numL += if (unsafe { data.getUnchecked(first + i + 1) } > pivot) { 0 } else { 1 }
                        offsetsL[numL] = UInt8(i + 2)
                        numL += if (unsafe { data.getUnchecked(first + i + 2) } > pivot) { 0 } else { 1 }
                        offsetsL[numL] = UInt8(i + 3)
                        numL += if (unsafe { data.getUnchecked(first + i + 3) } > pivot) { 0 } else { 1 }
                        i += 4
                    }
                }
                if (numR == 0) {
                    startR = 0
                    var i: Int64 = 0
                    while (i < 32) {
                        offsetsR[numR] = UInt8(i + 1)
                        numR += if (unsafe { data.getUnchecked(last - 1 - i) } > pivot) { 1 } else { 0 }
                        offsetsR[numR] = UInt8(i + 2)
                        numR += if (unsafe { data.getUnchecked(last - 2 - i) } > pivot) { 1 } else { 0 }
                        offsetsR[numR] = UInt8(i + 3)
                        numR += if (unsafe { data.getUnchecked(last - 3 - i) } > pivot) { 1 } else { 0 }
                        offsetsR[numR] = UInt8(i + 4)
                        numR += if (unsafe { data.getUnchecked(last - 4 - i) } > pivot) { 1 } else { 0 }
                        i += 4
                    }
                }
                let num = if (numL < numR) { numL } else { numR }
                var k: Int64 = 0
                while (k < num) {
                    let lIdx = first + Int64(offsetsL[startL + k])
                    let rIdx = last - Int64(offsetsR[startR + k])
                    swapUnchecked(data, lIdx, rIdx)
                    k++
                }
                numL -= num
                numR -= num
                startL += num
                startR += num
                if (numL == 0) {
                    first += 32
                }
                if (numR == 0) {
                    last -= 32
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
        if (size <= PDQ_INSERTION_THRESHOLD) {
            if (size == 2) {
                sort2Desc(data, begin, end)
            } else if (size == 3) {
                sort3Desc(data, begin, begin + 1, end)
            } else if (size > 3) {
                insertionSortDesc(data, begin, end)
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

@OverflowWrapping
private func radixSortInt64(data: Array<Int64>, descending: Bool, stable: Bool): Unit {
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
    let xorMask: UInt64 = if (descending) { 0x7FFF_FFFF_FFFF_FFFFu64 } else { 0x8000_0000_0000_0000u64 }
    let counts = Array<Int32>(2048, repeat: 0i32)

    for (i in 0..n) {
        let k = UInt64(unsafe { data.getUnchecked(i) }) ^ xorMask
        unsafe {
            let b0 = Int64(k & 0xFFu64)
            counts.setUnchecked(b0, counts.getUnchecked(b0) + 1i32)
            let b1 = 256 + Int64((k >> 8) & 0xFFu64)
            counts.setUnchecked(b1, counts.getUnchecked(b1) + 1i32)
            let b2 = 512 + Int64((k >> 16) & 0xFFu64)
            counts.setUnchecked(b2, counts.getUnchecked(b2) + 1i32)
            let b3 = 768 + Int64((k >> 24) & 0xFFu64)
            counts.setUnchecked(b3, counts.getUnchecked(b3) + 1i32)
            let b4 = 1024 + Int64((k >> 32) & 0xFFu64)
            counts.setUnchecked(b4, counts.getUnchecked(b4) + 1i32)
            let b5 = 1280 + Int64((k >> 40) & 0xFFu64)
            counts.setUnchecked(b5, counts.getUnchecked(b5) + 1i32)
            let b6 = 1536 + Int64((k >> 48) & 0xFFu64)
            counts.setUnchecked(b6, counts.getUnchecked(b6) + 1i32)
            let b7 = 1792 + Int64((k >> 56) & 0xFFu64)
            counts.setUnchecked(b7, counts.getUnchecked(b7) + 1i32)
        }
    }

    let firstKey = UInt64(unsafe { data.getUnchecked(0) }) ^ xorMask
    let n32 = Int32(n)
    var tmpOpt: Option<Array<Int64>> = None
    var src = data
    var dst = data
    var passesDone: Int64 = 0

    for (p in 0..8) {
        let shift = p << 3
        let base = p << 8
        let firstByte = Int64((firstKey >> shift) & 0xFFu64)
        if (unsafe { counts.getUnchecked(base + firstByte) } == n32) {
            continue
        }
        if (passesDone == 0) {
            let tmp = Array<Int64>(n, repeat: 0)
            tmpOpt = Some(tmp)
            dst = tmp
        }
        var sum: Int32 = 0i32
        for (b in 0..256) {
            let c = unsafe { counts.getUnchecked(base + b) }
            unsafe { counts.setUnchecked(base + b, sum) }
            sum += c
        }
        for (i in 0..n) {
            let v = unsafe { src.getUnchecked(i) }
            let bucket = base + Int64(((UInt64(v) ^ xorMask) >> shift) & 0xFFu64)
            let pos = Int64(unsafe { counts.getUnchecked(bucket) })
            unsafe {
                counts.setUnchecked(bucket, Int32(pos + 1))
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
private func radixSortUInt64(data: Array<UInt64>, descending: Bool, stable: Bool): Unit {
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
    let xorMask: UInt64 = if (descending) { 0xFFFF_FFFF_FFFF_FFFFu64 } else { 0u64 }
    let counts = Array<Int32>(2048, repeat: 0i32)

    for (i in 0..n) {
        let k = unsafe { data.getUnchecked(i) } ^ xorMask
        unsafe {
            let b0 = Int64(k & 0xFFu64)
            counts.setUnchecked(b0, counts.getUnchecked(b0) + 1i32)
            let b1 = 256 + Int64((k >> 8) & 0xFFu64)
            counts.setUnchecked(b1, counts.getUnchecked(b1) + 1i32)
            let b2 = 512 + Int64((k >> 16) & 0xFFu64)
            counts.setUnchecked(b2, counts.getUnchecked(b2) + 1i32)
            let b3 = 768 + Int64((k >> 24) & 0xFFu64)
            counts.setUnchecked(b3, counts.getUnchecked(b3) + 1i32)
            let b4 = 1024 + Int64((k >> 32) & 0xFFu64)
            counts.setUnchecked(b4, counts.getUnchecked(b4) + 1i32)
            let b5 = 1280 + Int64((k >> 40) & 0xFFu64)
            counts.setUnchecked(b5, counts.getUnchecked(b5) + 1i32)
            let b6 = 1536 + Int64((k >> 48) & 0xFFu64)
            counts.setUnchecked(b6, counts.getUnchecked(b6) + 1i32)
            let b7 = 1792 + Int64((k >> 56) & 0xFFu64)
            counts.setUnchecked(b7, counts.getUnchecked(b7) + 1i32)
        }
    }

    let firstKey = unsafe { data.getUnchecked(0) } ^ xorMask
    let n32 = Int32(n)
    var tmpOpt: Option<Array<UInt64>> = None
    var src = data
    var dst = data
    var passesDone: Int64 = 0

    for (p in 0..8) {
        let shift = p << 3
        let base = p << 8
        let firstByte = Int64((firstKey >> shift) & 0xFFu64)
        if (unsafe { counts.getUnchecked(base + firstByte) } == n32) {
            continue
        }
        if (passesDone == 0) {
            let tmp = Array<UInt64>(n, repeat: 0u64)
            tmpOpt = Some(tmp)
            dst = tmp
        }
        var sum: Int32 = 0i32
        for (b in 0..256) {
            let c = unsafe { counts.getUnchecked(base + b) }
            unsafe { counts.setUnchecked(base + b, sum) }
            sum += c
        }
        for (i in 0..n) {
            let v = unsafe { src.getUnchecked(i) }
            let bucket = base + Int64(((v ^ xorMask) >> shift) & 0xFFu64)
            let pos = Int64(unsafe { counts.getUnchecked(bucket) })
            unsafe {
                counts.setUnchecked(bucket, Int32(pos + 1))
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
    let counts = Array<Int32>(1024, repeat: 0i32)

    for (i in 0..n) {
        let k = UInt32(unsafe { data.getUnchecked(i) }) ^ xorMask
        unsafe {
            let b0 = Int64(k & 0xFFu32)
            counts.setUnchecked(b0, counts.getUnchecked(b0) + 1i32)
            let b1 = 256 + Int64((k >> 8) & 0xFFu32)
            counts.setUnchecked(b1, counts.getUnchecked(b1) + 1i32)
            let b2 = 512 + Int64((k >> 16) & 0xFFu32)
            counts.setUnchecked(b2, counts.getUnchecked(b2) + 1i32)
            let b3 = 768 + Int64((k >> 24) & 0xFFu32)
            counts.setUnchecked(b3, counts.getUnchecked(b3) + 1i32)
        }
    }

    let firstKey = UInt32(unsafe { data.getUnchecked(0) }) ^ xorMask
    let n32 = Int32(n)
    var tmpOpt: Option<Array<Int32>> = None
    var src = data
    var dst = data
    var passesDone: Int64 = 0

    for (p in 0..4) {
        let shift = p << 3
        let base = p << 8
        let firstByte = Int64((firstKey >> shift) & 0xFFu32)
        if (unsafe { counts.getUnchecked(base + firstByte) } == n32) {
            continue
        }
        if (passesDone == 0) {
            let tmp = Array<Int32>(n, repeat: 0i32)
            tmpOpt = Some(tmp)
            dst = tmp
        }
        var sum: Int32 = 0i32
        for (b in 0..256) {
            let c = unsafe { counts.getUnchecked(base + b) }
            unsafe { counts.setUnchecked(base + b, sum) }
            sum += c
        }
        for (i in 0..n) {
            let v = unsafe { src.getUnchecked(i) }
            let bucket = base + Int64(((UInt32(v) ^ xorMask) >> shift) & 0xFFu32)
            let pos = Int64(unsafe { counts.getUnchecked(bucket) })
            unsafe {
                counts.setUnchecked(bucket, Int32(pos + 1))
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
private func radixSortUInt32(data: Array<UInt32>, descending: Bool, stable: Bool): Unit {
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
    let xorMask: UInt32 = if (descending) { 0xFFFF_FFFFu32 } else { 0u32 }
    let counts = Array<Int32>(1024, repeat: 0i32)

    for (i in 0..n) {
        let k = unsafe { data.getUnchecked(i) } ^ xorMask
        unsafe {
            let b0 = Int64(k & 0xFFu32)
            counts.setUnchecked(b0, counts.getUnchecked(b0) + 1i32)
            let b1 = 256 + Int64((k >> 8) & 0xFFu32)
            counts.setUnchecked(b1, counts.getUnchecked(b1) + 1i32)
            let b2 = 512 + Int64((k >> 16) & 0xFFu32)
            counts.setUnchecked(b2, counts.getUnchecked(b2) + 1i32)
            let b3 = 768 + Int64((k >> 24) & 0xFFu32)
            counts.setUnchecked(b3, counts.getUnchecked(b3) + 1i32)
        }
    }

    let firstKey = unsafe { data.getUnchecked(0) } ^ xorMask
    let n32 = Int32(n)
    var tmpOpt: Option<Array<UInt32>> = None
    var src = data
    var dst = data
    var passesDone: Int64 = 0

    for (p in 0..4) {
        let shift = p << 3
        let base = p << 8
        let firstByte = Int64((firstKey >> shift) & 0xFFu32)
        if (unsafe { counts.getUnchecked(base + firstByte) } == n32) {
            continue
        }
        if (passesDone == 0) {
            let tmp = Array<UInt32>(n, repeat: 0u32)
            tmpOpt = Some(tmp)
            dst = tmp
        }
        var sum: Int32 = 0i32
        for (b in 0..256) {
            let c = unsafe { counts.getUnchecked(base + b) }
            unsafe { counts.setUnchecked(base + b, sum) }
            sum += c
        }
        for (i in 0..n) {
            let v = unsafe { src.getUnchecked(i) }
            let bucket = base + Int64(((v ^ xorMask) >> shift) & 0xFFu32)
            let pos = Int64(unsafe { counts.getUnchecked(bucket) })
            unsafe {
                counts.setUnchecked(bucket, Int32(pos + 1))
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
    let counts = Array<Int32>(2048, repeat: 0i32)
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
            counts.setUnchecked(b0, counts.getUnchecked(b0) + 1i32)
            let b1 = 256 + Int64((k >> 8) & 0xFFu64)
            counts.setUnchecked(b1, counts.getUnchecked(b1) + 1i32)
            let b2 = 512 + Int64((k >> 16) & 0xFFu64)
            counts.setUnchecked(b2, counts.getUnchecked(b2) + 1i32)
            let b3 = 768 + Int64((k >> 24) & 0xFFu64)
            counts.setUnchecked(b3, counts.getUnchecked(b3) + 1i32)
            let b4 = 1024 + Int64((k >> 32) & 0xFFu64)
            counts.setUnchecked(b4, counts.getUnchecked(b4) + 1i32)
            let b5 = 1280 + Int64((k >> 40) & 0xFFu64)
            counts.setUnchecked(b5, counts.getUnchecked(b5) + 1i32)
            let b6 = 1536 + Int64((k >> 48) & 0xFFu64)
            counts.setUnchecked(b6, counts.getUnchecked(b6) + 1i32)
            let b7 = 1792 + Int64((k >> 56) & 0xFFu64)
            counts.setUnchecked(b7, counts.getUnchecked(b7) + 1i32)
        }
    }
    if (stable && hasPosZero && hasNegZero) {
        return false
    }

    let firstKey = float64ToRadixKey(unsafe { data.getUnchecked(0) }, descMask)
    let n32 = Int32(n)
    var tmpOpt: Option<Array<Float64>> = None
    var src = data
    var dst = data
    var passesDone: Int64 = 0

    for (p in 0..8) {
        let shift = p << 3
        let base = p << 8
        let firstByte = Int64((firstKey >> shift) & 0xFFu64)
        if (unsafe { counts.getUnchecked(base + firstByte) } == n32) {
            continue
        }
        if (passesDone == 0) {
            let tmp = Array<Float64>(n, repeat: 0.0)
            tmpOpt = Some(tmp)
            dst = tmp
        }
        var sum: Int32 = 0i32
        for (b in 0..256) {
            let c = unsafe { counts.getUnchecked(base + b) }
            unsafe { counts.setUnchecked(base + b, sum) }
            sum += c
        }
        for (i in 0..n) {
            let v = unsafe { src.getUnchecked(i) }
            let bucket = base + Int64((float64ToRadixKey(v, descMask) >> shift) & 0xFFu64)
            let pos = Int64(unsafe { counts.getUnchecked(bucket) })
            unsafe {
                counts.setUnchecked(bucket, Int32(pos + 1))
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
    let counts = Array<Int32>(1024, repeat: 0i32)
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
            counts.setUnchecked(b0, counts.getUnchecked(b0) + 1i32)
            let b1 = 256 + Int64((k >> 8) & 0xFFu32)
            counts.setUnchecked(b1, counts.getUnchecked(b1) + 1i32)
            let b2 = 512 + Int64((k >> 16) & 0xFFu32)
            counts.setUnchecked(b2, counts.getUnchecked(b2) + 1i32)
            let b3 = 768 + Int64((k >> 24) & 0xFFu32)
            counts.setUnchecked(b3, counts.getUnchecked(b3) + 1i32)
        }
    }
    if (stable && hasPosZero && hasNegZero) {
        return false
    }

    let firstKey = float32ToRadixKey(unsafe { data.getUnchecked(0) }, descMask)
    let n32 = Int32(n)
    var tmpOpt: Option<Array<Float32>> = None
    var src = data
    var dst = data
    var passesDone: Int64 = 0

    for (p in 0..4) {
        let shift = p << 3
        let base = p << 8
        let firstByte = Int64((firstKey >> shift) & 0xFFu32)
        if (unsafe { counts.getUnchecked(base + firstByte) } == n32) {
            continue
        }
        if (passesDone == 0) {
            let tmp = Array<Float32>(n, repeat: 0.0f32)
            tmpOpt = Some(tmp)
            dst = tmp
        }
        var sum: Int32 = 0i32
        for (b in 0..256) {
            let c = unsafe { counts.getUnchecked(base + b) }
            unsafe { counts.setUnchecked(base + b, sum) }
            sum += c
        }
        for (i in 0..n) {
            let v = unsafe { src.getUnchecked(i) }
            let bucket = base + Int64((float32ToRadixKey(v, descMask) >> shift) & 0xFFu32)
            let pos = Int64(unsafe { counts.getUnchecked(bucket) })
            unsafe {
                counts.setUnchecked(bucket, Int32(pos + 1))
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

private func primitiveUnstableSortInt64(data: Array<Int64>, descending: Bool): Unit {
    if (data.size >= RADIX_THRESHOLD_64) {
        radixSortInt64(data, descending, false)
    } else {
        pdqSortPrimitive(data, descending)
    }
}

private func primitiveStableSortInt64(data: Array<Int64>, descending: Bool): Unit {
    if (data.size >= RADIX_THRESHOLD_64) {
        radixSortInt64(data, descending, true)
    } else if (descending) {
        mergeSortStableDesc(data)
    } else {
        data.timSort()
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

private func primitiveUnstableSortUInt32(data: Array<UInt32>, descending: Bool): Unit {
    if (data.size >= RADIX_THRESHOLD_32) {
        radixSortUInt32(data, descending, false)
    } else {
        pdqSortPrimitive(data, descending)
    }
}

private func primitiveStableSortUInt32(data: Array<UInt32>, descending: Bool): Unit {
    if (data.size >= RADIX_THRESHOLD_32) {
        radixSortUInt32(data, descending, true)
    } else if (descending) {
        mergeSortStableDesc(data)
    } else {
        data.timSort()
    }
}

private func primitiveUnstableSortUInt64(data: Array<UInt64>, descending: Bool): Unit {
    if (data.size >= RADIX_THRESHOLD_64) {
        radixSortUInt64(data, descending, false)
    } else {
        pdqSortPrimitive(data, descending)
    }
}

private func primitiveStableSortUInt64(data: Array<UInt64>, descending: Bool): Unit {
    if (data.size >= RADIX_THRESHOLD_64) {
        radixSortUInt64(data, descending, true)
    } else if (descending) {
        mergeSortStableDesc(data)
    } else {
        data.timSort()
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

private func primitiveUnstableSortFloat16(data: Array<Float16>, descending: Bool): Unit {
    if (hasFloat16NaN(data)) {
        if (descending) {
            data.timSort({l: Float16, r: Float16 => r.compare(l)})
        } else {
            data.timSort()
        }
        return
    }
    pdqSortPrimitive(data, descending)
}

private func primitiveStableSortFloat16(data: Array<Float16>, descending: Bool): Unit {
    if (descending) {
        if (hasFloat16NaN(data)) {
            data.timSort({l: Float16, r: Float16 => r.compare(l)})
        } else {
            mergeSortStableDesc(data)
        }
    } else {
        data.timSort()
    }
}

private func primitiveUnstableSortFloat32(data: Array<Float32>, descending: Bool): Unit {
    if (data.size >= RADIX_THRESHOLD_32 && tryRadixSortFloat32(data, descending, false)) {
        return
    }
    if (hasFloat32NaN(data)) {
        if (descending) {
            data.timSort({l: Float32, r: Float32 => r.compare(l)})
        } else {
            data.timSort()
        }
        return
    }
    pdqSortPrimitive(data, descending)
}

private func primitiveStableSortFloat32(data: Array<Float32>, descending: Bool): Unit {
    if (data.size >= RADIX_THRESHOLD_32 && tryRadixSortFloat32(data, descending, true)) {
        return
    }
    if (descending) {
        if (hasFloat32NaN(data)) {
            data.timSort({l: Float32, r: Float32 => r.compare(l)})
        } else {
            mergeSortStableDesc(data)
        }
    } else {
        data.timSort()
    }
}

private func primitiveUnstableSortFloat64(data: Array<Float64>, descending: Bool): Unit {
    if (data.size >= RADIX_THRESHOLD_64 && tryRadixSortFloat64(data, descending, false)) {
        return
    }
    if (hasFloat64NaN(data)) {
        if (descending) {
            data.timSort({l: Float64, r: Float64 => r.compare(l)})
        } else {
            data.timSort()
        }
        return
    }
    pdqSortPrimitive(data, descending)
}

private func primitiveStableSortFloat64(data: Array<Float64>, descending: Bool): Unit {
    if (data.size >= RADIX_THRESHOLD_64 && tryRadixSortFloat64(data, descending, true)) {
        return
    }
    if (descending) {
        if (hasFloat64NaN(data)) {
            data.timSort({l: Float64, r: Float64 => r.compare(l)})
        } else {
            mergeSortStableDesc(data)
        }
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
