/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

package std.math.numeric

import std.math.*
import std.random.*

const DIGIT_DIFF: UInt8 = 0x30
const LETTER_UPPER_DIFF: UInt8 = 0x41 - 0x0A
const LETTER_LOWER_DIFF: UInt8 = 0x61 - 0x0A
const UINT32_BIT_WIDTH: Int64 = 32
let EMPTY_ARRAY: Array<UInt32> = Array<UInt32>()

public struct BigInt <: Comparable<BigInt> & Hashable & ToString {

    /**
     * Return the signum function of this BigInt.
     *
     * @return:
     *  -1: if this BigInt is negative;
     *   0: if this BigInt equals to zero;
     *   1: if this BigInt is positive.
     */
    public prop sign: Int64 {
        get() {
            if (int == 0 && intArr.size == 0) {
                return 0
            }
            return if (negSign) {
                -1
            } else {
                1
            }
        }
    }

    /**
     * Return the minmum of the number of bits that can present this BigInt.
     * For example, using the fewest bits to present decimal -3 is 101,
     * so, if a BigInt's value is decimal -3, it bitLen is 3.
     *
     * @return: the minmum of the number of bits to present this BigInt.
     */
    public prop bitLen: Int64 {
        get() {
            if (sign == 0) {
                return 1
            }
            // abs in (2^n, 2^(n+1)] return n+2
            // such as -5: 1011
            //         -8: 1000
            if (negSign) {
                let oneMore = if (isPowerOfTwo()) {
                    0
                } else {
                    1
                }
                if (intArr.size == 0) {
                    // -1: 11
                    if (int == 1) {
                        return 2
                    }
                    return Int64(64 - leadingZeros(int)) + oneMore
                } else {
                    return 32 * intArr.size - Int64(leadingZeros(intArr[intArr.size - 1])) + 64 + oneMore
                }
            // abs in [2^n, 2^(n+1)) return n+1
            // such as 8: 1000
            //        15: 1111
            } else {
                if (intArr.size == 0) {
                    return Int64(64 - leadingZeros(int))
                } else {
                    32 * intArr.size - Int64(leadingZeros(intArr[intArr.size - 1])) + 64
                }
            }
        }
    }

    BigInt(
        let int: UInt64,
        let intArr: Array<UInt32>,
        let negSign: Bool
    ) {}

    /**
     * Constructs a prime of a BigInt, which is in the range of [0, 2 ^ {bitLen} - 1].
     * The probability that the BigInt constructed is not a prime is at most (1 / 4 ^ {@p certainty}).
     *
     * @param bitLen: the number of bits to construct the BigInt;
     * @param certainty: a measure of a probability that the result is not a prime;
     * @param rand: source of randomness to construct the BigInt.
     *
     * @throw IllegalArgumentException, if @p bitLen <= 1.
     */
    public static func randomProbablePrime(bitLen: Int64, certainty: UInt64, rand!: Random = Random()): BigInt {
        if (bitLen <= 1) {
            throw IllegalArgumentException("Invalid argument 'bitLen': must be greater than 1.")
        }
        var randBig = BigInt(true, bitLen, rand: rand)
        while (!randBig.isProbablePrime(certainty)) {
            randBig = BigInt(true, bitLen, rand: rand)
        }
        return randBig
    }

    /**
     * Translates a byte array @p bytes containing the two's-complement binary into a BigInt.
     * @p bytes is in big-endian byte-order, which means that
     * the most significant byte is @p bytes[0].
     *
     * @param bytes: a binary number to construct the BigInt.
     *
     * @throw IllegalArgumentException if the size of @p bytes is zero.
     */
    public init(bytes: Array<Byte>) {
        if (bytes.size == 0) {
            throw IllegalArgumentException("Invalid argument 'bytes': size cannot be zero.")
        }
        let negSign: Bool
        let byteArray: Array<Byte>
        if ((bytes[0] >> 7) == 1) {
            negSign = true
            byteArray = removeLeftZero(compToMag(bytes))
        } else {
            negSign = false
            byteArray = removeLeftZero(bytes)
        }
        if (byteArray.size <= 8) {
            this.int = fromBigBytesToU64(byteArray)
            this.intArr = EMPTY_ARRAY
        } else {
            this.int = fromBigBytesToU64(removeLeftZero(byteArray[byteArray.size - 8..]))
            this.intArr = fromBigBytesToSmallU32Array(byteArray[..byteArray.size - 8])
        }
        this.negSign = negSign
    }

    /**
     * Translates a sign-magnitude, whose sign is @p sign and magnitude is @p magnitude, into a BigInt.
     * @p magnitude is in big-endian byte-order.
     * Note that if the size of @p bytes is zero, translating magnitude = 0 to the BigInt.
     *
     * @param sign: signum of the number, false for negitive and true for non-negtive;
     * @param magnitude: big-endian binary representation of the magnitude of the number
     *
     * @throw IllegalArgumentException if the value of @p magnitude is 0 and @p sign = false.
     */
    public init(sign: Bool, magnitude: Array<Byte>) {
        this.negSign = !sign
        let byteArray = removeLeftZero(magnitude)
        if (byteArray.size == 0) {
            if (sign) {
                this.int = 0
                this.intArr = EMPTY_ARRAY
                return
            } else {
                throw IllegalArgumentException("Invalid argument 'magnitude': value cannot be zero when sign is false.")
            }
        }
        if (byteArray.size <= 8) {
            this.int = fromBigBytesToU64(byteArray)
            this.intArr = EMPTY_ARRAY
        } else {
            this.int = fromBigBytesToU64(removeLeftZero(byteArray[byteArray.size - 8..]))
            this.intArr = fromBigBytesToSmallU32Array(byteArray[..byteArray.size - 8])
        }
    }

    /**
     * Translate an Int8 type value @p val into a BigInt.
     *
     * @param n: a value translated to a BigInt.
     */
    public init(n: Int8) {
        this.intArr = EMPTY_ARRAY
        (this.int, this.negSign) = if (n >= 0) {
            (UInt64(n), false)
        } else {
            if (n == Int8.Min) {
                (UInt64(0x80), true)
            } else {
                (UInt64(-n), true)
            }
        }
    }

    /**
     * Translate an Int16 type value @p val into a BigInt.
     *
     * @param n: a value translated to a BigInt.
     */
    public init(n: Int16) {
        this.intArr = EMPTY_ARRAY
        (this.int, this.negSign) = if (n >= 0) {
            (UInt64(n), false)
        } else {
            if (n == Int16.Min) {
                (UInt64(0x8000), true)
            } else {
                (UInt64(-n), true)
            }
        }
    }

    /**
     * Translate an Int32 type value @p val into a BigInt.
     *
     * @param n: a value translated to a BigInt.
     */
    public init(n: Int32) {
        this.intArr = EMPTY_ARRAY
        (this.int, this.negSign) = if (n >= 0) {
            (UInt64(n), false)
        } else {
            if (n == Int32.Min) {
                (UInt64(0x8000_0000), true)
            } else {
                (UInt64(-n), true)
            }
        }
    }

    /**
     * Translate an Int64 type value @p val into a BigInt.
     *
     * @param n: a value translated to a BigInt.
     */
    public init(n: Int64) {
        this.intArr = EMPTY_ARRAY
        (this.int, this.negSign) = if (n >= 0) {
            (UInt64(n), false)
        } else {
            if (n == Int64.Min) {
                (UInt64(1) << 63, true)
            } else {
                (UInt64(-n), true)
            }
        }
    }

    /**
     * Translate an UInt8 type value @p val into a BigInt.
     *
     * @param n: a value translated to a BigInt.
     */
    public init(n: UInt8) {
        this(UInt64(n))
    }

    /**
     * Translate an UInt16 type value @p val into a BigInt.
     *
     * @param n: a value translated to a BigInt.
     */
    public init(n: UInt16) {
        this(UInt64(n))
    }

    /**
     * Translate an UInt32 type value @p val into a BigInt.
     *
     * @param n: a value translated to a BigInt.
     */
    public init(n: UInt32) {
        this(UInt64(n))
    }

    /**
     * Translate an UInt64 type value @p val into a BigInt.
     *
     * @param n: a value translated to a BigInt.
     */
    public init(n: UInt64) {
        this.int = n
        this.intArr = EMPTY_ARRAY
        this.negSign = false
    }

    /**
     * Translate an UIntNative type value @p val into a BigInt.
     *
     * @param n: a value translated to a BigInt.
     */
    public init(n: UIntNative) {
        this(UInt64(n))
    }

    /**
     * Translate an IntNative type value @p val into a BigInt.
     *
     * @param n: a value translated to a BigInt.
     */
    public init(n: IntNative) {
        this.intArr = EMPTY_ARRAY
        (this.int, this.negSign) = if (n >= 0) {
            (UInt64(n), false)
        } else {
            if (n == IntNative.Min) {
                (UInt64(UIntNative.Max >> 1) + 1u64, true)
            } else {
                (UInt64(-n), true)
            }
        }
    }

    /**
     * Translate an Float16 type value @p n into a BigInt.
     * Any fractional part of this Float will be discarded.
     *
     * @param n: a value translated to a BigInt.
     */
    public init(n: Float16) {
        let tmp = Decimal(n).toBigInt()
        (this.int, this.intArr, this.negSign) = (tmp.int, tmp.intArr, tmp.negSign)
    }

    /**
     * Translate an Float32 type value @p n into a BigInt.
     * Any fractional part of this Float will be discarded.
     *
     * @param n: a value translated to a BigInt.
     */
    public init(n: Float32) {
        let tmp = Decimal(n).toBigInt()
        (this.int, this.intArr, this.negSign) = (tmp.int, tmp.intArr, tmp.negSign)
    }

    /**
     * Translate an Float64 type value @p n into a BigInt.
     * Any fractional part of this Float will be discarded.
     *
     * @param n: a value translated to a BigInt.
     */
    public init(n: Float64) {
        let tmp = Decimal(n).toBigInt()
        (this.int, this.intArr, this.negSign) = (tmp.int, tmp.intArr, tmp.negSign)
    }

    /**
     * Construct a sign-magnitude, whose sign is @p sign and
     * magnitude is generated randomly in the range of [0, 2 ^ {bitLen} - 1]
     *
     * @param sign: signum of the number, false for negitive and true for non-negtive;
     * @param bitLen: the maximum number of bits in magnitude;
     * @param rand: source of randomness to construct @p magnitude.
     *
     * @throw IllegalArgumentException, if @p bitLen <= 0.
     */
    public init(sign: Bool, bitLen: Int64, rand!: Random = Random()) {
        if (bitLen <= 0) {
            throw IllegalArgumentException("Invalid argument 'bitLen': must be greater than 0.")
        }
        if (bitLen <= 64) {
            int = rand.nextBits(UInt64(bitLen))
            intArr = EMPTY_ARRAY
            if (int == 0) {
                negSign = false
            } else {
                negSign = !sign
            }
            return
        }
        let (arrIndex, uInt32Len) = arrIndexAndU32Index(bitLen)
        int = rand.nextUInt64()
        let uInt32Arr: Array<UInt32>
        if (uInt32Len == 0) {
            uInt32Arr = Array<UInt32>(arrIndex, repeat: 0)
        } else {
            uInt32Arr = Array<UInt32>(arrIndex + 1, repeat: 0)
            uInt32Arr[arrIndex] = UInt32(rand.nextBits(UInt64(uInt32Len)))
        }
        for (i in 0..arrIndex) {
            uInt32Arr[i] = rand.nextUInt32()
        }
        intArr = normalize(uInt32Arr)
        if (int == 0 && intArr.size == 0) {
            negSign = false
        } else {
            negSign = !sign
        }
    }

    /**
     * Translate a value presented by string @p value into a BigInt.
     * Here, @p value is a string form of a @p base base number.
     * The form of @p value string follows the BNF 'IntegerString' shown below.
     *
     * IntegerString
     *     : (SignString)? ValueString
     *
     * SignString
     *     : + | -
     *
     * ValueString
     *     : digit digits
     *
     * digit
     *     : r'0' ~ r'9' | r'A' ~ r'Z' | r'a' ~ r'z'
     *
     * where the digit follows the restriction:
     * - if digit belongs to 0 ~ 9, then (digit - r'0') < base;
     * - if digit belongs to r'A' ~ r'Z', then (digit - r'A') + 10 < base;
     * - if digit belongs to r'a' ~ r'z', then (digit - r'A') + 10 < base.
     *
     * @param value: the string form of the specific base number to translate to the BigInt;
     * @param base: the base of the number in translation.
     *
     * @throws IllegalArgumentException
     * - if @p val does match the required string format, or
     * - if @p base does not in the range of [2, 36].
     */
    @Deprecated[message: "Use member function `public static func parse(value: String, radix!: Int64): BigInt` instead."]
    public init(s: String, base!: Int64 = 10) {
        if (base < 2 || base > 36) {
            throw IllegalArgumentException("Invalid argument 'base': must be in range [2, 36].")
        }
        (this.int, this.intArr, this.negSign) = parseString(s, UInt64(base))
    }

    /**
     * Return the value of the bit at the specified index in this BigInt.
     *
     * @param index: index of bit to test.
     *
     * @return: true, if (this & (1 << @p index) != 0); otherwise, false.
     *
     * @throw IllegalArgumentException, if @p index < 0.
     */
    public func testBit(index: Int64): Bool {
        if (index < 0) {
            throw IllegalArgumentException("Invalid argument 'index': must be non-negative.")
        }
        if (sign == 0) {
            return false
        }
        // x = !(x_abs - 1)
        if (negSign) {
            let (bitInt, bitArr) = subOne(int, intArr, false)
            if (index < 64) {
                return (bitInt & (1 << index)) == 0
            }
            let (arrIndex, u32Index) = arrIndexAndU32Index(index)
            if (arrIndex > bitArr.size - 1) {
                return true
            }
            return (bitArr[arrIndex] & (1 << u32Index)) == 0
        } else {
            if (index < 64) {
                return (int & (1 << index)) != 0
            }
            let (arrIndex, u32Index) = arrIndexAndU32Index(index)
            if (arrIndex > intArr.size - 1) {
                return false
            }
            return (intArr[arrIndex] & (1 << u32Index)) != 0
        }
    }

    /**
     * Search the index of the rightmost (lowest-order) one bit in this BigInt.
     * If there is no one bit in this BigInt, return -1.
     *
     * @return:
     * - index of the rightmost one bit in this BigInt, if exists;
     * - otherwise, -1.
     */
    @Deprecated[message: "Use global function `public func trailingZeros(x: BigInt): Int64` instead."]
    public func lowestOneBit(): Int64 {
        return trailingZeros(this)
    }

    /**
     * Construct a new BigInt by modifying the bit at @p index to one in this BigInt.
     *
     * @param index: index of bit to set.
     *
     * @return: this | (1 << @p index)
     *
     * @throw IllegalArgumentException, if @p index < 0.
     */
    public func setBit(index: Int64): BigInt {
        if (index < 0) {
            throw IllegalArgumentException("Invalid argument 'index': must be non-negative.")
        }
        if (sign == 0) {
            if (index < 64) {
                return BigInt(UInt64(1) << index, EMPTY_ARRAY, false)
            }
            let (arrIndex, u32Index) = arrIndexAndU32Index(index)
            let arr = Array<UInt32>(arrIndex + 1, repeat: 0)
            arr[arrIndex] = UInt32(1) << u32Index
            return BigInt(0, arr, false)
        }
        // (!(1<<index) & (x_abs - 1)) + 1
        if (negSign) {
            let arrIndex = (index - 64) >> 5
            if (index >= 64 && arrIndex > intArr.size - 1) {
                return BigInt(int, intArr.clone(), true)
            }
            let (bitInt, bitArr) = subOne(int, intArr, true)
            if (index < 64) {
                // one bit of bitInt is set to 0. Therefore, adding 1 will not overflow.
                return BigInt((!(UInt64(1) << index) & (bitInt)) + 1, normalize(bitArr), true)
            }
            let u32Index = (index - 64) & 0x1F
            bitArr[arrIndex] = !(UInt32(1) << u32Index) & bitArr[arrIndex]
            if (bitInt == 0xFFFF_FFFF_FFFF_FFFF) {
                return BigInt(0, addInSitu(bitArr, EMPTY_ARRAY, 1), true)
            }
            return BigInt(bitInt + 1, normalize(bitArr), true)
        } else {
            return posBitOrOrXor(this, index, Or)
        }
    }

    /**
     * Construct a new BigInt by modifying the bit at @p index to zero in this BigInt.
     *
     * @param index: index of bit to clear.
     *
     * @return: this & ~ (1 << @p index)
     *
     * @throw IllegalArgumentException, if @p index < 0.
     */
    public func clearBit(index: Int64): BigInt {
        if (index < 0) {
            throw IllegalArgumentException("Invalid argument 'index': must be non-negative.")
        }
        if (sign == 0) {
            return BigInt(0, EMPTY_ARRAY, false)
        }
        // ((1<<index) | (x_abs -1)) + 1
        if (negSign) {
            return negBitOrOrXor(this, index, Or)
        } else {
            let arrIndex = (index - 64) >> 5
            let bitArr = intArr.clone()
            if (index >= 64 && arrIndex > bitArr.size - 1) {
                return BigInt(int, bitArr, false)
            }
            if (index < 64) {
                return BigInt(!(UInt64(1) << index) & int, bitArr, false)
            }
            let u32Index = (index - 64) & 0x1F
            bitArr[arrIndex] = !(UInt32(1) << u32Index) & bitArr[arrIndex]
            // the most significant UInt32 may be zero, so normalize is needed
            // such as: 0x00000001_12345678_12345678
            //      to  0x00000000_12345678_12345678
            return BigInt(int, normalize(bitArr), false)
        }
    }

    /**
     * Construct a new BigInt by flipping the bit at @p index in this BigInt.
     *
     * @param index: index of bit to flip.
     *
     * @return: this ^ (1 << @p index)
     *
     * @throw IllegalArgumentException, if @p index < 0.
     */
    public func flipBit(index: Int64): BigInt {
        if (index < 0) {
            throw IllegalArgumentException("Invalid argument 'index': must be non-negative.")
        }
        if (sign == 0) {
            return setBit(index)
        }
        // ((1<<index) ^ (x_abs -1)) + 1
        if (negSign) {
            return negBitOrOrXor(this, index, Xor)
        } else {
            return posBitOrOrXor(this, index, Xor)
        }
    }

    /**
     * Test whether this BigInt is a prime.
     * The probability that such method views a composite as a prime is at most (1 / 4 ^ {@p certainty}).
     *
     * @param certainty: a measure of a probability that such method views a composite as a prime;
     */
    public func isProbablePrime(certainty: UInt64): Bool {
        if (certainty == 0) {
            return true
        }
        // only positive integers can be prime
        if (sign <= 0) {
            return false
        }
        // 1 is not a prime
        if (int == 1 && intArr.size == 0) {
            return false
        }
        // the only even prime
        if (int == 2 && intArr.size == 0) {
            return true
        }
        // an even number greater than 2 must be a composite
        if ((int & 1) == 0) {
            return false
        }
        // test odd numbers
        var certaintyTimes = certainty
        while (certaintyTimes > 0x7FFF_FFFF_FFFF_FFFF) {
            if (!checkCertaintyTimes(0x7FFF_FFFF_FFFF_FFFF)) {
                return false
            }
            certaintyTimes -= 0x7FFF_FFFF_FFFF_FFFF
        }
        if (!checkCertaintyTimes(Int64(certaintyTimes))) {
            return false
        }
        // n(this BigInt) may be a prime
        return true
    }

    func checkCertaintyTimes(certainty: Int64): Bool {
        for (_ in 0..Int64(certainty)) {
            var a: BigInt
            // the basis for witness can not be 0 or 1
            do {
                a = BigInt(true, bitLen)
            } while (a.int == 0 || a.int == 1 && a.intArr.size == 0 || a == this)
            // witness returning true means n(this BigInt) is a composite
            if (witness(a, this)) {
                return false
            }
        }
        // n(this BigInt) may be a prime
        return true
    }

    /**
     * Return a BigInt, whose value is (this + @p other).
     *
     * @param other: the value to be added to this BigInt;
     *
     * @return: the result of (this + @p other).
     */
    public operator func +(other: BigInt): BigInt {
        if (this.sign == 0) {
            return BigInt(other.int, other.intArr.clone(), other.negSign)
        }
        if (other.sign == 0) {
            return BigInt(this.int, this.intArr.clone(), this.negSign)
        }
        if (this.sign == other.sign) {
            let (int, intArr) = addAbs(this.int, this.intArr, other.int, other.intArr)
            return BigInt(int, intArr, this.negSign)
        } else {
            let (int, resultArr, isNeg) = subAbs(this.int, this.intArr, other.int, other.intArr, this.negSign)
            return BigInt(int, resultArr, isNeg)
        }
    }

    /**
     * Return a BigInt, whose value is (this - @p other).
     *
     * @param other: the value to be substracted from this BigInt;
     *
     * @return: the result of (this - @p other).
     */
    public operator func -(other: BigInt): BigInt {
        if (this.sign == 0) {
            return -other
        }
        if (other.sign == 0) {
            return BigInt(this.int, this.intArr.clone(), this.negSign)
        }
        if (this.sign == other.sign) {
            let (int, resultArr, isNeg) = subAbs(this.int, this.intArr, other.int, other.intArr, this.negSign)
            return BigInt(int, resultArr, isNeg)
        } else {
            let (int, intArr) = addAbs(this.int, this.intArr, other.int, other.intArr)
            return BigInt(int, intArr, this.negSign)
        }
    }

    /**
     * Return a BigInt, whose value is (this * @p other).
     *
     * @param other: the value to be multiplied by this BigInt;
     *
     * @return: the result of (this * @p other).
     */
    public operator func *(other: BigInt): BigInt {
        if (this.sign == 0 || other.sign == 0) {
            return BigInt(0, EMPTY_ARRAY, false)
        }
        let (rInt, rArr) = mul(this.int, this.intArr, other.int, other.intArr)
        return BigInt(rInt, rArr, this.negSign != other.negSign)
    }

    /**
     * Return a BigInt, whose value is (this / @p other).
     * The result of the quotient is rounding towards zero.
     * For exampke, -7 divided by 2 is (-3.5), so the result is -3.
     *
     * @param other: the value other this BigInt is to be divided;
     *
     * @return: the result of (this / @p other).
     *
     * @throws ArithmeticException if @p other == 0.
     */
    public operator func /(other: BigInt): BigInt {
        let (dInt, dArr, dNegSign) = div(other.int, other.intArr, other.negSign)
        return BigInt(dInt, dArr, dNegSign)
    }

