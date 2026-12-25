/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 */

// The `@local?` substring search overloads must agree with the plain ones.
// Needs a stdlib built with local_mode_api=on; compile with --enable-local-mode.

var totalChecks: Int64 = 0
var failures: Int64 = 0

func compare(h: String, n: String): Unit {
    let hl: String @local? = h
    let nl: String @local? = n
    let got = hl.indexOf(nl) ?? -1
    let want = h.indexOf(n) ?? -1
    let has = hl.contains(nl)
    totalChecks += 2
    if (got != want || has != (want >= 0)) {
        failures++
        if (failures <= 20) {
            println("FAIL: hay.size=${h.size} needle='${n}' local=${got} plain=${want} contains=${has}")
        }
    }
}

func repeated(unit: String, times: Int64): String {
    let sb = StringBuilder()
    for (_ in 0..times) {
        sb.append(unit)
    }
    return sb.toString()
}

main(): Int64 {
    let buf = repeated("abaabbaaabcabdabcabcabaabab", 40)
    for (size in 0..40) {
        for (start in 0..12) {
            for (len in 0..14) {
                let h = buf[start..start + size]
                compare(h, buf[start + size / 2..start + size / 2 + len])
                compare(h, buf[start + size - len / 2 + 7..start + size - len / 2 + 7 + len])
            }
        }
    }
    for (len in [2, 5, 8, 9, 16, 33, 64, 100]) {
        let run = repeated("a", len - 1)
        for (n in [run + "b", "b" + run, run[0..len / 2] + "b" + run[len / 2..]]) {
            for (pad in 0..64) {
                compare(repeated("a", pad * 9) + n + repeated("a", pad), n)
                compare(repeated("a", pad * 9), n)
                compare(buf[pad..] + n + buf, n)
            }
        }
    }
    println("checks=${totalChecks} failures=${failures}")
    println(if (failures == 0) { "STRING_SEARCH_LOCAL_W10: PASS" } else { "STRING_SEARCH_LOCAL_W10: FAIL" })
    return if (failures == 0) { 0 } else { 1 }
}
