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
        if (!Verify(fmt).verifyIntFormatArg()) {
            throw IllegalArgumentException("Wrong format string '" + escapeControlCharacters(fmt) + "' for 'Int' type.")
        }
        let fs = parser(fmt)
        return fs.fmtInteger(UInt64(this), signed)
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
        if (!Verify(fmt).verifyIntFormatArg()) {
            throw IllegalArgumentException("Wrong format string '" + escapeControlCharacters(fmt) + "' for 'UInt' type.")
        }
        let fs = parser(fmt)
        return fs.fmtInteger(UInt64(this), unsigned)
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
            var format = escapeControlCharacters(fmt)
            if (!(Verify(fmt).verifyFloatFormatArg())) {
                throw IllegalArgumentException("Wrong format string '" + format + "' for 'float' type.")
            }
            var fs = parser(format)
            return fs.fmtFloat(this)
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
        var format = escapeControlCharacters(fmt)
        if (!(Verify(fmt).verifyCharFormatArg())) {
            throw IllegalArgumentException("Wrong format string '" + format + "' for 'Rune' type.")
        }
        var fs = parser(format)
        return fs.fmtCharacter(this)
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
    var tmp = ""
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
        tmp = tmp + val
    }
    return tmp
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
        var prefix = ""
        var len = val.size
        if ((flags == Flags.Plus) && !negative) {
            prefix = "+"
        }
        if (flags == Flags.Zero) {
            var sp = 0
            if (negative) {
                sp = width - len - 1
            } else {
                sp = width - len
            }
            var tmp = ""
            if (sp > 0) {
                for (_ in 0..sp) {
                    tmp = tmp + "0"
                }
                prefix = tmp
            }
        }
        val = prefix + val
        if (negative) {
            val = "-" + val
        }
        val = writePadding(val)
        return val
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
        var sCharArray = s.toRuneArray()
        var result = ""
        var pad = (flags == Flags.Minus)
        var sp = width - sCharArray.size
        if (sp > 0) {
            var arr = Array<Rune>(sp, repeat: r' ')
            var padString = String(arr)
            if (!pad) {
                result = padString + s
            } else {
                result = s + padString
            }
        } else {
            result = s
        }
        return result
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

func finishFloatFormatFromBytes(
    valRaw: Array<UInt8>, valLen: Int64, negative: Bool, flagByte: UInt8, width: Int64): String {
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
    let totalLen = bodyLen + padSpaces
    let arr = Array<UInt8>(totalLen, repeat: b' ')
    var pos = if (flagByte == b'-') { 0 } else { padSpaces }
    if (signByte != 0u8) {
        arr[pos] = signByte
        pos += 1
    }
    for (i in 0..zeroCount) {
        arr[pos + i] = b'0'
    }
    pos += zeroCount
    valRaw.copyTo(arr, 0, pos, valLen)
    return unsafe { String.withRawData(arr) }
}

// For p <= 4 the 53-bit significand times 5^p fits in a UInt64.
// Shifting by 1075 - exponent - p then rounds the exact scaled value once.
@OverflowWrapping
private func formatFixed(bits: UInt64, shift: Int64, prec: Int64, negative: Bool, flag: Byte, width: Int64): String {
    let factor: UInt64 = match (prec) {
        case 0 => 1
        case 1 => 5
        case 2 => 25
        case 3 => 125
        case _ => 625
    }
    let scaled = ((bits & 0x000f_ffff_ffff_ffffu64) | (1u64 << 52)) * factor
    var rounded = 0u64
    if (shift < 64) {
        rounded = scaled >> shift
        let half = 1u64 << (shift - 1)
        let rest = scaled & ((half << 1) - 1u64)
        if (rest > half || (rest == half && (rounded & 1u64) != 0u64)) {
            rounded++
        }
    }
    let digits = rounded.toString()
    let raw = unsafe { digits.rawData() }
    if (prec == 0) {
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
        out[pos] = if (negative) { b'-' } else { b'+' }
        pos++
    }
    out.slice(pos, dot - pos).fill(b'0')
    out[dot] = b'.'
    if (raw.size > prec) {
        raw.copyTo(out, 0, dot - whole, whole)
        raw.copyTo(out, whole, dot + 1, prec)
    } else {
        out.slice(dot + 1, prec - raw.size).fill(b'0')
        raw.copyTo(out, 0, dot + 1 + prec - raw.size, raw.size)
    }
    return unsafe { String.withRawData(out) }
}

func formatFloat64Fast(arg: Float64, flagByte: UInt8, width: Int64, prec: Int64, specByte: UInt8, isNaN: Bool): String {
    let bits = arg.toBits()
    var negative = ((bits >> 63) != 0u64) && !isNaN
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
    if (specByte == b'f' && prec <= 4) {
        let shift = 1075 - Int64((bits >> 52) & 0x7ffu64) - prec
        if (shift > 0) {
            return formatFixed(bits, shift, prec, negative, flagByte, width)
        }
    }
    var stackBuf: VArray<UInt8, $512> = VArray<UInt8, $512>(repeat: 0u8)
    let valLen = unsafe { CJ_FORMAT_Float64ToBuf(u, specByte, Int32(prec), inout stackBuf, 512) }
    if (valLen <= 0 || valLen >= 512) {
        throw IllegalMemoryException("Failed to allocate memory.")
    }
    if (negative && stackBuf[0] == b'-') {
        negative = false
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
    let totalLen = bodyLen + padSpaces
    let arr = Array<UInt8>(totalLen, repeat: b' ')
    var pos = if (flagByte == b'-') { 0 } else { padSpaces }
    if (signByte != 0u8) {
        arr[pos] = signByte
        pos += 1
    }
    for (i in 0..zeroCount) {
        arr[pos + i] = b'0'
    }
    pos += zeroCount
    for (i in 0..valLen) {
        arr[pos + i] = stackBuf[i]
    }
    return unsafe { String.withRawData(arr) }
}
