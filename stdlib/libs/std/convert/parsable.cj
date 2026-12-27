/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

/**
 * @file
 *
 * This file defines some base64 convert methods.
 *
 */

package std.convert

@FastNative
foreign func CJ_STRTOD(str: CString): CPointer<Float64>

@FastNative
foreign func CJ_STRTOF_LEN(ptr: CPointer<UInt8>, len: UIntNative, out: CPointer<Float32>): Int32

@FastNative
foreign func CJ_STRTOD_LEN(ptr: CPointer<UInt8>, len: UIntNative, out: CPointer<Float64>): Int32

/**
 * @Description Provide an unified abstraction to support specific types of parsing from strings.
 *
 * @since 0.17.4
 */
public interface Parsable<T> {

    /**
     * @Description Provides an abstract function to support specific types of parsing from strings.
     *
     * @param value of String.
     * @return Parameters of T.
     *
     * @since 0.31.2
     */
    static func parse(value: String): T

    /**
     * @Description Provides an abstract function to support specific types of parsing from strings.
     *
     * @param value of String.
     * @return Parameters of Option<T>.
     *
     * @since 0.31.2
     */
    static func tryParse(value: String): Option<T>
}

public interface RadixConvertible<T> {
    static func parse(value: String, radix!: Int64): T

    static func tryParse(value: String, radix!: Int64): Option<T>

    func toString(radix!: Int64): String
}

@When[local_mode_api == "on"]
@OverflowWrapping
func parseCompInt(rawData: Array<Byte> @local?, startOffset: Int64, formatBaseNum: UInt64, multmin: UInt64,
    maxAbsVal: UInt64, isMark!: Bool = true): UInt64 {
    let end = rawData.size
    var start = startOffset
    if (isMark && formatBaseNum != 10u64) {
        start += 2
    }
    let sliceLen = end - start
    var num: UInt64 = 0u64
    var lineLength: Int64 = 0
    var digitCount: Int64 = 0
    var lastWasUnderscore: Bool = false
    var i = start
    while (i < end) {
        let b = unsafe { rawData.getUnchecked(i) }
        if (b == b'_') {
            if (digitCount == 0 || lastWasUnderscore) {
                throw IllegalArgumentException("The part of value convert failed.")
            }
            lastWasUnderscore = true
            lineLength++
            i++
            continue
        }
        lastWasUnderscore = false
        let digit = decodeDigit(b)
        if (digit >= formatBaseNum || lineLength >= sliceLen) {
            throw IllegalArgumentException("The part of value convert failed.")
        }
        if (num > multmin) {
            throw IllegalArgumentException("The part of value convert failed.")
        }
        num *= formatBaseNum
        if (maxAbsVal - num < digit) {
            throw IllegalArgumentException("The part of value convert failed.")
        }
        num += digit
        digitCount++
        i++
    }
    if (digitCount == 0 || lastWasUnderscore) {
        throw IllegalArgumentException("The part of value convert failed.")
    }
    return num
}

@OverflowWrapping
func parseCompInt(rawData: Array<Byte>, startOffset: Int64, formatBaseNum: UInt64, multmin: UInt64, maxAbsVal: UInt64,
    isMark!: Bool = true): UInt64 {
    let end = rawData.size
    var start = startOffset
    if (isMark && formatBaseNum != 10u64) {
        start += 2
    }
    let sliceLen = end - start
    var num: UInt64 = 0u64
    var lineLength: Int64 = 0
    var digitCount: Int64 = 0
    var lastWasUnderscore: Bool = false
    var i = start
    while (i < end) {
        let b = unsafe { rawData.getUnchecked(i) }
        if (b == b'_') {
            if (digitCount == 0 || lastWasUnderscore) {
                throw IllegalArgumentException("The part of value convert failed.")
            }
            lastWasUnderscore = true
            lineLength++
            i++
            continue
        }
        lastWasUnderscore = false
        let digit = decodeDigit(b)
        if (digit >= formatBaseNum || lineLength >= sliceLen) {
            throw IllegalArgumentException("The part of value convert failed.")
        }
        if (num > multmin) {
            throw IllegalArgumentException("The part of value convert failed.")
        }
        num *= formatBaseNum
        if (maxAbsVal - num < digit) {
            throw IllegalArgumentException("The part of value convert failed.")
        }
        num += digit
        digitCount++
        i++
    }
    if (digitCount == 0 || lastWasUnderscore) {
        throw IllegalArgumentException("The part of value convert failed.")
    }
    return num
}

@OverflowWrapping
func tryParseCompInt(rawData: Array<Byte>, startOffset: Int64, formatBaseNum: UInt64, multmin: UInt64,
    maxAbsVal: UInt64, isMark!: Bool = true): (Bool, UInt64) {
    let end = rawData.size
    var start = startOffset
    if (isMark && formatBaseNum != 10u64) {
        start += 2
    }
    let sliceLen = end - start
    var num: UInt64 = 0u64
    var lineLength: Int64 = 0
    var digitCount: Int64 = 0
    var lastWasUnderscore: Bool = false
    var i = start
    while (i < end) {
        let b = unsafe { rawData.getUnchecked(i) }
        if (b == b'_') {
            if (digitCount == 0 || lastWasUnderscore) {
                return (false, 0u64)
            }
            lastWasUnderscore = true
            lineLength++
            i++
            continue
        }
        lastWasUnderscore = false
        let digit = decodeDigit(b)
        if (digit >= formatBaseNum || lineLength >= sliceLen) {
            return (false, 0u64)
        }
        if (num > multmin) {
            return (false, 0u64)
        }
        num *= formatBaseNum
        if (maxAbsVal - num < digit) {
            return (false, 0u64)
        }
        num += digit
        digitCount++
        i++
    }
    if (digitCount == 0 || lastWasUnderscore) {
        return (false, 0u64)
    }
    return (true, num)
}

// Caller guarantees eight available bytes. Byte loads work on unaligned slices too.
// Validate all lanes together, then combine adjacent pairs, quads and octets.
@Frozen
@OverflowWrapping
private func eightDigits(bytes: Array<Byte>, i: Int64): UInt64 {
    let word = unsafe {
        UInt64(bytes.getUnchecked(i)) | (UInt64(bytes.getUnchecked(i + 1)) << 8) |
        (UInt64(bytes.getUnchecked(i + 2)) << 16) | (UInt64(bytes.getUnchecked(i + 3)) << 24) |
        (UInt64(bytes.getUnchecked(i + 4)) << 32) | (UInt64(bytes.getUnchecked(i + 5)) << 40) |
        (UInt64(bytes.getUnchecked(i + 6)) << 48) | (UInt64(bytes.getUnchecked(i + 7)) << 56)
    }
    let digits = word - 0x3030303030303030u64
    if (((digits | (word + 0x4646464646464646u64)) & 0x8080808080808080u64) != 0u64) {
        return UInt64.Max
    }
    let pairs = ((digits * 2561u64) >> 8) & 0x00ff00ff00ff00ffu64
    let quads = ((pairs * 6553601u64) >> 16) & 0x0000ffff0000ffffu64
    return (quads & 0xffffu64) * 10000u64 + (quads >> 32)
}

@OverflowWrapping
private func parseHexPrefix(bytes: Array<Byte>, start: Int64, limit: UInt64): (Int32, UInt64) {
    let n = bytes.size
    if (n - start < 3 || n - start > 18 || (unsafe { bytes.getUnchecked(start + 1) } | 32u8) != b'x') {
        return (2, 0u64)
    }
    var acc = 0u64
    var i = start + 2
    while (i < n) {
        let digit = decodeDigit(unsafe { bytes.getUnchecked(i) })
        if (digit >= 16u64) {
            return (2, 0u64)
        }
        acc = (acc << 4) | digit
        i++
    }
    return if (acc <= limit) { (0i32, acc) } else { (1i32, 0u64) }
}

@Frozen
@OverflowWrapping
func fastParseSignedCore(data: String, maxPos: UInt64, maxNeg: UInt64, maxDigits: Int64): (Int32, Int64) {
    let bytes = unsafe { data.rawData() }
    let n = bytes.size
    if (n == 0) {
        return (1, 0)
    }
    var pos: Int64 = 0
    var isNeg = false
    var b0 = unsafe { bytes.getUnchecked(0) }
    if (b0 == b'-') {
        if (n == 1) {
            return (1, 0)
        }
        isNeg = true
        pos = 1
        b0 = unsafe { bytes.getUnchecked(1) }
    }
    let d0 = b0 - b'0'
    if (d0 == 0u8) {
        if (pos + 1 == n) {
            return (0, 0)
        }
        return (2, 0)
    }
    if (d0 > 9u8) {
        return (1, 0)
    }
    let len = n - pos
    if (len > maxDigits) {
        return (2, 0)
    }
    var acc: UInt64 = UInt64(d0)
    var i = pos + 1
    if (len >= 8) {
        acc = eightDigits(bytes, pos)
        if (acc == UInt64.Max) {
            return (2, 0)
        }
        i = pos + 8
        if (len >= 16) {
            let next = eightDigits(bytes, i)
            if (next == UInt64.Max) {
                return (2, 0)
            }
            acc = acc * 100000000u64 + next
            i += 8
        }
    }
    while (i < n) {
        let digit = unsafe { bytes.getUnchecked(i) } - b'0'
        if (digit > 9u8) {
            return (2, 0)
        }
        acc = acc * 10u64 + UInt64(digit)
        i++
    }
    let limit = if (isNeg) { maxNeg } else { maxPos }
    if (acc > limit) {
        return (1, 0)
    }
    if (isNeg) {
        return (0, Int64(-acc))
    }
    return (0, Int64(acc))
}

