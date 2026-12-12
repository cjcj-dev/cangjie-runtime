/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 */

import std.unittest.*

const s32 = "01234567890123456789012345678901"
const s32b = "01234567890123456789012345678902"
const eq = (s32 == s32)
const cmp = (s32 < s32b)

@Test
class StringComparison {
    @TestCase
    func constantComparisons(): Unit {
        @Assert(eq)
        @Assert(cmp)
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
