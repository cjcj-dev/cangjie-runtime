/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

package std.core

/**
 * Endianness, also known as byte order.
 *
 */
public enum Endian {
    Big | Little
    /**
     * Get the endianness of the current running platform.
     *
     */
    @Frozen
    public static prop Platform: Endian {
        get() {
            var probe: UInt16 = 0x0102u16
            let first = unsafe { CPointer<UInt8>(inout probe).read() }
            if (first == 0x02u8) {
                Little
            } else {
                Big
            }
        }
    }
}