@Frozen
@OverflowWrapping
func fastParseUnsignedCore(data: String, maxVal: UInt64, maxDigits: Int64): (Int32, UInt64) {
    let bytes = unsafe { data.rawData() }
    let n = bytes.size
    if (n == 0) {
        return (1, 0u64)
    }
    let b0 = unsafe { bytes.getUnchecked(0) }
    let d0 = b0 - b'0'
    if (d0 == 0u8 && n > 1) {
        return parseHexPrefix(bytes, 0, maxVal)
    }
    if (d0 > 9u8 || n > maxDigits) {
        return (2, 0u64)
    }
    var acc = UInt64(d0)
    var i = 1
    if (n >= 8) {
        acc = eightDigits(bytes, 0)
        if (acc == UInt64.Max) {
            return (2, 0u64)
        }
        i = 8
        if (n >= 16) {
            let next = eightDigits(bytes, 8)
            if (next == UInt64.Max) {
                return (2, 0u64)
            }
            acc = acc * 100000000u64 + next
            i = 16
        }
    }
    // Check the twentieth digit separately before multiplying by ten.
    let end = if (n == 20) { 19 } else { n }
    while (i < end) {
        let digit = unsafe { bytes.getUnchecked(i) } - b'0'
        if (digit > 9u8) {
            return (2, 0u64)
        }
        acc = acc * 10u64 + UInt64(digit)
        i++
    }
    if (end < n) {
        let digit = unsafe { bytes.getUnchecked(end) } - b'0'
        if (digit > 9u8 || acc > DECIMAL_OVERFLOW_LIMIT_UI64 || acc * 10u64 > UInt64.Max - UInt64(digit)) {
            return (2, 0u64)
        }
        acc = acc * 10u64 + UInt64(digit)
    }
    if (acc > maxVal) {
        return (1, 0u64)
    }
    return (0, acc)
}

@OverflowWrapping
func parseSignedSlow(data: String, typeName: String, maxPos: UInt64, maxNeg: UInt64): Int64 {
    let (bytes, startOffset, isNegative) = getDataAndFlag(data, true, typeName)
    let maxAbs = if (isNegative == 0) { maxNeg } else { maxPos }
    var (formatBaseNum, multmin, maxAbsVal): (UInt64, UInt64, UInt64) = (FOTMAT_BASE_NUM_UI64_10, maxAbs / 10u64, maxAbs)
    if (bytes.size - startOffset > 1 && unsafe { bytes.getUnchecked(startOffset) } == b'0') {
        let (status, value) = parseHexPrefix(bytes, startOffset, maxAbs)
        if (status == 0) {
            return if (isNegative == 0) { Int64(-value) } else { Int64(value) }
        }
        (formatBaseNum, multmin, maxAbsVal) = getBaseInfosFromPrefix(unsafe { bytes.getUnchecked(startOffset + 1) }, maxAbs)
    }
    let num: UInt64 = parseCompInt(bytes, startOffset, formatBaseNum, multmin, maxAbsVal)
    if (isNegative == 0) {
        return Int64(-num)
    }
    return Int64(num)
}

@OverflowWrapping
func tryParseSignedSlow(data: String, maxPos: UInt64, maxNeg: UInt64): (Bool, Int64) {
    let (ok, bytes, startOffset, isNegative) = getTryDataAndFlag(data, true)
    if (!ok) {
        return (false, 0)
    }
    let maxAbs = if (isNegative == 0) { maxNeg } else { maxPos }
    var (formatBaseNum, multmin, maxAbsVal): (UInt64, UInt64, UInt64) = (FOTMAT_BASE_NUM_UI64_10, maxAbs / 10u64, maxAbs)
    if (bytes.size - startOffset > 1 && unsafe { bytes.getUnchecked(startOffset) } == b'0') {
        let (prefixOk, baseNum, mm, ma) = tryGetBaseInfosFromPrefix(unsafe { bytes.getUnchecked(startOffset + 1) }, maxAbs)
        if (!prefixOk) {
            return (false, 0)
        }
        (formatBaseNum, multmin, maxAbsVal) = (baseNum, mm, ma)
    }
    let (parsed, n) = tryParseCompInt(bytes, startOffset, formatBaseNum, multmin, maxAbsVal)
    if (!parsed) {
        return (false, 0)
    }
    if (isNegative == 0) {
        return (true, Int64(-n))
    }
    return (true, Int64(n))
}

@OverflowWrapping
func parseUnsignedSlow(data: String, typeName: String, maxVal: UInt64): UInt64 {
    let (bytes, startOffset, _) = getDataAndFlag(data, false, typeName)
    var (formatBaseNum, multmin, maxAbsVal): (UInt64, UInt64, UInt64) = (FOTMAT_BASE_NUM_UI64_10, maxVal / 10u64, maxVal)
    if (bytes.size - startOffset > 1 && unsafe { bytes.getUnchecked(startOffset) } == b'0') {
        (formatBaseNum, multmin, maxAbsVal) = getBaseInfosFromPrefix(unsafe { bytes.getUnchecked(startOffset + 1) }, maxVal)
    }
    return parseCompInt(bytes, startOffset, formatBaseNum, multmin, maxAbsVal)
}

@OverflowWrapping
func tryParseUnsignedSlow(data: String, maxVal: UInt64): (Bool, UInt64) {
    let (ok, bytes, startOffset, _) = getTryDataAndFlag(data, false)
    if (!ok) {
        return (false, 0u64)
    }
    var (formatBaseNum, multmin, maxAbsVal): (UInt64, UInt64, UInt64) = (FOTMAT_BASE_NUM_UI64_10, maxVal / 10u64, maxVal)
    if (bytes.size - startOffset > 1 && unsafe { bytes.getUnchecked(startOffset) } == b'0') {
        let (prefixOk, baseNum, mm, ma) = tryGetBaseInfosFromPrefix(unsafe { bytes.getUnchecked(startOffset + 1) }, maxVal)
        if (!prefixOk) {
            return (false, 0u64)
        }
        (formatBaseNum, multmin, maxAbsVal) = (baseNum, mm, ma)
    }
    return tryParseCompInt(bytes, startOffset, formatBaseNum, multmin, maxAbsVal)
}

/*
 * @Description The Int8 is extended to provide the functions of parsing a string into Int8 or Option<Int8> type.
 *
 * @since 0.17.4
 */
extend Int8 <: Parsable<Int8> {

    /**
     * @Description Convert a string of Int8 literals to an Int8 value. If the failure occurs, IllegalArgumentException will be throwed.
     *
     * @param data of String.
     * @return Parameters of Int8.
     *
     * @since 0.31.2
     *
     * @throws IllegalArgumentException if the string is empty, or if the string is starting with "+",
     * or if failing to convert to Int8, or if the value after conversion is out of the Int8 range,
     * or if there is an invalid utf8 code in the string.
     */
    @Frozen
    @OverflowWrapping
    public static func parse(data: String): Int8 {
        let (status, val) = fastParseSignedCore(data, MAXVAL_I8, MAXABSVAL_I8, 3)
        if (status == 0) {
            return Int8(val)
        }
        return Int8(parseSignedSlow(data, "Int8", MAXVAL_I8, MAXABSVAL_I8))
    }

    /**
     * @Description Convert a string of Int8 literals to an Option<Int8> value. If the failure occurs, Option<Int8>.None will be returned.
     *
     * @param data of String.
     * @return Parameters of Option<Int8>.
     * @throws IllegalArgumentException if there is an invalid utf8 code in the string
     *
     * @since 0.31.2
     */
    @Frozen
    @OverflowWrapping
    public static func tryParse(data: String): Option<Int8> {
        let (status, val) = fastParseSignedCore(data, MAXVAL_I8, MAXABSVAL_I8, 3)
        if (status == 0) {
            return Some(Int8(val))
        }
        if (status == 1) {
            return None
        }
        let (ok, slowVal) = tryParseSignedSlow(data, MAXVAL_I8, MAXABSVAL_I8)
        if (ok) {
            return Some(Int8(slowVal))
        }
        return None
    }
}

