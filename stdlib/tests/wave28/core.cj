// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

package std.core

main() {
    let data = [0, 1, 2, 3, 4]
    let it = data.iterator().step(2)
    if (it.next() != Some(0) || it.next() != Some(2) || it.next() != Some(4) || it.next().isSome()) {
        throw Exception("step(2) must skip one element between results")
    }
    if (data.iterator().step(1).count() != data.size) {
        throw Exception("step(1) must yield every element")
    }
    for (stride in [0, -1]) {
        try {
            data.iterator().step(stride)
            throw Exception("Accepted a nonpositive stride")
        } catch (_: IllegalArgumentException) {}
    }

    let err = StackOverflowError("empty")
    err.pcArray = rawArrayAllocate<UInt64>(0)
    err.printStackTrace()
}
