/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

package std.binary

/**
 * big-endian order interface
 *
 */
public interface BigEndianOrder<T> {
    /**
     * @brief write a value of type T in big-endian order to the buffer byte array
     * @param buffer, the target byte array
     * @return the number of bytes written if the buffer length is sufficient, otherwise throws an exception
     * @exception throws IndexOutOfBoundsException when the target length is insufficient
     */
    func writeBigEndian(buffer: Array<Byte>): Int64
    /**
     * @brief read the value of type T in big-endian order from the buffer byte array
     * @param buffer, the source byte array
     * @return the value of type T
     * @exception throws IndexOutOfBoundsException when the target length is insufficient
     */
    static func readBigEndian(buffer: Array<Byte>): T
}
/**
 * little-endian order interface
 *
 */
public interface LittleEndianOrder<T> {
    /**
     * @brief write a value of type T in little-endian order to the buffer byte array
     * @param buffer, the target byte array
     * @return the number of bytes written if the buffer length is sufficient, otherwise throws an exception
     * @exception throws IndexOutOfBoundsException when the target length is insufficient
     */
    func writeLittleEndian(buffer: Array<Byte>): Int64
    /**
     * @brief read the value of type T in little-endian order from the buffer byte array
     * @param buffer, the source byte array
     * @return the value of type T
     * @exception throws IndexOutOfBoundsException when the target length is insufficient
     */
    static func readLittleEndian(buffer: Array<Byte>): T
}

/**
 * @brief swap endian order interface
 *
 */
public interface SwapEndianOrder<T> {
    /**
     * @brief reverse the byte order of T
     * @return the value of type T
     */
    func swapBytes(): T
}

// Instantiate the byte loops in the caller for the unsigned integer width.
// Check the entire range before the first store. Byte access also works
// for unaligned slices, and single-byte operations keep their exception type.
@Frozen
@OverflowWrapping
internal func readEndian<T>(buffer: Array<Byte>, little: Bool): UInt64 where T <: CType {
    let width = Int64(sizeOf<T>())
    if (buffer.size < width) {
        if (width == 1) {
            throw IllegalArgumentException("Buffer size is 0, need at least 1 byte.")
        }
        throw IndexOutOfBoundsException("Buffer size ${buffer.size} is too small, need at least ${width} bytes.")
    }
    var value = 0u64
    var i = 0i64
    while (i < width) {
        let byteIndex = if (little) { i } else { width - 1 - i }
        value |= UInt64(buffer[i]) << (byteIndex * 8)
        i++
    }
    return value
}

@Frozen
@OverflowWrapping
internal func writeEndian<T>(buffer: Array<Byte>, value: UInt64, little: Bool): Int64 where T <: CType {
    let width = Int64(sizeOf<T>())
    if (buffer.size < width) {
        if (width == 1) {
            throw IllegalArgumentException("Buffer size is 0, need at least 1 byte.")
        }
        throw IndexOutOfBoundsException("Buffer size ${buffer.size} is too small, need at least ${width} bytes.")
    }
    var i = 0i64
    while (i < width) {
        let byteIndex = if (little) { i } else { width - 1 - i }
        buffer[i] = UInt8(value >> (byteIndex * 8))
        i++
    }
    return width
}

extend UInt64 <: BigEndianOrder<UInt64> & LittleEndianOrder<UInt64> & SwapEndianOrder<UInt64> {
    @Frozen
    @OverflowWrapping
    public func writeLittleEndian(buffer: Array<Byte>): Int64 {
        writeEndian<UInt64>(buffer, this, true)
    }

    @Frozen
    @OverflowWrapping
    public func writeBigEndian(buffer: Array<Byte>): Int64 {
        writeEndian<UInt64>(buffer, this, false)
    }

    @Frozen
    @OverflowWrapping
    public static func readBigEndian(buffer: Array<Byte>): UInt64 {
        readEndian<UInt64>(buffer, false)
    }

    @Frozen
    @OverflowWrapping
    public static func readLittleEndian(buffer: Array<Byte>): UInt64 {
        readEndian<UInt64>(buffer, true)
    }

    @Frozen
    @OverflowWrapping
    public func swapBytes(): UInt64 {
        return (this >> 56) |
            ((this >> 40) & 0x0000_0000_0000_FF00u64) |
            ((this >> 24) & 0x0000_0000_00FF_0000u64) |
            ((this >> 8) & 0x0000_0000_FF00_0000u64) |
            ((this << 8) & 0x0000_00FF_0000_0000u64) |
            ((this << 24) & 0x0000_FF00_0000_0000u64) |
            ((this << 40) & 0x00FF_0000_0000_0000u64) |
            (this << 56)
    }
}

