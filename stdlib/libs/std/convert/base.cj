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
 * This file defines basic help methods.
 *
 */

package std.convert

const FOTMAT_BASE_NUM_UI64_2: UInt64 = 2
const FOTMAT_BASE_NUM_UI64_8: UInt64 = 8
const FOTMAT_BASE_NUM_UI64_10: UInt64 = 10
const FOTMAT_BASE_NUM_UI64_16: UInt64 = 16
const MAXVAL_I8: UInt64 = 0x7F
const MAXVAL_UI8: UInt64 = 0xFF
const MAXVAL_I16: UInt64 = 0x7FFF
const MAXVAL_UI16: UInt64 = 0xFFFF
const MAXVAL_I32: UInt64 = 0x7FFF_FFFF
const MAXVAL_UI32: UInt64 = 0xFFFF_FFFF
const MAXVAL_I64: UInt64 = 0x7FFF_FFFF_FFFF_FFFF
const MAXVAL_UI64: UInt64 = 0xFFFF_FFFF_FFFF_FFFF
let MAXVAL_F16: Float16 = Float16((1.0 + Float64((Float64(1 << 10) - 1.0) / Float64(1 << 10))) * Float64(2.0 ** 0xF))
let MINVAL_F16: Float16 = (Float16((1.0 + Float64((Float64(1 << 10) - 1.0) / Float64(1 << 10))) * Float64(2.0 ** 0xF))) *
    Float16(-1.0)
let Float32_INF = Float32(1.0) / Float32(0.0)
let Float16_INF = Float16(1.0) / Float16(0.0)
const FLOAT64_MAX_DECIMAL_DIGITS: Int64 = 17
const DECIMAL_OVERFLOW_LIMIT_I8 = MAXVAL_I8 / 10
const DECIMAL_OVERFLOW_LIMIT_UI8 = MAXVAL_UI8 / 10
const DECIMAL_OVERFLOW_LIMIT_I16 = MAXVAL_I16 / 10
const DECIMAL_OVERFLOW_LIMIT_UI16 = MAXVAL_UI16 / 10
const DECIMAL_OVERFLOW_LIMIT_I32 = MAXVAL_I32 / 10
const DECIMAL_OVERFLOW_LIMIT_UI32 = MAXVAL_UI32 / 10
const DECIMAL_OVERFLOW_LIMIT_I64 = MAXVAL_I64 / 10
const DECIMAL_OVERFLOW_LIMIT_UI64 = MAXVAL_UI64 / 10
const MAXABSVAL_I8: UInt64 = MAXVAL_I8 + 1
const MAXABSVAL_I16: UInt64 = MAXVAL_I16 + 1
const MAXABSVAL_I32: UInt64 = MAXVAL_I32 + 1
const MAXABSVAL_I64: UInt64 = MAXVAL_I64 + 1
const DECIMAL_OVERFLOW_LIMIT_MAXABSVAL_I8 = MAXABSVAL_I8 / 10
const DECIMAL_OVERFLOW_LIMIT_MAXABSVAL_I16 = MAXABSVAL_I16 / 10
const DECIMAL_OVERFLOW_LIMIT_MAXABSVAL_I32 = MAXABSVAL_I32 / 10
const DECIMAL_OVERFLOW_LIMIT_MAXABSVAL_I64 = MAXABSVAL_I64 / 10

@Frozen
@OverflowWrapping
func decodeDigit(b: Byte): UInt64 {
    let d = b - b'0'
    if (d <= 9u8) {
        return UInt64(d)
    }
    let low = (b | 0x20u8) - b'a'
    if (low <= 25u8) {
        return UInt64(low) + 10u64
    }
    return 100u64
}

@Frozen
@OverflowWrapping
func radixDigitByte(d: UInt64): Byte {
    let v = UInt8(d)
    if (v < 10u8) {
        return b'0' + v
    }
    return b'a' + (v - 10u8)
}

/**
 * Specifies the data type.
 */
enum TypeBase {
    | I8 /* 8-bit  */
    | UI8 /* U-8-bit  */
    | I16 /* 16-bit  */
    | UI16 /* U-16-bit  */
    | I32 /* 32-bit  */
    | UI32 /* U-32-bit  */
    | I64 /* 64-bit  */
    | UI64 /* U-64-bit  */
}

@Frozen
func getMaxAbsVal(typeBase: TypeBase, isNegative: Int64): UInt64 {
    match ((typeBase, isNegative)) {
        case (I8, 1) => MAXVAL_I8
        case (I8, 0) => MAXABSVAL_I8
        case (I16, 1) => MAXVAL_I16
        case (I16, 0) => MAXABSVAL_I16
        case (I32, 1) => MAXVAL_I32
        case (I32, 0) => MAXABSVAL_I32
        case (I64, 1) => MAXVAL_I64
        case (I64, 0) => MAXABSVAL_I64
        case (UI8, _) => MAXVAL_UI8
        case (UI16, _) => MAXVAL_UI16
        case (UI32, _) => MAXVAL_UI32
        case _ => MAXVAL_UI64
    }
}

@OverflowWrapping
func getBaseInfosFromPrefix(prefix: Byte, maxAbsVal: UInt64): (UInt64, UInt64, UInt64) {
    match (prefix) {
        case 'b' | 'B' => (FOTMAT_BASE_NUM_UI64_2, maxAbsVal >> 1, maxAbsVal)
        case 'o' | 'O' => (FOTMAT_BASE_NUM_UI64_8, maxAbsVal >> 3, maxAbsVal)
        case 'x' | 'X' => (FOTMAT_BASE_NUM_UI64_16, maxAbsVal >> 4, maxAbsVal)
        case '0' | '1' | '2' | '3' | '4' | '5' | '6' | '7' | '8' | '9' =>
            (FOTMAT_BASE_NUM_UI64_10, maxAbsVal / FOTMAT_BASE_NUM_UI64_10, maxAbsVal)
        case _ => throw IllegalArgumentException("Invalid number prefix.")
    }
}

