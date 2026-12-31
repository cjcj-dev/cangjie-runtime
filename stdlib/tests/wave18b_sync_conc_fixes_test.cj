// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

import std.collection.ArrayList
import std.concurrent.*
import std.sync.*

private func check(condition: Bool, message: String): Unit {
    if (!condition) {
        throw IllegalStateException(message)
    }
}

private func expectThrows<E>(action: () -> Unit, message: String): Unit where E <: Exception {
    try {
        action()
    } catch (_: E) {
        return
    }
    throw IllegalStateException(message)
}

// 1. MutexCondition.waitUntil re-evaluates predicate() on timeout under the re-acquired lock
private func checkMutexWaitUntilRechecksPredicateOnTimeout(): Unit {
    let m = Mutex()
    let calls = AtomicInt64(0)
    synchronized(m) {
        let cond = m.condition()
        let ok = cond.waitUntil({ =>
            let n = calls.fetchAdd(1)
            // First check (before wait) returns false; post-timeout re-check returns true
            n >= 1
        }, timeout: Duration.millisecond * 10)
        check(ok, "MutexCondition.waitUntil must re-evaluate predicate() on timeout and return true")
        check(calls.load() >= 2, "MutexCondition.waitUntil predicate must be evaluated at least twice")
    }

    // Still returns false when predicate remains false on timeout
    synchronized(m) {
        let cond = m.condition()
        let ok = cond.waitUntil({ => false }, timeout: Duration.millisecond * 10)
        check(!ok, "MutexCondition.waitUntil must return false when predicate stays false")
    }
}

// 2. ReadWriteLockCondition.waitUntil re-evaluates predicate() on timeout AND checks checkNoReadLockHeld()
private func checkRwLockConditionFixes(): Unit {
    let rwl = ReadWriteLock(fair: true)
    let calls = AtomicInt64(0)
    rwl.writeLock.lock()
    try {
        let cond = rwl.writeLock.condition()
        let ok = cond.waitUntil({ =>
            let n = calls.fetchAdd(1)
            n >= 1
        }, timeout: Duration.millisecond * 10)
        check(ok, "ReadWriteLockCondition.waitUntil must re-evaluate predicate() on timeout and return true")
        check(calls.load() >= 2, "ReadWriteLockCondition.waitUntil predicate must be evaluated at least twice")

        let stillFalse = cond.waitUntil({ => false }, timeout: Duration.millisecond * 10)
        check(!stillFalse, "ReadWriteLockCondition.waitUntil must return false when predicate stays false")

        // Acquire read lock while holding write lock: waitUntil must reject even if predicate is initially true
        rwl.readLock.lock()
        try {
            expectThrows<IllegalSynchronizationStateException>(
                { => cond.waitUntil({ => true }) },
                "ReadWriteLockCondition.waitUntil must checkNoReadLockHeld even when predicate is true"
            )
            expectThrows<IllegalSynchronizationStateException>(
                { =>
                    let _ = cond.waitUntil({ => true }, timeout: Duration.millisecond * 10)
                },
                "ReadWriteLockCondition.waitUntil(timeout) must checkNoReadLockHeld even when predicate is true"
            )
        } finally {
            rwl.readLock.unlock()
        }
    } finally {
        rwl.writeLock.unlock()
    }
}

// 3. SyncList FIFO ordering: waiters queued on ReadWriteLockCondition wake in FIFO order under notify()
private func checkSyncListFifoOrder(): Unit {
    let rwl = ReadWriteLock(fair: true)
    let orderLock = Mutex()
    let wakeOrder = ArrayList<Int64>()
    let allowWake = AtomicBool(false)

    rwl.writeLock.lock()
    let cond = rwl.writeLock.condition()
    rwl.writeLock.unlock()

    let count = 4
    let entered = Array<AtomicBool>(count) { _ => AtomicBool(false) }
    let futures = ArrayList<Future<Unit>>()

    for (i in 0..count) {
        let idx = i
        let f = spawn {
            rwl.writeLock.lock()
            try {
                entered[idx].store(true)
                cond.waitUntil({ => allowWake.load() })
                synchronized(orderLock) {
                    wakeOrder.add(idx)
                }
            } finally {
                rwl.writeLock.unlock()
            }
        }
        futures.add(f)
        // Wait until this waiter has entered the lock and reached waitUntil
        while (!entered[idx].load()) {
            sleep(Duration.millisecond)
        }
        // Give the waiter time to enqueue into SyncList and unlock
        sleep(Duration.millisecond * 15)
    }

    // Acquire write lock to guarantee all waiters have released it and are parked in SyncList
    rwl.writeLock.lock()
    allowWake.store(true)
    rwl.writeLock.unlock()

    // Notify one-by-one, letting each woken waiter record its index before notifying the next
    for (k in 0..count) {
        rwl.writeLock.lock()
        cond.notify()
        rwl.writeLock.unlock()
        while (true) {
            var sz = 0
            synchronized(orderLock) {
                sz = wakeOrder.size
            }
            if (sz > k) {
                break
            }
            sleep(Duration.millisecond)
        }
    }

    for (f in futures) {
        f.get(Duration.second * 5)
    }

    check(wakeOrder.size == count, "all waiters must wake")
    for (i in 0..count) {
        check(wakeOrder[i] == i, "SyncList must wake waiters in FIFO order, got index ${wakeOrder[i]} at pos ${i}")
    }
}

