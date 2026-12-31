// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

// Compile with libs/std/collection/*.cj to exercise the package's internal sort.
package std.collection

main() {
    if (shouldCompactPivotEquals(0, 0) || shouldCompactPivotEquals(9, 3) || !shouldCompactPivotEquals(8, 3)) {
        throw Exception("Compaction requires a distance strictly below the squared count")
    }

    // An all-equal partition of 3,037,000,502 elements reaches these values.
    let count = 3_037_000_500
    if (!shouldCompactPivotEquals(count + 1, count) || !shouldCompactPivotEquals(Int64.Max, count) ||
        shouldCompactPivotEquals(Int64.Max, count - 1)) {
        throw Exception("Incorrect compaction threshold at the Int64 square boundary")
    }

    let data = Array<Int64>(128, repeat: 7)
    let comparisons = [0]
    unstableSort(data) { a, b =>
        comparisons[0]++
        a.compare(b)
    }
    if (comparisons[0] > 3 * data.size) {
        throw Exception("Equal elements should be compacted in the first partition")
    }
}
