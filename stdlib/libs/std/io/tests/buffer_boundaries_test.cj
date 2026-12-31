// Copyright (c) Huawei Technologies Co., Ltd. 2027. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

import std.io.*
import std.unittest.*

private class TestSink <: OutputStream & Resource {
    var closes = 0
    var failClose = false

    public func write(_: Array<Byte>): Unit {}
    public func isClosed(): Bool { closes > 0 && !failClose }
    public func close(): Unit {
        closes++
        if (failClose) { throw IOException("close failed") }
    }
}

@Test
class BufferBoundaries {
    @TestCase
    func emptyWritePreservesSparsePosition(): Unit {
        let buffer = ByteBuffer(4)
        buffer.writeByte(1)
        for (pos in [3, 8]) {
            buffer.seek(Begin(pos))
            buffer.write([])
            @Assert(buffer.position, pos)
            @Assert(buffer.length, 1)
            @Assert(buffer.capacity, 4)
        }
        buffer.writeByte(2)
        @Assert(buffer.length, 9)
    }

    @TestCase
    func capacityAndOverflowFollowReserveContract(): Unit {
        let buffer = ByteBuffer(4)
        buffer.writeByte(1)
        buffer.reserve(4)
        @Assert(buffer.capacity, 8)
        @AssertThrows[OverflowException](ByteBuffer(1).reserve(Int64.Max))
        @AssertThrows[OverflowException](buffer.reserve(Int64.Max))
        buffer.seek(Begin(Int64.Max))
        @AssertThrows[OverflowException](buffer.reserve(1))
        @Assert(buffer.seek(End(0)), 1)
    }

    @TestCase
    func growthLeavesRoomForTheLastByte(): Unit {
        // Also exercises saturation when the test build limits capacity to 11.
        let buffer = ByteBuffer(10)
        buffer.write(Array<Byte>(10, repeat: 1))
        buffer.reserve(1)
        @Assert(buffer.capacity >= 11)
        buffer.writeByte(2)
        @Assert(buffer.length, 11)
        @Assert(buffer.bytes()[10], 2)
    }

    @TestCase
    func knownEofPrecedesEmptyRead(): Unit {
        let buffer = ByteBuffer()
        @Assert(buffer.read([]), 0)
        @Assert(buffer.readByte().isNone())
        let input = BufferedInputStream(buffer)
        @AssertThrows[IllegalArgumentException](input.read([]))
        @Assert(input.readByte().isNone())
        @Assert(input.read([]), 0)
    }

    @TestCase
    func closeFailureIsTerminal(): Unit {
        let sink = TestSink()
        sink.failClose = true
        let out = BufferedOutputStream(sink)
        @AssertThrows[IOException](out.close())
        @Assert(out.isClosed())
        @AssertThrows[IOException](out.writeByte(1))
        out.close()
        @Assert(sink.closes, 1)
        out.reset(TestSink())
        out.writeByte(2)
        out.close()
    }

    @TestCase
    func writerRespectsExternalClose(): Unit {
        let sink = TestSink()
        let writer = StringWriter(sink)
        sink.close()
        @ExpectThrows[IOException](writer.write(""))
        @ExpectThrows[IOException](writer.write(42i64))
        @ExpectThrows[IOException](writer.write(r'é'))
        @ExpectThrows[IOException](writer.writeln())
        @ExpectThrows[IOException](writer.writeln("x"))
    }
}

@When[local_mode_api == "on"]
@Test
func localEmptyWritePreservesLength(): Unit {
    let buffer: ByteBuffer @local! = ByteBuffer(4) @local!
    let empty: Array<Byte> @local! = Array<Byte>() @local!
    buffer.write([1])
    buffer.seek(Begin(8))
    buffer.write(empty)
    let end = buffer.seek(End(0))
    @Assert(end, 1)
}
