// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

package std.ast

main() {
    var raw = Token(TokenKind.MULTILINE_RAW_STRING, "body")
    raw.delimiterNum = 4
    raw.isSingleQuote = true
    let original = raw.pos
    let pos = Position(7, 5, 3)
    for (moved in [raw.addPosition(7, 5, 3), raw.addPosition(pos), raw.addPosition(ASTFormat_Position(7, 5, 3))]) {
        if (moved.pos != pos || moved.delimiterNum != 4 || !moved.isSingleQuote ||
            moved.kind != raw.kind || moved.value != raw.value || raw.pos != original) {
            throw Exception("Moving a raw token changed its spelling or original position")
        }
    }

    if (EXPR_LIST.contains("interpolation_expr") || EXPR_LIST.contains("str_interpolation_expr")) {
        throw Exception("Interpolation has no standalone expression builder")
    }
    let decl = FuncDecl(cangjieLex(#"func f() { "value = ${x}" }"#))
    if (!(decl.block.nodes[0] is LitConstExpr)) {
        throw Exception("Expected an interpolated string literal in a block")
    }
}
