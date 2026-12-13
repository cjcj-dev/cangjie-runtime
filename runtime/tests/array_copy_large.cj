// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

import std.runtime.gc

main(): Int64 {
    // Uneven partitions and nonzero offsets on both sides.
    let n = 2 * 1024 * 1024 + 3
    let values = Array<Int64>(n + 2, {i => i})
    let target = Array<Int64>(n + 4, repeat: -1)
    values[1..n + 1].copyTo(target[3..n + 3])
    if (target[2] != -1 || target[n + 3] != -1) { return 1 }
    for (i in 0..n) {
        if (target[i + 3] != i + 1) { return 2 }
    }

    // Aliased views require the direction-aware intrinsic across chunk boundaries.
    values[0..n].copyTo(values[1..n + 1])
    for (i in 0..n) {
        if (values[i + 1] != i) { return 3 }
    }
    values[1..n + 1].copyTo(values[0..n])
    for (i in 0..n) {
        if (values[i] != i) { return 4 }
    }

    let labels = Array<String>(257, {i => i.toString()})
    let source = Array<String>(n, {i => labels[i % labels.size]})
    let strings = Array<String>(n, repeat: "")
    let collector = spawn { => gc(heavy: true) }
    source.copyTo(strings)
    collector.get()
    strings[n / 2] = ""
    source.copyTo(strings)
    gc(heavy: true)
    for (i in 0..n) {
        if (strings[i] != labels[i % labels.size]) { return 5 }
    }
    return 0
}
