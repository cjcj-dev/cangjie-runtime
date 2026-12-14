/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

import std.collection.*
import std.regex.*
import std.runtime.gc

var failures: Int64 = 0

func check(cond: Bool, msg: String): Unit {
    if (!cond) {
        println("FAIL: ${msg}")
        failures++
    }
}

func checkEq<T>(actual: T, expected: T, msg: String): Unit where T <: Equatable<T> & ToString {
    if (actual != expected) {
        println("FAIL: ${msg}: actual='${actual}', expected='${expected}'")
        failures++
    }
}

func checkArrEq(actual: Array<String>, expected: Array<String>, msg: String): Unit {
    if (actual.size != expected.size) {
        println("FAIL: ${msg}: size actual=${actual.size}, expected=${expected.size}")
        failures++
        return
    }
    for (i in 0..actual.size) {
        if (actual[i] != expected[i]) {
            println("FAIL: ${msg}[${i}]: actual='${actual[i]}', expected='${expected[i]}'")
            failures++
            return
        }
    }
}

// Independent reference oracle matching String.splitOfString + splitAsStringArray semantics.
func refSplitByte(s: String, delim: UInt8, maxSplits: Int64, removeEmpty: Bool): Array<String> {
    if (s.size == 0 || maxSplits == 0) {
        return Array<String>()
    }
    let idxList = ArrayList<Int64>()
    for (i in 0..s.size) {
        if (s[i] == delim) {
            idxList.add(i)
        }
    }
    let total = idxList.size
    if (total == 0) {
        return [s]
    }
    var itemTotal: Int64 = if (removeEmpty) {
        var c: Int64 = 0
        var itemStart: Int64 = 0
        for (i in 0..total) {
            let idx = idxList[i]
            if (itemStart == idx) {
                itemStart = idx + 1
                continue
            }
            itemStart = idx + 1
            c++
        }
        if (itemStart != s.size) {
            c++
        }
        c
    } else {
        total + 1
    }
    let resLen: Int64 = if (0 < maxSplits && maxSplits < itemTotal) {
        maxSplits
    } else {
        itemTotal
    }
    if (resLen == 0) {
        return Array<String>()
    }
    if (maxSplits == 1) {
        return [s]
    }
    let resArr = Array<String>(resLen, repeat: "")
    var i: Int64 = 0
    var j: Int64 = 0
    var itemStart: Int64 = 0
    var index: Int64 = 0
    while (j < resLen - 1) {
        index = idxList[i]
        i++
        if (removeEmpty && itemStart == index) {
            itemStart = index + 1
            continue
        }
        resArr[j] = s[itemStart..index]
        j++
        itemStart = index + 1
    }
    if (removeEmpty && i < total) {
        while (i < total) {
            index = idxList[i]
            i++
            if (itemStart == index) {
                itemStart = index + 1
                continue
            }
            break
        }
        if (itemStart > index || (maxSplits > 0 && resLen != itemTotal)) {
            index = s.size
        }
        resArr[j] = s[itemStart..index]
        return resArr
    }
    resArr[j] = s[itemStart..s.size]
    return resArr
}

