// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

import std.fs.*
import std.io.*
import std.time.*

private func check(ok: Bool, message: String) {
    if (!ok) { throw IllegalStateException(message) }
}

private func expect<E>(action: () -> Unit) where E <: Exception {
    try {
        action()
    } catch (_: E) { return }
    throw IllegalStateException("Expected an exception")
}

private func dates() {
    let dt = DateTime.ofUTC(year: 2024, month: 2, dayOfMonth: 29, hour: 23, minute: 4, second: 5,
        nanosecond: 123004000)
    let rfc = "Thu, 29 Feb 2024 23:04:05 UTC"
    check(dt.format(DateTimeFormat.RFC1123) == rfc, "RFC1123")
    check(DateTime.parse(rfc, DateTimeFormat.RFC1123) == dt.addNanoseconds(-123004000), "parse RFC1123")
    check(dt.format(DateTimeFormat.RFC3339) == "2024-02-29T23:04:05Z", "RFC3339")
    check(dt.toString() == "2024-02-29T23:04:05.123004Z", "trim fraction")
    check(DateTime.parse(dt.toString()) == dt, "fractional seconds round trip")
    check(dt.format("yyyy-MM-dd HH:mm:ss.SSS") == "2024-02-29 23:04:05.123004000", "nanoseconds")
    check(dt.format("yyyy-MM-dd HH:mm:ss.S") == "2024-02-29 23:04:05.123", "milliseconds")
    check(dt.format("S SS SSS") == "123 123004 123004000", "fraction widths")
    check(dt.format("yyyy/MM/dd") == "2024/02/29", "slashes")
    check(dt.format("w ww www wwww M MM MMM MMMM D DD hh:mm a") ==
        "4 04 Thu Thursday 2 02 Feb February 60 060 11:04 PM", "names and widths")
    check(dt.format("G GG GGG O OO OOO OOOO Z ZZ ZZZ ZZZZ") ==
        "A AD Anno Domini +00 +00:00 +00:00:00 Z GMT+0 GMT+00:00 GMT+00:00:00 GMT+00:00", "GMT")
    check(dt.format("") == "", "empty format")
    let custom = "yyyy年MM月dd日🌿 hh:mm:ss.SSS a OOOO"
    check(DateTime.parse(dt.format(custom), custom) == dt, "UTF-8 separators")
    let before = DateTime.ofUTC(year: -4, month: 2, dayOfMonth: 29)
    check(before.format("yyyy/MM/dd") == "-0004/02/29", "negative leap year")
    check(before.toString() == "-0004-02-29T00:00:00Z" && DateTime.tryParse(before.toString()) == Some(before),
        "default negative year round trip")
    check(before.format("y yyy") == "-0004 -0004", "year token minimum width")
    let short = DateTime.ofUTC(year: -2025, month: 2, dayOfMonth: 1)
    check(short.format("yy") == "-25" && DateTime.parse(short.format("yy-MM-ddOOOO"), "yy-MM-ddOOOO") == short,
        "signed short year")
    check(DateTime.parse("-0004-02-29T00:00:00Z") == before, "negative year")
    check(DateTime.ofUTC(year: 12345, month: 1, dayOfMonth: 1).format("yyyy-MM-dd") == "12345-01-01",
        "expanded year")
    check(DateTime.ofUTC(year: 2005, month: 1, dayOfMonth: 1).format("yy") == "5", "legacy short year")
    check(DateTime.ofUTC(year: 2000, month: 2, dayOfMonth: 29).format("DD") == "060", "leap century")
    let local = dt.inTimeZone(TimeZone("offset", Duration.second * 20715))
    check(local.format(DateTimeFormat.RFC3339) == "2024-03-01T04:49:20+05:45:15", "offset with seconds")
    check(DateTime.parse(local.toString()) == dt, "offset round trip")
    let west = dt.inTimeZone(TimeZone("west", Duration.minute * -210))
    check(west.format("O OO OOO OOOO") == "-03 -03:30 -03:30:00 -03:30", "negative offset")
    for (bad in ["1900-02-29T00:00:00Z", "2024-04-31T00:00:00Z", "2023-02-29T00:00:00Z",
        "2024-12-01T24:00:00Z", "2024-01-01T00:60:00Z", "2024-01-01T00:00:60Z",
        "2024-01-01T00:00:00Z!", "2024-01-01T00:00:00+26:00", ""]) {
        check(DateTime.tryParse(bad).isNone(), "invalid date ${bad}")
    }
    expect<IllegalArgumentException> { dt.format("yyyy-MMMMM"); () }
    expect<IllegalArgumentException> { DateTime.parse("bad", "yyyy-MMMMM"); () }
    expect<TimeParseException> { DateTime.parse("2024-01-01 01", "yyyy-MM-dd dd"); () }
}