extend Int8 <: RadixConvertible<Int8> {
    @OverflowWrapping
    public static func parse(value: String, radix!: Int64): Int8 {
        let (bytes, startOffset, isNegative) = getDataAndFlagWithRadix(value, true, "Int8", radix)
        let (formatBaseNum, multmin, maxAbsVal) = getBaseInfosWithRadix(TypeBase.I8, isNegative, radix)
        let num: UInt64 = parseCompInt(bytes, startOffset, formatBaseNum, multmin, maxAbsVal, isMark: false)
        if (isNegative == 0) {
            return Int8(-num)
        }
        return Int8(num)
    }

    @OverflowWrapping
    public static func tryParse(value: String, radix!: Int64): Option<Int8> {
        let (ok, bytes, startOffset, isNegative) = getTryDataAndFlagWithRadix(value, true, radix)
        if (!ok) {
            return None
        }
        let (formatBaseNum, multmin, maxAbsVal) = getBaseInfosWithRadix(TypeBase.I8, isNegative, radix)
        let (parsed, n) = tryParseCompInt(bytes, startOffset, formatBaseNum, multmin, maxAbsVal, isMark: false)
        if (!parsed) {
            return None
        }
        if (isNegative == 0) {
            return Some(Int8(-n))
        }
        return Some(Int8(n))
    }

    @Frozen
    public func toString(radix!: Int64): String {
        return Int64(this).toString(radix: radix)
    }
}

/*
 * @Description The UInt8 is extended to provide the functions of parsing a string into UInt8 type or Option<UInt8> type.
 *
 * @since 0.17.4
 */
extend UInt8 <: Parsable<UInt8> {

    /**
     * @Description Convert a string of UInt8 literals to a UInt8 value. If the failure occurs, IllegalArgumentException will be throwed.
     *
     * @param data of String.
     * @return Parameters of UInt8.
     *
     * @since 0.31.2
     *
     * @throws IllegalArgumentException if the string is empty, or if the string is starting with "+" or "-",
     * or if failing to convert to UInt8, or if the value after conversion is out of the UInt8 range,
     * or if there is an invalid utf8 code in the string.
     */
    @Frozen
    @OverflowWrapping
    public static func parse(data: String): UInt8 {
        let (status, val) = fastParseUnsignedCore(data, MAXVAL_UI8, 3)
        if (status == 0) {
            return UInt8(val)
        }
        return UInt8(parseUnsignedSlow(data, "UInt8", MAXVAL_UI8))
    }

    /**
     * @Description Convert a string of UInt8 literals to an Option<UInt8> value. If the failure occurs, Option<UInt8>.None will be returned.
     *
     * @param data of String.
     * @return Parameters of Option<UInt8>.
     * @throws IllegalArgumentException if there is an invalid utf8 code in the string
     *
     * @since 0.31.2
     */
    @Frozen
    @OverflowWrapping
    public static func tryParse(data: String): Option<UInt8> {
        let (status, val) = fastParseUnsignedCore(data, MAXVAL_UI8, 3)
        if (status == 0) {
            return Some(UInt8(val))
        }
        if (status == 1) {
            return None
        }
        let (ok, slowVal) = tryParseUnsignedSlow(data, MAXVAL_UI8)
        if (ok) {
            return Some(UInt8(slowVal))
        }
        return None
    }
}

extend UInt8 <: RadixConvertible<UInt8> {
    @OverflowWrapping
    public static func parse(value: String, radix!: Int64): UInt8 {
        let (bytes, startOffset, isNegative) = getDataAndFlagWithRadix(value, false, "UInt8", radix)
        let (formatBaseNum, multmin, maxAbsVal) = getBaseInfosWithRadix(TypeBase.UI8, isNegative, radix)
        return UInt8(parseCompInt(bytes, startOffset, formatBaseNum, multmin, maxAbsVal, isMark: false))
    }

    @OverflowWrapping
    public static func tryParse(value: String, radix!: Int64): Option<UInt8> {
        let (ok, bytes, startOffset, u8SignFlag) = getTryDataAndFlagWithRadix(value, false, radix)
        if (!ok) {
            return None
        }
        let (u8FormatBaseNum, u8Multmin, u8MaxAbsVal) = getBaseInfosWithRadix(TypeBase.UI8, u8SignFlag, radix)
        let (parsed, u8Parsed) = tryParseCompInt(bytes, startOffset, u8FormatBaseNum, u8Multmin, u8MaxAbsVal,
            isMark: false)
        if (!parsed) {
            return None
        }
        return Some(UInt8(u8Parsed))
    }

    @Frozen
    public func toString(radix!: Int64): String {
        return UInt64(this).toString(radix: radix)
    }
}

/*
 * @Description The Int16 is extended to provide the functions of parsing a character string into Int16 type or Option<Int16> type.
 *
 * @since 0.17.4
 */
extend Int16 <: Parsable<Int16> {

    /**
     * @Description Convert a string of Int16 literals to an Int16 value. If the failure occurs, IllegalArgumentException will be throwed.
     *
     * @param data of String.
     * @return Parameters of Int16.
     *
     * @since 0.31.2
     *
     * @throws IllegalArgumentException if the string is empty, or if the string is starting with "+",
     * or if failing to convert to Int16, or if the value after conversion is out of the Int16 range,
     * @or if there is an invalid utf8 code in the string.
     */
    @Frozen
    @OverflowWrapping
    public static func parse(data: String): Int16 {
        let (status, val) = fastParseSignedCore(data, MAXVAL_I16, MAXABSVAL_I16, 5)
        if (status == 0) {
            return Int16(val)
        }
        return Int16(parseSignedSlow(data, "Int16", MAXVAL_I16, MAXABSVAL_I16))
    }

    /**
     * @Description Convert a string of Int16 literals to an Option<Int16> value. If the failure occurs, Option<Int16>.None will be returned.
     *
     * @param data of String.
     * @return Parameters of Option<Int16>.
     * @throws IllegalArgumentException if there is an invalid utf8 code in the string
     *
     * @since 0.31.2
     */
    @Frozen
    @OverflowWrapping
    public static func tryParse(data: String): Option<Int16> {
        let (status, val) = fastParseSignedCore(data, MAXVAL_I16, MAXABSVAL_I16, 5)
        if (status == 0) {
            return Some(Int16(val))
        }
        if (status == 1) {
            return None
        }
        let (ok, slowVal) = tryParseSignedSlow(data, MAXVAL_I16, MAXABSVAL_I16)
        if (ok) {
            return Some(Int16(slowVal))
        }
        return None
    }
}

extend Int16 <: RadixConvertible<Int16> {
    @OverflowWrapping
    public static func parse(value: String, radix!: Int64): Int16 {
        let (bytes, startOffset, isNegative) = getDataAndFlagWithRadix(value, true, "Int16", radix)
        let (formatBaseNum, multmin, maxAbsVal) = getBaseInfosWithRadix(TypeBase.I16, isNegative, radix)
        let num: UInt64 = parseCompInt(bytes, startOffset, formatBaseNum, multmin, maxAbsVal, isMark: false)
        if (isNegative == 0) {
            return Int16(-num)
        }
        return Int16(num)
    }

    @OverflowWrapping
    public static func tryParse(value: String, radix!: Int64): Option<Int16> {
        let (ok, bytes, startOffset, isNegative) = getTryDataAndFlagWithRadix(value, true, radix)
        if (!ok) {
            return None
        }
        let (formatBaseNum, multmin, maxAbsVal) = getBaseInfosWithRadix(TypeBase.I16, isNegative, radix)
        let (parsed, n) = tryParseCompInt(bytes, startOffset, formatBaseNum, multmin, maxAbsVal, isMark: false)
        if (!parsed) {
            return None
        }
        if (isNegative == 0) {
            return Some(Int16(-n))
        }
        return Some(Int16(n))
    }

    @Frozen
    public func toString(radix!: Int64): String {
        return Int64(this).toString(radix: radix)
    }
}

/*
 * @Description The UInt16 is extended to provide the functions of parsing character strings to UInt16 type or Option<UInt16> type.
 *
 * @since 0.17.4
 */
extend UInt16 <: Parsable<UInt16> {

    /**
     * @Description Convert a string of UInt16 literals to a UInt16 value. If the failure occurs, IllegalArgumentException will be throwed.
     *
     * @param data of String.
     * @return Parameters of UInt16.
     *
     * @since 0.31.2
     *
     * @throws IllegalArgumentException if the string is empty, or if the string is starting with "+" or "-",
     * or if failing to convert to UInt16, or if the value after conversion is out of the UInt16 range,
     * or if there is an invalid utf8 code in the string.
     */
    @Frozen
    @OverflowWrapping
    public static func parse(data: String): UInt16 {
        let (status, val) = fastParseUnsignedCore(data, MAXVAL_UI16, 5)
        if (status == 0) {
            return UInt16(val)
        }
        return UInt16(parseUnsignedSlow(data, "UInt16", MAXVAL_UI16))
    }

    /**
     * @Description Convert a string of UInt16 literals to an Option<UInt16> value. If the failure occurs, Option<UInt16>.None will be returned.
     *
     * @param data of String.
     * @return Parameters of Option<UInt16>.
     * @throws IllegalArgumentException if there is an invalid utf8 code in the string
     *
     * @since 0.31.2
     */
    @Frozen
    @OverflowWrapping
    public static func tryParse(data: String): Option<UInt16> {
        let (status, val) = fastParseUnsignedCore(data, MAXVAL_UI16, 5)
        if (status == 0) {
            return Some(UInt16(val))
        }
        if (status == 1) {
            return None
        }
        let (ok, slowVal) = tryParseUnsignedSlow(data, MAXVAL_UI16)
        if (ok) {
            return Some(UInt16(slowVal))
        }
        return None
    }
}

