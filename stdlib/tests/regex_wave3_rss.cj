/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 */

import std.regex.*

// Run under an RSS monitor. Every call borrows the same subject and should use
// constant memory, including on runs long enough to trigger the old heap growth.
main(): Int64 {
    let matcher = Regex("zo*").matcher("zoXXXXXXXXXXXXXXXXXXXXXXXXXXXXXX")
    var count = 0
    for (_ in 0..6000000) {
        count += matcher.allCount()
    }
    println(count)
    return if (count == 6000000) { 0 } else { 1 }
}
