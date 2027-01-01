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
 * This is a library for format class.
 */

package std.convert

@FastNative
foreign func CJ_FORMAT_Float64Formatter(a: Float64, format: CString): CString

@FastNative
foreign func CJ_FORMAT_Float64ToBuf(a: Float64, spec: UInt8, prec: Int32, buf: CPointer<UInt8>, bufSize: Int64): Int64

public interface Formattable {
    func format(fmt: String): String
}

let signed: Bool = true
let unsigned: Bool = false

const MAX_FORMAT_WIDTH: Int64 = 100000 /* Maximum format width to prevent memory exhaustion. */
const MAX_FLOAT_PRECISION: Int64 = 350 /* Maximum float precision; covers Float64's full range (~1.8e308). */

protected enum Flags {
    | NoFlag
    | Minus
    | Plus
    | Sharp
    | Zero

    public operator func ==(right: Flags): Bool {
        let f = (this, right)
        return match (f) {
            case (NoFlag, NoFlag) => true
            case (Minus, Minus) => true
            case (Plus, Plus) => true
            case (Sharp, Sharp) => true
            case (Zero, Zero) => true
            case _ => false
        }
    }

    public operator func !=(right: Flags): Bool {
        return !(this == right)
    }
}

extend Int64 <: Formattable {

    /**
     * Formatting the Int64 Type.
     *
     * @param fmt formatting string.
     * @return formatted string.
     *
     * @since 0.17.4
     *
     * @throws IllegalArgumentException if the `fmt` does not match the expected int format pattern
     */
    @OverflowWrapping
    public func format(fmt: String): String {
        if (fmt.isEmpty()) {
            return this.toString()
        }
        return formatIntFast(UInt64(this), signed, fmt, "Int")
    }
}

extend Int32 <: Formattable {

    /**
     * Formatting the Int32 Type.
     *
     * @param fmt formatting string.
     * @return formatted string.
     *
     * @throws IllegalArgumentException if fmt is not a valid format pattern.
     *
     * @since 0.17.4
     *
     * @throws IllegalArgumentException if the `fmt` does not match the expected int format pattern
     */
    public func format(fmt: String): String {
        Int64(this).format(fmt)
    }
}

extend Int16 <: Formattable {

    /**
     * Formatting the Int16 Type.
     *
     * @param fmt formatting string.
     * @return formatted string.
     *
     * @throws IllegalArgumentException if fmt is not a valid format pattern.
     *
     * @since 0.17.4
     *
     * @throws IllegalArgumentException if the `fmt` does not match the expected int format pattern
     */
    public func format(fmt: String): String {
        return Int64(this).format(fmt)
    }
}

extend Int8 <: Formattable {

    /**
     * Formatting the Int8 Type.
     *
     * @param fmt formatting string.
     * @return formatted string.
     *
     * @throws IllegalArgumentException if fmt is not a valid format pattern.
     *
     * @since 0.17.4
     *
     * @throws IllegalArgumentException if the `fmt` does not match the expected int format pattern
     */
    public func format(fmt: String): String {
        return Int64(this).format(fmt)
    }
}

extend UInt64 <: Formattable {

    /**
     * Formatting the UInt64 Type
     *
     * @param fmt formatting string.
     * @return formatted string
     *
     * @throws IllegalArgumentException
     *
     * @since 0.17.4
     *
     * @throws IllegalArgumentException if the `fmt` does not match the expected unit format pattern
     */
    @OverflowWrapping
    public func format(fmt: String): String {
        if (fmt.isEmpty()) {
            return this.toString()
        }
        return formatIntFast(UInt64(this), unsigned, fmt, "UInt")
    }
}

extend UInt32 <: Formattable {

    /**
     * Formatting the UInt32 Type
     *
     * @param fmt formatting string.
     * @return formatted string.
     *
     * @throws IllegalArgumentException if fmt is not a valid format pattern.
     *
     * @since 0.17.4
     *
     * @throws IllegalArgumentException if the `fmt` does not match the expected unit format pattern
     */
    public func format(fmt: String): String {
        UInt64(this).format(fmt)
    }
}

extend UInt16 <: Formattable {

    /**
     * Formatting the UInt16 Type.
     *
     * @param fmt formatting string.
     * @return formatted string.
     *
     * @throws IllegalArgumentException if fmt is not a valid format pattern.
     *
     * @since 0.17.4
     *
     * @throws IllegalArgumentException if the `fmt` does not match the expected unit format pattern
     */
    public func format(fmt: String): String {
        return UInt64(this).format(fmt)
    }
}

extend UInt8 <: Formattable {

    /**
     * Formatting the UInt8 Type.
     *
     * @param fmt formatting string.
     * @return formatted string.
     *
     * @throws IllegalArgumentException if fmt is not a valid format pattern.
     *
     * @since 0.17.4
     *
     * @throws IllegalArgumentException if the `fmt` does not match the expected unit format pattern
     */
    public func format(fmt: String): String {
        return UInt64(this).format(fmt)
    }
}

extend Float64 <: Formattable {

    /**
     * Formatting the Float64 Type.
     *
     * @param fmt formatting string.
     * @return formatted string.
     *
     * @since 0.17.4
     *
     * @throws IllegalArgumentException if the `fmt` does not match the expected float format pattern
     */
    public func format(fmt: String): String {
        let raw = unsafe { fmt.rawData() }
        let n = raw.size
        var idx = 0
        var flagByte: UInt8 = 0u8
        var width: Int64 = -1
        var precision: Int64 = -1
        var specByte: UInt8 = b'f'
        var valid = true
        if (n > 0) {
            let c0 = raw[0]
            if (c0 == b'-' || c0 == b'+' || c0 == b'#' || c0 == b'0') {
                flagByte = c0
                idx = 1
            }
            if (idx < n && raw[idx] >= b'1' && raw[idx] <= b'9') {
                var w: Int64 = 0
                while (idx < n && raw[idx] >= b'0' && raw[idx] <= b'9') {
                    let d = Int64(raw[idx] - b'0')
                    if (w > (Int64.Max - d) / 10) {
                        valid = false
                        break
                    }
                    w = w * 10 + d
                    idx += 1
                }
                width = w
            }
            if (valid && idx < n && raw[idx] == b'.') {
                idx += 1
                if (idx >= n || raw[idx] < b'0' || raw[idx] > b'9') {
                    valid = false
                } else {
                    var p: Int64 = 0
                    while (idx < n && raw[idx] >= b'0' && raw[idx] <= b'9') {
                        let d = Int64(raw[idx] - b'0')
                        if (p > (Int64.Max - d) / 10) {
                            valid = false
                            break
                        }
                        p = p * 10 + d
                        idx += 1
                    }
                    precision = p
                }
            }
            if (valid && idx < n) {
                let cs = raw[idx]
                if (cs == b'e' || cs == b'E' || cs == b'g' || cs == b'G') {
                    specByte = cs
                    idx += 1
                }
            }
            if (idx != n) {
                valid = false
            }
        }
        if (!valid) {
            return formatFloat64Slow(this, fmt)
        }
        if (width > MAX_FORMAT_WIDTH) {
            throw IllegalArgumentException("Format width ${width} exceeds maximum allowed value ${MAX_FORMAT_WIDTH}.")
        }
        if (precision > MAX_FLOAT_PRECISION) {
            throw IllegalArgumentException(
                "Format precision ${precision} exceeds maximum allowed value ${MAX_FLOAT_PRECISION}.")
        }
        let prec = if (precision == -1) { 6 } else { precision }
        let isNaN = this.isNaN()
        if (specByte == b'f' && prec == 6 && !isNaN && width <= 0 && flagByte != b'+') {
            return this.toString()
        }
        return formatFloat64Fast(this, flagByte, width, prec, specByte, isNaN)
    }
}

extend Float32 <: Formattable {

    /**
     * Formatting the Float32 Type.
     *
     * @param fmt formatting string.
     * @return formatted string.
     *
     * @throws IllegalArgumentException if fmt is not a valid format pattern.
     *
     * @since 0.17.4
     *
     * @throws IllegalArgumentException if the `fmt` does not match the expected float format pattern
     */
    public func format(fmt: String): String {
        return Float64(this).format(fmt)
    }
}