extend UInt16 <: RadixConvertible<UInt16> {
    @OverflowWrapping
    public static func parse(value: String, radix!: Int64): UInt16 {
        let (bytes, startOffset, isNegative) = getDataAndFlagWithRadix(value, false, "UInt16", radix)
        let (formatBaseNum, multmin, maxAbsVal) = getBaseInfosWithRadix(TypeBase.UI16, isNegative, radix)
        return UInt16(parseCompInt(bytes, startOffset, formatBaseNum, multmin, maxAbsVal, isMark: false))
    }

    @OverflowWrapping
    public static func tryParse(value: String, radix!: Int64): Option<UInt16> {
        let (ok, bytes, startOffset, isNegative) = getTryDataAndFlagWithRadix(value, false, radix)
        if (!ok) {
            return None
        }
        let (formatBaseNum, multmin, maxAbsVal) = getBaseInfosWithRadix(TypeBase.UI16, isNegative, radix)
        let (parsed, n) = tryParseCompInt(bytes, startOffset, formatBaseNum, multmin, maxAbsVal, isMark: false)
        if (!parsed) {
            return None
        }
        return Some(UInt16(n))
    }

    @Frozen
    public func toString(radix!: Int64): String {
        return UInt64(this).toString(radix: radix)
    }
}
/*
 * @Description The Int32 is extended to provide the function of parsing a character string into Int32 type or Option<Int32> type.
 *
 * @since 0.17.4
 */
extend Int32 <: Parsable<Int32> {

    /**
     * @Description Convert a string of Int32 literals to an Int32 value. If the failure occurs, IllegalArgumentException will be throwed.
     *
     * @param data of String.
     * @return Parameters of Int32.
     *
     * @since 0.31.2
     *
     * @throws IllegalArgumentException if the string is empty, or if the string is starting with "+",
     * or if failing to convert to Int32, or if the value after conversion is out of the Int32 range,
     * or if there is an invalid utf8 code in the string.
     */
    @Frozen
    @OverflowWrapping
    public static func parse(data: String): Int32 {
        let (status, val) = fastParseSignedCore(data, MAXVAL_I32, MAXABSVAL_I32, 10)
        if (status == 0) {
            return Int32(val)
        }
        return Int32(parseSignedSlow(data, "Int32", MAXVAL_I32, MAXABSVAL_I32))
    }

    /**
     * @Description Convert a string of Int32 literals to an Option<Int32> value. If the failure occurs, Option<Int32>.None will be returned.
     *
     * @param data of String.
     * @return Parameters of Option<Int32>.
     * @throws IllegalArgumentException if there is an invalid utf8 code in the string
     *
     * @since 0.31.2
     */
    @Frozen
    @OverflowWrapping
    public static func tryParse(data: String): Option<Int32> {
        let (status, val) = fastParseSignedCore(data, MAXVAL_I32, MAXABSVAL_I32, 10)
        if (status == 0) {
            return Some(Int32(val))
        }
        if (status == 1) {
            return None
        }
        let (ok, slowVal) = tryParseSignedSlow(data, MAXVAL_I32, MAXABSVAL_I32)
        if (ok) {
            return Some(Int32(slowVal))
        }
        return None
    }
}

extend Int32 <: RadixConvertible<Int32> {
    @OverflowWrapping
    public static func parse(value: String, radix!: Int64): Int32 {
        let (bytes, startOffset, isNegative) = getDataAndFlagWithRadix(value, true, "Int32", radix)
        let (formatBaseNum, multmin, maxAbsVal) = getBaseInfosWithRadix(TypeBase.I32, isNegative, radix)
        let num: UInt64 = parseCompInt(bytes, startOffset, formatBaseNum, multmin, maxAbsVal, isMark: false)
        if (isNegative == 0) {
            return Int32(-num)
        }
        return Int32(num)
    }

    @OverflowWrapping
    public static func tryParse(value: String, radix!: Int64): Option<Int32> {
        let (ok, bytes, startOffset, isNegative) = getTryDataAndFlagWithRadix(value, true, radix)
        if (!ok) {
            return None
        }
        let (formatBaseNum, multmin, maxAbsVal) = getBaseInfosWithRadix(TypeBase.I32, isNegative, radix)
        let (parsed, n) = tryParseCompInt(bytes, startOffset, formatBaseNum, multmin, maxAbsVal, isMark: false)
        if (!parsed) {
            return None
        }
        if (isNegative == 0) {
            return Some(Int32(-n))
        }
        return Some(Int32(n))
    }

    @Frozen
    public func toString(radix!: Int64): String {
        return Int64(this).toString(radix: radix)
    }
}

/*
 * @Description The UInt32 is extended to provide the functions of parsing a character string into UInt32 type or Option<UInt32> type.
 *
 * @since 0.17.4.
 */
extend UInt32 <: Parsable<UInt32> {

    /**
     * @Description Convert a string of UInt32 literals to a UInt32 value. If the failure occurs, IllegalArgumentException will be throwed.
     *
     * @param data of String.
     * @return Parameters of UInt32.
     *
     * @since 0.31.2
     *
     * @throws IllegalArgumentException if the string is empty, or if the string is starting with "+" or "-",
     * or if failing to convert to UInt32, or if the value after conversion is out of the UInt32 range,
     * or if there is an invalid utf8 code in the string.
     */
    @Frozen
    @OverflowWrapping
    public static func parse(data: String): UInt32 {
        let (status, val) = fastParseUnsignedCore(data, MAXVAL_UI32, 10)
        if (status == 0) {
            return UInt32(val)
        }
        return UInt32(parseUnsignedSlow(data, "UInt32", MAXVAL_UI32))
    }

    /**
     * @Description Convert a string of UInt32 literals to an Option<UInt32> value. If the failure occurs, Option<UInt32>.None will be returned.
     *
     * @param data of String.
     * @return Parameters of Option<UInt32>.
     * @throws IllegalArgumentException if there is an invalid utf8 code in the string
     *
     * @since 0.31.2
     */
    @Frozen
    @OverflowWrapping
    public static func tryParse(data: String): Option<UInt32> {
        let (status, val) = fastParseUnsignedCore(data, MAXVAL_UI32, 10)
        if (status == 0) {
            return Some(UInt32(val))
        }
        if (status == 1) {
            return None
        }
        let (ok, slowVal) = tryParseUnsignedSlow(data, MAXVAL_UI32)
        if (ok) {
            return Some(UInt32(slowVal))
        }
        return None
    }
}

extend UInt32 <: RadixConvertible<UInt32> {
    @OverflowWrapping
    public static func parse(value: String, radix!: Int64): UInt32 {
        let (bytes, startOffset, isNegative) = getDataAndFlagWithRadix(value, false, "UInt32", radix)
        let (formatBaseNum, multmin, maxAbsVal) = getBaseInfosWithRadix(TypeBase.UI32, isNegative, radix)
        return UInt32(parseCompInt(bytes, startOffset, formatBaseNum, multmin, maxAbsVal, isMark: false))
    }

    @OverflowWrapping
    public static func tryParse(value: String, radix!: Int64): Option<UInt32> {
        let (ok, bytes, startOffset, u32SignFlag) = getTryDataAndFlagWithRadix(value, false, radix)
        if (!ok) {
            return None
        }
        let (u32FormatBaseNum, u32Multmin, u32MaxAbsVal) = getBaseInfosWithRadix(TypeBase.UI32, u32SignFlag, radix)
        let (parsed, u32Parsed) = tryParseCompInt(bytes, startOffset, u32FormatBaseNum, u32Multmin, u32MaxAbsVal,
            isMark: false)
        if (!parsed) {
            return None
        }
        return Some(UInt32(u32Parsed))
    }

    @Frozen
    public func toString(radix!: Int64): String {
        return UInt64(this).toString(radix: radix)
    }
}

/*
 * @Description The Int64 is extended to provide the functions of parsing a character string to Int64 type or Option<Int64> type.
 *
 * @since 0.17.4
 */
