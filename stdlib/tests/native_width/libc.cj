// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

package std.core

main() {
    // Byte counts that do not fit size_t must yield a null pointer, not an exception.
    // On 32-bit targets these counts do not even fit UIntNative.
    unsafe {
        for (count in [1 << 61, Int64.Max]) {
            if (!LibC.malloc<Int64>(count: count).isNull()) {
                throw Exception("malloc accepted an oversized count")
            }
        }
        if (sizeOf<UIntNative>() == 4) {
            for (count in [1 << 29, 1 << 32, (1 << 32) + 1]) {
                if (!LibC.malloc<Int64>(count: count).isNull()) {
                    throw Exception("malloc truncated an oversized count")
                }
            }
            if (!LibC.malloc<UInt8>(count: (1 << 32) + 1).isNull()) {
                throw Exception("malloc truncated an oversized byte count")
            }
        }
        let p = LibC.malloc<Int64>(count: 4)
        if (p.isNull()) {
            throw Exception("malloc rejected a valid count")
        }
        p.write(3, 42)
        if (p.read(3) != 42) {
            throw Exception("malloc returned unusable memory")
        }
        LibC.free(p)
    }
    println("PASS libc")
}
