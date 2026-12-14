import std.collection.*
import std.convert.*

var failures: Int64 = 0

func check(cond: Bool, msg: String): Unit {
    if (!cond) {
        println("FAIL: ${msg}")
        failures++
    }
}

func checkEq<T>(actual: T, expected: T, msg: String): Unit where T <: Equatable<T> & ToString {
    if (actual != expected) {
        println("FAIL: ${msg}: expected='${expected}', actual='${actual}'")
        failures++
    }
}

func checkThrowsIAE(msg: String, expectedSubstr: String, f: () -> Unit): Unit {
    try {
        f()
        println("FAIL: ${msg}: expected IllegalArgumentException('${expectedSubstr}'), but succeeded")
        failures++
    } catch (e: IllegalArgumentException) {
        if (!e.message.contains(expectedSubstr)) {
            println("FAIL: ${msg}: unexpected IAE message '${e.message}', expected '${expectedSubstr}'")
            failures++
        }
    } catch (e: Exception) {
        println("FAIL: ${msg}: unexpected exception type: ${e}")
        failures++
    }
}

func checkThrowsOOB(msg: String, f: () -> Unit): Unit {
    try {
        f()
        println("FAIL: ${msg}: expected IndexOutOfBoundsException, but succeeded")
        failures++
    } catch (_: IndexOutOfBoundsException) {
        // ok
    } catch (e: Exception) {
        println("FAIL: ${msg}: unexpected exception type: ${e}")
        failures++
    }
}

func refIntToDecimal(v: Int64): String {
    if (v == 0) {
        return "0"
    }
    if (v == Int64.Min) {
        return "-9223372036854775808"
    }
    var neg = false
    var x = v
    if (x < 0) {
        neg = true
        x = -x
    }
    let digits = ArrayList<Byte>()
    while (x > 0) {
        digits.add(b'0' + UInt8(x % 10))
        x /= 10
    }
    if (neg) {
        digits.add(b'-')
    }
    let n = digits.size
    let arr = Array<Byte>(n, repeat: 0)
    for (i in 0..n) {
        arr[i] = digits[n - 1 - i]
    }
    return unsafe { String.fromUtf8Unchecked(arr) }
}

func refUIntToDecimal(v: UInt64): String {
    if (v == 0u64) {
        return "0"
    }
    var x = v
    let digits = ArrayList<Byte>()
    while (x > 0u64) {
        digits.add(b'0' + UInt8(x % 10u64))
        x /= 10u64
    }
    let n = digits.size
    let arr = Array<Byte>(n, repeat: 0)
    for (i in 0..n) {
        arr[i] = digits[n - 1 - i]
    }
    return unsafe { String.fromUtf8Unchecked(arr) }
}

