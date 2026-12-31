/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 */
// Compile with --experimental --enable-local-mode and a local_mode_api=on stdlib.
import std.collection.*

main(): Int64 {
    let set: HashSet<Int64> @local! = HashSet<Int64>(3) @local!
    for (i in 0..160) {
        if (!set.add(i) || set.add(i) || !set.contains(i)) { return 1 }
    }
    let items = set.toArray()
    if (items.size != 160) { return 2 }
    var i = 0
    for (k in set) {
        if (k != items[i]) { return 3 }
        i++
    }
    if (i != 160) { return 4 }
    let borrowed: Iterator<Int64> @local? = set.iterator()
    for (j in 0..items.size) {
        if ((borrowed.next() ?? -1) != items[j]) { return 8 }
    }
    if (borrowed.next().isSome()) { return 9 }
    let sb: StringBuilder @local! = StringBuilder(1) @local!
    sb.append(Int64.Min)
    sb.append(UInt64.Max)
    sb.append(Int32.Min)
    sb.append(UInt32.Max)
    let text: String @local? = sb.toString()
    let expected: String @local? = "-922337203685477580818446744073709551615-21474836484294967295"
    if (text.size != expected.size) { return 5 }
    for (j in 0..expected.size) { if (text[j] != expected[j]) { return 6 } }
    if (text.indexOf(b'4') != Some(13) || text.indexOf(b'z').isSome()) { return 7 }
    println("PASS Opt-3 local")
    return 0
}