private class ShortInput <: InputStream {
    let data: ByteBuffer
    let limit: Int64
    init(bytes: Array<Byte>, limit: Int64) {
        data = ByteBuffer(bytes)
        this.limit = limit
    }
    public func read(buf: Array<Byte>): Int64 {
        data.read(buf[..min(buf.size, limit)])
    }
}

private func streams() {
    for (n in [0, 1, 4, 8]) {
        let buffer = ByteBuffer(8)
        buffer.write(("x" * n).toArray())
        buffer.setLength(9)
        check(buffer.length == 9 && buffer.capacity >= 9 && buffer.bytes()[8] == 0, "grow from ${n}")
        buffer.seek(Begin(1))
        buffer.setLength(32)
        check(buffer.position == 1 && buffer.length == 32 && buffer.capacity >= 32, "grow with cursor")
        buffer.seek(Begin(64))
        buffer.setLength(48)
        check(buffer.position == 48 && buffer.length == 48 && buffer.capacity >= 48, "clamp cursor on growth")
    }
    let text = "中🌲é" * 600
    for (chunk in [1, 2, 3, 7, 8, 15, 4095, 4096]) {
        let reader = StringReader(ShortInput(("foo\r\n\r" + text + "\nbar\r尾").toArray(), chunk))
        let first = reader.readln()
        check(reader.readln() == Some(""), "bare CR")
        check(reader.readln() == Some(text), "split UTF-8 at ${chunk}")
        check(reader.readln() == Some("bar"), "bare CR before text")
        check(reader.readToEnd() == "尾" && reader.readln().isNone(), "last line")
        check(first == Some("foo"), "retained line")
    }
    for (i in 0..32) {
        let prefix = "a" * i
        let input = StringReader(ByteBuffer((prefix + "🌲\r\n" + prefix + "\n").toArray()))
        check(input.readln() == Some(prefix + "🌲") && input.readln() == Some(prefix), "delimiter ${i}")
        let invalid = StringReader(ByteBuffer(prefix.toArray().concat([0xFFu8, 10u8])))
        expect<ContentFormatException> { invalid.readln(); () }
    }
    let raw = ("header\n" + text).toArray()
    let reader = StringReader(ByteBuffer(raw))
    reader.readln()
    let saved = reader.readToEnd()
    raw.fill(0)
    check(saved == text && reader.readToEnd() == "", "private remainder")
    let broken = StringReader(ShortInput([0x61u8, 0x0Au8, 0xF0u8, 0x9Fu8], 1))
    broken.readln()
    expect<ContentFormatException> { broken.readToEnd(); () }
    let src = ShortInput(text.toArray(), 5)
    let input = BufferedInputStream(src, 8)
    let dest = Array<Byte>(text.size, repeat: 0)
    check(input.read(dest) == text.size && String.fromUtf8(dest) == text, "short reads")
    let buf = ByteBuffer(0)
    let writer = StringWriter(buf)
    for (n in [0, 1, 4095, 4096, 4097]) {
        writer.writeln("x" * n)
    }
    writer.write(text)
    writer.flush()
    let result = StringReader(buf)
    for (n in [0, 1, 4095, 4096, 4097]) {
        check(result.readln() == Some("x" * n), "writer boundary ${n}")
    }
    check(result.readToEnd() == text, "writer bulk")
}

private func files(dir: String) {
    let temp = File.createTemp(dir)
    let path = temp.info.path
    temp.close()
    try {
        check(File.readFrom(path).isEmpty(), "empty file")
        for (n in [1, 512, 4096, 8193, 131072, 131073, 4194321]) {
            let data = Array<Byte>(n, {i => Byte(i % 251)})
            File.writeTo(path, data)
            check(File.readFrom(path) == data, "file size ${n}")
            try (f = File(path, Read)) {
                f.seek(Begin(1))
                check(readToEnd(f) == data[1..], "read from cursor ${n}")
            }
        }
    } finally {
        remove(path)
    }
}

// Optional second argument is a FIFO fed with 10000 copies of "pipe\n".
main(args: Array<String>) {
    dates()
    streams()
    files(args[0])
    if (args.size > 1) {
        check(String.fromUtf8(File.readFrom(args[1])) == "pipe\n" * 10000, "FIFO")
    }
    println("PASS dates, streams and files")
}
