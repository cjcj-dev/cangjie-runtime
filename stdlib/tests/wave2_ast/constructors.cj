// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
import std.ast.*

var failed = false

func check(name: String, ok: Bool) {
    println("ASSERT ${name} ${if (ok) { "PASS" } else { "FAIL" }}")
    if (!ok) { failed = true }
}

main(): Int64 {
    check("single parameter", FuncParam(cangjieLex("x: Int64")).identifier.value == "x")
    let rejected = try {
        FuncParam(cangjieLex("x: Int64, y: Int64"))
        false
    } catch (_: ASTException) { true }
    check("extra parameter rejected", rejected)
    let receiver = try {
        let tp = ThisParam(cangjieLex("this @local!"))
        tp.modal.mode == ASTMode.MODAL_FULL
    } catch (_: ASTException) { false }
    check("receiver constructed", receiver)
    let only = try {
        ThisParam(cangjieLex("this @local!, x: Int64"))
        false
    } catch (_: ASTException) { true }
    check("extra receiver parameter rejected", only)
    let decl = FuncDecl(cangjieLex("func dummy(this @local!, x: Int64) {}"))
    let tp = decl.thisParam.getOrThrow()
    check("receiver owns comma", tp.toTokens()[tp.toTokens().size - 1].kind == TokenKind.COMMA)
    var commas = 0
    for (t in decl.toTokens()) {
        if (t.kind == TokenKind.COMMA) { commas++ }
    }
    check("one separator in declaration", commas == 1)
    return if (failed) { 1 } else { 0 }
}
