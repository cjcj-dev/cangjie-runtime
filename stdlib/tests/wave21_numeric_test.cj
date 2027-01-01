/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

import std.math.numeric.*

func check(ok: Bool, message: String): Unit {
    if (!ok) {
        throw Exception(message)
    }
}

func testModPow(): Unit {
    // Equality can occur at the initial reduction, squaring, or multiplication.
    let cases: Array<(Int64, Int64, Int64, Int64)> = [
        (2, 2, 4, 0), (3, 2, 9, 0), (5, 1, 5, 0), (2, 3, 8, 0),
        (-2, 2, 4, 0), (-2, 3, 8, 0), (-3, 2, -9, 0),
        (2, 2, 3, 1), (2, 2, 5, 4), (-2, 3, 5, -3),
        (2, 0, 1, 0), (2, 0, -1, 0), (2, 0, 4, 1)
    ]
    for ((base, exponent, modulus, expected) in cases) {
        let result = BigInt(base).modPow(BigInt(exponent), m: BigInt(modulus))
        check(result == BigInt(expected) && (expected != 0 || result.sign == 0),
            "${base}^${exponent} % ${modulus} returned ${result}, expected ${expected}")
    }
    let wide = BigInt(1) << 64
    check(wide.modPow(BigInt(2), m: wide * wide) == BigInt(0), "multiword square equals modulus")
    try {
        let _ = BigInt(2).modPow(BigInt(2), m: BigInt(0))
    } catch (_: ArithmeticException) {
        return
    }
    throw Exception("zero modulus must throw")
}

func testMinScaleSqrt(): Unit {
    let one = Decimal(BigInt(1), Int32.Min)
    for (root in [one.sqrtWithPrecision(1), one.sqrtWithPrecision(0), sqrt(one)]) {
        check(root.value == BigInt(1) && root.scale == Int32.Min / 2, "wrong square root at Int32.Min")
    }
    let rounded = Decimal(BigInt(2), Int32.Min).sqrtWithPrecision(3)
    check(rounded.value == BigInt(141) && rounded.scale == Int32.Min / 2 + 2, "rounded root at Int32.Min")
}

func testToString(large: Bool): Unit {
    check(Decimal(BigInt(0), Int32.Min).toString() == "0", "zero at Int32.Min")
    check(Decimal(BigInt(-12), -3).toString() == "-12000", "negative scale padding")
    // Run with cjHeapSize=8GB and --large-string to fit both the byte array and its UTF-8 copy.
    if (large) {
        let s = Decimal(BigInt(1), Int32.Min).toString()
        check(s.size == 2147483649 && s.startsWith("10") && s.endsWith("0"), "padding at Int32.Min")
    }
}

func testBigEndianBytes(): Unit {
    for (size in 1..=21) {
        let magnitude = Array<Byte>(size, { i => UInt8(i * 7 + 1) })
        for (first in [0x01u8, 0x7Fu8, 0x80u8, 0xFFu8]) {
            magnitude[0] = first
            let value = BigInt(true, magnitude)
            let encoded = value.toBytes()
            let padding = if (first >= 0x80) { 1 } else { 0 }
            check(encoded.size == size + padding && encoded[padding..] == magnitude, "magnitude size ${size}")
            check(BigInt(encoded) == value && BigInt((-value).toBytes()) == -value, "round trip size ${size}")
        }
    }
    check(BigInt([0u8, 0, 0]).toBytes() == [0u8], "redundant zero bytes")
}

main(args: Array<String>): Unit {
    testBigEndianBytes()
    testModPow()
    testMinScaleSqrt()
    testToString(!args.isEmpty() && args[0] == "--large-string")
    println("PASS wave21 numeric")
}
