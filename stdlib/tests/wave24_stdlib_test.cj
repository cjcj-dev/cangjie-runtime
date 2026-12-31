// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

package wave24

import std.argopt.*
import std.convert.*
import std.io.*
import std.math.numeric.*
import std.reflect.*
import std.regex.*
import std.unittest.*

private class ShortInput <: InputStream & Seekable {
    private var offset = 0
    ShortInput(let bytes: Array<Byte>, let reported: Int64) {}

    public prop remainLength: Int64 {
        get() { reported - offset }
    }

    public func seek(_: SeekPosition): Int64 {
        throw UnsupportedException()
    }

    public func read(buffer: Array<Byte>): Int64 {
        if (buffer.isEmpty() || remainLength <= 0) { throw IllegalArgumentException() }
        if (offset == bytes.size) { return 0 }
        buffer[0] = bytes[offset]
        offset++
        1
    }
}

private class Sink <: OutputStream & Resource {
    var closed = false
    public func write(_: Array<Byte>): Unit {}
    public func close(): Unit { closed = true }
    public func isClosed(): Bool { closed }
}

public open class Parent {
    public var x = 1
    public func value(): Int64 { x }
    public static func id(): Int64 { 1 }
}

public class Child <: Parent {}

@Test
class Wave24 {
    @TestCase
    func shortReadsAndEarlyEof(): Unit {
        let bytes = "Aé".toArray()
        for (reported in [bytes.size, bytes.size + 3, 0, -1]) {
            let expected = if (reported > 0) { "Aé" } else { "" }
            @Assert(readString(ShortInput(bytes, reported)), expected)
            let unchecked = unsafe { readStringUnchecked(ShortInput(bytes, reported)) }
            @Assert(unchecked, expected)
        }
        @AssertThrows[ContentFormatException](readString(ShortInput([65u8, 0xFFu8], 2)))
    }

    @TestCase
    func externallyClosedOutput(): Unit {
        let sink = Sink()
        let buffered = BufferedOutputStream(sink)
        sink.close()
        @Assert(buffered.isClosed())
        @AssertThrows[IOException](buffered.write([1u8]))
        @AssertThrows[IOException](buffered.writeByte(1))
        let memory = ByteBuffer()
        let open = BufferedOutputStream(memory)
        open.writeByte(1)
        open.flush()
        @Assert(memory.length, 1)
    }

    @TestCase
    func trailingCaptures(): Unit {
        for (n in [0, 1, 64]) {
            let regex = Regex("a" + "(b)" * n + "(?<tail>c)?", [])
            let input = "a" + "b" * n
            let md = regex.find(input, group: true).getOrThrow()
            @Assert(md.groupCount(), n + 1)
            @Assert(md.matchString("tail"), "")
            @Assert(md.matchString(n + 1), "")
            @Assert(md.matchPosition("tail").start, -1)
            @Assert(md.matchPosition(n + 1).end, -1)
            @AssertThrows[IllegalArgumentException](md.matchString(n + 2))
            @AssertThrows[IllegalArgumentException](md.matchString("unknown"))
            let disabled = regex.findAll(input)[0]
            @Assert(disabled.groupCount(), n + 1)
            @AssertThrows[IllegalArgumentException](disabled.matchString("tail"))
            @Assert(regex.find(input).getOrThrow().groupCount(), n + 1)
            @Assert(regex.findAll(input + "c", group: true)[0].matchString("tail"), "c")
        }
    }

    @TestCase
    func newRegionStartsWithOriginalInput(): Unit {
        let shrinking = Regex("aaaa", []).matcher("aaaa")
        @Assert(shrinking.replace("X"), "X")
        @Assert(shrinking.setRegion(0, 4).replace("Y"), "Y")
        let growing = Regex("a", []).matcher("aa")
        @Assert(growing.replace("XXX"), "XXXa")
        @Assert(growing.setRegion(0, 2).replace("Y"), "Ya")
    }

    @TestCase
    func emptySubject(): Unit {
        @Assert(Regex("", []).replace("", "X"), "X")
        @Assert(Regex("a", []).replace("", "X", 0), "")
        @AssertThrows[IndexOutOfBoundsException](Regex("", []).replace("", "X", 1))
        @AssertThrows[IndexOutOfBoundsException](Regex("", []).replace("a", "X", 1))
    }

    @TestCase
    func subtypeReceiver(): Unit {
        let base = ClassTypeInfo.of<Parent>()
        let obj = Child()
        let field = base.getInstanceVariable("x")
        @Assert((field.getValue(obj) as Int64).getOrThrow(), 1)
        field.setValue(obj, 7)
        let method = base.getInstanceFunction("value", [])
        @Assert((method.apply(obj, []) as Int64).getOrThrow(), 7)
        @AssertThrows[IllegalTypeException](method.apply("x", []))
        @AssertThrows[IllegalTypeException](field.getValue("x"))
        let wrong = TypeInfo.of<Child>()
        let fn = base.getStaticFunction("id", [])
        let err = @AssertThrows[IllegalArgumentException](fn.apply(wrong, []))
        @Assert(err.message, "Invalid type info: expected '${base.qualifiedName}', got '${wrong.qualifiedName}'.")
    }

    @TestCase
    func nestedTypeNames(): Unit {
        // The failed enum lookup reports exactly which prefix the parser selected.
        let name = "wave24.MissingEnum"
        for (signature in ["Item<std.io.ByteBuffer>", "Item<Array<(Int64)->std.io.ByteBuffer>>"]) {
            let err = @AssertThrows[IllegalTypeException](EnumConstructorInfo.get(name + "." + signature))
            @Assert(err.message.endsWith("but got '${name}'."))
        }
        // Unsupported function types must reach lookup with the entire arrow intact.
        let missing = @AssertThrows[InfoNotFoundException](TypeInfo.get("Array<(Int64)->Missing>"))
        @Assert(missing.message.contains("(Int64)->Missing"))
    }

    @TestCase
    func nativeMinimumAndNegativeZero(): Unit {
        @Assert(BigInt(IntNative.Min), BigInt(Int64(IntNative.Min)))
        let err = @AssertThrows[IllegalArgumentException](BigInt(false, [0u8]))
        @Assert(err.message.contains("sign is false"))
    }

    @TestCase
    func runeRangeBoundaries(): Unit {
        @Assert((r'\0'..r'\0').iterator().next().isNone())
        for (last in [r'\u{D7FF}', r'\u{10FFFF}']) {
            let it = (last..=last).iterator()
            @Assert(it.next().getOrThrow(), last)
            @Assert(it.next().isNone())
        }
    }

    @TestCase
    func dashAndRuneLiterals(): Unit {
        @Assert(parseArguments(["-", "--", "-a"], []).nonOptions, ["-", "-a"])
        for (invalid in ["'''", #"'\'"#]) {
            @Assert(Rune.tryParse(invalid).isNone())
            @AssertThrows[IllegalArgumentException](Rune.parse(invalid))
        }
        @Assert(Rune.parse(#"'\''"#), r'\'')
        @Assert(Rune.parse(#"'\\'"#), r'\\')
    }
}
