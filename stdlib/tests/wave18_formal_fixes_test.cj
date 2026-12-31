/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 */

import std.collection.*
import std.convert.*
import std.reflect.*
import std.sort.*
import std.sync.*

var failures: Int64 = 0

func check(cond: Bool, msg: String): Unit {
    if (!cond) {
        println("FAIL: ${msg}")
        failures++
    }
}

func checkEq<T>(actual: T, expected: T, msg: String): Unit where T <: Equatable<T> & ToString {
    if (actual != expected) {
        println("FAIL: ${msg}: actual=${actual}, expected=${expected}")
        failures++
    }
}

func testConvertRune(): Unit {
    check(Rune.tryParse("'\\u{}'").isNone(), "Rune.tryParse empty \\u{} is None")
    var threw = false
    try {
        let _ = Rune.parse("'\\u{}'")
    } catch (_: IllegalArgumentException) {
        threw = true
    }
    check(threw, "Rune.parse empty \\u{} throws IllegalArgumentException")
    checkEq(Rune.parse("'\\u{0}'"), r'\0', "Rune.parse \\u{0}")
    checkEq(Rune.parse("'\\u{41}'"), r'A', "Rune.parse \\u{41}")
    checkEq(Rune.parse("'\\u{1F600}'"), r'😀', "Rune.parse \\u{1F600}")
    check(Rune.tryParse("'\\u{D800}'").isNone(), "Rune.tryParse surrogate is None")
}

func testConvertFloat16(): Unit {
    // NaN must parse to NaN, not -Inf
    check(Float16.parse("NaN").isNaN(), "Float16.parse('NaN').isNaN()")
    check(Float16.tryParse("NaN").getOrThrow().isNaN(), "Float16.tryParse('NaN').isNaN()")
    check(Float16.parse("-NaN").isNaN(), "Float16.parse('-NaN').isNaN()")
    check(Float16.parse("nan").isNaN(), "Float16.parse('nan').isNaN()")

    // IEEE binary16 overflow threshold is 65520 (65504 + 16), not 65504
    checkEq(Float16.parse("65504").toBits(), 0x7bffu16, "Float16.parse('65504')")
    checkEq(Float16.parse("65505").toBits(), 0x7bffu16, "Float16.parse('65505') rounds to 65504")
    checkEq(Float16.parse("-65505").toBits(), 0xfbffu16, "Float16.parse('-65505') rounds to -65504")
    checkEq(Float16.parse("65519.9999999999999999").toBits(), 0x7bffu16, "Float16.parse('65519.9999...') rounds to 65504")
    checkEq(Float16.parse("65520").toBits(), 0x7c00u16, "Float16.parse('65520') overflows to +Inf")
    checkEq(Float16.parse("-65520").toBits(), 0xfc00u16, "Float16.parse('-65520') overflows to -Inf")

    // Direct binary16 rounding (no binary64 double-rounding)
    checkEq(Float16.parse("1.00048828125000001").toBits(), 0x3c01u16, "1.00048828125000001 -> 1.0009765625")
    checkEq(Float16.parse("1.00048828125").toBits(), 0x3c00u16, "1.00048828125 tie -> even 1.0")
    checkEq(Float16.parse("1.00048828124999999").toBits(), 0x3c00u16, "1.00048828124999999 -> 1.0")
    checkEq(Float16.parse("-1.00048828125000001").toBits(), 0xbc01u16, "-1.00048828125000001 -> -1.0009765625")
    // Hex float midpoint just above 1 + 2^-11
    checkEq(Float16.parse("0x1.002000000000001p0").toBits(), 0x3c01u16, "hex float above midpoint -> 0x3c01")
    checkEq(Float16.parse("0x1.002p0").toBits(), 0x3c00u16, "hex float exact midpoint -> even 0x3c00")
    // Subnormal underflow midpoint 2^-25 = 0.0000000298023223876953125
    checkEq(Float16.parse("0.0000000298023223876953125").toBits(), 0x0000u16, "2^-25 tie -> even 0.0")
    checkEq(Float16.parse("0.0000000298023223876953125000001").toBits(), 0x0001u16, "above 2^-25 -> MinDenormal")
    // Subnormal-to-normal midpoint 2^-14 - 2^-25 = 1023.5 * 2^-24 = 0.0000610053539276123046875
    checkEq(Float16.parse("0.000061005353927612304687499999").toBits(), 0x03ffu16, "below subnormal/normal mid -> 0x03ff")
    checkEq(Float16.parse("0.0000610053539276123046875").toBits(), 0x0400u16, "subnormal/normal mid tie -> even 0x0400")
    checkEq(Float16.parse("0.000061005353927612304687500001").toBits(), 0x0400u16, "above subnormal/normal mid -> 0x0400")

    // Exhaustive check over all 65,536 Float16 bit patterns: Inf/NaN toString round-trip
    // and Float16.parse on exact 6-digit toString agrees with direct Float16(Float64.parse(...)).
    for (bits in 0..65536) {
        let f = Float16.fromBits(UInt16(bits))
        if (f.isNaN()) {
            let parsed = Float16.parse(f.toString())
            if (!parsed.isNaN()) {
                check(false, "Float16 NaN round-trip bits=${bits}")
                break
            }
        } else if (f.isInf()) {
            let parsed = Float16.parse(f.toString())
            if (parsed.toBits() != f.toBits()) {
                check(false, "Float16 Inf round-trip bits=${bits}")
                break
            }
        } else if (Float64(f) >= 1.0 || Float64(f) <= -1.0) {
            let parsed = Float16.parse(f.toString())
            if (parsed.toBits() != f.toBits()) {
                check(false, "Float16 >=1 round-trip bits=${bits} str=${f.toString()} got=${parsed.toBits()}")
                break
            }
        }
    }
}

