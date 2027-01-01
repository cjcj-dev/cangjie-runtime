// Copyright (c) Huawei Technologies Co., Ltd. 2027. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
package std.reflect

main(): Int64 {
    let args: Array<Any> = [false, 42, "original", true]
    let snapshot = snapshotArgs(args[1..3])
    args[1] = false
    args[2] = 0
    if (snapshot.size != 2 || (snapshot[0] as Int64) != Some(42) ||
        (snapshot[1] as String) != Some("original")) { return 1 }
    println("snapshot isolated from caller slot replacement")
    return 0
}
