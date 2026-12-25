/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

package std.core

public interface Hashable {
    func hashCode(): Int64
    @When[local_mode_api == "on"]
    func hashCode(this @local?): Int64 {
        throw UnimplementedException("Current Type does not implement 'hashCode' method for its @local? instance")
    }
    @When[local_mode_api == "on"]
    func hashCode(this @local!): Int64 {
        throw UnimplementedException("Current Type does not implement 'hashCode' method for its @local! instance")
    }
}

/**
 * The hashcode is defined as: 3 for Ordering.GT, 2 for Ordering.EQ, 1 for Ordering.LT
 */
extend Ordering <: Hashable {
    @Frozen
    public func hashCode(): Int64 {
        match (this) {
            case Ordering.GT => return 3
            case Ordering.LT => return 1
            case _ => return 2
        }
    }
    @Frozen
    @When[local_mode_api == "on"]
    public func hashCode(this @local?): Int64 {
        match (this) {
            case Ordering.GT => return 3
            case Ordering.LT => return 1
            case _ => return 2
        }
    }
    @Frozen
    @When[local_mode_api == "on"]
    public func hashCode(this @local!): Int64 {
        match (this) {
            case Ordering.GT => return 3
            case Ordering.LT => return 1
            case _ => return 2
        }
    }
}

extend Unit <: Hashable {
    @Frozen
    public func hashCode(): Int64 {
        return 0
    }
    @Frozen
    @When[local_mode_api == "on"]
    public func hashCode(this @local?): Int64 {
        return 0
    }
    @Frozen
    @When[local_mode_api == "on"]
    public func hashCode(this @local!): Int64 {
        return 0
    }
}

extend Bool <: Hashable {
    @Frozen
    public func hashCode(): Int64 {
        if (this) {
            return 1
        }
        return 0
    }
    @Frozen
    @When[local_mode_api == "on"]
    public func hashCode(this @local?): Int64 {
        if (this) {
            return 1
        }
        return 0
    }
    @Frozen
    @When[local_mode_api == "on"]
    public func hashCode(this @local!): Int64 {
        if (this) {
            return 1
        }
        return 0
    }
}

extend Rune <: Hashable {
    @Frozen
    public func hashCode(): Int64 {
        return Int64(UInt32(this))
    }
    @Frozen
    @When[local_mode_api == "on"]
    public func hashCode(this @local?): Int64 {
        return Int64(UInt32(this))
    }
    @Frozen
    @When[local_mode_api == "on"]
    public func hashCode(this @local!): Int64 {
        return Int64(UInt32(this))
    }
}

@Frozen
@OverflowWrapping
func i32tof32(num: Int32): Float32 {
    return Float32.fromBits(UInt32(num))
}

@Frozen
@OverflowWrapping
func f32toi32(num: Float32): Int32 {
    return Int32(num.toBits())
}

@Frozen
@OverflowWrapping
func i64tof64(num: Int64): Float64 {
    return Float64.fromBits(UInt64(num))
}

@Frozen
@OverflowWrapping
func f642i64(num: Float64): Int64 {
    return Int64(num.toBits())
}