func testToStringAndStringBuilder(): Unit {
    // Exhaustive Int8 (-128..127)
    var i8 = Int8.Min
    while (true) {
        let expected = refIntToDecimal(Int64(i8))
        checkEq(i8.toString(), expected, "Int8.toString(${expected})")
        let sb = StringBuilder()
        sb.append(i8)
        checkEq(sb.toString(), expected, "SB.append(Int8 ${expected})")
        if (i8 == Int8.Max) {
            break
        }
        i8++
    }

    // Exhaustive UInt8 (0..255)
    var u8 = UInt8.Min
    while (true) {
        let expected = refUIntToDecimal(UInt64(u8))
        checkEq(u8.toString(), expected, "UInt8.toString(${expected})")
        let sb = StringBuilder()
        sb.append(u8)
        checkEq(sb.toString(), expected, "SB.append(UInt8 ${expected})")
        if (u8 == UInt8.Max) {
            break
        }
        u8++
    }

    // Int16 / UInt16 boundaries
    let i16Cases: Array<Int16> = [Int16.Min, -32767i16, -10000i16, -9999i16, -1000i16, -999i16, -100i16, -99i16, -10i16, -9i16, -1i16, 0i16, 1i16, 9i16, 10i16, 99i16, 100i16, 999i16, 1000i16, 9999i16, 10000i16, 32766i16, Int16.Max]
    for (v in i16Cases) {
        let expected = refIntToDecimal(Int64(v))
        checkEq(v.toString(), expected, "Int16.toString(${expected})")
        let sb = StringBuilder()
        sb.append(v)
        checkEq(sb.toString(), expected, "SB.append(Int16 ${expected})")
    }

    let u16Cases: Array<UInt16> = [0u16, 1u16, 9u16, 10u16, 99u16, 100u16, 999u16, 1000u16, 9999u16, 10000u16, 65534u16, UInt16.Max]
    for (v in u16Cases) {
        let expected = refUIntToDecimal(UInt64(v))
        checkEq(v.toString(), expected, "UInt16.toString(${expected})")
        let sb = StringBuilder()
        sb.append(v)
        checkEq(sb.toString(), expected, "SB.append(UInt16 ${expected})")
    }

    // Int32 / UInt32 boundaries & every power of 10
    let i32Cases: Array<Int32> = [
        Int32.Min, -2147483647i32, -1000000000i32, -999999999i32, -100000000i32, -99999999i32,
        -10000000i32, -9999999i32, -1000000i32, -999999i32, -100000i32, -99999i32,
        -10000i32, -9999i32, -1000i32, -999i32, -100i32, -99i32, -10i32, -9i32, -1i32,
        0i32, 1i32, 9i32, 10i32, 99i32, 100i32, 999i32, 1000i32, 9999i32, 10000i32,
        99999i32, 100000i32, 999999i32, 1000000i32, 9999999i32, 10000000i32,
        99999999i32, 100000000i32, 999999999i32, 1000000000i32, 2147483646i32, Int32.Max
    ]
    for (v in i32Cases) {
        let expected = refIntToDecimal(Int64(v))
        checkEq(v.toString(), expected, "Int32.toString(${expected})")
        let sb = StringBuilder()
        sb.append(v)
        checkEq(sb.toString(), expected, "SB.append(Int32 ${expected})")
    }

    let u32Cases: Array<UInt32> = [
        0u32, 1u32, 9u32, 10u32, 99u32, 100u32, 999u32, 1000u32, 9999u32, 10000u32,
        99999u32, 100000u32, 999999u32, 1000000u32, 9999999u32, 10000000u32,
        99999999u32, 100000000u32, 999999999u32, 1000000000u32, 4294967294u32, UInt32.Max
    ]
    for (v in u32Cases) {
        let expected = refUIntToDecimal(UInt64(v))
        checkEq(v.toString(), expected, "UInt32.toString(${expected})")
        let sb = StringBuilder()
        sb.append(v)
        checkEq(sb.toString(), expected, "SB.append(UInt32 ${expected})")
    }

    // Int64 / UInt64 / IntNative / UIntNative boundaries across all 20 decimal widths
    var p10: UInt64 = 1u64
    for (k in 0..20) {
        if (p10 > 0u64) {
            let u0 = p10 - 1u64
            let u1 = p10
            checkEq(u0.toString(), refUIntToDecimal(u0), "UInt64.toString(10^${k}-1)")
            checkEq(u1.toString(), refUIntToDecimal(u1), "UInt64.toString(10^${k})")
            let sb = StringBuilder()
            sb.append(u0)
            sb.append(r',')
            sb.append(u1)
            checkEq(sb.toString(), "${refUIntToDecimal(u0)},${refUIntToDecimal(u1)}", "SB.append(UInt64 10^${k})")
            if (u1 <= UInt64(Int64.Max)) {
                let s1 = Int64(u1)
                let sm = -s1
                checkEq(s1.toString(), refIntToDecimal(s1), "Int64.toString(10^${k})")
                checkEq(sm.toString(), refIntToDecimal(sm), "Int64.toString(-10^${k})")
                let sbm = StringBuilder()
                sbm.append(sm)
                checkEq(sbm.toString(), refIntToDecimal(sm), "SB.append(Int64 -10^${k})")
            }
        }
        if (k < 19) {
            p10 *= 10u64
        }
    }

    // Specific critical boundaries including 32->64 transition and Min/Max
    checkEq(Int64.Min.toString(), "-9223372036854775808", "Int64.Min.toString")
    checkEq(Int64.Max.toString(), "9223372036854775807", "Int64.Max.toString")
    checkEq((Int64.Min + 1).toString(), "-9223372036854775807", "Int64.Min+1.toString")
    checkEq(UInt64.Max.toString(), "18446744073709551615", "UInt64.Max.toString")
    checkEq((4294967295u64).toString(), "4294967295", "UInt64(2^32-1)")
    checkEq((4294967296u64).toString(), "4294967296", "UInt64(2^32)")
    checkEq((4294967297u64).toString(), "4294967297", "UInt64(2^32+1)")
    checkEq((-4294967296).toString(), "-4294967296", "Int64(-2^32)")
    checkEq(IntNative(-42).toString(), "-42", "IntNative(-42)")
    checkEq(IntNative(99).toString(), "99", "IntNative(99)")
    checkEq(UIntNative(0).toString(), "0", "UIntNative(0)")
    checkEq(UIntNative(123456).toString(), "123456", "UIntNative(123456)")

    // Small ints -20..120
    for (i in -20..=120) {
        checkEq(i.toString(), refIntToDecimal(i), "Int64.toString(${i})")
        checkEq(Int32(i).toString(), refIntToDecimal(i), "Int32.toString(${i})")
    }

    // StringBuilder capacity growth stress starting from capacity 1
    let sb = StringBuilder(1)
    let expectedParts = StringBuilder(4096)
    for (i in -50..=250) {
        sb.append(i)
        sb.append(r':')
        expectedParts.append(refIntToDecimal(i))
        expectedParts.append(r':')
    }
    sb.append(Int64.Min)
    sb.append(r'|')
    sb.append(Int64.Max)
    sb.append(r'|')
    sb.append(UInt64.Max)
    sb.append(r'|')
    sb.append(Int32.Min)
    sb.append(r'|')
    sb.append(UInt32.Max)
    expectedParts.append("-9223372036854775808|9223372036854775807|18446744073709551615|-2147483648|4294967295")
    checkEq(sb.toString(), expectedParts.toString(), "SB growth stress")
    sb.reset(capacity: 2)
    checkEq(sb.size, 0, "SB reset size")
    sb.append(42)
    checkEq(sb.toString(), "42", "SB after reset")
}

