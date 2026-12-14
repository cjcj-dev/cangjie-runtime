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
func parseCompInt(rawData: Array<Byte> @local?, formatBaseNum: UInt64, multmin: UInt64, maxAbsVal: UInt64, isMark!: Bool = true): UInt64 {
    var num: UInt64 = 0
    var lineLength = 0
    var rawDataSlice = rawData
    if (isMark && formatBaseNum != 10) {
        rawDataSlice = rawData[2..]
    }
    var digitCount: Int64 = 0
    var lastWasUnderscore: Bool = false
    for (i in 0..rawDataSlice.size) {
        var digit: UInt64 = 0
        if (rawDataSlice[i] == b'_') {
            if (digitCount == 0 || lastWasUnderscore) {
                throw IllegalArgumentException("The part of value convert failed.")
            }
            lastWasUnderscore = true
            lineLength++
            continue
        }
        lastWasUnderscore = false
        digit = DIGITS_UI64[Int64(rawDataSlice[i])]
        if (digit >= formatBaseNum || lineLength >= rawDataSlice.size) {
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
    }
    if (digitCount == 0 || lastWasUnderscore) {
        throw IllegalArgumentException("The part of value convert failed.")
    }
    return num
}

func parseCompInt(rawData: Array<Byte>, formatBaseNum: UInt64, multmin: UInt64, maxAbsVal: UInt64, isMark!: Bool = true): UInt64 {
    var num: UInt64 = 0
    var lineLength = 0
    var rawDataSlice = rawData
    if (isMark && formatBaseNum != 10) {
        rawDataSlice = rawData[2..]
    }
    var digitCount: Int64 = 0
    var lastWasUnderscore: Bool = false
    for (i in 0..rawDataSlice.size) {
        var digit: UInt64 = 0
        if (rawDataSlice[i] == b'_') {
            if (digitCount == 0 || lastWasUnderscore) {
                throw IllegalArgumentException("The part of value convert failed.")
            }
            lastWasUnderscore = true
            lineLength++
            continue
        }
        lastWasUnderscore = false
        digit = DIGITS_UI64[Int64(rawDataSlice[i])]
        if (digit >= formatBaseNum || lineLength >= rawDataSlice.size) {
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
    }
    if (digitCount == 0 || lastWasUnderscore) {
        throw IllegalArgumentException("The part of value convert failed.")
    }
    return num
}

func tryParseCompInt(rawData: Array<Byte>, formatBaseNum: UInt64, multmin: UInt64, maxAbsVal: UInt64,
    isMark!: Bool = true): ConvertResult<UInt64> {
    var num: UInt64 = 0
    var lineLength = 0
    var rawDatas = rawData
    if (isMark && formatBaseNum != 10) {
        rawDatas = rawData[2..]
    }
    var digitCount: Int64 = 0
    var lastWasUnderscore: Bool = false
    for (i in 0..rawDatas.size) {
        var digit: UInt64 = 0
        if (rawDatas[i] == b'_') {
            if (digitCount == 0 || lastWasUnderscore) {
                return Failure("The part of value convert failed.")
            }
            lastWasUnderscore = true
            lineLength++
            continue
        }
        lastWasUnderscore = false
        digit = DIGITS_UI64[Int64(rawDatas[i])]
        if (digit >= formatBaseNum || lineLength >= rawDatas.size) {
            return Failure("The part of value convert failed.")
        }
        if (num > multmin) {
            return Failure("The part of value convert failed.")
        }
        num *= formatBaseNum
        if (maxAbsVal - num < digit) {
            return Failure("The part of value convert failed.")
        }
        num += digit
        digitCount++
    }
    if (digitCount == 0 || lastWasUnderscore) {
        return Failure("The part of value convert failed.")
    }
    return Success(num)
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
    @OverflowWrapping
    public static func parse(data: String): Int8 {
        let (rawData, isNegative) = getDataAndFlag(data, true, "Int8")
        var (formatBaseNum, multmin, maxAbsVal): (UInt64, UInt64, UInt64) = if (isNegative == 0) {
            (FOTMAT_BASE_NUM_UI64_10, DECIMAL_OVERFLOW_LIMIT_MAXABSVAL_I8, MAXABSVAL_I8)
        } else {
            (FOTMAT_BASE_NUM_UI64_10, DECIMAL_OVERFLOW_LIMIT_I8, MAXVAL_I8)
        }
        if (rawData.size > 1 && rawData[0] == b'0') {
            (formatBaseNum, multmin, maxAbsVal) = getBaseInfos(TypeBase.I8, isNegative, rawData)
        }
        var num: UInt64 = parseCompInt(rawData, formatBaseNum, multmin, maxAbsVal)
        if (isNegative == 0) {
            return Int8(-num)
        }
        return Int8(num)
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
    @OverflowWrapping
    public static func tryParse(data: String): Option<Int8> {
        let (rawData, isNegative) = getTryDataAndFlag(data, true, "Int8")
        if (rawData.size == 0) {
            return None
        }
        var (formatBaseNum, multmin, maxAbsVal): (UInt64, UInt64, UInt64) = baseInfosInt8[isNegative][10]
        if (rawData.size > 1 && rawData[0] == b'0') {
            match (tryGetBaseInfos(TypeBase.I8, isNegative, rawData)) {
                case Some(info) => (formatBaseNum, multmin, maxAbsVal) = info
                case None => return None
            }
        }
        match (tryParseCompInt(rawData, formatBaseNum, multmin, maxAbsVal)) {
            case Success(n) =>
                if (isNegative == 0) {
                    return Int8(-n)
                } else {
                    return Int8(n)
                }
            case Failure(_) => None
        }
    }
}

extend Int8 <: RadixConvertible<Int8> {
    @OverflowWrapping
    public static func parse(value: String, radix!: Int64): Int8 {
        let (rawData, isNegative) = getDataAndFlagWithRadix(value, true, "Int8", radix)
        var (formatBaseNum, multmin, maxAbsVal): (UInt64, UInt64, UInt64) = getBaseInfosWithRadix(TypeBase.I8,
            isNegative, radix)
        var num: UInt64 = parseCompInt(rawData, formatBaseNum, multmin, maxAbsVal, isMark: false)
        if (isNegative == 0) {
            return Int8(-num)
        }
        return Int8(num)
    }

    @OverflowWrapping
    public static func tryParse(value: String, radix!: Int64): Option<Int8> {
        let (rawData, isNegative) = getTryDataAndFlagWithRadix(value, true, "Int8", radix)
        if (rawData.size == 0) {
            return None
        }
        var (formatBaseNum, multmin, maxAbsVal): (UInt64, UInt64, UInt64) = getBaseInfosWithRadix(TypeBase.I8,
            isNegative, radix)
        match (tryParseCompInt(rawData, formatBaseNum, multmin, maxAbsVal, isMark: false)) {
            case Success(n) =>
                if (isNegative == 0) {
                    return Int8(-n)
                } else {
                    return Int8(n)
                }
            case Failure(_) => None
        }
    }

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
    @OverflowWrapping
    public static func parse(data: String): UInt8 {
        let (rawData, isNegative) = getDataAndFlag(data, false, "UInt8")
        /* Processes binary underscores separately. */
        var (formatBaseNum, multmin): (UInt64, UInt64) = (FOTMAT_BASE_NUM_UI64_10, DECIMAL_OVERFLOW_LIMIT_UI8)
        if (rawData.size > 1 && rawData[0] == b'0') {
            (formatBaseNum, multmin, _) = getBaseInfos(TypeBase.UI8, isNegative, rawData)
        }
        return UInt8(parseCompInt(rawData, formatBaseNum, multmin, MAXVAL_UI8))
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
    @OverflowWrapping
    public static func tryParse(data: String): Option<UInt8> {
        let (rawData, isNegative) = getTryDataAndFlag(data, false, "UInt8")
        if (rawData.size == 0) {
            return None
        }
        var (formatBaseNum, multmin, maxAbsVal): (UInt64, UInt64, UInt64) = baseInfosUInt8[isNegative][10]
        if (rawData.size > 1 && rawData[0] == b'0') {
            match (tryGetBaseInfos(TypeBase.UI8, isNegative, rawData)) {
                case Some(info) => (formatBaseNum, multmin, maxAbsVal) = info
                case None => return None
            }
        }
        match (tryParseCompInt(rawData, formatBaseNum, multmin, maxAbsVal)) {
            case Success(n) => UInt8(n)
            case Failure(_) => None
        }
    }
}

extend UInt8 <: RadixConvertible<UInt8> {
    @OverflowWrapping
    public static func parse(value: String, radix!: Int64): UInt8 {
        let (rawData, isNegative) = getDataAndFlagWithRadix(value, false, "UInt8", radix)
        var (formatBaseNum, multmin, maxAbsVal): (UInt64, UInt64, UInt64) = getBaseInfosWithRadix(TypeBase.UI8,
            isNegative, radix)
        return UInt8(parseCompInt(rawData, formatBaseNum, multmin, maxAbsVal, isMark: false))
    }

    @OverflowWrapping
    public static func tryParse(value: String, radix!: Int64): Option<UInt8> {
        let (u8RawData, u8SignFlag) = getTryDataAndFlagWithRadix(value, false, "UInt8", radix)
        if (u8RawData.size == 0) {
            return None
        }
        var (u8FormatBaseNum, u8Multmin, u8MaxAbsVal): (UInt64, UInt64, UInt64) = getBaseInfosWithRadix(TypeBase.UI8,
            u8SignFlag, radix)
        match (tryParseCompInt(u8RawData, u8FormatBaseNum, u8Multmin, u8MaxAbsVal, isMark: false)) {
            case Success(u8Parsed) => UInt8(u8Parsed)
            case Failure(_) => None
        }
    }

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
    @OverflowWrapping
    public static func parse(data: String): Int16 {
        let (rawData, isNegative) = getDataAndFlag(data, true, "Int16")
        var (formatBaseNum, multmin, maxAbsVal): (UInt64, UInt64, UInt64) = if (isNegative == 0) {
            (FOTMAT_BASE_NUM_UI64_10, DECIMAL_OVERFLOW_LIMIT_MAXABSVAL_I16, MAXABSVAL_I16)
        } else {
            (FOTMAT_BASE_NUM_UI64_10, DECIMAL_OVERFLOW_LIMIT_I16, MAXVAL_I16)
        }
        if (rawData.size > 1 && rawData[0] == b'0') {
            (formatBaseNum, multmin, maxAbsVal) = getBaseInfos(TypeBase.I16, isNegative, rawData)
        }
        var num: UInt64 = parseCompInt(rawData, formatBaseNum, multmin, maxAbsVal)
        if (isNegative == 0) {
            return Int16(-num)
        }
        return Int16(num)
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
    @OverflowWrapping
    public static func tryParse(data: String): Option<Int16> {
        let (rawData, isNegative) = getTryDataAndFlag(data, true, "Int16")
        if (rawData.size == 0) {
            return None
        }
        var (formatBaseNum, multmin, maxAbsVal): (UInt64, UInt64, UInt64) = baseInfosInt16[isNegative][10]
        if (rawData.size > 1 && rawData[0] == b'0') {
            match (tryGetBaseInfos(TypeBase.I16, isNegative, rawData)) {
                case Some(info) => (formatBaseNum, multmin, maxAbsVal) = info
                case None => return None
            }
        }
        match (tryParseCompInt(rawData, formatBaseNum, multmin, maxAbsVal)) {
            case Success(n) =>
                if (isNegative == 0) {
                    return Int16(-n)
                } else {
                    return Int16(n)
                }
            case Failure(_) => None
        }
    }
}

extend Int16 <: RadixConvertible<Int16> {
    @OverflowWrapping
    public static func parse(value: String, radix!: Int64): Int16 {
        let (rawData, isNegative) = getDataAndFlagWithRadix(value, true, "Int16", radix)
        var (formatBaseNum, multmin, maxAbsVal): (UInt64, UInt64, UInt64) = getBaseInfosWithRadix(TypeBase.I16,
            isNegative, radix)
        var num: UInt64 = parseCompInt(rawData, formatBaseNum, multmin, maxAbsVal, isMark: false)
        if (isNegative == 0) {
            return Int16(-num)
        }
        return Int16(num)
    }

    @OverflowWrapping
    public static func tryParse(value: String, radix!: Int64): Option<Int16> {
        let (rawData, isNegative) = getTryDataAndFlagWithRadix(value, true, "Int16", radix)
        if (rawData.size == 0) {
            return None
        }
        var (formatBaseNum, multmin, maxAbsVal): (UInt64, UInt64, UInt64) = getBaseInfosWithRadix(TypeBase.I16,
            isNegative, radix)
        match (tryParseCompInt(rawData, formatBaseNum, multmin, maxAbsVal, isMark: false)) {
            case Success(n) =>
                if (isNegative == 0) {
                    return Int16(-n)
                } else {
                    return Int16(n)
                }
            case Failure(_) => None
        }
    }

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
    @OverflowWrapping
    public static func parse(data: String): UInt16 {
        let (rawData, isNegative) = getDataAndFlag(data, false, "UInt16")
        var (formatBaseNum, multmin, maxAbsVal): (UInt64, UInt64, UInt64) = (FOTMAT_BASE_NUM_UI64_10,
            DECIMAL_OVERFLOW_LIMIT_UI16, MAXVAL_UI16)
        if (rawData.size > 1 && rawData[0] == b'0') {
            (formatBaseNum, multmin, maxAbsVal) = getBaseInfos(TypeBase.UI16, isNegative, rawData)
        }
        return UInt16(parseCompInt(rawData, formatBaseNum, multmin, maxAbsVal))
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
    @OverflowWrapping
    public static func tryParse(data: String): Option<UInt16> {
        let (rawData, isNegative) = getTryDataAndFlag(data, false, "UInt16")
        if (rawData.size == 0) {
            return None
        }
        var (formatBaseNum, multmin, maxAbsVal): (UInt64, UInt64, UInt64) = baseInfosUInt16[isNegative][10]
        if (rawData.size > 1 && rawData[0] == b'0') {
            match (tryGetBaseInfos(TypeBase.UI16, isNegative, rawData)) {
                case Some(info) => (formatBaseNum, multmin, maxAbsVal) = info
                case None => return None
            }
        }
        match (tryParseCompInt(rawData, formatBaseNum, multmin, maxAbsVal)) {
            case Success(n) => UInt16(n)
            case Failure(_) => None
        }
    }
}

extend UInt16 <: RadixConvertible<UInt16> {
    @OverflowWrapping
    public static func parse(value: String, radix!: Int64): UInt16 {
        let (rawData, isNegative) = getDataAndFlagWithRadix(value, false, "UInt16", radix)
        var (formatBaseNum, multmin, maxAbsVal): (UInt64, UInt64, UInt64) = getBaseInfosWithRadix(TypeBase.UI16,
            isNegative, radix)
        return UInt16(parseCompInt(rawData, formatBaseNum, multmin, maxAbsVal, isMark: false))
    }

    @OverflowWrapping
    public static func tryParse(value: String, radix!: Int64): Option<UInt16> {
        let (rawData, isNegative) = getTryDataAndFlagWithRadix(value, false, "UInt16", radix)
        if (rawData.size == 0) {
            return None
        }
        var (formatBaseNum, multmin, maxAbsVal): (UInt64, UInt64, UInt64) = getBaseInfosWithRadix(TypeBase.UI16,
            isNegative, radix)
        match (tryParseCompInt(rawData, formatBaseNum, multmin, maxAbsVal, isMark: false)) {
            case Success(n) => UInt16(n)
            case Failure(_) => None
        }
    }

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
    @OverflowWrapping
    public static func parse(data: String): Int32 {
        let (rawData, isNegative) = getDataAndFlag(data, true, "Int32")
        var (formatBaseNum, multmin, maxAbsVal): (UInt64, UInt64, UInt64) = if (isNegative == 0) {
            (FOTMAT_BASE_NUM_UI64_10, DECIMAL_OVERFLOW_LIMIT_MAXABSVAL_I32, MAXABSVAL_I32)
        } else {
            (FOTMAT_BASE_NUM_UI64_10, DECIMAL_OVERFLOW_LIMIT_I32, MAXVAL_I32)
        }
        if (rawData.size > 1 && rawData[0] == b'0') {
            (formatBaseNum, multmin, maxAbsVal) = getBaseInfos(TypeBase.I32, isNegative, rawData)
        }
        var num: UInt64 = parseCompInt(rawData, formatBaseNum, multmin, maxAbsVal)
        if (isNegative == 0) {
            return Int32(-num)
        }
        return Int32(num)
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
    @OverflowWrapping
    public static func tryParse(data: String): Option<Int32> {
        let (rawData, isNegative) = getTryDataAndFlag(data, true, "Int32")
        if (rawData.size == 0) {
            return None
        }
        var (formatBaseNum, multmin, maxAbsVal): (UInt64, UInt64, UInt64) = baseInfosInt32[isNegative][10]
        if (rawData.size > 1 && rawData[0] == b'0') {
            match (tryGetBaseInfos(TypeBase.I32, isNegative, rawData)) {
                case Some(info) => (formatBaseNum, multmin, maxAbsVal) = info
                case None => return None
            }
        }
        match (tryParseCompInt(rawData, formatBaseNum, multmin, maxAbsVal)) {
            case Success(n) =>
                if (isNegative == 0) {
                    return Int32(-n)
                } else {
                    return Int32(n)
                }
            case Failure(_) => None
        }
    }
}

extend Int32 <: RadixConvertible<Int32> {
    @OverflowWrapping
    public static func parse(value: String, radix!: Int64): Int32 {
        let (rawData, isNegative) = getDataAndFlagWithRadix(value, true, "Int32", radix)
        var (formatBaseNum, multmin, maxAbsVal): (UInt64, UInt64, UInt64) = getBaseInfosWithRadix(TypeBase.I32,
            isNegative, radix)
        var num: UInt64 = parseCompInt(rawData, formatBaseNum, multmin, maxAbsVal, isMark: false)
        if (isNegative == 0) {
            return Int32(-num)
        }
        return Int32(num)
    }

    @OverflowWrapping
    public static func tryParse(value: String, radix!: Int64): Option<Int32> {
        let (rawData, isNegative) = getTryDataAndFlagWithRadix(value, true, "Int32", radix)
        if (rawData.size == 0) {
            return None
        }
        var (formatBaseNum, multmin, maxAbsVal): (UInt64, UInt64, UInt64) = getBaseInfosWithRadix(TypeBase.I32,
            isNegative, radix)
        match (tryParseCompInt(rawData, formatBaseNum, multmin, maxAbsVal, isMark: false)) {
            case Success(n) =>
                if (isNegative == 0) {
                    return Int32(-n)
                } else {
                    return Int32(n)
                }
            case Failure(_) => None
        }
    }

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
    @OverflowWrapping
    public static func parse(data: String): UInt32 {
        let (rawData, isNegative) = getDataAndFlag(data, false, "UInt32")
        var (formatBaseNum, multmin, maxAbsVal): (UInt64, UInt64, UInt64) = (FOTMAT_BASE_NUM_UI64_10,
            DECIMAL_OVERFLOW_LIMIT_UI32, MAXVAL_UI32)
        if (rawData.size > 1 && rawData[0] == b'0') {
            (formatBaseNum, multmin, maxAbsVal) = getBaseInfos(TypeBase.UI32, isNegative, rawData)
        }
        return UInt32(parseCompInt(rawData, formatBaseNum, multmin, maxAbsVal))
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
    @OverflowWrapping
    public static func tryParse(data: String): Option<UInt32> {
        let (rawData, isNegative) = getTryDataAndFlag(data, false, "UInt32")
        if (rawData.size == 0) {
            return None
        }
        var (formatBaseNum, multmin, maxAbsVal): (UInt64, UInt64, UInt64) = baseInfosUInt32[isNegative][10]
        if (rawData.size > 1 && rawData[0] == b'0') {
            match (tryGetBaseInfos(TypeBase.UI32, isNegative, rawData)) {
                case Some(info) => (formatBaseNum, multmin, maxAbsVal) = info
                case None => return None
            }
        }
        match (tryParseCompInt(rawData, formatBaseNum, multmin, maxAbsVal)) {
            case Success(n) => UInt32(n)
            case Failure(_) => None
        }
    }
}

extend UInt32 <: RadixConvertible<UInt32> {
    @OverflowWrapping
    public static func parse(value: String, radix!: Int64): UInt32 {
        let (rawData, isNegative) = getDataAndFlagWithRadix(value, false, "UInt32", radix)
        var (formatBaseNum, multmin, maxAbsVal): (UInt64, UInt64, UInt64) = getBaseInfosWithRadix(TypeBase.UI32,
            isNegative, radix)
        return UInt32(parseCompInt(rawData, formatBaseNum, multmin, maxAbsVal, isMark: false))
    }

    @OverflowWrapping
    public static func tryParse(value: String, radix!: Int64): Option<UInt32> {
        let (u32RawData, u32SignFlag) = getTryDataAndFlagWithRadix(value, false, "UInt32", radix)
        if (u32RawData.size == 0) {
            return None
        }
        var (u32FormatBaseNum, u32Multmin, u32MaxAbsVal): (UInt64, UInt64, UInt64) = getBaseInfosWithRadix(
            TypeBase.UI32, u32SignFlag, radix)
        match (tryParseCompInt(u32RawData, u32FormatBaseNum, u32Multmin, u32MaxAbsVal, isMark: false)) {
            case Success(u32Parsed) => UInt32(u32Parsed)
            case Failure(_) => None
        }
    }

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
    @OverflowWrapping
    public static func parse(data: String): Int64 {
        let (rawData, isNegative) = getDataAndFlag(data, true, "Int64")
        var (formatBaseNum, multmin, maxAbsVal): (UInt64, UInt64, UInt64) = if (isNegative == 0) {
            (FOTMAT_BASE_NUM_UI64_10, DECIMAL_OVERFLOW_LIMIT_MAXABSVAL_I64, MAXABSVAL_I64)
        } else {
            (FOTMAT_BASE_NUM_UI64_10, DECIMAL_OVERFLOW_LIMIT_I64, MAXVAL_I64)
        }
        if (rawData.size > 1 && rawData[0] == b'0') {
            (formatBaseNum, multmin, maxAbsVal) = getBaseInfos(TypeBase.I64, isNegative, rawData)
        }
        var num: UInt64 = parseCompInt(rawData, formatBaseNum, multmin, maxAbsVal)
        if (isNegative == 0) {
            return Int64(-num)
        }
        return Int64(num)
    }

    @When[local_mode_api == "on"]
    @OverflowWrapping
    public static func parse(data: String @local?): Int64 {
        let (rawData, isNegative) = getDataAndFlag(data, true, "Int64")
        var (formatBaseNum, multmin, maxAbsVal): (UInt64, UInt64, UInt64) = if (isNegative == 0) {
            (FOTMAT_BASE_NUM_UI64_10, DECIMAL_OVERFLOW_LIMIT_MAXABSVAL_I64, MAXABSVAL_I64)
        } else {
            (FOTMAT_BASE_NUM_UI64_10, DECIMAL_OVERFLOW_LIMIT_I64, MAXVAL_I64)
        }
        if (rawData.size > 1 && rawData[0] == b'0') {
            (formatBaseNum, multmin, maxAbsVal) = getBaseInfos(TypeBase.I64, isNegative, rawData)
        }
        var num: UInt64 = parseCompInt(rawData, formatBaseNum, multmin, maxAbsVal)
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
    @OverflowWrapping
    public static func tryParse(data: String): Option<Int64> {
        let (rawData, isNegative) = getTryDataAndFlag(data, true, "Int64")
        if (rawData.size == 0) {
            return None
        }
        var (formatBaseNum, multmin, maxAbsVal): (UInt64, UInt64, UInt64) = baseInfosInt64[isNegative][10]
        if (rawData.size > 1 && rawData[0] == b'0') {
            match (tryGetBaseInfos(TypeBase.I64, isNegative, rawData)) {
                case Some(info) => (formatBaseNum, multmin, maxAbsVal) = info
                case None => return None
            }
        }
        match (tryParseCompInt(rawData, formatBaseNum, multmin, maxAbsVal)) {
            case Success(n) =>
                if (isNegative == 0) {
                    return Int64(-n)
                } else {
                    return Int64(n)
                }
            case Failure(_) => None
        }
    }
}

extend Int64 <: RadixConvertible<Int64> {
    @OverflowWrapping
    public static func parse(value: String, radix!: Int64): Int64 {
        let (rawData, isNegative) = getDataAndFlagWithRadix(value, true, "Int64", radix)
        var (formatBaseNum, multmin, maxAbsVal): (UInt64, UInt64, UInt64) = getBaseInfosWithRadix(TypeBase.I64,
            isNegative, radix)
        var num: UInt64 = parseCompInt(rawData, formatBaseNum, multmin, maxAbsVal, isMark: false)
        if (isNegative == 0) {
            return Int64(-num)
        }
        return Int64(num)
    }

    @OverflowWrapping
    public static func tryParse(value: String, radix!: Int64): Option<Int64> {
        let (rawData, isNegative) = getTryDataAndFlagWithRadix(value, true, "Int64", radix)
        if (rawData.size == 0) {
            return None
        }
        var (formatBaseNum, multmin, maxAbsVal): (UInt64, UInt64, UInt64) = getBaseInfosWithRadix(TypeBase.I64,
            isNegative, radix)
        match (tryParseCompInt(rawData, formatBaseNum, multmin, maxAbsVal, isMark: false)) {
            case Success(n) =>
                if (isNegative == 0) {
                    return Int64(-n)
                } else {
                    return Int64(n)
                }
            case Failure(_) => None
        }
    }

    @OverflowWrapping
    public func toString(radix!: Int64): String {
        if (radix == 10) {
            return this.toString()
        }
        if (radix < 2 || radix > 36) {
            throw IllegalArgumentException("The radix out of range.")
        }
        var unum: UInt64 = 0
        var isNegative = 1
        if (this < 0) {
            unum = UInt64(-this)
            isNegative = 0
        } else {
            unum = UInt64(this)
            isNegative = 1
        }
        var nums = match (radix) {
            case 2 | 4 | 8 | 16 | 32 => toRadixString(unum, radix)
            case _ => toRadixStringCom(unum, radix)
        }
        if (isNegative == 0) {
            return "-${nums}"
        }
        return "${nums}"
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
    @OverflowWrapping
    public static func parse(data: String): UInt64 {
        let (rawData, isNegative) = getDataAndFlag(data, false, "UInt64")
        var (formatBaseNum, multmin, maxAbsVal): (UInt64, UInt64, UInt64) = (FOTMAT_BASE_NUM_UI64_10,
            DECIMAL_OVERFLOW_LIMIT_UI64, MAXVAL_UI64)
        if (rawData.size > 1 && rawData[0] == b'0') {
            (formatBaseNum, multmin, maxAbsVal) = getBaseInfos(TypeBase.UI64, isNegative, rawData)
        }
        return UInt64(parseCompInt(rawData, formatBaseNum, multmin, maxAbsVal))
    }

    @When[local_mode_api == "on"]
    @OverflowWrapping
    public static func parse(data: String @local?): UInt64 {
        let (rawData, isNegative) = getDataAndFlag(data, false, "UInt64")
        var (formatBaseNum, multmin, maxAbsVal): (UInt64, UInt64, UInt64) = (FOTMAT_BASE_NUM_UI64_10,
            DECIMAL_OVERFLOW_LIMIT_UI64, MAXVAL_UI64)
        if (rawData.size > 1 && rawData[0] == b'0') {
            (formatBaseNum, multmin, maxAbsVal) = getBaseInfos(TypeBase.UI64, isNegative, rawData)
        }
        return UInt64(parseCompInt(rawData, formatBaseNum, multmin, maxAbsVal))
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
    @OverflowWrapping
    public static func tryParse(data: String): Option<UInt64> {
        let (rawData, isNegative) = getTryDataAndFlag(data, false, "UInt64")
        if (rawData.size == 0) {
            return None
        }
        var (formatBaseNum, multmin, maxAbsVal): (UInt64, UInt64, UInt64) = baseInfosUInt64[isNegative][10]
        if (rawData.size > 1 && rawData[0] == b'0') {
            match (tryGetBaseInfos(TypeBase.UI64, isNegative, rawData)) {
                case Some(info) => (formatBaseNum, multmin, maxAbsVal) = info
                case None => return None
            }
        }
        match (tryParseCompInt(rawData, formatBaseNum, multmin, maxAbsVal)) {
            case Success(n) => UInt64(n)
            case Failure(_) => None
        }
    }
}

extend UInt64 <: RadixConvertible<UInt64> {
    public static func parse(value: String, radix!: Int64): UInt64 {
        let (rawData, isNegative) = getDataAndFlagWithRadix(value, false, "UInt64", radix)
        var (formatBaseNum, multmin, maxAbsVal): (UInt64, UInt64, UInt64) = getBaseInfosWithRadix(TypeBase.UI64,
            isNegative, radix)
        return parseCompInt(rawData, formatBaseNum, multmin, maxAbsVal, isMark: false)
    }

    public static func tryParse(value: String, radix!: Int64): Option<UInt64> {
        let (rawData, isNegative) = getTryDataAndFlagWithRadix(value, false, "UInt64", radix)
        if (rawData.size == 0) {
            return None
        }
        var (formatBaseNum, multmin, maxAbsVal): (UInt64, UInt64, UInt64) = getBaseInfosWithRadix(TypeBase.UI64,
            isNegative, radix)
        match (tryParseCompInt(rawData, formatBaseNum, multmin, maxAbsVal, isMark: false)) {
            case Success(n) => n
            case Failure(_) => None
        }
    }

    public func toString(radix!: Int64): String {
        if (radix == 10) {
            return this.toString()
        }
        if (radix < 2 || radix > 36) {
            throw IllegalArgumentException("The radix out of range.")
        }
        var nums = match (radix) {
            case 2 | 4 | 8 | 16 | 32 => toRadixString(this, radix)
            case _ => toRadixStringCom(this, radix)
        }
        return "${nums}"
    }
}

func getDataAndFlag(data: String, isSigned: Bool, typeName: String): (Array<Byte>, Int64) {
    checkParseDataNotEmpty(data)
    getDataAndFlagCore(data, isSigned, typeName, false)
}

@When[local_mode_api == "on"]
exclave func getDataAndFlag(data: String @local?, isSigned: Bool, typeName: String): (Array<Byte>, Int64) @local? {
    if (data.isEmpty()) {
        throw IllegalArgumentException("The string is empty.")
    }
    let (rawData, isNegative) = match (data[0]) {
        case '+' => throw IllegalArgumentException("Starting with \"+\" is illegal in ${typeName}.") // r'+'
        case '-' =>
            if (isSigned) {
                (unsafe { data.rawData() }[1..], 0)
            } else {
                throw IllegalArgumentException("Starting with \"-\" is illegal in ${typeName}.")
            }
        case _ => (unsafe { data.rawData() }, 1)
    }
    if (rawData.size == 0) {
        throw IllegalArgumentException("The value part is empty.")
    }
    return (rawData, isNegative)
}

func getTryDataAndFlag(data: String, isSigned: Bool, _: String): (Array<Byte>, Int64) {
    getTryDataAndFlagCore(data, isSigned, false)
}

func getDataAndFlagWithRadix(data: String, isSigned: Bool, typeName: String, radix: Int64): (Array<Byte>, Int64) {
    checkParseDataNotEmpty(data)
    checkParseRadix(radix)
    getDataAndFlagCore(data, isSigned, typeName, true)
}

func getTryDataAndFlagWithRadix(data: String, isSigned: Bool, _: String, radix: Int64): (Array<Byte>, Int64) {
    if (!isValidParseRadix(radix)) {
        return ([], 1)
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
): (Array<Byte>, Int64) {
    let dataBytes = unsafe { data.rawData() }
    let (rawData, isNegative) = match (data[0]) {
        case '+' =>
            if (prefixPlusAllowed) {
                (dataBytes[1..], 1)
            } else {
                throw IllegalArgumentException("Starting with \"+\" is illegal in ${typeName}.") // r'+'
            }
        case '-' =>
            if (isSigned) {
                (dataBytes[1..], 0)
            } else {
                throw IllegalArgumentException("Starting with \"-\" is illegal in ${typeName}.")
            }
        case _ => (dataBytes, 1)
    }
    if (rawData.size == 0) {
        throw IllegalArgumentException("The value part is empty.")
    }
    return (rawData, isNegative)
}

private func getTryDataAndFlagCore(data: String, isSigned: Bool, prefixPlusAllowed: Bool): (Array<Byte>, Int64) {
    if (data.isEmpty()) {
        return ([], 1)
    }
    let dataBytes = unsafe { data.rawData() }
    let (rawData, isNegative) = match (data[0]) {
        case '+' =>
            if (prefixPlusAllowed) {
                (dataBytes[1..], 1)
            } else {
                return ([], 0)
            }
        case '-' =>
            if (isSigned) {
                (dataBytes[1..], 0)
            } else {
                return ([], 0)
            }
        case _ => (dataBytes, 1)
    }
    if (rawData.size == 0) {
        return ([], 1)
    }
    return (rawData, isNegative)
}

func toRadixString(u: UInt64, radix: Int64): String {
    var v: UInt64 = u
    var str = ""
    if (u > 0) {
        while (v > 0) {
            var index = Int64(v & UInt64(radix - 1))
            var tmp = "${DIGITS[index]}"
            str = str + tmp
            v = (v >> MOVE_RADIX[radix])
        }
        let temp = str.toRuneArray()
        temp.reverse()
        return String(temp)
    } else {
        return "0"
    }
}

func toRadixStringCom(u: UInt64, radix: Int64): String {
    var v: UInt64 = u
    var r: UInt64 = UInt64(radix)
    var str = ""
    if (u > 0) {
        while (v >= r) {
            var q = v / r
            var tmp = "${DIGITS[Int64(v - q * r)]}"
            str = str + tmp
            v = q
        }
        str = str + "${DIGITS[Int64(v)]}"
        let temp = str.toRuneArray()
        temp.reverse()
        return String(temp)
    } else {
        return "0"
    }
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
    var sigDigits: Int64 = 0
    var hasDigit = false
    var truncated = false

    while (p < end && unsafe { bytes.getUnchecked(p) } == b'0') {
        hasDigit = true
        p++
    }
    while (p < end) {
        let c = unsafe { bytes.getUnchecked(p) }
        if (c < b'0' || c > b'9') {
            break
        }
        let d = c - b'0'
        hasDigit = true
        if (sigDigits < 19) {
            mantissa = mantissa * 10u64 + UInt64(d)
            sigDigits++
        } else {
            exp10++
            if (d != 0u8) {
                truncated = true
            }
        }
        p++
    }
    if (p < end && unsafe { bytes.getUnchecked(p) } == b'.') {
        p++
        if (sigDigits == 0) {
            while (p < end && unsafe { bytes.getUnchecked(p) } == b'0') {
                hasDigit = true
                exp10--
                p++
            }
        }
        while (p < end) {
            let c = unsafe { bytes.getUnchecked(p) }
            if (c < b'0' || c > b'9') {
                break
            }
            let d = c - b'0'
            hasDigit = true
            if (sigDigits < 19) {
                mantissa = mantissa * 10u64 + UInt64(d)
                sigDigits++
                exp10--
            } else if (d != 0u8) {
                truncated = true
            }
            p++
        }
    }
    if (!hasDigit) {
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

    if (truncated) {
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

func parseFloat32(data: String): Float32 {
    let (status, value) = parseFloat64Core(data)
    if (status == 0) {
        return Float32.fromFloat64(value)
    }
    throwFloatParseError(status)
}

func tryParseFloat32(data: String): Option<Float32> {
    let (status, value) = parseFloat64Core(data)
    if (status == 0) {
        return Some(Float32.fromFloat64(value))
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
