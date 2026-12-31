/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2027. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

package std.core

main(): Int64 {
    runCase("backward UTF-8 cursor cannot underflow") {
        try {
            Rune.getPreviousFromUtf8([97], Int64.Min)
            false
        } catch (_: IllegalArgumentException) { true }
    }
    runCase("backward UTF-8 cursor past end") {
        try {
            Rune.getPreviousFromUtf8([97], 2)
            false
        } catch (_: IndexOutOfBoundsException) { true }
    }
    runCase("stray continuation has no containing rune") {
        try {
            Rune.getPreviousFromUtf8([97, 0x80], 2)
            false
        } catch (_: IllegalArgumentException) { true }
    }
    runCase("cursor inside a rune") {
        let (ch, len) = Rune.getPreviousFromUtf8([0xc3, 0xa9], 1)
        ch == r'é' && len == 2
    }
    failures
}
