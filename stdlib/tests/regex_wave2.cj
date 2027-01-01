/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 */

import std.regex.*
import std.runtime.gc
import std.unittest.*

@Test
class RegexWave2 {
    @TestCase
    func shortMatchesAgreeWithPcre2(): Unit {
        for (pattern in [#"\w+"#, "a", "ab*", "aa*", "ab.", "aba", "aab*", "aaaaaaaaaaaaaaab"]) {
            let regex = Regex(pattern, [])
            let reference = Regex("(?:" + pattern + ")", [])
            for (input in ["", "é", "--ab\n", "ab🙂", "a\0aba", "a" * 64, "b" * 62 + "ab", "a" * 65]) {
                @Assert(regex.matches(input), reference.matches(input))
                for (group in [false, true]) {
                    let actual = regex.find(input, group: group)
                    let expected = reference.find(input, group: group)
                    @Assert(actual.isSome(), expected.isSome())
                    if (let Some(md) <- actual) {
                        let pos = expected.getOrThrow().matchPosition()
                        @Assert(md.matchPosition(0).start, pos.start)
                        @Assert(md.matchPosition().end, pos.end)
                        @Assert(md.groupCount(), 0)
                    }
                }
            }
        }
    }

    @TestCase
    func byteScansAgreeWithPcre2(): Unit {
        let input = ("!" + "éABA_123-abbb\nab🙂a\0aab,aba" * 100)[1..]
        for (pattern in [#"\w+"#, "a", "ab*", "aa*", "ab.", "aba", "aab*", "ab.*", "a*"]) {
            let regex = Regex(pattern, [])
            // The non-capturing group keeps the reference on the general PCRE2 path.
            let reference = Regex("(?:" + pattern + ")", [])
            let matcher = Matcher(regex, input)
            let expected = reference.findAll(input)
            let found = regex.findAll(input, group: true)
            @Assert(matcher.allCount(), expected.size)
            @Assert(found.size, expected.size)
            for (i in 0..expected.size) {
                let pos = expected[i].matchPosition()
                for (md in [found[i], matcher.find().getOrThrow()]) {
                    @Assert(md.matchPosition(0).start, pos.start)
                    @Assert(md.matchPosition().end, pos.end)
                    @Assert(md.groupCount(), 0)
                }
            }
            @Assert(matcher.find().isNone())
            let other = Matcher(reference, input)
            for (start in [0, 1, 5, input.size]) {
                @Assert(matcher.setRegion(start, start).allCount(), other.setRegion(start, start).allCount())
                @Assert(matcher.setRegion(start, input.size).allCount(), other.setRegion(start, input.size).allCount())
            }
        }
    }

    @TestCase
    func byteScansPreserveFlagsAndMatcherState(): Unit {
        let matcher = Matcher(Regex("ab*", []), "abb--a")
        let first = matcher.find().getOrThrow()
        @Assert(matcher.findAll().getOrThrow().size, 2)
        @Assert(matcher.find().getOrThrow().matchPosition().start, 5)
        @Assert(matcher.setRegion(0, 1).find().isNone())
        @Assert(matcher.resetString("ab").find().getOrThrow().matchString(), "ab")
        @Assert(first.matchString(0), "abb")
        @AssertThrows[IllegalArgumentException](first.matchString("missing"))
        @AssertThrows[IllegalArgumentException](first.matchPosition(1))
        @Assert(Matcher(Regex("ab*", [RegexFlag.IgnoreCase]), "ABB").find().getOrThrow().matchString(), "ABB")
        @Assert(Matcher(Regex(#"\w+"#, [RegexFlag.Unicode]), "éa").find().getOrThrow().matchString(), "éa")
        @Assert(Matcher(Regex("a.", []), "aé").find().getOrThrow().matchPosition().end, 2)
        @Assert(Matcher(Regex("a.", [RegexFlag.Unicode]), "aé").find().getOrThrow().matchPosition().end, 3)
    }

    @TestCase
    func iteratorResultsSurviveBlockReuseAndReset(): Unit {
        let matcher = Matcher(Regex("[a-z]+", []), "é" + "ab-" * 150)
        let first = matcher.find().getOrThrow()
        for (i in 1..150) {
            @Assert(matcher.find().getOrThrow().matchPosition().start, 2 + 3 * i)
        }
        @Assert(matcher.find().isNone())
        matcher.setRegion(5, 10)
        @Assert(matcher.find().getOrThrow().matchPosition().start, 5)
        @Assert(first.matchPosition().start, 2)
        @Assert(first.matchString(0), "ab")
        @Assert(first.groupCount(), 0)
    }

    @TestCase
    func repeatedReplacementTracksOriginalOffsets(): Unit {
        let matcher = Matcher(Regex("[0-9]+", []), "a1b22c333")
        @Assert(matcher.replace("éé"), "aééb22c333")
        @Assert(matcher.replace(""), "aéébc333")
        @Assert(matcher.replace("z"), "aéébcz")
        @Assert(matcher.replace("!"), "aéébcz")
        matcher.resetString("2")
        @Assert(matcher.replace(""), "")
    }

    @TestCase
    func replacementLimitsAndEmptyMatches(): Unit {
        let regex = Regex("[0-9]+", [])
        let input = "prefix éabc suffix"[7..12]
        @Assert(regex.replaceAll(input, "#") == input)
        @Assert(regex.replaceAll("x1y", "#"), "x#y")
        @Assert(regex.replaceAll("1-22-333", "#"), "#-#-#")
        @Assert(regex.replaceAll("1-22-333", "#", 2), "#-#-333")
        @Assert(regex.replaceAll("1-22-333", "#", 0), "1-22-333")
        @Assert(Regex("", []).replaceAll("ab", "-"), "-a-b-")
        @Assert(Regex("^$", []).replaceAll("", "#"), "#")
        @Assert(Regex("x$", []).replaceAll("abx", "#"), "ab#")
        @Assert(Regex("b", []).replaceAll("a\0b", "#"), "a\0#")
    }

    @TestCase
    func emptyUnicodeReplacementAdvancesByCodePoint(): Unit {
        let regex = Regex("a*", [RegexFlag.Unicode])
        @Assert(regex.replaceAll("éab", "-"), "-é--b-")
    }

    @TestCase
    func emptyUnicodeFindAdvancesByCodePoint(): Unit {
        let input = "xéab"[1..]
        let regex = Regex("(*UTF)a*", [])
        let matches = regex.findAll(input)
        let grouped = Regex("(a*)", [RegexFlag.Unicode]).findAll(input, group: true)
        let lazyMatches = regex.lazyFindAll(input)
        let matcher = Matcher(regex, input)
        let starts = [0, 2, 3, 4]
        let texts = ["", "a", "", ""]
        @Assert(matches.size, starts.size)
        @Assert(grouped.size, starts.size)
        for (i in 0..starts.size) {
            for (md in [matches[i], grouped[i], lazyMatches.next().getOrThrow(), matcher.find().getOrThrow()]) {
                @Assert(md.matchPosition().start, starts[i])
                @Assert(md.matchString(), texts[i])
            }
        }
        @Assert(lazyMatches.next().isNone())
        @Assert(matcher.find().isNone())
        let bytes = Regex("a*", []).lazyFindAll(input)
        @Assert(bytes.next().getOrThrow().matchPosition().start, 0)
        @Assert(bytes.next().getOrThrow().matchPosition().start, 1)
    }

    @TestCase
    func emptyUnicodeSplitPreservesSkippedCharacters(): Unit {
        let regex = Regex("(*UTF)a*", [])
        @Assert(regex.split("éab"), ["", "é", "", "b", ""])
        @Assert(regex.split("éab", 3), ["", "é", "b"])
        @Assert(regex.split("中🙂"), ["", "中", "🙂", ""])
    }

    @TestCase
    func repeatedEmptyReplacementTerminates(): Unit {
        let matcher = Matcher(Regex("(*UTF)a*", []), "éab")
        @Assert(matcher.replace("-"), "-éab")
        @Assert(matcher.region().start, 2)
        @Assert(matcher.replace("-"), "-é-b")
        @Assert(matcher.region().start, 3)
        @Assert(matcher.replace("-"), "-é--b")
        @Assert(matcher.replace("-"), "-é--b-")
        @Assert(matcher.replace("!"), "-é--b-")
        @Assert(matcher.resetRegion().replace("#"), "#éab")
        let ascii = Matcher(Regex("a*", []), "b")
        @Assert(ascii.replace("#"), "#b")
        @Assert(ascii.replace("#"), "#b#")
        @Assert(ascii.replace("#"), "#b#")
        @Assert(ascii.resetString("").replace("!"), "!")
        @Assert(ascii.replace("!"), "!")
    }

    @TestCase
    func byteModeReplacementStopsAtInvalidStringBoundary(): Unit {
        let regex = Regex("a*", [])
        let matcher = Matcher(regex, "éab")
        @Assert(matcher.replace("#"), "#éab")
        @Assert(matcher.region().start, 1)
        @AssertThrows[IllegalArgumentException](matcher.replace("#"))
        @Assert(matcher.region().start, 1)
        @AssertThrows[IllegalArgumentException](Matcher(regex, "éab").replace("#", 1))
        @Assert(matcher.resetRegion().replace("#"), "#éab")
    }

    @TestCase
    func lookaheadAfterSearchOffsetMatchesOnce(): Unit {
        let regex = Regex("(*UTF)(?=é)", [])
        let input = "xé"
        let matches = regex.findAll(input)
        let grouped = Regex("(*UTF)(?=(é))", []).findAll(input, group: true)
        let lazyMatches = regex.lazyFindAll(input)
        let finder = Matcher(regex, input)
        for (md in [matches[0], grouped[0], lazyMatches.next().getOrThrow(), finder.find().getOrThrow()]) {
            @Assert(md.matchPosition().start, 1)
            @Assert(md.matchPosition().end, 1)
        }
        @Expect(matches.size, 1)
        @Expect(grouped.size, 1)
        @Expect(lazyMatches.next().isNone())
        @Expect(finder.find().isNone())
        @Expect(finder.allCount(), 1)
        @Expect(regex.replaceAll(input, "#"), "x#é")
        @Expect(regex.split(input), ["x", "é"])

        let matcher = Matcher(regex, input)
        @Assert(matcher.replace("#"), "x#é")
        @Assert(matcher.region().start, input.size)
        @Assert(matcher.replace("#"), "x#é")
    }

    @TestCase
    func emptyUnicodeCountAdvancesByCodePoint(): Unit {
        @Assert(Matcher(Regex("a*", [RegexFlag.Unicode]), "éab").allCount(), 4)
        @Assert(Matcher(Regex("a*", []), "éab").allCount(), 5)
    }

    @TestCase
    func matcherInitializesSearchAtItsCurrentRegion(): Unit {
        let matcher = Matcher(Regex("[0-9]+", []), "é1-22-333")
        @Assert(matcher.replaceAll("#") == "é#-#-#")
        @Assert(matcher.split().size, 4)
        matcher.setRegion(4, 6)
        @Assert(matcher.find().getOrThrow().matchString(), "22")
        @Assert(matcher.find().isNone())
        matcher.resetRegion()
        @Assert(matcher.find().getOrThrow().matchString(), "1")
        matcher.resetString("4..55")
        @Assert(matcher.replaceAll("#"), "#..#")
        @Assert(matcher.split(2)[1], "..55")
        @Assert(matcher.find().getOrThrow().matchString(), "4")
        @Assert(matcher.find(2).getOrThrow().matchString(), "55")
        let anchored = Matcher(Regex("abc", []), "abc abc")
        @Assert(anchored.fullMatch().isNone())
        @Assert(anchored.matchStart().getOrThrow().matchString(), "abc")
        @Assert(anchored.find().getOrThrow().matchPosition().start, 0)
        @Assert(anchored.resetString("abc").fullMatch().isSome())
    }

    @TestCase
    func replacingDoesNotMoveTheFindCursor(): Unit {
        let matcher = Matcher(Regex("a", []), "a-a")
        @Assert(matcher.replace("#"), "#-a")
        @Assert(matcher.find().isNone())
        @Assert(matcher.find().getOrThrow().matchPosition().start, 2)
    }

    @TestCase
    func jitAndInterpreterAgreeOnCapturesAndUtfChecks(): Unit {
        let pattern = #"(?<=é)(?<letters>\p{L}+)\k<letters>(?=!)"#
        let compiled = Regex(pattern, [RegexFlag.Unicode])
        let interpreted = Regex("(*NO_JIT)" + pattern, [RegexFlag.Unicode])
        let input = "xé猫猫! yéää!"
        let fast = compiled.findAll(input, group: true)
        let slow = interpreted.findAll(input, group: true)
        @Assert(fast.size, 2)
        @Assert(slow.size, fast.size)
        for (i in 0..fast.size) {
            @Assert(fast[i].matchPosition().start, slow[i].matchPosition().start)
            @Assert(fast[i].matchPosition().end, slow[i].matchPosition().end)
            @Assert(fast[i].matchString("letters") == slow[i].matchString("letters"))
        }
        @Assert(compiled.replaceAll(input, "_") == interpreted.replaceAll(input, "_"))
        let invalid = unsafe { String.fromUtf8Unchecked([0xFFu8]) }
        @Assert(!compiled.matches(invalid))
        @Assert(!interpreted.matches(invalid))
        @Assert(compiled.findAll(invalid).isEmpty())
        let matcher = Matcher(compiled, input)
        @Assert(matcher.find(2).isNone())
        @Assert(Regex("abc", []).find("ab").isNone())
        @AssertThrows[RegexException](Regex("(", []))
        @Assert(Regex(#"(*UTF)\C"#, []).matches("x"))
        @AssertThrows[RegexException](Regex("(*LIMIT_DEPTH=1)(a|b)+", []).matches("aaaa"))
    }

    private func matchOutcome(runMatch: () -> Bool): String {
        try {
            return if (runMatch()) { "match" } else { "no match" }
        } catch (_: RegexException) {
            return "limit"
        }
    }

    @TestCase
    func limitOutcomeDoesNotDependOnWarmup(): Unit {
        let pattern = "^(?:(a|aa)+b|a+)$"
        let input = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
        let regex = Regex(pattern, [])
        let batch = Regex(pattern + "(?#batch)", [])
        let count = Matcher(Regex(pattern + "(?#count)", []), input)
        let first = matchOutcome({ => regex.matches(input) })
        // With JIT, this match completes within its limit. Without JIT, both calls hit the interpreter limit.
        @Assert(first == "match" || first == "limit")
        @Assert(matchOutcome({ => regex.matches(input) }), first)
        for (_ in 0..2) {
            @Assert(matchOutcome({ => batch.findAll(input).size == 1 }), first)
            @Assert(matchOutcome({ => count.allCount() == 1 }), first)
        }
        @AssertThrows[RegexException](regex.matches(input + "aaa"))
    }

    @TestCase
    func sharesCompiledPatternAcrossConcurrentTasks(): Unit {
        let regex = Regex(#"(?<=:)\d+"#, [])
        let workers = Array(16, { _ =>
            spawn {
                for (_ in 0..32) {
                    if (regex.replaceAll("x:12 y:34 z:", "#") != "x:# y:# z:") {
                        return false
                    }
                    let found = regex.findAll("x:12 y:34 z:")
                    if (found.size != 2 || found[1].matchString() != "34") {
                        return false
                    }
                }
                return true
            }
        })
        for (worker in workers) {
            @Assert(worker.get())
        }
    }

    @TestCase
    func constructsAndFinalizesRegexesWhileMatching(): Unit {
        let pattern = #"^([a-z]+):\d+$"#
        let retained = Regex(pattern, [])
        let workers = Array(16, { _ =>
            spawn {
                for (i in 0..256) {
                    let regex = Regex(pattern, [])
                    if (!regex.matches("abc:42") || regex.matches("ABC:42")) {
                        return false
                    }
                    if (i % 64 == 0) {
                        gc()
                    }
                }
                return true
            }
        })
        for (worker in workers) {
            @Assert(worker.get())
        }
        @Assert(retained.matches("xyz:17"))
        @AssertThrows[RegexException](Regex("abc\0(", []))
        for (suffix in ["x", "y", "x"]) {
            let pattern = Regex("abc\0" + suffix, [])
            @Assert(pattern.matches("abc\0" + suffix))
            @Assert(!pattern.matches("abc"))
        }
    }
}
