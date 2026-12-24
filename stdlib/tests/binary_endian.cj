/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 */

import std.binary.*

private func check(ok: Bool): Unit {
    if (!ok) {
        throw Exception("Unexpected endian conversion")
    }
}

main(): Unit {
    let bytes = Array<Byte>(10, repeat: 0xAA)
    let buf = bytes[1..9]
    check(0xFEDCBA9876543210u64.writeLittleEndian(buf) == 8)
    check(UInt64.readLittleEndian(buf) == 0xFEDCBA9876543210u64)
    check(UInt64.readBigEndian(buf) == 0x1032547698BADCFEu64)
    check(0x8000000000000001u64.writeBigEndian(buf) == 8)
    check(Int64.readBigEndian(buf) == Int64.Min + 1)
    check(UInt64.readLittleEndian(buf) == 0x0100000000000080u64)
    check(bytes[0] == 0xAA && bytes[9] == 0xAA)

    check(Int32.Min.writeLittleEndian(buf) == 4)
    check(Int32.readLittleEndian(buf) == Int32.Min && UInt32.readBigEndian(buf) == 128)
    check(Int16.Min.writeBigEndian(buf) == 2)
    check(Int16.readBigEndian(buf) == Int16.Min && UInt16.readLittleEndian(buf) == 128)
    check(Float32.fromBits(0xFFC01234).writeBigEndian(buf) == 4)
    check(Float32.readBigEndian(buf).toBits() == 0xFFC01234)
    check(true.writeLittleEndian(buf) == 1 && Bool.readBigEndian(buf))

    check(Int8.Min.writeBigEndian(buf) == 1 && Int8.readLittleEndian(buf) == Int8.Min)
    check(Bool.readLittleEndian(buf))
    let empty = bytes[1..1]
    try {
        false.writeLittleEndian(empty)
        throw Exception("Empty write succeeded")
    } catch (e: IllegalArgumentException) {
        check(e.message == "Buffer size is 0, need at least 1 byte.")
    }

    let short = Array<Byte>(7, repeat: 0x55)
    try {
        0u64.writeBigEndian(short)
        throw Exception("Short write succeeded")
    } catch (e: IndexOutOfBoundsException) {
        check(e.message == "Buffer size 7 is too small, need at least 8 bytes.")
        for (b in short) {
            check(b == 0x55)
        }
    }
    try {
        UInt64.readLittleEndian(short)
        throw Exception("Short read succeeded")
    } catch (e: IndexOutOfBoundsException) {
        check(e.message == "Buffer size 7 is too small, need at least 8 bytes.")
    }
}
