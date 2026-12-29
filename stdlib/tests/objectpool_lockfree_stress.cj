// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

package objectpoolstress

import std.objectpool.*
import std.runtime.gc
import std.sync.*

var totalChecks: Int64 = 0

func check(ok: Bool, message: String): Unit {
    if (!ok) {
        throw IllegalStateException("CHECK FAILED: ${message}")
    }
    totalChecks++
}

func parallel(count: Int64, work: (Int64) -> Unit): Unit {
    let gate = Barrier(count)
    let jobs = Array(count) { i =>
        spawn {
            gate.wait()
            work(i)
        }
    }
    for (job in jobs) {
        job.get(Duration.second * 60)
    }
}

class PooledBuf {
    let id: Int64
    let busy = AtomicBool(false)
    var uses: Int64 = 0
    var payload: Int64 = 0

    init(id: Int64) {
        this.id = id
    }
}

func testSingleThreadAndOverflowOrder(): Unit {
    let created = AtomicInt64(0)
    let resets = AtomicInt64(0)
    let pool = ObjectPool<PooledBuf>(
        { => PooledBuf(created.fetchAdd(1)) },
        resetFunc: { item =>
            check(item.busy.compareAndSwap(false, true), "st duplicate lease")
            item.uses++
            resets.fetchAdd(1)
            item
        }
    )

    // Allocate 4 objects so putting all 4 exercises slot0, slot1, and overflow.
    let a = pool.get()
    let b = pool.get()
    let c = pool.get()
    let d = pool.get()
    check(created.load() == 4, "4 initial allocations")
    check(a.uses == 1 && b.uses == 1 && c.uses == 1 && d.uses == 1, "reset on new")

    a.busy.store(false)
    b.busy.store(false)
    c.busy.store(false)
    d.busy.store(false)
    pool.put(a)
    pool.put(b)
    pool.put(c)
    pool.put(d)

    gc(heavy: true)

    let g0 = pool.get()
    let g1 = pool.get()
    let g2 = pool.get()
    let g3 = pool.get()
    check(refEq(a, g0) && refEq(b, g1) && refEq(c, g2) && refEq(d, g3), "slot0/slot1/overflow FIFO order across GC")
    check(created.load() == 4, "no extra allocation on full drain")
    check(resets.load() == 8, "reset count after drain")
    check(g0.uses == 2 && g1.uses == 2 && g2.uses == 2 && g3.uses == 2, "uses incremented on reuse")

    g0.busy.store(false)
    g1.busy.store(false)
    g2.busy.store(false)
    g3.busy.store(false)
    pool.put(g0)
    pool.put(g1)

    // Interleaved put/get hits fast slot immediately, then drains second slot.
    let h0 = pool.get()
    check(refEq(g0, h0), "fast slot hit")
    h0.busy.store(false)
    pool.put(g2)
    let h1 = pool.get()
    let h2 = pool.get()
    check(refEq(g2, h1) && refEq(g1, h2), "interleaved fast slot reuse then second slot")

    // Default resetFunc = None path
    let plainCreated = AtomicInt64(0)
    let plainPool = ObjectPool<PooledBuf>({ => PooledBuf(plainCreated.fetchAdd(1)) })
    let p0 = plainPool.get()
    plainPool.put(p0)
    let p1 = plainPool.get()
    check(refEq(p0, p1) && plainCreated.load() == 1, "no-resetFunc reuse")

    // Reset function replacing the returned instance
    let replacePool = ObjectPool<PooledBuf>(
        { => PooledBuf(1) },
        resetFunc: { item =>
            if (item.id == 1) { PooledBuf(2) } else { item }
        }
    )
    let r0 = replacePool.get()
    check(r0.id == 2, "resetFunc replacement on new")
    replacePool.put(PooledBuf(1))
    let r1 = replacePool.get()
    check(r1.id == 2, "resetFunc replacement on pooled")

    println("PASS single-thread order, overflow, GC, and resetFunc")
}

func testReentrantAndExceptionSafety(): Unit {
    let failNext = AtomicBool(true)
    let created = AtomicInt64(0)
    let pool = ObjectPool<PooledBuf>(
        { =>
            if (failNext.swap(false)) {
                throw IllegalArgumentException("simulated newFunc failure")
            }
            PooledBuf(created.fetchAdd(1))
        },
        resetFunc: { item =>
            if (item.payload == -1) {
                item.payload = 0
                throw IllegalArgumentException("simulated resetFunc failure")
            }
            item
        }
    )

    var threwNew = false
    try {
        let _ = pool.get()
    } catch (_: IllegalArgumentException) {
        threwNew = true
    }
    check(threwNew, "newFunc exception propagated")

    let item = pool.get()
    item.payload = -1
    pool.put(item)
    var threwReset = false
    try {
        let _ = pool.get()
    } catch (_: IllegalArgumentException) {
        threwReset = true
    }
    check(threwReset, "resetFunc exception propagated")

    // Shard remains healthy after callback exceptions.
    pool.put(item)
    let recovered = pool.get()
    check(refEq(item, recovered) && recovered.payload == 0, "pool healthy after exceptions")

    // Reentrant pool access inside resetFunc must never deadlock.
    let reentrant = ObjectPool<PooledBuf>({ => PooledBuf(created.fetchAdd(1)) })
    let outer = ObjectPool<PooledBuf>(
        { => PooledBuf(created.fetchAdd(1)) },
        resetFunc: { obj =>
            let nested = reentrant.get()
            nested.payload++
            reentrant.put(nested)
            obj
        }
    )
    let x = outer.get()
    outer.put(x)
    let y = outer.get()
    check(refEq(x, y), "reentrant callback reuse")
    println("PASS exception and reentrancy safety")
}