func testParseAndTryParse(): Unit {
    // Exhaustive Int8 round-trip
    var i8 = Int8.Min
    while (true) {
        let s = i8.toString()
        checkEq(Int8.parse(s), i8, "Int8.parse(${s})")
        checkEq(Int8.tryParse(s), Some(i8), "Int8.tryParse(${s})")
        if (i8 == Int8.Max) {
            break
        }
        i8++
    }

    // Exhaustive UInt8 round-trip
    var u8 = UInt8.Min
    while (true) {
        let s = u8.toString()
        checkEq(UInt8.parse(s), u8, "UInt8.parse(${s})")
        checkEq(UInt8.tryParse(s), Some(u8), "UInt8.tryParse(${s})")
        if (u8 == UInt8.Max) {
            break
        }
        u8++
    }

    // Boundaries for Int8/UInt8/Int16/UInt16/Int32/UInt32/Int64/UInt64
    checkEq(Int8.parse("-128"), Int8.Min, "Int8.Min")
    checkEq(Int8.parse("127"), Int8.Max, "Int8.Max")
    checkEq(Int8.tryParse("-129"), None, "Int8.Min-1")
    checkEq(Int8.tryParse("128"), None, "Int8.Max+1")
    checkThrowsIAE("Int8.Min-1 parse", "The part of value convert failed.", { => Int8.parse("-129") })
    checkThrowsIAE("Int8.Max+1 parse", "The part of value convert failed.", { => Int8.parse("128") })

    checkEq(UInt8.parse("0"), 0u8, "UInt8.0")
    checkEq(UInt8.parse("255"), UInt8.Max, "UInt8.Max")
    checkEq(UInt8.tryParse("256"), None, "UInt8.Max+1")
    checkEq(UInt8.tryParse("-0"), None, "UInt8 -0")
    checkEq(UInt8.tryParse("-1"), None, "UInt8 -1")
    checkThrowsIAE("UInt8 -0 parse", "Starting with \"-\" is illegal in UInt8.", { => UInt8.parse("-0") })

    checkEq(Int16.parse("-32768"), Int16.Min, "Int16.Min")
    checkEq(Int16.parse("32767"), Int16.Max, "Int16.Max")
    checkEq(Int16.tryParse("-32769"), None, "Int16.Min-1")
    checkEq(Int16.tryParse("32768"), None, "Int16.Max+1")

    checkEq(UInt16.parse("0"), 0u16, "UInt16.0")
    checkEq(UInt16.parse("65535"), UInt16.Max, "UInt16.Max")
    checkEq(UInt16.tryParse("65536"), None, "UInt16.Max+1")
    checkEq(UInt16.tryParse("-0"), None, "UInt16 -0")

    checkEq(Int32.parse("-2147483648"), Int32.Min, "Int32.Min")
    checkEq(Int32.parse("2147483647"), Int32.Max, "Int32.Max")
    checkEq(Int32.tryParse("-2147483648"), Some(Int32.Min), "Int32.Min try")
    checkEq(Int32.tryParse("2147483647"), Some(Int32.Max), "Int32.Max try")
    checkEq(Int32.tryParse("-2147483649"), None, "Int32.Min-1")
    checkEq(Int32.tryParse("2147483648"), None, "Int32.Max+1")
    checkThrowsIAE("Int32.Min-1 parse", "The part of value convert failed.", { => Int32.parse("-2147483649") })
    checkThrowsIAE("Int32.Max+1 parse", "The part of value convert failed.", { => Int32.parse("2147483648") })

    checkEq(UInt32.parse("0"), 0u32, "UInt32.0")
    checkEq(UInt32.parse("4294967295"), UInt32.Max, "UInt32.Max")
    checkEq(UInt32.tryParse("4294967295"), Some(UInt32.Max), "UInt32.Max try")
    checkEq(UInt32.tryParse("4294967296"), None, "UInt32.Max+1")
    checkEq(UInt32.tryParse("-0"), None, "UInt32 -0")

    checkEq(Int64.parse("-9223372036854775808"), Int64.Min, "Int64.Min")
    checkEq(Int64.parse("9223372036854775807"), Int64.Max, "Int64.Max")
    checkEq(Int64.tryParse("-9223372036854775808"), Some(Int64.Min), "Int64.Min try")
    checkEq(Int64.tryParse("9223372036854775807"), Some(Int64.Max), "Int64.Max try")
    checkEq(Int64.tryParse("-9223372036854775809"), None, "Int64.Min-1")
    checkEq(Int64.tryParse("9223372036854775808"), None, "Int64.Max+1")
    checkEq(Int64.tryParse("9999999999999999999"), None, "Int64 19 nines")
    checkEq(Int64.tryParse("-9999999999999999999"), None, "Int64 -19 nines")
    checkEq(Int64.tryParse("99999999999999999999"), None, "Int64 20 nines")
    checkThrowsIAE("Int64.Min-1 parse", "The part of value convert failed.", { => Int64.parse("-9223372036854775809") })
    checkThrowsIAE("Int64.Max+1 parse", "The part of value convert failed.", { => Int64.parse("9223372036854775808") })

    checkEq(UInt64.parse("0"), 0u64, "UInt64.0")
    checkEq(UInt64.parse("9999999999999999999"), 9999999999999999999u64, "UInt64 19 nines")
    checkEq(UInt64.parse("18446744073709551615"), UInt64.Max, "UInt64.Max")
    checkEq(UInt64.tryParse("18446744073709551615"), Some(UInt64.Max), "UInt64.Max try")
    checkEq(UInt64.tryParse("18446744073709551616"), None, "UInt64.Max+1")
    checkEq(UInt64.tryParse("99999999999999999999"), None, "UInt64 20 nines")
    checkEq(UInt64.tryParse("-0"), None, "UInt64 -0")
    checkThrowsIAE("UInt64.Max+1 parse", "The part of value convert failed.", { => UInt64.parse("18446744073709551616") })
    checkThrowsIAE("UInt64 -0 parse", "Starting with \"-\" is illegal in UInt64.", { => UInt64.parse("-0") })

    // Edge cases: empty, sign, whitespace, leading zeros, underscores, base prefixes
    checkThrowsIAE("Int64 empty", "The string is empty.", { => Int64.parse("") })
    checkEq(Int64.tryParse(""), None, "Int64 try empty")
    checkThrowsIAE("Int64 -", "The value part is empty.", { => Int64.parse("-") })
    checkEq(Int64.tryParse("-"), None, "Int64 try -")
    checkThrowsIAE("Int64 +42", "Starting with \"+\" is illegal in Int64.", { => Int64.parse("+42") })
    checkThrowsIAE("Int32 +0", "Starting with \"+\" is illegal in Int32.", { => Int32.parse("+0") })
    checkThrowsIAE("UInt64 +42", "Starting with \"+\" is illegal in UInt64.", { => UInt64.parse("+42") })
    checkEq(Int64.tryParse("+42"), None, "Int64 try +42")
    checkEq(Int64.tryParse("+0"), None, "Int64 try +0")
    checkEq(UInt64.tryParse("+42"), None, "UInt64 try +42")

    // Whitespace rejected
    checkEq(Int64.tryParse(" 123"), None, "leading space")
    checkEq(Int64.tryParse("123 "), None, "trailing space")
    checkEq(Int32.tryParse("\t42"), None, "leading tab")
    checkEq(UInt64.tryParse(" 0"), None, "unsigned leading space")
    checkThrowsIAE("leading space parse", "The part of value convert failed.", { => Int64.parse(" 123") })
    checkThrowsIAE("trailing space parse", "The part of value convert failed.", { => Int64.parse("123 ") })

    // Leading zeros & -0
    checkEq(Int64.parse("0"), 0, "0")
    checkEq(Int64.parse("-0"), 0, "-0")
    checkEq(Int64.parse("00"), 0, "00")
    checkEq(Int64.parse("-00"), 0, "-00")
    checkEq(Int64.parse("01"), 1, "01")
    checkEq(Int64.parse("-01"), -1, "-01")
    checkEq(Int64.parse("0000123"), 123, "0000123")
    checkEq(Int64.tryParse("-0"), Some(0), "try -0")
    checkEq(Int64.tryParse("00"), Some(0), "try 00")
    checkEq(Int64.tryParse("01"), Some(1), "try 01")
    checkEq(Int64.tryParse("-00"), Some(0), "try -00")
    checkEq(UInt64.parse("00"), 0u64, "u64 00")
    checkEq(UInt64.parse("01"), 1u64, "u64 01")
    checkEq(UInt64.tryParse("00"), Some(0u64), "u64 try 00")
    checkEq(UInt64.tryParse("01"), Some(1u64), "u64 try 01")

    // Underscore separators
    checkEq(Int64.parse("1_000"), 1000, "1_000")
    checkEq(Int64.parse("-1_000_000"), -1000000, "-1_000_000")
    checkEq(Int64.tryParse("1_000"), Some(1000), "try 1_000")
    checkEq(Int8.parse("1_2_7"), 127i8, "Int8 1_2_7")
    checkEq(Int8.tryParse("1_2_7"), Some(127i8), "Int8 try 1_2_7")
    checkEq(Int64.parse("00_1"), 1, "00_1")
    checkEq(Int64.tryParse("00_1"), Some(1), "try 00_1")
    checkEq(Int64.tryParse("0_1"), None, "try 0_1 invalid prefix")
    checkThrowsIAE("0_1 parse", "Invalid number prefix.", { => Int64.parse("0_1") })
    checkEq(Int64.tryParse("1__0"), None, "try 1__0")
    checkEq(Int64.tryParse("_1"), None, "try _1")
    checkEq(Int64.tryParse("1_"), None, "try 1_")
    checkEq(Int64.tryParse("-_1"), None, "try -_1")
    checkThrowsIAE("1__0 parse", "The part of value convert failed.", { => Int64.parse("1__0") })
    checkThrowsIAE("_1 parse", "The part of value convert failed.", { => Int64.parse("_1") })
    checkThrowsIAE("1_ parse", "The part of value convert failed.", { => Int64.parse("1_") })

    // Base prefixes
    checkEq(Int64.parse("0x10"), 16, "0x10")
    checkEq(Int64.parse("0XFF"), 255, "0XFF")
    checkEq(Int64.parse("-0x10"), -16, "-0x10")
    checkEq(Int8.parse("-0x80"), Int8.Min, "Int8 -0x80")
    checkEq(Int64.parse("0b1010"), 10, "0b1010")
    checkEq(Int64.parse("0B1111_0000"), 240, "0B1111_0000")
    checkEq(Int64.parse("-0b10"), -2, "-0b10")
    checkEq(Int64.parse("0o10"), 8, "0o10")
    checkEq(Int64.parse("0O77"), 63, "0O77")
    checkEq(Int64.parse("-0o10"), -8, "-0o10")
    checkEq(UInt64.parse("0xFFFF_FFFF_FFFF_FFFF"), UInt64.Max, "UInt64 hex max")
    checkEq(Int64.tryParse("0x10"), Some(16), "try 0x10")
    checkEq(Int64.tryParse("-0x10"), Some(-16), "try -0x10")
    checkEq(Int64.tryParse("0b10"), Some(2), "try 0b10")
    checkEq(Int64.tryParse("0o10"), Some(8), "try 0o10")
    checkEq(Int64.tryParse("0x"), None, "try 0x")
    checkEq(Int64.tryParse("0b"), None, "try 0b")
    checkEq(Int64.tryParse("0o"), None, "try 0o")
    checkEq(Int64.tryParse("0z1"), None, "try 0z1")
    checkThrowsIAE("0z1 parse", "Invalid number prefix.", { => Int64.parse("0z1") })

    // Invalid chars
    checkEq(Int64.tryParse("12a"), None, "12a")
    checkEq(Int64.tryParse("abc"), None, "abc")
    checkEq(Int64.tryParse("--1"), None, "--1")
    checkEq(Int64.tryParse("12.3"), None, "12.3")
    checkEq(UInt32.tryParse("12a"), None, "u32 12a")
}

