/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

// Regression test: an entryView callback that re-enters ConcurrentHashMap on
// the same key during a concurrent resize must not deadlock against another
// writer migrating that bucket into the new table.
import std.collection.concurrent.*
import std.sync.*
import std.time.*

private func runCase(name: String, triggerContender: (ConcurrentHashMap<Int64, Int64>) -> Unit): Unit {
    let map = ConcurrentHashMap<Int64, Int64>(16, concurrencyLevel: 16)
    map.add(0, 100)
    let inCb = AtomicBool(false)
    let go = AtomicBool(false)
    let aDone = AtomicBool(false)
    let bDone = AtomicBool(false)

    let threadA = spawn {
        map.entryView(0) { _ =>
            inCb.store(true)
            while (!go.load()) {
                sleep(Duration.millisecond)
            }
            // Reentrant write on the same key after a newer table is published.
            map.add(0, 7)
        }
        aDone.store(true)
    }

    while (!inCb.load()) {
        sleep(Duration.millisecond)
    }

    // Publish the 32-bucket table while threadA still holds key 0's stripe on
    // the 16-bucket table.
    map.add(1, 1)
    map.add(1, 2)

    let threadB = spawn {
        triggerContender(map)
        bDone.store(true)
    }

    // Give threadB time to reach the predecessor freeze for key 0.
    sleep(Duration.millisecond * 200)
    go.store(true)

    let deadline = DateTime.now() + Duration.second * 5
    while ((!aDone.load() || !bDone.load()) && DateTime.now() < deadline) {
        sleep(Duration.millisecond * 10)
    }
    if (!aDone.load() || !bDone.load()) {
        throw Exception("DEADLOCK in ${name}: aDone=${aDone.load()} bDone=${bDone.load()}")
    }
    threadA.get(Duration.second * 2)
    threadB.get(Duration.second * 2)
    if (map.get(1) != Some(2)) {
        throw Exception("FAIL in ${name}: key 1 expected Some(2), got ${map.get(1)}")
    }
}

main(): Int64 {
    for (round in 0..3) {
        runCase("add-r${round}") { m => m.add(0, 9) }
        runCase("addIfAbsent-r${round}") { m => m.addIfAbsent(0, 9) }
        runCase("entryView-r${round}") { m => m.entryView(0) { v => v.value = 9 } }
        runCase("remove-r${round}") { m => m.remove(0) }
        runCase("migrate-r${round}") { m =>
            m.add(17, 17)
            m.add(33, 33)
        }
    }
    println("PASS concurrent_hash_map_reentrant_resize_deadlock")
    return 0
}