extend Int64 <: Parsable<Int64> {

    /**
     * @Description Convert a string of Int64 literals to an Int64 value. If the failure occurs, IllegalArgumentException will be throwed.
     *
     * @param data of String.
     * @return Parameters of Int64.
     *
     * @since 0.31.2
     *
     * @throws IllegalArgumentException if the string is empty, or if the string is starting with "+",
     * or if failing to convert to Int64, or if the value after conversion is out of the Int64 range,
     * or if there is an invalid utf8 code in the string.
     */
    @Frozen
    @OverflowWrapping
    public static func parse(data: String): Int64 {
        // Short positive decimals need neither sign handling nor a range check.
        let n = data.size
        if (n > 0 && n < 8) {
            let bytes = unsafe { data.rawData() }
            let d = unsafe { bytes.getUnchecked(0) } - b'0'
            if (d > 0u8 && d <= 9u8) {
                var value = Int64(d)
                var i = 1
                while (i < n) {
                    let digit = unsafe { bytes.getUnchecked(i) } - b'0'
                    if (digit > 9u8) {
                        return parseSignedSlow(data, "Int64", MAXVAL_I64, MAXABSVAL_I64)
                    }
                    value = value * 10 + Int64(digit)
                    i++
                }
                return value
            }
        }
        let (status, val) = fastParseSignedCore(data, MAXVAL_I64, MAXABSVAL_I64, 19)
        if (status == 0) {
            return val
        }
        return parseSignedSlow(data, "Int64", MAXVAL_I64, MAXABSVAL_I64)
    }

    @When[local_mode_api == "on"]
    @Frozen
    @OverflowWrapping
    public static func parse(data: String @local?): Int64 {
        let (bytes, startOffset, isNegative) = getDataAndFlagLocal(data, true, "Int64")
        let maxAbs = if (isNegative == 0) { MAXABSVAL_I64 } else { MAXVAL_I64 }
        var (formatBaseNum, multmin, maxAbsVal): (UInt64, UInt64, UInt64) = (FOTMAT_BASE_NUM_UI64_10, maxAbs / 10u64, maxAbs)
        if (bytes.size - startOffset > 1 && unsafe { bytes.getUnchecked(startOffset) } == b'0') {
            (formatBaseNum, multmin, maxAbsVal) = getBaseInfosFromPrefix(unsafe { bytes.getUnchecked(startOffset + 1) }, maxAbs)
        }
        let num: UInt64 = parseCompInt(bytes, startOffset, formatBaseNum, multmin, maxAbsVal)
        if (isNegative == 0) {
            return Int64(-num)
        }
        return Int64(num)
    }

    /**
     * @Description Convert a string of Int64 literals to an Option<Int64> value. If the failure occurs, Option<Int64>.None will be returned.
     *
     * @param data of String.
     * @return Parameters of Option<Int64>.
     * @throws IllegalArgumentException if there is an invalid utf8 code in the string
     *
     * @since 0.31.2
     */
    @Frozen
    @OverflowWrapping
    public static func tryParse(data: String): Option<Int64> {
        let (status, val) = fastParseSignedCore(data, MAXVAL_I64, MAXABSVAL_I64, 19)
        if (status == 0) {
            return Some(val)
        }
        if (status == 1) {
            return None
        }
        let (ok, slowVal) = tryParseSignedSlow(data, MAXVAL_I64, MAXABSVAL_I64)
        if (ok) {
            return Some(slowVal)
        }
        return None
    }
}

extend Int64 <: RadixConvertible<Int64> {
    @OverflowWrapping
    public static func parse(value: String, radix!: Int64): Int64 {
        let (bytes, startOffset, isNegative) = getDataAndFlagWithRadix(value, true, "Int64", radix)
        let (formatBaseNum, multmin, maxAbsVal) = getBaseInfosWithRadix(TypeBase.I64, isNegative, radix)
        let num: UInt64 = parseCompInt(bytes, startOffset, formatBaseNum, multmin, maxAbsVal, isMark: false)
        if (isNegative == 0) {
            return Int64(-num)
        }
        return Int64(num)
    }

    @OverflowWrapping
    public static func tryParse(value: String, radix!: Int64): Option<Int64> {
        let (ok, bytes, startOffset, isNegative) = getTryDataAndFlagWithRadix(value, true, radix)
        if (!ok) {
            return None
        }
        let (formatBaseNum, multmin, maxAbsVal) = getBaseInfosWithRadix(TypeBase.I64, isNegative, radix)
        let (parsed, n) = tryParseCompInt(bytes, startOffset, formatBaseNum, multmin, maxAbsVal, isMark: false)
        if (!parsed) {
            return None
        }
        if (isNegative == 0) {
            return Some(Int64(-n))
        }
        return Some(Int64(n))
    }

    @Frozen
    @OverflowWrapping
    public func toString(radix!: Int64): String {
        if (radix == 10) {
            return this.toString()
        }
        if (radix < 2 || radix > 36) {
            throw IllegalArgumentException("The radix out of range.")
        }
        let isNegative = this < 0
        let unum: UInt64 = if (isNegative) { UInt64(-this) } else { UInt64(this) }
        return match (radix) {
            case 2 | 4 | 8 | 16 | 32 => toRadixString(unum, radix, isNegative)
            case _ => toRadixStringCom(unum, radix, isNegative)
        }
    }
}

/*
 * @Description The UInt64 is extended to provide the functions of parsing character strings to UInt64 type or Option<UInt64> type.
 *
 * @since 0.17.4.
 */
extend UInt64 <: Parsable<UInt64> {

    /**
     * @Description Convert a string of UInt64 literals to a UInt64 value. If the failure occurs, IllegalArgumentException will be throwed.
     *
     * @param data of String.
     * @return Parameters of UInt64.
     *
     * @since 0.31.2
     *
     * @throws IllegalArgumentException if the string is empty, or if the string is starting with "+" or "-",
     * or if failing to convert to UInt64, or if the value after conversion is out of the UInt64 range,
     * or if there is an invalid utf8 code in the string.
     */
    @Frozen
    @OverflowWrapping
    public static func parse(data: String): UInt64 {
        let (status, val) = fastParseUnsignedCore(data, MAXVAL_UI64, 20)
        if (status == 0) {
            return val
        }
        return parseUnsignedSlow(data, "UInt64", MAXVAL_UI64)
    }

    @When[local_mode_api == "on"]
    @Frozen
    @OverflowWrapping
    public static func parse(data: String @local?): UInt64 {
        let (bytes, startOffset, _) = getDataAndFlagLocal(data, false, "UInt64")
        var (formatBaseNum, multmin, maxAbsVal): (UInt64, UInt64, UInt64) = (FOTMAT_BASE_NUM_UI64_10,
            DECIMAL_OVERFLOW_LIMIT_UI64, MAXVAL_UI64)
        if (bytes.size - startOffset > 1 && unsafe { bytes.getUnchecked(startOffset) } == b'0') {
            (formatBaseNum, multmin, maxAbsVal) = getBaseInfosFromPrefix(unsafe { bytes.getUnchecked(startOffset + 1) }, MAXVAL_UI64)
        }
        return parseCompInt(bytes, startOffset, formatBaseNum, multmin, maxAbsVal)
    }

    /**
     * @Description Convert a string of UInt64 literals to an Option<UInt64> value. If the failure occurs, Option<UInt64>.None will be returned.
     *
     * @param data of String.
     * @return Parameters of Option<UInt64>.
     * @throws IllegalArgumentException if there is an invalid utf8 code in the string
     *
     * @since 0.31.2
     */
    @Frozen
    @OverflowWrapping
    public static func tryParse(data: String): Option<UInt64> {
        let (status, val) = fastParseUnsignedCore(data, MAXVAL_UI64, 20)
        if (status == 0) {
            return Some(val)
        }
        if (status == 1) {
            return None
        }
        let (ok, slowVal) = tryParseUnsignedSlow(data, MAXVAL_UI64)
        if (ok) {
            return Some(slowVal)
        }
        return None
    }
}

extend UInt64 <: RadixConvertible<UInt64> {
    public static func parse(value: String, radix!: Int64): UInt64 {
        let (bytes, startOffset, isNegative) = getDataAndFlagWithRadix(value, false, "UInt64", radix)
        let (formatBaseNum, multmin, maxAbsVal) = getBaseInfosWithRadix(TypeBase.UI64, isNegative, radix)
        return parseCompInt(bytes, startOffset, formatBaseNum, multmin, maxAbsVal, isMark: false)
    }

    public static func tryParse(value: String, radix!: Int64): Option<UInt64> {
        let (ok, bytes, startOffset, isNegative) = getTryDataAndFlagWithRadix(value, false, radix)
        if (!ok) {
            return None
        }
        let (formatBaseNum, multmin, maxAbsVal) = getBaseInfosWithRadix(TypeBase.UI64, isNegative, radix)
        let (parsed, n) = tryParseCompInt(bytes, startOffset, formatBaseNum, multmin, maxAbsVal, isMark: false)
        if (!parsed) {
            return None
        }
        return Some(n)
    }

    @Frozen
    public func toString(radix!: Int64): String {
        if (radix == 10) {
            return this.toString()
        }
        if (radix < 2 || radix > 36) {
            throw IllegalArgumentException("The radix out of range.")
        }
        return match (radix) {
            case 2 | 4 | 8 | 16 | 32 => toRadixString(this, radix, false)
            case _ => toRadixStringCom(this, radix, false)
        }
    }
}

func getDataAndFlag(data: String, isSigned: Bool, typeName: String): (Array<Byte>, Int64, Int64) {
    checkParseDataNotEmpty(data)
    getDataAndFlagCore(data, isSigned, typeName, false)
}