// 4. Fair-mode ReadWriteLock writer/reader handoff + no deadlock under contention
private func checkFairRwLockHandoffAndStress(): Unit {
    let rwl = ReadWriteLock(fair: true)
    let eventsLock = Mutex()
    let events = ArrayList<Int64>()
    let writerStarted = AtomicBool(false)
    let readerStarted = AtomicBool(false)

    // Hold read lock, enqueue writer, then enqueue fair reader behind writer
    rwl.readLock.lock()
    let writer = spawn {
        writerStarted.store(true)
        rwl.writeLock.lock()
        try {
            synchronized(eventsLock) {
                events.add(1) // writer
            }
        } finally {
            rwl.writeLock.unlock()
        }
    }
    while (!writerStarted.load()) {
        sleep(Duration.millisecond)
    }
    sleep(Duration.millisecond * 15)

    let reader = spawn {
        readerStarted.store(true)
        rwl.readLock.lock()
        try {
            synchronized(eventsLock) {
                events.add(2) // reader
            }
        } finally {
            rwl.readLock.unlock()
        }
    }
    while (!readerStarted.load()) {
        sleep(Duration.millisecond)
    }
    sleep(Duration.millisecond * 15)

    rwl.readLock.unlock()
    writer.get(Duration.second * 5)
    reader.get(Duration.second * 5)

    check(events.size == 2 && events[0] == 1 && events[1] == 2,
        "fair ReadWriteLock must grant waiting writer before queued reader")

    // Multi-threaded mutual-exclusion + downgrade stress (fair and unfair)
    for (fair in [true, false]) {
        let lock = ReadWriteLock(fair: fair)
        let activeReaders = AtomicInt64(0)
        let activeWriters = AtomicInt64(0)
        let sharedVal = AtomicInt64(0)
        let workers = ArrayList<Future<Unit>>()

        for (w in 0..4) {
            let id = w
            workers.add(spawn {
                for (_ in 0..50) {
                    if (id % 2 == 0) {
                        lock.writeLock.lock()
                        try {
                            let ws = activeWriters.fetchAdd(1) + 1
                            check(ws == 1 && activeReaders.load() == 0, "writer mutual exclusion violated")
                            sharedVal.fetchAdd(1)
                            // Exercise lock downgrade
                            lock.readLock.lock()
                            activeWriters.fetchSub(1)
                        } finally {
                            lock.writeLock.unlock()
                        }
                        try {
                            activeReaders.fetchAdd(1)
                            check(activeWriters.load() == 0, "downgraded reader saw active writer")
                            let _ = sharedVal.load()
                            activeReaders.fetchSub(1)
                        } finally {
                            lock.readLock.unlock()
                        }
                    } else {
                        lock.readLock.lock()
                        try {
                            activeReaders.fetchAdd(1)
                            check(activeWriters.load() == 0, "reader saw active writer")
                            let _ = sharedVal.load()
                            activeReaders.fetchSub(1)
                        } finally {
                            lock.readLock.unlock()
                        }
                    }
                }
            })
        }
        for (f in workers) {
            f.get(Duration.second * 10)
        }
        check(sharedVal.load() == 100, "all writer increments must be preserved")
    }
}

// 5. ThreadGroup concurrent consumption must not underflow unconsumed or hang
private func checkThreadGroupConcurrentConsume(): Unit {
    for (_ in 0..20) {
        let consumed = AtomicInt64(0)
        let sum = AtomicInt64(0)
        let startGate = SyncCounter(1)
        threadScope<Int64, Unit> { group =>
            group.launch {
                sleep(Duration.millisecond * 5)
                10
            }
            group.launch {
                sleep(Duration.millisecond * 5)
                20
            }
            let consumers = ArrayList<Future<Unit>>()
            for (_ in 0..6) {
                consumers.add(spawn {
                    startGate.waitUntilZero()
                    let iter = group.iterator()
                    while (let Some(v) <- iter.next()) {
                        consumed.fetchAdd(1)
                        sum.fetchAdd(v)
                    }
                })
            }
            startGate.dec()
            for (c in consumers) {
                c.get(Duration.second * 5)
            }
        }
        check(consumed.load() == 2, "concurrent ThreadGroup consumers must consume exactly 2 results, got ${consumed.load()}")
        check(sum.load() == 30, "concurrent ThreadGroup sum must be 30, got ${sum.load()}")
    }

    // Exception propagation + cancellation path
    expectThrows<IllegalArgumentException>({ =>
        threadScope<Int64, Unit> { group =>
            group.launch {
                sleep(Duration.millisecond * 20)
                1
            }
            throw IllegalArgumentException("scope failure")
        }
    }, "threadScope must rethrow body exception after draining")
}

// 6. Timer periodic fast reload safety (heap.poll before execute)
private func checkTimerFastReload(): Unit {
    let ticks = AtomicInt64(0)
    let done = SyncCounter(1)
    let t = Timer.repeat(Duration.Zero, Duration.millisecond, { =>
        let n = ticks.fetchAdd(1) + 1
        if (n == 10) {
            done.dec()
        }
    })
    done.waitUntilZero(timeout: Duration.second * 5)
    t.cancel()
    check(ticks.load() >= 10, "fast periodic timer must deliver at least 10 ticks")
}

main(): Unit {
    checkMutexWaitUntilRechecksPredicateOnTimeout()
    checkRwLockConditionFixes()
    checkSyncListFifoOrder()
    checkFairRwLockHandoffAndStress()
    checkThreadGroupConcurrentConsume()
    checkTimerFastReload()
    println("wave18b_sync_conc_fixes_test: ALL PASS")
}
