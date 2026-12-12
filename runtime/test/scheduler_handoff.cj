// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

import std.runtime.gc
import std.sync.*

// Run with several carriers and a process timeout. At the end of each
// chain the owner stops dispatching, leaving a child for a thief.
func chain(remaining: Int64, visits: AtomicInt64, finished: SyncCounter): Unit {
    visits.fetchAdd(1)
    if (remaining > 0) {
        spawn { chain(remaining - 1, visits, finished) }
        return
    }
    let ready = AtomicBool(false)
    let child = spawn { ready.store(true) }
    while (!ready.load()) {}
    child.get()
    finished.dec()
}

main(): Int64 {
    let depth = 2048
    let visits = AtomicInt64(0)
    for (round in 1..=64) {
        let finished = SyncCounter(1)
        spawn { chain(depth, visits, finished) }
        sleep(Duration.nanosecond)
        if (round % 8 == 0) {
            gc(heavy: true)
        }
        finished.waitUntilZero()
        if (visits.load() != round * (depth + 1)) {
            return 1
        }
    }
    println("scheduler handoff passed")
    return 0
}