    /**
     * Return a BigInt, whose value is (this % @p other).
     * The result satisfies the following restrictions:
     * - If this BigInt is a positive, the result is non-negative;
     * - If this BigInt is a negative, the result is negative or zero.
     * For example, -7 / 2 = -3 --- (-1), so the result is -1.
     *
     * @param other: the value that this BigInt is to be divided;
     *
     * @return: the result of (this % @p other).
     *
     * @throws ArithmeticException if @p other == 0.
     */
    public operator func %(other: BigInt): BigInt {
        let (mInt, mArr) = mod(int, intArr, other.int, other.intArr)
        let mNegSign = if (mInt == 0 && mArr.size == 0) {
            false
        } else {
            negSign
        }
        return BigInt(mInt, mArr, mNegSign)
    }

    /**
     * Return a pair containing (this / @p other) and (this % @p other).
     * The result of the quotient is rounding towards zero.
     *
     * @param other: the value that this BigInt is to be divided;
     *
     * @return: the pair containing (this / @p other) and (this % @p other).
     *
     * @throws ArithmeticException if @p other == 0.
     */
    public func divAndMod(other: BigInt): (BigInt, BigInt) {
        let (dInt, dArr, dNegSign, mInt, mArr, mNegSign) = privateDivAndMod(other.int, other.intArr, other.negSign)
        return (BigInt(dInt, dArr, dNegSign), BigInt(mInt, mArr, mNegSign))
    }

    /**
     * Return a BigInt, whose value equals to this BigInt divided by @p other.
     * The caculation follows Euclidean division.
     *
     * @param other: the value that this BigInt is to be divided;
     *
     * @return: the quotient of this BigInt divided by @p other.
     *
     * @throws ArithmeticException if @p other == 0.
     */
    @Deprecated[message: "Use member function `public func divAndMod(other: BigInt): (BigInt, BigInt)` instead."]
    public func quo(other: BigInt): BigInt {
        let (dInt, dArr, dNegSign, mInt, mArr, _) = privateDivAndMod(other.int, other.intArr, other.negSign)
        if (sign == -1 && !(mInt == 0 && mArr.size == 0)) {
            let (qInt, qArr) = addOneAndOverSize(dInt, dArr)
            return BigInt(qInt, qArr, negSign != other.negSign)
        }
        return BigInt(dInt, dArr, dNegSign)
    }

    /**
     * Return a BigInt, whose value equals to the reminder of this BigInt divided by @p other.
     * The result is always non-negative.
     *
     * @param other: the value that this BigInt is to be divided;
     *
     * @return: the reminder of this BigInt divided by @p other.
     *
     * @throws ArithmeticException if @p other == 0.
     */
    @Deprecated[message: "Use member function `public func divAndMod(other: BigInt): (BigInt, BigInt)` instead."]
    public func rem(other: BigInt): BigInt {
        let (mInt, mArr) = mod(int, intArr, other.int, other.intArr)
        if (sign == -1 && !(mInt == 0 && mArr.size == 0)) {
            return modAddAbsOfDivisor(mInt, mArr, other)
        }
        return BigInt(mInt, mArr, false)
    }

    /**
     * Return a BigInt, which is a pair of the quotient and the reminder of this BigInt divided by @p other.
     * The caculation follows Eculidean division.
     *
     * @param other: the value that this BigInt is to be divided;
     *
     * @return: the reminder of this BigInt divided by @p other.
     *
     * @throws ArithmeticException if @p other == 0.
     */
    @Deprecated[message: "Use member function `public func divAndMod(other: BigInt): (BigInt, BigInt)` instead."]
    public func quoAndRem(other: BigInt): (BigInt, BigInt) {
        euclideanDivAndMod(other)
    }

    func euclideanDivAndMod(other: BigInt): (BigInt, BigInt) {
        let (dInt, dArr, dNegSign, mInt, mArr, _) = privateDivAndMod(other.int, other.intArr, other.negSign)
        if (sign == -1 && !(mInt == 0 && mArr.size == 0)) {
            let (qInt, qArr) = addOneAndOverSize(dInt, dArr)
            let rBig = modAddAbsOfDivisor(mInt, mArr, other)
            return (BigInt(qInt, qArr, negSign != other.negSign), rBig)
        }
        return (BigInt(dInt, dArr, dNegSign), BigInt(mInt, mArr, false))
    }

    /**
     * Return a BigInt v, where ((this * v) % (@p other) == 1).
     *
     * @param other: the modulus.
     *
     * @return: a modular multiplicative inverse of this BigInt.
     *
     * @throws IllegalArgumentException if this BigInt and @p other are not relatively prime.
     */
    public func modInverse(other: BigInt): BigInt {
        if (other.int == 1 && other.intArr.size == 0) {
            return BigInt(0, EMPTY_ARRAY, false)
        }
        if (this.sign == 0 || other.sign == 0) {
            throw IllegalArgumentException("Invalid argument: cannot compute modular inverse when value is zero.")
        }
        let (x, _) = exgcdToInverse(this, other)
        if (this.negSign != x.negSign) {
            let (rInt, rArr, _) = subAbs(other.int, other.intArr, x.int, x.intArr, false)
            return BigInt(rInt, rArr, negSign)
        }
        return x
    }

    /**
     * Return a BigInt, whose value is (- this).
     *
     * @return: the result of (- this).
     */
    public operator func -(): BigInt {
        if (sign == 0) {
            return BigInt(0, EMPTY_ARRAY, false)
        }
        return BigInt(this.int, this.intArr.clone(), !this.negSign)
    }

    /**
     * Return a BigInt, whose value is (this ** (@p n)).
     *
     * @param n: power to raise this BigInt to.
     *
     * @return: the result of (this ** (@p n)).
     */
    public operator func **(n: UInt64): BigInt {
        if (n == 0) {
            return BigInt(1, EMPTY_ARRAY, false)
        }
        if (sign == 0) {
            return BigInt(0, EMPTY_ARRAY, false)
        }
        let isNeg = (n & 1) == 1 && negSign
        if (int == 1 && intArr.size == 0) {
            return BigInt(1, EMPTY_ARRAY, isNeg)
        }
        var resultInt: UInt64 = 1
        var resultArr: Array<UInt32> = EMPTY_ARRAY
        var powerInt: UInt64 = this.int
        var powerArr: Array<UInt32> = this.intArr
        var exponent = n
        while (exponent != 0) {
            if ((exponent & 1) == 1) {
                (resultInt, resultArr) = mul(resultInt, resultArr, powerInt, powerArr)
            }
            exponent = exponent >> 1
            if (exponent != 0) {
                (powerInt, powerArr) = sqr(powerInt, powerArr)
            }
        }
        return BigInt(resultInt, resultArr, isNeg)
    }

    /**
     * Return a BigInt, whose value is ((this ** (@p n)) % (@p m)).
     * The result is rounding towards to zero.
     *
     * @param n: power to raise this BigInt to.
     * @param m: the modulus, None means no modular operation.
     *
     * @return: the result of ((this ** (@p n)) % (@p m).
     *
     * @throw IllegalArgumentException if @p n < 0;
     * @throw ArithmeticException if @p m equals to zero.
     */
    public func modPow(n: BigInt, m!: ?BigInt = None): BigInt {
        if (n.sign == -1) {
            throw IllegalArgumentException("Invalid argument 'n': exponent cannot be negative.")
        }
        if (m?.sign == 0) {
            throw ArithmeticException("Division by zero.")
        }
        if (m?.int == 1 && m?.intArr.size == 0) {
            return BigInt(0, EMPTY_ARRAY, false)
        }
        if (n.sign == 0) {
            return BigInt(1, EMPTY_ARRAY, false)
        }
        if (sign == 0) {
            return BigInt(0, EMPTY_ARRAY, false)
        }
        let isNeg = ((n.int & 1) == 1 && negSign)
        if (int == 1 && intArr.size == 0) {
            return BigInt(1, EMPTY_ARRAY, isNeg)
        }
        var (powerInt, powerArr) = modOption(int, intArr, m)
        if (powerInt == 0 && powerArr.size == 0) {
            return BigInt(0, EMPTY_ARRAY, false)
        }
        if (let Some(m_) <- m) {
            if (m_.intArr.size > 0 && (m_.int & 1u64) == 1u64) {
                let (rInt, rArr) = modPowMontgomery(powerInt, powerArr, n.int, n.intArr, m_.int, m_.intArr)
                if (rInt == 0 && rArr.size == 0) {
                    return BigInt(0, EMPTY_ARRAY, false)
                }
                return BigInt(rInt, rArr, isNeg)
            }
        }
        let totalBits = absBitLen(n.int, n.intArr)
        var resultInt: UInt64 = 1
        var resultArr: Array<UInt32> = EMPTY_ARRAY
        var bit = 0
        while (bit < totalBits) {
            if (getAbsBit(n.int, n.intArr, bit)) {
                (resultInt, resultArr) = mul(resultInt, resultArr, powerInt, powerArr)
                (resultInt, resultArr) = modOption(resultInt, resultArr, m)
            }
            bit += 1
            if (bit < totalBits) {
                (powerInt, powerArr) = sqr(powerInt, powerArr)
                (powerInt, powerArr) = modOption(powerInt, powerArr, m)
                if (powerInt == 0 && powerArr.size == 0) {
                    // Remaining bits will multiply or keep 0 as power; if any higher bit is set, result becomes 0.
                    return BigInt(0, EMPTY_ARRAY, false)
                }
            }
        }
        if (resultInt == 0 && resultArr.size == 0) {
            return BigInt(0, EMPTY_ARRAY, false)
        }
        return BigInt(resultInt, resultArr, isNeg)
    }

    /**
     * Return a BigInt, whose value is (this & (@p other)).
     *
     * @param other: value to be AND'ed with this BigInt.
     *
     * @return: the result of (this & (@p other)).
     */
    public operator func &(other: BigInt): BigInt {
        if (sign == 0 || other.sign == 0) {
            return BigInt(0, EMPTY_ARRAY, false)
        }
        if (negSign == other.negSign) {
            // _abs means the absolute value
            // x_abs & y_abs
            if (!negSign) {
                let (rInt, rArr) = and(int, intArr, other.int, other.intArr)
                return BigInt(rInt, rArr, false)
            }
            // ((x_abs - 1) | (y_abs - 1)) + 1
            let (rInt, rArr) = subOneOrOrXor(int, intArr, other.int, other.intArr, Or)
            let (rIntPlus, rArrPlus) = addOneAndOverSize(rInt, normalize(rArr))
            return BigInt(rIntPlus, rArrPlus, true)
        }
        // x_abs & !(y_abs - 1)
        // &, the size of the result array is up to the size of x_abs
        if (!negSign) {
            let (intSubOne, rArr) = resetSizeAndSubOne(other.int, other.intArr, intArr.size, true)
            let rInt = !intSubOne & int
            for (i in 0..intArr.size) {
                rArr[i] = !rArr[i] & intArr[i]
            }
            return BigInt(rInt, normalize(rArr), false)
        }
        // y_abs & !(x_abs - 1)
        // &, the size of the result array is up to the size of y_abs
        let (intSubOne, rArr) = resetSizeAndSubOne(int, intArr, other.intArr.size, true)
        let rInt = !intSubOne & other.int
        for (i in 0..other.intArr.size) {
            rArr[i] = !rArr[i] & other.intArr[i]
        }
        return BigInt(rInt, normalize(rArr), false)
    }

    /**
     * Return a BigInt, whose value is (this | (@p other)).
     *
     * @param other: value to be OR'ed with this BigInt.
     *
     * @return: the result of (this | (@p other)).
     */
    public operator func |(other: BigInt): BigInt {
        if (sign == 0) {
            return BigInt(other.int, other.intArr.clone(), other.negSign)
        }
        if (other.sign == 0) {
            return BigInt(int, intArr.clone(), negSign)
        }
        if (negSign == other.negSign) {
            // _abs means the absolute value
            // x_abs | y_abs
            if (!negSign) {
                let (rInt, rArr) = orOrXor(this, other, Or)
                return BigInt(rInt, rArr, false)
            }
            // ((x_abs - 1) & (y_abs - 1)) + 1
            let (rInt, rArr) = subOneAnd(int, intArr, other.int, other.intArr)
            let (rIntPlus, rArrPlus) = addOneAndOverSize(rInt, normalize(rArr))
            return BigInt(rIntPlus, rArrPlus, true)
        }
        // (!x_abs & (y_abs - 1)) + 1
        // &, the size of the result array is up to the size of (y_abs - 1)
        let rInt: UInt64
        let intSubOne: UInt64
        let rArr: Array<UInt32>
        if (!negSign) {
            (intSubOne, rArr) = subOne(other.int, other.intArr, true)
            rInt = !int & intSubOne
            for (i in 0..min(rArr.size, intArr.size)) {
                rArr[i] = !intArr[i] & rArr[i]
            }
        // (!y_abs & (x_abs - 1)) + 1
        // &, the size of the result array is up to the size of (x_abs - 1)
        } else {
            (intSubOne, rArr) = subOne(int, intArr, true)
            rInt = !other.int & intSubOne
            for (i in 0..min(rArr.size, other.intArr.size)) {
                rArr[i] = !other.intArr[i] & rArr[i]
            }
        }
        let (rIntPlus, rArrPlus) = addOneAndOverSize(rInt, normalize(rArr))
        return BigInt(rIntPlus, rArrPlus, true)
    }

    /**
     * Return a BigInt, whose value is (this ^ (@p other)).
     *
     * @param other: value to be XOR'ed with this BigInt.
     *
     * @return: the result of (this ^ (@p other)).
     */
    public operator func ^(other: BigInt): BigInt {
        if (sign == 0) {
            return BigInt(other.int, other.intArr.clone(), other.negSign)
        }
        if (other.sign == 0) {
            return BigInt(int, intArr.clone(), negSign)
        }
        if (negSign == other.negSign) {
            // _abs means the absolute value
            // x_abs ^ y_abs
            if (!negSign) {
                let (rInt, rArr) = orOrXor(this, other, Xor)
                return BigInt(rInt, normalize(rArr), false)
            }
            // (x_abs - 1) ^ (y_abs - 1)
            let (rInt, rArr) = subOneOrOrXor(int, intArr, other.int, other.intArr, Xor)
            return BigInt(rInt, normalize(rArr), false)
        }
        // (x_abs ^ (y_abs - 1)) + 1
        // ^, the size of the result array is up to the size of the longer one in (x_abs and (y_abs - 1))
        let rInt: UInt64
        let intSubOne: UInt64
        let rArr: Array<UInt32>
        let (maxSize, minSize) = if (intArr.size >= other.intArr.size) {
            (intArr.size, other.intArr.size)
        } else {
            (other.intArr.size, intArr.size)
        }
        if (!negSign) {
            (intSubOne, rArr) = resetSizeAndSubOne(other.int, other.intArr, maxSize, true)
            rInt = int ^ intSubOne
            for (i in 0..minSize) {
                rArr[i] = intArr[i] ^ rArr[i]
            }
            if (intArr.size >= other.intArr.size) {
                intArr.copyTo(rArr, minSize, minSize, maxSize - minSize)
            }
        // (y_abs ^ (x_abs - 1)) + 1
        // ^, the size of the result array is up to the size of the longer one in (y_abs and (x_abs - 1))
        } else {
            (intSubOne, rArr) = resetSizeAndSubOne(int, intArr, maxSize, true)
            rInt = other.int ^ intSubOne
            for (i in 0..minSize) {
                rArr[i] = other.intArr[i] ^ rArr[i]
            }
            if (intArr.size < other.intArr.size) {
                other.intArr.copyTo(rArr, minSize, minSize, maxSize - minSize)
            }
        }
        let (rIntPlus, rArrPlus) = addOneAndOverSize(rInt, normalize(rArr))
        return BigInt(rIntPlus, rArrPlus, true)
    }

    /**
     * Return a BigInt, whose value is (! this).
     *
     * @return: the result of (! this).
     */
    public operator func !(): BigInt {
        // x_abs + 1
        if (!negSign) {
            let (rInt, rArr) = addOneAndOverSize(int, intArr.clone())
            return BigInt(rInt, rArr, true)
        }
        // x_abs - 1
        let (rInt, rArr) = subOne(int, intArr, true)
        return BigInt(rInt, normalize(rArr), false)
    }

    /**
     * Return a BigInt by shifting this BigInt right n bits.
     *
     * @param: the number of bit to shift.
     *
     * @throw ArithmeticException if @p n < 0.
     */
    public operator func >>(n: Int64): BigInt {
        if (n < 0) {
            throw ArithmeticException("Invalid argument 'n': must be non-negative.")
        }
        if (sign == 0) {
            return BigInt(0, EMPTY_ARRAY, false)
        }
        // ((x_abs - 1) >> n) + 1
        let (intT, intArrT) = if (negSign) {
            subOne(int, intArr, false)
        // x_abs >> n
        } else {
            (int, intArr)
        }
        var leadingZeros = if (intArrT.size > 0) {
            Int64(leadingZeros(intArrT[intArrT.size - 1]))
        } else {
            0
        }
        var (deltaSize, shift) = deltaSizeAndU32Shift(n)
        let delta = deltaSize
        if (shift >= 32 - leadingZeros) {
            deltaSize += 1
        }
        let rArr = if (intArrT.size - deltaSize > 0) {
            Array<UInt32>(intArrT.size - deltaSize, repeat: 0)
        } else {
            EMPTY_ARRAY
        }
        var carryRight: UInt32 = 0
        for (i in intArrT.size - 1..=delta : -1) {
            let shiftResult = (intArrT[i] >> shift) | carryRight
            carryRight = if (shift > 0) {
                intArrT[i] << (32 - shift)
            } else {
                0
            }
            if (i - delta >= rArr.size) {
                continue
            }
            rArr[i - delta] = shiftResult
        }
        let rInt = shiftRightToUInt64(intT, intArrT, delta, shift, carryRight)
        // x_abs >> n
        if (!negSign) {
            return BigInt(rInt, rArr, false)
        }
        // ((x_abs - 1) >> n) + 1
        let (rIntPlus, rArrPlus) = addOneAndOverSize(rInt, normalize(rArr))
        return BigInt(rIntPlus, rArrPlus, true)
    }

    /**
     * Return a BigInt by shifting this BigInt right n bits.
     *
     * @param: the number of bit to shift.
     *
     * @throw ArithmeticException if @p n < 0.
     */
    public operator func <<(n: Int64): BigInt {
        if (n < 0) {
            throw ArithmeticException("Invalid argument 'n': must be non-negative.")
        }
        if (sign == 0) {
            return BigInt(0, EMPTY_ARRAY, false)
        }
        if (n == 0) {
            return BigInt(int, intArr.clone(), negSign)
        }
        if (n < 32) {
            if (intArr.size == 0) {
                if (n <= Int64(leadingZeros(int))) {
                    return BigInt(int << n, EMPTY_ARRAY, negSign)
                }
                return BigInt(int << n, Array<UInt32>(1, repeat: UInt32(int >> (64 - n))), negSign)
            }
            let (rInt, rArr) = shiftLeftSmall(int, intArr, n)
            return BigInt(rInt, rArr, negSign)
        }
        var leadingZeros = if (intArr.size > 0) {
            Int64(leadingZeros(intArr[intArr.size - 1]))
        } else {
            Int64(leadingZeros(int))
        }
        if (n <= leadingZeros && intArr.size == 0) {
            return BigInt(int << n, EMPTY_ARRAY, negSign)
        }
        var (deltaSize, shift32) = deltaSizeAndU32Shift(n)
        if (shift32 > leadingZeros) {
            deltaSize += 1
        }
        let rArr = Array<UInt32>(intArr.size + deltaSize, repeat: 0)
        intArr.copyTo(rArr, 0, 0, intArr.size)
        let (rInt, _) = shiftLeftInSitu(int, rArr, n, deltaSize)
        return BigInt(rInt, normalize(rArr), negSign)
    }

    /**
     * Report whether this BigInt is equal to another BigInt.
     *
     * @param other: the BigInt for comparison.
     *
     * @return: true if this BigInt is equal to @p other, otherwise false.
     */
    public operator func ==(other: BigInt): Bool {
        return this.sign == other.sign && this.int == other.int && this.intArr == other.intArr
    }

    /**
     * Report whether this BigInt is not equal to another BigInt.
     *
     * @param other: the BigInt for comparison.
     *
     * @return: true if this BigInt is not equal to @p other, otherwise false.
     */
    public operator func !=(other: BigInt): Bool {
        return !(this == other)
    }

    /**
     * Report whether this BigInt is greater than another BigInt.
     *
     * @param other: the BigInt for comparison.
     *
     * @return: true if this BigInt is greater than @p other, otherwise false.
     */
    public operator func >(other: BigInt): Bool {
        if (this.sign > other.sign) {
            return true
        }
        if (this.sign < other.sign) {
            return false
        }
        let c = compareAbsArr(this.intArr, other.intArr, 0)
        if (c * this.sign > 0) {
            return true
        }
        if (c == 0 && ((this.int > other.int && this.sign > 0) || (this.int < other.int && this.sign < 0))) {
            return true
        }
        return false
    }

    /**
     * Report whether this BigInt is greater than or equal to another BigInt.
     *
     * @param other: the BigInt for comparison.
     *
     * @return: true if this BigInt is greater than or equal to @p other, otherwise false.
     */
    public operator func >=(other: BigInt): Bool {
        if (this.sign > other.sign) {
            return true
        }
        if (this.sign < other.sign) {
            return false
        }
        if (this.sign == 0) {
            return true
        }
        let c = compareAbsArr(this.intArr, other.intArr, 0)
        if (c * this.sign > 0) {
            return true
        }
        if (c == 0 && ((this.int >= other.int && this.sign >= 0) || (this.int <= other.int && this.sign <= 0))) {
            return true
        }
        return false
    }

    /**
     * Report whether this BigInt is less than another BigInt.
     *
     * @param other: the BigInt for comparison.
     *
     * @return: true if this BigInt is less than @p other, otherwise false.
     */
    public operator func <(other: BigInt): Bool {
        return !(this >= other)
    }

    /**
     * Report whether this BigInt is less than or equal to another BigInt.
     *
     * @param other: the BigInt for comparison.
     *
     * @return: true if this BigInt is less than or equal to @p other, otherwise false.
     */
    public operator func <=(other: BigInt): Bool {
        return !(this > other)
    }

    /**
     * Compare the relationship between this BigInt and another BigInt.
     *
     * @param other: the BigInt for comparison
     *
     * @return: the relationship between two BigInt instances.
     */
    public func compare(other: BigInt): Ordering {
        match {
            case this < other => Ordering.LT
            case this > other => Ordering.GT
            case _ => Ordering.EQ
        }
    }

