/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

// Regression test: ConcurrentHashMapIterator.latestValidBucket must not skip a
// bucket when migration finishes and detaches curHT.pre between reading
// curHT.buckets[i] and curHT.pre.
import std.collection.concurrent.*
import std.sync.*

main(): Int64 {
    let rounds = 80
    let pinnedCount = 128
    let extraPerWriter = 1024
    let writerCount = 4
    let readerCount = 4

    for (round in 0..rounds) {
        let map = ConcurrentHashMap<Int64, Int64>(1, concurrencyLevel: 4)
        for (k in 0..pinnedCount) {
            map.add(k, k * 10 + 1)
        }

        let start = AtomicBool(false)
        let writersDone = AtomicInt64(0)
        let failed = AtomicBool(false)

        let writers = Array<Future<Unit>>(writerCount, { wid =>
            spawn {
                while (!start.load()) {}
                let base = 10000 + wid * extraPerWriter
                for (i in 0..extraPerWriter) {
                    map.add(base + i, i)
                }
                writersDone.fetchAdd(1)
            }
        })

        let readers = Array<Future<Unit>>(readerCount, { _ =>
            spawn {
                while (!start.load()) {}
                let seen = Array<Int64>(pinnedCount, repeat: 0)
                while (writersDone.load() < writerCount && !failed.load()) {
                    for (i in 0..pinnedCount) {
                        seen[i] = 0
                    }
                    for ((k, v) in map) {
                        if (k >= 0 && k < pinnedCount) {
                            if (v != k * 10 + 1) {
                                println("FAIL round=${round}: key ${k} wrong value ${v}")
                                failed.store(true)
                                return
                            }
                            seen[k] += 1
                        }
                    }
                    for (i in 0..pinnedCount) {
                        if (seen[i] != 1) {
                            println("FAIL round=${round}: pinned key ${i} seen ${seen[i]} times")
                            failed.store(true)
                            return
                        }
                    }
                }
            }
        })

        start.store(true)
        for (w in writers) { w.get() }
        for (r in readers) { r.get() }
        if (failed.load()) {
            return 1
        }

        let seen = Array<Int64>(pinnedCount, repeat: 0)
        var total = 0
        for ((k, v) in map) {
            total += 1
            if (k >= 0 && k < pinnedCount) {
                if (v != k * 10 + 1) {
                    println("FAIL round=${round} final: key ${k} wrong value ${v}")
                    return 1
                }
                seen[k] += 1
            }
        }
        for (i in 0..pinnedCount) {
            if (seen[i] != 1) {
                println("FAIL round=${round} final: pinned key ${i} seen ${seen[i]} times")
                return 1
            }
        }
        let expectedTotal = pinnedCount + writerCount * extraPerWriter
        if (total != expectedTotal) {
            println("FAIL round=${round} final: total=${total} expected=${expectedTotal}")
            return 1
        }
    }
    println("PASS chm_resize_iter rounds=${rounds} pinned=${pinnedCount}")
    return 0
}