extend Float16 <: Formattable {

    /**
     * Formatting the Float16 Type
     *
     * @param fmt formatting string.
     * @return formatted string
     *
     * @throws IllegalArgumentException if fmt is not a valid format pattern.
     *
     * @since 0.17.4
     *
     * @throws IllegalArgumentException if the `fmt` does not match the expected float format pattern
     */
    public func format(fmt: String): String {
        return Float64(this).format(fmt)
    }
}

extend Rune <: Formattable {

    /**
     * Formatting the Rune Type.
     *
     * @param fmt formatting string.
     * @return formatted string.
     *
     * @since 0.17.4
     *
     * @throws IllegalArgumentException if the `fmt` does not match the expected char format pattern
     */
    public func format(fmt: String): String {
        return formatRuneFast(this, fmt)
    }
}

protected class Verify {
    var data: Array<Rune>
    var size: Int64
    var index: Int64 = 0

    protected init(fmt: String) {
        this.data = fmt.toRuneArray()
        this.size = data.size
    }

    func verifyNumFormatArg(): Bool {
        if (size == 0) {
            return true
        }
        if (anyOf([r'-', r'+', r'#', r'0'])) {
            index++
            if (index == size) {
                return true
            }
        }
        var next = lookAhead()
        if (next >= r'1' && next <= r'9') {
            index++
            parseWidthSign()
            if (index == size) {
                return true
            }
        }
        next = lookAhead()
        if (next == r'.') {
            parsePrecisionSign()
            if (index == size) {
                return true
            }
        }
        return false
    }

    /**
     * Verify the Format Parameter of Int.
     * Based on regular expression of the Int type: ^([-|+|#|0])?([1-9][0-9]*)?(\\.[0-9]+)?([b|B|o|O|x|X])?$
     *
     * @return Bool Whether the format string complies with the format of Int.
     */
    public func verifyIntFormatArg(): Bool {
        if (verifyNumFormatArg()) {
            return true
        }
        if (anyOf([r'b', r'B', r'o', r'O', r'x', r'X'])) {
            index++
        }
        return index == size
    }

    /**
     * Verify the Format Parameter of Float.
     * Based on regular expression of the Float type: ^([-|+|#|0])?([1-9][0-9]*)?(\\.[0-9]+)?([e|E|g|G])?$
     *
     * @return Bool Whether the format string complies with the format of Float.
     */
    public func verifyFloatFormatArg(): Bool {
        if (verifyNumFormatArg()) {
            return true
        }
        if (anyOf([r'e', r'E', r'g', r'G'])) {
            index++
        }
        return index == size
    }

    /**
     * Verify the Format Parameter of Rune.
     * Based on regular expression of the Rune type: ^-?([1-9][0-9]*)?$
     *
     * @return Bool Whether the format string complies with the format of Rune.
     */
    func verifyCharFormatArg(): Bool {
        if (size == 0) {
            return true
        }
        var next = lookAhead()
        if (next == r'-') {
            index++
            if (index == size) {
                return true
            }
        }
        next = lookAhead()
        if (next >= r'1' && next <= r'9') {
            index++
            parseWidthSign()
        }
        return index == size
    }

    func lookAhead(): Rune {
        return data[index]
    }

    func anyOf(arr: Array<Rune>): Bool {
        var next = lookAhead()
        for (i in arr) {
            if (next == i) {
                return true
            }
        }
        return false
    }

    /**
     * Match the Width regular expression.
     * Based on regular expression: [0-9]*
     */
    func parseWidthSign(): Unit {
        for (i in index..size) {
            var temp = data[i]
            if (temp < r'0' || temp > r'9') {
                index = i
                return
            }
            if (i == (size - 1)) {
                index = size
                return
            }
        }
    }

    /**
     * Match the Precision regular expression.
     * Based on regular expression: [0-9]+
     */
    func parsePrecisionSign(): Unit {
        for (i in (index + 1)..size) {
            var temp = data[i]
            if (temp < r'0' || temp > r'9') {
                if (i == (index + 1)) {
                    return
                } else {
                    index = i
                    return
                }
            }
            if (i == (size - 1)) {
                index = size
                return
            }
        }
    }
}

/**
 * Find Flags,Width,Precision and specifier in the format string.
 *
 * @param fmt formatting string.
 * @return formatSpecifier Object.
 *
 * @since 0.17.4
 * @throws IllegalArgumentException if the string is empty, or if the string is starting with "+",
 * or if failing to convert to Int64, or if the value after conversion is out of the Int64 range,
 * or if width exceeds the maximum allowed value (100000),
 * or if precision exceeds the maximum allowed value (350),
 * or if precision string is empty (e.g., format string ends with '.' or contains '.' followed by non-digit characters)
 */
func parser(fmt: String): FormatSpecifier {
    let (flags, width, precision, specifier) = parseFormat(fmt)
    return FormatSpecifier(flags, width, precision, specifier)
}

protected func parseFormat(fmt: String): (Flags, Int64, Int64, Rune) {
    var flags: Flags = Flags.NoFlag
    var width: Int64 = -1
    var precision: Int64 = -1
    var specifier: Rune = ' '
    var fmtCharArray = fmt.toRuneArray()
    if (fmtCharArray.size <= 0) {
        return (flags, width, precision, specifier)
    }
    /* flags */
    var c = fmtCharArray[0]
    flags = getFlags(c)
    var idx = 0
    var end = fmtCharArray.size
    if (flags != Flags.NoFlag && end > 1) {
        idx = 1
    }
    /* width */
    if (fmtCharArray[idx].isAsciiNumber() && idx < end) {
        var start: Int64 = idx
        var len: Int64 = 0
        for (i in idx..end) {
            var c = fmtCharArray[i]
            if (c.isAsciiLetter() || c == r'.') {
                idx = i
                break
            }
            len++
        }
        if (len > 0) {
            idx = start + len
        }
        var str = fmt[start..start + len]
        width = Int64.parse(str)
        if (width > MAX_FORMAT_WIDTH) {
            throw IllegalArgumentException("Format width ${width} exceeds maximum allowed value ${MAX_FORMAT_WIDTH}.")
        }
    }
    /* precision */
    if (idx < end && fmtCharArray[idx] == r'.') {
        idx++
        var start = idx
        var len = 0
        for (i in idx..end) {
            var c = fmtCharArray[i]
            if (c.isAsciiLetter()) {
                idx = i
                break
            }
            len++
        }
        if (len == 0) {
            throw IllegalArgumentException("Empty precision string in format.")
        }
        idx = start + len
        var str = fmt[start..start + len]
        precision = Int64.parse(str)
    }
    /* specifier */
    if (idx < end && fmtCharArray[idx].isAsciiLetter()) {
        specifier = fmtCharArray[idx]
    }
    return (flags, width, precision, specifier)
}

func getFlags(c: Rune): Flags {
    return match (c) {
        case r'-' => Flags.Minus
        case r'+' => Flags.Plus
        case r'#' => Flags.Sharp
        case r'0' => Flags.Zero
        case _ => Flags.NoFlag
    }
}

/**
 * Handling escape characters.
 * ‘t’ | ‘b’ | ‘r’ | ‘n’ | ‘’’ | ‘”’ | ‘\’ | ‘f’ | ‘v’ | ‘0’ | ‘$'
 * @param str formatted string.
 * @return String Object.
 *
 * @since 0.17.4
 */
protected func escapeControlCharacters(str: String): String {
    let sb = StringBuilder()
    for (c in str.runes()) {
        var val = match (c) {
            case r'\t' => "\\t"
            case r'\b' => "\\b"
            case r'\r' => "\\r"
            case r'\n' => "\\n"
            case r'\f' => "\\f"
            case r'\v' => "\\v"
            case r'\0' => "\\0"
            case _ => escapeOtherControlChar(c)
        }
        sb.append(val)
    }
    return sb.toString()
}