@OverflowWrapping
func tryGetBaseInfosFromPrefix(prefix: Byte, maxAbsVal: UInt64): (Bool, UInt64, UInt64, UInt64) {
    match (prefix) {
        case 'b' | 'B' => (true, FOTMAT_BASE_NUM_UI64_2, maxAbsVal >> 1, maxAbsVal)
        case 'o' | 'O' => (true, FOTMAT_BASE_NUM_UI64_8, maxAbsVal >> 3, maxAbsVal)
        case 'x' | 'X' => (true, FOTMAT_BASE_NUM_UI64_16, maxAbsVal >> 4, maxAbsVal)
        case '0' | '1' | '2' | '3' | '4' | '5' | '6' | '7' | '8' | '9' =>
            (true, FOTMAT_BASE_NUM_UI64_10, maxAbsVal / FOTMAT_BASE_NUM_UI64_10, maxAbsVal)
        case _ => (false, 0u64, 0u64, 0u64)
    }
}

func getBaseInfosWithRadix(typeBase: TypeBase, isNegative: Int64, radix: Int64): (UInt64, UInt64, UInt64) {
    let maxAbsVa = getMaxAbsVal(typeBase, isNegative)
    let radixUint64 = UInt64(radix)
    return (radixUint64, maxAbsVa / radixUint64, maxAbsVa)
}

/*
 * 1. Remove "'" from the character string.
 * 2. The length of the removed character string must be 1. If the length is not 1,
 *    an empty character string is returned.
 *
 * @param data of Array<Rune>.
 * @return Parameters of Option<Rune>
 */
func strToChar(data: Array<Rune>): Option<Rune> {
    if (data.size < 2 || data[0] != r'\'' || data[data.size - 1] != r'\'') {
        return None
    }
    /* Check special characters. */
    if (data.size == 4 && data[1] == r'\\') {
        match (data[2]) {
            case r'n' => return Option<Rune>.Some(r'\n')
            case r'r' => return Option<Rune>.Some(r'\r')
            case r't' => return Option<Rune>.Some(r'\t')
            case r'b' => return Option<Rune>.Some(r'\b')
            case r'f' => return Option<Rune>.Some(r'\f')
            case r'v' => return Option<Rune>.Some(r'\v')
            case r'0' => return Option<Rune>.Some(r'\0')
            case r'$' => return Option<Rune>.Some(r'$')
            case r'\\' => return Option<Rune>.Some(r'\\')
            case r'\'' => return Option<Rune>.Some(r'\'')
            case _ => return Option<Rune>.None
        }
    }
    /* Determine a single character. */
    if (data.size == 3) {
        if (data[1] == r'\'' || data[1] == r'\\') {
            return None
        }
        return Option<Rune>.Some(data[1])
    }
    /* Check whether it is Unicode. */
    if (data[1] == r'\\' && data[2] == r'u') {
        return unicodeToChar(data)
    }
    return None
}

/*
 * Converts chs to the corresponding numeric type.
 *
 * @Param chs of Rune
 * @return Parameters of UInt64
 *
 * @since 0.17.4
 */
func charToNumber(chs: Rune): UInt64 {
    if (!((chs >= r'0' && chs <= r'9') || (chs >= r'A' && chs <= r'F') || (chs >= r'a' && chs <= r'f'))) {
        throw IllegalArgumentException("Invalid hexadecimal digit: '${chs}'.")
    }
    var value: UInt64 = UInt64(UInt32(chs))
    if (chs >= r'A' && chs <= r'F') {
        return value - 65 + 10
    }
    if (chs >= r'a' && chs <= r'f') {
        return value - 97 + 10
    }
    return value - 48
}

func charsToInteger(chars: Array<Rune>, formatBaseNum: UInt64): Option<UInt64> {
    if (chars.isEmpty()) {
        return Option<UInt64>.None
    }
    var maxAbsVal: UInt64 = MAXVAL_UI64
    var num: UInt64 = 0
    for (ch in chars) {
        try {
            let digit: UInt64 = charToNumber(ch)
            if ((maxAbsVal / UInt64(formatBaseNum)) < num) {
                return Option<UInt64>.None
            } else {
                num = num * UInt64(formatBaseNum)
            }
            if (maxAbsVal - num < digit) {
                return Option<UInt64>.None
            } else {
                num = num + digit
            }
        } catch (e: IllegalArgumentException) {
            return Option<UInt64>.None
        }
    }
    return Option<UInt64>.Some(num)
}
/*
 * Escape unicode to char.
 *
 * @Param string of String.
 * @return Parameters of Option<Rune>
 *
 * @since 0.17.4
 */
func unicodeToChar(data: Array<Rune>): Option<Rune> {
    if (data.size < 7 || data[3] != r'{' || data[data.size - 2] != r'}') {
        return None
    }
    match (charsToInteger(data[4..(data.size - 2)], 16)) {
        case Some(n) =>
            if (n > 0x10FFFF || (n >= 0xD800 && n <= 0xDFFF)) {
                None
            } else {
                Some(Rune(UInt32(n)))
            }
        case None => None
    }
}
