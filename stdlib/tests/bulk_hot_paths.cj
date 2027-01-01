// Licensed under Apache-2.0 with Runtime Library Exception.

import std.collection.*
import std.convert.*
import std.io.*
import std.unittest.*

@Test
class BulkHotPaths {
    @TestCase
    func snapshotsFollowSlotOrder(): Unit {
        let map = HashMap<Int64, Int64>()
        for (n in [0, 6, 12, 24, 96, 2048]) {
            for (i in 0..n) { map.add(i, -i) }
            for (i in 0..n : 3) { map.remove(i) }
            let pairs = map.toArray()
            let keys = map.keys().toArray()
            let values = map.values().toArray()
            var pos = 0
            for ((k, v) in map) {
                @Assert(keys[pos], k)
                @Assert(values[pos], v)
                @Assert(pairs[pos][0], k)
                @Assert(pairs[pos][1], v)
                pos++
            }
            @Assert(pos, pairs.size)
            @Assert(pos, keys.size)
            @Assert(pos, values.size)
        }
        let it = map.iterator()
        map.reserve(65536)
        @AssertThrows[ConcurrentModificationException](it.next())
        let compact = HashMap<Int64, Int64>(map.toArray())
        @Assert(compact.capacity < map.capacity)
        @Assert(compact, map)
    }

    @TestCase
    func bulkAppendCapturesSourceBeforeGrowing(): Unit {
        for (cap in [0, 2, 4, 8]) {
            let list = ArrayList<String>(cap)
            list.add(all: ["!", "a", "b", "?"][1..3])
            let it = list.iterator()
            list.add(all: Array<String>())
            @Assert(it.next(), Some("a"))
            list.add(all: list)
            @AssertThrows[ConcurrentModificationException](it.next())
            @Assert(list.toArray(), ["a", "b", "a", "b"])
            let joined = list.flatMap({ _ => list })
            list.clear()
            @Assert(joined.size, 16)
            @Assert(joined[15], "b")
        }
    }

    @TestCase
    func slicedRunesRespectExactCapacity(): Unit {
        for (text in ["", "abc", "\u{7f}\u{80}\u{7ff}\u{800}\u{ffff}\u{10000}\u{10ffff}", "abcd" * 4096]) {
            let data = ("!" + text + "?").toRuneArray()
            let runes = data[1..data.size - 1]
            for (cap in [1, text.size + 1, 4 * runes.size + 1]) {
                let sb = StringBuilder(cap)
                sb.append("x")
                let snapshot = sb.toString()
                sb.append(runes)
                @Assert(snapshot, "x")
                @Assert(sb.toString(), "x" + text)
                if (cap >= text.size + 1) { @Assert(sb.capacity, cap) }
            }
        }
    }

    @TestCase
    func paddedDecimalChunks(): Unit {
        @Assert(Int64.Min.format("024"), "-00009223372036854775808")
        @Assert(Int64.Max.format("+"), "+9223372036854775807")
        @Assert(UInt64.Max.format("024"), "000018446744073709551615")
        @Assert(0i64.format("+6.3"), "  +000")
        @Assert(0u64.format("-6.3"), "000   ")
        var power = 1u64
        for (i in 0..20) {
            for (v in [power - 1, power, power + 1]) {
                let digits = v.toString()
                @Assert(v.format("024"), "0" * (24 - digits.size) + digits)
                @Assert(v.format("+"), "+" + digits)
            }
            if (i < 19) { power *= 10u64 }
        }
    }

    @TestCase
    func copyPreservesBlocksAndTail(): Unit {
        for (n in [0, 1, 4095, 4096, 4097, 1048579]) {
            let bytes = Array<Byte>(n + 3, { i => UInt8(i & 255) })
            let src = ByteBuffer(bytes)
            src.seek(Begin(3))
            let dst = ByteBuffer(1)
            dst.writeByte(42)
            @Assert(copy(src, to: dst), n)
            @Assert(src.position, n + 3)
            @Assert(dst.bytes()[0], 42u8)
            @Assert(dst.bytes()[1..], bytes[3..])
            let input = BufferedInputStream(ByteBuffer(bytes[3..]), 64)
            let sink = ByteBuffer(0)
            let output = BufferedOutputStream(sink, 257)
            @Assert(copy(input, to: output), n)
            output.flush()
            @Assert(sink.bytes(), bytes[3..])
        }
    }

    @TestCase
    func bufferedAlignmentAndPendingWrites(): Unit {
        let data = Array<Byte>(64, { i => UInt8(i) })
        let src = ByteBuffer(data)
        let input = BufferedInputStream(src, 8)
        let actual = Array<Byte>(64, repeat: 0)
        @Assert(input.read(actual[..16]), 16)
        @Assert(src.position, 16)
        @Assert(input.read(actual[16..35]), 19)
        @Assert(src.position, 40)
        @Assert(input.position, 35)
        @Assert(input.read(actual[35..]), 29)
        @Assert(actual, data)

        let dst = ByteBuffer()
        let output = BufferedOutputStream(dst, 8)
        output.write(data[..3])
        output.write(data[3..11])
        @Assert(dst.bytes(), data[..11])
        output.write(data[11..18])
        output.write(data[18..21])
        @Assert(dst.bytes(), data[..18])
        output.write(data[21..])
        @Assert(dst.bytes(), data)
    }

    @TestCase
    func overlappingByteBufferViews(): Unit {
        let data = Array<Byte>(9001, repeat: 0)
        let dst = ByteBuffer(data[1..])
        dst.setLength(0)
        for (i in 0..data.size) { data[i] = UInt8(i & 255) }
        let src = ByteBuffer(data[..9000])
        @Assert(copy(src, to: dst), 9000)
        // Each block sees the last byte written by the previous block.
        for (i in [0, 1, 4095, 4096, 4097, 8192, 8999]) {
            let expected = if (i > 0 && i % 4096 == 0) { 255u8 } else { UInt8(i & 255) }
            @Assert(dst.bytes()[i], expected)
        }
    }
}
