// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
// Run twice, with no arguments and with "legacy", piping the same bytes to each.
// printf '\200a\r\n\n\300\257\355\240\200\364\220\200\200!x\342\202'
import std.console.Console
import std.env.getStdIn

private func check(line: ?String, expected: Array<Byte>): Unit {
    let actual = line.getOrThrow()
    if (actual.size != expected.size) { throw IllegalStateException("size ${actual.size}") }
    for (i in 0..actual.size) {
        if (actual[i] != expected[i]) { throw IllegalStateException("byte ${i}") }
    }
}

main(args: Array<String>) {
    let legacy = args.size > 0
    let line = { => if (legacy) { Console.stdIn.readln() } else { getStdIn().readln() } }
    check(line(), [0x80, b'a'])
    check(line(), [])
    let part = if (legacy) { Console.stdIn.readUntil(r'!') } else { getStdIn().readUntil(r'!') }
    check(part, [0xc0, 0xaf, 0xed, 0xa0, 0x80, 0xf4, 0x90, 0x80, 0x80, b'!'])
    check(if (legacy) { Console.stdIn.readToEnd() } else { getStdIn().readToEnd() }, [b'x', 0xe2, 0x82])
    if (line().isSome()) { throw IllegalStateException("missing EOF") }
    println("PASS console bytes")
}