func testStringSplitExhaustive(): Unit {
    let inputs: Array<String> = [
        "",
        ",",
        ",,",
        ",,,",
        "a",
        ",a",
        "a,",
        ",a,",
        "a,b",
        ",a,,b,",
        ",a,,b,c,",
        ",a,,b,,c",
        ",a,,b,,",
        "abc",
        "a,b,c,d,e",
        "你好,世界,,测试,",
        "é,🙂,中,a",
        "xx,a,,b,yy"[2..8],
        "prefix你好,世界,end"[6..19],
        ("k," * 50) + "tail",
        ("," + "x,," * 45),
        "," * 80,
        "a" * 3000,
        ("a" * 2500) + "," + ("b" * 2500),
        ("xxx," + ("v," * 45) + ",yyy")[3..(4 + 90)],
        ("zzz,," + ("w,," * 40) + ",,end")[3..(5 + 120 + 2)]
    ]
    let limits: Array<Int64> = [-5, -1, 0, 1, 2, 3, 4, 5, 31, 32, 33, 34, 100, Int64.Max]

    for (s in inputs) {
        for (removeEmpty in [false, true]) {
            // 2-arg split
            let actualNoLimit = s.split(",", removeEmpty: removeEmpty)
            let expectNoLimit = refSplitByte(s, b',', -1, removeEmpty)
            checkArrEq(actualNoLimit, expectNoLimit, "split(len=${s.size}, rem=${removeEmpty})")

            // 3-arg split with every maxSplits
            for (limit in limits) {
                let actual = s.split(",", limit, removeEmpty: removeEmpty)
                let expect = refSplitByte(s, b',', limit, removeEmpty)
                checkArrEq(actual, expect, "split(len=${s.size}, lim=${limit}, rem=${removeEmpty})")
            }
        }
    }

    // Also test newline, space, slash, equals, NUL byte delimiters
    checkArrEq("line1\nline2\n\nline3\n".split("\n"), ["line1", "line2", "", "line3", ""], "split newline")
    checkArrEq("line1\nline2\n\nline3\n".split("\n", removeEmpty: true), ["line1", "line2", "line3"], "split newline rem")
    checkArrEq("a b  c".split(" ", removeEmpty: true), ["a", "b", "c"], "split space rem")
    checkArrEq("/usr/local/bin".split("/", removeEmpty: true), ["usr", "local", "bin"], "split slash rem")
    checkArrEq("key=val=extra".split("=", 2), ["key", "val=extra"], "split eq limit 2")
    checkArrEq("a\0b\0\0c".split("\0"), ["a", "b", "", "c"], "split nul")
    checkArrEq("a\0b\0\0c".split("\0", removeEmpty: true), ["a", "b", "c"], "split nul rem")
    // Empty separator and multi-byte separator still work identically
    checkArrEq("a中b".split(""), ["a", "中", "b"], "split empty sep")
    checkArrEq("a::b::::c".split("::", removeEmpty: true), ["a", "b", "c"], "split multi-byte sep")
}

