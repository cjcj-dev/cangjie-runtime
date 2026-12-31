// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

protected package std.deriving.impl

import std.ast.*
import std.deriving.api.*
import std.deriving.resolve.Types

class Demo <: Deriving {
    public prop name: String { get() { "Demo" } }
    public prop description: String { get() { "Demo" } }
    public prop supportedInterfaces: Array<QualifiedName> {
        get() { [QualifiedName("demo.A"), QualifiedName("demo.B"), QualifiedName("other.B")] }
    }
    public func queryInterfaceInfo(name: QualifiedName): DerivingInterfaceInfo {
        DerivingInterfaceInfo(name, [], GenericsInjector.noGenerics())
    }
    public func derive(input: Tokens, _: DerivingTarget, _: Logger): Tokens { input }
}

func checkRegistry() {
    registerDeriving(Demo())
    let a = Identifier(Token(TokenKind.IDENTIFIER, "A").addPosition(1, 2, 3))
    let resolved = resolveInterface(a)
    if (interfacesBySimpleName("A").size != 1 || resolved.name != "demo.A" || resolved.simpleName.pos != a.token.pos) {
        throw Exception("Unique interface name must resolve once and retain its position")
    }
    if (interfacesBySimpleName("B").size != 2 || resolveInterface(Identifier("B")).name != "std.core.B") {
        throw Exception("Distinct qualified names must remain ambiguous")
    }
}

func checkTypes() {
    let plain = RefType(quote(F))
    let x = RefType(quote(F<X>))
    let xy = RefType(quote(F<X, Y>))
    if (Types.isSame(x, plain) || Types.isSame(plain, x) || Types.isSame(x, xy) ||
        Types.isSame(x, RefType(quote(F<Y>))) || !Types.isSame(x, RefType(quote(F<X>)))) {
        throw Exception("Reference type equality must compare all type arguments")
    }
}

func checkCursor() {
    let empty = PushbackTokensIterator(Tokens())
    empty.rewindTo(empty.mark())
    let it = PushbackTokensIterator(quote(x))
    let start = it.mark()
    it.next()
    let end = it.mark()
    it.pushback()
    it.rewindTo(end)
    if (it.peek().isSome() || it.next().isSome() || it.slice(start, end).size != 1) {
        throw Exception("Restored cursor must be at the end")
    }
    it.rewindTo(start)
    if (it.next().getOrThrow().value != "x") { throw Exception("Cannot rewind to the start") }
    for (invalid in [-1, 2]) {
        try {
            unsafe { it.rewindTo(invalid) }
            throw Exception("Accepted an invalid cursor")
        } catch (_: IndexOutOfBoundsException) {}
    }
}

main() {
    checkRegistry()
    checkTypes()
    checkCursor()
}