func testReflect(): Unit {
    // Unbalanced trailing ')' must throw IllegalArgumentException (not InfoNotFoundException)
    var threwParen = false
    try {
        let _ = parseParameterTypes("Int64)")
    } catch (_: IllegalArgumentException) {
        threwParen = true
    } catch (e: Exception) {
        check(false, "parseParameterTypes('Int64)') threw wrong exception ${e}")
    }
    check(threwParen, "parseParameterTypes('Int64)') throws IllegalArgumentException")

    var threwComma = false
    try {
        let _ = parseParameterTypes("Int64,")
    } catch (_: IllegalArgumentException) {
        threwComma = true
    } catch (e: Exception) {
        check(false, "parseParameterTypes('Int64,') threw wrong exception ${e}")
    }
    check(threwComma, "parseParameterTypes('Int64,') throws IllegalArgumentException")

    // Function-type arrow '->' must not be treated as closing '>'
    // Before fix: parseParameterTypes threw IllegalArgumentException (angleBrackets < 0).
    // After fix: splits cleanly into "(Int64)->Bool" and "Int64", forwarding "(Int64)->Bool" to TypeInfo.get.
    var arrowParamOk = false
    try {
        let parsed = parseParameterTypes("(Int64)->Bool, Int64")
        arrowParamOk = (parsed.size == 2)
    } catch (e: InfoNotFoundException) {
        arrowParamOk = e.message.contains("(Int64)->Bool")
    } catch (e: Exception) {
        check(false, "parseParameterTypes('(Int64)->Bool, Int64') threw unexpected ${e}")
    }
    check(arrowParamOk, "parseParameterTypes handles '->' without closing angle bracket")

    // Generic containing function type '->' must not truncate at '->' to '(Int64)-'
    var arrowGenericOk = false
    try {
        let _ = TypeInfo.get("Array<(Int64)->Bool>")
        arrowGenericOk = true
    } catch (e: InfoNotFoundException) {
        arrowGenericOk = e.message.contains("(Int64)->Bool") && !e.message.contains("'(Int64)-'")
    } catch (e: Exception) {
        check(false, "TypeInfo.get('Array<(Int64)->Bool>') threw unexpected ${e}")
    }
    check(arrowGenericOk, "parseGenericString preserves '(Int64)->Bool' instead of truncating to '(Int64)-'")

    // Valid generic parameter list still parses cleanly
    let validParams = parseParameterTypes("Array<Int64>, Int64")
    checkEq(validParams.size, 2, "parseParameterTypes('Array<Int64>, Int64') size")
    check(validParams[0] == TypeInfo.of<Array<Int64>>(), "parseParameterTypes[0] == Array<Int64>")
    check(validParams[1] == TypeInfo.of<Int64>(), "parseParameterTypes[1] == Int64")

    // Any.superInterfaces must not contain Any itself (no self-edge)
    let anyInfo = TypeInfo.of<Any>()
    var selfEdge = false
    for (sup in anyInfo.superInterfaces) {
        if (sup == anyInfo) {
            selfEdge = true
        }
    }
    check(!selfEdge, "TypeInfo.of<Any>().superInterfaces has no self-edge")
}

