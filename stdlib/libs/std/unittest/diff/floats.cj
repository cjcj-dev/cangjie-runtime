/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */
package std.unittest.diff

import std.convert.Formattable
import std.math.ceil
import std.math.FloatingPoint
import std.unittest.common.PrettyPrinter

protected interface AssertPrintableFloat<F> <: AssertPrintable<F> & FloatingPoint<F> & Formattable & ToString
    where F <: FloatingPoint<F> & Formattable & ToString {
    prop hasNestedDiff: Bool {
        get() { false }
    }

    /*
     * To print the shortest form of float number, we use r'g' specifier which also removes all trailing zeros,
     * there is no way to configure this behaviour specifically,
     * but we need to keep the fractional part even it's empty to highlight that it's a floating-point number,
     * so for empty fractional part, we add ".0" explicitly.
     */
    static func addTrailingPointZeroIfNeeded(floatStr: String) {
        if (!floatStr.contains(".") && !floatStr.contains("e")) {
            floatStr + ".0"
        } else {
            floatStr
        }
    }

    func pprintForAssertion(pp: PrettyPrinter, right: F, leftPrefix: String, rightPrefix: String,
        level: Int64): PrettyPrinter {
        if (level == 1) {
            pp.pprintNotEqual(leftPrefix, rightPrefix).newLine()
        }

        var sigDigits = 6
        let isLeftSpecialValue = isNaN() || isInf()
        let isRightSpecialValue = right.isNaN() || right.isInf()

        if (isLeftSpecialValue || isRightSpecialValue) {
            let leftStr = if (isLeftSpecialValue) { toString() } else {
                addTrailingPointZeroIfNeeded(format(".${sigDigits}g"))
            }
            let rightStr = if (isRightSpecialValue) { right.toString() } else {
                addTrailingPointZeroIfNeeded(right.format(".${sigDigits}g"))
            }
            return pp.pprintFloatDiff(leftStr, rightStr, Option<String>.None, leftPrefix, rightPrefix)
        }

        let delta = this - right
        var leftStr = format(".${sigDigits}g")
        var rightStr = right.format(".${sigDigits}g")
        var deltaStr = delta.format(".${sigDigits}g")

        while (leftStr == rightStr && deltaStr != "." && sigDigits <= 50) {
            sigDigits = Int64(ceil(Float64(sigDigits) * 3.0 / 2.0))
            leftStr = format(".${sigDigits}g")
            rightStr = right.format(".${sigDigits}g")
            deltaStr = delta.format(".${sigDigits}g")
        }

        return pp.pprintFloatDiff(
            addTrailingPointZeroIfNeeded(leftStr),
            addTrailingPointZeroIfNeeded(rightStr),
            addTrailingPointZeroIfNeeded(deltaStr),
            leftPrefix,
            rightPrefix)
    }
}

extend<T> Array<T> where T <: Comparable<T> {
    func max() {
        var result = this[0]
        for (e in this) {
            if (e > result) {
                result = e
            }
        }
        result
    }
}

extend PrettyPrinter {
    func pprintFloatDiff(leftStr: String, rightStr: String, deltaStrOpt: Option<String>, leftPrefix: String,
        rightPrefix: String): PrettyPrinter {
        let leftRightSize = UInt64([leftPrefix.size, rightPrefix.size, 4].max()) + 1
        let deltaStr = deltaStrOpt ?? return appendRightAligned(leftPrefix, leftRightSize)
            .append(": ")
            .colored(RED, leftStr)
            .newLine()
            .appendRightAligned(rightPrefix, leftRightSize)
            .append(": ")
            .colored(RED, rightStr)
            .newLine()

        let (commonPrefixLen, _) = OneLineDiffBuilder.commonPrefix(leftStr, rightStr)
        let size = max(leftRightSize, UInt64("delta".size) + 1)

        return appendRightAligned(leftPrefix, size)
            .append(": ")
            .append(leftStr[..commonPrefixLen])
            .colored(RED, leftStr[commonPrefixLen..])
            .newLine()
            .appendRightAligned(rightPrefix, size)
            .append(": ")
            .append(rightStr[..commonPrefixLen])
            .colored(RED, rightStr[commonPrefixLen..])
            .newLine()
            .appendRightAligned("delta", size)
            .append(": ")
            .colored(YELLOW, deltaStr)
            .newLine()
    }
}

extend Float16 <: AssertPrintableFloat<Float16> {}

extend Float32 <: AssertPrintableFloat<Float32> {}

extend Float64 <: AssertPrintableFloat<Float64> {}