    /**
     * Obtain the hash value of this BigInt.
     *
     * @return: hash value of this BigInt.
     */
    @OverflowWrapping
    public func hashCode(): Int64 {
        var hashCode: UInt64 = 0
        for (i in intArr.size - 1..=0 : -1) {
            hashCode *= 31
            hashCode += UInt64(intArr[i])
        }
        hashCode *= 31
        hashCode += int >> 32
        hashCode *= 31
        hashCode += int & 0xFFFF_FFFF
        return Int64(hashCode)
    }

    /**
     * Return this BigInt as a decimal-based string.
     *
     * @return: the string representation of this BigDecimal.
     */
    public func toString(): String {
        return convertToString(10)
    }

    /**
     * Return a byte array of the two's-complement representation of this BigInteger.
     * The byte array is in big-endian byte-order.
     */
    public func toBytes(): Array<Byte> {
        if (sign == 0) {
            return Array<Byte>(1, repeat: 0)
        }
        if (!negSign) {
            if (intArr.size == 0) {
                let byteArr = Array<Byte>(Int64((64 - leadingZeros(int)) / 8) + 1, repeat: 0)
                fromU64ToBigBytes(byteArr, int)
                return byteArr
            }
            let byteArr = Array<Byte>(intArr.size * 4 + Int64((64 - leadingZeros(intArr[intArr.size - 1])) / 8) + 1,
                repeat: 0)
            fromU64ToBigBytes(byteArr[byteArr.size - 8..], int)
            fromSmallU32ArrayToBigBytes(byteArr[..byteArr.size - 8], intArr)
            return byteArr
        }
        // x < 0, if x_abs == 2**(8*n-1), n is a postive integer
        //  x's byteArr.size == x_abs's byteArr.size - 1
        //  such as: x = -128, x's byteArr: [128]
        //                 x_abs's byteArr: [0, 128]
        if (intArr.size == 0) {
            let bitLen = 64 - leadingZeros(int)
            let byteArr = if ((bitLen & 0b111) == 0 && (int ^ (1 << (bitLen - 1))) == 0) {
                Array<Byte>(Int64(bitLen / 8), repeat: 0)
            } else {
                Array<Byte>(Int64(bitLen / 8) + 1, repeat: 0)
            }
            fromU64ToBigBytes(byteArr, int)
            return compToMag(byteArr)
        }
        let mostSignificantUInt32 = intArr[intArr.size - 1]
        let bitLen = 32 - leadingZeros(mostSignificantUInt32)
        // 32/8 = 4
        let byteArr = if ((bitLen & 0b111) == 0 && (mostSignificantUInt32 ^ (1 << (bitLen - 1))) == 0 &&
            int == 0 && isAllZero(intArr[..intArr.size - 1])) {
            Array<Byte>(intArr.size * 4 + Int64(bitLen / 8) + 4, repeat: 0)
        } else {
            Array<Byte>(intArr.size * 4 + Int64(bitLen / 8) + 5, repeat: 0)
        }
        fromU64ToBigBytes(byteArr[byteArr.size - 8..], int)
        fromSmallU32ArrayToBigBytes(byteArr[..byteArr.size - 8], intArr)
        return compToMag(byteArr)
    }

    /**
     * Return the String representation of this BigInteger in the given radix.
     *
     * @param radix: the radix of this BigInt.
     *
     * @return: string representation of this BigInteger in the given radix.
     *
     * @throws IllegalArgumentException if @p radix does not in the range of [2, 36]
     */
    func convertToString(radix: Int64): String {
        if (radix < 2 || radix > 36) {
            throw IllegalArgumentException("Invalid argument 'radix': must be in range [2, 36].")
        }
        if (int == 0 && intArr.size == 0) {
            return "0"
        }

        var begin = 0
        if (intArr.size == 0) {
            let absStrSize = calculateBaseStrSize(radix)
            let stringUtf8Arr = Array<Byte>(absStrSize + 1, repeat: b'0')
            begin = toBaseString(stringUtf8Arr, absStrSize, int, UInt64(radix))
            if (negSign) {
                stringUtf8Arr[begin] = b'-'
                begin--
            }
            begin++
            return unsafe { String.fromUtf8Unchecked(stringUtf8Arr[begin..]) }
        }

        let (digits, anyBase) = calculateLenAndBase(UInt64(radix))
        let stringArr = Array<UInt64>(calculateStrArrSize(anyBase), repeat: 0)
        let stringArrBound = calculateStrArr(stringArr, this, 1, anyBase)
        let stringUtf8Arr = Array<Byte>(stringArrBound * digits + 1, repeat: b'0')
        begin = toBaseString(stringUtf8Arr, digits, stringArr[stringArrBound - 1], UInt64(radix))
        if (negSign) {
            stringUtf8Arr[begin] = b'-'
            begin--
        }
        begin++
        for (i in stringArrBound - 2..=0 : -1) {
            toBaseString(stringUtf8Arr, digits * (stringArrBound - i), stringArr[i], UInt64(radix))
        }
        return unsafe { String.fromUtf8Unchecked(stringUtf8Arr[begin..]) }
    }

    /**
     * Converts this BigInt to a Int8.
     *
     * @param overflowHandling: handling policy when overflow occurs.
     *
     * @return: the corresponding Int8 value is returned based on the overflow handling.
     *
     * @throws OverflowException if the value of the BigInt exceeds the range of Int8 and the overflow handling of Throwing is selected
     */
    public func toInt8(overflowHandling!: OverflowStrategy = Throwing): Int8 {
        if (this.intArr.isEmpty()) {
            if (!this.negSign && this.int <= 127) {
                return Int8(this.int)
            }
            if (this.negSign && this.int <= 128) {
                return Int8(-Int64(this.int))
            }
        }
        match (overflowHandling) {
            case Throwing => throw OverflowException("Value out of Int8 range.")
            case Wrapping => toInt8Wrapping()
            case Saturating =>
                if (this.negSign) {
                    Int8.Min
                } else {
                    Int8.Max
                }
        }
    }

    @OverflowWrapping
    private func toInt8Wrapping(): Int8 {
        if (!this.negSign) {
            return Int8(this.int)
        } else {
            let u: UInt8 = UInt8((this.int - 1) & 0xff)
            return Int8(!u)
        }
    }

    /**
     * Converts this BigInt to a Int16.
     *
     * @param overflowHandling: handling policy when overflow occurs.
     *
     * @return: the corresponding Int16 value is returned based on the overflow handling.
     *
     * @throws OverflowException if the value of the BigInt exceeds the range of Int16 and the overflow handling of Throwing is selected
     */
    public func toInt16(overflowHandling!: OverflowStrategy = Throwing): Int16 {
        if (this.intArr.isEmpty()) {
            if (!this.negSign && this.int <= 32767) {
                return Int16(this.int)
            }
            if (this.negSign && this.int <= 32768) {
                return Int16(-Int64(this.int))
            }
        }
        match (overflowHandling) {
            case Throwing => throw OverflowException("Value out of Int16 range.")
            case Wrapping => toInt16Wrapping()
            case Saturating =>
                if (this.negSign) {
                    Int16.Min
                } else {
                    Int16.Max
                }
        }
    }

    @OverflowWrapping
    private func toInt16Wrapping(): Int16 {
        if (!this.negSign) {
            return Int16(this.int)
        } else {
            let u: UInt16 = UInt16((this.int - 1) & 0xffff)
            return Int16(!u)
        }
    }

    /**
     * Converts this BigInt to a Int32.
     *
     * @param overflowHandling: handling policy when overflow occurs.
     *
     * @return: the corresponding Int32 value is returned based on the overflow handling.
     *
     * @throws OverflowException if the value of the BigInt exceeds the range of Int32 and the overflow handling of Throwing is selected
     */
    public func toInt32(overflowHandling!: OverflowStrategy = Throwing): Int32 {
        if (this.intArr.isEmpty()) {
            if (!this.negSign && this.int <= 2147483647) {
                return Int32(this.int)
            }
            if (this.negSign && this.int <= 2147483648) {
                return Int32(-Int64(this.int))
            }
        }
        match (overflowHandling) {
            case Throwing => throw OverflowException("Value out of Int32 range.")
            case Wrapping => toInt32Wrapping()
            case Saturating =>
                if (this.negSign) {
                    Int32.Min
                } else {
                    Int32.Max
                }
        }
    }

    @OverflowWrapping
    private func toInt32Wrapping(): Int32 {
        if (!this.negSign) {
            return Int32(this.int)
        } else {
            let u: UInt32 = UInt32((this.int - 1) & 0xffffffff)
            return Int32(!u)
        }
    }

    /**
     * Converts this BigInt to a Int64.
     *
     * @param overflowHandling: handling policy when overflow occurs.
     *
     * @return: the corresponding Int64 value is returned based on the overflow handling.
     *
     * @throws OverflowException if the value of the BigInt exceeds the range of Int64 and the overflow handling of Throwing is selected
     */
    public func toInt64(overflowHandling!: OverflowStrategy = Throwing): Int64 {
        if (this.intArr.isEmpty()) {
            if (!this.negSign && this.int <= 9223372036854775807) {
                return Int64(this.int)
            }
            if (this.negSign && this.int < 9223372036854775808) {
                return -Int64(this.int)
            }
            if (this.negSign && this.int == 9223372036854775808) {
                return Int64.Min
            }
        }
        match (overflowHandling) {
            case Throwing => throw OverflowException("Value out of Int64 range.")
            case Wrapping => toInt64Wrapping()
            case Saturating =>
                if (this.negSign) {
                    Int64.Min
                } else {
                    Int64.Max
                }
        }
    }

    @OverflowWrapping
    private func toInt64Wrapping(): Int64 {
        if (!this.negSign) {
            return Int64(this.int)
        } else {
            let u: UInt64 = (this.int - 1) & 0xffffffffffffffff
            return Int64(!u)
        }
    }

    public func toIntNative(overflowHandling!: OverflowStrategy = Throwing): IntNative {
        let len: IntNative = intNativeLen()
        return match (len) {
            case 19 => IntNative(this.toInt64(overflowHandling: overflowHandling))
            case 10 => IntNative(this.toInt32(overflowHandling: overflowHandling))
            case _ => throw Exception("Internal error: unrecognized IntNative length.")
        }
    }

    public func toFloat16(): Float16 {
        return Decimal(this).toFloat16()
    }

    public func toFloat32(): Float32 {
        return Decimal(this).toFloat32()
    }

    public func toFloat64(): Float64 {
        return Decimal(this).toFloat64()
    }

    private func intNativeLen(): IntNative {
        var num: IntNative = 0
        var n: IntNative = IntNative.Max
        while (n != 0) {
            n /= 10
            num += 1
        }
        return num
    }

    /**
     * Converts this BigInt to a UInt8.
     *
     * @param overflowHandling: handling policy when overflow occurs.
     *
     * @return: the corresponding UInt8 value is returned based on the overflow handling.
     *
     * @throws OverflowException if the value of the BigInt exceeds the range of UInt8 and the overflow handling of Throwing is selected
     */
    public func toUInt8(overflowHandling!: OverflowStrategy = Throwing): UInt8 {
        if (this.intArr.isEmpty() && !this.negSign && this.int <= 255) {
            return UInt8(this.int)
        }
        match (overflowHandling) {
            case Throwing => throw OverflowException("Value out of UInt8 range.")
            case Wrapping => toUInt8Wrapping()
            case Saturating =>
                if (this.negSign) {
                    UInt8.Min
                } else {
                    UInt8.Max
                }
        }
    }

    @OverflowWrapping
    private func toUInt8Wrapping(): UInt8 {
        if (!this.negSign) {
            return UInt8(this.int)
        } else {
            let u: UInt8 = !UInt8((this.int - 1) & 0xff)
            return u
        }
    }

    /**
     * Converts this BigInt to a UInt16.
     *
     * @param overflowHandling: handling policy when overflow occurs.
     *
     * @return: the corresponding UInt16 value is returned based on the overflow handling.
     *
     * @throws OverflowException if the value of the BigInt exceeds the range of UInt16 and the overflow handling of Throwing is selected
     */
    public func toUInt16(overflowHandling!: OverflowStrategy = Throwing): UInt16 {
        if (this.intArr.isEmpty() && !this.negSign && this.int <= 65535) {
            return UInt16(this.int)
        }
        match (overflowHandling) {
            case Throwing => throw OverflowException("Value out of UInt16 range.")
            case Wrapping => toUInt16Wrapping()
            case Saturating =>
                if (this.negSign) {
                    UInt16.Min
                } else {
                    UInt16.Max
                }
        }
    }

    @OverflowWrapping
    private func toUInt16Wrapping(): UInt16 {
        if (!this.negSign) {
            return UInt16(this.int)
        } else {
            let u: UInt16 = !UInt16((this.int - 1) & 0xffff)
            return u
        }
    }

    /**
     * Converts this BigInt to a UInt32.
     *
     * @param overflowHandling: handling policy when overflow occurs.
     *
     * @return: the corresponding UInt32 value is returned based on the overflow handling.
     *
     * @throws OverflowException if the value of the BigInt exceeds the range of UInt32 and the overflow handling of Throwing is selected
     */
    public func toUInt32(overflowHandling!: OverflowStrategy = Throwing): UInt32 {
        if (this.intArr.isEmpty() && !this.negSign && this.int <= 4294967295) {
            return UInt32(this.int)
        }
        match (overflowHandling) {
            case Throwing => throw OverflowException("Value out of UInt32 range.")
            case Wrapping => toUInt32Wrapping()
            case Saturating =>
                if (this.negSign) {
                    UInt32.Min
                } else {
                    UInt32.Max
                }
        }
    }

    @OverflowWrapping
    private func toUInt32Wrapping(): UInt32 {
        if (!this.negSign) {
            return UInt32(this.int)
        } else {
            let u: UInt32 = !UInt32((this.int - 1) & 0xffffffff)
            return u
        }
    }

    /**
     * Converts this BigInt to a UInt64.
     *
     * @param overflowHandling: handling policy when overflow occurs.
     *
     * @return: the corresponding UInt64 value is returned based on the overflow handling.
     *
     * @throws OverflowException if the value of the BigInt exceeds the range of UInt64 and the overflow handling of Throwing is selected
     */
    public func toUInt64(overflowHandling!: OverflowStrategy = Throwing): UInt64 {
        if (this.intArr.isEmpty() && !this.negSign) {
            return this.int
        }
        match (overflowHandling) {
            case Throwing => throw OverflowException("Value out of UInt64 range.")
            case Wrapping => toUInt64Wrapping()
            case Saturating =>
                if (this.negSign) {
                    UInt64.Min
                } else {
                    UInt64.Max
                }
        }
    }

    @OverflowWrapping
    private func toUInt64Wrapping(): UInt64 {
        if (!this.negSign) {
            return this.int
        } else {
            let u: UInt64 = !(this.int - 1)
            return u
        }
    }

    public func toUIntNative(overflowHandling!: OverflowStrategy = Throwing): UIntNative {
        let len: UIntNative = uintNativeLen()
        return match (len) {
            case 20 => UIntNative(this.toUInt64(overflowHandling: overflowHandling)) // 18446744073709551615
            case 10 => UIntNative(this.toUInt32(overflowHandling: overflowHandling)) // 4294967295
            case _ => throw Exception("Internal error: unrecognized UIntNative length.")
        }
    }

    private func uintNativeLen(): UIntNative {
        var num: UIntNative = 0
        var n: UIntNative = UIntNative.Max
        while (n != 0) {
            n /= 10
            num += 1
        }
        return num
    }

    // calculate the size need to store string
    // log_{2^m}(2^(32*(intArr.size+2))), round up
    private func calculateStrArrSize(anyBase: UInt64): Int64 {
        let powerOfTwo = 64 - leadingZeros(anyBase) - 1
        return (32 * (intArr.size + 2) / Int64(powerOfTwo) + 1)
    }

    private func calculateBaseStrSize(base: Int64): Int64 {
        let u64Base = UInt64(base)
        var n: UInt64 = 1
        var uInt = int / u64Base + 1
        var size = 1
        while (n < uInt) {
            size++
            n *= u64Base
        }
        return size
    }

    func isPowerOfTwo(): Bool {
        if (intArr.size == 0) {
            return (UInt64(1) << trailingZeros(int)) == int
        } else {
            if (int != 0) {
                return false
            }
            for (i in 0..intArr.size - 1) {
                if (intArr[i] != 0) {
                    return false
                }
            }
            return (UInt32(1) << trailingZeros(intArr[intArr.size - 1])) == intArr[intArr.size - 1]
        }
    }

    func div(thatInt: UInt64, thatArr: Array<UInt32>, thatNegSign: Bool): (UInt64, Array<UInt32>, Bool) {
        if (thatInt == 0 && thatArr.size == 0) {
            throw ArithmeticException("Division by zero.")
        }
        if (this.sign == 0) {
            return (0, EMPTY_ARRAY, false)
        }
        if (this.intArr.size == 0 && thatArr.size == 0) {
            let q = this.int / thatInt
            return (q, EMPTY_ARRAY, q != 0 && this.negSign != thatNegSign)
        }
        let c = compareAbsArr(this.intArr, thatArr, 0)
        if (c == 0) {
            if (this.int >= thatInt) {
                return (1, EMPTY_ARRAY, this.negSign != thatNegSign)
            }
            return (0, EMPTY_ARRAY, false)
        }
        if (c == -1) {
            return (0, EMPTY_ARRAY, false)
        }
        let rArr: Array<UInt32>
        let rInt: UInt64
        if (thatArr.size == 0) {
            // if the bit length of the abs of divisor does not exceed 32 bits
            if (thatInt <= 0xFFFF_FFFF) {
                // because it's up to 64 bits, it has to be calculated separately
                // dividend: rem*2^64 + this.int
                // divisor:  that.int
                //
                // division / :
                //       (ab+c)/d = (ab/d + c/d + (ab%d+c%d)/d)
                //                = a*(b/d) + a*(b%d)/d + c/d + (ab%d+c%d)/d
                let rem: UInt64
                (rArr, rem) = divByUInt32InSitu(this.intArr.clone(), thatInt)
                let q63 = 0x8000_0000_0000_0000 / thatInt
                let r63 = 0x8000_0000_0000_0000 % thatInt
                // rem < thatInt <= 0xFFFF_FFFF and r63 < thatInt, so rem * r63 < thatInt^2 < 2^64.
                let remR63 = rem * r63
                let qRemR63 = remR63 / thatInt
                let mRemR63 = remR63 % thatInt
                let remInt0 = (2 * mRemR63) % thatInt
                // (ab+c)/d without overflowing 2 * rem * r63
                rInt = 2 * rem * q63 + 2 * qRemR63 + (2 * mRemR63) / thatInt + (this.int / thatInt) +
                    (this.int % thatInt + remInt0) / thatInt
            } else {
                (rInt, rArr, _, _) = knuthDivAndMod(thatInt, needMod: false)
            }
        // otherwise, use O(1) exact top-63-bit interval fast path before Knuth division
        } else {
            let nA = this.intArr.size
            let nB = thatArr.size
            if (nA - nB <= 2) {
                let topFull = nA + 1
                let a2 = unsafe { UInt64(this.intArr.getUnchecked(nA - 1)) }
                let a1 = getLimbU64(this.int, this.intArr, topFull - 1)
                let a0 = getLimbU64(this.int, this.intArr, topFull - 2)
                let b2 = getLimbU64(thatInt, thatArr, topFull)
                let b1 = getLimbU64(thatInt, thatArr, topFull - 1)
                let b0 = getLimbU64(thatInt, thatArr, topFull - 2)
                let lz = Int64(leadingZeros(UInt32(a2)))
                let aTop: UInt64
                let bTop: UInt64
                if (lz == 0) {
                    aTop = (a2 << 31) | (a1 >> 1)
                    bTop = (b2 << 31) | (b1 >> 1)
                } else if (lz == 1) {
                    aTop = (a2 << 32) | a1
                    bTop = (b2 << 32) | b1
                } else {
                    let s2 = 31 + lz
                    let s1 = lz - 1
                    let s0 = 33 - lz
                    aTop = (a2 << s2) | (a1 << s1) | (a0 >> s0)
                    bTop = (b2 << s2) | (b1 << s1) | (b0 >> s0)
                }
                // A = aTop * 2^k + aLow, B = bTop * 2^k + bLow with 0 <= aLow, bLow < 2^k and bTop <= aTop < 2^63.
                // Exact interval bound: aTop / (bTop + 1) <= floor(A / B) <= aTop / bTop.
                if (bTop > 0) {
                    let qHigh = aTop / bTop
                    let qLow = aTop / (bTop + 1)
                    if (qHigh == qLow) {
                        return (qHigh, EMPTY_ARRAY, this.negSign != thatNegSign)
                    }
                }
            }
            (rInt, rArr, _, _) = knuthDivAndMod(thatInt, thatArr, needMod: false)
        }
        return (rInt, rArr, this.negSign != thatNegSign)
    }

    private func privateDivAndMod(thatInt: UInt64, thatArr: Array<UInt32>, thatNegSign: Bool): (UInt64, Array<UInt32>, 
        Bool, UInt64, Array<UInt32>, Bool) {
        if (thatInt == 0 && thatArr.size == 0) {
            throw ArithmeticException("Division by zero.")
        }
        if (this.sign == 0) {
            return (0, EMPTY_ARRAY, false, 0, EMPTY_ARRAY, false)
        }
        if (this.intArr.size == 0 && thatArr.size == 0) {
            let q = this.int / thatInt
            let rem = this.int % thatInt
            return (q, EMPTY_ARRAY, q != 0 && this.negSign != thatNegSign, rem, EMPTY_ARRAY, rem != 0 && this.negSign)
        }
        let c = compareAbsArr(this.intArr, thatArr, 0)
        if (c == 0) {
            if (this.int >= thatInt) {
                let rem = this.int - thatInt
                return (1, EMPTY_ARRAY, this.negSign != thatNegSign, rem, EMPTY_ARRAY, rem != 0 && this.negSign)
            }
            return (0, EMPTY_ARRAY, false, this.int, this.intArr.clone(), this.negSign)
        }
        if (c == -1) {
            return (0, EMPTY_ARRAY, false, this.int, this.intArr.clone(), this.negSign)
        }
        let rArr: Array<UInt32>
        let remArr: Array<UInt32>
        let rInt: UInt64
        let remInt: UInt64
        if (thatArr.size == 0) {
            // if the bit length of the abs of divisor does not exceed 32 bits
            if (thatInt <= 0xFFFF_FFFF) {
                let rem: UInt64
                (rArr, rem) = divByUInt32InSitu(this.intArr.clone(), thatInt)
                // because it's up to 64 bits, it has to be calculated separately
                // dividend: rem*2^64 + this.int
                // divisor:  thatInt
                //
                // division / :
                //       (ab+c)/d = (ab/d + c/d + (ab%d+c%d)/d)
                //                = a*(b/d) + a*(b%d)/d + c/d + (ab%d+c%d)/d
                // mod % :
                //       (ab+c)%d = ((ab)%d + c%d )%d
                //       ab%d     = ((a%d)*(b%d))%d
                //
                // ab%d and (ab+c)/d without overflowing 2 * rem * (2^63 % thatInt)
                let q63 = 0x8000_0000_0000_0000 / thatInt
                let r63 = 0x8000_0000_0000_0000 % thatInt
                let remR63 = rem * r63
                let qRemR63 = remR63 / thatInt
                let mRemR63 = remR63 % thatInt
                let remInt0 = (2 * mRemR63) % thatInt
                rInt = 2 * rem * q63 + 2 * qRemR63 + (2 * mRemR63) / thatInt + (this.int / thatInt) +
                    (this.int % thatInt + remInt0) / thatInt
                // (ab+c)%d
                remInt = (remInt0 + this.int % thatInt) % thatInt
                remArr = EMPTY_ARRAY
            } else {
                (rInt, rArr, remInt, remArr) = knuthDivAndMod(thatInt)
            }
        // otherwise, use Knuth division algorithm
        } else {
            (rInt, rArr, remInt, remArr) = knuthDivAndMod(thatInt, thatArr)
        }
        let qNegSign = !(rInt == 0 && rArr.size == 0) && (this.negSign != thatNegSign)
        let remNegSign = !(remInt == 0 && remArr.size == 0) && this.negSign
        return (rInt, rArr, qNegSign, remInt, remArr, remNegSign)
    }

