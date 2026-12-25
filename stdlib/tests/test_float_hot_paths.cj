// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

import std.math.fmod

var failed = 0

func check(ok: Bool, name: String): Unit {
    if (!ok) {
        println("FAIL ${name}")
        failed++
    }
}

func checkInvalid(op: () -> Unit, name: String): Unit {
    try {
        op()
        check(false, name)
    } catch (_: IllegalArgumentException) {
        // Expected for an infinite dividend or a zero divisor, unless either operand is NaN.
    }
}

func testRemainders(): Unit {
    check(fmod(-0.0, 3.0).toBits() == (-0.0).toBits(), "negative zero dividend")
    check(fmod(-3.0, -3.0).toBits() == (-0.0).toBits(), "equal magnitudes")
    check(fmod(-65536.0, 2.0).toBits() == (-0.0).toBits(), "negative exact multiple across chunks")
    check(fmod(1.0, -Float64.Inf) == 1.0, "infinite divisor")
    check(fmod(-7.5, -4.0) == -3.5, "single subtraction")
    check(fmod(Float64.Max, -3.0) == 2.0, "maximum exponent dividend")
    check(fmod(1.0, Float64.fromBits(3)).toBits() == 1, "subnormal divisor")
    check(fmod(Float64.fromBits(17), Float64.fromBits(5)).toBits() == 2, "both subnormal")
    let normal = Float64.fromBits(0x0010_0000_0000_0000)
    let dividend = Float64.fromBits(0x0020_0000_0000_0001)
    check(fmod(dividend, normal).toBits() == 2, "subnormal result from normal inputs")
    check(fmod(5.75f32, -2.5f32) == 0.75f32, "Float32 remainder")
    check(fmod(-5.75f16, 2.5f16).toBits() == 0xBA00, "Float16 remainder")
    check(fmod(Float16.fromBits(0x7BFF), Float16.fromBits(3)).toBits() == 2, "Float16 subnormal result")
    check(fmod(Float16.Inf, Float16.NaN).toBits() == 0x7E00, "Float16 NaN precedence")
    check(fmod(-4.0f32, 2.0f32).toBits() == (-0.0f32).toBits(), "Float32 signed zero")
    check(fmod(-4.0f16, 2.0f16).toBits() == (-0.0f16).toBits(), "Float16 signed zero")
    check(fmod(Float64.NaN, 0.0).isNaN(), "NaN before zero")
    check(fmod(Float32.Inf, Float32.NaN).isNaN(), "NaN before infinity")
    checkInvalid({ => let _ = fmod(4.0, -0.0) }, "negative zero divisor")
    checkInvalid({ => let _ = fmod(Float32.Inf, 2.0f32) }, "infinite dividend")
    checkInvalid({ => let _ = fmod(3.0f16, 0.0f16) }, "Float16 zero divisor")
}

func testLargeFloats(): Unit {
    let boundary = Float64.fromBits(0x43F0_0000_0000_0000)
    check(boundary.toString() == "18446744073709551616.000000", "first integer outside UInt64")
    check((-1e24).toString() == "-999999999999999983222784.000000", "rounded decimal input")
    let sb = StringBuilder(2)
    sb.append("[")
    sb.append(-boundary)
    sb.append(",")
    sb.append(1e21)
    sb.append("]")
    check(sb.toString() == "[-18446744073709551616.000000,1000000000000000000000.000000]",
        "growth, offsets and padded zero limbs")
    let largest = (-Float64.Max).toString()
    check(largest.size == 317 && largest.startsWith("-17976931348623157") &&
        largest.endsWith("026184124858368.000000"), "maximum length")
}

main(): Int64 {
    testRemainders()
    testLargeFloats()
    println("float hot paths failures=${failed}")
    return failed
}
