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
 * This file defines FormatStyle related classes.
 */

package std.time

public class DateTimeFormat {
    public static const RFC1123: String = "www, dd MMM yyyy HH:mm:ss z"
    public static const RFC3339: String = "yyyy-MM-ddTHH:mm:ssOOOO"
    public static const RFC822: String = "ww dd MMM yy HH:mm:ss z"
    public static const RFC850: String = "wwww, dd-MMM-yy HH:mm:ss z"
    let rawString: String

    init(formatString: String) {
        rawString = formatString
        validateFormat(formatString)
    }

    @Deprecated["Use member function `init(formatString: String)` instead."]
    public static func of(format: String): DateTimeFormat {
        return DateTimeFormat(format)
    }

    @Deprecated["The prop is deprecated, no substitutions."]
    public prop format: String {
        get() {
            rawString
        }
    }
}

enum Text {
    TxtMonth | TxtDayOfWeek | TxtEra
}

enum Numeric {
    NumDay | NumDayOfYear | NumWeekOfYear | NumHour12 | NumHour24 | NumMinute | NumSecond
}

enum FormatType {
    | FormatYear(Int64) // y
    | FormatISOYear(Int64) // Y
    | FormatMonth(Int64) // M
    | FormatDayOfMonth(Int64) // d
    | FormatHourIn24(Int64) // H
    | FormatHourIn12(Int64) // h
    | FormatMinute(Int64) // m
    | FormatSecond(Int64) // s
    | FormatSecondFraction(Int64) // S
    | FormatOffset(Int64) // O
    | FormatZoneInfo(Int64) // z
    | FormatGMTOffset(Int64) // Z
    | FormatDayOfYear(Int64) // D
    | FormatAmPm(Int64) // a
    | FormatDayOfWeek(Int64) // w
    | FormatISOWeek(Int64) // W
    | FormatEra(Int64) // G
    | Separator(Rune)

    /**
     * Check whether the length is correct.
     *
     * @throws IllegalArgumentException if the number of character is invalid
     */
    func checkLength(): Unit {
        match (this) {
            case FormatYear(length) => checkFormatLength(length, 9, r'y')
            case FormatISOYear(length) => checkFormatLength(length, 9, r'Y')
            case FormatMonth(length) => checkFormatLength(length, 4, r'M')
            case FormatDayOfMonth(length) => checkFormatLength(length, 2, r'd')
            case FormatHourIn24(length) => checkFormatLength(length, 2, r'H')
            case FormatHourIn12(length) => checkFormatLength(length, 2, r'h')
            case FormatMinute(length) => checkFormatLength(length, 2, r'm')
            case FormatSecond(length) => checkFormatLength(length, 2, r's')
            case FormatSecondFraction(length) => checkFormatLength(length, 3, r'S')
            case FormatOffset(length) => checkFormatLength(length, 4, r'O')
            case FormatZoneInfo(length) => checkFormatLength(length, 4, r'z')
            case FormatGMTOffset(length) => checkFormatLength(length, 4, r'Z')
            case FormatDayOfYear(length) => checkFormatLength(length, 2, r'D')
            case FormatAmPm(length) => checkFormatLength(length, 1, r'a')
            case FormatDayOfWeek(length) => checkFormatLength(length, 4, r'w')
            case FormatISOWeek(length) => checkFormatLength(length, 2, r'W')
            case FormatEra(length) => checkFormatLength(length, 3, r'G')
            case _ => ()
        }
    }

    func checkFormatLength(length: Int64, maxLen: Int64, r: Rune): Unit {
        if (length > maxLen) {
            throw IllegalArgumentException("Invalid format string: character '${r}' exceeds maximum length ${maxLen}.")
        }
    }
}

func validateFormat(format: String): Unit {
    var index = 0
    while (index < format.size) {
        let (next, token) = parseFormat(format, index)
        token.checkLength()
        index = next
    }
}