    // if the bit length of the abs of divisor exceeds 64 bits
    private func knuthDivAndMod(thatInt: UInt64, thatArr: Array<UInt32>, needMod!: Bool = true): (UInt64, Array<UInt32>, 
        UInt64, Array<UInt32>) {
        let sizeDD = intArr.size + 1 + 2
        let sizeD = thatArr.size + 2
        // normalize, let the most significant UInt32 larger than 0x8000_0000
        let l = leadingZeros(thatArr[thatArr.size - 1])
        let normalizedDividend = knuthNormalize(sizeDD, this.int, this.intArr, l)
        let normalizedDivisor = knuthNormalize(sizeD, thatInt, thatArr, l)
        // initialize j
        var j = sizeDD - sizeD - 1
        // the quotient should be j+1 size, and UInt64 occupies two size
        // therefore, when j+1 is less than or equal to 2, no array is required
        var rArr: Array<UInt32> = EMPTY_ARRAY
        var rInt: UInt64 = 0
        if (j >= 2) {
            rArr = Array<UInt32>(j - 1, repeat: 0)
        }
        // loop
        while (j >= 0) {
            let q = knuthDivGuessQ(normalizedDividend, normalizedDivisor, sizeD, j)
            if (j >= 2) {
                rArr[j - 2] = UInt32(q)
            } else {
                rInt = rInt << 32
                rInt += q
            }
            j--
        }
        return finishKnuthDivAndMod(normalizedDividend, l, rInt, rArr, needMod)
    }

    // if the bit length of the abs of divisor exceeds 32 bits but does not exceed 64 bits
    private func knuthDivAndMod(that: UInt64, needMod!: Bool = true): (UInt64, Array<UInt32>, UInt64, Array<UInt32>) {
        let normalizedSize = intArr.size + 1 + 2
        let shift = leadingZeros(that)
        let normalizedDividend = knuthNormalize(normalizedSize, this.int, this.intArr, shift)
        let normalizedDivisor = that << shift
        var offset = intArr.size
        var quotientWords: Array<UInt32> = EMPTY_ARRAY
        var quotientTail: UInt64 = 0
        if (offset >= 2) {
            quotientWords = Array<UInt32>(offset - 1, repeat: 0)
        }
        while (offset >= 0) {
            let q = knuthDivGuessQ(normalizedDividend, normalizedDivisor, offset)
            if (offset >= 2) {
                quotientWords[offset - 2] = UInt32(q)
            } else {
                quotientTail = quotientTail << 32
                quotientTail += q
            }
            offset--
        }
        return finishKnuthDivAndMod(normalizedDividend, shift, quotientTail, quotientWords, needMod)
    }

    func compareMagnitude(that: BigInt): Int64 {
        let c = compareAbsArr(this.intArr, that.intArr, 0)
        if (c == 0) {
            return if (this.int > that.int) {
                1
            } else if (this.int < that.int) {
                -1
            } else {
                0
            }
        }
        return c
    }

    func compareDouble(that: BigInt): Int64 {
        let double = that << 1
        return -compareMagnitude(double)
    }

    func isOdd() {
        return (this.int & 1) == 1
    }
}

func finishKnuthDivAndMod(
    normalizedDividend: Array<UInt32>,
    shift: Int64,
    quotientTail: UInt64,
    quotientWords: Array<UInt32>,
    needMod: Bool
): (UInt64, Array<UInt32>, UInt64, Array<UInt32>) {
    let normalizedQuotientWords = normalize(quotientWords)
    if (!needMod) {
        return (quotientTail, normalizedQuotientWords, 0, EMPTY_ARRAY)
    }
    let remArr = shiftRightInSitu(normalizedDividend, shift)
    let remInt = UInt64(remArr[0]) + (UInt64(remArr[1]) << UINT32_BIT_WIDTH)
    return (quotientTail, normalizedQuotientWords, remInt, normalize(remArr[2..]))
}

/**
 * Return a BigInt, whose value is the absolute value of @p i BigInt.
 *
 * @return: a BigInt equals to abs(@p i).
 */
public func abs(i: BigInt): BigInt {
    return BigInt(i.int, i.intArr.clone(), false)
}

/**
 * Returns a BigInt, whose value is the square root of BigInt @p i.
 * The result is non-negative and rounding towards zero.
 *
 * @return: the result of sqrt(@p i).
 *
 * @throws IllegalArgumentException if this < 0.
 */
public func sqrt(i: BigInt): BigInt {
    if (i.sign == 0) {
        return BigInt(0, EMPTY_ARRAY, false)
    }
    if (i.negSign) {
        throw IllegalArgumentException("Invalid argument 'i': must be non-negative for square root.")
    }
    var xInt = i.int
    if (i.intArr.size == 0) {
        var y: UInt64 = if (xInt == 0xFFFF_FFFF_FFFF_FFFF) {
            0x8000_0000_0000_0000
        } else {
            (xInt + i.int / xInt) / 2
        }
        while (xInt > y) {
            xInt = y
            y = (xInt + i.int / xInt) / 2
        }
        return BigInt(xInt, EMPTY_ARRAY, false)
    }
    var xArr = Array<UInt32>(i.intArr.size + 1, repeat: 0)
    i.intArr.copyTo(xArr, 0, 0, i.intArr.size)
    // Newton's method
    // x = i
    // y = (x+i/x)/2
    // while (x>y) {
    //      x = y
    //      y = (x+i/x)/2
    // }
    let (qInt, qArr, _) = i.div(xInt, normalize(xArr), false)
    if (isNoLessThan(qInt, qArr, xInt, xArr)) {
        return BigInt(xInt, normalize(xArr), false)
    }
    let (resultInt, carry) = addUInt64(xInt, qInt)
    addInSitu(xArr, qArr, carry)
    // y = (x + i/x)/2
    (xInt, xArr) = divBy2Insitu(resultInt, xArr)
    while (true) {
        let (qInt, qArr, _) = i.div(xInt, normalize(xArr), false)
        if (isNoLessThan(qInt, qArr, xInt, xArr)) {
            break
        }
        let (resultInt, carry) = addUInt64(xInt, qInt)
        addInSitu(xArr, qArr, carry)
        // y = (x + i/x)/2
        (xInt, xArr) = divBy2Insitu(resultInt, xArr)
    }
    return BigInt(xInt, normalize(xArr), false)
}

/**
 * Return the greatest common divisor of @p i1 and @p i2.
 * The result is alway non-negtive.
 *
 * @param i1: value with which the gcd is to be computed;
 * @param i2: value with which the gcd is to be computed.
 *
 * @return: the greatest common divisor of @p i1 and @p i2.
 */
public func gcd(i1: BigInt, i2: BigInt): BigInt {
    if (i1.sign == 0) {
        return BigInt(i2.int, i2.intArr.clone(), false)
    }
    if (i2.sign == 0) {
        return BigInt(i1.int, i1.intArr.clone(), false)
    }
    let (i1Int, i1Arr) = gcd(i1.int, i1.intArr, i2.int, i2.intArr)
    return BigInt(i1Int, i1Arr, false)
}

/**
 * Return the least common multiple of @p i1 and @p i2.
 * The result is alway non-negtive.
 *
 * @param i1: value with which the lcm is to be computed;
 * @param i2: value with which the lcm is to be computed.
 *
 * @return: the least common multiple of @p i1 and @p i2.
 */
public func lcm(i1: BigInt, i2: BigInt): BigInt {
    if (i1.sign == 0 || i2.sign == 0) {
        return BigInt(0, EMPTY_ARRAY, false)
    }
    let (i1Int, i1Arr) = gcd(i1.int, i1.intArr, i2.int, i2.intArr)
    let (qInt, qArr, _) = i1.div(i1Int, i1Arr, false)
    let (rInt, rArr) = mul(qInt, qArr, i2.int, i2.intArr)
    return BigInt(rInt, rArr, false)
}

@Deprecated[message: "Use global function `public func countOnes(i: BigInt): Int64` instead."]
public func countOne(i: BigInt): Int64 {
    return countOnes(i)
}

/**
 * Calculate the number of one in the two's-complement binary,
 * which can present BigInt @p i with minmum of the number of bits.
 *
 * @param i: value that is calculated the number of one.
 *
 * @return: the number of one in the two's-complement binary of @p i.
 */
public func countOnes(i: BigInt): Int64 {
    if (i.sign == 0) {
        return 0
    }
    if (i.isPowerOfTwo()) {
        return 1
    }
    var count = 0
    if (!i.negSign) {
        count += countOnes(i.int)
        for (index in i.intArr.size - 1..=0 : -1) {
            count += countOnes(i.intArr[index])
        }
        return count
    }
    // such as: 5 to -5
    //          0101 -> 1010  -> 1011
    //         10 to -10
    //         01010 -> 10101 -> 10110
    if (i.intArr.size == 0) {
        count += countZero(i.int)
        return count + 1 - Int64(trailingZeros(i.int)) + 1
    }
    count += 64 - countOnes(i.int)
    for (index in i.intArr.size - 2..=0 : -1) {
        count += 32 - countOnes(i.intArr[index])
    }
    count += countZero(i.intArr[i.intArr.size - 1])
    var bTrailingZeros = Int64(trailingZeros(i.int))
    if (bTrailingZeros == 64) {
        var int32TrailingZeros = 0
        var index = 0
        do {
            int32TrailingZeros = Int64(trailingZeros(i.intArr[index]))
            bTrailingZeros += int32TrailingZeros
            index++
        } while (int32TrailingZeros == 32)
    }
    return count + 1 - bTrailingZeros + 1
}

/**
 * Obtains the number of consecutive 0s starting from the least significant bits.
 *
 * @param x some value.
 * @return number of consecutive 0s starting from the least significant bit of @p x.
 *
 */
public func trailingZeros(x: BigInt): Int64 {
    if (x.sign == 0) {
        return -1
    }
    if (x.int != 0) {
        return Int64(trailingZeros(x.int))
    }
    var index = 64
    for (i in 0..x.intArr.size) {
        if (x.intArr[i] == 0) {
            index += 32
        } else {
            index += Int64(trailingZeros(x.intArr[i]))
        }
    }
    return index
}

enum Operator {
    | Xor
    | Or

    func op(x: UInt64, y: UInt64): UInt64 {
        match (this) {
            case Xor => return x ^ y
            case Or => return x | y
        }
    }

    func op(x: UInt32, y: UInt32): UInt32 {
        match (this) {
            case Xor => return x ^ y
            case Or => return x | y
        }
    }
}

func countOnes(int64: UInt64): Int64 {
    var count64 = 0
    var val = int64
    while (val != 0) {
        count64 += Int64(val & 1)
        val >>= 1
    }
    return count64
}

func countOnes(int: UInt32): Int64 {
    var count32 = 0
    var val = int
    while (val != 0) {
        count32 += Int64(val & 1)
        val >>= 1
    }
    return count32
}

// count zero
// such as: 5: 101  return 1
//          8: 1000 return 3
func countZero(int64: UInt64): Int64 {
    var countZero64 = 0
    var val = int64
    while (val != 0) {
        countZero64 += Int64((val ^ 1) & 1)
        val >>= 1
    }
    return countZero64
}

func countZero(int: UInt32): Int64 {
    var countZero32 = 0
    var val = int
    while (val != 0) {
        countZero32 += Int64((val ^ 1) & 1)
        val >>= 1
    }
    return countZero32
}

func and(thisInt: UInt64, thisArr: Array<UInt32>, thatInt: UInt64, thatArr: Array<UInt32>): (UInt64, Array<UInt32>) {
    let rInt = thisInt & thatInt
    let size = min(thisArr.size, thatArr.size)
    if (size == 0) {
        return (rInt, EMPTY_ARRAY)
    }
    let rArr = Array<UInt32>(size, repeat: 0)
    for (i in 0..size) {
        rArr[i] = thisArr[i] & thatArr[i]
    }
    return (rInt, rArr)
}

func orOrXor(thisBig: BigInt, thatBig: BigInt, bitOperator: Operator): (UInt64, Array<UInt32>) {
    let rInt = bitOperator.op(thisBig.int, thatBig.int)
    if (thisBig.intArr.size == 0 && thatBig.intArr.size == 0) {
        return (rInt, EMPTY_ARRAY)
    }
    let rArr: Array<UInt32>
    if (thisBig.intArr.size > thatBig.intArr.size) {
        rArr = thisBig.intArr.clone()
        for (i in 0..thatBig.intArr.size) {
            rArr[i] = bitOperator.op(rArr[i], thatBig.intArr[i])
        }
    } else {
        rArr = thatBig.intArr.clone()
        for (i in 0..thisBig.intArr.size) {
            rArr[i] = bitOperator.op(rArr[i], thisBig.intArr[i])
        }
    }
    return (rInt, rArr)
}

func subOneAnd(thisInt: UInt64, thisArr: Array<UInt32>, thatInt: UInt64, thatArr: Array<UInt32>): (UInt64, Array<UInt32>) {
    var rInt: UInt64
    let rArr: Array<UInt32>
    let bitInt: UInt64
    let bitArr: Array<UInt32>
    if (thisArr.size < thatArr.size) {
        (rInt, rArr) = subOne(thisInt, thisArr, true)
        (bitInt, bitArr) = resetSizeAndSubOne(thatInt, thatArr, thisArr.size, false)
    } else {
        (rInt, rArr) = subOne(thatInt, thatArr, true)
        (bitInt, bitArr) = resetSizeAndSubOne(thisInt, thisArr, thatArr.size, false)
    }
    rInt &= bitInt
    for (i in 0..rArr.size) {
        rArr[i] &= bitArr[i]
    }
    return (rInt, rArr)
}

func subOneOrOrXor(thisInt: UInt64, thisArr: Array<UInt32>, thatInt: UInt64, thatArr: Array<UInt32>,
    bitOperator: Operator): (UInt64, Array<UInt32>) {
    var rInt: UInt64
    let rArr: Array<UInt32>
    let bitInt: UInt64
    let bitArr: Array<UInt32>
    if (thisArr.size > thatArr.size) {
        (rInt, rArr) = subOne(thisInt, thisArr, true)
        (bitInt, bitArr) = subOne(thatInt, thatArr, false)
    } else {
        (rInt, rArr) = subOne(thatInt, thatArr, true)
        (bitInt, bitArr) = subOne(thisInt, thisArr, false)
    }
    rInt = bitOperator.op(rInt, bitInt)
    for (i in 0..bitArr.size) {
        rArr[i] = bitOperator.op(rArr[i], bitArr[i])
    }
    return (rInt, rArr)
}

// sub one
// if shouldClone is true, intArr is cloned even if the intArr does not change
func subOne(int: UInt64, intArr: Array<UInt32>, shouldClone: Bool): (UInt64, Array<UInt32>) {
    let rInt: UInt64
    let rArr: Array<UInt32>
    if (int >= 1) {
        rInt = int - 1
        if (shouldClone) {
            rArr = intArr.clone()
        } else {
            rArr = intArr
        }
    } else {
        rInt = 0xFFFF_FFFF_FFFF_FFFF
        rArr = intArr.clone()
        subAndBorrow(rArr, 0, 1)
    }
    return (rInt, rArr)
}

// reset the size to size and sub one
// if shouldClone is true, intArr is cloned even if the intArr does not change
func resetSizeAndSubOne(int: UInt64, intArr: Array<UInt32>, size: Int64, shouldClone: Bool): (UInt64, Array<UInt32>) {
    let rInt: UInt64
    let rArr: Array<UInt32>
    if (int >= 1) {
        rInt = int - 1
        if (shouldClone) {
            rArr = Array<UInt32>(size, repeat: 0)
            intArr.copyTo(rArr, 0, 0, min(intArr.size, size))
        } else {
            rArr = intArr[..size]
        }
    } else {
        rInt = 0xFFFF_FFFF_FFFF_FFFF
        if (size == 0) {
            return (rInt, EMPTY_ARRAY)
        }
        rArr = Array<UInt32>(size, repeat: 0)
        intArr.copyTo(rArr, 0, 0, min(intArr.size, size))
        rArr[0] = if (rArr[0] >= 1) {
            rArr[0] - 1
        } else {
            var j = 1
            while (j < rArr.size && rArr[j] == 0) {
                rArr[j] = 0xFFFF_FFFF
                j++
            }
            if (j < rArr.size) {
                rArr[j] -= 1
            }
            0xFFFF_FFFF
        }
    }
    return (rInt, rArr)
}

// add one in situ
func addOneAndOverSize(int: UInt64, intArr: Array<UInt32>): (UInt64, Array<UInt32>) {
    if (int == 0xFFFF_FFFF_FFFF_FFFF) {
        for (i in intArr.size - 1..=0 : -1) {
            if (intArr[i] != 0xFFFF_FFFF) {
                return (0, addInSitu(intArr, EMPTY_ARRAY, 1))
            }
        }
        let oneMoreSizeArr = Array<UInt32>(intArr.size + 1, repeat: 0)
        oneMoreSizeArr[intArr.size] = 1
        return (0, oneMoreSizeArr)
    }
    return (int + 1, intArr)
}

func negBitOrOrXor(thisBig: BigInt, index: Int64, bitOperator: Operator): BigInt {
    // carry case
    // such as: -7(1...1001): sign: -, abs: 111
    //      to    (1...1000): sign: -, abs: 1000
    if (index == 0 && thisBig.int == 0xFFFF_FFFF_FFFF_FFFF) {
        var rArrPlus = thisBig.intArr.clone()
        for (i in rArrPlus.size - 1..=0 : -1) {
            if (rArrPlus[i] != 0xFFFF_FFFF) {
                addInSitu(rArrPlus, EMPTY_ARRAY, 1)
                return BigInt(0, rArrPlus, true)
            }
        }
        rArrPlus = Array<UInt32>(thisBig.intArr.size + 1, repeat: 0)
        rArrPlus[thisBig.intArr.size] = 1
        return BigInt(0, rArrPlus, true)
    }
    if (index < 64) {
        let (bitInt, bitArr) = subOne(thisBig.int, thisBig.intArr, true)
        let rInt = bitOperator.op((UInt64(1) << index), bitInt)
        if (rInt == 0xFFFF_FFFF_FFFF_FFFF) {
            return BigInt(0, addInSitu(bitArr, EMPTY_ARRAY, 1), true)
        }
        return BigInt(rInt + 1, normalize(bitArr), true)
    }
    let (arrIndex, u32Index) = arrIndexAndU32Index(index)
    let size = max(arrIndex + 1, thisBig.intArr.size)
    let bitArr = Array<UInt32>(size, repeat: 0)
    thisBig.intArr.copyTo(bitArr, 0, 0, thisBig.intArr.size)
    if (thisBig.int == 0) {
        subAndBorrow(bitArr, 0, 1)
    }
    bitArr[arrIndex] = bitOperator.op((UInt32(1) << u32Index), bitArr[arrIndex])
    if (thisBig.int == 0) {
        return BigInt(0, addInSitu(bitArr, EMPTY_ARRAY, 1), true)
    }
    return BigInt(thisBig.int, normalize(bitArr), true)
}

func posBitOrOrXor(thisBig: BigInt, index: Int64, bitOperator: Operator): BigInt {
    if (index < 64) {
        return BigInt(bitOperator.op((UInt64(1) << index), thisBig.int), thisBig.intArr.clone(), false)
    }
    let (arrIndex, u32Index) = arrIndexAndU32Index(index)
    let size = max(arrIndex + 1, thisBig.intArr.size)
    let bitArr = Array<UInt32>(size, repeat: 0)
    thisBig.intArr.copyTo(bitArr, 0, 0, thisBig.intArr.size)
    bitArr[arrIndex] = bitOperator.op((UInt32(1) << u32Index), bitArr[arrIndex])
    return BigInt(thisBig.int, normalize(bitArr), false)
}

func arrIndexAndU32Index(index: Int64): (Int64, Int64) {
    return ((index - 64) >> 5, (index - 64) & 0x1F)
}

func deltaSizeAndU32Shift(index: Int64): (Int64, Int64) {
    return (index >> 5, index & 0x1F)
}

// shift UInt64 left and divide it into three UInt32
func shiftLeftUInt64(int: UInt64, shift64: Int64): (UInt32, UInt32, UInt32) {
    let carry: UInt32
    let rArr0: UInt32
    let left: UInt32
    if (shift64 >= 32) {
        let carry64 = int >> (64 - shift64)
        carry = UInt32(carry64 >> 32)
        rArr0 = UInt32(carry64 & 0xFFFF_FFFF)
        left = UInt32(int & 0xFFFF_FFFF) << (shift64 - 32)
    } else {
        carry = if (shift64 > 0) {
            UInt32(int >> (64 - shift64))
        } else {
            0
        }
        let left64 = int << shift64
        left = UInt32(left64 & 0xFFFF_FFFF)
        rArr0 = UInt32(left64 >> 32)
    }
    return (carry, rArr0, left)
}