extend Int64 <: BigEndianOrder<Int64> & LittleEndianOrder<Int64> & SwapEndianOrder<Int64> {
    @Frozen
    @OverflowWrapping
    public func writeLittleEndian(buffer: Array<Byte>): Int64 {
        UInt64(this).writeLittleEndian(buffer)
    }

    @Frozen
    @OverflowWrapping
    public func writeBigEndian(buffer: Array<Byte>): Int64 {
        UInt64(this).writeBigEndian(buffer)
    }

    @Frozen
    @OverflowWrapping
    public static func readBigEndian(buffer: Array<Byte>): Int64 {
        Int64(UInt64.readBigEndian(buffer))
    }

    @Frozen
    @OverflowWrapping
    public static func readLittleEndian(buffer: Array<Byte>): Int64 {
        Int64(UInt64.readLittleEndian(buffer))
    }

    @Frozen
    @OverflowWrapping
    public func swapBytes(): Int64 {
        var reversed = UInt64(this).swapBytes()
        return Int64(reversed)
    }
}

extend UInt32 <: BigEndianOrder<UInt32> & LittleEndianOrder<UInt32> & SwapEndianOrder<UInt32> {
    @Frozen
    @OverflowWrapping
    public func writeLittleEndian(buffer: Array<Byte>): Int64 {
        writeEndian<UInt32>(buffer, UInt64(this), true)
    }

    @Frozen
    @OverflowWrapping
    public func writeBigEndian(buffer: Array<Byte>): Int64 {
        writeEndian<UInt32>(buffer, UInt64(this), false)
    }

    @Frozen
    @OverflowWrapping
    public static func readBigEndian(buffer: Array<Byte>): UInt32 {
        UInt32(readEndian<UInt32>(buffer, false))
    }

    @Frozen
    @OverflowWrapping
    public static func readLittleEndian(buffer: Array<Byte>): UInt32 {
        UInt32(readEndian<UInt32>(buffer, true))
    }

    @Frozen
    @OverflowWrapping
    public func swapBytes(): UInt32 {
        return (this >> 24) |
            ((this >> 8) & 0x0000_FF00u32) |
            ((this << 8) & 0x00FF_0000u32) |
            (this << 24)
    }
}

extend Int32 <: BigEndianOrder<Int32> & LittleEndianOrder<Int32> & SwapEndianOrder<Int32> {
    @Frozen
    @OverflowWrapping
    public func writeLittleEndian(buffer: Array<Byte>): Int64 {
        UInt32(this).writeLittleEndian(buffer)
    }

    @Frozen
    @OverflowWrapping
    public func writeBigEndian(buffer: Array<Byte>): Int64 {
        UInt32(this).writeBigEndian(buffer)
    }

    @Frozen
    @OverflowWrapping
    public static func readBigEndian(buffer: Array<Byte>): Int32 {
        Int32(UInt32.readBigEndian(buffer))
    }

    @Frozen
    @OverflowWrapping
    public static func readLittleEndian(buffer: Array<Byte>): Int32 {
        Int32(UInt32.readLittleEndian(buffer))
    }

    @Frozen
    @OverflowWrapping
    public func swapBytes(): Int32 {
        var reversed = UInt32(this).swapBytes()
        return Int32(reversed)
    }
}

extend UInt16 <: BigEndianOrder<UInt16> & LittleEndianOrder<UInt16> & SwapEndianOrder<UInt16> {
    @Frozen
    @OverflowWrapping
    public func writeLittleEndian(buffer: Array<Byte>): Int64 {
        writeEndian<UInt16>(buffer, UInt64(this), true)
    }

    @Frozen
    @OverflowWrapping
    public func writeBigEndian(buffer: Array<Byte>): Int64 {
        writeEndian<UInt16>(buffer, UInt64(this), false)
    }

    @Frozen
    @OverflowWrapping
    public static func readBigEndian(buffer: Array<Byte>): UInt16 {
        UInt16(readEndian<UInt16>(buffer, false))
    }

    @Frozen
    @OverflowWrapping
    public static func readLittleEndian(buffer: Array<Byte>): UInt16 {
        UInt16(readEndian<UInt16>(buffer, true))
    }

    @Frozen
    @OverflowWrapping
    public func swapBytes(): UInt16 {
        return (this >> 8) | (this << 8)
    }
}

extend Int16 <: BigEndianOrder<Int16> & LittleEndianOrder<Int16> & SwapEndianOrder<Int16> {
    @Frozen
    @OverflowWrapping
    public func writeLittleEndian(buffer: Array<Byte>): Int64 {
        UInt16(this).writeLittleEndian(buffer)
    }

    @Frozen
    @OverflowWrapping
    public func writeBigEndian(buffer: Array<Byte>): Int64 {
        UInt16(this).writeBigEndian(buffer)
    }

    @Frozen
    @OverflowWrapping
    public static func readBigEndian(buffer: Array<Byte>): Int16 {
        Int16(UInt16.readBigEndian(buffer))
    }

    @Frozen
    @OverflowWrapping
    public static func readLittleEndian(buffer: Array<Byte>): Int16 {
        Int16(UInt16.readLittleEndian(buffer))
    }

    @Frozen
    @OverflowWrapping
    public func swapBytes(): Int16 {
        var reversed = UInt16(this).swapBytes()
        return Int16(reversed)
    }
}

