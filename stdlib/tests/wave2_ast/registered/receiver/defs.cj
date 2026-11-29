// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
macro package receiver

import std.ast.*

public macro CheckReceiver(input: Tokens): Tokens {
    // All lexing takes place in the macro host. The constructor must preserve
    // the actual receiver tokens, even if the host's declaration format omits it.
    for ((text, mode) in [("this @local!,", ASTMode.MODAL_FULL),
                          ("this @local?,", ASTMode.MODAL_HALF),
                          ("this @~local,", ASTMode.MODAL_NOT)]) {
        let tokens = cangjieLex(text)
        let node = ThisParam(tokens)
        let output = node.toTokens()
        if (node.modal.mode != mode || node.comma.kind != TokenKind.COMMA || output.size != tokens.size) {
            throw ASTException("Receiver modal or delimiter mismatch.")
        }
        for (i in 0..tokens.size) {
            if (output[i] != tokens[i]) { throw ASTException("Receiver token or position mismatch.") }
        }
    }
    let rejected = try {
        ThisParam(cangjieLex("this @local!, x: Int64"))
        false
    } catch (_: ASTException) { true }
    if (!rejected) { throw ASTException("Unexpected second parameter.") }
    return input
}