// obtain the UInt64 after the right shift
func shiftRightToUInt64(int: UInt64, intArr: Array<UInt32>, delta: Int64, shift: Int64, carryRight: UInt32): UInt64 {
    var rInt: UInt64 = 0
    var carry = carryRight
    if (delta >= 2) {
        var shiftResult: UInt32
        if (intArr.size >= delta) {
            shiftResult = (intArr[delta - 1] >> shift) | carry
            carry = if (shift > 0) {
                intArr[delta - 1] << (32 - shift)
            } else {
                0
            }
            rInt = UInt64(shiftResult) << 32
        }
        if (intArr.size >= delta - 1) {
            shiftResult = (intArr[delta - 2] >> shift) | carry
            rInt |= UInt64(shiftResult)
        }
    } else if (delta == 1) {
        if (intArr.size >= 1) {
            var shiftResult = (intArr[delta - 1] >> shift) | carry
            carry = if (shift > 0) {
                intArr[delta - 1] << (32 - shift)
            } else {
                0
            }
            rInt = (UInt64(shiftResult) << 32)
        }
        rInt |= UInt64(carry)
        rInt |= (int >> (shift + 32))
    } else {
        rInt = (UInt64(carry) << 32) | (int >> shift)
    }
    return rInt
}

// remove the 0s in most significant index
func removeLeftZero(bytes: Array<Byte>): Array<Byte> {
    var i = 0
    while (i < bytes.size) {
        if (bytes[i] != 0) {
            break
        }
        i++
    }
    return bytes[i..]
}

// converting complementary codes into magnitude
func compToMag(bytes: Array<Byte>): Array<Byte> {
    let mag = Array<Byte>(bytes.size, {i => !bytes[i]})
    for (i in mag.size - 1..=0 : -1) {
        if (mag[i] == 255) {
            mag[i] = 0
        } else {
            mag[i] += 1
            break
        }
    }
    return mag
}

// remove leading 0s before calling
func fromBigBytesToSmallU32Array(bytes: Array<Byte>): Array<UInt32> {
    if (bytes.size == 0) {
        return EMPTY_ARRAY
    }
    // 3: 0b11
    // whether it can be divisible by 4
    let oneMore = if ((bytes.size & 3) == 0) {
        0
    } else {
        1
    }
    let size = bytes.size >> 2
    let smallU32 = Array<UInt32>(size + oneMore, repeat: 0)
    var index = bytes.size - 1
    for (i in 0..size) {
        var u32: UInt32 = 0
        for (j in 0..4) {
            u32 = u32 | UInt32(bytes[index]) << (j * 8)
            index--
        }
        smallU32[i] = u32
    }
    if (index >= 0) {
        var u32: UInt32 = UInt32(bytes[0])
        for (i in 1..=index) {
            u32 = u32 << 8
            u32 = u32 | UInt32(bytes[i])
        }
        smallU32[size] = u32
    }
    return smallU32
}

// remove leading 0s before calling
func fromBigBytesToU64(bytes: Array<Byte>): UInt64 {
    if (bytes.size == 0) {
        return 0
    }
    var u64: UInt64 = UInt64(bytes[0])
    for (i in 1..bytes.size) {
        u64 = u64 << 8
        u64 = u64 | UInt64(bytes[i])
    }
    return u64
}

// modify bytes in situ
func fromU64ToBigBytes(byteArr: Array<Byte>, int: UInt64) {
    var j = 0
    for (i in byteArr.size - 1..=0 : -1) {
        if (j == 8) {
            return
        }
        byteArr[i] = UInt8((int & (0xFF << (8 * j))) >> (8 * j))
        j++
    }
}

// modify bytes in situ
func fromSmallU32ArrayToBigBytes(byteArr: Array<Byte>, intArr: Array<UInt32>) {
    var i = byteArr.size - 1
    var j = 0
    var index = 0
    while (i >= 0) {
        if (j == 4) {
            j = 0
            index++
            if (index >= intArr.size) {
                break
            }
        }
        byteArr[i] = UInt8((intArr[index] & (0xFF << (8 * j))) >> (8 * j))
        j++
        i--
    }
}

func isAllZero(intArr: Array<UInt32>): Bool {
    for (i in intArr.size - 1..=0 : -1) {
        if (intArr[i] != 0) {
            return false
        }
    }
    return true
}

// mul between two UInt64s, return one UInt64 and two UInt32 carry
@OverflowWrapping
func uInt64Mul(thisInt: UInt64, thatInt: UInt64): (UInt64, UInt32, UInt32) {
    let thisInt0: UInt64 = thisInt & 0xFFFF_FFFF
    let thisInt1: UInt64 = thisInt >> 32
    let thatInt0: UInt64 = thatInt & 0xFFFF_FFFF
    let thatInt1: UInt64 = thatInt >> 32
    var resultInt0 = thisInt0 * thatInt0
    var resultInt1 = (thisInt0 * thatInt1) + (resultInt0 >> 32)
    resultInt0 = resultInt0 & 0xFFFF_FFFF
    var resultInt2 = resultInt1 >> 32
    resultInt1 = (resultInt1 & 0xFFFF_FFFF) + (thisInt1 * thatInt0)
    resultInt2 += (resultInt1 >> 32)
    resultInt1 = resultInt1 & 0xFFFF_FFFF
    resultInt2 += (thisInt1 * thatInt1)
    let resultInt3 = (resultInt2 >> 32)
    resultInt2 = (resultInt2 & 0xFFFF_FFFF)
    let int = resultInt0 | (resultInt1 << 32)
    return (int, UInt32(resultInt2), UInt32(resultInt3))
}

// convert a binary number to an anyBase number, stored in stringArr
func calculateStrArr(stringArr: Array<UInt64>, big: BigInt, bound: Int64, anyBase: UInt64): Int64 {
    var stringArrBound = bound
    var i = big.intArr.size - 1
    while (i >= 0) {
        stringArrBound = calculateStrArr(stringArr, UInt64(big.intArr[i]), stringArrBound, anyBase)
        i--
    }
    stringArrBound = calculateStrArr(stringArr, big.int >> 32, stringArrBound, anyBase)
    return calculateStrArr(stringArr, big.int & 0xFFFF_FFFF, stringArrBound, anyBase)
}

func calculateStrArr(stringArr: Array<UInt64>, int: UInt64, bound: Int64, anyBase: UInt64): Int64 {
    var stringArrBound = bound
    for (j in stringArrBound - 1..=0 : -1) {
        stringArr[j] <<= 32
    }
    stringArr[0] += int
    for (j in 0..stringArrBound - 1) {
        stringArr[j + 1] += stringArr[j] / anyBase
        stringArr[j] %= anyBase
    }
    var rem = stringArr[stringArrBound - 1] / anyBase
    stringArr[stringArrBound - 1] %= anyBase
    while (rem > 0) {
        stringArr[stringArrBound] = rem
        stringArrBound++
        rem = stringArr[stringArrBound - 1] / anyBase
        stringArr[stringArrBound - 1] %= anyBase
    }
    return stringArrBound
}

// modify stringUtf8Arr in situ
func toBaseString(stringUtf8Arr: Array<Byte>, index: Int64, int: UInt64, base: UInt64): Int64 {
    var i = index
    var quo = int
    while (quo != 0) {
        let rem = UInt8(quo % UInt64(base))
        if (rem < 10) {
            stringUtf8Arr[i] = rem + DIGIT_DIFF
        } else {
            stringUtf8Arr[i] = rem + LETTER_UPPER_DIFF
        }
        quo = quo / UInt64(base)
        i--
    }
    return i
}

@OverflowWrapping
func normalize(value: Array<UInt32>): Array<UInt32> {
    let last = value.size - 1
    var preZeroNum = last
    unsafe {
        while (preZeroNum >= 0 && value.getUnchecked(preZeroNum) == 0) {
            preZeroNum--
        }
    }
    if (preZeroNum == last) {
        return value
    }
    if (preZeroNum < 0) {
        return EMPTY_ARRAY
    }
    return value[..=preZeroNum]
}

@OverflowWrapping
func getLimbU64(int: UInt64, arr: Array<UInt32>, fullIdx: Int64): UInt64 {
    if (fullIdx >= 2) {
        let arrIdx = fullIdx - 2
        if (arrIdx < arr.size) {
            return unsafe { UInt64(arr.getUnchecked(arrIdx)) }
        }
        return 0
    }
    if (fullIdx == 1) {
        return int >> 32
    }
    return int & 0xFFFF_FFFF
}

@OverflowWrapping
func shiftLeftSmall(int: UInt64, intArr: Array<UInt32>, n: Int64): (UInt64, Array<UInt32>) {
    let srcLen = intArr.size
    let rShift = 32 - n
    let rShift64 = 64 - n
    let topCarry = unsafe { intArr.getUnchecked(srcLen - 1) >> rShift }
    let dstLen = if (topCarry != 0) { srcLen + 1 } else { srcLen }
    let rArr = Array<UInt32>(dstLen, repeat: 0)
    let rInt = int << n
    var carry64: UInt64 = int >> rShift64
    unsafe {
        var i = 0
        while (i + 8 <= srcLen) {
            let v0 = UInt64(intArr.getUnchecked(i)) | (UInt64(intArr.getUnchecked(i + 1)) << 32)
            let o0 = (v0 << n) | carry64
            carry64 = v0 >> rShift64
            rArr.setUnchecked(i, UInt32(o0))
            rArr.setUnchecked(i + 1, UInt32(o0 >> 32))

            let v1 = UInt64(intArr.getUnchecked(i + 2)) | (UInt64(intArr.getUnchecked(i + 3)) << 32)
            let o1 = (v1 << n) | carry64
            carry64 = v1 >> rShift64
            rArr.setUnchecked(i + 2, UInt32(o1))
            rArr.setUnchecked(i + 3, UInt32(o1 >> 32))

            let v2 = UInt64(intArr.getUnchecked(i + 4)) | (UInt64(intArr.getUnchecked(i + 5)) << 32)
            let o2 = (v2 << n) | carry64
            carry64 = v2 >> rShift64
            rArr.setUnchecked(i + 4, UInt32(o2))
            rArr.setUnchecked(i + 5, UInt32(o2 >> 32))

            let v3 = UInt64(intArr.getUnchecked(i + 6)) | (UInt64(intArr.getUnchecked(i + 7)) << 32)
            let o3 = (v3 << n) | carry64
            carry64 = v3 >> rShift64
            rArr.setUnchecked(i + 6, UInt32(o3))
            rArr.setUnchecked(i + 7, UInt32(o3 >> 32))
            i += 8
        }
        var carry = UInt32(carry64)
        while (i < srcLen) {
            let v = intArr.getUnchecked(i)
            rArr.setUnchecked(i, (v << n) | carry)
            carry = v >> rShift
            i++
        }
        if (topCarry != 0) {
            rArr.setUnchecked(srcLen, topCarry)
        }
    }
    return (rInt, rArr)
}

func parseString(s: String, base: UInt64): (UInt64, Array<UInt32>, Bool) {
    let (isNeg, start) = parseSign(s)
    let (int, arr) = parseDigits(s, start, base)
    if (int == 0 && arr.size == 0) {
        return (int, arr, false) // no -0 for bigint
    }
    return (int, arr, isNeg)
}

/**
 * @return (int, arr)
 */
func parseDigits(s: String, idx: Int64, radix: UInt64): (UInt64, Array<UInt32>) {
    if (idx >= s.size) {
        throw IllegalArgumentException("Invalid string format: expected digits after index '${idx}'.")
    }
    var numberArray = initNumArray(s, idx, UInt8(radix))
    let (digits, _) = calculateLenAndBase(radix)
    let size = (s.size - idx) / digits + 1
    if (size <= 2) {
        var int: UInt64 = 0
        for (i in 0..numberArray.size) {
            int *= radix
            int += UInt64(numberArray[i])
        }
        if (int == 0) {
            return (0, EMPTY_ARRAY)
        }
        return (int, EMPTY_ARRAY)
    }
    return calculateUInt32Arr(size - 2, numberArray, radix)
}

/**
 * @return (isNeg, sign length)
 */
func parseSign(s: String): (Bool, Int64) {
    if (s.size == 0) {
        throw IllegalArgumentException("String value is empty.")
    }
    return match (s[0]) {
        case b'-' => (true, 1)
        case b'+' => (false, 1)
        case _ => (false, 0)
    }
}

/**
 * @return (radix, base length)
 */
func parseBase(s: String, idx: Int64): (UInt64, Int64) {
    if (idx >= s.size) {
        throw IllegalArgumentException("Invalid string format: expected digits after index '${idx}'.")
    }
    if (s[idx] != b'0' || idx + 1 == s.size) {
        return (10, 0) // no base prefix, default radix is 10
    }
    return match (s[idx + 1]) {
        case b'b' | b'B' => (2, 2)
        case b'o' | b'O' => (8, 2)
        case b'x' | b'X' => (16, 2)
        case _ => (10, 0)
    }
}

func calculateLenAndBase(base: UInt64): (Int64, UInt64) {
    var anyBase = base
    var digits = 1
    while (anyBase < 0xFFFF_FFFF) {
        anyBase *= base
        digits++
    }
    anyBase /= base
    digits--
    return (digits, anyBase)
}

func calculateUInt32Arr(size: Int64, numberArray: Array<UInt8>, base: UInt64): (UInt64, Array<UInt32>) {
    let resultArr = Array<UInt32>(size, repeat: 0)
    var int: UInt64 = 0
    // the first two UInt32 is UInt64
    var index = -2
    var numbers = numberArray
    var numSize = numbers.size
    while (numSize != 0) {
        var nextSize = 0
        var dividend: UInt64 = 0
        var i = 0
        while (i < numSize) {
            dividend *= base
            dividend += UInt64(numbers[i])
            i++
            let quo = dividend >> 32
            if (quo == 0) {
                if (nextSize != 0) {
                    numberArray[nextSize] = UInt8(quo)
                    nextSize++
                }
                continue
            }
            numberArray[nextSize] = UInt8(quo)
            nextSize++
            dividend = dividend & 0xFFFF_FFFF
        }
        if (index == -2) {
            int = dividend & 0xFFFF_FFFF
        } else if (index == -1) {
            int |= (dividend & 0xFFFF_FFFF) << 32
        } else {
            resultArr[index] = UInt32(dividend & 0xFFFF_FFFF)
        }
        index++
        numSize = nextSize
    }
    return (int, normalize(resultArr))
}

func initNumArray(s: String, index: Int64, base: UInt8): Array<UInt8> {
    let numberArray = Array<UInt8>(s.size, repeat: 0)
    for (i in index..s.size) {
        if (s[i].isAsciiNumber() && s[i] - DIGIT_DIFF < base) {
            numberArray[i] = s[i] - DIGIT_DIFF
        } else if (s[i].isAsciiLowerCase() && s[i] - LETTER_LOWER_DIFF < base) {
            numberArray[i] = s[i] - LETTER_LOWER_DIFF
        } else if (s[i].isAsciiUpperCase() && s[i] - LETTER_UPPER_DIFF < base) {
            numberArray[i] = s[i] - LETTER_UPPER_DIFF
        } else {
            throw IllegalArgumentException("Invalid character at index '${i}': expected digit.")
        }
    }
    return numberArray
}

// for quoAndRem
func modAddAbsOfDivisor(int: UInt64, intArr: Array<UInt32>, thatBig: BigInt): BigInt {
    let isIntNeg: Bool
    var resultIntAbs: UInt64
    if (thatBig.int >= int) {
        isIntNeg = false
        resultIntAbs = thatBig.int - int
    } else {
        isIntNeg = true
        resultIntAbs = int - thatBig.int
    }
    let resultArr = thatBig.intArr.clone()
    if (isIntNeg) {
        subAndBorrow(resultArr, 0, 1)
        resultIntAbs = 0xFFFF_FFFF_FFFF_FFFF - resultIntAbs + 1
    }
    subInSitu(resultArr, intArr, 0)
    return BigInt(resultIntAbs, normalize(resultArr), false)
}

// add abs
@OverflowWrapping
func addAbs(thisInt: UInt64, thisArr: Array<UInt32>, thatInt: UInt64, thatArr: Array<UInt32>): (UInt64, Array<UInt32>) {
    let resultInt = thisInt + thatInt
    var c: UInt64 = if (resultInt < thisInt) { 1 } else { 0 }
    let n1 = thisArr.size
    let n2 = thatArr.size
    if (n1 == 0 && n2 == 0) {
        if (c == 1) {
            return (resultInt, Array<UInt32>(1, repeat: 1))
        }
        return (resultInt, EMPTY_ARRAY)
    }
    let (a, aLen, b, bLen) = if (n1 >= n2) {
        (thisArr, n1, thatArr, n2)
    } else {
        (thatArr, n2, thisArr, n1)
    }
    let mayCarryOut = unsafe {
        if (aLen == bLen) {
            UInt64(a.getUnchecked(aLen - 1)) + UInt64(b.getUnchecked(bLen - 1)) + 1 >= 0x1_0000_0000
        } else {
            a.getUnchecked(aLen - 1) == 0xFFFF_FFFF
        }
    }
    let allocLen = if (mayCarryOut) { aLen + 1 } else { aLen }
    let resultArr = Array<UInt32>(allocLen, repeat: 0)
    unsafe {
        var i = 0
        while (i + 8 <= bLen) {
            let a0 = UInt64(a.getUnchecked(i)) | (UInt64(a.getUnchecked(i + 1)) << 32)
            let b0 = UInt64(b.getUnchecked(i)) | (UInt64(b.getUnchecked(i + 1)) << 32)
            let s0a = a0 + b0
            let c0a: UInt64 = if (s0a < a0) { 1 } else { 0 }
            let s0b = s0a + c
            c = c0a + if (s0b < s0a) { 1 } else { 0 }
            resultArr.setUnchecked(i, UInt32(s0b))
            resultArr.setUnchecked(i + 1, UInt32(s0b >> 32))

            let a1 = UInt64(a.getUnchecked(i + 2)) | (UInt64(a.getUnchecked(i + 3)) << 32)
            let b1 = UInt64(b.getUnchecked(i + 2)) | (UInt64(b.getUnchecked(i + 3)) << 32)
            let s1a = a1 + b1
            let c1a: UInt64 = if (s1a < a1) { 1 } else { 0 }
            let s1b = s1a + c
            c = c1a + if (s1b < s1a) { 1 } else { 0 }
            resultArr.setUnchecked(i + 2, UInt32(s1b))
            resultArr.setUnchecked(i + 3, UInt32(s1b >> 32))

            let a2 = UInt64(a.getUnchecked(i + 4)) | (UInt64(a.getUnchecked(i + 5)) << 32)
            let b2 = UInt64(b.getUnchecked(i + 4)) | (UInt64(b.getUnchecked(i + 5)) << 32)
            let s2a = a2 + b2
            let c2a: UInt64 = if (s2a < a2) { 1 } else { 0 }
            let s2b = s2a + c
            c = c2a + if (s2b < s2a) { 1 } else { 0 }
            resultArr.setUnchecked(i + 4, UInt32(s2b))
            resultArr.setUnchecked(i + 5, UInt32(s2b >> 32))

            let a3 = UInt64(a.getUnchecked(i + 6)) | (UInt64(a.getUnchecked(i + 7)) << 32)
            let b3 = UInt64(b.getUnchecked(i + 6)) | (UInt64(b.getUnchecked(i + 7)) << 32)
            let s3a = a3 + b3
            let c3a: UInt64 = if (s3a < a3) { 1 } else { 0 }
            let s3b = s3a + c
            c = c3a + if (s3b < s3a) { 1 } else { 0 }
            resultArr.setUnchecked(i + 6, UInt32(s3b))
            resultArr.setUnchecked(i + 7, UInt32(s3b >> 32))
            i += 8
        }
        while (i < bLen) {
            let sum = UInt64(a.getUnchecked(i)) + UInt64(b.getUnchecked(i)) + c
            resultArr.setUnchecked(i, UInt32(sum))
            c = sum >> 32
            i++
        }
        while (i < aLen && c != 0) {
            let sum = UInt64(a.getUnchecked(i)) + c
            resultArr.setUnchecked(i, UInt32(sum))
            c = sum >> 32
            i++
        }
        if (i < aLen) {
            a.copyTo(resultArr, i, i, aLen - i)
        }
        if (c != 0) {
            resultArr.setUnchecked(aLen, UInt32(c))
            return (resultInt, resultArr)
        }
    }
    if (mayCarryOut) {
        return (resultInt, resultArr[..aLen])
    }
    return (resultInt, resultArr)
}

@OverflowWrapping
func addUInt64(thisInt: UInt64, thatInt: UInt64): (UInt64, UInt64) {
    let resultInt = thisInt + thatInt
    let carry: UInt64 = if (resultInt < thisInt) { 1 } else { 0 }
    return (resultInt, carry)
}

// add in situ
// summand has the leading 0 to carry the carry, and summand.size >= addend.size
@OverflowWrapping
func addInSitu(summand: Array<UInt32>, addend: Array<UInt32>, carry: UInt64): Array<UInt32> {
    var c: UInt64 = carry
    let addLen = addend.size
    let sumLen = summand.size
    unsafe {
        var i = 0
        while (i < addLen) {
            let sum = UInt64(summand.getUnchecked(i)) + UInt64(addend.getUnchecked(i)) + c
            summand.setUnchecked(i, UInt32(sum))
            c = sum >> 32
            i++
        }
        while (i < sumLen && c != 0) {
            let sum = UInt64(summand.getUnchecked(i)) + c
            summand.setUnchecked(i, UInt32(sum))
            c = sum >> 32
            i++
        }
    }
    return normalize(summand)
}