@When[local_mode_api == "on"]
exclave func getDataAndFlagLocal(data: String @local?, isSigned: Bool, typeName: String): (Array<Byte>, Int64, Int64) @local? {
    if (data.isEmpty()) {
        throw IllegalArgumentException("The string is empty.")
    }
    let dataBytes = unsafe { data.rawData() }
    let (startOffset, isNegative) = match (unsafe { dataBytes.getUnchecked(0) }) {
        case '+' => throw IllegalArgumentException("Starting with \"+\" is illegal in ${typeName}.") // r'+'
        case '-' =>
            if (isSigned) {
                (1, 0)
            } else {
                throw IllegalArgumentException("Starting with \"-\" is illegal in ${typeName}.")
            }
        case _ => (0, 1)
    }
    if (dataBytes.size - startOffset == 0) {
        throw IllegalArgumentException("The value part is empty.")
    }
    return (dataBytes, startOffset, isNegative)
}

func getTryDataAndFlag(data: String, isSigned: Bool): (Bool, Array<Byte>, Int64, Int64) {
    getTryDataAndFlagCore(data, isSigned, false)
}

func getDataAndFlagWithRadix(data: String, isSigned: Bool, typeName: String, radix: Int64): (Array<Byte>, Int64, Int64) {
    checkParseDataNotEmpty(data)
    checkParseRadix(radix)
    getDataAndFlagCore(data, isSigned, typeName, true)
}

func getTryDataAndFlagWithRadix(data: String, isSigned: Bool, radix: Int64): (Bool, Array<Byte>, Int64, Int64) {
    if (!isValidParseRadix(radix)) {
        return (false, unsafe { data.rawData() }, 0, 1)
    }
    getTryDataAndFlagCore(data, isSigned, true)
}

private func checkParseDataNotEmpty(data: String): Unit {
    if (data.isEmpty()) {
        throw IllegalArgumentException("The string is empty.")
    }
}

private func isValidParseRadix(radix: Int64): Bool {
    radix >= 2 && radix <= 36
}

private func checkParseRadix(radix: Int64): Unit {
    if (!isValidParseRadix(radix)) {
        throw IllegalArgumentException("The radix out of range.")
    }
}

private func getDataAndFlagCore(
    data: String,
    isSigned: Bool,
    typeName: String,
    prefixPlusAllowed: Bool
): (Array<Byte>, Int64, Int64) {
    let dataBytes = unsafe { data.rawData() }
    let (startOffset, isNegative) = match (unsafe { dataBytes.getUnchecked(0) }) {
        case '+' =>
            if (prefixPlusAllowed) {
                (1, 1)
            } else {
                throw IllegalArgumentException("Starting with \"+\" is illegal in ${typeName}.") // r'+'
            }
        case '-' =>
            if (isSigned) {
                (1, 0)
            } else {
                throw IllegalArgumentException("Starting with \"-\" is illegal in ${typeName}.")
            }
        case _ => (0, 1)
    }
    if (dataBytes.size - startOffset == 0) {
        throw IllegalArgumentException("The value part is empty.")
    }
    return (dataBytes, startOffset, isNegative)
}

private func getTryDataAndFlagCore(data: String, isSigned: Bool, prefixPlusAllowed: Bool): (Bool, Array<Byte>, Int64, Int64) {
    let dataBytes = unsafe { data.rawData() }
    let n = dataBytes.size
    if (n == 0) {
        return (false, dataBytes, 0, 1)
    }
    let (startOffset, isNegative) = match (unsafe { dataBytes.getUnchecked(0) }) {
        case '+' =>
            if (prefixPlusAllowed) {
                (1, 1)
            } else {
                return (false, dataBytes, 0, 0)
            }
        case '-' =>
            if (isSigned) {
                (1, 0)
            } else {
                return (false, dataBytes, 0, 0)
            }
        case _ => (0, 1)
    }
    if (n - startOffset == 0) {
        return (false, dataBytes, 0, 1)
    }
    return (true, dataBytes, startOffset, isNegative)
}

@OverflowWrapping
func toRadixString(u: UInt64, radix: Int64, isNegative: Bool): String {
    if (u == 0u64) {
        return "0"
    }
    let shift: Int64 = match (radix) {
        case 2 => 1
        case 4 => 2
        case 8 => 3
        case 16 => 4
        case _ => 5
    }
    let shiftU64 = UInt64(shift)
    let mask = UInt64(radix - 1)
    let bits = 64 - clz64(u)
    let digits = (bits + shift - 1) / shift
    let totalLen = if (isNegative) { digits + 1 } else { digits }
    let buf = Array<Byte>(totalLen, repeat: 0)
    var v = u
    var pos = totalLen - 1
    while (v > 0u64) {
        unsafe { buf.setUnchecked(pos, radixDigitByte(v & mask)) }
        v >>= shiftU64
        pos--
    }
    if (isNegative) {
        unsafe { buf.setUnchecked(0, b'-') }
    }
    return unsafe { String.withRawData(buf) }
}

@OverflowWrapping
func toRadixStringCom(u: UInt64, radix: Int64, isNegative: Bool): String {
    if (u == 0u64) {
        return "0"
    }
    let buf = Array<Byte>(44, repeat: 0)
    var pos: Int64 = 44
    var v: UInt64 = u
    let r: UInt64 = UInt64(radix)
    while (v >= r) {
        let q = v / r
        pos--
        unsafe { buf.setUnchecked(pos, radixDigitByte(v - q * r)) }
        v = q
    }
    pos--
    unsafe { buf.setUnchecked(pos, radixDigitByte(v)) }
    if (isNegative) {
        pos--
        unsafe { buf.setUnchecked(pos, b'-') }
    }
    return unsafe { String.withRawData(buf[pos..44]) }
}

@OverflowWrapping
private func isAsciiWsByte(b: Byte): Bool {
    b == 0x20u8 || (b >= 0x09u8 && b <= 0x0Du8)
}

@OverflowWrapping
private func clz64(x: UInt64): Int64 {
    var v = x
    var n: Int64 = 0
    if ((v & 0xFFFF_FFFF_0000_0000u64) == 0u64) {
        n += 32
        v <<= 32
    }
    if ((v & 0xFFFF_0000_0000_0000u64) == 0u64) {
        n += 16
        v <<= 16
    }
    if ((v & 0xFF00_0000_0000_0000u64) == 0u64) {
        n += 8
        v <<= 8
    }
    if ((v & 0xF000_0000_0000_0000u64) == 0u64) {
        n += 4
        v <<= 4
    }
    if ((v & 0xC000_0000_0000_0000u64) == 0u64) {
        n += 2
        v <<= 2
    }
    if ((v & 0x8000_0000_0000_0000u64) == 0u64) {
        n += 1
    }
    return n
}

@OverflowWrapping
private func umul128(a: UInt64, b: UInt64): (UInt64, UInt64) {
    let aLo = a & 0xFFFF_FFFFu64
    let aHi = a >> 32
    let bLo = b & 0xFFFF_FFFFu64
    let bHi = b >> 32

    let p00 = aLo * bLo
    let p01 = aLo * bHi
    let p10 = aHi * bLo
    let p11 = aHi * bHi

    let mid = (p00 >> 32) + (p01 & 0xFFFF_FFFFu64) + (p10 & 0xFFFF_FFFFu64)
    let lo = (p00 & 0xFFFF_FFFFu64) | (mid << 32)
    let hi = p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32)
    return (hi, lo)
}

private func parseFloatFromCffiBytes(bytes: Array<Byte>, start: Int64, len: Int64): (Int32, Float64) {
    var out: Float64 = 0.0
    var ok: Int32 = 0
    unsafe {
        let handle = acquireArrayRawData(bytes)
        ok = CJ_STRTOD_LEN(handle.pointer + start, UIntNative(len), inout out)
        releaseArrayRawData(handle)
    }
    if (ok != 0) {
        return (0, out)
    }
    return (2, 0.0)
}

@OverflowWrapping
private func eiselLemireFloat64(mantissa: UInt64, exp10: Int64, isNeg: Bool): (Bool, Float64) {
    if (exp10 < FLOAT_POW5_MIN_EXP) {
        let bits = if (isNeg) { 0x8000_0000_0000_0000u64 } else { 0u64 }
        return (true, Float64.fromBits(bits))
    }
    if (exp10 > FLOAT_POW5_MAX_EXP) {
        let bits = if (isNeg) { 0xFFF0_0000_0000_0000u64 } else { 0x7FF0_0000_0000_0000u64 }
        return (true, Float64.fromBits(bits))
    }
    let lz = clz64(mantissa)
    let w = mantissa << lz
    let idx = exp10 - FLOAT_POW5_MIN_EXP
    let hi = unsafe { FLOAT_POW5_HI.getUnchecked(idx) }
    var (upper, lower) = umul128(w, hi)
    if ((upper & 0x1FFu64) == 0x1FFu64) {
        let lo = unsafe { FLOAT_POW5_LO.getUnchecked(idx) }
        let (mid2, _) = umul128(w, lo)
        let merged = lower + mid2
        if (merged < lower) {
            upper += 1u64
        }
        lower = merged
        if (lower == 0xFFFF_FFFF_FFFF_FFFFu64 && (upper & 0x1FFu64) == 0x1FFu64) {
            return (false, 0.0)
        }
    }
    let upperbit = Int64(upper >> 63)
    let shift = 9 + upperbit
    let mant54 = upper >> shift
    var biasedExp = ((217706 * exp10) >> 16) + 1086 + upperbit - lz
    if (biasedExp < -54) {
        let bits = if (isNeg) { 0x8000_0000_0000_0000u64 } else { 0u64 }
        return (true, Float64.fromBits(bits))
    }
    if (biasedExp > 2047) {
        let bits = if (isNeg) { 0xFFF0_0000_0000_0000u64 } else { 0x7FF0_0000_0000_0000u64 }
        return (true, Float64.fromBits(bits))
    }
    if (biasedExp <= 0 || biasedExp == 2047) {
        return (false, 0.0)
    }
    if ((mant54 & 1u64) == 1u64) {
        let stickyMask = (1u64 << shift) - 1u64
        if ((upper & stickyMask) == 0u64) {
            return (false, 0.0)
        }
    }
    var mant53 = (mant54 + 1u64) >> 1
    if (mant53 >= (1u64 << 53)) {
        mant53 >>= 1
        biasedExp += 1
        if (biasedExp >= 2047) {
            let bits = if (isNeg) { 0xFFF0_0000_0000_0000u64 } else { 0x7FF0_0000_0000_0000u64 }
            return (true, Float64.fromBits(bits))
        }
    }
    let signBit = if (isNeg) { 0x8000_0000_0000_0000u64 } else { 0u64 }
    let bits = signBit | (UInt64(biasedExp) << 52) | (mant53 & 0x000F_FFFF_FFFF_FFFFu64)
    return (true, Float64.fromBits(bits))
}