func testRadixConversion(): Unit {
    // Test toString(radix:) and RadixConvertible.parse/tryParse across all radices 2..=36
    let signedVals: Array<Int64> = [0, 1, -1, 2, -2, 7, -7, 10, -10, 15, 16, 35, 36, 255, -255, 65535, -65536, Int64(Int32.Min), Int64(Int32.Max), Int64.Min, Int64.Max]
    let unsignedVals: Array<UInt64> = [0u64, 1u64, 2u64, 15u64, 16u64, 35u64, 36u64, 255u64, 65535u64, UInt64(UInt32.Max), 0x8000_0000_0000_0000u64, UInt64.Max]

    for (r in 2..=36) {
        for (v in signedVals) {
            let s = v.toString(radix: r)
            checkEq(Int64.parse(s, radix: r), v, "Int64 radix ${r} roundtrip ${v} -> ${s}")
            checkEq(Int64.tryParse(s, radix: r), Some(v), "Int64 tryParse radix ${r} roundtrip ${v}")
        }
        for (u in unsignedVals) {
            let s = u.toString(radix: r)
            checkEq(UInt64.parse(s, radix: r), u, "UInt64 radix ${r} roundtrip ${u} -> ${s}")
            checkEq(UInt64.tryParse(s, radix: r), Some(u), "UInt64 tryParse radix ${r} roundtrip ${u}")
        }
    }

    // Specific known radix outputs
    checkEq(Int64(255).toString(radix: 16), "ff", "255 hex")
    checkEq(Int64(-255).toString(radix: 16), "-ff", "-255 hex")
    checkEq(Int64(0).toString(radix: 2), "0", "0 bin")
    checkEq(Int64(0).toString(radix: 36), "0", "0 b36")
    checkEq(Int64(35).toString(radix: 36), "z", "35 b36")
    checkEq(Int64(36).toString(radix: 36), "10", "36 b36")
    checkEq(Int64.Min.toString(radix: 16), "-8000000000000000", "Int64.Min hex")
    checkEq(UInt64.Max.toString(radix: 16), "ffffffffffffffff", "UInt64.Max hex")
    checkEq(UInt64.Max.toString(radix: 2), "1111111111111111111111111111111111111111111111111111111111111111", "UInt64.Max bin")
    checkEq(UInt64.Max.toString(radix: 36), "3w5e11264sgsf", "UInt64.Max b36")

    // Leading + IS allowed for RadixConvertible
    checkEq(Int64.parse("+42", radix: 10), 42, "radix +42")
    checkEq(Int64.tryParse("+ff", radix: 16), Some(255), "radix try +ff")
    checkEq(UInt64.parse("+ff", radix: 16), 255u64, "u64 radix +ff")
    checkEq(Int32.tryParse("10", radix: 1), None, "invalid radix 1")
    checkEq(Int32.tryParse("10", radix: 37), None, "invalid radix 37")
    checkThrowsIAE("toString radix 1", "The radix out of range.", { => Int64(1).toString(radix: 1) })
    checkThrowsIAE("toString radix 37", "The radix out of range.", { => UInt64(1).toString(radix: 37) })
}