func escapeOtherControlChar(c: Rune): String {
    let code = UInt32(c)
    if (code == 0x1B) {
        "\\x1b"
    } else if (code == 0x7F) {
        "\\x7f"
    } else if (code >= 0x01 && code <= 0x07) {
        "\\x" + toHexLower(code)
    } else if (code >= 0x0E && code <= 0x1F) {
        "\\x" + toHexLower(code)
    } else {
        "${c}"
    }
}

func toHexLower(n: UInt32): String {
    let hexChars = "0123456789abcdef".toRuneArray()
    let high = Int64((n >> 4) & 0x0F)
    let low = Int64(n & 0x0F)
    let a: Rune = hexChars[high]
    let b: Rune = hexChars[low]
    return "${a}${b}"
}

class FormatSpecifier {

    /* flags */
    private let flags: Flags

    /* width */
    private let width: Int64

    /* precision */
    private let precision: Int64

    /* specifier */
    private let specifier: Rune

    /**
     * Constructor.
     *
     * @param flags flags.
     * @param width width.
     * @param precision precision.
     * @param specifier specifier.
     *
     * @since 0.17.4
     */
    init(flags: Flags, width: Int64, precision: Int64, specifier: Rune) {
        this.flags = flags
        this.width = width
        this.precision = precision
        this.specifier = specifier
    }

    /**
     * Formats a signed or unsigned integer.
     *
     * @param arg formatting parameter.
     * @param isSigned signed or not.
     * @return String after integer formatting.
     *
     * @since 0.17.4
     * @throws IllegalArgumentException if the string is empty, or if the string is starting with "+" or "-",
     * or if failing to convert to UInt64, or if the value after conversion is out of the UInt64 range
     */
    @OverflowWrapping
    func fmtInteger(arg: UInt64, isSigned: Bool): String {
        if (precision > MAX_FORMAT_WIDTH) {
            throw IllegalArgumentException(
                "Format precision ${precision} exceeds maximum allowed value ${MAX_FORMAT_WIDTH}.")
        }
        let negative = isSigned && Int64(arg) < 0
        let magnitude = if (negative) { 0u64 - arg } else { arg }
        let digits = match (specifier) {
            case r'b' | r'B' => toRadixString(magnitude, 2, false)
            case r'o' | r'O' => toRadixString(magnitude, 8, false)
            case r'x' | r'X' => toRadixString(magnitude, 16, false)
            case _ => magnitude.toString()
        }
        let sign = if (negative) { b'-' } else if (flags == Flags.Plus) { b'+' } else { 0u8 }
        let prefix = flags == Flags.Sharp && specifier != r' '
        let extra = (if (sign == 0u8) { 0 } else { 1 }) + (if (prefix) { 2 } else { 0 })
        let minDigits = if (flags == Flags.Zero && precision == -1) { width - extra } else { precision }
        let count = if (minDigits > digits.size) { minDigits } else { digits.size }
        if (count > Int64.Max - extra) {
            throw IllegalArgumentException(
                "Format precision ${precision} exceeds maximum allowed value ${MAX_FORMAT_WIDTH}.")
        }
        let body = count + extra
        let size = if (width > body) { width } else { body }
        if (size == digits.size && specifier != r'X') {
            return digits
        }
        let bytes = Array<Byte>(size, repeat: b' ')
        var pos = if (flags == Flags.Minus) { 0 } else { size - body }
        if (sign != 0u8) {
            bytes[pos] = sign
            pos++
        }
        if (prefix) {
            bytes[pos] = b'0'
            bytes[pos + 1] = UInt8(UInt32(specifier))
            pos += 2
        }
        let zeros = count - digits.size
        bytes.slice(pos, zeros).fill(b'0')
        pos += zeros
        if (specifier == r'X') {
            for (i in 0..digits.size) {
                let c = digits[i]
                bytes[pos + i] = if (c >= b'a') { c - 32u8 } else { c }
            }
        } else {
            unsafe { digits.rawData() }.copyTo(bytes, 0, pos, digits.size)
        }
        return unsafe { String.withRawData(bytes) }
    }

    /**
     * Formats floating-point number.
     *
     * @param arg formatting parameter.
     * @return formatted string after float formatting.
     * throws IllegalMemoryException if there are some system errors.
     *
     * @since 0.17.4
     */
    func fmtFloat(arg: Float64): String {
        if (precision > MAX_FLOAT_PRECISION) {
            throw IllegalArgumentException(
                "Format precision ${precision} exceeds maximum allowed value ${MAX_FLOAT_PRECISION}.")
        }
        var negative = false
        var str = "${arg}".toRuneArray()
        /* Negative numbers, including -0.0 */
        if (str[0] == r'-') {
            negative = true
        }
        var u = arg
        if (negative) {
            u = -u
        }
        var prec = precision
        if (precision == -1) {
            prec = 6
        }
        var val = match (specifier) {
            case r'g' => toGeneralString(u, false, prec)
            case r'G' => toGeneralString(u, true, prec)
            case r'e' => toScientificString(u, false, prec)
            case r'E' => toScientificString(u, true, prec)
            case r' ' => toDecimalString(u, prec)
            case _ => ""
        }
        if (negative && val.size > 0 && val[0] == 45) {
            negative = false
        }
        let flagByte: UInt8 = match (flags) {
            case Flags.Minus => b'-'
            case Flags.Plus => b'+'
            case Flags.Sharp => b'#'
            case Flags.Zero => b'0'
            case Flags.NoFlag => 0u8
        }
        let valRaw = unsafe { val.rawData() }
        return finishFloatFormatFromBytes(valRaw, valRaw.size, negative, flagByte, width)
    }

    func fmtCharacter(arg: Rune): String {
        var val = "${arg}"
        return writePadding(val)
    }

    /*
     * Generates n bytes of padding.
     *
     * @param s original string.
     * @return padded string.
     *
     * @since 0.17.4
     */
    private func writePadding(s: String): String {
        var runeCount = 0
        for (_ in s.runes()) {
            runeCount++
        }
        let sp = width - runeCount
        if (sp <= 0) {
            return s
        }
        let raw = unsafe { s.rawData() }
        let out = Array<Byte>(raw.size + sp, repeat: b' ')
        let dst = if (flags == Flags.Minus) { 0 } else { sp }
        raw.copyTo(out, 0, dst, raw.size)
        return unsafe { String.withRawData(out) }
    }

    /*
     * Conversion of floating-point numbers to scientific notation.
     *
     * @param u original float number.
     * @Param isUpper uppercase or not.
     * @Param precision precision.
     * @return scientific notation string.
     * @throws IllegalMemoryException if failed to call float64Formatter.
     *
     * @since 0.17.4
     */
    private func toScientificString(u: Float64, isUpper: Bool, precision: Int64): String {
        var v: Float64 = u
        var fmt = ""
        if (isUpper) {
            fmt = "%.${precision}E"
        } else {
            fmt = "%.${precision}e"
        }
        return float64Formatter(v, fmt)
    }

    /*
     * Conversion of floating-point numbers to General string.
     *
     * @param u original float number.
     * @Param isUpper uppercase or not.
     * @Param precision Precision.
     * @return general string.
     * @throws IllegalMemoryException if failed to call float64Formatter.
     *
     * @since 0.17.4
     */
    private func toGeneralString(u: Float64, isUpper: Bool, precision: Int64): String {
        var v: Float64 = u
        var fmt = ""
        if (isUpper) {
            fmt = "%.${precision}G"
        } else {
            fmt = "%.${precision}g"
        }
        return float64Formatter(v, fmt)
    }

    /*
     * Converting a Floating-Point Number to a Decimal Type.
     *
     * @param u original float number.
     * @Param precision precision.
     * @return general string.
     * @throws IllegalMemoryException if failed to call float64Formatter.
     *
     * @since 0.17.4
     */
    private func toDecimalString(u: Float64, precision: Int64): String {
        var v: Float64 = u
        var fmt = "%.${precision}f"
        return float64Formatter(v, fmt)
    }

