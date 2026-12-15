/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

package std.random

import std.math.*

@When[arch == "x86_64" || arch == "aarch64" || arch == "arm"]
@FastNative
foreign func CJ_RANDOM_NanoNow(): Int64

@When[arch == "x86_64" || arch == "aarch64" || arch == "arm"]
@OverflowWrapping
func getSeed(): UInt64 {
    UInt64(unsafe { CJ_RANDOM_NanoNow() })
}

@When[arch != "x86_64" && arch != "aarch64" && arch != "arm"]
foreign func CJ_RANDOM_GetSeed(seed: CPointer<UInt64>): Int32

@When[arch != "x86_64" && arch != "aarch64" && arch != "arm"]
func getSeed(): UInt64 {
    var seed: UInt64 = 0
    if (unsafe { CJ_RANDOM_GetSeed(inout seed) } != 0) {
        throw IllegalStateException("Failed to obtain host randomness.")
    }
    return seed
}

/**
 * Random class used for random manipulations.
 * @since 0.16.5
 */
public class Random {
    /* Period parameters */
    private static const N: Int64 = 0x138
    private static const M: Int64 = 0x9C
    private static const MATRIX: UInt64 = 0xB5026F5AA96619E9
    private static const UPPER_MASK: UInt64 = 0xffffffff80000000
    private static const LOWER_MASK: UInt64 = 0x7fffffff

    /* Tempering parameters */
    private static const TEMPERING_MASK_A: UInt64 = 0x5555555555555555
    private static const TEMPERING_MASK_B: UInt64 = 0x71D67FFFEDA60000
    private static const TEMPERING_MASK_C: UInt64 = 0xFFF7EEE000000000

    // [0..N-1]: pre-tempered output cache; [N..2N-1]: raw MT19937 state.
    private let mt: Array<UInt64>
    private var mti: Int64
    private var nextGaussian: Option<Float64>
    private var _seed: UInt64

    /**
     * Create a new Random object.
     *
     * Default constructor.
     *
     * @since 0.16.5
     */
    public init() {
        this(getSeed())
    }

    /**
     * Create a new Random object.
     *
     * @param seed a seed of type UInt64.
     *
     * @since 0.16.5
     */
    public init(seed: UInt64) {
        this._seed = seed
        nextGaussian = Option<Float64>.None
        mt = Array<UInt64>(N * 2, repeat: 0)
        unsafe { mt.setUnchecked(N, this._seed) }
        initialMtArray(mt, N, N)
        mti = N
    }

    /**
     * Set the size of Seed.
     *
     * @param seed a seed of type UInt64.
     */
    public prop seed: UInt64 {
        get() {
            return this._seed
        }
    }

    /**
     * Get random of UInt64.
     *
     * @param bits bits of type UInt64.
     * @return Parameters of UInt64.
     *
     * @since 0.16.5
     *
     * @throws IllegalArgumentException if bits greater than 64.
     */
    @Deprecated["Use member function `public func nextBits(bits: UInt64): UInt64` instead."]
    public func next(bits: UInt64): UInt64 {
        nextBits(bits)
    }

    @OverflowWrapping
    private func twist(): Unit {
        let mt = this.mt
        let nMinusM = N - M
        var kk: Int64 = 0
        unsafe {
            while (kk < nMinusM) {
                let s = N + kk
                let y = (mt.getUnchecked(s) & UPPER_MASK) | (mt.getUnchecked(s + 1) & LOWER_MASK)
                var w = mt.getUnchecked(s + M) ^ (y >> 1) ^ ((0u64 - (y & 1u64)) & MATRIX)
                mt.setUnchecked(s, w)
                w ^= (w >> 29) & TEMPERING_MASK_A
                w ^= (w << 17) & TEMPERING_MASK_B
                w ^= (w << 37) & TEMPERING_MASK_C
                w ^= (w >> 43)
                mt.setUnchecked(kk, w)
                kk++
            }
            while (kk < N - 1) {
                let s = N + kk
                let y = (mt.getUnchecked(s) & UPPER_MASK) | (mt.getUnchecked(s + 1) & LOWER_MASK)
                var w = mt.getUnchecked(s - nMinusM) ^ (y >> 1) ^ ((0u64 - (y & 1u64)) & MATRIX)
                mt.setUnchecked(s, w)
                w ^= (w >> 29) & TEMPERING_MASK_A
                w ^= (w << 17) & TEMPERING_MASK_B
                w ^= (w << 37) & TEMPERING_MASK_C
                w ^= (w >> 43)
                mt.setUnchecked(kk, w)
                kk++
            }
            let y = (mt.getUnchecked(2 * N - 1) & UPPER_MASK) | (mt.getUnchecked(N) & LOWER_MASK)
            var w = mt.getUnchecked(N + M - 1) ^ (y >> 1) ^ ((0u64 - (y & 1u64)) & MATRIX)
            mt.setUnchecked(2 * N - 1, w)
            w ^= (w >> 29) & TEMPERING_MASK_A
            w ^= (w << 17) & TEMPERING_MASK_B
            w ^= (w << 37) & TEMPERING_MASK_C
            w ^= (w >> 43)
            mt.setUnchecked(N - 1, w)
        }
        mti = 0
    }

