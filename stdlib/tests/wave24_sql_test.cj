// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

// Compile with the package sources to exercise invalid entries directly:
// cjc --test libs/std/database/sql/*.cj tests/wave24_sql_test.cj -o sql_test
package std.database.sql

import std.collection.*
import std.sync.{AtomicInt64, Barrier}
import std.unittest.*

private class TestConnection <: Connection {
    public prop state: ConnectionState {
        get() { ConnectionState.Connected }
    }
    public func getMetaData(): Map<String, String> { HashMap<String, String>() }
    public func prepareStatement(_: String): Statement { throw UnsupportedException() }
    public func createTransaction(): Transaction { throw UnsupportedException() }
    public func close(): Unit {}
    public func isClosed(): Bool { false }
}

private class TestDatasource <: Datasource {
    public func connect(): Connection { TestConnection() }
    public func setOption(_: String, _: String): Unit {}
    public func close(): Unit {}
    public func isClosed(): Bool { false }
}

@Test
class PoolTests {
    @TestCase
    func returnedConnectionCannotAccessDelegate(): Unit {
        let ds = PooledDatasource(TestDatasource())
        try {
            @Assert(ds.maxIdleSize, Int32.Max)
            ds.maxSize = 1
            let conn = ds.connect()
            conn.close()
            let reused = ds.connect()
            try {
                @Assert(reused.state == ConnectionState.Connected)
                @Assert(reused.getMetaData().isEmpty())
                @AssertThrows[SqlException](conn.state)
                @AssertThrows[SqlException](conn.getMetaData())
            } finally {
                reused.close()
            }
        } finally {
            ds.close()
        }
    }

    @TestCase
    func keepaliveValidatesBeforeReplacingTimer(): Unit {
        let ds = PooledDatasource(TestDatasource())
        try {
            ds.keepaliveTime = Duration.second
            @AssertThrows[IllegalArgumentException]({ => ds.keepaliveTime = Duration.Zero }())
            @Assert(ds.keepaliveTime, Duration.second)
        } finally {
            ds.close()
        }
    }

    @TestCase
    func idleLimitAndTimer(): Unit {
        let options = Options<Int64>(0, -1, Duration.minute, Duration.hour, Duration.minute,
            { => Some(1) }, { _ => Some(()) })
        let pool = ResourcePool(options)
        try {
            @Assert(pool.maxIdleSize, Int32.Max)
            @Assert(pool.maxSize, Int32.Max)
            let entry = pool.acquire(Duration.second).getOrThrow()
            entry.release()
            pool.checkLife()
            @Assert(refEq(pool.acquire(Duration.second).getOrThrow(), entry))
            entry.release()
            pool.maxIdleSize = 2
            @Assert(pool.maxIdleSize, 2)
            pool.maxIdleSize = -1
            @Assert(pool.maxIdleSize, Int32.Max)
            let old = pool.ticker
            pool.keepaliveTime = Duration.second
            @Assert(pool.ticker != old)
            @Assert(pool.keepaliveTime, Duration.second)
        } finally {
            pool.close()
        }
    }

    @TestCase
    func idleLimitUsesPoolMutex(): Unit {
        let options = Options<Int64>(1, 2, Duration.minute, Duration.hour, Duration.minute,
            { => Some(1) }, { _ => Some(()) })
        let pool = ResourcePool(options)
        try {
            let ready = Barrier(3)
            let (reader, writer) = synchronized(pool.mux) {
                let read = spawn {
                    ready.wait()
                    pool.maxIdleSize
                }
                let write = spawn {
                    ready.wait()
                    pool.maxIdleSize = 2
                }
                ready.wait()
                @AssertThrows[TimeoutException](read.get(Duration.millisecond * 50))
                @AssertThrows[TimeoutException](write.get(Duration.millisecond * 50))
                (read, write)
            }
            let observed = reader.get(Duration.second)
            @Assert(observed == 1 || observed == 2)
            writer.get(Duration.second)
            @Assert(pool.maxIdleSize, 2)
        } finally {
            pool.close()
        }
    }

    @TestCase
    func invalidIdleEntryReleasesCapacity(): Unit {
        let destroyed = AtomicInt64(0)
        let options = Options<Int64>(1, 1, Duration.minute, Duration.hour, Duration.minute,
            { => Some(1) }, { _ =>
                destroyed.fetchAdd(1)
                Some(())
            })
        let pool = ResourcePool(options)
        try {
            let first = pool.acquire(Duration.second).getOrThrow()
            first.release()
            first.isValid = false
            let next = pool.acquire(Duration.second).getOrThrow()
            @Assert(first.discarded)
            @Assert(destroyed.load(), 1)
            @Assert(pool.entryCount, 1)
            @Assert(pool.liveEntries.size, 1)
            @Assert(refEq(pool.liveEntries[0], next))
            next.release()
        } finally {
            pool.close()
        }
        @Assert(destroyed.load(), 2)
    }
}
