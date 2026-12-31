/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2027. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

var failures = 0

func runCase(name: String, test: () -> Bool) {
    try {
        if (test()) {
            println("PASS ${name}")
            return
        }
        println("FAIL ${name}")
    } catch (e: Exception) {
        println("FAIL ${name} ${e}")
    }
    failures++
}
