/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 */

// Compile with --experimental --enable-local-mode and a local_mode_api=on stdlib.
import std.collection.*

main(): Int64 {
    let list: ArrayList<Int64> @local! = ArrayList<Int64>() @local!
    for (i in 0..130) { list.add(i) }
    try {
        list.removeIf { v =>
            if (v == 129) { throw IllegalStateException("stop") }
            v % 2 == 0
        }
        return 1
    } catch (_: IllegalStateException) {}
    if (list.size != 130) { return 2 }
    for (i in 0..130) { if (list[i] != i) { return 3 } }
    list.removeIf { v => v % 2 == 0 }
    if (list.size != 65 || list[64] != 129) { return 4 }
    for (bounds in [-1..-1, 0..=-1, 0..=Int64.Max]) {
        try {
            list.remove(bounds)
            return 5
        } catch (_: IndexOutOfBoundsException) {}
    }
    let prefix = list.slice(Range<Int64>(-1, 2, 1, false, true, false))
    if (prefix.size != 2 || prefix[0] != 1 || prefix[1] != 3) { return 6 }
    list.remove(Range<Int64>(1, Int64.Max, 1, true, false, true))
    if (list.size != 1 || list[0] != 1) { return 7 }
    println("PASS local ArrayList")
    return 0
}