extend UInt8 <: BigEndianOrder<UInt8> & LittleEndianOrder<UInt8> & SwapEndianOrder<UInt8> {
    @Frozen
    public func writeLittleEndian(buffer: Array<Byte>): Int64 {
        writeEndian<UInt8>(buffer, UInt64(this), true)
    }

    @Frozen
    public func writeBigEndian(buffer: Array<Byte>): Int64 {
        writeEndian<UInt8>(buffer, UInt64(this), false)
    }

    @Frozen
    public static func readBigEndian(buffer: Array<Byte>): UInt8 {
        UInt8(readEndian<UInt8>(buffer, false))
    }

    @Frozen
    public static func readLittleEndian(buffer: Array<Byte>): UInt8 {
        UInt8(readEndian<UInt8>(buffer, true))
    }

    @Frozen
    public func swapBytes(): UInt8 {
        this
    }
}

extend Int8 <: BigEndianOrder<Int8> & LittleEndianOrder<Int8> & SwapEndianOrder<Int8> {
    @Frozen
    @OverflowWrapping
    public func writeLittleEndian(buffer: Array<Byte>): Int64 {
        UInt8(this).writeLittleEndian(buffer)
    }

    @Frozen
    @OverflowWrapping
    public func writeBigEndian(buffer: Array<Byte>): Int64 {
        UInt8(this).writeBigEndian(buffer)
    }

    @Frozen
    @OverflowWrapping
    public static func readBigEndian(buffer: Array<Byte>): Int8 {
        Int8(UInt8.readBigEndian(buffer))
    }

    @Frozen
    @OverflowWrapping
    public static func readLittleEndian(buffer: Array<Byte>): Int8 {
        Int8(UInt8.readLittleEndian(buffer))
    }

    @Frozen
    public func swapBytes(): Int8 {
        this
    }
}

extend Float64 <: BigEndianOrder<Float64> & LittleEndianOrder<Float64> {
    @Frozen
    public func writeLittleEndian(buffer: Array<Byte>): Int64 {
        let bits = this.toBits()
        bits.writeLittleEndian(buffer)
    }

    @Frozen
    public func writeBigEndian(buffer: Array<Byte>): Int64 {
        let bits = this.toBits()
        bits.writeBigEndian(buffer)
    }

    @Frozen
    public static func readBigEndian(buffer: Array<Byte>): Float64 {
        let bits = UInt64.readBigEndian(buffer)
        return Float64.fromBits(bits)
    }

    @Frozen
    public static func readLittleEndian(buffer: Array<Byte>): Float64 {
        let bits = UInt64.readLittleEndian(buffer)
        return Float64.fromBits(bits)
    }
}

extend Float32 <: BigEndianOrder<Float32> & LittleEndianOrder<Float32> {
    @Frozen
    public func writeLittleEndian(buffer: Array<Byte>): Int64 {
        let bits = this.toBits()
        bits.writeLittleEndian(buffer)
    }

    @Frozen
    public func writeBigEndian(buffer: Array<Byte>): Int64 {
        let bits = this.toBits()
        bits.writeBigEndian(buffer)
    }

    @Frozen
    public static func readBigEndian(buffer: Array<Byte>): Float32 {
        let bits = UInt32.readBigEndian(buffer)
        return Float32.fromBits(bits)
    }

    @Frozen
    public static func readLittleEndian(buffer: Array<Byte>): Float32 {
        let bits = UInt32.readLittleEndian(buffer)
        return Float32.fromBits(bits)
    }
}

extend Float16 <: BigEndianOrder<Float16> & LittleEndianOrder<Float16> {
    @Frozen
    public func writeLittleEndian(buffer: Array<Byte>): Int64 {
        let bits = this.toBits()
        bits.writeLittleEndian(buffer)
    }

    @Frozen
    public func writeBigEndian(buffer: Array<Byte>): Int64 {
        let bits = this.toBits()
        bits.writeBigEndian(buffer)
    }

    @Frozen
    public static func readBigEndian(buffer: Array<Byte>): Float16 {
        let bits = UInt16.readBigEndian(buffer)
        return Float16.fromBits(bits)
    }

    @Frozen
    public static func readLittleEndian(buffer: Array<Byte>): Float16 {
        let bits = UInt16.readLittleEndian(buffer)
        return Float16.fromBits(bits)
    }
}

extend Bool <: BigEndianOrder<Bool> & LittleEndianOrder<Bool> {
    @Frozen
    public func writeLittleEndian(buffer: Array<Byte>): Int64 {
        let byte: UInt8 = if (this) { 1 } else { 0 }
        byte.writeLittleEndian(buffer)
    }

    @Frozen
    public func writeBigEndian(buffer: Array<Byte>): Int64 {
        let byte: UInt8 = if (this) { 1 } else { 0 }
        byte.writeBigEndian(buffer)
    }

    @Frozen
    public static func readBigEndian(buffer: Array<Byte>): Bool {
        UInt8.readBigEndian(buffer) != 0
    }

    @Frozen
    public static func readLittleEndian(buffer: Array<Byte>): Bool {
        UInt8.readLittleEndian(buffer) != 0
    }
}
