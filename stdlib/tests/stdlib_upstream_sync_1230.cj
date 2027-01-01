// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
// Regressions for cangjie_runtime issues 1619 (Token lexing), 2976 (BigInt formatting) and 3061 (circular causedBy).
// The stack traces go to stderr: expect exactly two "causedBy chain too deep" lines and exit code 0.
import std.ast.*
import std.collection.ArrayList
import std.math.numeric.*

private func check(ok: Bool, message: String): Unit {
    if (!ok) { throw IllegalStateException(message) }
}

// Formats 2^shift and 2^shift - 1, whose digits are known for every radix 2^bits.
private func testBigIntFormat(): Unit {
    for ((spec, bits) in [("b", 1), ("o", 3), ("x", 4)]) {
        for (shift in 1..200) {
            let power = BigInt(1) << shift
            let head = ["1", "2", "4", "8"][shift % bits]
            let expected = head + "0" * (shift / bits)
            check(power.format(spec) == expected, "2^${shift} as ${spec}: ${power.format(spec)}")

            let digit = ["", "1", "", "7", "f"][bits]
            let rest = ["", "1", "3", "7"][shift % bits]
            let ones = rest + digit * (shift / bits)
            let value = power - BigInt(1)
            check(value.format(spec) == ones, "2^${shift} - 1 as ${spec}: ${value.format(spec)}")
        }
    }
}

// `>=>` and `>>=>` each split into `>` or `>>` and `=>`, also when another one follows immediately.
private func testLex(): Unit {
    for ((code, expected) in [("a >=> b", "a > => b"), (">=> >=>", "> => > =>"), (">>=> >=> b", ">> => > => b"),
        (">=> >>=> >=>", "> => >> => > =>")]) {
        let values = ArrayList<String>()
        for (token in cangjieLex(code)) {
            if (token.kind != TokenKind.END) { values.add(token.value) }
        }
        let actual = String.join(values.toArray(), delimiter: " ")
        check(actual == expected, "lex ${code}: ${actual}")
    }
}

private func testCircularCause(): Unit {
    let self = Exception("self")
    self.causedBy = self
    self.printStackTrace()

    let first = Exception("first")
    let second = Exception("second", first)
    first.causedBy = second
    first.printStackTrace()

    Exception("outer", Exception("inner")).printStackTrace()
}

main(): Int64 {
    testBigIntFormat()
    println("bigint format ok")
    testLex()
    println("lex ok")
    testCircularCause()
    println("circular cause ok")
    return 0
}