    /**
     * Get random of UInt64.
     *
     * @param bits bits of type UInt64.
     * @return Parameters of UInt64.
     *
     * @throws IllegalArgumentException if bits greater than 64 or equal to 0.
     */
    @Frozen
    @OverflowWrapping
    public func nextBits(bits: UInt64): UInt64 {
        if (bits > 64) {
            throw IllegalArgumentException("Invalid argument 'bits': must be less than or equal to 64, got '${bits}'.")
        }
        if (bits == 0) {
            throw IllegalArgumentException("Invalid argument 'bits': value cannot be 0.")
        }
        return nextUInt64() & (0xffffffffffffffffu64 >> (64 - bits))
    }

    /**
     * Get random of Bool.
     *
     * @return bool a random bool.
     *
     * @since 0.16.5
     */
    @Frozen
    public func nextBool(): Bool {
        return (nextUInt64() & 1u64) != 0u64
    }

    /**
     * Get random of UInt8.
     *
     * @return Parameters of UInt8.
     *
     * @since 0.16.5
     */
    @Frozen
    @OverflowWrapping
    public func nextUInt8(): UInt8 {
        return UInt8(nextUInt64())
    }

    /**
     * Get random of UInt16.
     *
     * @return Parameters of UInt16.
     *
     * @since 0.16.5
     */
    @Frozen
    @OverflowWrapping
    public func nextUInt16(): UInt16 {
        return UInt16(nextUInt64())
    }

    /**
     * Get random of UInt32.
     *
     * @return Parameters of UInt32.
     *
     * @since 0.16.5
     */
    @Frozen
    @OverflowWrapping
    public func nextUInt32(): UInt32 {
        return UInt32(nextUInt64())
    }

    /**
     * Get random of UInt64.
     *
     * @return Parameters of UInt64.
     *
     * @since 0.16.5
     */
    @Frozen
    @OverflowWrapping
    public func nextUInt64(): UInt64 {
        if (mti >= 0x138) {
            twist()
        }
        let idx = mti
        mti = idx + 1
        return mt[idx]
    }

    /**
     * Get random of Int8.
     *
     * @return Parameters of Int8.
     *
     * @since 0.16.5
     */
    @Frozen
    @OverflowWrapping
    public func nextInt8(): Int8 {
        return Int8(nextUInt64())
    }

    /**
     * Get random of Int16.
     *
     * @return Parameters of Int16.
     *
     * @since 0.16.5
     */
    @Frozen
    @OverflowWrapping
    public func nextInt16(): Int16 {
        return Int16(nextUInt64())
    }

    /**
     * Get random of Int32.
     *
     * @return Parameters of Int32.
     *
     * @since 0.16.5
     */
    @Frozen
    @OverflowWrapping
    public func nextInt32(): Int32 {
        return Int32(nextUInt64())
    }

    /**
     * Get random of Int64.
     *
     * @return Parameters of Int64.
     *
     * @since 0.16.5
     */
    @Frozen
    @OverflowWrapping
    public func nextInt64(): Int64 {
        return Int64(nextUInt64())
    }

    /**
     * Get random of UInt8.An exception is thrown when upper is less than or equal to 0.
     * upper is excluded from the results
     *
     * @param upper UInt8 type upper.
     * @return Parameters of UInt8.
     *
     * @since 0.16.5
     *
     * @throws IllegalArgumentException if upper is equal to zero.
     */
    public func nextUInt8(upper: UInt8): UInt8 {
        if (upper == 0) {
            throw IllegalArgumentException("Invalid argument 'upper': must be positive, got '${upper}'.")
        }
        let threshold = UInt8.Max - (UInt8.Max % upper + 1) % upper
        var r = nextUInt8()
        while (r > threshold) {
            r = nextUInt8()
        }
        return r % upper
    }

