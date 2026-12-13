/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 */

import std.unittest.*

const s32 = "01234567890123456789012345678901"
const s32a = "0123456789012345" + "6789012345678901"
const s32b = "01234567890123456789012345678902"
const s64a = s32 + s32a
const s64b = s32 + s32b
const eq = (s32 == s32)
const equalContents = (s32a == s32)
const unequalContents = (s32a == s32b)
const cmp = (s32 < s32b)
const longCmp = (s64a < s64b)

@Test
class StringComparison {
    @TestCase
    func byteSearchAndCountRespectSliceBounds(): Unit {
        let input = ("!" + "a" * 4096 + "\0!" + "a" * 4096 + "!")[1..8195]
        @Assert(input.indexOf(b'!', 1).getOrThrow(), 4097)
        @Assert(input.indexOf(b'!', 4098).isNone())
        @Assert(input.indexOf(b'\0').getOrThrow(), 4096)
        @Assert(input.count("!"), 1)
        @Assert(input.count("a"), 8192)
        @Assert(input.count("\0"), 1)
        @Assert(input.count("z"), 0)
    }

    @TestCase
    func builderAppendsItsOwnSlicesAcrossGrowth(): Unit {
        let builder = StringBuilder(3)
        builder.append("xé")
        let original = builder.toString()
        builder.append(original[1..])
        builder.append(original[..1])
        @Assert(original, "xé")
        @Assert(builder.toString(), "xééx")
        @Assert("!AbCé"[1..].toAsciiLower(), "abcé")
        @Assert("!abcé"[1..].toAsciiLower(), "abcé")
    }

    @TestCase
    func constantComparisons(): Unit {
        @Assert(eq)
        @Assert(equalContents)
        @Assert(!unequalContents)
        @Assert(cmp)
        @Assert(longCmp)
        @Assert(s32.compare(s32b), Ordering.LT)
        @Assert(s32b.compare(s32), Ordering.GT)
    }

    @TestCase
    func unequalOffsetsAndLengths(): Unit {
        let text = "a\0bcdefghijklmnop" * 64
        let left = "!" + text + "x"
        let right = "prefix:" + text + "y"
        for (n in 0..=1024) {
            let a = left[1..1 + n]
            let b = right[7..7 + n]
            @Assert(a == b)
            @Assert(a.compare(b), Ordering.EQ)
            @Assert(!(a < b))
            @Assert(a < right[7..8 + n])
            @Assert(a.compare(right[7..8 + n]), Ordering.LT)
            @Assert(left[1..2 + n].compare(b), Ordering.GT)
            for (i in 0..n) {
                @Assert(a[i], text[i])
            }
        }
    }

    @TestCase
    func firstDifferenceWins(): Unit {
        let text = "m" * 1024
        for (i in 0..1024) {
            let changed = "abc" + text[..i] + "n" + "a" * (1023 - i)
            let other = changed[3..]
            @Assert(text != other)
            @Assert(text.compare(other), Ordering.LT)
            @Assert(other.compare(text), Ordering.GT)
            let short = other[..i + 1]
            @Assert(text[..i + 1] != short)
            @Assert(text[..i + 1].compare(short), Ordering.LT)
            @Assert(text[..i + 1] < short)
            @Assert(!(short < text[..i + 1]))
            @Assert(text.compare(short), Ordering.LT)
        }
    }

    @TestCase
    func utf8ByteOrderAndBounds(): Unit {
        let s = "xyzé中🙂!"[3..12]
        @Assert(s, "é中🙂")
        @Assert(s[2..5], "中")
        @Assert(s[5..], "🙂")
        @Assert(s[1], 0xA9u8)
        @Assert(s[8], 0x82u8)
        @AssertThrows[IndexOutOfBoundsException](s[-1])
        @AssertThrows[IndexOutOfBoundsException](s[s.size])
        @AssertThrows[IndexOutOfBoundsException](String.empty[0])
        @AssertThrows[IllegalArgumentException](s[1..])
        @AssertThrows[IllegalArgumentException](s[..6])
        @AssertThrows[IllegalArgumentException](String.fromUtf8([0xC0u8, 0x80u8]))
        @AssertThrows[IllegalArgumentException](String.fromUtf8([0xF0u8, 0x9Fu8, 0x99u8]))
        let shared = "x" * 256 + "y"
        @Assert(shared[..256] < shared[1..])
        @Assert(shared[..255] == shared[1..256])
        for (n in 0..=64) {
            let prefix = "a" * n
            @Assert(prefix + "é01234567" > prefix + "z99999999")
            @Assert(prefix + "🙂" < prefix + "🙃")
        }
    }
}