    /*
     * Formating floating-point numbers.
     *
     * @param a original float number.
     * @Param format formatting string.
     * @return formatted string.
     * @throws IllegalMemoryException if malloc failed.
     *
     * @since 0.17.4
     */
    private func float64Formatter(a: Float64, format: String): String {
        var f = unsafe { LibC.mallocCString(format) }
        var res: CString = unsafe { CJ_FORMAT_Float64Formatter(a, f) }
        unsafe { LibC.free(f) }
        if (res.isNull()) {
            throw IllegalMemoryException("Failed to allocate memory.")
        }
        try {
            return res.toString()
        } finally {
            unsafe { LibC.free(res) }
        }
    }
}

private const FMT_DIGITS100: String = "00010203040506070809101112131415161718192021222324252627282930313233343536373839404142434445464748495051525354555657585960616263646566676869707172737475767778798081828384858687888990919293949596979899"
private let FMT_DIGITS100_BYTES: Array<Byte> = unsafe { FMT_DIGITS100.rawData() }
private const FMT_HEX_LOWER: String = "0123456789abcdef"
private let FMT_HEX_LOWER_BYTES: Array<Byte> = unsafe { FMT_HEX_LOWER.rawData() }
private const FMT_HEX_UPPER: String = "0123456789ABCDEF"
private let FMT_HEX_UPPER_BYTES: Array<Byte> = unsafe { FMT_HEX_UPPER.rawData() }

private let FMT_POW10_U64: Array<UInt64> = [
    1u64,
    10u64,
    100u64,
    1_000u64,
    10_000u64,
    100_000u64,
    1_000_000u64,
    10_000_000u64,
    100_000_000u64,
    1_000_000_000u64,
    10_000_000_000u64,
    100_000_000_000u64,
    1_000_000_000_000u64,
    10_000_000_000_000u64,
    100_000_000_000_000u64,
    1_000_000_000_000_000u64,
    10_000_000_000_000_000u64,
    100_000_000_000_000_000u64,
    1_000_000_000_000_000_000u64,
    10_000_000_000_000_000_000u64
]

private let FMT_POW5_U64: Array<UInt64> = [
    1u64,
    5u64,
    25u64,
    125u64,
    625u64,
    3_125u64,
    15_625u64,
    78_125u64,
    390_625u64,
    1_953_125u64,
    9_765_625u64,
    48_828_125u64,
    244_140_625u64,
    1_220_703_125u64,
    6_103_515_625u64,
    30_517_578_125u64
]