    /**
     * Get random of UInt16.An exception is thrown when upper is less than or equal to 0.
     * upper is excluded from the results
     *
     * @param upper UInt16 type upper.
     * @return Parameters of UInt16.
     *
     * @since 0.16.5
     *
     * @throws IllegalArgumentException if upper is equal to zero.
     */
    public func nextUInt16(upper: UInt16): UInt16 {
        if (upper == 0) {
            throw IllegalArgumentException("Invalid argument 'upper': must be positive, got '${upper}'.")
        }
        let threshold = UInt16.Max - (UInt16.Max % upper + 1) % upper
        var r = nextUInt16()
        while (r > threshold) {
            r = nextUInt16()
        }
        return r % upper
    }

    /**
     * Get random of UInt32.An exception is thrown when upper is less than or equal to 0.
     * upper is excluded from the results
     *
     * @param upper UInt32 type upper.
     * @return Parameters of UInt32.
     *
     * @since 0.16.5
     *
     * @throws IllegalArgumentException if upper is equal to zero.
     */
    public func nextUInt32(upper: UInt32): UInt32 {
        if (upper == 0) {
            throw IllegalArgumentException("Invalid argument 'upper': must be positive, got '${upper}'.")
        }
        let threshold = UInt32.Max - (UInt32.Max % upper + 1) % upper
        var r = nextUInt32()
        while (r > threshold) {
            r = nextUInt32()
        }
        return r % upper
    }

    /**
     * Get random of UInt64.An exception is thrown when upper is less than or equal to 0.
     * upper is excluded from the results
     *
     * @param upper UInt64 type upper.
     * @return Parameters of UInt64.
     *
     * @since 0.16.5
     *
     * @throws IllegalArgumentException if upper is equal to zero.
     */
    public func nextUInt64(upper: UInt64): UInt64 {
        if (upper == 0) {
            throw IllegalArgumentException("Invalid argument 'upper': must be positive, got '${upper}'.")
        }
        let threshold = UInt64.Max - (UInt64.Max % upper + 1) % upper
        var r = nextUInt64()
        while (r > threshold) {
            r = nextUInt64()
        }
        return r % upper
    }

    /**
     * Get random of Int8.An exception is thrown when upper is less than or equal to 0.
     * upper is excluded from the results
     *
     * @param upper Int8 type upper.
     * @return Parameters of Int8.
     *
     * @since 0.16.5
     *
     * @throws IllegalArgumentException if upper <= 0.
     */
    public func nextInt8(upper: Int8): Int8 {
        if (upper <= 0) {
            throw IllegalArgumentException("Invalid argument 'upper': must be positive, got '${upper}'.")
        }
        let threshold = Int8.Max - (Int8.Max % upper + 1) % upper
        var next = nextInt8()
        while (next < 0 || next > threshold) {
            next = nextInt8()
        }
        return next % upper
    }

    /**
     * Get random of Int16.An exception is thrown when upper is less than or equal to 0.
     * upper is excluded from the results
     *
     * @param upper Int16 type upper.
     * @return Parameters of Int16.
     *
     * @since 0.16.5
     *
     * @throws IllegalArgumentException if upper <= 0.
     */
    public func nextInt16(upper: Int16): Int16 {
        if (upper <= 0) {
            throw IllegalArgumentException("Invalid argument 'upper': must be positive, got '${upper}'.")
        }
        let threshold = Int16.Max - (Int16.Max % upper + 1) % upper
        var next = nextInt16()
        while (next < 0 || next > threshold) {
            next = nextInt16()
        }
        return next % upper
    }

    /**
     * Get random of Int32.An exception is thrown when upper is less than or equal to 0.
     * upper is excluded from the results
     *
     * @param upper Int32 type upper.
     * @return Parameters of Int32.
     *
     * @since 0.16.5
     *
     * @throws IllegalArgumentException if upper <= 0.
     */
    public func nextInt32(upper: Int32): Int32 {
        if (upper <= 0) {
            throw IllegalArgumentException("Invalid argument 'upper': must be positive, got '${upper}'.")
        }
        let threshold = Int32.Max - (Int32.Max % upper + 1) % upper
        var next = nextInt32()
        while (next < 0 || next > threshold) {
            next = nextInt32()
        }
        return next % upper
    }

    /**
     * Get random of Int64.An exception is thrown when upper is less than or equal to 0.
     * upper is excluded from the results
     *
     * @param upper Int64 type upper.
     * @return Parameters of Int64.
     *
     * @since 0.16.5
     *
     * @throws IllegalArgumentException if upper <= 0.
     */
    public func nextInt64(upper: Int64): Int64 {
        if (upper <= 0) {
            throw IllegalArgumentException("Invalid argument 'upper': must be positive, got '${upper}'.")
        }
        let threshold = Int64.Max - (Int64.Max % upper + 1) % upper
        var next = nextInt64()
        while (next < 0 || next > threshold) {
            next = nextInt64()
        }
        return next % upper
    }

