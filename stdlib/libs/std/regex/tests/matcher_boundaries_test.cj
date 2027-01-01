// Copyright (c) Huawei Technologies Co., Ltd. 2027. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

import std.regex.*
import std.unittest.*

@Test
class MatcherBoundaries {
    @TestCase
    func anchoredMatchMustFitRegion(): Unit {
        let matcher = Regex("(ab)", []).matcher("xabxab")
        matcher.setRegion(1, 2)
        @Assert(matcher.matchStart().isNone())
        matcher.setRegion(1, 3)
        @Assert(matcher.matchStart().getOrThrow().matchString(1), "ab")
        @Assert(matcher.find().getOrThrow().matchPosition().start, 1)
        @Assert(Regex("ab*", []).matcher("abb").setRegion(0, 1).matchStart().isNone())
        @Assert(Regex("", []).matcher("x").setRegion(1, 1).matchStart().isSome())
    }

    @TestCase
    func wholeInputOperationsPreserveRegion(): Unit {
        let matcher = Regex("a", []).matcher("aa").setRegion(1, 2)
        @Assert(matcher.fullMatch().isNone())
        @Assert(matcher.findAll().getOrThrow().size, 2)
        @Assert(matcher.find().getOrThrow().matchPosition().start, 1)
        @Assert(Regex("aa", []).matcher("aa").setRegion(0, 1).fullMatch().isSome())
        @Assert(matcher.replaceAll("x", 0), "aa")
        @Assert(matcher.replaceAll("x", -1), "xx")
    }

    @TestCase
    func byteMatchesCanEndInsideARune(): Unit {
        let input = "aé"
        let md = Regex("a.", []).find(input).getOrThrow()
        let span = md.matchPosition()
        @Assert(input.toArray()[span.start..span.end], [b'a', 0xC3u8])
        @AssertThrows[IllegalArgumentException](md.matchString())
        @Assert(Regex("a.", [RegexFlag.Unicode]).find(input).getOrThrow().matchString(), input)
    }

    @TestCase
    func captureLookupAndMissingGroups(): Unit {
        let re = Regex("(?<first>a)(b)?", [])
        let enabled = re.find("a", group: true).getOrThrow()
        @Assert(enabled.matchString(0), "a")
        @Assert(enabled.matchString("first"), "a")
        @Assert(enabled.matchString(2), "")
        @AssertThrows[IllegalArgumentException](enabled.matchPosition(3))

        let disabled = re.find("a").getOrThrow()
        @Assert(disabled.matchString(0), "a")
        @AssertThrows[IllegalArgumentException](disabled.matchPosition(1))
        @AssertThrows[IllegalArgumentException](disabled.matchPosition(-1))
    }
}