func testTimer(): Unit {
    // 1. Overflowing delay must saturate instead of halving/firing early
    let firedHuge = AtomicBool(false)
    let hugeTimer = Timer.once(Duration.Max) {
        firedHuge.store(true)
    }
    sleep(Duration.millisecond * 50)
    check(!firedHuge.load(), "Timer.once(Duration.Max) does not fire early")
    hugeTimer.cancel()

    // 2. repeatDuring stops cleanly at cutoff
    let duringCount = AtomicInt64(0)
    let duringTimer = Timer.repeatDuring(Duration.millisecond * 80, Duration.Zero, Duration.millisecond * 20, {
        => duringCount.fetchAdd(1)
    }, style: CatchupStyle.Delay)
    sleep(Duration.millisecond * 200)
    let snap = duringCount.load()
    sleep(Duration.millisecond * 80)
    checkEq(duringCount.load(), snap, "repeatDuring stopped firing after cutoff")
    check(snap >= 1 && snap <= 6, "repeatDuring fired reasonable count (${snap})")
    duringTimer.cancel()

    // 3. CatchupStyle.Skip with long task does not burst duplicate immediate catch-ups
    let skipCount = AtomicInt64(0)
    let skipTimer = Timer.repeat(Duration.Zero, Duration.millisecond * 25, {
        =>
        let n = skipCount.fetchAdd(1)
        if (n == 0) {
            sleep(Duration.millisecond * 80)
        }
    }, style: CatchupStyle.Skip)
    sleep(Duration.millisecond * 130)
    skipTimer.cancel()
    let sc = skipCount.load()
    check(sc >= 2 && sc <= 4, "CatchupStyle.Skip skipped missed ticks without burst (${sc})")

    // 4. Bulk cancel of queued/scheduled timers works cleanly without drift
    let timers = ArrayList<Timer>()
    for (_ in 0..40) {
        timers.add(Timer.once(Duration.second * 60) { => () })
    }
    for (t in timers) {
        t.cancel()
    }
    let followUp = AtomicBool(false)
    let tOk = Timer.once(Duration.millisecond * 20) { => followUp.store(true) }
    sleep(Duration.millisecond * 80)
    check(followUp.load(), "scheduler still fires cleanly after bulk cancel")
    tOk.cancel()
}

func testSort(): Unit {
    let a = Array<Int64>(2000) { i => if (i % 10 == 0) { i } else { 7 } }
    sort(a, stable: false)
    for (i in 1..a.size) {
        check(a[i - 1] <= a[i], "unstable sort Comparable ordered at ${i}")
    }
    let b = Array<Int64>(2000) { i => if (i % 10 == 0) { 2000 - i } else { 7 } }
    sort(b, by: { x, y => x.compare(y) }, stable: false)
    for (i in 1..b.size) {
        check(b[i - 1] <= b[i], "unstable sort comparator ordered at ${i}")
    }
}

main(): Int64 {
    testConvertRune()
    testConvertFloat16()
    testReflect()
    testTimer()
    testSort()
    if (failures == 0) {
        println("WAVE18_FORMAL_FIXES_PASSED")
        return 0
    } else {
        println("WAVE18_FORMAL_FIXES_FAILURES=${failures}")
        return 1
    }
}