class RefBox {
    let id: Int64
    init(id: Int64) {
        this.id = id
    }
}

func testArrayList(): Unit {
    let list = ArrayList<Int64>()
    for (i in 0..100) {
        list.add(i * 3)
    }
    checkEq(list.size, 100, "AL size 100")
    for (i in 0..100) {
        checkEq(list[i], i * 3, "AL[${i}]")
        checkEq(list.get(i), Some(i * 3), "AL.get(${i})")
    }
    checkEq(list.get(-1), None, "AL.get(-1)")
    checkEq(list.get(100), None, "AL.get(100)")
    checkEq(list.get(Int64.Min), None, "AL.get(Int64.Min)")
    checkEq(list.get(Int64.Max), None, "AL.get(Int64.Max)")
    checkThrowsOOB("AL[-1]", { => let _ = list[-1] })
    checkThrowsOOB("AL[100]", { => let _ = list[100] })
    checkThrowsOOB("AL[Int64.Min]", { => let _ = list[Int64.Min] })
    checkThrowsOOB("AL[-1]=", { => list[-1] = 1 })
    checkThrowsOOB("AL[100]=", { => list[100] = 1 })

    // operator[]=
    list[0] = 999
    list[99] = -999
    checkEq(list[0], 999, "AL[0]=999")
    checkEq(list[99], -999, "AL[99]=-999")

    // remove(at:) last (moveLen == 0), first, middle
    checkEq(list.remove(at: 99), -999, "AL.remove(last)")
    checkEq(list.size, 99, "AL size 99")
    checkEq(list.remove(at: 0), 999, "AL.remove(0)")
    checkEq(list.size, 98, "AL size 98")
    checkEq(list[0], 3, "AL[0] after remove(0)")
    checkEq(list.remove(at: 1), 6, "AL.remove(1)")
    checkEq(list[1], 9, "AL[1] after remove(1)")
    checkThrowsOOB("AL.remove(-1)", { => list.remove(at: -1) })
    checkThrowsOOB("AL.remove(size)", { => list.remove(at: list.size) })

    // add(at:) beginning, middle, end (triggers grow too)
    let small = ArrayList<Int64>(2)
    small.add(10, at: 0)
    small.add(30, at: 1)
    small.add(20, at: 1)
    small.add(5, at: 0)
    checkEq(small.size, 4, "small size")
    checkEq(small[0], 5, "small[0]")
    checkEq(small[1], 10, "small[1]")
    checkEq(small[2], 20, "small[2]")
    checkEq(small[3], 30, "small[3]")
    checkThrowsOOB("small.add(at: -1)", { => small.add(0, at: -1) })
    checkThrowsOOB("small.add(at: 5)", { => small.add(0, at: 5) })

    // remove(range) suffix (moveLen == 0), middle, prefix, empty, invalid
    let rlist = ArrayList<Int64>([0, 1, 2, 3, 4, 5, 6, 7, 8, 9])
    rlist.remove(7..10) // moveLen == 0
    checkEq(rlist.size, 7, "remove suffix size")
    checkEq(rlist[6], 6, "remove suffix last")
    rlist.remove(2..=4) // closed middle: removes 2, 3, 4
    checkEq(rlist.size, 4, "remove closed middle size")
    checkEq(rlist[0], 0, "rlist[0]")
    checkEq(rlist[1], 1, "rlist[1]")
    checkEq(rlist[2], 5, "rlist[2]")
    checkEq(rlist[3], 6, "rlist[3]")
    rlist.remove(2..2) // empty range no-op
    checkEq(rlist.size, 4, "remove empty range")
    checkThrowsIAE("remove step 2", "step must be 1", { => rlist.remove(0..2 : 2) })
    checkThrowsOOB("remove OOB", { => rlist.remove(0..5) })

    // removeIf + ConcurrentModificationException
    let flist = ArrayList<Int64>([1, 2, 3, 4, 5, 6])
    flist.removeIf({ x => x % 2 == 0 })
    checkEq(flist.size, 3, "removeIf size")
    checkEq(flist[0], 1, "removeIf[0]")
    checkEq(flist[1], 3, "removeIf[1]")
    checkEq(flist[2], 5, "removeIf[2]")
    var cmeCaught = false
    try {
        flist.removeIf({ _ =>
            flist.add(99)
            return false
        })
    } catch (_: ConcurrentModificationException) {
        cmeCaught = true
    }
    check(cmeCaught, "removeIf CME")

    // slice & operator[](range)
    let sl = ArrayList<Int64>([10, 20, 30, 40, 50])
    let sub = sl[1..4]
    checkEq(sub.size, 3, "slice size")
    checkEq(sub[0], 20, "slice[0]")
    checkEq(sub[2], 40, "slice[2]")
    checkThrowsOOB("slice OOB", { => let _ = sl[0..6] })

    // clear() on reference-type ArrayList + reuse
    let refs = ArrayList<RefBox>()
    for (i in 0..50) {
        refs.add(RefBox(i))
    }
    refs.remove(at: 49)
    refs.remove(40..49)
    refs.clear()
    checkEq(refs.size, 0, "refs clear size")
    check(refs.get(0).isNone(), "refs.get(0) after clear")
    refs.add(RefBox(777))
    checkEq(refs.size, 1, "refs size after re-add")
    checkEq(refs[0].id, 777, "refs[0].id after re-add")
}

main(): Int64 {
    testToStringAndStringBuilder()
    testParseAndTryParse()
    testRadixConversion()
    testArrayList()
    if (failures == 0) {
        println("ALL_TESTS_PASSED")
        return 0
    }
    println("TOTAL_FAILURES=${failures}")
    return 1
}
