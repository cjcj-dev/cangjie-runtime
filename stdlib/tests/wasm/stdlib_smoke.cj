/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

import std.env.*
import std.sync.*
import std.time.*
import std.random.Random

func check(condition: Bool, description: String): Unit {
    if (!condition) {
        throw IllegalStateException(description)
    }
}

main(args: Array<String>): Int64 {
    let key = "CJ_STDLIB_WASM_SMOKE"
    removeVariable(key)
    check(getVariable(key).isNone(), "removed environment key")
    setVariable(key, "a=b")
    check(getVariable(key) == Some("a=b"), "environment lookup")
    var found = false
    for ((name, value) in getVariables() where name == key) {
        found = value == "a=b"
    }
    check(found, "environment enumeration")

    let monotonic = MonoTime.now()
    let random = Random()
    check(MonoTime.now() >= monotonic, "monotonic clock")
    check(Random(42).nextUInt64() == Random(42).nextUInt64(), "explicit seed")

    let mutex = Mutex()
    let monitor = Monitor()
    let completed = AtomicBool(false)
    let counter = AtomicInt64(0)
    let worker = spawn {
        synchronized(mutex) {
            counter.fetchAdd(1)
            check(getVariable(key) == Some("a=b"), "worker environment lookup")
            removeVariable(key)
        }
        synchronized(monitor) {
            completed.store(true)
            monitor.notifyAll()
        }
        random.nextUInt64()
    }

    if (args.contains("--wait")) {
        synchronized(monitor) {
            while (!completed.load()) {
                check(monitor.wait(timeout: Duration.second * 5), "monitor notification")
            }
        }
    }
    worker.get()
    check(completed.load() && counter.load() == 1, "spawn, atomics and future completion")
    check(getVariable(key).isNone(), "worker environment mutation")
    getStdOut().writeln("PASS std.env, std.sync, std.time and std.random")
    return 0
}
