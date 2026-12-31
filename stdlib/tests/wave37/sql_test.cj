// Copyright (c) Huawei Technologies Co., Ltd. 2027. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

package std.database.sql

import std.sync.{AtomicInt64, SyncCounter}
import std.unittest.*

private func closeInBackground(pool: ResourcePool<Int64>): Future<Unit> {
    let closer = spawn { pool.close() }
    for (_ in 0..2000) {
        if (pool.isClosed()) {
            return closer
        }
        sleep(Duration.millisecond)
    }
    throw Exception("Pool did not start closing")
}

@Test
class PoolShutdownTests {
    @TestCase
    func closeWaitsForReleaseAndDestruction(): Unit {
        let destroying = SyncCounter(1)
        let finish = SyncCounter(1)
        let pool = ResourcePool(Options<Int64>(1, 1, Duration.minute, Duration.hour, Duration.minute,
            { => Some(1) }, { _ =>
                destroying.dec()
                finish.waitUntilZero(timeout: Duration.second * 5)
                Some(())
            }))
        let entry = pool.acquire(Duration.second).getOrThrow()
        let closer = closeInBackground(pool)
        @Expect(pool.acquire(Duration.Zero).isNone())
        @ExpectThrows[TimeoutException](closer.get(Duration.millisecond * 50))
        let returning = spawn { entry.release() }
        destroying.waitUntilZero(timeout: Duration.second)
        @Expect(destroying.count, 0)
        @ExpectThrows[TimeoutException](closer.get(Duration.millisecond * 50))
        finish.dec()
        returning.get(Duration.second)
        closer.get(Duration.second)
        @Assert(pool.entryCount, 0)
    }

    @TestCase
    func rejectedConstructionRollsBackOnce(): Unit {
        for (replace in [false, true]) {
            let creating = SyncCounter(1)
            let finish = SyncCounter(1)
            let created = AtomicInt64(0)
            let pool = ResourcePool(Options<Int64>(2, 2, Duration.minute, Duration.hour, Duration.minute,
                { =>
                    let id = created.fetchAdd(1)
                    if (id == 2) {
                        creating.dec()
                        finish.waitUntilZero(timeout: Duration.second * 5)
                    }
                    Some(id)
                }, { id =>
                    if (id == 2) {
                        throw SqlException("Destruction failed")
                    }
                    Some(())
                }))
            let live = pool.acquire(Duration.second).getOrThrow()
            let other = pool.acquire(Duration.second).getOrThrow()
            if (replace) {
                other.release()
                other.isValid = false
            } else {
                pool.discard(other)
            }
            let pending = spawn {
                try {
                    pool.acquire(Duration.second)
                    false
                } catch (_: SqlException) {
                    true
                }
            }
            creating.waitUntilZero(timeout: Duration.second)
            @Expect(creating.count, 0)
            let closer = closeInBackground(pool)
            finish.dec()
            @Expect(pending.get(Duration.second))
            @Expect(pool.entryCount, 1)
            @ExpectThrows[TimeoutException](closer.get(Duration.millisecond * 50))
            live.release()
            closer.get(Duration.second)
            @Assert(pool.entryCount, 0)
        }
    }

    @TestCase
    func failedConstructionReturnsCapacity(): Unit {
        let calls = AtomicInt64(0)
        let pool = ResourcePool(Options<Int64>(1, 1, Duration.minute, Duration.hour, Duration.minute,
            { =>
                match (calls.fetchAdd(1)) {
                    case 0 => throw SqlException("Construction failed")
                    case 1 => None
                    case _ => Some(1)
                }
            }, { _ => Some(()) }))
        @AssertThrows[SqlException](pool.acquire(Duration.Zero))
        @Assert(pool.entryCount, 0)
        @AssertThrows[Exception](pool.acquire(Duration.Zero))
        @Assert(pool.entryCount, 0)
        pool.acquire(Duration.Zero).getOrThrow().release()
        pool.close()
    }

    @TestCase
    func closeDrainsRemainingEntriesAfterDestructionFailure(): Unit {
        let destroyed = AtomicInt64(0)
        let pool = ResourcePool(Options<Int64>(2, 2, Duration.minute, Duration.hour, Duration.minute,
            { => Some(1) }, { _ =>
                if (destroyed.fetchAdd(1) == 0) {
                    throw SqlException("Destruction failed")
                }
                Some(())
            }))
        let first = pool.acquire(Duration.second).getOrThrow()
        let second = pool.acquire(Duration.second).getOrThrow()
        first.release()
        second.release()
        @AssertThrows[SqlException](pool.close())
        @Assert(destroyed.load(), 2)
        @Assert(pool.entryCount, 0)
    }

    @TestCase
    func idleLimitAppliedAtMaintenance(): Unit {
        let pool = ResourcePool(Options<Int64>(1, 2, Duration.minute, Duration.hour, Duration.minute,
            { => Some(1) }, { _ => Some(()) }))
        let a = pool.acquire(Duration.second).getOrThrow()
        let b = pool.acquire(Duration.second).getOrThrow()
        a.release()
        b.release()
        try {
            pool.checkLife()
            @Assert(pool.idleEntry.size, 1)
            @Assert(pool.entryCount, 1)
        } finally {
            pool.close()
        }
    }
}
