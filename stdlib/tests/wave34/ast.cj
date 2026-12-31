/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2027. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

package std.ast

func identifiers(names: Array<String>): Tokens {
    Tokens(Array<Token>(names.size, {i => Token(TokenKind.IDENTIFIER, names[i])}))
}

func holds(tokens: Tokens, names: Array<String>): Bool {
    if (tokens.size != names.size) {
        return false
    }
    for (i in 0..names.size where tokens[i].value != names[i]) {
        return false
    }
    true
}

func isRaw(source: String, value: String, delimiterNum: UInt16): Bool {
    let tokens = source.toTokens()
    tokens.size == 1 && tokens[0].kind == TokenKind.MULTILINE_RAW_STRING && tokens[0].value == value &&
        tokens[0].delimiterNum == delimiterNum
}

main(): Int64 {
    runCase("removing from an operand keeps the concatenation") {
        let left = identifiers(["a"])
        let joined = left + identifiers(["b"])
        left.remove(0)
        holds(joined, ["a", "b"]) && left.size == 0
    }
    runCase("appending to an operand keeps the concatenation") {
        let left = identifiers(["a"])
        let right = identifiers(["b"])
        let joined = left + right
        left.append(Token(TokenKind.IDENTIFIER, "x"))
        right.append(Token(TokenKind.IDENTIFIER, "y"))
        holds(joined, ["a", "b"])
    }
    runCase("appending to a nested concatenation keeps the outer one") {
        let inner = identifiers(["a"]) + identifiers(["b"])
        let outer = inner + identifiers(["c"])
        inner.append(Token(TokenKind.IDENTIFIER, "x"))
        holds(outer, ["a", "b", "c"]) && holds(inner, ["a", "b", "x"])
    }
    runCase("self append is not cyclic") {
        let left = identifiers(["a"])
        let joined = left + identifiers(["b"])
        joined.append(joined)
        left.remove(0)
        holds(joined, ["a", "b", "a", "b"])
    }
    runCase("append and slice a concatenation") {
        let joined = identifiers(["a"]) + identifiers(["b"])
        joined.append(identifiers(["c"])).append(Token(TokenKind.IDENTIFIER, "d"))
        holds(joined, ["a", "b", "c", "d"]) && holds(joined[1..3], ["b", "c"])
    }
    runCase("empty raw strings") { isRaw("#\"\"#", "", 1) && isRaw("##\"\"##", "", 2) }
    runCase("non-empty and malformed raw strings") {
        isRaw("##\"a\"##", "a", 2) && "##\"##".toTokens()[0].kind == TokenKind.STRING_LITERAL &&
            "####".toTokens()[0].kind == TokenKind.STRING_LITERAL
    }
    runCase("text with more hashes than a delimiter can hold") {
        let text = "#" * 65536
        let tokens = text.toTokens()
        tokens.size == 1 && tokens[0].kind == TokenKind.STRING_LITERAL && tokens[0].value == text
    }
    failures
}
