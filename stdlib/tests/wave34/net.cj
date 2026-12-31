/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2027. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

package std.net

// Lambdas cannot capture @C structs, so every case builds its own operands.
main(): Int64 {
    runCase("zero left shift") { UInt128(0, 1).checkedShl(0).getOrThrow() == UInt128(0, 1) }
    runCase("zero right shift") { UInt128(1, 0).checkedShr(0).getOrThrow() == UInt128(1, 0) }
    runCase("word and width boundaries") {
        for (n in [1u64, 63u64, 64u64, 127u64]) {
            let left = UInt128(0, 1).checkedShl(n).getOrThrow()
            let right = UInt128(1u64 << 63, 0).checkedShr(127 - n).getOrThrow()
            if (left != right || left.checkedShr(n).getOrThrow() != UInt128(0, 1)) {
                return false
            }
        }
        UInt128(0, 1).checkedShl(128).isNone() && UInt128(1, 0).checkedShr(128).isNone()
    }
    failures
}
