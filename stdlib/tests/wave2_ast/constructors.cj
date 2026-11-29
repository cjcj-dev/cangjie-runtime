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
    let nested = FuncParam(cangjieLex("x!: (Int64, Int64) = (1, 2)"))
    check("nested type and default", nested.identifier.value == "x" && nested.expr.toTokens().size == 5)
    check("constructor member syntax", FuncParam(cangjieLex("let x: Int64")).isMemberParam())
    let trailing = try {
        FuncParam(cangjieLex("x: Int64) {} func extra("))
        false
    } catch (_: ASTException) { true }
    check("trailing declaration rejected", trailing)
    let syntax = try {
        ThisParam(cangjieLex("this @local! :"))
        false
    } catch (_: ASTException) { true }
    check("receiver syntax diagnostic", syntax)
    let first = cangjieLex("func first() {}")
    let (_, next) = parseDeclFragment(first + cangjieLex("func second() {}"))
    check("successful fragment boundary", next == first.size)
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