@OverflowWrapping
func subAbs(thisInt: UInt64, thisArr: Array<UInt32>, thatInt: UInt64, thatArr: Array<UInt32>, negSign: Bool): (UInt64, 
    Array<UInt32>, Bool) {
    let c = compareAbsArr(thisArr, thatArr, 0)
    if (c == 0) {
        if (thisInt > thatInt) {
            return (thisInt - thatInt, EMPTY_ARRAY, negSign)
        } else if (thisInt < thatInt) {
            return (thatInt - thisInt, EMPTY_ARRAY, !negSign)
        }
        return (0, EMPTY_ARRAY, false)
    }
    let (mInt, mArr, sInt, sArr, resNeg) = if (c == 1) {
        (thisInt, thisArr, thatInt, thatArr, negSign)
    } else {
        (thatInt, thatArr, thisInt, thisArr, !negSign)
    }
    let rInt = mInt - sInt
    var borrow: UInt64 = if (mInt < sInt) { 1 } else { 0 }
    let mLen = mArr.size
    let sLen = sArr.size
    let resultArr = Array<UInt32>(mLen, repeat: 0)
    unsafe {
        var i = 0
        while (i + 8 <= sLen) {
            let m0 = UInt64(mArr.getUnchecked(i)) | (UInt64(mArr.getUnchecked(i + 1)) << 32)
            let s0 = UInt64(sArr.getUnchecked(i)) | (UInt64(sArr.getUnchecked(i + 1)) << 32)
            let d0a = m0 - s0
            let b0a: UInt64 = if (m0 < s0) { 1 } else { 0 }
            let d0b = d0a - borrow
            borrow = b0a + if (d0a < borrow) { 1 } else { 0 }
            resultArr.setUnchecked(i, UInt32(d0b))
            resultArr.setUnchecked(i + 1, UInt32(d0b >> 32))

            let m1 = UInt64(mArr.getUnchecked(i + 2)) | (UInt64(mArr.getUnchecked(i + 3)) << 32)
            let s1 = UInt64(sArr.getUnchecked(i + 2)) | (UInt64(sArr.getUnchecked(i + 3)) << 32)
            let d1a = m1 - s1
            let b1a: UInt64 = if (m1 < s1) { 1 } else { 0 }
            let d1b = d1a - borrow
            borrow = b1a + if (d1a < borrow) { 1 } else { 0 }
            resultArr.setUnchecked(i + 2, UInt32(d1b))
            resultArr.setUnchecked(i + 3, UInt32(d1b >> 32))

            let m2 = UInt64(mArr.getUnchecked(i + 4)) | (UInt64(mArr.getUnchecked(i + 5)) << 32)
            let s2 = UInt64(sArr.getUnchecked(i + 4)) | (UInt64(sArr.getUnchecked(i + 5)) << 32)
            let d2a = m2 - s2
            let b2a: UInt64 = if (m2 < s2) { 1 } else { 0 }
            let d2b = d2a - borrow
            borrow = b2a + if (d2a < borrow) { 1 } else { 0 }
            resultArr.setUnchecked(i + 4, UInt32(d2b))
            resultArr.setUnchecked(i + 5, UInt32(d2b >> 32))

            let m3 = UInt64(mArr.getUnchecked(i + 6)) | (UInt64(mArr.getUnchecked(i + 7)) << 32)
            let s3 = UInt64(sArr.getUnchecked(i + 6)) | (UInt64(sArr.getUnchecked(i + 7)) << 32)
            let d3a = m3 - s3
            let b3a: UInt64 = if (m3 < s3) { 1 } else { 0 }
            let d3b = d3a - borrow
            borrow = b3a + if (d3a < borrow) { 1 } else { 0 }
            resultArr.setUnchecked(i + 6, UInt32(d3b))
            resultArr.setUnchecked(i + 7, UInt32(d3b >> 32))
            i += 8
        }
        while (i < sLen) {
            let mVal = UInt64(mArr.getUnchecked(i))
            let sVal = UInt64(sArr.getUnchecked(i)) + borrow
            let diff = mVal - sVal
            resultArr.setUnchecked(i, UInt32(diff))
            borrow = diff >> 63
            i++
        }
        while (i < mLen && borrow != 0) {
            let mVal = UInt64(mArr.getUnchecked(i))
            let diff = mVal - borrow
            resultArr.setUnchecked(i, UInt32(diff))
            borrow = diff >> 63
            i++
        }
        if (i < mLen) {
            mArr.copyTo(resultArr, i, i, mLen - i)
        }
    }
    return (rInt, normalize(resultArr), resNeg)
}

// sub in situ
// ensure that the weight of the minuend array is greater than that of the subtrahend array
@OverflowWrapping
func subInSitu(minuend: Array<UInt32>, subtrahend: Array<UInt32>, offset: Int64): Array<UInt32> {
    let subLen = subtrahend.size
    var borrow: UInt64 = 0
    unsafe {
        var i = 0
        while (i < subLen) {
            let mVal = UInt64(minuend.getUnchecked(i + offset))
            let sVal = UInt64(subtrahend.getUnchecked(i)) + borrow
            let diff = mVal - sVal
            minuend.setUnchecked(i + offset, UInt32(diff))
            borrow = diff >> 63
            i++
        }
        var j = subLen + offset
        while (borrow != 0) {
            let mVal = UInt64(minuend.getUnchecked(j))
            let diff = mVal - borrow
            minuend.setUnchecked(j, UInt32(diff))
            borrow = diff >> 63
            j++
        }
    }
    return normalize(minuend)
}

// sub in situ
func subAndBorrow(minuend: Array<UInt32>, index: Int64, subtrahend: UInt32): Unit {
    minuend[index] = if (minuend[index] >= subtrahend) {
        minuend[index] - subtrahend
    } else {
        var j = index + 1
        while (minuend[j] == 0) {
            minuend[j] = 0xFFFF_FFFF
            j++
        }
        minuend[j] -= 1
        0xFFFF_FFFF - subtrahend + minuend[index] + 1
    }
}

@OverflowWrapping
func knuthNormalize(size: Int64, int: UInt64, intArr: Array<UInt32>, l: Int64): Array<UInt32> {
    let normalized = Array<UInt32>(size, repeat: 0)
    let arrLen = intArr.size
    let w0 = UInt32(int)
    let w1 = UInt32(int >> 32)
    unsafe {
        if (l == 0) {
            normalized.setUnchecked(0, w0)
            normalized.setUnchecked(1, w1)
            if (arrLen > 0) {
                intArr.copyTo(normalized, 0, 2, arrLen)
            }
        } else {
            let rShift = 32 - l
            normalized.setUnchecked(0, w0 << l)
            normalized.setUnchecked(1, (w1 << l) | (w0 >> rShift))
            var carry = w1 >> rShift
            var i = 0
            while (i < arrLen) {
                let v = intArr.getUnchecked(i)
                normalized.setUnchecked(i + 2, (v << l) | carry)
                carry = v >> rShift
                i++
            }
            if (arrLen + 2 < size) {
                normalized.setUnchecked(arrLen + 2, carry)
            }
        }
    }
    return normalized
}

// << in situ
@OverflowWrapping
func shiftLeftInSitu(arr: Array<UInt32>, shift: Int64): Array<UInt32> {
    if (shift == 0) {
        return arr
    }
    let len = arr.size
    let rShift = 32 - shift
    var carry: UInt32 = 0
    unsafe {
        var i = 0
        while (i < len) {
            let v = arr.getUnchecked(i)
            arr.setUnchecked(i, (v << shift) | carry)
            carry = v >> rShift
            i++
        }
    }
    return arr
}

// << in situ
func shiftLeftInSitu(int: UInt64, rArr: Array<UInt32>, shift: Int64, deltaSize: Int64): (UInt64, Array<UInt32>) {
    let shift64 = shift & 0x3F
    let shift32 = shift & 0x1F
    let delta = shift >> 5
    var carry: UInt32 = if (shift32 > 0 && rArr.size - deltaSize > 0) {
        rArr[rArr.size - deltaSize - 1] >> (32 - shift32)
    } else {
        0
    }
    if (carry != 0) {
        rArr[rArr.size - 1] = carry
    }
    for (i in rArr.size - deltaSize - 1..0 : -1) {
        carry = if (shift32 > 0) {
            rArr[i - 1] >> (32 - shift32)
        } else {
            0
        }
        rArr[i + delta] = (rArr[i] << shift32) | carry
        if (delta != 0) {
            rArr[i] = 0
        }
    }
    let rArr0: UInt32
    let left: UInt32
    (carry, rArr0, left) = shiftLeftUInt64(int, shift64)
    // UInt64 shift to Array
    if (delta != rArr.size) {
        rArr[delta] = (rArr[0] << shift32) | carry
        if (delta != 0) {
            rArr[0] = 0
        }
    }

    let rInt: UInt64
    if (delta >= 2) {
        rArr[delta - 1] = rArr0
        rArr[delta - 2] = left
        rInt = 0
    } else if (delta == 1) {
        rArr[delta - 1] = rArr0
        rInt = UInt64(left) << 32
    } else {
        rInt = int << shift64
    }
    return (rInt, rArr)
}

// >> in situ
@OverflowWrapping
func shiftRightInSitu(arr: Array<UInt32>, shift: Int64): Array<UInt32> {
    if (shift == 0) {
        return arr
    }
    let lShift = 32 - shift
    var carry: UInt32 = 0
    unsafe {
        var i = arr.size - 1
        while (i >= 0) {
            let v = arr.getUnchecked(i)
            arr.setUnchecked(i, (v >> shift) | carry)
            carry = v << lShift
            i--
        }
    }
    return arr
}

// divded by 2 in situ
// >> 1
@OverflowWrapping
func divBy2Insitu(int: UInt64, arr: Array<UInt32>): (UInt64, Array<UInt32>) {
    var carry: UInt32 = 0
    unsafe {
        var i = arr.size - 1
        while (i >= 0) {
            let v = arr.getUnchecked(i)
            arr.setUnchecked(i, (v >> 1) | carry)
            carry = v << 31
            i--
        }
    }
    let rInt = (int >> 1) | (UInt64(carry) << 32)
    return (rInt, arr)
}

// div in situ
// the bit length of the abs of divisor does not exceed 32 bits
@OverflowWrapping
func divByUInt32InSitu(dividend: Array<UInt32>, divisor: UInt64): (Array<UInt32>, UInt64) {
    var rem: UInt64 = 0
    unsafe {
        var i = dividend.size - 1
        while (i >= 0) {
            let dividendN = UInt64(dividend.getUnchecked(i)) + (rem << 32)
            let q = dividendN / divisor
            dividend.setUnchecked(i, UInt32(q))
            rem = dividendN - q * divisor
            i--
        }
    }
    return (normalize(dividend), rem)
}

// mod
// the bit length of the abs of divisor does not exceed 32 bits
@OverflowWrapping
func modByUInt32(dividend: Array<UInt32>, divisor: UInt64): UInt64 {
    var rem: UInt64 = 0
    unsafe {
        var i = dividend.size - 1
        while (i >= 0) {
            let dividendN = UInt64(dividend.getUnchecked(i)) + (rem << 32)
            rem = dividendN % divisor
            i--
        }
    }
    return rem
}

// mod
func mod(thisInt: UInt64, thisArr: Array<UInt32>, thatInt: UInt64, thatArr: Array<UInt32>): (UInt64, Array<UInt32>) {
    if (thisArr.size == 0 && thatArr.size == 0) {
        return (thisInt % thatInt, EMPTY_ARRAY)
    }
    let c = compareAbsArr(thisArr, thatArr, 0)
    if (c == 0) {
        if (thisInt >= thatInt) {
            return (thisInt - thatInt, EMPTY_ARRAY)
        }
        return (thisInt, thisArr.clone())
    }
    if (c == -1) {
        return (thisInt, thisArr.clone())
    }
    let remArr: Array<UInt32>
    let remInt: UInt64
    if (thatArr.size == 0) {
        // if the bit length of the abs of divisor does not exceed 32 bits
        if (thatInt <= 0xFFFF_FFFF) {
            // mod % :
            //       (ab+c)%d = ((ab)%d + c%d )%d
            //       ab%d     = ((a%d)*(b%d))%d
            //
            // ab%d
            let rem = modByUInt32(thisArr, thatInt)
            let remInt0 = ((0x8000_0000_0000_0000 % thatInt) * (2 * rem % thatInt)) % thatInt
            remInt = (remInt0 + thisInt % thatInt) % thatInt
            remArr = EMPTY_ARRAY
        } else {
            let shift = leadingZeros(thatInt)
            // dividend's size equals Array<UInt32>'s size plus 2(UInt64 takes up two UInt32), then plus 1(may overflow)
            let normalizedDividend = knuthNormalize(thisArr.size + 3, thisInt, thisArr, shift)
            let normalizedDivisor = thatInt << shift
            (remInt, remArr) = knuthMod(normalizedDividend, normalizedDivisor, shift)
        }
    // otherwise, use Knuth division algorithm
    } else {
        // normalize, let the most significant UInt32 larger than 0x8000_0000
        let shift = leadingZeros(thatArr[thatArr.size - 1])
        // dividend's size equals Array<UInt32>'s size plus 2(UInt64 takes up two UInt32), then plus 1(may overflow)
        let normalizedDividend = knuthNormalize(thisArr.size + 3, thisInt, thisArr, shift)
        let normalizedDivisor = knuthNormalize(thatArr.size + 2, thatInt, thatArr, shift)
        // divisor's size equals Array<UInt32>'s size plus 2(UInt64 takes up two UInt32)
        (remInt, remArr) = knuthMod(normalizedDividend, normalizedDivisor, shift)
    }
    return (remInt, remArr)
}

func modOption(int: UInt64, intArr: Array<UInt32>, m: ?BigInt): (UInt64, Array<UInt32>) {
    if (let Some(m_) <- m) {
        if (isNoLessThan(int, intArr, m_.int, m_.intArr)) {
            return mod(int, intArr, m_.int, m_.intArr)
        }
    }
    return (int, intArr)
}

// if the bit length of the abs of divisor exceeds 64 bits
func knuthMod(normalizedDividend: Array<UInt32>, normalizedDivisor: Array<UInt32>, shift: Int64): (UInt64, Array<UInt32>) {
    let sizeDD = normalizedDividend.size
    let sizeD = normalizedDivisor.size
    // initialize j
    var j = sizeDD - sizeD - 1
    // loop
    while (j >= 0) {
        knuthDivGuessQ(normalizedDividend, normalizedDivisor, sizeD, j)
        j--
    }
    // unnormalize
    let remArr = shiftRightInSitu(normalizedDividend, shift)
    let remInt = UInt64(remArr[0]) + (UInt64(remArr[1]) << 32)
    return (remInt, normalize(remArr[2..]))
}

// if the bit length of the abs of divisor exceeds 32 bits but does not exceed 64 bits
func knuthMod(normalizedDividend: Array<UInt32>, normalizedDivisor: UInt64, shift: Int64): (UInt64, Array<UInt32>) {
    let sizeDD = normalizedDividend.size
    // initialize j
    var j = sizeDD - 2 - 1
    // loop
    while (j >= 0) {
        knuthDivGuessQ(normalizedDividend, normalizedDivisor, j)
        j--
    }
    // unnormalize
    let remArr = shiftRightInSitu(normalizedDividend, shift)
    let remInt = UInt64(remArr[0]) + (UInt64(remArr[1]) << 32)
    return (remInt, normalize(remArr[2..]))
}

// mul in situ
// multiplicator <= 0xFFFF_FFFF
// multiplicand has the leading 0 to carry the carry
@OverflowWrapping
func mulByUInt32InSitu(multiplicand: Array<UInt32>, multiplicator: UInt64): Array<UInt32> {
    var carry: UInt64 = 0
    let len = multiplicand.size
    unsafe {
        var i = 0
        while (i < len) {
            let product = UInt64(multiplicand.getUnchecked(i)) * multiplicator + carry
            multiplicand.setUnchecked(i, UInt32(product))
            carry = product >> 32
            i++
        }
    }
    return normalize(multiplicand)
}

// mul, modify rArr in situ
// parameters are result array, multiplicand array, multiplicator and the weight of multiplicator
@OverflowWrapping
func mulByUInt32InSitu(rArr: Array<UInt32>, multiplicand: Array<UInt32>, multiplicator: UInt64, index: Int64) {
    var carry: UInt64 = 0
    let len = multiplicand.size
    unsafe {
        var i = 0
        while (i + 4 <= len) {
            let p0 = UInt64(multiplicand.getUnchecked(i)) * multiplicator +
                UInt64(rArr.getUnchecked(i + index)) + carry
            rArr.setUnchecked(i + index, UInt32(p0))
            carry = p0 >> 32

            let p1 = UInt64(multiplicand.getUnchecked(i + 1)) * multiplicator +
                UInt64(rArr.getUnchecked(i + index + 1)) + carry
            rArr.setUnchecked(i + index + 1, UInt32(p1))
            carry = p1 >> 32

            let p2 = UInt64(multiplicand.getUnchecked(i + 2)) * multiplicator +
                UInt64(rArr.getUnchecked(i + index + 2)) + carry
            rArr.setUnchecked(i + index + 2, UInt32(p2))
            carry = p2 >> 32

            let p3 = UInt64(multiplicand.getUnchecked(i + 3)) * multiplicator +
                UInt64(rArr.getUnchecked(i + index + 3)) + carry
            rArr.setUnchecked(i + index + 3, UInt32(p3))
            carry = p3 >> 32
            i += 4
        }
        while (i < len) {
            // 0xFFFF_FFFF*0xFFFF_FFFF+0xFFFF_FFFF+0xFFFF_FFFF = 0xFFFF_FFFF_FFFF_FFFF
            // never overflow
            let product = UInt64(multiplicand.getUnchecked(i)) * multiplicator +
                UInt64(rArr.getUnchecked(i + index)) + carry
            rArr.setUnchecked(i + index, UInt32(product))
            carry = product >> 32
            i++
        }
        var j = len + index
        while (carry != 0) {
            let superCarry = UInt64(rArr.getUnchecked(j)) + carry
            rArr.setUnchecked(j, UInt32(superCarry))
            carry = superCarry >> 32
            j++
        }
    }
}

// Fast single-limb (<= 0xFFFF_FFFF) multiply: 8x-unrolled single pass, exact allocation when no carry out
@OverflowWrapping
func mulBigByUInt32(bigInt: UInt64, bigArr: Array<UInt32>, s: UInt64): (UInt64, Array<UInt32>) {
    if (s == 0) {
        return (0, EMPTY_ARRAY)
    }
    let lo = (bigInt & 0xFFFF_FFFF) * s
    let hi = (bigInt >> 32) * s + (lo >> 32)
    let rInt = (lo & 0xFFFF_FFFF) | ((hi & 0xFFFF_FFFF) << 32)
    var carry = hi >> 32
    let n = bigArr.size
    let topLimb = unsafe { UInt64(bigArr.getUnchecked(n - 1)) }
    let mayGrow = (topLimb + 1) * s > 0x1_0000_0000
    let allocLen = if (mayGrow) { n + 1 } else { n }
    let rArr = Array<UInt32>(allocLen, repeat: 0)
    unsafe {
        var i = 0
        while (i + 8 <= n) {
            let p0 = UInt64(bigArr.getUnchecked(i)) * s + carry
            rArr.setUnchecked(i, UInt32(p0))
            let p1 = UInt64(bigArr.getUnchecked(i + 1)) * s + (p0 >> 32)
            rArr.setUnchecked(i + 1, UInt32(p1))
            let p2 = UInt64(bigArr.getUnchecked(i + 2)) * s + (p1 >> 32)
            rArr.setUnchecked(i + 2, UInt32(p2))
            let p3 = UInt64(bigArr.getUnchecked(i + 3)) * s + (p2 >> 32)
            rArr.setUnchecked(i + 3, UInt32(p3))
            let p4 = UInt64(bigArr.getUnchecked(i + 4)) * s + (p3 >> 32)
            rArr.setUnchecked(i + 4, UInt32(p4))
            let p5 = UInt64(bigArr.getUnchecked(i + 5)) * s + (p4 >> 32)
            rArr.setUnchecked(i + 5, UInt32(p5))
            let p6 = UInt64(bigArr.getUnchecked(i + 6)) * s + (p5 >> 32)
            rArr.setUnchecked(i + 6, UInt32(p6))
            let p7 = UInt64(bigArr.getUnchecked(i + 7)) * s + (p6 >> 32)
            rArr.setUnchecked(i + 7, UInt32(p7))
            carry = p7 >> 32
            i += 8
        }
        while (i < n) {
            let prod = UInt64(bigArr.getUnchecked(i)) * s + carry
            rArr.setUnchecked(i, UInt32(prod))
            carry = prod >> 32
            i++
        }
        if (carry != 0) {
            rArr.setUnchecked(n, UInt32(carry))
            return (rInt, rArr)
        }
    }
    if (mayGrow) {
        return (rInt, rArr[..n])
    }
    return (rInt, rArr)
}

// Fast two-limb (UInt64 > 0xFFFF_FFFF) multiply: fused single pass over bigArr
@OverflowWrapping
func mulBigByUInt64(bigInt: UInt64, bigArr: Array<UInt32>, s: UInt64): (UInt64, Array<UInt32>) {
    let (rInt, r0, r1) = uInt64Mul(bigInt, s)
    let s0 = s & 0xFFFF_FFFF
    let s1 = s >> 32
    let n = bigArr.size
    let rArr = Array<UInt32>(n + 2, repeat: 0)
    var c0 = UInt64(r0)
    var c1 = UInt64(r1)
    unsafe {
        var i = 0
        while (i < n) {
            let a = UInt64(bigArr.getUnchecked(i))
            let p0 = a * s0
            let p1 = a * s1
            let t0 = (p0 & 0xFFFF_FFFF) + c0
            rArr.setUnchecked(i, UInt32(t0))
            c0 = c1 + (p0 >> 32) + (p1 & 0xFFFF_FFFF) + (t0 >> 32)
            c1 = p1 >> 32
            i++
        }
        rArr.setUnchecked(n, UInt32(c0))
        let top = c1 + (c0 >> 32)
        if (top != 0) {
            rArr.setUnchecked(n + 1, UInt32(top))
            return (rInt, rArr)
        }
        if (UInt32(c0) != 0) {
            return (rInt, rArr[..n + 1])
        }
    }
    return (rInt, normalize(rArr[..n]))
}

private const KARATSUBA_ENTRY_THRESHOLD: Int64 = 72
private const KARATSUBA_MUL_THRESHOLD: Int64 = 40
private const KARATSUBA_SQR_THRESHOLD: Int64 = 44

@OverflowWrapping
private func absBitLen(vInt: UInt64, vArr: Array<UInt32>): Int64 {
    if (vArr.size == 0) {
        if (vInt == 0u64) {
            return 0
        }
        return Int64(64 - leadingZeros(vInt))
    }
    let top = unsafe { vArr.getUnchecked(vArr.size - 1) }
    return 64 + 32 * vArr.size - Int64(leadingZeros(top))
}

@OverflowWrapping
private func getAbsBit(vInt: UInt64, vArr: Array<UInt32>, bit: Int64): Bool {
    if (bit < 64) {
        return ((vInt >> UInt64(bit)) & 1u64) != 0u64
    }
    let limbIdx = (bit - 64) >> 5
    if (limbIdx >= vArr.size) {
        return false
    }
    let limbBit = UInt32((bit - 64) & 31)
    return ((unsafe { vArr.getUnchecked(limbIdx) } >> limbBit) & 1u32) != 0u32
}

@OverflowWrapping
private func getAbsBits4(vInt: UInt64, vArr: Array<UInt32>, highBit: Int64, width: Int64): Int64 {
    var acc: Int64 = 0
    var i = 0
    while (i < width) {
        acc = (acc << 1) | (if (getAbsBit(vInt, vArr, highBit - i)) { 1 } else { 0 })
        i += 1
    }
    return acc
}