@OverflowWrapping
func parseFloat64Core(data: String): (Int32, Float64) {
    let bytes = unsafe { data.rawData() }
    let rawLen = bytes.size
    if (rawLen == 0) {
        return (1, 0.0)
    }
    var start: Int64 = 0
    var end: Int64 = rawLen
    if (unsafe { bytes.getUnchecked(0) } <= 0x20u8) {
        while (start < end && isAsciiWsByte(unsafe { bytes.getUnchecked(start) })) {
            start++
        }
        if (start == end) {
            return (2, 0.0)
        }
    }
    if (unsafe { bytes.getUnchecked(end - 1) } <= 0x20u8) {
        while (end > start && isAsciiWsByte(unsafe { bytes.getUnchecked(end - 1) })) {
            end--
        }
    }

    var p = start
    var isNeg = false
    let b0 = unsafe { bytes.getUnchecked(p) }
    if (b0 == b'-') {
        isNeg = true
        p++
        if (p == end) {
            return (2, 0.0)
        }
    } else if (b0 == b'+') {
        p++
        if (p == end) {
            return (2, 0.0)
        }
    }

    let c0 = unsafe { bytes.getUnchecked(p) }
    if (!((c0 >= b'0' && c0 <= b'9') || c0 == b'.')) {
        return parseFloatFromCffiBytes(bytes, start, end - start)
    }
    if (c0 == b'0' && p + 1 < end) {
        let c1 = unsafe { bytes.getUnchecked(p + 1) }
        if (c1 == b'x' || c1 == b'X') {
            return parseFloatFromCffiBytes(bytes, start, end - start)
        }
    }

    var mantissa: UInt64 = 0u64
    var exp10: Int64 = 0
    // Keep up to 19 digits exactly. Longer inputs use the original spelling so
    // no discarded digit can change a halfway decision.
    let first = p
    while (p + 8 <= end && p - first <= 11) {
        let block = eightDigits(bytes, p)
        if (block == UInt64.Max) {
            break
        }
        mantissa = mantissa * 100000000u64 + block
        p += 8
    }
    while (p < end) {
        let digit = unsafe { bytes.getUnchecked(p) } - b'0'
        if (digit > 9u8) {
            break
        }
        mantissa = mantissa * 10u64 + UInt64(digit)
        p++
    }
    var digits = p - first
    if (p < end && unsafe { bytes.getUnchecked(p) } == b'.') {
        p++
        let fraction = p
        while (p + 8 <= end && p - first <= 12) {
            let block = eightDigits(bytes, p)
            if (block == UInt64.Max) {
                break
            }
            mantissa = mantissa * 100000000u64 + block
            p += 8
        }
        while (p < end) {
            let digit = unsafe { bytes.getUnchecked(p) } - b'0'
            if (digit > 9u8) {
                break
            }
            mantissa = mantissa * 10u64 + UInt64(digit)
            p++
        }
        exp10 = fraction - p
        digits -= exp10
    }
    if (digits == 0) {
        return (2, 0.0)
    }

    if (p < end) {
        let ec = unsafe { bytes.getUnchecked(p) }
        if (ec == b'e' || ec == b'E') {
            p++
            if (p == end) {
                return (2, 0.0)
            }
            var expNeg = false
            let es = unsafe { bytes.getUnchecked(p) }
            if (es == b'-') {
                expNeg = true
                p++
            } else if (es == b'+') {
                p++
            }
            if (p == end) {
                return (2, 0.0)
            }
            var expVal: Int64 = 0
            var hasExpDigit = false
            while (p < end) {
                let c = unsafe { bytes.getUnchecked(p) }
                if (c < b'0' || c > b'9') {
                    break
                }
                let d = c - b'0'
                hasExpDigit = true
                if (expVal < 1_000_000_000) {
                    expVal = expVal * 10 + Int64(d)
                }
                p++
            }
            if (!hasExpDigit) {
                return (2, 0.0)
            }
            if (expNeg) {
                exp10 -= expVal
            } else {
                exp10 += expVal
            }
        }
    }
    if (p != end) {
        return (2, 0.0)
    }

    // Wrapping accumulation above is intentional for longer input. Never
    // convert the wrapped mantissa, even if its low bits happen to be zero.
    if (digits > 19) {
        return parseFloatFromCffiBytes(bytes, start, end - start)
    }
    if (mantissa == 0u64) {
        let bits = if (isNeg) { 0x8000_0000_0000_0000u64 } else { 0u64 }
        return (0, Float64.fromBits(bits))
    }

    if (mantissa <= 9007199254740991u64 && exp10 >= -22 && exp10 <= 22) {
        var v = Float64(mantissa)
        if (exp10 > 0) {
            v *= unsafe { FLOAT_POW10_EXACT.getUnchecked(exp10) }
        } else if (exp10 < 0) {
            v /= unsafe { FLOAT_POW10_EXACT.getUnchecked(-exp10) }
        }
        if (isNeg) {
            v = -v
        }
        return (0, v)
    }

    let (ok, val) = eiselLemireFloat64(mantissa, exp10, isNeg)
    if (ok) {
        return (0, val)
    }
    return parseFloatFromCffiBytes(bytes, start, end - start)
}

func throwFloatParseError(status: Int32): Nothing {
    if (status == 1) {
        throw IllegalArgumentException("The string is empty.")
    }
    throw IllegalArgumentException("The string does not comply with the floating point number syntax.")
}

@OverflowWrapping
func parseFloat64(data: String): Float64 {
    let bytes = unsafe { data.rawData() }
    let n = bytes.size
    if (n > 0 && n <= 15) {
        let b0 = unsafe { bytes.getUnchecked(0) }
        if (b0 >= b'0' && b0 <= b'9') {
            var m: UInt64 = UInt64(b0 - b'0')
            var i: Int64 = 1
            var dotPos: Int64 = -1
            var ok = true
            while (i < n) {
                let c = unsafe { bytes.getUnchecked(i) }
                if (c >= b'0' && c <= b'9') {
                    m = m * 10u64 + UInt64(c - b'0')
                } else if (c == b'.' && dotPos < 0) {
                    dotPos = i
                } else {
                    ok = false
                    break
                }
                i++
            }
            if (ok) {
                if (dotPos < 0 || dotPos == n - 1) {
                    return Float64(m)
                }
                return Float64(m) / unsafe { FLOAT_POW10_EXACT.getUnchecked(n - 1 - dotPos) }
            }
        }
    }
    let (status, value) = parseFloat64Core(data)
    if (status == 0) {
        return value
    }
    throwFloatParseError(status)
}

@OverflowWrapping
func tryParseFloat64(data: String): Option<Float64> {
    let bytes = unsafe { data.rawData() }
    let n = bytes.size
    if (n > 0 && n <= 15) {
        let b0 = unsafe { bytes.getUnchecked(0) }
        if (b0 >= b'0' && b0 <= b'9') {
            var m: UInt64 = UInt64(b0 - b'0')
            var i: Int64 = 1
            var dotPos: Int64 = -1
            var ok = true
            while (i < n) {
                let c = unsafe { bytes.getUnchecked(i) }
                if (c >= b'0' && c <= b'9') {
                    m = m * 10u64 + UInt64(c - b'0')
                } else if (c == b'.' && dotPos < 0) {
                    dotPos = i
                } else {
                    ok = false
                    break
                }
                i++
            }
            if (ok) {
                if (dotPos < 0 || dotPos == n - 1) {
                    return Some(Float64(m))
                }
                return Some(Float64(m) / unsafe { FLOAT_POW10_EXACT.getUnchecked(n - 1 - dotPos) })
            }
        }
    }
    let (status, value) = parseFloat64Core(data)
    if (status == 0) {
        return Some(value)
    }
    return None
}

