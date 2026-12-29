/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

// Regression tests for stdlib soundness batch 1 (Bugs #1, #12, #13).
import std.collection.ArrayList
import std.convert.*

var failures: Int64 = 0

func check(cond: Bool, msg: String): Unit {
    if (!cond) {
        println("FAIL: ${msg}")
        failures += 1
    }
}

func testBug1IntFormatOverflow(): Unit {
    let cases: Array<(Int64, String)> = [
        (-1i64, "-1.9223372036854775807"),
        (1i64, "+1.9223372036854775807"),
        (1i64, "#1.9223372036854775806x"),
        (-1i64, "-1.9223372036854775806"),
        (42i64, ".100001")
    ]
    for ((val, fmt) in cases) {
        var threwIAE = false
        try {
            let _ = val.format(fmt)
        } catch (_: IllegalArgumentException) {
            threwIAE = true
        }
        check(threwIAE, "Bug #1: (${val}).format(\"${fmt}\") should throw IllegalArgumentException")
    }
    // Control: valid integer precision still works
    check((-1i64).format("-6.4") == "-0001 ", "Bug #1 control: (-1).format(\"-6.4\")")
    check((255i64).format("#8.4x") == "  0x00ff", "Bug #1 control: (255).format(\"#8.4x\")")
}

func testBug12ArrayListCapacityLeak(): Unit {
    let list = ArrayList<Int64>(8)
    list.add(42)

    let skipped = list.skip(0)
    check(skipped.size == 1, "Bug #12: skip(0) size expected 1, got ${skipped.size}")
    if (skipped.size >= 1) {
        check(skipped[0] == 42, "Bug #12: skip(0)[0] expected 42, got ${skipped[0]}")
    }

    let inter = list.intersperse(99)
    check(inter.size == 1, "Bug #12: intersperse on 1-elem list size expected 1, got ${inter.size}")
    if (inter.size >= 1) {
        check(inter[0] == 42, "Bug #12: intersperse[0] expected 42, got ${inter[0]}")
    }

    let empty = ArrayList<Int64>(8)
    check(empty.skip(0).size == 0, "Bug #12: empty skip(0) size expected 0, got ${empty.skip(0).size}")
    check(empty.intersperse(99).size == 0, "Bug #12: empty intersperse size expected 0, got ${empty.intersperse(99).size}")

    // Control: multi-element intersperse and skip(1)
    let two = ArrayList<Int64>(8)
    two.add(10)
    two.add(20)
    let inter2 = two.intersperse(99)
    check(inter2.size == 3 && inter2[0] == 10 && inter2[1] == 99 && inter2[2] == 20, "Bug #12 control: 2-elem intersperse")
    let skip1 = two.skip(1)
    check(skip1.size == 1 && skip1[0] == 20, "Bug #12 control: skip(1)")
}

func testBug13Float64FallbackSizeAndSign(): Unit {
    // Part A: Float64.Max.format(".350") requires 660 chars (309 int + '.' + 350 frac)
    let maxFmt = Float64.Max.format(".350")
    check(maxFmt.size == 660, "Bug #13a: Float64.Max.format(\".350\") length expected 660, got ${maxFmt.size}")
    check(maxFmt.startsWith("17976931348623157"), "Bug #13a: Float64.Max prefix mismatch")

    let negMaxFmt = (-Float64.Max).format(".350")
    check(negMaxFmt.size == 661, "Bug #13a: (-Float64.Max).format(\".350\") length expected 661, got ${negMaxFmt.size}")
    check(negMaxFmt.startsWith("-17976931348623157"), "Bug #13a: -Float64.Max prefix mismatch")

    let plusMaxFmt = Float64.Max.format("+.350")
    check(plusMaxFmt.size == 661 && plusMaxFmt.startsWith("+17976931348623157"), "Bug #13a: +Float64.Max mismatch")

    // Part B: Negative NaN with "+" must never produce "+-nan"
    let negNaN = Float64.fromBits(0xFFF8_0000_0000_0000u64)
    let negNaNPlus = negNaN.format("+")
    check(!negNaNPlus.startsWith("+-"), "Bug #13b: (-NaN).format(\"+\") produced '${negNaNPlus}'")
    check(negNaNPlus == "-nan" || negNaNPlus == "+nan", "Bug #13b: unexpected (-NaN).format(\"+\") = '${negNaNPlus}'")

    let posNaNPlus = Float64.NaN.format("+")
    check(posNaNPlus == "+nan", "Bug #13b control: (+NaN).format(\"+\") expected '+nan', got '${posNaNPlus}'")

    let negNaNWidthPlus = negNaN.format("+8")
    check(!negNaNWidthPlus.contains("+-"), "Bug #13b: (-NaN).format(\"+8\") produced '${negNaNWidthPlus}'")
}

main(args: Array<String>): Int64 {
    let target = if (args.size > 0) { args[0] } else { "all" }
    if (target == "all" || target == "1") {
        testBug1IntFormatOverflow()
    }
    if (target == "all" || target == "12") {
        testBug12ArrayListCapacityLeak()
    }
    if (target == "all" || target == "13") {
        testBug13Float64FallbackSizeAndSign()
    }
    if (failures == 0) {
        println("STDLIB_SOUNDNESS_BATCH1_PASS (${target})")
        return 0
    }
    println("STDLIB_SOUNDNESS_BATCH1_FAIL (${target}): ${failures} failures")
    return 1
}
