/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 */

import std.collection.*
import std.regex.*
import std.sort.*
import std.sync.*
import std.time.*
import std.unittest.*

private class ResizingKey <: Hashable & Equatable<ResizingKey> {
    ResizingKey(let id: Int64) {}

    static let map = HashMap<ResizingKey, Int64>(2)
    static var mutate = false

    public func hashCode(): Int64 {
        return 7
    }

    public operator func ==(other: ResizingKey): Bool {
        if (mutate && id == 1 && other.id == 2) {
            mutate = false
            for (i in 3..32) {
                map[ResizingKey(i)] = i
            }
            map.remove(ResizingKey(1))
        }
        return id == other.id
    }

    public operator func !=(other: ResizingKey): Bool {
        return !(this == other)
    }
}

@Test
class StdlibHotPaths {
    @TestCase
    func bulkListResultsOwnTheirStorage(): Unit {
        let source = ArrayList<String>(["a", "b", "c"])
        for (result in [source.take(2), source.skip(0), source.skip(1), source.step(2),
                        source.map { s => s }, source.intersperse("-")]) {
            let first = result[0]
            result[0] = "changed"
            @Assert(source[0], "a")
            @Assert(source[1], "b")
            result[0] = first
            result.add("new")
            @Assert(source.size, 3)
        }
        @Assert(source.step(2).toArray(), ["a", "c"])
        @Assert(source.intersperse("-").toArray(), ["a", "-", "b", "-", "c"])
    }

    @TestCase
    func repeatAndAppendKeepSnapshots(): Unit {
        for (r in [r'x', r'é', r'中', r'🙂']) {
            let unit = ("!" + r.toString())[1..]
            for (n in [0, 1, 2, 3, 7, 16, 17, 65]) {
                var expected = ""
                for (_ in 0..n) {
                    expected += unit
                }
                let builder = StringBuilder(r, n)
                let snapshot = builder.toString()
                builder.append(builder)
                @Assert(snapshot, expected)
                @Assert(builder.toString(), expected + expected)
                @Assert(unit * n, expected)
            }
        }
    }

    @TestCase
    func listAppendAndRemoveInvalidateIterators(): Unit {
        let list = ArrayList<String>(0)
        let empty = list.iterator()
        list.add("first")
        @AssertThrows[ConcurrentModificationException](empty.next())
        list.reserve(4)
        list.add("second")
        list.add("third")
        let iter = list.iterator()
        @Assert(iter.next(), Some("first"))
        list[1] = "changed"
        @Assert(iter.next(), Some("changed"))
        @Assert(list.remove(at: 2), "third")
        @AssertThrows[ConcurrentModificationException](iter.next())
        list.add("last")
        @Assert(list.remove(at: 0), "first")
        @Assert(list[0], "changed")
        @Assert(list[1], "last")
        @AssertThrows[IndexOutOfBoundsException](list.remove(at: -1))
        @AssertThrows[IndexOutOfBoundsException](list.remove(at: list.size))
        @Assert(list.size, 2)
    }

    @TestCase
    func nestedStringSlicesKeepUtf8Boundaries(): Unit {
        let middle = "abé中cd"[2..8]
        @Assert(middle[2..5], "中")
        @Assert(middle[0..=1], "é")
        @Assert(middle[6..], "")
        @AssertThrows[IllegalArgumentException](middle[1..1])
        @AssertThrows[IllegalArgumentException](middle[2..4])
        @AssertThrows[IndexOutOfBoundsException](middle[2..7])
    }

    @TestCase
    func wholeCopyRejectsShortDestinationBeforeWriting(): Unit {
        let src = ["a", "b", "c", "d"][1..4]
        let dst = ["x", "y", "z"]
        try {
            src.copyTo(dst[1..])
            @Fail("Expected short destination to be rejected")
        } catch (e: IllegalArgumentException) {
            @Assert(e.message, "Destination array size '2' is less than source array size '3'.")
        }
        @Assert(dst[1], "y")
        @Assert(dst[2], "z")
    }

    @TestCase
    func stableIntegerSortPreservesOrderWithinComparatorGroups(): Unit {
        let data = Array<Int64>(259, {i => i})
        sort(data[1..258], by: {a, b => (b % 7).compare(a % 7)}, stable: true)
        var index = 1
        for (group in 0..7) {
            for (i in 1..258 where i % 7 == 6 - group) {
                @Assert(data[index], i)
                index++
            }
        }
        @Assert(data[0], 0)
        @Assert(data[258], 258)
        let small: Array<Int32> = [1, 4, 3, 2]
        sort(small, by: {a, b => b.compare(a)}, stable: true)
        @Assert(small, [4i32, 3i32, 2i32, 1i32])
    }

    @TestCase
    func stableSortUsesGenericComparatorForStrings(): Unit {
        let words = ["abc", "d", "ef", "g", "hij"]
        sort(words, by: {a, b => a.size.compare(b.size)}, stable: true)
        @Assert(words, ["d", "g", "ef", "abc", "hij"])
    }

    @TestCase
    func regexKeepsMatchPositionsAcrossBlocks(): Unit {
        let input = "éa" * 87
        let matcher = Regex("a", Array<RegexFlag>()).matcher(input)
        let matches = matcher.findAll().getOrThrow()
        @Assert(matches.size, 87)
        @Assert(matcher.allCount(), 87)
        matcher.resetString("a-a-a")
        matcher.setRegion(2, 4)
        @Assert(matcher.allCount(), 1)
        @Assert(matcher.setRegion(2, 5).allCount(), 2)
        @Assert(matcher.findAll().getOrThrow().size, 3)
        for (i in 0..matches.size) {
            @Assert(matches[i].matchPosition().start, 3 * i + 2)
            @Assert(matches[i].matchPosition(0).end, 3 * i + 3)
            @Assert(matches[i].matchString(), "a")
        }
    }