// Format letters are ASCII. Decode only non-ASCII literals and advance by
// their UTF-8 width so the scan never splits a separator.
func parseFormat(layout: String, index: Int64): (Int64, FormatType) {
    let first = layout[index]
    if (first >= 128) {
        let (literal, width) = Rune.fromUtf8(unsafe { layout.rawData() }, index)
        return (index + width, Separator(literal))
    }
    let c = Rune(first)
    if (!c.isAsciiLetter()) {
        return (index + 1, Separator(c))
    }
    var end = index + 1
    // The longest token is nine bytes. Ten suffice to reject it. This
    // also keeps a run of repeated literal letters linear.
    while (end < layout.size && end - index < 10 && layout[end] == first) {
        end++
    }
    let length = end - index
    match (c) {
        case r'y' => return (end, FormatYear(length))
        case r'Y' => return (end, FormatISOYear(length))
        case r'M' => return (end, FormatMonth(length))
        case r'd' => return (end, FormatDayOfMonth(length))
        case r'H' => return (end, FormatHourIn24(length))
        case r'h' => return (end, FormatHourIn12(length))
        case r'm' => return (end, FormatMinute(length))
        case r's' => return (end, FormatSecond(length))
        case r'S' => return (end, FormatSecondFraction(length))
        case r'O' => return (end, FormatOffset(length))
        case r'z' => return (end, FormatZoneInfo(length))
        case r'Z' => return (end, FormatGMTOffset(length))
        case r'a' => return (end, FormatAmPm(length))
        case r'D' => return (end, FormatDayOfYear(length))
        case r'w' => return (end, FormatDayOfWeek(length))
        case r'W' => return (end, FormatISOWeek(length))
        case r'G' => return (end, FormatEra(length))
        case _ => return (index + 1, Separator(c))
    }
}

private const DIGIT_PAIRS = "0001020304050607080910111213141516171819202122232425262728293031323334353637383940414243444546474849" +
    "5051525354555657585960616263646566676869707172737475767778798081828384858687888990919293949596979899"

// Only the formatter owns these bytes. Every write appends ASCII, a complete
// separator rune, or an existing UTF-8 string.
struct DateBuffer {
    var bytes: Array<Byte>
    var pos = 0

    init(capacity: Int64) {
        bytes = Array<Byte>(capacity, repeat: 0)
    }

    mut func ensure(count: Int64) {
        if (count > bytes.size - pos) {
            let next = Array<Byte>(max(bytes.size * 2, pos + count), repeat: 0)
            bytes.copyTo(next, 0, 0, pos)
            bytes = next
        }
    }

    mut func append(text: String) {
        ensure(text.size)
        unsafe { text.rawData() }.copyTo(bytes, 0, pos, text.size)
        pos += text.size
    }

    mut func put(b: Byte) {
        ensure(1)
        bytes[pos] = b
        pos++
    }

    mut func pair(n: Int64) {
        ensure(2)
        bytes[pos] = DIGIT_PAIRS[n * 2]
        bytes[pos + 1] = DIGIT_PAIRS[n * 2 + 1]
        pos += 2
    }

    // Non-negative fields with a minimum width, including extended years.
    mut func number(n: Int64, width: Int64) {
        if (n < 100 && width <= 2) {
            if (n < 10 && width == 1) {
                put(b'0' + Byte(n))
            } else {
                pair(n)
            }
            return
        }
        var len = width
        var x = n
        var digits = 1
        while (x >= 100) {
            digits += 2
            x /= 100
        }
        if (x >= 10) { digits++ }
        if (digits > len) { len = digits }
        ensure(len)
        var i = pos + len
        x = n
        while (i - pos >= 2) {
            let idx = x % 100 * 2
            bytes[i - 2] = DIGIT_PAIRS[idx]
            bytes[i - 1] = DIGIT_PAIRS[idx + 1]
            x /= 100
            i -= 2
        }
        if (i > pos) { bytes[pos] = b'0' + Byte(x) }
        pos += len
    }

    mut func year(value: Int64, width: Int64) {
        let y = if (value < 0) { -value } else { value }
        if (width == 2 && y >= 1969 && y <= 2068) {
            // The legacy two-digit year token omits leading zeroes and the sign here.
            number(y % 100, 1)
            return
        }
        if (value < 0) { put(b'-') }
        if (width == 4 && y < 10000) {
            pair(y / 100)
            pair(y % 100)
        } else {
            number(y, if (width == 2) { 4 } else { width })
        }
    }

    mut func clock(sec: Int64) {
        pair(sec % SECS_PER_DAY / SECS_PER_HOUR)
        put(b':')
        pair(sec % SECS_PER_HOUR / 60)
        put(b':')
        pair(sec % 60)
    }

    mut func offset(value: Int64, width: Int64, gmt: Bool) {
        if (gmt) {
            append("GMT")
        } else if (value == 0 && width == 4) {
            put(b'Z')
            return
        }
        put(if (value < 0) { b'-' } else { b'+' })
        let seconds = if (value < 0) { -value } else { value }
        number(seconds / 3600, if (gmt && width == 1 && seconds % 3600 == 0) { 1 } else { 2 })
        if (width >= 2) {
            put(b':')
            pair(seconds % 3600 / 60)
        }
        if (width == 3 || (width == 4 && seconds % 60 != 0)) {
            put(b':')
            pair(seconds % 60)
        }
    }

    func finish(): String {
        unsafe { String.withRawData(bytes[..pos]) }
    }
}
