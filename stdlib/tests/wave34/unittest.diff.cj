/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2027. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

package std.unittest.diff

import std.collection.*
import std.unittest.common.*

func key(value: String): String {
    AssertPrintableMap<HashMap<String, Int64>, String, Int64>.prepareKey(value)
}

func trimmed(value: String): String {
    let text = PrettyText()
    text.pprintTrimmedValue(value)
    text.toString()
}

main(): Int64 {
    let prefix = "a" * 19
    runCase("short newline key") { key("\n") == "\" \"" }
    runCase("key cut inside a rune") { key(prefix + "€") == "\"" + prefix + "...\"" }
    runCase("value cut inside a rune") { trimmed(prefix + "€") == prefix + "..." }
    runCase("cut immediately after a rune") { trimmed("b" + "a" * 16 + "€xy") == "b" + "a" * 16 + "€..." }
    failures
}