    @TestCase
    func regexRetainsOptionalCaptureSemantics(): Unit {
        let regex = Regex("(?<prefix>a)?(b)", Array<RegexFlag>())
        let matches = regex.findAll("ab b", group: true)
        @Assert(matches.size, 2)
        @Assert(matches[0].matchString("prefix"), "a")
        @Assert(matches[1].matchString("prefix"), "")
        @Assert(matches[1].matchPosition(1).start, -1)
        @Assert(regex.findAll("ab")[0].groupCount(), 2)
        @AssertThrows[IllegalArgumentException](regex.findAll("ab")[0].matchString(1))
        @Assert(Regex("^$", Array<RegexFlag>()).findAll("").size, 1)
    }

    @TestCase
    func regexPreservesMatchLimitErrors(): Unit {
        let regex = Regex("(*NO_START_OPT)(*LIMIT_MATCH=1)(a+)+$", Array<RegexFlag>())
        @AssertThrows[RegexException](regex.findAll("aaaaaaaaaaaaaaaaaaaaX"))
    }

    @TestCase
    func monitorDefaultWaitIsSignalled(): Unit {
        let monitor = Monitor()
        monitor.lock()
        let notifier = spawn {
            monitor.lock()
            try {
                monitor.notifyAll()
            } finally {
                monitor.unlock()
            }
        }
        let notified = try {
            monitor.wait()
        } finally {
            monitor.unlock()
        }
        notifier.get()
        @Assert(notified)
    }

    @TestCase
    func monitorChecksOwnershipBeforeDuration(): Unit {
        let monitor = Monitor()
        @AssertThrows[IllegalSynchronizationStateException](monitor.wait(timeout: Duration.Zero))
        monitor.lock()
        try {
            @AssertThrows[IllegalArgumentException](monitor.wait(timeout: Duration.Zero))
            @Assert(!monitor.wait(timeout: Duration.nanosecond))
        } finally {
            monitor.unlock()
        }
    }

    @TestCase
    func arrayCopiesOneStringThroughSliceOffsets(): Unit {
        let arr = ["left", "é", "right", "tail"]
        arr.slice(1, 1).copyTo(arr.slice(2, 2))
        @Assert(arr[2], "é")
        arr[1] = "different"
        arr.slice(1, 3).copyTo(arr.slice(0, 3), 1, 0, 1)
        @Assert(arr[0], "é")
        @Assert(arr[3], "tail")
        @AssertThrows[IndexOutOfBoundsException](arr.copyTo(arr, 0, 4, 1))
    }

    @TestCase
    func arrayPreservesOverlappingCopyDirection(): Unit {
        let arr = ["a", "b", "c", "d"]
        arr.copyTo(arr, 0, 1, 3)
        @Assert(arr[1], "a")
        @Assert(arr[2], "b")
        @Assert(arr[3], "c")
        arr.copyTo(arr, 1, 0, 3)
        @Assert(arr[0], "a")
        @Assert(arr[1], "b")
        @Assert(arr[2], "c")
    }

    @TestCase
    func stringPadsSlicedBytesAndKeepsValidation(): Unit {
        let text = "xéy"[1..3]
        let padding = "x0y"[1..2]
        let usesSlicedPaddingByte = text.padStart(5, padding: padding) == "000é"
        @Assert(usesSlicedPaddingByte)
        @Assert(text.padStart(2, padding: padding), "é")
        @Assert("a".padStart(4, padding: "é"), "ééa")
        @AssertThrows[IllegalArgumentException](text.padStart(2, padding: ""))
    }

    @TestCase
    func mapContainsFollowsTheCollisionChain(): Unit {
        let map = HashMap<Int64, String>(4)
        map[1048577] = "one"
        map[1048593] = "seventeen"
        map[1048609] = "thirty-three"
        @Assert(map.contains(1048577))
        @Assert(!map.contains(1048625))
        map.remove(1048593)
        map[1048625] = "forty-nine"
        @Assert(map.contains(1048577))
        @Assert(map.contains(1048609))
        @Assert(map.contains(1048625))
        @Assert(!map.contains(1048593))
    }

    @TestCase
    func mapContainsReloadsAfterReentrantResize(): Unit {
        let map = ResizingKey.map
        map.clear()
        map[ResizingKey(1)] = 1
        map[ResizingKey(2)] = 2
        ResizingKey.mutate = true
        @Assert(!map.contains(ResizingKey(1)))
        @Assert(map.size, 30)
        @Assert(map.contains(ResizingKey(2)))
    }

    @TestCase
    func timeFormatsPaddedAndUnpaddedNumbers(): Unit {
        let date = DateTime.of(year: 2001, month: 2, dayOfMonth: 3, hour: 4, minute: 5, second: 6,
            nanosecond: 1234567, timeZone: TimeZone.UTC)
        @Assert(date.format("yyyy年MM月dd日 HH:mm:ss.SSS"), "2001年02月03日 04:05:06.001234567")
        @Assert(date.format("M d H m s S SS"), "2 3 4 5 6 001 001234")
        @Assert(date.format("MMM"), "Feb")
        @AssertThrows[IllegalArgumentException](date.format("SSSS"))
    }
}