@Frozen
@OverflowWrapping
private func fmtClz64(x: UInt64): Int64 {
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

@Frozen
@OverflowWrapping
private func fmtUmul128(a: UInt64, b: UInt64): (UInt64, UInt64) {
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

@Frozen
@OverflowWrapping
private func decDigitCount(v: UInt64): Int64 {
    if (v < 10_000u64) {
        if (v < 100u64) {
            return if (v < 10u64) { 1 } else { 2 }
        }
        return if (v < 1_000u64) { 3 } else { 4 }
    }
    if (v < 100_000_000u64) {
        if (v < 1_000_000u64) {
            return if (v < 100_000u64) { 5 } else { 6 }
        }
        return if (v < 10_000_000u64) { 7 } else { 8 }
    }
    if (v < 1_000_000_000_000u64) {
        if (v < 10_000_000_000u64) {
            return if (v < 1_000_000_000u64) { 9 } else { 10 }
        }
        return if (v < 100_000_000_000u64) { 11 } else { 12 }
    }
    if (v < 10_000_000_000_000_000u64) {
        if (v < 100_000_000_000_000u64) {
            return if (v < 10_000_000_000_000u64) { 13 } else { 14 }
        }
        return if (v < 1_000_000_000_000_000u64) { 15 } else { 16 }
    }
    if (v < 1_000_000_000_000_000_000u64) {
        return if (v < 100_000_000_000_000_000u64) { 17 } else { 18 }
    }
    return if (v < 10_000_000_000_000_000_000u64) { 19 } else { 20 }
}

@Frozen
@OverflowWrapping
private func writeDecDigitsBackwards(buf: Array<Byte>, endPos: Int64, value: UInt64): Unit {
    let tbl = FMT_DIGITS100_BYTES
    var v = value
    var p = endPos
    unsafe {
        // Emit two zero-padded pairs per wide division, leaving 1..4 leading digits.
        while (v >= 10_000u64) {
            let q = v / 10_000u64
            let rem = UInt32(v - q * 10_000u64)
            let high = rem / 100u32
            let hi = Int64(high) << 1
            let lo = Int64(rem - high * 100u32) << 1
            p -= 4
            buf.setUnchecked(p, tbl.getUnchecked(hi))
            buf.setUnchecked(p + 1, tbl.getUnchecked(hi + 1))
            buf.setUnchecked(p + 2, tbl.getUnchecked(lo))
            buf.setUnchecked(p + 3, tbl.getUnchecked(lo + 1))
            v = q
        }
        var v32 = UInt32(v)
        if (v32 >= 100u32) {
            let q = v32 / 100u32
            let r = Int64(v32 - q * 100u32) << 1
            v32 = q
            p -= 2
            buf.setUnchecked(p, tbl.getUnchecked(r))
            buf.setUnchecked(p + 1, tbl.getUnchecked(r + 1))
        }
        if (v32 >= 10u32) {
            let r = Int64(v32) << 1
            buf.setUnchecked(p - 2, tbl.getUnchecked(r))
            buf.setUnchecked(p - 1, tbl.getUnchecked(r + 1))
        } else {
            buf.setUnchecked(p - 1, b'0' + UInt8(v32))
        }
    }
}

@Frozen
@OverflowWrapping
private func writeFixedDecDigitsBackwards(buf: Array<Byte>, endPos: Int64, value: UInt64, count: Int64): UInt64 {
    let tbl = FMT_DIGITS100_BYTES
    var v = value
    var p = endPos
    var rem = count
    unsafe {
        while (rem >= 2 && v > 0xFFFF_FFFFu64) {
            let q = v / 100u64
            let r = Int64(v - q * 100u64) << 1
            v = q
            p -= 2
            buf.setUnchecked(p, tbl.getUnchecked(r))
            buf.setUnchecked(p + 1, tbl.getUnchecked(r + 1))
            rem -= 2
        }
        if (v <= 0xFFFF_FFFFu64) {
            var v32 = UInt32(v)
            while (rem >= 2) {
                let q = v32 / 100u32
                let r = Int64(v32 - q * 100u32) << 1
                v32 = q
                p -= 2
                buf.setUnchecked(p, tbl.getUnchecked(r))
                buf.setUnchecked(p + 1, tbl.getUnchecked(r + 1))
                rem -= 2
            }
            if (rem == 1) {
                let q = v32 / 10u32
                buf.setUnchecked(p - 1, b'0' + UInt8(v32 - q * 10u32))
                v32 = q
            }
            return UInt64(v32)
        }
        if (rem == 1) {
            let q = v / 10u64
            buf.setUnchecked(p - 1, b'0' + UInt8(v - q * 10u64))
            v = q
        }
        return v
    }
}

@OverflowWrapping
private func formatIntFast(arg: UInt64, isSigned: Bool, fmt: String, typeName: String): String {
    let raw = unsafe { fmt.rawData() }
    let n = raw.size
    var idx = 0
    var flagByte: UInt8 = 0u8
    var width: Int64 = -1
    var precision: Int64 = -1
    var specByte: UInt8 = 0u8
    var valid = true
    unsafe {
        let c0 = raw.getUnchecked(0)
        if (c0 == b'-' || c0 == b'+' || c0 == b'#' || c0 == b'0') {
            flagByte = c0
            idx = 1
        }
        if (idx < n) {
            let cw = raw.getUnchecked(idx)
            if (cw >= b'1' && cw <= b'9') {
                var w: Int64 = 0
                while (idx < n) {
                    let ch = raw.getUnchecked(idx)
                    if (ch < b'0' || ch > b'9') {
                        break
                    }
                    let d = Int64(ch - b'0')
                    if (w > (Int64.Max - d) / 10) {
                        valid = false
                        break
                    }
                    w = w * 10 + d
                    idx += 1
                }
                width = w
            }
        }
        if (valid && idx < n && raw.getUnchecked(idx) == b'.') {
            idx += 1
            if (idx >= n) {
                valid = false
            } else {
                let cp0 = raw.getUnchecked(idx)
                if (cp0 < b'0' || cp0 > b'9') {
                    valid = false
                } else {
                    var p: Int64 = 0
                    while (idx < n) {
                        let ch = raw.getUnchecked(idx)
                        if (ch < b'0' || ch > b'9') {
                            break
                        }
                        let d = Int64(ch - b'0')
                        if (p > (Int64.Max - d) / 10) {
                            valid = false
                            break
                        }
                        p = p * 10 + d
                        idx += 1
                    }
                    precision = p
                }
            }
        }
        if (valid && idx < n) {
            let cs = raw.getUnchecked(idx)
            if (cs == b'b' || cs == b'B' || cs == b'o' || cs == b'O' || cs == b'x' || cs == b'X') {
                specByte = cs
                idx += 1
            }
        }
        if (idx != n) {
            valid = false
        }
    }
    if (!valid) {
        if (!Verify(fmt).verifyIntFormatArg()) {
            throw IllegalArgumentException(
                "Wrong format string '" + escapeControlCharacters(fmt) + "' for '" + typeName + "' type.")
        }
        let fs = parser(fmt)
        return fs.fmtInteger(arg, isSigned)
    }
    if (width > MAX_FORMAT_WIDTH) {
        throw IllegalArgumentException("Format width ${width} exceeds maximum allowed value ${MAX_FORMAT_WIDTH}.")
    }
    if (precision > MAX_FORMAT_WIDTH) {
        throw IllegalArgumentException(
            "Format precision ${precision} exceeds maximum allowed value ${MAX_FORMAT_WIDTH}.")
    }

    let negative = isSigned && Int64(arg) < 0
    let magnitude = if (negative) { 0u64 - arg } else { arg }
    let digitLen: Int64 = if (specByte == 0u8) {
        decDigitCount(magnitude)
    } else if (magnitude == 0u64) {
        1
    } else if (specByte == b'x' || specByte == b'X') {
        (64 - fmtClz64(magnitude) + 3) >> 2
    } else if (specByte == b'o' || specByte == b'O') {
        (64 - fmtClz64(magnitude) + 2) / 3
    } else {
        64 - fmtClz64(magnitude)
    }

    let signByte: UInt8 = if (negative) {
        b'-'
    } else if (flagByte == b'+') {
        b'+'
    } else {
        0u8
    }
    let hasPrefix = flagByte == b'#' && specByte != 0u8
    let extra = (if (signByte != 0u8) { 1 } else { 0 }) + (if (hasPrefix) { 2 } else { 0 })
    let minDigits = if (flagByte == b'0' && precision == -1) { width - extra } else { precision }
    let count = if (minDigits > digitLen) { minDigits } else { digitLen }
    if (count > Int64.Max - extra) {
        throw IllegalArgumentException(
            "Format precision ${precision} exceeds maximum allowed value ${MAX_FORMAT_WIDTH}.")
    }
    let body = count + extra
    let size = if (width > body) { width } else { body }

    let bytes = Array<Byte>(size, repeat: if (size == body) { b'0' } else { b' ' })
    var pos = if (flagByte == b'-') { 0 } else { size - body }
    unsafe {
        if (signByte != 0u8) {
            bytes.setUnchecked(pos, signByte)
            pos += 1
        }
        if (hasPrefix) {
            bytes.setUnchecked(pos, b'0')
            bytes.setUnchecked(pos + 1, specByte)
            pos += 2
        }
        let zeros = count - digitLen
        if (size != body) {
            for (z in 0..zeros) { bytes.setUnchecked(pos + z, b'0') }
        }
        pos += zeros
        let endPos = pos + digitLen
        if (specByte == 0u8) {
            writeDecDigitsBackwards(bytes, endPos, magnitude)
        } else if (specByte == b'x' || specByte == b'X') {
            let hexTbl = if (specByte == b'X') { FMT_HEX_UPPER_BYTES } else { FMT_HEX_LOWER_BYTES }
            var v = magnitude
            var p = endPos
            while (p > pos) {
                p -= 1
                bytes.setUnchecked(p, hexTbl.getUnchecked(Int64(v & 0xFu64)))
                v >>= 4
            }
        } else if (specByte == b'o' || specByte == b'O') {
            var v = magnitude
            var p = endPos
            while (p > pos) {
                p -= 1
                bytes.setUnchecked(p, b'0' + UInt8(v & 7u64))
                v >>= 3
            }
        } else {
            var v = magnitude
            var p = endPos
            while (p > pos) {
                p -= 1
                bytes.setUnchecked(p, b'0' + UInt8(v & 1u64))
                v >>= 1
            }
        }
    }
    return unsafe { String.withRawData(bytes) }
}

private func formatRuneFast(arg: Rune, fmt: String): String {
    let raw = unsafe { fmt.rawData() }
    let n = raw.size
    if (n == 0) {
        return "${arg}"
    }
    var idx = 0
    var leftAlign = false
    var width: Int64 = -1
    var valid = true
    unsafe {
        if (raw.getUnchecked(0) == b'-') {
            leftAlign = true
            idx = 1
        }
        if (idx < n) {
            let c = raw.getUnchecked(idx)
            if (c >= b'1' && c <= b'9') {
                var w: Int64 = 0
                while (idx < n) {
                    let ch = raw.getUnchecked(idx)
                    if (ch < b'0' || ch > b'9') {
                        valid = false
                        break
                    }
                    let d = Int64(ch - b'0')
                    if (w > (Int64.Max - d) / 10) {
                        valid = false
                        break
                    }
                    w = w * 10 + d
                    idx += 1
                }
                width = w
            } else {
                valid = false
            }
        }
    }
    if (!valid) {
        var format = escapeControlCharacters(fmt)
        if (!(Verify(fmt).verifyCharFormatArg())) {
            throw IllegalArgumentException("Wrong format string '" + format + "' for 'Rune' type.")
        }
        var fs = parser(format)
        return fs.fmtCharacter(arg)
    }
    if (width > MAX_FORMAT_WIDTH) {
        throw IllegalArgumentException("Format width ${width} exceeds maximum allowed value ${MAX_FORMAT_WIDTH}.")
    }
    let s = "${arg}"
    let sp = width - 1
    if (sp <= 0) {
        return s
    }
    let sRaw = unsafe { s.rawData() }
    let out = Array<Byte>(sRaw.size + sp, repeat: b' ')
    let dst = if (leftAlign) { 0 } else { sp }
    sRaw.copyTo(out, 0, dst, sRaw.size)
    return unsafe { String.withRawData(out) }
}

func finishFloatFormatFromBytes(
    valRaw: Array<UInt8>, valLen: Int64, negative: Bool, flagByte: UInt8, width: Int64): String {
    let hasLeadingMinus = valLen > 0 && valRaw[0] == b'-'
    let valStart = if (hasLeadingMinus) { 1 } else { 0 }
    let payloadLen = valLen - valStart
    let isNeg = negative || hasLeadingMinus
    let signByte: UInt8 = if (isNeg) {
        b'-'
    } else if (flagByte == b'+') {
        b'+'
    } else {
        0u8
    }
    let signLen = if (signByte != 0u8) { 1 } else { 0 }
    var zeroCount = 0
    if (flagByte == b'0') {
        let sp = width - payloadLen - (if (isNeg) { 1 } else { 0 })
        if (sp > 0) {
            zeroCount = sp
        }
    }
    let bodyLen = signLen + zeroCount + payloadLen
    let padSpaces = if (width > bodyLen) { width - bodyLen } else { 0 }
    let totalLen = bodyLen + padSpaces
    let arr = Array<UInt8>(totalLen, repeat: b' ')
    var pos = if (flagByte == b'-') { 0 } else { padSpaces }
    unsafe {
        if (signByte != 0u8) {
            arr.setUnchecked(pos, signByte)
            pos += 1
        }
        var z = 0
        while (z < zeroCount) {
            arr.setUnchecked(pos + z, b'0')
            z += 1
        }
        pos += zeroCount
    }
    valRaw.copyTo(arr, valStart, pos, payloadLen)
    return unsafe { String.withRawData(arr) }
}

@OverflowWrapping
private func formatFixedFromUInt64(
    rounded: UInt64, prec: Int64, negative: Bool, flagByte: UInt8, width: Int64): String {
    let signByte: UInt8 = if (negative) {
        b'-'
    } else if (flagByte == b'+') {
        b'+'
    } else {
        0u8
    }
    let signLen = if (signByte != 0u8) { 1 } else { 0 }
    let digitLen = decDigitCount(rounded)
    if (prec == 0) {
        var zeroCount = 0
        if (flagByte == b'0') {
            let sp = width - digitLen - (if (negative) { 1 } else { 0 })
            if (sp > 0) {
                zeroCount = sp
            }
        }
        let bodyLen = signLen + zeroCount + digitLen
        let padSpaces = if (width > bodyLen) { width - bodyLen } else { 0 }
        let out = Array<Byte>(bodyLen + padSpaces, repeat: b' ')
        var pos = if (flagByte == b'-') { 0 } else { padSpaces }
        unsafe {
            if (signByte != 0u8) {
                out.setUnchecked(pos, signByte)
                pos += 1
            }
            var z = 0
            while (z < zeroCount) {
                out.setUnchecked(pos + z, b'0')
                z += 1
            }
            pos += zeroCount
            writeDecDigitsBackwards(out, pos + digitLen, rounded)
        }
        return unsafe { String.withRawData(out) }
    }

    let wholeLen = if (digitLen > prec) { digitLen - prec } else { 1 }
    let valLen = wholeLen + 1 + prec
    var zeroCount = 0
    if (flagByte == b'0') {
        let sp = width - valLen - (if (negative) { 1 } else { 0 })
        if (sp > 0) {
            zeroCount = sp
        }
    }
    let bodyLen = signLen + zeroCount + valLen
    let padSpaces = if (width > bodyLen) { width - bodyLen } else { 0 }
    let out = Array<Byte>(bodyLen + padSpaces, repeat: b' ')
    var pos = if (flagByte == b'-') { 0 } else { padSpaces }
    unsafe {
        if (signByte != 0u8) {
            out.setUnchecked(pos, signByte)
            pos += 1
        }
        var z = 0
        while (z < zeroCount) {
            out.setUnchecked(pos + z, b'0')
            z += 1
        }
        pos += zeroCount
        let dot = pos + wholeLen
        let wholePart = writeFixedDecDigitsBackwards(out, dot + 1 + prec, rounded, prec)
        out.setUnchecked(dot, b'.')
        writeDecDigitsBackwards(out, dot, wholePart)
    }
    return unsafe { String.withRawData(out) }
}

// Exact fixed-point %f formatting for prec in 0..15 when the rounded value fits in UInt64.
// Returns "" when fallback to C formatter is needed.
@OverflowWrapping
private func tryFormatFixedFast(
    bits: UInt64, prec: Int64, negative: Bool, flagByte: UInt8, width: Int64): String {
    let exp = Int64((bits >> 52) & 0x7FFu64)
    if (exp == 0x7FF) {
        return ""
    }
    if (exp == 0) {
        // Zero or subnormal (|x| < 2^-1022 < 10^-307): always rounds to 0 for prec <= 15.
        return formatFixedFromUInt64(0u64, prec, negative, flagByte, width)
    }
    let m = (bits & 0x000F_FFFF_FFFF_FFFFu64) | (1u64 << 52)
    let shift = 1075 - exp - prec
    if (prec <= 4 && shift > 0) {
        let factor: UInt64 = match (prec) {
            case 0 => 1u64
            case 1 => 5u64
            case 2 => 25u64
            case 3 => 125u64
            case _ => 625u64
        }
        let scaled = m * factor
        var rounded = 0u64
        if (shift < 64) {
            rounded = scaled >> shift
            let half = 1u64 << (shift - 1)
            let rest = scaled & ((half << 1) - 1u64)
            if (rest > half || (rest == half && (rounded & 1u64) != 0u64)) {
                rounded += 1u64
            }
        }
        return formatFixedFromUInt64(rounded, prec, negative, flagByte, width)
    }
    let p5 = unsafe { FMT_POW5_U64.getUnchecked(prec) }
    let pHi: UInt64
    let pLo: UInt64
    if (prec <= 13) {
        // p5 <= 5^13 < 2^32, so only two 32x32->64 multiplies are needed
        let mLo = m & 0xFFFF_FFFFu64
        let mHi = m >> 32
        let tLo = mLo * p5
        let tHi = mHi * p5 + (tLo >> 32)
        pLo = (tHi << 32) | (tLo & 0xFFFF_FFFFu64)
        pHi = tHi >> 32
    } else {
        let (h, l) = fmtUmul128(m, p5)
        pHi = h
        pLo = l
    }
    var rounded: UInt64 = 0u64
    if (shift > 0) {
        if (shift >= 96) {
            rounded = 0u64
        } else if (shift > 64) {
            let k = shift - 64
            rounded = pHi >> k
            let halfHi = 1u64 << (k - 1)
            let remHi = pHi & ((1u64 << k) - 1u64)
            if (remHi > halfHi || (remHi == halfHi && (pLo != 0u64 || (rounded & 1u64) != 0u64))) {
                rounded += 1u64
            }
        } else if (shift == 64) {
            rounded = pHi
            if (pLo > 0x8000_0000_0000_0000u64 || (pLo == 0x8000_0000_0000_0000u64 && (rounded & 1u64) != 0u64)) {
                rounded += 1u64
            }
        } else {
            // 1 <= shift <= 63
            if (pHi >= (1u64 << shift)) {
                return ""
            }
            rounded = (pHi << (64 - shift)) | (pLo >> shift)
            let half = 1u64 << (shift - 1)
            let rem = pLo & ((1u64 << shift) - 1u64)
            if (rem > half || (rem == half && (rounded & 1u64) != 0u64)) {
                if (rounded == 0xFFFF_FFFF_FFFF_FFFFu64) {
                    return ""
                }
                rounded += 1u64
            }
        }
    } else if (shift == 0) {
        if (pHi != 0u64) {
            return ""
        }
        rounded = pLo
    } else {
        let lshift = -shift
        if (lshift >= 64 || pHi != 0u64 || (pLo >> (64 - lshift)) != 0u64) {
            return ""
        }
        rounded = pLo << lshift
    }
    return formatFixedFromUInt64(rounded, prec, negative, flagByte, width)
}

@OverflowWrapping
private func formatScientificFromDigits(
    digits: UInt64, nDigits: Int64, e10: Int64, expChar: UInt8,
    negative: Bool, flagByte: UInt8, width: Int64): String {
    let absExp = if (e10 < 0) { -e10 } else { e10 }
    let expDigits = if (absExp >= 100) { 3 } else { 2 }
    let hasDot = nDigits > 1
    let valLen = nDigits + (if (hasDot) { 1 } else { 0 }) + 2 + expDigits
    let signByte: UInt8 = if (negative) {
        b'-'
    } else if (flagByte == b'+') {
        b'+'
    } else {
        0u8
    }
    let signLen = if (signByte != 0u8) { 1 } else { 0 }
    var zeroCount = 0
    if (flagByte == b'0') {
        let sp = width - valLen - (if (negative) { 1 } else { 0 })
        if (sp > 0) {
            zeroCount = sp
        }
    }
    let bodyLen = signLen + zeroCount + valLen
    let padSpaces = if (width > bodyLen) { width - bodyLen } else { 0 }
    let out = Array<Byte>(bodyLen + padSpaces, repeat: b' ')
    var pos = if (flagByte == b'-') { 0 } else { padSpaces }
    let tbl = FMT_DIGITS100_BYTES
    unsafe {
        if (signByte != 0u8) {
            out.setUnchecked(pos, signByte)
            pos += 1
        }
        var z = 0
        while (z < zeroCount) {
            out.setUnchecked(pos + z, b'0')
            z += 1
        }
        pos += zeroCount
        if (hasDot) {
            let fracCount = nDigits - 1
            let lead = writeFixedDecDigitsBackwards(out, pos + 2 + fracCount, digits, fracCount)
            out.setUnchecked(pos, b'0' + UInt8(lead))
            out.setUnchecked(pos + 1, b'.')
            pos += 2 + fracCount
        } else {
            out.setUnchecked(pos, b'0' + UInt8(digits))
            pos += 1
        }
        out.setUnchecked(pos, expChar)
        out.setUnchecked(pos + 1, if (e10 < 0) { b'-' } else { b'+' })
        pos += 2
        if (expDigits == 3) {
            let h = absExp / 100
            let rem = (absExp - h * 100) << 1
            out.setUnchecked(pos, b'0' + UInt8(h))
            out.setUnchecked(pos + 1, tbl.getUnchecked(rem))
            out.setUnchecked(pos + 2, tbl.getUnchecked(rem + 1))
        } else {
            let rem = absExp << 1
            out.setUnchecked(pos, tbl.getUnchecked(rem))
            out.setUnchecked(pos + 1, tbl.getUnchecked(rem + 1))
        }
    }
    return unsafe { String.withRawData(out) }
}

@OverflowWrapping
private func formatGeneralFixedFromDigits(
    digits: UInt64, nDigits: Int64, e10: Int64,
    negative: Bool, flagByte: UInt8, width: Int64): String {
    let valLen: Int64 = if (e10 >= nDigits - 1) {
        e10 + 1
    } else if (e10 >= 0) {
        nDigits + 1
    } else {
        2 + (-e10 - 1) + nDigits
    }
    let signByte: UInt8 = if (negative) {
        b'-'
    } else if (flagByte == b'+') {
        b'+'
    } else {
        0u8
    }
    let signLen = if (signByte != 0u8) { 1 } else { 0 }
    var zeroCount = 0
    if (flagByte == b'0') {
        let sp = width - valLen - (if (negative) { 1 } else { 0 })
        if (sp > 0) {
            zeroCount = sp
        }
    }
    let bodyLen = signLen + zeroCount + valLen
    let padSpaces = if (width > bodyLen) { width - bodyLen } else { 0 }
    let out = Array<Byte>(bodyLen + padSpaces, repeat: b' ')
    var pos = if (flagByte == b'-') { 0 } else { padSpaces }
    unsafe {
        if (signByte != 0u8) {
            out.setUnchecked(pos, signByte)
            pos += 1
        }
        var z = 0
        while (z < zeroCount) {
            out.setUnchecked(pos + z, b'0')
            z += 1
        }
        pos += zeroCount
        if (e10 >= nDigits - 1) {
            writeDecDigitsBackwards(out, pos + nDigits, digits)
            let trail = e10 - (nDigits - 1)
            var t = 0
            while (t < trail) {
                out.setUnchecked(pos + nDigits + t, b'0')
                t += 1
            }
        } else if (e10 >= 0) {
            let intCount = e10 + 1
            let fracCount = nDigits - intCount
            let intPart = writeFixedDecDigitsBackwards(out, pos + intCount + 1 + fracCount, digits, fracCount)
            out.setUnchecked(pos + intCount, b'.')
            writeDecDigitsBackwards(out, pos + intCount, intPart)
        } else {
            out.setUnchecked(pos, b'0')
            out.setUnchecked(pos + 1, b'.')
            let leadZeros = -e10 - 1
            var lz = 0
            while (lz < leadZeros) {
                out.setUnchecked(pos + 2 + lz, b'0')
                lz += 1
            }
            let _ = writeFixedDecDigitsBackwards(out, pos + 2 + leadZeros + nDigits, digits, nDigits)
        }
    }
    return unsafe { String.withRawData(out) }
}

@OverflowWrapping
private func scaleSigPow5(m64: UInt64, e2: Int64, q: Int64): (Bool, UInt64, UInt64, UInt64, Int64) {
    if (q < FLOAT_POW5_MIN_EXP || q > FLOAT_POW5_MAX_EXP) {
        return (false, 0u64, 0u64, 0u64, 0)
    }
    let b5 = (152170 * q) >> 16
    let s = 10 - (e2 + q + b5)
    if (s < 1 || s > 63) {
        return (false, 0u64, 0u64, 0u64, 0)
    }
    let idx = q - FLOAT_POW5_MIN_EXP
    let hi = unsafe { FLOAT_POW5_HI.getUnchecked(idx) }
    let lo = unsafe { FLOAT_POW5_LO.getUnchecked(idx) }
    var (u, l) = fmtUmul128(m64, hi)
    if (lo != 0u64) {
        let (mid, _) = fmtUmul128(m64, lo)
        l = l + mid
        if (l < mid) {
            u += 1u64
        }
    }
    let qInt = u >> s
    let rem = u & ((1u64 << s) - 1u64)
    return (true, qInt, rem, l, s)
}

@OverflowWrapping
private func tryFormatSciOrGenFast(
    bits: UInt64, prec: Int64, specByte: UInt8, negative: Bool, flagByte: UInt8, width: Int64): String {
    let isGen = specByte == b'g' || specByte == b'G'
    let expChar: UInt8 = if (specByte == b'E' || specByte == b'G') { b'E' } else { b'e' }
    let sigDigits = if (isGen) {
        if (prec == 0) { 1 } else { prec }
    } else {
        prec + 1
    }
    if (sigDigits > 16) {
        return ""
    }
    let exp = Int64((bits >> 52) & 0x7FFu64)
    if (exp == 0x7FF) {
        return ""
    }
    if (exp == 0) {
        if ((bits & 0x000F_FFFF_FFFF_FFFFu64) != 0u64) {
            // Subnormal: defer to C fallback
            return ""
        }
        // Exact +0.0 / -0.0
        if (isGen) {
            return formatFixedFromUInt64(0u64, 0, negative, flagByte, width)
        }
        return formatScientificFromDigits(0u64, sigDigits, 0, expChar, negative, flagByte, width)
    }

    let m = (bits & 0x000F_FFFF_FFFF_FFFFu64) | (1u64 << 52)
    let m64 = m << 11
    let e2 = exp - 1075
    var e10 = ((exp - 1023) * 1262611) >> 22
    let limitHi = unsafe { FMT_POW10_U64.getUnchecked(sigDigits) }
    let limitLo = unsafe { FMT_POW10_U64.getUnchecked(sigDigits - 1) }

    var q = (sigDigits - 1) - e10
    var (ok, qInt, rem, l, s) = scaleSigPow5(m64, e2, q)
    if (!ok) {
        return ""
    }
    let isExactPow5Init = (q >= 0 && q <= 27)
    let remMaskInit = (1u64 << s) - 1u64
    if (!isExactPow5Init && rem == remMaskInit && l >= 0xFFFF_FFFF_FFFF_FFFEu64) {
        return ""
    }
    if (qInt >= limitHi) {
        e10 += 1
        q -= 1
        let (ok2, qInt2, rem2, l2, s2) = scaleSigPow5(m64, e2, q)
        if (!ok2) {
            return ""
        }
        qInt = qInt2
        rem = rem2
        l = l2
        s = s2
    } else if (qInt < limitLo) {
        e10 -= 1
        q += 1
        let (ok2, qInt2, rem2, l2, s2) = scaleSigPow5(m64, e2, q)
        if (!ok2) {
            return ""
        }
        qInt = qInt2
        rem = rem2
        l = l2
        s = s2
    }
    if (qInt < limitLo || qInt >= limitHi) {
        return ""
    }

    let half = 1u64 << (s - 1)
    let remMask = (1u64 << s) - 1u64
    var rounded = qInt
    if (q >= 0 && q <= 27) {
        if (rem > half || (rem == half && (l != 0u64 || (rounded & 1u64) != 0u64))) {
            rounded += 1u64
        }
    } else {
        if ((rem == half && l <= 1u64) ||
            (rem == half - 1u64 && l >= 0xFFFF_FFFF_FFFF_FFFEu64) ||
            (rem == remMask && l >= 0xFFFF_FFFF_FFFF_FFFEu64)) {
            return ""
        }
        if (rem > half || (rem == half && l >= 2u64)) {
            rounded += 1u64
        }
    }
    if (rounded >= limitHi) {
        rounded = limitLo
        e10 += 1
    }

    if (isGen) {
        var d = rounded
        var nDigits = sigDigits
        while (nDigits > 1) {
            let next = d / 10u64
            if (d - next * 10u64 != 0u64) {
                break
            }
            d = next
            nDigits -= 1
        }
        if (e10 < -4 || e10 >= sigDigits) {
            return formatScientificFromDigits(d, nDigits, e10, expChar, negative, flagByte, width)
        }
        return formatGeneralFixedFromDigits(d, nDigits, e10, negative, flagByte, width)
    }
    return formatScientificFromDigits(rounded, sigDigits, e10, expChar, negative, flagByte, width)
}

private func formatFloat64CFallback(
    arg: Float64, negativeInit: Bool, flagByte: UInt8, width: Int64, prec: Int64, specByte: UInt8, isNaN: Bool): String {
    var negative = negativeInit
    let u = if (negative) { -arg } else { arg }
    if (specByte == b'f' && prec == 6 && !isNaN) {
        let valStr = u.toString()
        let valRaw = unsafe { valStr.rawData() }
        let valLen = valRaw.size
        if (negative && valLen > 0 && valRaw[0] == b'-') {
            negative = false
        }
        return finishFloatFormatFromBytes(valRaw, valLen, negative, flagByte, width)
    }
    var stackBuf: VArray<UInt8, $1024> = VArray<UInt8, $1024>(repeat: 0u8)
    let valLen = unsafe { CJ_FORMAT_Float64ToBuf(u, specByte, Int32(prec), inout stackBuf, 1024) }
    if (valLen <= 0) {
        throw IllegalMemoryException("Failed to allocate memory.")
    }
    if (valLen >= 1024) {
        let heapBuf = Array<UInt8>(valLen + 1, repeat: 0u8)
        let heapLen = unsafe {
            let h = acquireArrayRawData(heapBuf)
            let n = CJ_FORMAT_Float64ToBuf(u, specByte, Int32(prec), h.pointer, heapBuf.size)
            releaseArrayRawData(h)
            n
        }
        if (heapLen <= 0 || heapLen >= heapBuf.size) {
            throw IllegalMemoryException("Failed to allocate memory.")
        }
        if (negative && heapBuf[0] == b'-') {
            negative = false
        }
        return finishFloatFormatFromBytes(heapBuf, heapLen, negative, flagByte, width)
    }
    let hasLeadingMinus = stackBuf[0] == b'-'
    let valStart = if (hasLeadingMinus) { 1 } else { 0 }
    let payloadLen = valLen - valStart
    let isNeg = negative || hasLeadingMinus
    let signByte: UInt8 = if (isNeg) {
        b'-'
    } else if (flagByte == b'+') {
        b'+'
    } else {
        0u8
    }
    let signLen = if (signByte != 0u8) { 1 } else { 0 }
    var zeroCount = 0
    if (flagByte == b'0') {
        let sp = width - payloadLen - (if (isNeg) { 1 } else { 0 })
        if (sp > 0) {
            zeroCount = sp
        }
    }
    let bodyLen = signLen + zeroCount + payloadLen
    let padSpaces = if (width > bodyLen) { width - bodyLen } else { 0 }
    let totalLen = bodyLen + padSpaces
    let arr = Array<UInt8>(totalLen, repeat: b' ')
    var pos = if (flagByte == b'-') { 0 } else { padSpaces }
    unsafe {
        if (signByte != 0u8) {
            arr.setUnchecked(pos, signByte)
            pos += 1
        }
        var z = 0
        while (z < zeroCount) {
            arr.setUnchecked(pos + z, b'0')
            z += 1
        }
        pos += zeroCount
        var i = 0
        while (i < payloadLen) {
            arr.setUnchecked(pos + i, stackBuf[valStart + i])
            i += 1
        }
    }
    return unsafe { String.withRawData(arr) }
}

private func formatFloat64Slow(arg: Float64, fmt: String): String {
    var format = escapeControlCharacters(fmt)
    if (!(Verify(fmt).verifyFloatFormatArg())) {
        throw IllegalArgumentException("Wrong format string '" + format + "' for 'float' type.")
    }
    var fs = parser(format)
    return fs.fmtFloat(arg)
}

@OverflowWrapping
private func formatFixedSmall(bits: UInt64, shift: Int64, prec: Int64, negative: Bool, flag: Byte, width: Int64): String {
    let factor: UInt64 = match (prec) {
        case 0 => 1u64
        case 1 => 5u64
        case 2 => 25u64
        case 3 => 125u64
        case _ => 625u64
    }
    let scaled = ((bits & 0x000f_ffff_ffff_ffffu64) | (1u64 << 52)) * factor
    var rounded = 0u64
    if (shift < 64) {
        rounded = scaled >> shift
        let half = 1u64 << (shift - 1)
        let rest = scaled & ((half << 1) - 1u64)
        if (rest > half || (rest == half && (rounded & 1u64) != 0u64)) {
            rounded += 1u64
        }
    }
    let digits = rounded.toString()
    let raw = unsafe { digits.rawData() }
    if (prec == 0) {
        if (!negative && flag != b'+' && width <= raw.size) {
            return digits
        }
        return finishFloatFormatFromBytes(raw, raw.size, negative, flag, width)
    }
    let whole = if (raw.size > prec) { raw.size - prec } else { 1 }
    let sign = negative || flag == b'+'
    let body = whole + 1 + prec + (if (sign) { 1 } else { 0 })
    let size = if (width > body) { width } else { body }
    let out = Array<Byte>(size, repeat: b' ')
    let start = if (flag == b'-') { 0 } else { size - body }
    let dot = start + body - prec - 1
    var pos = if (flag == b'0') { 0 } else { start }
    if (sign) {
        unsafe { out.setUnchecked(pos, if (negative) { b'-' } else { b'+' }) }
        pos += 1
    }
    if (flag == b'0' || raw.size <= prec) {
        var z = pos
        while (z < dot) {
            unsafe { out.setUnchecked(z, b'0') }
            z += 1
        }
    }
    unsafe { out.setUnchecked(dot, b'.') }
    if (raw.size > prec) {
        raw.copyTo(out, 0, dot - whole, whole)
        raw.copyTo(out, whole, dot + 1, prec)
    } else {
        let lead = prec - raw.size
        var z = 0
        while (z < lead) {
            unsafe { out.setUnchecked(dot + 1 + z, b'0') }
            z += 1
        }
        raw.copyTo(out, 0, dot + 1 + lead, raw.size)
    }
    return unsafe { String.withRawData(out) }
}

func formatFloat64Fast(arg: Float64, flagByte: UInt8, width: Int64, prec: Int64, specByte: UInt8, isNaN: Bool): String {
    let bits = arg.toBits()
    var negative = ((bits >> 63) != 0u64) && !isNaN
    if (!isNaN) {
        if (specByte == b'f') {
            if (prec == 6) {
                let u = if (negative) { -arg } else { arg }
                let valStr = u.toString()
                let valRaw = unsafe { valStr.rawData() }
                let valLen = valRaw.size
                if (negative && valLen > 0 && valRaw[0] == b'-') {
                    negative = false
                }
                return finishFloatFormatFromBytes(valRaw, valLen, negative, flagByte, width)
            }
            if (prec <= 4) {
                let shift = 1075 - Int64((bits >> 52) & 0x7ffu64) - prec
                if (shift > 0) {
                    return formatFixedSmall(bits, shift, prec, negative, flagByte, width)
                }
            }
            if (prec <= 15) {
                let res = tryFormatFixedFast(bits, prec, negative, flagByte, width)
                if (!res.isEmpty()) {
                    return res
                }
            }
        } else if (prec <= 15) {
            let res = tryFormatSciOrGenFast(bits, prec, specByte, negative, flagByte, width)
            if (!res.isEmpty()) {
                return res
            }
        }
    }
    return formatFloat64CFallback(arg, negative, flagByte, width, prec, specByte, isNaN)
}
