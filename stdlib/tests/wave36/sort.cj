/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2027. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

package std.sort

main(): Int64 {
    // A leaf of a logical heap needs no storage, even when doubling its index would wrap.
    let leaf = 1i64 << 62
    runCase("natural heap leaf needs no array access") {
        let data = [0]
        data.heapify(0, leaf, leaf)
        data[0] == 0
    }
    runCase("comparator heap leaf needs no array access") {
        let data = [0]
        data.heapify(0, leaf, leaf, {a, b => a.compare(b)})
        data[0] == 0
    }
    runCase("natural and reverse heap sort on a subrange") {
        let data = [99, 1, 4, 3, 2, 98]
        data.heapSort(1, 4)
        if (data != [99, 1, 2, 3, 4, 98]) {
            return false
        }
        data.heapSort(1, 4, {a, b => b.compare(a)})
        data == [99, 4, 3, 2, 1, 98]
    }
    failures
}