@OverflowWrapping
private func packToLimbs(vInt: UInt64, vArr: Array<UInt32>, totalLen: Int64): Array<UInt32> {
    let dst = Array<UInt32>(totalLen, repeat: 0u32)
    unsafe {
        if (totalLen > 0) {
            dst.setUnchecked(0, UInt32(vInt))
        }
        if (totalLen > 1) {
            dst.setUnchecked(1, UInt32(vInt >> 32))
        }
        let copyLen = if (vArr.size < totalLen - 2) { vArr.size } else { totalLen - 2 }
        if (copyLen > 0) {
            vArr.copyTo(dst, 0, 2, copyLen)
        }
    }
    return dst
}

@OverflowWrapping
private func unpackFromLimbs(limbs: Array<UInt32>, len: Int64): (UInt64, Array<UInt32>) {
    var eff = len
    unsafe {
        while (eff > 0 && limbs.getUnchecked(eff - 1) == 0u32) {
            eff -= 1
        }
        if (eff == 0) {
            return (0u64, EMPTY_ARRAY)
        }
        let lo = UInt64(limbs.getUnchecked(0))
        let hi = if (eff > 1) { UInt64(limbs.getUnchecked(1)) } else { 0u64 }
        let rInt = lo | (hi << 32)
        if (eff <= 2) {
            return (rInt, EMPTY_ARRAY)
        }
        let arrLen = eff - 2
        let rArr = Array<UInt32>(arrLen, repeat: 0u32)
        limbs.copyTo(rArr, 2, 0, arrLen)
        return (rInt, rArr)
    }
}

@OverflowWrapping
private func zeroLimbs(buf: Array<UInt32>, off: Int64, len: Int64): Unit {
    unsafe {
        var i = 0
        while (i < len) {
            buf.setUnchecked(off + i, 0u32)
            i += 1
        }
    }
}

@OverflowWrapping
private func trimLimbLen(a: Array<UInt32>, off: Int64, len: Int64): Int64 {
    var n = len
    unsafe {
        while (n > 0 && a.getUnchecked(off + n - 1) == 0u32) {
            n -= 1
        }
    }
    return n
}

// Fused 2-limb outer schoolbook accumulate into rArr at offset `index`
@OverflowWrapping
private func mulBy2UInt32InSitu(
    rArr: Array<UInt32>, multiplicand: Array<UInt32>, s0: UInt64, s1: UInt64, index: Int64): Unit {
    let len = multiplicand.size
    var c0: UInt64 = 0u64
    var c1: UInt64 = 0u64
    unsafe {
        var i = 0
        while (i < len) {
            let av = UInt64(multiplicand.getUnchecked(i))
            let p0 = av * s0
            let p1 = av * s1
            let t0 = (p0 & 0xFFFF_FFFFu64) + UInt64(rArr.getUnchecked(index + i)) + c0
            rArr.setUnchecked(index + i, UInt32(t0))
            c0 = c1 + (p0 >> 32) + (p1 & 0xFFFF_FFFFu64) + (t0 >> 32)
            c1 = p1 >> 32
            i += 1
        }
        let r0 = UInt64(rArr.getUnchecked(index + len)) + (c0 & 0xFFFF_FFFFu64)
        rArr.setUnchecked(index + len, UInt32(r0))
        var carry = c1 + (c0 >> 32) + (r0 >> 32)
        var k = index + len + 1
        while (carry != 0u64) {
            let sum = UInt64(rArr.getUnchecked(k)) + carry
            rArr.setUnchecked(k, UInt32(sum))
            carry = sum >> 32
            k += 1
        }
    }
}

// Flat-limb schoolbook multiply: out[outOff .. outOff + aLen + bLen] = a * b
@OverflowWrapping
private func mulLimbsSchoolbook(
    a: Array<UInt32>, aOff: Int64, aLen: Int64,
    b: Array<UInt32>, bOff: Int64, bLen: Int64,
    out: Array<UInt32>, outOff: Int64): Unit {
    zeroLimbs(out, outOff, aLen + bLen)
    if (aLen == 0 || bLen == 0) {
        return
    }
    var x = a
    var xOff = aOff
    var xLen = aLen
    var y = b
    var yOff = bOff
    var yLen = bLen
    if (xLen < yLen) {
        x = b
        xOff = bOff
        xLen = bLen
        y = a
        yOff = aOff
        yLen = aLen
    }
    unsafe {
        var j = 0
        while (j + 2 <= yLen) {
            let s0 = UInt64(y.getUnchecked(yOff + j))
            let s1 = UInt64(y.getUnchecked(yOff + j + 1))
            if ((s0 | s1) != 0u64) {
                var c0: UInt64 = 0u64
                var c1: UInt64 = 0u64
                let dst = outOff + j
                var i = 0
                while (i < xLen) {
                    let av = UInt64(x.getUnchecked(xOff + i))
                    let p0 = av * s0
                    let p1 = av * s1
                    let t0 = (p0 & 0xFFFF_FFFFu64) + UInt64(out.getUnchecked(dst + i)) + c0
                    out.setUnchecked(dst + i, UInt32(t0))
                    c0 = c1 + (p0 >> 32) + (p1 & 0xFFFF_FFFFu64) + (t0 >> 32)
                    c1 = p1 >> 32
                    i += 1
                }
                let r0 = UInt64(out.getUnchecked(dst + xLen)) + (c0 & 0xFFFF_FFFFu64)
                out.setUnchecked(dst + xLen, UInt32(r0))
                var carry = c1 + (c0 >> 32) + (r0 >> 32)
                var k = dst + xLen + 1
                while (carry != 0u64) {
                    let sum = UInt64(out.getUnchecked(k)) + carry
                    out.setUnchecked(k, UInt32(sum))
                    carry = sum >> 32
                    k += 1
                }
            }
            j += 2
        }
        if (j < yLen) {
            let s0 = UInt64(y.getUnchecked(yOff + j))
            if (s0 != 0u64) {
                var carry: UInt64 = 0u64
                let dst = outOff + j
                var i = 0
                while (i < xLen) {
                    let prod = UInt64(x.getUnchecked(xOff + i)) * s0 + UInt64(out.getUnchecked(dst + i)) + carry
                    out.setUnchecked(dst + i, UInt32(prod))
                    carry = prod >> 32
                    i += 1
                }
                var k = dst + xLen
                while (carry != 0u64) {
                    let sum = UInt64(out.getUnchecked(k)) + carry
                    out.setUnchecked(k, UInt32(sum))
                    carry = sum >> 32
                    k += 1
                }
            }
        }
    }
}

// Flat-limb schoolbook square: out[outOff .. outOff + 2 * aLen] = a^2
@OverflowWrapping
private func sqrLimbsSchoolbook(
    a: Array<UInt32>, aOff: Int64, aLen: Int64,
    out: Array<UInt32>, outOff: Int64): Unit {
    let outLen = aLen << 1
    zeroLimbs(out, outOff, outLen)
    if (aLen == 0) {
        return
    }
    unsafe {
        // Step 1: accumulate strictly off-diagonal products a[i] * a[j] (j > i) once
        var i = 0
        while (i < aLen - 1) {
            let ai = UInt64(a.getUnchecked(aOff + i))
            if (ai != 0u64) {
                var carry: UInt64 = 0u64
                var j = i + 1
                var dst = outOff + (i << 1) + 1
                while (j < aLen) {
                    let prod = ai * UInt64(a.getUnchecked(aOff + j)) + UInt64(out.getUnchecked(dst)) + carry
                    out.setUnchecked(dst, UInt32(prod))
                    carry = prod >> 32
                    j += 1
                    dst += 1
                }
                while (carry != 0u64) {
                    let sum = UInt64(out.getUnchecked(dst)) + carry
                    out.setUnchecked(dst, UInt32(sum))
                    carry = sum >> 32
                    dst += 1
                }
            }
            i += 1
        }
        // Step 2: double the off-diagonal sum (shift left by 1 bit)
        var shiftCarry: UInt32 = 0u32
        var k = 0
        while (k < outLen) {
            let v = out.getUnchecked(outOff + k)
            out.setUnchecked(outOff + k, (v << 1) | shiftCarry)
            shiftCarry = v >> 31
            k += 1
        }
        // Step 3: add diagonal squares a[i]^2
        var carry: UInt64 = 0u64
        i = 0
        while (i < aLen) {
            let av = UInt64(a.getUnchecked(aOff + i))
            let sq = av * av
            let dst = outOff + (i << 1)
            let lo = UInt64(out.getUnchecked(dst)) + (sq & 0xFFFF_FFFFu64) + carry
            out.setUnchecked(dst, UInt32(lo))
            let hi = UInt64(out.getUnchecked(dst + 1)) + (sq >> 32) + (lo >> 32)
            out.setUnchecked(dst + 1, UInt32(hi))
            carry = hi >> 32
            i += 1
        }
    }
}

// dst[dstOff ..] = a[aOff .. aOff + aLen] + b[bOff .. bOff + bLen] (requires aLen >= bLen)
// Returns exact limb length (<= aLen + 1).
@OverflowWrapping
private func addLimbsTo(
    a: Array<UInt32>, aOff: Int64, aLen: Int64,
    b: Array<UInt32>, bOff: Int64, bLen: Int64,
    dst: Array<UInt32>, dstOff: Int64): Int64 {
    var carry: UInt64 = 0u64
    unsafe {
        var i = 0
        while (i < bLen) {
            let sum = UInt64(a.getUnchecked(aOff + i)) + UInt64(b.getUnchecked(bOff + i)) + carry
            dst.setUnchecked(dstOff + i, UInt32(sum))
            carry = sum >> 32
            i += 1
        }
        while (i < aLen) {
            let sum = UInt64(a.getUnchecked(aOff + i)) + carry
            dst.setUnchecked(dstOff + i, UInt32(sum))
            carry = sum >> 32
            i += 1
        }
        if (carry != 0u64) {
            dst.setUnchecked(dstOff + aLen, UInt32(carry))
            return aLen + 1
        }
    }
    return aLen
}

// acc[accOff .. accOff + accLen] -= sub[subOff .. subOff + subLen] (requires acc >= sub)
@OverflowWrapping
private func subLimbsInPlace(
    acc: Array<UInt32>, accOff: Int64, accLen: Int64,
    sub: Array<UInt32>, subOff: Int64, subLen: Int64): Unit {
    var borrow: Int64 = 0
    unsafe {
        var i = 0
        while (i < subLen) {
            let diff = Int64(acc.getUnchecked(accOff + i)) - Int64(sub.getUnchecked(subOff + i)) - borrow
            if (diff < 0) {
                acc.setUnchecked(accOff + i, UInt32(diff + 0x1_0000_0000))
                borrow = 1
            } else {
                acc.setUnchecked(accOff + i, UInt32(diff))
                borrow = 0
            }
            i += 1
        }
        while (borrow != 0 && i < accLen) {
            let v = acc.getUnchecked(accOff + i)
            if (v == 0u32) {
                acc.setUnchecked(accOff + i, 0xFFFF_FFFFu32)
            } else {
                acc.setUnchecked(accOff + i, v - 1u32)
                borrow = 0
            }
            i += 1
        }
    }
}

// dst[dstOff .. dstOff + dstLimit] += add[addOff .. addOff + addLen]
@OverflowWrapping
private func addLimbsInPlace(
    dst: Array<UInt32>, dstOff: Int64, dstLimit: Int64,
    add: Array<UInt32>, addOff: Int64, addLen: Int64): Unit {
    var carry: UInt64 = 0u64
    unsafe {
        var i = 0
        while (i < addLen) {
            let sum = UInt64(dst.getUnchecked(dstOff + i)) + UInt64(add.getUnchecked(addOff + i)) + carry
            dst.setUnchecked(dstOff + i, UInt32(sum))
            carry = sum >> 32
            i += 1
        }
        while (carry != 0u64 && i < dstLimit) {
            let sum = UInt64(dst.getUnchecked(dstOff + i)) + carry
            dst.setUnchecked(dstOff + i, UInt32(sum))
            carry = sum >> 32
            i += 1
        }
    }
}

// Karatsuba multiply on flat limb arrays with preallocated scratch.
// Writes exact aLen + bLen limbs into out[outOff .. outOff + aLen + bLen].
@OverflowWrapping
private func mulLimbsKaratsuba(
    a: Array<UInt32>, aOff: Int64, aLen: Int64,
    b: Array<UInt32>, bOff: Int64, bLen: Int64,
    out: Array<UInt32>, outOff: Int64,
    scratch: Array<UInt32>, scratchOff: Int64): Unit {
    let aEff = trimLimbLen(a, aOff, aLen)
    let bEff = trimLimbLen(b, bOff, bLen)
    if (aEff == 0 || bEff == 0) {
        zeroLimbs(out, outOff, aLen + bLen)
        return
    }
    if (aEff + bEff < aLen + bLen) {
        zeroLimbs(out, outOff + aEff + bEff, (aLen + bLen) - (aEff + bEff))
    }
    var x = a
    var xOff = aOff
    var xLen = aEff
    var y = b
    var yOff = bOff
    var yLen = bEff
    if (xLen < yLen) {
        x = b
        xOff = bOff
        xLen = bEff
        y = a
        yOff = aOff
        yLen = aEff
    }
    if (yLen < KARATSUBA_MUL_THRESHOLD) {
        mulLimbsSchoolbook(x, xOff, xLen, y, yOff, yLen, out, outOff)
        return
    }
    // Chunked Karatsuba when operands are unbalanced (xLen >= 2 * yLen - 1)
    if (xLen >= (yLen << 1) - 1) {
        mulLimbsKaratsuba(x, xOff, yLen, y, yOff, yLen, out, outOff, scratch, scratchOff)
        let firstLen = yLen << 1
        if (firstLen < xLen + yLen) {
            zeroLimbs(out, outOff + firstLen, (xLen + yLen) - firstLen)
        }
        var pos = yLen
        while (pos < xLen) {
            let chunkLen = if (xLen - pos < yLen) { xLen - pos } else { yLen }
            let prodLen = chunkLen + yLen
            mulLimbsKaratsuba(
                x, xOff + pos, chunkLen,
                y, yOff, yLen,
                scratch, scratchOff,
                scratch, scratchOff + prodLen)
            let effProd = trimLimbLen(scratch, scratchOff, prodLen)
            if (effProd > 0) {
                addLimbsInPlace(out, outOff + pos, (xLen + yLen) - pos, scratch, scratchOff, effProd)
            }
            pos += chunkLen
        }
        return
    }

    // Balanced Karatsuba: xLen <= 2 * yLen - 2, so half = (xLen + 1) >> 1 satisfies 1 <= x1Len, y1Len <= half
    let half = (xLen + 1) >> 1
    let x1Len = xLen - half
    let y1Len = yLen - half

    // Z0 = X0 * Y0 -> out[outOff .. outOff + 2*half]
    mulLimbsKaratsuba(x, xOff, half, y, yOff, half, out, outOff, scratch, scratchOff)
    // Z2 = X1 * Y1 -> out[outOff + 2*half .. outOff + xLen + yLen]
    mulLimbsKaratsuba(x, xOff + half, x1Len, y, yOff + half, y1Len, out, outOff + (half << 1), scratch, scratchOff)

    // Sa = X0 + X1, Sb = Y0 + Y1
    let sumStride = half + 1
    let saOff = scratchOff
    let sbOff = scratchOff + sumStride
    let pOff = scratchOff + (sumStride << 1)
    let nextScratch = pOff + (sumStride << 1)

    let saLen = addLimbsTo(x, xOff, half, x, xOff + half, x1Len, scratch, saOff)
    let sbLen = addLimbsTo(y, yOff, half, y, yOff + half, y1Len, scratch, sbOff)

    // P = Sa * Sb
    let pLen = saLen + sbLen
    mulLimbsKaratsuba(scratch, saOff, saLen, scratch, sbOff, sbLen, scratch, pOff, scratch, nextScratch)

    // Z1 = P - Z0 - Z2 (guaranteed non-negative)
    let z0Eff = trimLimbLen(out, outOff, half << 1)
    if (z0Eff > 0) {
        subLimbsInPlace(scratch, pOff, pLen, out, outOff, z0Eff)
    }
    let z2Eff = trimLimbLen(out, outOff + (half << 1), x1Len + y1Len)
    if (z2Eff > 0) {
        subLimbsInPlace(scratch, pOff, pLen, out, outOff + (half << 1), z2Eff)
    }

    // out += Z1 * B^half
    let z1Eff = trimLimbLen(scratch, pOff, pLen)
    if (z1Eff > 0) {
        addLimbsInPlace(out, outOff + half, (xLen + yLen) - half, scratch, pOff, z1Eff)
    }
}

// Karatsuba squaring on flat limb arrays with preallocated scratch.
@OverflowWrapping
private func sqrLimbsKaratsuba(
    a: Array<UInt32>, aOff: Int64, aLen: Int64,
    out: Array<UInt32>, outOff: Int64,
    scratch: Array<UInt32>, scratchOff: Int64): Unit {
    let aEff = trimLimbLen(a, aOff, aLen)
    if (aEff == 0) {
        zeroLimbs(out, outOff, aLen << 1)
        return
    }
    if (aEff < aLen) {
        zeroLimbs(out, outOff + (aEff << 1), (aLen - aEff) << 1)
    }
    if (aEff < KARATSUBA_SQR_THRESHOLD) {
        sqrLimbsSchoolbook(a, aOff, aEff, out, outOff)
        return
    }
    let half = (aEff + 1) >> 1
    let a1Len = aEff - half

    // Z0 = A0^2 -> out[outOff .. outOff + 2*half]
    sqrLimbsKaratsuba(a, aOff, half, out, outOff, scratch, scratchOff)
    // Z2 = A1^2 -> out[outOff + 2*half .. outOff + 2*aEff]
    sqrLimbsKaratsuba(a, aOff + half, a1Len, out, outOff + (half << 1), scratch, scratchOff)

    let sumStride = half + 1
    let saOff = scratchOff
    let pOff = scratchOff + sumStride
    let nextScratch = pOff + (sumStride << 1)

    let saLen = addLimbsTo(a, aOff, half, a, aOff + half, a1Len, scratch, saOff)
    let pLen = saLen << 1
    sqrLimbsKaratsuba(scratch, saOff, saLen, scratch, pOff, scratch, nextScratch)

    let z0Eff = trimLimbLen(out, outOff, half << 1)
    if (z0Eff > 0) {
        subLimbsInPlace(scratch, pOff, pLen, out, outOff, z0Eff)
    }
    let z2Eff = trimLimbLen(out, outOff + (half << 1), a1Len << 1)
    if (z2Eff > 0) {
        subLimbsInPlace(scratch, pOff, pLen, out, outOff + (half << 1), z2Eff)
    }
    let z1Eff = trimLimbLen(scratch, pOff, pLen)
    if (z1Eff > 0) {
        addLimbsInPlace(out, outOff + half, (aEff << 1) - half, scratch, pOff, z1Eff)
    }
}

// Dedicated squaring: (xInt, xArr)^2
@OverflowWrapping
func sqr(xInt: UInt64, xArr: Array<UInt32>): (UInt64, Array<UInt32>) {
    let xLen = xArr.size
    if (xLen == 0) {
        if (xInt <= 0xFFFF_FFFFu64) {
            return (xInt * xInt, EMPTY_ARRAY)
        }
        let (int, rArr0, rArr1) = uInt64Mul(xInt, xInt)
        if (rArr1 != 0) {
            let arr = Array<UInt32>(2, repeat: rArr0)
            unsafe { arr.setUnchecked(1, rArr1) }
            return (int, arr)
        }
        if (rArr0 != 0) {
            return (int, Array<UInt32>(1, repeat: rArr0))
        }
        return (int, EMPTY_ARRAY)
    }
    let totalLen = xLen + 2
    let a = packToLimbs(xInt, xArr, totalLen)
    let out = Array<UInt32>(totalLen << 1, repeat: 0u32)
    if (totalLen >= KARATSUBA_SQR_THRESHOLD) {
        let scratch = Array<UInt32>((totalLen << 2) + 64, repeat: 0u32)
        sqrLimbsKaratsuba(a, 0, totalLen, out, 0, scratch, 0)
    } else {
        sqrLimbsSchoolbook(a, 0, totalLen, out, 0)
    }
    return unpackFromLimbs(out, totalLen << 1)
}

// Montgomery reduction: t has length 2*k + 1 (t[2*k] == 0).
// Computes out[0..k] = (t * 2^(-32*k)) mod modLimbs[0..k], strictly < modLimbs.
@OverflowWrapping
private func montReduce(
    t: Array<UInt32>, modLimbs: Array<UInt32>, m0NegInv: UInt32, k: Int64, out: Array<UInt32>): Unit {
    unsafe {
        var i = 0
        while (i < k) {
            let q = UInt64(t.getUnchecked(i) * m0NegInv)
            if (q != 0u64) {
                var carry: UInt64 = 0u64
                var j = 0
                while (j + 4 <= k) {
                    let s0 = q * UInt64(modLimbs.getUnchecked(j)) + UInt64(t.getUnchecked(i + j)) + carry
                    t.setUnchecked(i + j, UInt32(s0))
                    let s1 = q * UInt64(modLimbs.getUnchecked(j + 1)) + UInt64(t.getUnchecked(i + j + 1)) + (s0 >> 32)
                    t.setUnchecked(i + j + 1, UInt32(s1))
                    let s2 = q * UInt64(modLimbs.getUnchecked(j + 2)) + UInt64(t.getUnchecked(i + j + 2)) + (s1 >> 32)
                    t.setUnchecked(i + j + 2, UInt32(s2))
                    let s3 = q * UInt64(modLimbs.getUnchecked(j + 3)) + UInt64(t.getUnchecked(i + j + 3)) + (s2 >> 32)
                    t.setUnchecked(i + j + 3, UInt32(s3))
                    carry = s3 >> 32
                    j += 4
                }
                while (j < k) {
                    let sum = q * UInt64(modLimbs.getUnchecked(j)) + UInt64(t.getUnchecked(i + j)) + carry
                    t.setUnchecked(i + j, UInt32(sum))
                    carry = sum >> 32
                    j += 1
                }
                var idx = i + k
                while (carry != 0u64) {
                    let sum = UInt64(t.getUnchecked(idx)) + carry
                    t.setUnchecked(idx, UInt32(sum))
                    carry = sum >> 32
                    idx += 1
                }
            }
            i += 1
        }
        // Check if U = t[k .. 2*k+1] >= modLimbs[0..k]
        var ge = t.getUnchecked(k << 1) != 0u32
        if (!ge) {
            var cmp = 0
            var j = k - 1
            while (j >= 0) {
                let tv = t.getUnchecked(k + j)
                let mv = modLimbs.getUnchecked(j)
                if (tv > mv) {
                    cmp = 1
                    break
                } else if (tv < mv) {
                    cmp = -1
                    break
                }
                j -= 1
            }
            ge = cmp >= 0
        }
        if (ge) {
            var borrow: Int64 = 0
            var j = 0
            while (j < k) {
                let diff = Int64(t.getUnchecked(k + j)) - Int64(modLimbs.getUnchecked(j)) - borrow
                if (diff < 0) {
                    out.setUnchecked(j, UInt32(diff + 0x1_0000_0000))
                    borrow = 1
                } else {
                    out.setUnchecked(j, UInt32(diff))
                    borrow = 0
                }
                j += 1
            }
        } else {
            t.copyTo(out, k, 0, k)
        }
    }
}

