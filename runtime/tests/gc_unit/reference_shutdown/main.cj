// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
import std.runtime.*
import std.sync.*

foreign func shutdownMarker(): Unit

let entered = AtomicBool(false)
let releaseFirst = AtomicBool(false)
let count = AtomicInt64(0)

class Finalizable {
    let id: Int64
    init(id: Int64) { this.id = id }
    ~init() {
        if (id == -1) {
            entered.store(true)
            while (!releaseFirst.load()) { sleep(Duration.millisecond) }
        }
        println("FINALIZED ${id}")
        count.fetchAdd(1)
    }
}

func allocate(first: Int64, last: Int64): Unit {
    for (id in first..last) { let _ = Finalizable(id) }
}

main(args: Array<String>): Int64 {
    let backlog = args[0] == "pending"
    allocate(-1, 0)
    gc(heavy: true)
    gc(heavy: true)
    while (!entered.load()) { sleep(Duration.millisecond) }
    if (backlog) {
        // Discover a full second batch while the only consumer is occupied.
        allocate(0, 64)
        gc(heavy: true)
        gc(heavy: true)
    }
    releaseFirst.store(true)
    if (!backlog) {
        while (count.load() != 1) { sleep(Duration.millisecond) }
        sleep(10 * Duration.millisecond)
    }
    unsafe { shutdownMarker() }
    return 0
}