// Rounding through binary64 is exact for binary32 unless the first rounding
// lands on a binary32 midpoint. Near underflow the midpoint spacing changes.
// Reparse those cases (and values near overflow) directly in the target type.
@OverflowWrapping
private func roundedFloat32(data: String, value: Float64): ?Float32 {
    let bits = value.toBits() & 0x7fff_ffff_ffff_ffffu64
    // [2^-126, Float32.Max] in binary64. The 29 discarded fraction bits
    // are exactly 100...0 at a midpoint between adjacent normal values.
    if (bits >= 0x3810_0000_0000_0000u64 && bits <= 0x47ef_ffff_e000_0000u64 &&
        (bits & 0x1fff_ffffu64) != 0x1000_0000u64) {
        return Float32(value)
    }
    if (bits == 0u64 || bits >= 0x7ff0_0000_0000_0000u64) {
        return Float32(value)
    }
    let bytes = unsafe { data.rawData() }
    var end = bytes.size
    while (end > 0 && isAsciiWsByte(unsafe { bytes.getUnchecked(end - 1) })) {
        end--
    }
    var result = 0.0f32
    unsafe {
        let handle = acquireArrayRawData(bytes)
        let ok = CJ_STRTOF_LEN(handle.pointer, UIntNative(end), inout result)
        releaseArrayRawData(handle)
        if (ok != 0) {
            return result
        }
    }
    return None
}

func parseFloat32(data: String): Float32 {
    let (status, value) = parseFloat64Core(data)
    if (status == 0) {
        return roundedFloat32(data, value) ?? throwFloatParseError(2)
    }
    throwFloatParseError(status)
}

func tryParseFloat32(data: String): Option<Float32> {
    let (status, value) = parseFloat64Core(data)
    if (status == 0) {
        return roundedFloat32(data, value)
    }
    return None
}

func parseFloat16(data: String): Float16 {
    let (status, value) = parseFloat64Core(data)
    if (status == 0) {
        return Float16.fromFloat64(value)
    }
    throwFloatParseError(status)
}

func tryParseFloat16(data: String): Option<Float16> {
    let (status, value) = parseFloat64Core(data)
    if (status == 0) {
        return Some(Float16.fromFloat64(value))
    }
    return None
}

interface FloatParsable<T> {
    static func fromFloat64(n: Float64): T
}

extend Float16 <: FloatParsable<Float16> {
    public static func fromFloat64(n: Float64): Float16 {
        if (n >= Float64(MINVAL_F16) && n <= Float64(MAXVAL_F16)) {
            Float16(n)
        } else if (n > 0.0) {
            Float16_INF
        } else {
            -Float16_INF
        }
    }
}

extend Float32 <: FloatParsable<Float32> {
    public static func fromFloat64(n: Float64): Float32 {
        if (n >= Float64(Float32.Min) && n <= Float64(Float32.Max)) {
            Float32(n)
        } else if (n > 0.0) {
            Float32_INF
        } else {
            -Float32_INF
        }
    }
}

extend Float64 <: FloatParsable<Float64> {
    public static func fromFloat64(n: Float64): Float64 {
        n
    }
}

/*
 * @Description The Float16 is extended to provide the functions of parsing a character string into Float16 type or Option<Float16> type.
 *
 * @since 0.17.4
 */
extend Float16 <: Parsable<Float16> {

    /**
     * @Description Convert a string of Float16 literals to a Float16 value. If the failure occurs, IllegalArgumentException will be throwed.
     *
     * @param data of String.
     * @return Parameters of Float16.
     *
     * @since 0.31.2
     *
     * @throws IllegalArgumentException if the string does not comply with the floating point number syntax.
     */
    @Frozen
    public static func parse(data: String): Float16 {
        parseFloat16(data)
    }

    /**
     * @Description Convert a string of Float16 literals to an Option<Float16> value. If the failure occurs, Option<Float16>.None will be returned.
     *
     * @param data of String.
     * @return Parameters of Option<Float16>.
     *
     * @since 0.31.2
     */
    @Frozen
    public static func tryParse(data: String): Option<Float16> {
        tryParseFloat16(data)
    }
}

/*
 * @Description The Float32 is extended to provide the functions of parsing a character string to Float32 type or Option<Float32> type.
 *
 * @since 0.17.4
 */
extend Float32 <: Parsable<Float32> {

    /**
     * @Description Convert a string of Float32 literals to a Float32 value. If the failure occurs, IllegalArgumentException will be throwed.
     *
     * @param data of String.
     * @return Parameters of Float32.
     *
     * @since 0.31.2
     *
     * @throws IllegalArgumentException if the string does not comply with the floating point number syntax.
     */
    @Frozen
    public static func parse(data: String): Float32 {
        parseFloat32(data)
    }

    /**
     * @Description Convert a string of Float32 literals to an Option<Float32> value. If the failure occurs, Option<Float32>.None will be returned.
     *
     * @param data of String.
     * @return Parameters of Option<Float32>.
     *
     * @since 0.31.2
     */
    @Frozen
    public static func tryParse(data: String): Option<Float32> {
        tryParseFloat32(data)
    }
}

/*
 * @Description The Float64 is extended to provide the functions of parsing a character string to Float64 type or Option<Float64> type.
 *
 * @since 0.17.4
 */
extend Float64 <: Parsable<Float64> {

    /**
     * @Description Convert a string of Float64 literals to a Float64 value. If the failure occurs, IllegalArgumentException will be throwed.
     *
     * @param data of String.
     * @return Parameters of Float64.
     *
     * @since 0.31.2
     *
     * @throws IllegalArgumentException if the string does not comply with the floating point number syntax.
     */
    @Frozen
    public static func parse(data: String): Float64 {
        parseFloat64(data)
    }

    @When[local_mode_api == "on"]
    @Frozen
    public static func parse(data: String @local?): Float64 {
        parseFloat64(String(data))
    }

    /**
     * @Description Convert a string of Float64 literals to an Option<Float64> value. If the failure occurs, Option<Float64>.None will be returned.
     *
     * @param data of String.
     * @return Parameters of Option<Float64>.
     * @throws IllegalArgumentException if there is an invalid utf8 code in the string
     *
     * @since 0.31.2
     */
    @Frozen
    public static func tryParse(data: String): Option<Float64> {
        tryParseFloat64(data)
    }
}

/*
 * @Description The Rune is extended to provide the functions of parsing a character string into Rune type or Option<Rune> type.
 *
 * @since 0.17.4
 */
extend Rune <: Parsable<Rune> {

    /**
     * @Description Convert a string of Rune literals to a Rune value. If the failure occurs, Exception will be throwed.
     *
     * @param data of String.
     * @return Parameters of Rune.
     *
     * @since 0.31.2
     *
     * @throws IllegalArgumentException if the string is empty, or if failing to convert to Rune,
     * or if there is an invalid utf8 code in the string.
     */
    public static func parse(data: String): Rune {
        if (data.isEmpty()) {
            throw IllegalArgumentException("The string is empty.")
        }
        (strToChar(data.toRuneArray())) ?? throw IllegalArgumentException("Fail to convert to Rune.")
    }

    /**
     * @Description Convert a string of Rune literals to an Option<Rune> value. If the failure occurs, Option<Rune>.None will be returned.
     *
     * @param data of String.
     * @return Parameters of Option<Rune>.
     * @throws IllegalArgumentException if there is an invalid utf8 code in the string
     *
     * @since 0.31.2
     */
    public static func tryParse(data: String): Option<Rune> {
        strToChar(data.toRuneArray())
    }
}

/*
 * @Description The Bool is extended to provide the functions of parsing a character string into Bool type or Option<Bool> type.
 *
 * @since 0.17.4
 */
extend Bool <: Parsable<Bool> {

    /**
     * @Description Convert a string of Boolean literals to a Boolean value. If the failure occurs, IllegalArgumentException will be throwed.
     *
     * @param data of String.
     * @return Parameters of Bool.
     *
     * @since 0.31.2
     *
     * @throws IllegalArgumentException if the string is empty, or if failing to convert to Bool,
     */
    public static func parse(data: String): Bool {
        match (tryParse(data)) {
            case Some(v) => return v
            case None => throw IllegalArgumentException("Fail to convert to Bool.")
        }
    }

    /**
     * @Description Convert a string of Boolean literals to an Option<Bool> value. If the failure occurs, Option<Rune>.None will be returned.
     *
     * @param data of String.
     * @return Parameters of Option<Bool>.
     *
     * @since 0.31.2
     */
    public static func tryParse(data: String): Option<Bool> {
        var strData = unsafe { data.rawData() }
        if (strData.size == 4 && strData[3] == b'e' && strData[2] == b'u' && strData[1] == b'r' && strData[0] == b't') {
            return Some(true)
        }
        if (strData.size == 5 && strData[4] == b'e' && strData[3] == b's' && strData[2] == b'l' && strData[1] == b'a' &&
            strData[0] == b'f') {
            return Some(false)
        }
        return None
    }
}
