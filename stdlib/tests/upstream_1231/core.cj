// Copyright (c) Huawei Technologies Co., Ltd. 2027. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
package std.core

main(): Int64 {
    let worker = spawn {
        ThreadLocal<Int64>().set(1)
        Thread.currentThread._threadLocalMap.isSome()
    }
    if (!worker.get()) { return 1 }
    while (worker.thread.state.toString() != "Terminated") { sleep(Duration.millisecond) }
    if (worker.thread._threadLocalMap.isSome()) { return 2 }
    println("thread-local storage released")

    // An unbound Thread has a null handle. A leaked acquisition makes
    // clearRuntimeCJThreadHandle spin forever (run with an outer timeout).
    let unbound = Thread()
    try {
        let _ = unbound.state
        return 3
    } catch (_: Error) {}
    unbound.clearRuntimeCJThreadHandle()
    if (unbound.state.toString() != "Terminated") { return 4 }
    println("failed handle acquisition rolled back")
    return 0
}
