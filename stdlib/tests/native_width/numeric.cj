// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

package std.math.numeric

main() {
    let values: Array<IntNative> = [IntNative.Min, IntNative.Min + 1, -1, 0, IntNative.Max]
    for (value in values) {
        let big = BigInt(value)
        if (big != BigInt(Int64(value)) || big.toIntNative() != value) {
            throw Exception("BigInt changed ${value} to ${big}")
        }
    }
    if (BigInt(UIntNative.Max) != BigInt(UInt64(UIntNative.Max))) {
        throw Exception("BigInt changed UIntNative.Max")
    }
    println("PASS numeric")
}
