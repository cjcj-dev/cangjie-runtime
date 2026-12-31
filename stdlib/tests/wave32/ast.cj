// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

package std.ast

var failures = 0

func check(name: String, literal: String, kind: TokenKind, value: String, delimiterNum: UInt16): Unit {
    try {
        let token = literal.toTokens()[0]
        if (token.kind == kind && token.value == value && token.delimiterNum == delimiterNum) {
            return
        }
        println("FAIL ${name}: value '${token.value}', delimiters ${token.delimiterNum}")
    } catch (e: Exception) {
        println("FAIL ${name}: ${e}")
    }
    failures++
}

main(): Int64 {
    let multiline = TokenKind.MULTILINE_STRING
    let raw = TokenKind.MULTILINE_RAW_STRING
    check("multiline ASCII", "\"\"\"\nabc\"\"\"", multiline, "abc", 1)
    check("multiline two-byte rune", "\"\"\"\n\u{e9}\"\"\"", multiline, "\u{e9}", 1)
    check("multiline four-byte runes", "\"\"\"\n\u{1F600}\u{1F600}\"\"\"", multiline, "\u{1F600}\u{1F600}", 1)
    check("raw ASCII", "#\"abc\"#", raw, "abc", 1)
    check("raw two-byte rune", "##\"\u{e9}\"##", raw, "\u{e9}", 2)
    check("raw four-byte rune", "#\"\u{1F600}\"#", raw, "\u{1F600}", 1)
    failures
}