@OverflowWrapping
private func montMul(
    a: Array<UInt32>, b: Array<UInt32>, modLimbs: Array<UInt32>, m0NegInv: UInt32, k: Int64,
    prodBuf: Array<UInt32>, scratch: Array<UInt32>, out: Array<UInt32>): Unit {
    if (k >= KARATSUBA_MUL_THRESHOLD) {
        mulLimbsKaratsuba(a, 0, k, b, 0, k, prodBuf, 0, scratch, 0)
    } else {
        mulLimbsSchoolbook(a, 0, k, b, 0, k, prodBuf, 0)
    }
    unsafe { prodBuf.setUnchecked(k << 1, 0u32) }
    montReduce(prodBuf, modLimbs, m0NegInv, k, out)
}

@OverflowWrapping
private func montSqr(
    a: Array<UInt32>, modLimbs: Array<UInt32>, m0NegInv: UInt32, k: Int64,
    prodBuf: Array<UInt32>, scratch: Array<UInt32>, out: Array<UInt32>): Unit {
    if (k >= KARATSUBA_SQR_THRESHOLD) {
        sqrLimbsKaratsuba(a, 0, k, prodBuf, 0, scratch, 0)
    } else {
        sqrLimbsSchoolbook(a, 0, k, prodBuf, 0)
    }
    unsafe { prodBuf.setUnchecked(k << 1, 0u32) }
    montReduce(prodBuf, modLimbs, m0NegInv, k, out)
}

// Montgomery modular exponentiation for odd modulus m >= 2^64.
// base is already reduced < m and non-zero; exp is non-zero.
@OverflowWrapping
private func modPowMontgomery(
    baseInt: UInt64, baseArr: Array<UInt32>,
    expInt: UInt64, expArr: Array<UInt32>,
    mInt: UInt64, mArr: Array<UInt32>): (UInt64, Array<UInt32>) {
    let k = mArr.size + 2
    let modLimbs = packToLimbs(mInt, mArr, k)

    // Compute -modLimbs[0]^(-1) mod 2^32 via 5 Newton iterations
    let m0 = unsafe { modLimbs.getUnchecked(0) }
    var inv: UInt32 = 1u32
    inv = inv * (2u32 - m0 * inv)
    inv = inv * (2u32 - m0 * inv)
    inv = inv * (2u32 - m0 * inv)
    inv = inv * (2u32 - m0 * inv)
    inv = inv * (2u32 - m0 * inv)
    let m0NegInv: UInt32 = 0u32 - inv

    // Compute R^2 mod m = 2^(64*k) mod m once using existing mod()
    let r2HighArr = Array<UInt32>((k << 1) - 1, repeat: 0u32)
    unsafe { r2HighArr.setUnchecked((k << 1) - 2, 1u32) }
    let (r2Int, r2Arr) = mod(0u64, r2HighArr, mInt, mArr)
    let r2Limbs = packToLimbs(r2Int, r2Arr, k)

    let prodBuf = Array<UInt32>((k << 1) + 1, repeat: 0u32)
    let scratchLen = if (k >= KARATSUBA_MUL_THRESHOLD) { (k * 5) + 64 } else { 1 }
    let scratch = Array<UInt32>(scratchLen, repeat: 0u32)

    // oneMont = R mod m = montReduce(r2Limbs)
    let oneMont = Array<UInt32>(k, repeat: 0u32)
    r2Limbs.copyTo(prodBuf, 0, 0, k)
    zeroLimbs(prodBuf, k, k + 1)
    montReduce(prodBuf, modLimbs, m0NegInv, k, oneMont)

    // baseMont = base * R mod m = montMul(base, R^2)
    let baseLimbs = packToLimbs(baseInt, baseArr, k)
    let baseMont = Array<UInt32>(k, repeat: 0u32)
    montMul(baseLimbs, r2Limbs, modLimbs, m0NegInv, k, prodBuf, scratch, baseMont)

    let totalBits = absBitLen(expInt, expArr)
    var acc = Array<UInt32>(k, repeat: 0u32)
    var tmp = Array<UInt32>(k, repeat: 0u32)

    if (totalBits >= 32) {
        // 4-bit fixed window MSB-to-LSB
        let table = Array<Array<UInt32>>(16, repeat: oneMont)
        table[1] = baseMont
        var w = 2
        while (w < 16) {
            let entry = Array<UInt32>(k, repeat: 0u32)
            montMul(table[w - 1], baseMont, modLimbs, m0NegInv, k, prodBuf, scratch, entry)
            table[w] = entry
            w += 1
        }
        let remBits = totalBits & 3
        let firstWidth = if (remBits == 0) { 4 } else { remBits }
        var bitPos = totalBits - 1
        let firstWin = getAbsBits4(expInt, expArr, bitPos, firstWidth)
        table[firstWin].copyTo(acc, 0, 0, k)
        bitPos -= firstWidth
        while (bitPos >= 0) {
            montSqr(acc, modLimbs, m0NegInv, k, prodBuf, scratch, tmp)
            montSqr(tmp, modLimbs, m0NegInv, k, prodBuf, scratch, acc)
            montSqr(acc, modLimbs, m0NegInv, k, prodBuf, scratch, tmp)
            montSqr(tmp, modLimbs, m0NegInv, k, prodBuf, scratch, acc)
            let win = getAbsBits4(expInt, expArr, bitPos, 4)
            if (win != 0) {
                montMul(acc, table[win], modLimbs, m0NegInv, k, prodBuf, scratch, tmp)
                let sw = acc
                acc = tmp
                tmp = sw
            }
            bitPos -= 4
        }
    } else {
        // Binary MSB-to-LSB
        baseMont.copyTo(acc, 0, 0, k)
        var bitPos = totalBits - 2
        while (bitPos >= 0) {
            montSqr(acc, modLimbs, m0NegInv, k, prodBuf, scratch, tmp)
            let sw = acc
            acc = tmp
            tmp = sw
            if (getAbsBit(expInt, expArr, bitPos)) {
                montMul(acc, baseMont, modLimbs, m0NegInv, k, prodBuf, scratch, tmp)
                let sw2 = acc
                acc = tmp
                tmp = sw2
            }
            bitPos -= 1
        }
    }

    // Convert back from Montgomery domain: result = montReduce(acc)
    acc.copyTo(prodBuf, 0, 0, k)
    zeroLimbs(prodBuf, k, k + 1)
    montReduce(prodBuf, modLimbs, m0NegInv, k, tmp)
    return unpackFromLimbs(tmp, k)
}

// mul
@OverflowWrapping
func mul(mInt: UInt64, mArr: Array<UInt32>, mulInt: UInt64, mulArr: Array<UInt32>): (UInt64, Array<UInt32>) {
    let mLen = mArr.size
    let mulLen = mulArr.size
    if (mLen == 0 && mulLen == 0) {
        if ((mInt | mulInt) <= 0xFFFF_FFFF) {
            return (mInt * mulInt, EMPTY_ARRAY)
        }
        let (int, rArr0, rArr1) = uInt64Mul(mInt, mulInt)
        if (rArr1 != 0) {
            let arr = Array<UInt32>(2, repeat: rArr0)
            unsafe { arr.setUnchecked(1, rArr1) }
            return (int, arr)
        }
        if (rArr0 != 0) {
            return (int, Array<UInt32>(1, repeat: rArr0))
        }
        return (int, EMPTY_ARRAY)
    }
    if (mulLen == 0) {
        if (mulInt == 0) {
            return (0, EMPTY_ARRAY)
        }
        if (mulInt == 1) {
            return (mInt, mArr.clone())
        }
        if (mulInt <= 0xFFFF_FFFF) {
            return mulBigByUInt32(mInt, mArr, mulInt)
        }
        return mulBigByUInt64(mInt, mArr, mulInt)
    }
    if (mLen == 0) {
        if (mInt == 0) {
            return (0, EMPTY_ARRAY)
        }
        if (mInt == 1) {
            return (mulInt, mulArr.clone())
        }
        if (mInt <= 0xFFFF_FFFF) {
            return mulBigByUInt32(mulInt, mulArr, mInt)
        }
        return mulBigByUInt64(mulInt, mulArr, mInt)
    }
    // Karatsuba fast path for large multiplications (entry threshold amortizes pack/unpack)
    if (mLen + 2 >= KARATSUBA_ENTRY_THRESHOLD && mulLen + 2 >= KARATSUBA_ENTRY_THRESHOLD) {
        let aLen = mLen + 2
        let bLen = mulLen + 2
        let a = packToLimbs(mInt, mArr, aLen)
        let b = packToLimbs(mulInt, mulArr, bLen)
        let out = Array<UInt32>(aLen + bLen, repeat: 0u32)
        let maxLen = if (aLen > bLen) { aLen } else { bLen }
        let scratch = Array<UInt32>(maxLen * 5 + 64, repeat: 0u32)
        mulLimbsKaratsuba(a, 0, aLen, b, 0, bLen, out, 0, scratch, 0)
        return unpackFromLimbs(out, aLen + bLen)
    }
    let (int, rArr0, rArr1) = uInt64Mul(mInt, mulInt)
    let rArr = Array<UInt32>(mLen + mulLen + 2, repeat: 0)
    unsafe {
        rArr.setUnchecked(0, rArr0)
        rArr.setUnchecked(1, rArr1)
    }
    let mulLo = mulInt & 0xFFFF_FFFF
    let mulHi = mulInt >> 32
    if ((mulLo | mulHi) != 0u64) {
        mulBy2UInt32InSitu(rArr, mArr, mulLo, mulHi, 0)
    }
    let mLo = mInt & 0xFFFF_FFFF
    let mHi = mInt >> 32
    if ((mLo | mHi) != 0u64) {
        mulBy2UInt32InSitu(rArr, mulArr, mLo, mHi, 0)
    }
    // Fused 2-limb outer loop on shorter operand
    if (mLen <= mulLen) {
        var i = 0
        while (i + 2 <= mLen) {
            let s0 = unsafe { UInt64(mArr.getUnchecked(i)) }
            let s1 = unsafe { UInt64(mArr.getUnchecked(i + 1)) }
            if ((s0 | s1) != 0u64) {
                mulBy2UInt32InSitu(rArr, mulArr, s0, s1, i + 2)
            }
            i += 2
        }
        if (i < mLen) {
            let limb = unsafe { UInt64(mArr.getUnchecked(i)) }
            if (limb != 0) {
                mulByUInt32InSitu(rArr, mulArr, limb, i + 2)
            }
        }
    } else {
        var i = 0
        while (i + 2 <= mulLen) {
            let s0 = unsafe { UInt64(mulArr.getUnchecked(i)) }
            let s1 = unsafe { UInt64(mulArr.getUnchecked(i + 1)) }
            if ((s0 | s1) != 0u64) {
                mulBy2UInt32InSitu(rArr, mArr, s0, s1, i + 2)
            }
            i += 2
        }
        if (i < mulLen) {
            let limb = unsafe { UInt64(mulArr.getUnchecked(i)) }
            if (limb != 0) {
                mulByUInt32InSitu(rArr, mArr, limb, i + 2)
            }
        }
    }
    return (int, normalize(rArr))
}

// compare the intArr
@OverflowWrapping
func compareAbsArr(thisArr: Array<UInt32>, thatArr: Array<UInt32>, offset: Int64): Int64 {
    let thisLen = thisArr.size
    let thatLen = thatArr.size
    if (thisLen > thatLen + offset) {
        return 1
    } else if (thisLen < thatLen + offset) {
        return -1
    }
    unsafe {
        var i = thatLen - 1
        while (i >= 0) {
            let a = thisArr.getUnchecked(i + offset)
            let b = thatArr.getUnchecked(i)
            if (a > b) {
                return 1
            } else if (a < b) {
                return -1
            }
            i--
        }
        var j = 0
        while (j < offset) {
            if (thisArr.getUnchecked(j) != 0) {
                return 1
            }
            j++
        }
    }
    return 0
}

func isNoLessThan(thisInt: UInt64, thisArr: Array<UInt32>, thatInt: UInt64, thatArr: Array<UInt32>): Bool {
    let c = compareAbsArr(normalize(thisArr), normalize(thatArr), 0)
    if (c == 0) {
        return thisInt >= thatInt
    }
    return c == 1
}

// gcd
func gcd(int1: UInt64, int1Arr: Array<UInt32>, int2: UInt64, int2Arr: Array<UInt32>): (UInt64, Array<UInt32>) {
    if (int1Arr.size == 0 && int2Arr.size == 0) {
        return (gcd(int1, int2), EMPTY_ARRAY)
    }
    var i1Int = int1
    var i1Arr = int1Arr.clone()
    var i2Int = int2
    var i2Arr = int2Arr.clone()
    var shift = 0
    while (i1Int != i2Int || normalize(i1Arr) != normalize(i2Arr)) {
        while ((i1Int & 1) == 0) {
            (i1Int, i1Arr) = divBy2Insitu(i1Int, i1Arr)
            if ((i2Int & 1) == 0) {
                (i2Int, i2Arr) = divBy2Insitu(i2Int, i2Arr)
                shift++
            }
        }
        while ((i2Int & 1) == 0) {
            (i2Int, i2Arr) = divBy2Insitu(i2Int, i2Arr)
        }
        if (i1Int == i2Int && normalize(i1Arr) == normalize(i2Arr)) {
            break
        }
        if (!isNoLessThan(i1Int, i1Arr, i2Int, i2Arr)) {
            (i1Int, i2Int) = (i2Int, i1Int)
            (i1Arr, i2Arr) = (i2Arr, i1Arr)
        }
        var isIntNeg = false
        i1Int = if (i1Int >= i2Int) {
            i1Int - i2Int
        } else {
            isIntNeg = true
            i2Int - i1Int
        }
        if (isIntNeg) {
            subAndBorrow(i1Arr, 0, 1)
            i1Int = 0xFFFF_FFFF_FFFF_FFFF - i1Int + 1
        }
        subInSitu(i1Arr, normalize(i2Arr), 0)
    }
    let deltaSize = i1Arr.size - normalize(i1Arr).size
    (i1Int, i1Arr) = shiftLeftInSitu(i1Int, i1Arr, shift, deltaSize)
    return (i1Int, normalize(i1Arr))
}

func exgcdToInverse(thisBig: BigInt, thatBig: BigInt): (BigInt, BigInt) {
    if (thatBig.sign == 0) {
        // the gcd of thisBig and thatBig must be 1
        if (thisBig.int != 1 || thisBig.intArr.size != 0) {
            throw IllegalArgumentException(
                "Invalid argument: cannot compute modular inverse when values are not relatively prime.")
        }
        return (BigInt(1), BigInt(0))
    }
    let (quo, rem) = thisBig.euclideanDivAndMod(thatBig)
    let (x, y) = exgcdToInverse(thatBig, rem)
    return (y, x - quo * y)
}

@OverflowWrapping
func knuthDivGuessQ(normalizedDividend: Array<UInt32>, normalizedDivisor: Array<UInt32>, sizeD: Int64, j: Int64): UInt64 {
    unsafe {
        // Knuth Algorithm D Step D3: estimate quotient digit q
        let dd = (UInt64(normalizedDividend.getUnchecked(sizeD + j)) << 32) |
            UInt64(normalizedDividend.getUnchecked(sizeD + j - 1))
        let d = UInt64(normalizedDivisor.getUnchecked(sizeD - 1))
        var q = dd / d

        if (q == 0) {
            return 0
        }

        var r = dd - q * d
        let vNext = UInt64(normalizedDivisor.getUnchecked(sizeD - 2))
        let uNext = UInt64(normalizedDividend.getUnchecked(sizeD + j - 2))
        while (r <= 0xFFFF_FFFF) {
            if (q > 0xFFFF_FFFF || q * vNext > ((r << 32) | uNext)) {
                q--
                r += d
            } else {
                break
            }
        }
        if (q == 0) {
            return 0
        }

        // Step D4: fused in-place multiply-subtract u[j..j+sizeD] -= q * v[0..sizeD-1] (4x unrolled)
        var borrow: UInt64 = 0
        var i = 0
        while (i + 4 <= sizeD) {
            let p0 = q * UInt64(normalizedDivisor.getUnchecked(i)) + borrow
            let u0 = UInt64(normalizedDividend.getUnchecked(j + i))
            let d0 = u0 - (p0 & 0xFFFF_FFFF)
            normalizedDividend.setUnchecked(j + i, UInt32(d0))
            borrow = (p0 >> 32) + (d0 >> 63)

            let p1 = q * UInt64(normalizedDivisor.getUnchecked(i + 1)) + borrow
            let u1 = UInt64(normalizedDividend.getUnchecked(j + i + 1))
            let d1 = u1 - (p1 & 0xFFFF_FFFF)
            normalizedDividend.setUnchecked(j + i + 1, UInt32(d1))
            borrow = (p1 >> 32) + (d1 >> 63)

            let p2 = q * UInt64(normalizedDivisor.getUnchecked(i + 2)) + borrow
            let u2 = UInt64(normalizedDividend.getUnchecked(j + i + 2))
            let d2 = u2 - (p2 & 0xFFFF_FFFF)
            normalizedDividend.setUnchecked(j + i + 2, UInt32(d2))
            borrow = (p2 >> 32) + (d2 >> 63)

            let p3 = q * UInt64(normalizedDivisor.getUnchecked(i + 3)) + borrow
            let u3 = UInt64(normalizedDividend.getUnchecked(j + i + 3))
            let d3 = u3 - (p3 & 0xFFFF_FFFF)
            normalizedDividend.setUnchecked(j + i + 3, UInt32(d3))
            borrow = (p3 >> 32) + (d3 >> 63)
            i += 4
        }
        while (i < sizeD) {
            let p = q * UInt64(normalizedDivisor.getUnchecked(i)) + borrow
            let uVal = UInt64(normalizedDividend.getUnchecked(j + i))
            let diff = uVal - (p & 0xFFFF_FFFF)
            normalizedDividend.setUnchecked(j + i, UInt32(diff))
            borrow = (p >> 32) + (diff >> 63)
            i++
        }

        // Step D5 & D6: check borrow against top limb u[j + sizeD]; add back v if negative
        let uTop = UInt64(normalizedDividend.getUnchecked(j + sizeD))
        if (uTop >= borrow) {
            normalizedDividend.setUnchecked(j + sizeD, UInt32(uTop - borrow))
        } else {
            q--
            var carry: UInt64 = 0
            i = 0
            while (i < sizeD) {
                let sum = UInt64(normalizedDividend.getUnchecked(j + i)) +
                    UInt64(normalizedDivisor.getUnchecked(i)) + carry
                normalizedDividend.setUnchecked(j + i, UInt32(sum))
                carry = sum >> 32
                i++
            }
            normalizedDividend.setUnchecked(j + sizeD, UInt32(uTop - borrow + carry))
        }
        return q
    }
}

@OverflowWrapping
func knuthDivGuessQ(normalizedDividend: Array<UInt32>, normalizedDivisor: UInt64, j: Int64): UInt64 {
    unsafe {
        // the UInt64 int of the dividend is copied in normalizedDividend array (occupies two UInt32)
        let dd = (UInt64(normalizedDividend.getUnchecked(j + 2)) << 32) |
            UInt64(normalizedDividend.getUnchecked(j + 1))
        let d = normalizedDivisor >> 32
        let d0 = normalizedDivisor & 0xFFFF_FFFF
        var q = dd / d

        if (q == 0) {
            return 0
        }

        var r = dd - q * d
        let u0 = UInt64(normalizedDividend.getUnchecked(j))
        while (r <= 0xFFFF_FFFF) {
            if (q > 0xFFFF_FFFF || q * d0 > ((r << 32) | u0)) {
                q--
                r += d
            } else {
                break
            }
        }
        if (q == 0) {
            return 0
        }

        // Exact 2-limb in-place multiply-subtract (D3 guarantees q * normalizedDivisor <= u[j..j+2])
        let p0 = q * d0
        let diff0 = u0 - (p0 & 0xFFFF_FFFF)
        normalizedDividend.setUnchecked(j, UInt32(diff0))
        let borrow0 = (p0 >> 32) + (diff0 >> 63)

        let p1 = q * d + borrow0
        let u1 = UInt64(normalizedDividend.getUnchecked(j + 1))
        let diff1 = u1 - (p1 & 0xFFFF_FFFF)
        normalizedDividend.setUnchecked(j + 1, UInt32(diff1))
        let borrow1 = (p1 >> 32) + (diff1 >> 63)

        let u2 = UInt64(normalizedDividend.getUnchecked(j + 2))
        normalizedDividend.setUnchecked(j + 2, UInt32(u2 - borrow1))
        return q
    }
}

// for Miller-Rabin test
// looking for the nontrivial square root of 1
// (x^2 mod n = 1, the square root except ±1)
// if find one, n is composite, this function will return true
func witness(a: BigInt, n: BigInt): Bool {
    let (subOneInt, subOneArr) = subOne(n.int, n.intArr, false)
    let subOne = BigInt(subOneInt, normalize(subOneArr), false)
    let t = trailingZeros(subOne)
    let u = subOne >> t
    // only four cases,
    //  see flowing:
    let x0 = a.modPow(u, m: n)
    var x0Int = x0.int
    var x0Arr = x0.intArr
    // 1. X = <1,1,...,1>
    //  return false
    if (x0Int == 1 && x0Arr.size == 0) {
        return false
    }
    for (_ in 0..t) {
        // 2. X = <...,-1,1,...,1>
        //  return false
        if (x0Int == subOneInt && x0Arr == subOneArr) {
            return false
        }
        var (x1Int, x1Arr) = sqr(x0Int, x0Arr)
        (x1Int, x1Arr) = mod(x1Int, x1Arr, n.int, n.intArr)
        // 3. X = <...,d,1,...,1>
        //  return true
        // find the nontrivial square root of 1
        if (x1Int == 1 && x1Arr.size == 0) {
            return true
        }
        x0Int = x1Int
        x0Arr = x1Arr
    }
    // 4. X = <...,d>
    //  return true
    // by Fermat's theorem
    if (x0Int != 1 || x0Arr.size != 0) {
        return true
    }
    return false
}

extend BigInt <: Number<BigInt> {}

extend BigInt <: Integer<BigInt> {
    public static func isSigned(): Bool {
        true
    }
}
