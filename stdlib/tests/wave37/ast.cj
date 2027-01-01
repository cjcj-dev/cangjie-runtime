// Copyright (c) Huawei Technologies Co., Ltd. 2027. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

// Compile with the package sources and tests/wave34/check.cj under the same package declaration.
package std.ast

// Stop at the first sizing read, without allocating a multi-gigabyte sequence.
private class LargeTokens <: Tokens {
    public override prop size: Int64 {
        get() { Int64(UInt32.Max) + 2 }
    }

    public override func get(index: Int64): Token {
        throw IllegalStateException("Reached sizing at index ${index}")
    }
}

private func rejects<E>(action: () -> Unit): Bool where E <: Exception {
    try {
        action()
    } catch (_: E) {
        return true
    }
    false
}

main(): Int64 {
    runCase("refresh both children into an independent sequence") {
        let left = Token(TokenKind.IDENTIFIER, "a").addPosition(3, 4, 5)
        let right = Token(TokenKind.IDENTIFIER, "b").addPosition(6, 7, 8)
        let joined = left + right
        let refreshed = refreshTokensPosition(joined)
        joined.append(left)
        // Without a macro host, refresh copies each token's own position.
        refreshed.size == 2 && refreshed[0] == left && refreshed[1] == right
    }
    runCase("indirect append snapshots both operands") {
        let a = Token(TokenKind.IDENTIFIER, "a")
        let b = Token(TokenKind.IDENTIFIER, "b")
        let joined = a + b
        let nested = joined + a
        joined.append(nested)
        var values = ""
        for (token in joined) {
            values += token.value
        }
        values == "ababa" && joined.size == 5 && joined[4] == a && nested.size == 3
    }
    runCase("closed slice endpoints") {
        let joined = Token(TokenKind.ADD) + Token(TokenKind.SUB)
        joined[0..=1].size == 2 &&
            rejects<IndexOutOfBoundsException>({ => joined[0..=2]; () }) &&
            rejects<IndexOutOfBoundsException>({ => joined[0..=Int64.Max]; () })
    }
    runCase("truncated header") {
        var ok = Tokens(Array<UInt8>()).size == 0
        for (n in 1..4) {
            ok = ok && rejects<IllegalArgumentException>({ => Tokens(Array<UInt8>(n, repeat: 0)); () })
        }
        ok
    }
    runCase("truncated fields, payload and raw delimiter") {
        var raw = Token(TokenKind.MULTILINE_RAW_STRING, "é")
        raw.delimiterNum = 3
        let bytes = Tokens([raw]).toBytes()
        var ok = Tokens(bytes)[0].delimiterNum == 3
        for (n in 4..bytes.size) {
            ok = ok && rejects<IllegalArgumentException>({ => Tokens(bytes[..n]); () })
        }
        for (i in 6..10) {
            bytes[i] = 0xff
        }
        ok && rejects<IllegalArgumentException>({ => Tokens(bytes); () })
    }
    runCase("reject unrepresentable counts before sizing") {
        rejects<IllegalArgumentException>({ => LargeTokens().toBytes(); () })
    }
    runCase("suffix count just above and at UInt32.Max") {
        let large = LargeTokens()
        rejects<IllegalArgumentException>({ => large.toBytes(1); () }) &&
            rejects<IllegalStateException>({ => large.toBytes(2); () })
    }
    runCase("compare token kinds and values across ignored tokens") {
        let name = Token(IDENTIFIER, "v")
        let padded = Tokens([Token(NL), name.addPosition(1, 2, 3), Token(END)])
        compareTokens(padded, Tokens(name)) && compareTokens(Tokens(name), padded) &&
            !compareTokens(padded, Tokens(Token(IDENTIFIER, "w"))) &&
            !compareTokens(padded, Tokens()) && !compareTokens(Tokens(), padded)
    }
    failures
}