    /**
     * Get random of UInt8s.
     *
     * @return Parameters of UInt8s[].
     *
     * @since 0.16.5
     */
    @Deprecated["Use member function `public func nextBytes(arr: Array<Byte>): Unit` instead."]
    public func nextUInt8s(array: Array<UInt8>): Array<UInt8> {
        for (i in 0..array.size) {
            array[i] = this.nextUInt8()
        }
        return array
    }

    /**
     * Fill the byte array with random bytes.
     */
    public func nextBytes(bytes: Array<Byte>): Unit {
        for (i in 0..bytes.size) {
            bytes[i] = this.nextUInt8()
        }
    }

    /**
     * Generate a byte array with random bytes.
     */
    public func nextBytes(length: Int32): Array<Byte> {
        if (length <= 0) {
            throw IllegalArgumentException("Invalid argument 'length': must be positive, got '${length}'.")
        }
        return Array<Byte>(Int64(length), {_ => this.nextUInt8()})
    }

    /**
     * Get random of Float16.
     *
     * @return Parameters of Float16.
     *
     * @since 0.16.5
     */
    @Frozen
    public func nextFloat16(): Float16 {
        return Float16(Float64(nextUInt64() & 0x7FFu64) / Float64(1 << 11))
    }

    /**
     * Get random of Float32.
     *
     * @return Parameters of Float32.
     *
     * @since 0.16.5
     */
    @Frozen
    public func nextFloat32(): Float32 {
        return Float32(Float64(nextUInt64() & 0xFFFFFFu64) / Float64(1 << 24))
    }

    /**
     * Get random of Float64.
     *
     * @return Parameters of Float64.
     *
     * @since 0.16.5
     */
    @Frozen
    public func nextFloat64(): Float64 {
        return Float64(nextUInt64() & 0x1F_FFFF_FFFF_FFFFu64) / Float64(1 << 53)
    }

    /**
     * Obtaining Gaussian (normal) distribution random values.
     *
     * @param mean: mean value
     * @param sigma: standard deviation
     * @return Float16 random value
     *
     * @since 0.40.2
     */
    public func nextGaussianFloat16(mean!: Float16 = 0.0, sigma!: Float16 = 1.0): Float16 {
        return Float16(gaussian()) * sigma + mean
    }

    /**
     * Obtaining Gaussian (normal) distribution random values.
     *
     * @param mean: mean value
     * @param sigma: standard deviation
     * @return Float32 random value
     *
     * @since 0.40.2
     */
    public func nextGaussianFloat32(mean!: Float32 = 0.0, sigma!: Float32 = 1.0): Float32 {
        return Float32(gaussian()) * sigma + mean
    }

    /**
     * Obtaining Gaussian (normal) distribution random values.
     *
     * @param mean: mean value
     * @param sigma: standard deviation
     * @return Float64 random value
     *
     * @since 0.40.2
     */
    public func nextGaussianFloat64(mean!: Float64 = 0.0, sigma!: Float64 = 1.0): Float64 {
        return gaussian() * sigma + mean
    }

    /**
     * Box-Muller algorithm
     * R * cos(O) or R * sin(O), it's a pair of Gaussian random values.
     * when R = sqrt(-2 * ln(V1)) and  O = 2 * π * V2
     * V1 and V2 are two evenly distributed random values.
     */
    private func gaussian(): Float64 {
        match (nextGaussian) {
            case Some(v) =>
                nextGaussian = Option<Float64>.None
                return v
            case None =>
                let v1: Float64 = 1.0 - nextFloat64()
                let v2: Float64 = nextFloat64()
                let r = sqrt(-2.0 * log(v1))
                let st = 2.0 * Float64.getPI() * v2
                nextGaussian = Option<Float64>.Some(r * cos(st))
                return r * sin(st)
        }
    }
}

@OverflowWrapping
func initialMtArray(mt: Array<UInt64>, offset: Int64, count: Int64): Array<UInt64> {
    if (count > 1) {
        var mti: Int64 = 1 /* The value of the mt array index is cyclically assigned from 1. */
        unsafe {
            var prev = mt.getUnchecked(offset)
            while (mti < count) {
                // 6364136223846793005 is a key number used in Mersenne Twister algorithm.
                prev = UInt64(6364136223846793005) * (prev ^ (prev >> 62)) + UInt64(mti)
                mt.setUnchecked(offset + mti, prev)
                mti++
            }
        }
    }
    mt
}