extend IntNative <: Hashable {
    @Frozen
    @OverflowWrapping
    public func hashCode(): Int64 {
        return Int64(this)
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public func hashCode(this @local?): Int64 {
        return Int64(this)
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public func hashCode(this @local!): Int64 {
        return Int64(this)
    }

    public static prop Max: IntNative {
        get() {
            IntNative(UIntNative.Max >> 1)
        }
    }
    public static prop Min: IntNative {
        get() {
            !IntNative.Max
        }
    }
}

extend Int64 <: Hashable {
    @Frozen
    public func hashCode(): Int64 {
        return this
    }
    @Frozen
    @When[local_mode_api == "on"]
    public func hashCode(this @local?): Int64 {
        return Int64(this)
    }
    @Frozen
    @When[local_mode_api == "on"]
    public func hashCode(this @local!): Int64 {
        return Int64(this)
    }

    public static prop Max: Int64 {
        get() {
            0x7FFF_FFFF_FFFF_FFFF
        }
    }

    public static prop Min: Int64 {
        get() {
            -0x8000_0000_0000_0000
        }
    }
}

extend Int32 <: Hashable {
    @Frozen
    public func hashCode(): Int64 {
        return Int64(this)
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public func hashCode(this @local?): Int64 {
        return Int64(this)
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public func hashCode(this @local!): Int64 {
        return Int64(this)
    }

    public static prop Max: Int32 {
        get() {
            0x7FFF_FFFF
        }
    }

    public static prop Min: Int32 {
        get() {
            -0x8000_0000
        }
    }
}

extend Int16 <: Hashable {
    @Frozen
    public func hashCode(): Int64 {
        return Int64(this)
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public func hashCode(this @local?): Int64 {
        return Int64(this)
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public func hashCode(this @local!): Int64 {
        return Int64(this)
    }

    public static prop Max: Int16 {
        get() {
            0x7FFF
        }
    }

    public static prop Min: Int16 {
        get() {
            -0x8000
        }
    }
}

extend Int8 <: Hashable {
    @Frozen
    public func hashCode(): Int64 {
        return Int64(this)
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public func hashCode(this @local?): Int64 {
        return Int64(this)
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public func hashCode(this @local!): Int64 {
        return Int64(this)
    }

    public static prop Max: Int8 {
        get() {
            0x7F
        }
    }

    public static prop Min: Int8 {
        get() {
            -0x80
        }
    }
}

extend UIntNative <: Hashable {
    @Frozen
    @OverflowWrapping
    public func hashCode(): Int64 {
        return Int64(this)
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public func hashCode(this @local?): Int64 {
        return Int64(this)
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public func hashCode(this @local!): Int64 {
        return Int64(this)
    }

    public static prop Max: UIntNative {
        get() {
            !UIntNative(0)
        }
    }

    public static prop Min: UIntNative {
        get() {
            !UIntNative.Max
        }
    }
}

extend UInt64 <: Hashable {
    @Frozen
    @OverflowWrapping
    public func hashCode(): Int64 {
        return Int64(this)
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public func hashCode(this @local?): Int64 {
        return Int64(this)
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public func hashCode(this @local!): Int64 {
        return Int64(this)
    }

    public static prop Max: UInt64 {
        get() {
            0xFFFF_FFFF_FFFF_FFFF
        }
    }

    public static prop Min: UInt64 {
        get() {
            0x0
        }
    }
}

extend UInt32 <: Hashable {
    @Frozen
    public func hashCode(): Int64 {
        return Int64(this)
    }
    @Frozen
    @When[local_mode_api == "on"]
    public func hashCode(this @local?): Int64 {
        return Int64(this)
    }
    @Frozen
    @When[local_mode_api == "on"]
    public func hashCode(this @local!): Int64 {
        return Int64(this)
    }

    public static prop Max: UInt32 {
        get() {
            0xFFFF_FFFF
        }
    }

    public static prop Min: UInt32 {
        get() {
            0x0
        }
    }
}

extend UInt16 <: Hashable {
    @Frozen
    public func hashCode(): Int64 {
        return Int64(this)
    }
    @Frozen
    @When[local_mode_api == "on"]
    public func hashCode(this @local?): Int64 {
        return Int64(this)
    }
    @Frozen
    @When[local_mode_api == "on"]
    public func hashCode(this @local!): Int64 {
        return Int64(this)
    }

    public static prop Max: UInt16 {
        get() {
            0xFFFF
        }
    }

    public static prop Min: UInt16 {
        get() {
            0x0
        }
    }
}

extend UInt8 <: Hashable {
    @Frozen
    public func hashCode(): Int64 {
        return Int64(this)
    }
    @Frozen
    @When[local_mode_api == "on"]
    public func hashCode(this @local?): Int64 {
        return Int64(this)
    }
    @Frozen
    @When[local_mode_api == "on"]
    public func hashCode(this @local!): Int64 {
        return Int64(this)
    }

    public static prop Max: UInt8 {
        get() {
            0xFF
        }
    }

    public static prop Min: UInt8 {
        get() {
            0x0
        }
    }
}

extend Float64 <: Hashable {
    @Frozen
    @OverflowWrapping
    public func hashCode(): Int64 {
        let i = if (this == 0.0f64) {
            0
        } else {
            Int64(this.toBits())
        }
        return wyrand(i)
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public func hashCode(this @local?): Int64 {
        let v = Float64(this)
        let i = if (v == 0.0f64) {
            0
        } else {
            Int64(v.toBits())
        }
        return wyrand(i)
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public func hashCode(this @local!): Int64 {
        let v = Float64(this)
        let i = if (v == 0.0f64) {
            0
        } else {
            Int64(v.toBits())
        }
        return wyrand(i)
    }

    @Frozen
    public static prop NaN: Float64 {
        get() {
            Float64.fromBits(0x7FF8_0000_0000_0000u64)
        }
    }

    @Frozen
    public static prop Inf: Float64 {
        get() {
            Float64.fromBits(0x7FF0_0000_0000_0000u64)
        }
    }

    @Frozen
    public static prop Max: Float64 {
        get() {
            Float64.fromBits(0x7FEF_FFFF_FFFF_FFFFu64)
        }
    }

    @Frozen
    public static prop Min: Float64 {
        get() {
            Float64.fromBits(0xFFEF_FFFF_FFFF_FFFFu64)
        }
    }

    @Frozen
    public static prop MinDenormal: Float64 {
        get() {
            Float64.fromBits(0x0000_0000_0000_0001u64)
        }
    }

    @Frozen
    public static prop MinNormal: Float64 {
        get() {
            Float64.fromBits(0x0010_0000_0000_0000u64)
        }
    }

    /**
     * If the value of @p Float64 is Positive Infinity or Negative Infinity,
     * true is returned. Otherwise, false is returned.
     *
     * @return true if @p Float64 is Positive Infinity or Negative Infinity.
     *
     * @since 0.17.4
     */
    @Frozen
    public func isInf(): Bool {
        return (this.toBits() & 0x7FFF_FFFF_FFFF_FFFFu64) == 0x7FF0_0000_0000_0000u64
    }

    /**
     * If the value of @p Float64 is nan, true is returned. Otherwise, false is returned.
     *
     * @return true if @p Float64 is nan.
     *
     * @since 0.17.4
     */
    @Frozen
    public func isNaN(): Bool {
        return this != this
    }

    /**
     * If the value of @p Float64 is a normal floating-point number,
     * true is returned. Otherwise, false is returned.
     *
     * @return true if @p Float64 is a normal floating-point number.
     *
     * @since 0.17.4
     */
    @Frozen
    public func isNormal(): Bool {
        let exp: UInt64 = (this.toBits() >> 52) & 0x7FFu64
        return exp != 0u64 && exp != 0x7FFu64
    }

    public static func max(a: Float64, b: Float64, others: Array<Float64>): Float64 {
        if (a.isNaN() || b.isNaN()) {
            return Float64.NaN
        }
        var max: Float64 = if (a > b) {
            a
        } else {
            b
        }
        if (others.size == 0) {
            return max
        }
        for (f in others) {
            if (f.isNaN()) {
                return Float64.NaN
            }
            if (max < f) {
                max = f
            }
        }
        return max
    }

    public static func min(a: Float64, b: Float64, others: Array<Float64>): Float64 {
        if (a.isNaN() || b.isNaN()) {
            return Float64.NaN
        }
        var min: Float64 = if (a < b) {
            a
        } else {
            b
        }
        if (others.size == 0) {
            return min
        }
        for (f in others) {
            if (f.isNaN()) {
                return Float64.NaN
            }
            if (min > f) {
                min = f
            }
        }
        return min
    }
}

extend Float32 <: Hashable {
    @Frozen
    @OverflowWrapping
    public func hashCode(): Int64 {
        let i = if (this == 0.0f32) {
            0
        } else {
            Int64(Int32(this.toBits()))
        }
        return wyrand(i)
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public func hashCode(this @local?): Int64 {
        let v = Float32(this)
        let i = if (v == 0.0f32) {
            0
        } else {
            Int64(Int32(v.toBits()))
        }
        return wyrand(i)
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public func hashCode(this @local!): Int64 {
        let v = Float32(this)
        let i = if (v == 0.0f32) {
            0
        } else {
            Int64(Int32(v.toBits()))
        }
        return wyrand(i)
    }

    @Frozen
    public static prop NaN: Float32 {
        get() {
            Float32.fromBits(0x7FC0_0000u32)
        }
    }

    @Frozen
    public static prop Inf: Float32 {
        get() {
            Float32.fromBits(0x7F80_0000u32)
        }
    }

    @Frozen
    public static prop Max: Float32 {
        get() {
            Float32.fromBits(0x7F7F_FFFFu32)
        }
    }

    @Frozen
    public static prop Min: Float32 {
        get() {
            Float32.fromBits(0xFF7F_FFFFu32)
        }
    }

    @Frozen
    public static prop MinDenormal: Float32 {
        get() {
            Float32.fromBits(0x0000_0001u32)
        }
    }

    @Frozen
    public static prop MinNormal: Float32 {
        get() {
            Float32.fromBits(0x0080_0000u32)
        }
    }

    /**
     * If the value of @p Float32 is Positive Infinity or Negative Infinity,
     * true is returned. Otherwise, false is returned.
     *
     * @return true if @p Float32 is Positive Infinity or Negative Infinity.
     *
     * @since 0.17.4
     */
    @Frozen
    public func isInf(): Bool {
        return (this.toBits() & 0x7FFF_FFFFu32) == 0x7F80_0000u32
    }

    /**
     * If the value of @p Float32 is nan, true is returned. Otherwise, false is returned.
     *
     * @return true if @p Float32 is nan.
     *
     * @since 0.17.4
     */
    @Frozen
    public func isNaN(): Bool {
        return this != this
    }

    /**
     * If the value of @p Float32 is a normal floating-point number,
     * true is returned. Otherwise, false is returned.
     *
     * @return true if @p Float32 is a normal floating-point number.
     *
     * @since 0.17.4
     */
    @Frozen
    public func isNormal(): Bool {
        let exp: UInt32 = (this.toBits() >> 23) & 0xFFu32
        return exp != 0u32 && exp != 0xFFu32
    }

    public static func max(a: Float32, b: Float32, others: Array<Float32>): Float32 {
        if (a.isNaN() || b.isNaN()) {
            return Float32.NaN
        }
        var max: Float32 = if (a > b) {
            a
        } else {
            b
        }
        if (others.size == 0) {
            return max
        }
        for (f in others) {
            if (f.isNaN()) {
                return Float32.NaN
            }
            if (max < f) {
                max = f
            }
        }
        return max
    }

    public static func min(a: Float32, b: Float32, others: Array<Float32>): Float32 {
        if (a.isNaN() || b.isNaN()) {
            return Float32.NaN
        }
        var min: Float32 = if (a < b) {
            a
        } else {
            b
        }
        if (others.size == 0) {
            return min
        }
        for (f in others) {
            if (f.isNaN()) {
                return Float32.NaN
            }
            if (min > f) {
                min = f
            }
        }
        return min
    }
}

@Frozen
@OverflowWrapping
func float16BitsToHashSeed(rawBits: UInt16): Int64 {
    let b16 = UInt32(rawBits)
    let mag = b16 & 0x7FFFu32
    if (mag == 0u32) {
        return 0
    }
    let sign = (b16 & 0x8000u32) << 16
    let exp = (b16 >> 10) & 0x1Fu32
    let mant = b16 & 0x03FFu32
    let b32: UInt32 = if (exp == 0u32) {
        var m = mant
        var e: UInt32 = 113u32
        while ((m & 0x0400u32) == 0u32) {
            m <<= 1
            e -= 1u32
        }
        sign | (e << 23) | ((m & 0x03FFu32) << 13)
    } else if (exp == 0x1Fu32) {
        sign | 0x7F80_0000u32 | (mant << 13)
    } else {
        sign | ((exp + 112u32) << 23) | (mant << 13)
    }
    return Int64(Int32(b32))
}

extend Float16 <: Hashable {
    @Frozen
    @OverflowWrapping
    public func hashCode(): Int64 {
        return wyrand(float16BitsToHashSeed(this.toBits()))
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public func hashCode(this @local?): Int64 {
        return wyrand(float16BitsToHashSeed(Float16(this).toBits()))
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public func hashCode(this @local!): Int64 {
        return wyrand(float16BitsToHashSeed(Float16(this).toBits()))
    }

    @Frozen
    public static prop NaN: Float16 {
        get() {
            Float16.fromBits(0x7E00u16)
        }
    }

    @Frozen
    public static prop Inf: Float16 {
        get() {
            Float16.fromBits(0x7C00u16)
        }
    }

    @Frozen
    public static prop Max: Float16 {
        get() {
            Float16.fromBits(0x7BFFu16)
        }
    }

    @Frozen
    public static prop Min: Float16 {
        get() {
            Float16.fromBits(0xFBFFu16)
        }
    }

    @Frozen
    public static prop MinDenormal: Float16 {
        get() {
            Float16.fromBits(0x0001u16)
        }
    }

    @Frozen
    public static prop MinNormal: Float16 {
        get() {
            Float16.fromBits(0x0400u16)
        }
    }

    /**
     * If the value of @p Float16 is Positive Infinity or Negative Infinity,
     * true is returned. Otherwise, false is returned.
     *
     * @return true if @p Float16 is Positive Infinity or Negative Infinity.
     *
     * @since 0.17.4
     */
    @Frozen
    public func isInf(): Bool {
        return (this.toBits() & 0x7FFFu16) == 0x7C00u16
    }

    /**
     * If the value of Float16 is nan, true is returned. Otherwise, false is returned.
     *
     * @return true if @p Float16 is nan.
     *
     * @since 0.17.4
     */
    @Frozen
    public func isNaN(): Bool {
        return (this.toBits() & 0x7FFFu16) > 0x7C00u16
    }

    /**
     * If the value of @p Float16 is a normal floating-point number,
     * true is returned. Otherwise, false is returned.
     *
     * @return true if @p Float16 is a normal floating-point number.
     *
     * @since 0.17.4
     */
    public func isNormal(): Bool {
        if (this == Float16(0)) {
            return false
        }
        if (this != this) {
            return false
        }
        if (this.isInf()) {
            return false
        }
        return true
    }

    public static func max(a: Float16, b: Float16, others: Array<Float16>): Float16 {
        if (a.isNaN() || b.isNaN()) {
            return Float16.NaN
        }
        var max: Float16 = if (a > b) {
            a
        } else {
            b
        }
        if (others.size == 0) {
            return max
        }
        for (f in others) {
            if (f.isNaN()) {
                return Float16.NaN
            }
            if (max < f) {
                max = f
            }
        }
        return max
    }

    public static func min(a: Float16, b: Float16, others: Array<Float16>): Float16 {
        if (a.isNaN() || b.isNaN()) {
            return Float16.NaN
        }
        var min: Float16 = if (a < b) {
            a
        } else {
            b
        }
        if (others.size == 0) {
            return min
        }
        for (f in others) {
            if (f.isNaN()) {
                return Float16.NaN
            }
            if (min > f) {
                min = f
            }
        }
        return min
    }
}

extend<T> Range<T> <: Hashable where T <: Hashable & Countable<T> & Comparable<T> & Equatable<T> {
    public func hashCode(): Int64 {
        var dfh: DefaultHasher = DefaultHasher()
        dfh.write(start.hashCode())
        dfh.write(end.hashCode())
        dfh.write(step.hashCode())
        dfh.write(isClosed.hashCode())
        return dfh.finish()
    }

    @When[local_mode_api == "on"]
    public func hashCode(this @local?): Int64 {
        var dfh: DefaultHasher = DefaultHasher()
        dfh.write(start.hashCode())
        dfh.write(end.hashCode())
        dfh.write(step.hashCode())
        dfh.write(isClosed.hashCode())
        return dfh.finish()
    }
    @When[local_mode_api == "on"]
    public func hashCode(this @local!): Int64 {
        let startQ: T @local? = start
        let endQ: T @local? = end
        var dfh: DefaultHasher = DefaultHasher()
        dfh.write(startQ.hashCode())
        dfh.write(endQ.hashCode())
        dfh.write(step.hashCode())
        dfh.write(isClosed.hashCode())
        return dfh.finish()
    }
}

public interface Hasher {
    func finish(): Int64
    mut func reset(): Unit
    mut func write(value: Bool): Unit
    mut func write(value: Rune): Unit
    mut func write(value: Int8): Unit
    mut func write(value: Int16): Unit
    mut func write(value: Int32): Unit
    mut func write(value: Int64): Unit
    mut func write(value: UInt8): Unit
    mut func write(value: UInt16): Unit
    mut func write(value: UInt32): Unit
    mut func write(value: UInt64): Unit
    mut func write(value: Float16): Unit
    mut func write(value: Float32): Unit
    mut func write(value: Float64): Unit
    mut func write(value: String): Unit
}

public struct DefaultHasher <: Hasher {
    private var res: Int64 = 0

    @Frozen
    public func finish(): Int64 {
        return res
    }

    @Frozen
    public mut func reset(): Unit {
        res = 0
    }

    @Frozen
    public mut func write(value: Bool): Unit {
        res = hashCombine(res, value.hashCode())
    }

    @Frozen
    public mut func write(value: Rune): Unit {
        res = hashCombine(res, value.hashCode())
    }

    @Frozen
    public mut func write(value: Int8): Unit {
        res = hashCombine(res, value.hashCode())
    }

    @Frozen
    public mut func write(value: Int16): Unit {
        res = hashCombine(res, value.hashCode())
    }

    @Frozen
    public mut func write(value: Int32): Unit {
        res = hashCombine(res, value.hashCode())
    }

    @Frozen
    public mut func write(value: Int64): Unit {
        res = hashCombine(res, value.hashCode())
    }

    @Frozen
    public mut func write(value: UInt8): Unit {
        res = hashCombine(res, value.hashCode())
    }

    @Frozen
    public mut func write(value: UInt16): Unit {
        res = hashCombine(res, value.hashCode())
    }

    @Frozen
    public mut func write(value: UInt32): Unit {
        res = hashCombine(res, value.hashCode())
    }

    @Frozen
    public mut func write(value: UInt64): Unit {
        res = hashCombine(res, value.hashCode())
    }

    @Frozen
    public mut func write(value: Float16): Unit {
        res = hashCombine(res, value.hashCode())
    }

    @Frozen
    public mut func write(value: Float32): Unit {
        res = hashCombine(res, value.hashCode())
    }

    @Frozen
    public mut func write(value: Float64): Unit {
        res = hashCombine(res, value.hashCode())
    }

    @Frozen
    public mut func write(value: String): Unit {
        res = hashCombine(res, value.hashCode())
    }

    /*
     * widely-used hash algorithm combining two numbers from C++ boost:
     * seed ^= hasher(v) + 0x9e3779b9 + (seed<<6) + (seed>>2)
     */
    @Frozen
    @OverflowWrapping
    private func hashCombine(seed: Int64, hashV: Int64): Int64 {
        let a: Int64 = -7046029254386353131 // 0x9e3779b97f4a7c15
        return seed ^ (hashV + a + (seed << 6) + (seed >> 2))
    }

    @Frozen
    public init(res!: Int64 = 0) {
        this.res = res
    }
}

/**
 * @brief cangjie version of wyRand & wyHash
 *
 * wyRand is a fast pseudo-random function, It can eliminate the performance loss caused by bad hashes.
 *
 * @param seed The seed to generate a 64-bit random number
 */
const SECRET0 = 0xa0761d6478bd642fu64
const SECRET1 = 0xe7037ed1a0b428dbu64
const SECRET2 = 0x8ebc6af09c88c6e3u64
const SECRET3 = 0x589965cc75374cc3u64
const WYHASH_SEED0 = 0x1ff5c2923a788d2cu64 // mix(SECRET0, SECRET1)

@Frozen
@OverflowWrapping
func wyrand(seed: Int64) {
    let v: UInt64 = UInt64(seed) + SECRET0
    return Int64(mix(v, v ^ SECRET1))
}

@Frozen
@OverflowWrapping
func wyread4(arr: RawArray<UInt8>, offset: Int64): UInt64 {
    let w: UInt32 = (UInt32(arrayGetUnchecked<UInt8>(arr, offset)) << 24) |
        (UInt32(arrayGetUnchecked<UInt8>(arr, offset + 1)) << 16) |
        (UInt32(arrayGetUnchecked<UInt8>(arr, offset + 2)) << 8) |
        UInt32(arrayGetUnchecked<UInt8>(arr, offset + 3))
    return UInt64(w)
}

@Frozen
@OverflowWrapping
func wyread8(arr: RawArray<UInt8>, offset: Int64): UInt64 {
    return (UInt64(arrayGetUnchecked<UInt8>(arr, offset)) << 56) |
        (UInt64(arrayGetUnchecked<UInt8>(arr, offset + 1)) << 48) |
        (UInt64(arrayGetUnchecked<UInt8>(arr, offset + 2)) << 40) |
        (UInt64(arrayGetUnchecked<UInt8>(arr, offset + 3)) << 32) |
        (UInt64(arrayGetUnchecked<UInt8>(arr, offset + 4)) << 24) |
        (UInt64(arrayGetUnchecked<UInt8>(arr, offset + 5)) << 16) |
        (UInt64(arrayGetUnchecked<UInt8>(arr, offset + 6)) << 8) |
        UInt64(arrayGetUnchecked<UInt8>(arr, offset + 7))
}

@Frozen
@OverflowWrapping
@When[local_mode_api == "on"]
func wyread4(arr: RawArray<UInt8> @local?, offset: Int64): UInt64 {
    let w: UInt32 = (UInt32(arrayGetUnchecked<UInt8>(arr, offset)) << 24) |
        (UInt32(arrayGetUnchecked<UInt8>(arr, offset + 1)) << 16) |
        (UInt32(arrayGetUnchecked<UInt8>(arr, offset + 2)) << 8) |
        UInt32(arrayGetUnchecked<UInt8>(arr, offset + 3))
    return UInt64(w)
}

@Frozen
@OverflowWrapping
@When[local_mode_api == "on"]
func wyread8(arr: RawArray<UInt8> @local?, offset: Int64): UInt64 {
    return (UInt64(arrayGetUnchecked<UInt8>(arr, offset)) << 56) |
        (UInt64(arrayGetUnchecked<UInt8>(arr, offset + 1)) << 48) |
        (UInt64(arrayGetUnchecked<UInt8>(arr, offset + 2)) << 40) |
        (UInt64(arrayGetUnchecked<UInt8>(arr, offset + 3)) << 32) |
        (UInt64(arrayGetUnchecked<UInt8>(arr, offset + 4)) << 24) |
        (UInt64(arrayGetUnchecked<UInt8>(arr, offset + 5)) << 16) |
        (UInt64(arrayGetUnchecked<UInt8>(arr, offset + 6)) << 8) |
        UInt64(arrayGetUnchecked<UInt8>(arr, offset + 7))
}

@OverflowWrapping
func wyhash(arr: RawArray<UInt8>, start: Int64, size: Int64, see: UInt64): UInt64 {
    var seed = if (see == 0u64) {
        WYHASH_SEED0
    } else {
        see ^ mix(see ^ SECRET0, SECRET1)
    }
    if (size <= 16) {
        if (size >= 8) {
            let a = wyread8(arr, start)
            let b = wyread8(arr, start + size - 8)
            return mix(a ^ SECRET1 ^ SECRET0 ^ UInt64(size), b ^ seed ^ SECRET1)
        }
        if (size >= 4) {
            let a = wyread4(arr, start)
            let b = if (size == 4) { a } else { wyread4(arr, start + size - 4) }
            return mix(a ^ SECRET1 ^ SECRET0 ^ UInt64(size), b ^ seed ^ SECRET1)
        }
        if (size == 0) {
            return seed
        }
        let a = (UInt64(arrayGetUnchecked<UInt8>(arr, start)) << 16) |
            (UInt64(arrayGetUnchecked<UInt8>(arr, start + (size >> 1))) << 8) |
            UInt64(arrayGetUnchecked<UInt8>(arr, start + size - 1))
        return mix(a ^ SECRET1 ^ SECRET0 ^ UInt64(size), seed ^ SECRET1)
    }
    let end = start + size
    var offset = start
    var remaining = size
    if (remaining > 48) {
        var seed1 = seed
        var seed2 = seed
        do {
            seed = mix(wyread8(arr, offset) ^ SECRET1, wyread8(arr, offset + 8) ^ seed)
            seed1 = mix(wyread8(arr, offset + 16) ^ SECRET2, wyread8(arr, offset + 24) ^ seed1)
            seed2 = mix(wyread8(arr, offset + 32) ^ SECRET3, wyread8(arr, offset + 40) ^ seed2)
            offset += 48
            remaining -= 48
        } while (remaining > 48)
        seed = seed ^ seed1 ^ seed2
    }
    while (remaining > 16) {
        seed = mix(wyread8(arr, offset) ^ SECRET1, wyread8(arr, offset + 8) ^ seed)
        offset += 16
        remaining -= 16
    }
    let a = wyread8(arr, end - 16)
    let b = wyread8(arr, end - 8)
    return mix(a ^ SECRET1 ^ SECRET0 ^ UInt64(size), b ^ seed ^ SECRET1)
}

@OverflowWrapping
@When[local_mode_api == "on"]
func wyhash(arr: RawArray<UInt8> @local?, start: Int64, size: Int64, see: UInt64): UInt64 {
    var seed = if (see == 0u64) {
        WYHASH_SEED0
    } else {
        see ^ mix(see ^ SECRET0, SECRET1)
    }
    if (size <= 16) {
        if (size >= 8) {
            let a = wyread8(arr, start)
            let b = wyread8(arr, start + size - 8)
            return mix(a ^ SECRET1 ^ SECRET0 ^ UInt64(size), b ^ seed ^ SECRET1)
        }
        if (size >= 4) {
            let a = wyread4(arr, start)
            let b = if (size == 4) { a } else { wyread4(arr, start + size - 4) }
            return mix(a ^ SECRET1 ^ SECRET0 ^ UInt64(size), b ^ seed ^ SECRET1)
        }
        if (size == 0) {
            return seed
        }
        let a = (UInt64(arrayGetUnchecked<UInt8>(arr, start)) << 16) |
            (UInt64(arrayGetUnchecked<UInt8>(arr, start + (size >> 1))) << 8) |
            UInt64(arrayGetUnchecked<UInt8>(arr, start + size - 1))
        return mix(a ^ SECRET1 ^ SECRET0 ^ UInt64(size), seed ^ SECRET1)
    }
    let end = start + size
    var offset = start
    var remaining = size
    if (remaining > 48) {
        var seed1 = seed
        var seed2 = seed
        do {
            seed = mix(wyread8(arr, offset) ^ SECRET1, wyread8(arr, offset + 8) ^ seed)
            seed1 = mix(wyread8(arr, offset + 16) ^ SECRET2, wyread8(arr, offset + 24) ^ seed1)
            seed2 = mix(wyread8(arr, offset + 32) ^ SECRET3, wyread8(arr, offset + 40) ^ seed2)
            offset += 48
            remaining -= 48
        } while (remaining > 48)
        seed = seed ^ seed1 ^ seed2
    }
    while (remaining > 16) {
        seed = mix(wyread8(arr, offset) ^ SECRET1, wyread8(arr, offset + 8) ^ seed)
        offset += 16
        remaining -= 16
    }
    let a = wyread8(arr, end - 16)
    let b = wyread8(arr, end - 8)
    return mix(a ^ SECRET1 ^ SECRET0 ^ UInt64(size), b ^ seed ^ SECRET1)
}

@Frozen
@OverflowWrapping
func mix(A: UInt64, B: UInt64) {
    let ha: UInt64 = A >> 32
    let hb: UInt64 = B >> 32
    let la: UInt64 = UInt64(UInt32(A))
    let lb: UInt64 = UInt64(UInt32(B))
    let rh = ha * hb
    let rm0 = ha * lb
    let rm1 = hb * la
    let rl = la * lb
    let t = rl + (rm0 << 32)
    var c: UInt64 = if (t < rl) {
        1
    } else {
        0
    }
    let lo = t + (rm1 << 32)
    c += if (lo < t) {
        1
    } else {
        0
    }
    let hi = rh + (rm0 >> 32) + (rm1 >> 32) + c
    return lo ^ hi
}
