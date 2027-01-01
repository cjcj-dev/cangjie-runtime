// Copyright (c) Huawei Technologies Co., Ltd. 2027. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

import std.ast.*
import std.collection.*
import std.convert.*
import std.net.{IPAddress, IPv6Address}
import std.reflect.*
import std.runtime.getUsedHeapSize
import std.unittest.*

@Test
class UpstreamDecember {
    @TestCase
    func importRoundTrip(): Unit {
        // Tokens built at the same site may share their position.
        for (prefix in ["public ", "protected ", "internal ", ""]) {
            let source = prefix + "import base.*"
            let input = Tokens()
            for (t in cangjieLex(source) where t.kind != TokenKind.END) {
                input.append(Token(t.kind, t.value))
            }
            @Assert(parseProgram(input).toTokens().toString().trimAscii(), source)
        }
    }

    @TestCase
    func multilineTokens(): Unit {
        for (newline in ["\n", "\r\n"]) {
            let t = ("\"\"\"" + newline + "\u{4e2d}\"\"\"").toTokens()[0]
            @Assert(t.kind == TokenKind.MULTILINE_STRING)
            @Assert(t.value, "\u{4e2d}")
        }
        @Assert("##\"\u{4e2d}\"##".toTokens()[0].value, "\u{4e2d}")
    }

    @TestCase
    func interpolationComments(): Unit {
        let hole = #"${1 /* /* inner */ } " */ + 2}"#
        @Assert(Token(TokenKind.STRING_LITERAL, hole).toTokens().toString(), "\"" + hole + "\"")
        for (newline in ["\n", "\r\n"]) {
            let broken = #"${1 /*"# + newline + "*/}"
            @Assert(Token(TokenKind.STRING_LITERAL, broken).toTokens().toString() != "\"" + broken + "\"")
        }
    }

    @TestCase
    func globalUnicast(): Unit {
        for (addr in ["100.64.0.0", "100.127.255.255", "::ffff:127.0.0.1", "::10.0.0.1", "fc00::1", "fdff::1",
            "2001:db8::1", "3fff:fff::1", "100::1", "64:ff9b::1", "2001::1", "2002::1", "fec0::1", "2001:2::1",
            "2001:1f::1", "2001:2f::1"]) {
            @Assert(!IPAddress.parse(addr).isGlobalUnicast())
        }
        for (addr in ["100.63.255.255", "100.128.0.0", "::ffff:8.8.8.8", "::8.8.8.8", "3fff:1000::", "2001:2:1::"]) {
            @Assert(IPAddress.parse(addr).isGlobalUnicast())
        }
        let a = IPv6Address.localhost.scope(1)
        let b = IPv6Address.localhost.scope(2)
        @Assert(a <= b && !(b <= a))
    }

    @TestCase
    func defaultMapInsertion(): Unit {
        let m: Map<Int64, String> = TreeMap<Int64, String>()
        @Assert(m.addIfAbsent(7, "first").isNone())
        @Assert(m.addIfAbsent(7, "second"), Some("first"))
        @Assert(m[7], "first")
    }

    @TestCase
    func removeOwnKeys(): Unit {
        let hm = HashMap<Int64, Int64>()
        let tm = TreeMap<Int64, Int64>()
        let hs = HashSet<Int64>()
        let ts = TreeSet<Int64>()
        for (i in 0..40) {
            hm.add(i, i)
            tm.add(i, i)
            hs.add(i)
            ts.add(i)
        }
        for (_ in 0..2) {
            hm.remove(all: hm.keys())
            tm.remove(all: tm.keys())
            hs.remove(all: hs)
            ts.remove(all: ts)
            @Assert(hm.isEmpty() && tm.isEmpty() && hs.isEmpty() && ts.isEmpty())
        }
    }

    @TestCase
    func rejectTruncatedNames(): Unit {
        @AssertThrows[InfoNotFoundException](PackageInfo.get("std.core\0extra"))
        @AssertThrows[InfoNotFoundException](TypeInfo.get("std.core.String\0extra"))
        @AssertThrows[InfoNotFoundException](TypeInfo.get("Array\0extra<Int64>"))
    }

    @TestCase
    func tupleArguments(): Unit {
        let info = (TypeInfo.of<(Int64, String)>() as TupleTypeInfo).getOrThrow()
        let args: Array<Any> = [false, 42, "ok", true]
        let tuple = (info.construct(args[1..3]) as (Int64, String)).getOrThrow()
        @Assert(tuple[0], 42)
        @Assert(tuple[1], "ok")
        @AssertThrows[IllegalArgumentException](info.construct(args))
    }

    @TestCase
    func closeCopies(): Unit {
        let p = LibC.malloc<UInt8>().asResource()
        let s = unsafe { LibC.mallocCString("value").asResource() }
        let a = p
        let b = s
        @Assert(!p.isClosed() && !s.isClosed())
        let first = spawn { a.close(); b.close() }
        p.close()
        s.close()
        first.get()
        @Assert(p.isClosed() && s.isClosed() && a.isClosed() && b.isClosed())
    }

    @TestCase
    func formatLimits(): Unit {
        @AssertThrows[IllegalArgumentException](Int64(1).format(".100001"))
        try {
            let _ = Int64(1).format("\t\n\0" * 1024)
            @Assert(false)
        } catch (e: IllegalArgumentException) {
            @Assert(e.message.contains("\\t\\n\\0" * 1024))
        }
    }

    @TestCase
    func heapSize(): Unit {
        @Assert(getUsedHeapSize() >= 0)
    }
}