func test64ThreadSteadyReuse(): Unit {
    let workers: Int64 = 64
    let iters: Int64 = 2000
    let created = AtomicInt64(0)
    let resets = AtomicInt64(0)
    let leaseErrors = AtomicInt64(0)

    let pool = ObjectPool<PooledBuf>(
        { => PooledBuf(created.fetchAdd(1)) },
        resetFunc: { item =>
            if (!item.busy.compareAndSwap(false, true)) {
                leaseErrors.fetchAdd(1)
            }
            item.uses++
            resets.fetchAdd(1)
            item
        }
    )

    parallel(workers) { tid =>
        for (i in 0..iters) {
            let obj = pool.get()
            obj.payload = tid * iters + i
            if (!obj.busy.swap(false)) {
                leaseErrors.fetchAdd(1)
            }
            pool.put(obj)
        }
    }

    check(leaseErrors.load() == 0, "64T zero duplicate leases (errors=${leaseErrors.load()})")
    check(resets.load() == workers * iters, "64T exact reset count (${resets.load()})")
    check(created.load() <= workers * 4, "64T high reuse (created=${created.load()})")
    println("PASS 64T steady reuse (created=${created.load()}, ops=${resets.load()})")
}

func test64ThreadBurstOverflowAndGC(): Unit {
    let workers: Int64 = 64
    let bursts: Int64 = 500
    let created = AtomicInt64(0)
    let resets = AtomicInt64(0)
    let leaseErrors = AtomicInt64(0)

    let pool = ObjectPool<PooledBuf>(
        { => PooledBuf(created.fetchAdd(1)) },
        resetFunc: { item =>
            if (!item.busy.compareAndSwap(false, true)) {
                leaseErrors.fetchAdd(1)
            }
            resets.fetchAdd(1)
            item
        }
    )

    parallel(workers) { tid =>
        for (b in 0..bursts) {
            let o0 = pool.get()
            let o1 = pool.get()
            let o2 = pool.get()
            let o3 = pool.get()
            if (refEq(o0, o1) || refEq(o0, o2) || refEq(o0, o3) ||
                refEq(o1, o2) || refEq(o1, o3) || refEq(o2, o3)) {
                leaseErrors.fetchAdd(1)
            }
            o0.payload = tid + b
            o1.payload = tid + b + 1
            o2.payload = tid + b + 2
            o3.payload = tid + b + 3
            if (tid == 0 && b == bursts / 2) {
                gc(heavy: true)
            }
            if (!o0.busy.swap(false) || !o1.busy.swap(false) ||
                !o2.busy.swap(false) || !o3.busy.swap(false)) {
                leaseErrors.fetchAdd(1)
            }
            pool.put(o0)
            pool.put(o1)
            pool.put(o2)
            pool.put(o3)
        }
    }

    check(leaseErrors.load() == 0, "64T burst zero duplicate leases (errors=${leaseErrors.load()})")
    check(resets.load() == workers * bursts * 4, "64T burst exact reset count (${resets.load()})")
    check(created.load() <= workers * 8, "64T burst bounded allocations (created=${created.load()})")
    println("PASS 64T burst overflow + GC (created=${created.load()}, ops=${resets.load()})")
}

func test128ThreadShardCollisionStress(): Unit {
    let workers: Int64 = 128
    let iters: Int64 = 1000
    let created = AtomicInt64(0)
    let resets = AtomicInt64(0)
    let leaseErrors = AtomicInt64(0)

    let pool = ObjectPool<PooledBuf>(
        { => PooledBuf(created.fetchAdd(1)) },
        resetFunc: { item =>
            if (!item.busy.compareAndSwap(false, true)) {
                leaseErrors.fetchAdd(1)
            }
            resets.fetchAdd(1)
            item
        }
    )

    parallel(workers) { tid =>
        for (i in 0..iters) {
            let x = pool.get()
            let y = pool.get()
            if (refEq(x, y)) {
                leaseErrors.fetchAdd(1)
            }
            if (tid == 0 && i == iters / 2) {
                gc(heavy: true)
            }
            if (!x.busy.swap(false) || !y.busy.swap(false)) {
                leaseErrors.fetchAdd(1)
            }
            pool.put(x)
            pool.put(y)
        }
    }

    check(leaseErrors.load() == 0, "128T zero duplicate leases (errors=${leaseErrors.load()})")
    check(resets.load() == workers * iters * 2, "128T exact reset count (${resets.load()})")
    println("PASS 128T shard-collision stress (created=${created.load()}, ops=${resets.load()})")
}

main(): Unit {
    testSingleThreadAndOverflowOrder()
    testReentrantAndExceptionSafety()
    test64ThreadSteadyReuse()
    test64ThreadBurstOverflowAndGC()
    test128ThreadShardCollisionStress()
    println("ALL PASSED total_checks=${totalChecks}")
}
