// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

import std.collection.ArrayList
import std.sync.Monitor
import std.sync.SyncCounter

foreign func CJ_MRT_ForceFullGC(): Unit

class Batch {
    let monitor = Monitor()
    var arrived = 0
    var release = false
    var total = 0

    func run(value: Int64): Unit {
        monitor.lock()
        monitor.lock()
        arrived += 1
        monitor.notifyAll()
        while (!release) {
            monitor.wait()
        }
        total += value
        monitor.unlock()
        monitor.unlock()
    }
}

// Hold more first-use queues than the idle pool can retain, then let
// their last waiters return on whichever carriers resume them.
func drainBurst(): Bool {
    let count = 1152
    let monitors = Array<Monitor>(count, { _ => Monitor() })
    let arrived = SyncCounter(count)
    let tasks = Array<Future<Bool>>(count, { i =>
        spawn {
            let monitor = monitors[i]
            monitor.lock()
            arrived.dec()
            let notified = monitor.wait()
            monitor.unlock()
            notified
        }
    })
    arrived.waitUntilZero()
    unsafe { CJ_MRT_ForceFullGC() }
    for (monitor in monitors) {
        monitor.lock()
        monitor.notify()
        monitor.unlock()
    }
    for (task in tasks) {
        if (!task.get()) {
            return false
        }
    }
    return true
}

main(): Int64 {
    if (!drainBurst() || !drainBurst()) {
        return 4
    }
    let workers = 12
    let rounds = 120
    for (round in 0..rounds) {
        let batch = Batch()
        let tasks = ArrayList<Future<Unit>>()
        for (worker in 1..=workers) {
            tasks.add(spawn { batch.run(worker) })
        }
        batch.monitor.lock()
        while (batch.arrived != workers) {
            batch.monitor.wait()
        }
        if (round % 12 == 0) {
            batch.monitor.unlock()
            unsafe { CJ_MRT_ForceFullGC() }
            batch.monitor.lock()
        }
        batch.release = true
        batch.monitor.notifyAll()
        batch.monitor.unlock()
        for (task in tasks) {
            task.get()
        }
        if (batch.total != workers * (workers + 1) / 2) {
            return 1
        }
        let timed = Monitor()
        timed.lock()
        let notified = timed.wait(timeout: Duration.millisecond)
        timed.unlock()
        if (notified) {
            return 2
        }

        timed.lock()
        let notifier = spawn {
            timed.lock()
            timed.notify()
            timed.unlock()
        }
        let notifiedBeforeTimeout = timed.wait(timeout: Duration.second)
        timed.unlock()
        notifier.get()
        if (!notifiedBeforeTimeout) {
            return 3
        }
    }
    println("monitor stress passed")
    return 0
}