func testRegexCoreAndCaptures(): Unit {
    // matches / find / findAll / replace / split
    let r = Regex(#"([a-z]+)=(\d+)"#)
    check(r.matches("foo=123"), "matches hit")
    check(!r.matches("123=foo"), "matches miss")

    let f0 = r.find("xx foo=42 bar=99", group: false).getOrThrow()
    checkEq(f0.matchString(), "foo=42", "find whole")
    checkEq(f0.matchPosition().start, 3, "find start")
    checkEq(f0.matchPosition().end, 9, "find end")
    checkEq(f0.groupCount(), 2, "find groupCount without group:true")

    let f1 = r.find("xx foo=42 bar=99", group: true).getOrThrow()
    checkEq(f1.matchString(0), "foo=42", "find group 0")
    checkEq(f1.matchString(1), "foo", "find group 1")
    checkEq(f1.matchString(2), "42", "find group 2")

    let allNoGrp = r.findAll("a=1 b=2 c=3", group: false)
    checkEq(allNoGrp.size, 3, "findAll no group size")
    checkEq(allNoGrp[2].matchString(), "c=3", "findAll no group [2]")
    checkEq(allNoGrp[2].groupCount(), 2, "findAll no group groupCount")

    let allGrp = r.findAll("a=1 b=2 c=3", group: true)
    checkEq(allGrp.size, 3, "findAll group size")
    checkEq(allGrp[1].matchString(1), "b", "findAll group [1][1]")
    checkEq(allGrp[1].matchString(2), "2", "findAll group [1][2]")

    checkEq(r.replace("a=1 b=2", "X"), "X b=2", "replace first")
    checkEq(r.replace("a=1 b=2", "X", 3), "a=1 X", "replace from index")
    checkEq(r.replaceAll("a=1 b=2 c=3", "X"), "X X X", "replaceAll")
    checkEq(r.replaceAll("a=1 b=2 c=3", "X", 2), "X X c=3", "replaceAll limit 2")
    checkArrEq(Regex(#"\s*,\s*"#).split("a , b,  c"), ["a", "b", "c"], "regex split")
    checkArrEq(Regex(#"\s*,\s*"#).split("a , b,  c", 2), ["a", "b,  c"], "regex split limit 2")
    checkArrEq(Regex(#"\s*,\s*"#).split("a , b,  c", 1), ["a , b,  c"], "regex split limit 1")

    // Named groups + optional unmatched trailing group
    let named = Regex(#"(?<word>[a-z]+)(-(?<num>\d+))?"#)
    let nm1 = named.find("abc-7", group: true).getOrThrow()
    checkEq(nm1.matchString("word"), "abc", "named word")
    checkEq(nm1.matchString("num"), "7", "named num")
    let nm2 = named.find("abc", group: true).getOrThrow()
    checkEq(nm2.matchString("word"), "abc", "named word opt")
    checkEq(nm2.groupCount(), 1, "named opt groupCount")

    // Exact stack-vs-heap ovector boundary: 63 groups (rc=64, stack) vs 64 groups (rc=65, heap) & 70 groups
    for (numGroups in [63, 64, 70]) {
        var patN = StringBuilder("^")
        var subjN = StringBuilder()
        for (_ in 0..numGroups) {
            patN.append("(a)")
            subjN.append("a")
        }
        let rN = Regex(patN.toString())
        let mN = rN.find(subjN.toString(), group: true).getOrThrow()
        checkEq(mN.groupCount(), numGroups, "${numGroups} groups groupCount")
        checkEq(mN.matchString(1), "a", "${numGroups} groups [1]")
        checkEq(mN.matchPosition(numGroups).start, numGroups - 1, "${numGroups} groups last.start")
        checkEq(mN.matchPosition(numGroups).end, numGroups, "${numGroups} groups last.end")
    }

    // Flags: IgnoreCase, MultiLine, Unicode
    check(Regex("hello", [RegexFlag.IgnoreCase]).matches("HeLLo"), "IgnoreCase")
    checkEq(Regex("^line", [RegexFlag.MultiLine]).findAll("line1\nline2\nline3").size, 3, "MultiLine")
    checkEq(Regex(#"\p{L}+"#, [RegexFlag.Unicode]).find("123你好世界456").getOrThrow().matchString(), "你好世界", "Unicode")

    // Embedded NUL & empty patterns hitting TLS compile cache repeatedly
    for (_ in 0..3) {
        check(Regex("abc\0def").matches("abc"), "embedded NUL def")
        checkEq(Regex("abc\0def").find("abcdef").getOrThrow().matchString(), "abc", "embedded NUL truncates at NUL")
        check(Regex("abc\0(").matches("abc"), "embedded NUL invalid tail ignored")
        let empRe = Regex("")
        check(empRe.matches(""), "empty pattern matches empty")
        check(empRe.matches("xyz"), "empty pattern matches non-empty")
        checkEq(empRe.find("xyz").getOrThrow().matchPosition().end, 0, "empty pattern span")
    }

    // Invalid regex throws RegexException
    var threw = false
    try {
        let _ = Regex("(")
    } catch (_: RegexException) {
        threw = true
    }
    check(threw, "invalid regex throws RegexException")
}

func testMatcherAnchoredAndState(): Unit {
    // 1. Long string where match occurs ONLY at the very end -> matchStart must return None!
    let longPrefix = "x" * 20000 + "needle"
    let unanchored = Regex("needle")
    check(unanchored.matcher(longPrefix).matchStart().isNone(), "matchStart miss on long prefix")
    check(unanchored.matcher("needle" + "x" * 1000).matchStart().isSome(), "matchStart hit at 0")

    // 2. Anchored pattern (^...) in basic/lexer.cj style (26 capture groups)
    let isKeyword = Regex("^((base)|(data)|(def)|(dim)|(end)|(for)|(go)|(gosub)|(goto)|(if)|(input)|(let)|(next)|(on)|(option)|(print)|(randomize)|(read)|(restore)|(return)|(step)|(stop)|(sub)|(then)|(to))")
    let kwHit = isKeyword.matcher("return x + 1").matchStart().getOrThrow()
    checkEq(kwHit.matchString(), "return", "isKeyword matchStart")
    checkEq(kwHit.matchPosition().start, 0, "isKeyword start")
    checkEq(kwHit.matchPosition().end, 6, "isKeyword end")
    check(isKeyword.matcher("  return x").matchStart().isNone(), "isKeyword miss with leading space")

    // 3. Empty match at start
    let emp = Regex("a*").matcher("bbb").matchStart().getOrThrow()
    checkEq(emp.matchString(), "", "empty matchStart string")
    checkEq(emp.matchPosition().start, 0, "empty matchStart start")
    checkEq(emp.matchPosition().end, 0, "empty matchStart end")

    // 4. ^ with MultiLine: must NOT match line 2!
    let ml = Regex("^abc", [RegexFlag.MultiLine])
    check(ml.matcher("xxx\nabc").matchStart().isNone(), "MultiLine ^ matchStart must not match line 2")
    let mlHit = ml.matcher("abc\nxxx").matchStart().getOrThrow()
    checkEq(mlHit.matchString(), "abc", "MultiLine ^ matchStart line 1")

    // 5. Negative lookahead: unanchored hack previously returned (3,4) on "ab a" because "ab a".startsWith("a")!
    let negLa = Regex("a(?!b)")
    check(negLa.matcher("ab a").matchStart().isNone(), "matchStart anchored rejects lookahead match at offset 3")
    check(negLa.matcher("ac ab").matchStart().isSome(), "matchStart anchored accepts lookahead match at offset 0")

    // 6. Non-zero region setRegion + matchStart
    let mReg = Regex("abc").matcher("xxabc_def")
    mReg.setRegion(2, 9)
    let regHit = mReg.matchStart().getOrThrow()
    checkEq(regHit.matchPosition().start, 2, "matchStart at region begin=2 start")
    checkEq(regHit.matchPosition().end, 5, "matchStart at region begin=2 end")
    mReg.setRegion(1, 9)
    check(mReg.matchStart().isNone(), "matchStart at region begin=1 misses")

    // 7. State preservation: matchStart (hit or miss) does NOT advance find() cursor or alter region()
    let mState = Regex("ab").matcher("ab_ab_ab")
    check(mState.matchStart().isSome(), "state matchStart hit")
    checkEq(mState.region().start, 0, "region start unchanged")
    checkEq(mState.region().end, 8, "region end unchanged")
    checkEq(mState.find().getOrThrow().matchPosition().start, 0, "find still starts at 0 after matchStart")
    checkEq(mState.find().getOrThrow().matchPosition().start, 3, "second find at 3")
    // Failed matchStart also leaves find cursor untouched
    mState.setRegion(2, 8)
    check(mState.matchStart().isNone(), "matchStart miss at begin=2")
    checkEq(mState.find().getOrThrow().matchPosition().start, 3, "find after missed matchStart finds 3")

    // 8. Unicode matchStart
    let uni = Regex(#"\p{L}+"#, [RegexFlag.Unicode])
    checkEq(uni.matcher("你好123").matchStart().getOrThrow().matchString(), "你好", "Unicode matchStart hit")
    check(uni.matcher("123你好").matchStart().isNone(), "Unicode matchStart miss")

    // 9. fullMatch edge cases
    let fm = Regex("([a-z]+)(\\d+)")
    let fmHit = fm.matcher("abc123").fullMatch().getOrThrow()
    checkEq(fmHit.matchString(1), "abc", "fullMatch group 1")
    checkEq(fmHit.matchString(2), "123", "fullMatch group 2")
    check(fm.matcher("abc123x").fullMatch().isNone(), "fullMatch rejects trailing")
    check(fm.matcher("1abc123").fullMatch().isNone(), "fullMatch rejects leading")
    check(Regex("a|ab").matcher("ab").fullMatch().isNone(), "fullMatch does not backtrack via ENDANCHORED")
    check(Regex("^$").matcher("").fullMatch().isSome(), "fullMatch empty string")
    let fmReg = fm.matcher("1abc123")
    fmReg.setRegion(1, 7)
    check(fmReg.fullMatch().isNone(), "fullMatch non-zero begin returns None")

    // 10. Nested / interleaved regex usage on the same thread (reentrancy / TLS safety)
    let outer = Regex(#"\w+"#)
    let inner = Regex(#"^([a-z]+)(\d+)$"#)
    let it = outer.lazyFindAll("foo1 bar22 baz333")
    var sum = 0
    while (let Some(m) <- it.next()) {
        let im = inner.matcher(m.matchString()).matchStart().getOrThrow()
        sum += im.matchString(2).size
    }
    checkEq(sum, 6, "nested lazyFindAll + matchStart")
}

func testConcurrencyAndThreadLifecycle(): Unit {
    let patterns = [
        #"^\s+"#,
        #"^[0-9]+"#,
        #"^[a-z_]([a-z0-9_]*)"#,
        #"^((if)|(then)|(else)|(for)|(next)|(return))"#,
        #"([a-z]+)=(\d+)"#,
        #"\p{L}+"#,
        "a",
        "!"
    ]
    let workers = Array<Future<Bool>>(8, { tid =>
        spawn {
            for (iter in 0..200) {
                let p = patterns[(tid + iter) % patterns.size]
                let re = if (p == #"\p{L}+"#) { Regex(p, [RegexFlag.Unicode]) } else { Regex(p) }
                if (p == #"^\s+"#) {
                    if (re.matcher("   abc").matchStart().isNone() || re.matcher("abc").matchStart().isSome()) {
                        return false
                    }
                } else if (p == #"([a-z]+)=(\d+)"#) {
                    let m = re.find("k=99", group: true)
                    if (m.isNone() || m.getOrThrow().matchString(2) != "99") {
                        return false
                    }
                } else if (p == #"\p{L}+"#) {
                    if (!re.matches("中")) {
                        return false
                    }
                } else if (p == "a") {
                    if (!re.matches("a") || re.matches("!")) {
                        return false
                    }
                } else if (p == "!") {
                    if (!re.matches("!") || re.matches("a")) {
                        return false
                    }
                }
                if (iter % 50 == 0) {
                    gc()
                }
            }
            return true
        }
    })
    for (w in workers) {
        check(w.get(), "concurrent worker ok")
    }

    // Short-lived threads exercising TLS compile cache + TLS matchData creation and thread-exit cleanup
    for (_ in 0..32) {
        let f = spawn {
            let r1 = Regex(#"^([a-z]+):(\d+)$"#)
            let r2 = Regex(#"\s+"#)
            let ok1 = r1.matcher("hello:42").fullMatch().isSome()
            let ok2 = r2.matcher("  a  b  ").allCount() == 3
            return ok1 && ok2
        }
        check(f.get(), "short-lived thread lifecycle ok")
    }
}

main(): Int64 {
    testStringSplitExhaustive()
    testRegexCoreAndCaptures()
    testMatcherAnchoredAndState()
    testConcurrencyAndThreadLifecycle()
    if (failures == 0) {
        println("ALL_TESTS_PASSED")
        return 0
    } else {
        println("TOTAL_FAILURES=${failures}")
        return 1
    }
}
