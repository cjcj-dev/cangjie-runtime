/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

package wave3stdlibtest

import std.collection.*
import std.console.*
import std.database.sql.*
import std.env.*
import std.fs.*
import std.io.*
import std.math.numeric.*
import std.process.*
import std.sync.*
import std.time.*

func assertEq<T>(actual: T, expected: T, msg: String): Unit where T <: Equatable<T> & ToString {
    if (actual != expected) {
        throw Exception("${msg}: expected '${expected}', got '${actual}'")
    }
}

func assertTrue(cond: Bool, msg: String): Unit {
    if (!cond) {
        throw Exception("Assertion failed: ${msg}")
    }
}

// ============================================================================
// Mock SQL Driver / Connection for ResourcePool tests (Bug #1)
// ============================================================================
class MockConnection <: Connection {
    private let id: Int64
    private let closedFlag = AtomicBool(false)
    private let closedCounter: AtomicInt64
    private let doubleClosedCounter: AtomicInt64

    init(id: Int64, closedCounter: AtomicInt64, doubleClosedCounter: AtomicInt64) {
        this.id = id
        this.closedCounter = closedCounter
        this.doubleClosedCounter = doubleClosedCounter
    }

    public prop state: ConnectionState {
        get() {
            if (closedFlag.load()) { ConnectionState.Closed } else { ConnectionState.Connected }
        }
    }

    public func isClosed(): Bool {
        closedFlag.load()
    }

    public func close(): Unit {
        if (closedFlag.compareAndSwap(false, true)) {
            closedCounter.fetchAdd(1)
        } else {
            doubleClosedCounter.fetchAdd(1)
        }
    }

    public func getMetaData(): Map<String, String> {
        HashMap<String, String>()
    }

    public func prepareStatement(_: String): Statement {
        throw UnsupportedException("mock")
    }

    public func createTransaction(): Transaction {
        throw UnsupportedException("mock")
    }
}

class MockDatasource <: Datasource {
    let created = AtomicInt64(0)
    let closed = AtomicInt64(0)
    let doubleClosed = AtomicInt64(0)
    private let dsClosed = AtomicBool(false)

    public func connect(): Connection {
        let id = created.fetchAdd(1)
        MockConnection(id, closed, doubleClosed)
    }

    public func setOption(_: String, _: String): Unit {}

    public func isClosed(): Bool {
        dsClosed.load()
    }

    public func close(): Unit {
        dsClosed.store(true)
    }
}

// 1a. ResourcePool permanent deadlock after >maxSize create+discard cycles (Bug #1)
func testResourcePoolNoDeadlock(): Unit {
    let ds = MockDatasource()
    let pds = PooledDatasource(ds)
    pds.maxSize = 1
    pds.maxIdleSize = 1
    // Entry.creationTime adds up to +1s jitter; -2s ensures every entry expires on release -> discard()
    pds.maxLifeTime = Duration.second * (-2)
    pds.idleTimeout = Duration.second * 30
    pds.connectionTimeout = Duration.second * 2

    let worker = spawn {
        // Default initial queue capacity is 10; 12 cycles deadlocks pre-fix at #11 because
        // discard() never removes from entryQueue and createEntry() blocks holding mux.
        for (_ in 0..12) {
            let c = pds.connect()
            c.close()
        }
        true
    }

    let ok = try {
        worker.get(Duration.second * 3)
    } catch (_: TimeoutException) {
        pds.close()
        throw Exception("ResourcePool deadlocked on createEntry() after discard()")
    }
    assertTrue(ok, "worker completed")
    pds.close()
    assertEq(ds.created.load(), 12, "created 12 connections across 12 expiry cycles")
    assertEq(ds.closed.load(), 12, "closed all 12 expired connections")
    assertEq(ds.doubleClosed.load(), 0, "zero double-closed connections")
}

// 1b. ResourcePool idle trim keeps maxIdleSize instead of wiping all idle connections,
//     and does not discard checked-out connections in-flight (Bug #1)
func testResourcePoolIdleTrimAndInFlight(): Unit {
    let ds = MockDatasource()
    let pds = PooledDatasource(ds)
    pds.maxSize = 4
    pds.maxIdleSize = 2
    pds.maxLifeTime = Duration.minute * 5
    pds.idleTimeout = Duration.minute * 5

    // Acquire 4 connections concurrently, then release all 4 into idle queue
    let conns = ArrayList<Connection>()
    for (_ in 0..4) {
        conns.add(pds.connect())
    }
    for (c in conns) {
        c.close()
    }
    assertEq(ds.created.load(), 4, "created 4 connections")
    assertEq(ds.closed.load(), 0, "none closed yet")

    // Wait for the 1s initial background checkLife() tick to run
    sleep(Duration.millisecond * 1350)

    // Must trim only excess (4 -> 2), NOT wipe all 4 idle connections!
    assertEq(ds.closed.load(), 2, "background trim must close only 2 excess idle connections (not wipe all 4)")

    // Re-acquiring 2 connections must reuse the 2 surviving idle connections
    let c1 = pds.connect()
    let c2 = pds.connect()
    assertEq(ds.created.load(), 4, "reused 2 surviving idle connections without creating new ones")
    c1.close()
    c2.close()

    pds.close()
    assertEq(ds.closed.load(), 4, "close() closes the 2 remaining idle connections")
    assertEq(ds.doubleClosed.load(), 0, "zero double-closed connections")

    // In-flight checked-out connection past maxLifeTime must NOT be discarded while checked out
    let ds2 = MockDatasource()
    let pds2 = PooledDatasource(ds2)
    pds2.maxSize = 2
    pds2.maxIdleSize = 2
    pds2.maxLifeTime = Duration.second * (-2)
    pds2.idleTimeout = Duration.minute * 5
    let held = pds2.connect()
    sleep(Duration.millisecond * 1300) // background checkLife() fires at 1s
    assertEq(ds2.closed.load(), 0, "checked-out connection must not be discarded in-flight by checkMaxLifeTime")
    held.close()
    assertEq(ds2.closed.load(), 1, "expired checked-out connection closed exactly once on release")
    assertEq(ds2.doubleClosed.load(), 0, "zero double-close on expired checked-out connection")
    pds2.close()
}

// 1c. Concurrent close() vs release() never strands unclosed connections or double-closes (Wave-4 P2)
func testResourcePoolConcurrentCloseRelease(): Unit {
    for (round in 0..40) {
        let ds = MockDatasource()
        let pds = PooledDatasource(ds)
        pds.maxSize = 8
        pds.maxIdleSize = 8
        pds.maxLifeTime = Duration.minute * 5
        pds.idleTimeout = Duration.minute * 5

        let conns = ArrayList<Connection>()
        for (_ in 0..8) {
            conns.add(pds.connect())
        }
        let gate = Barrier(9)
        let jobs = ArrayList<Future<Unit>>()
        for (i in 0..8) {
            let c = conns[i]
            jobs.add(spawn {
                gate.wait()
                c.close()
            })
        }
        let closer = spawn {
            gate.wait()
            pds.close()
        }
        for (j in jobs) {
            j.get(Duration.second * 5)
        }
        closer.get(Duration.second * 5)

        assertEq(ds.created.load(), 8, "round ${round}: created 8")
        assertEq(ds.closed.load(), 8, "round ${round}: all 8 connections closed (no stranded idle entry)")
        assertEq(ds.doubleClosed.load(), 0, "round ${round}: zero double-closed connections")
    }
}

// 2. Decimal.toInt*/toUInt* scale <= -W overflow handling (Bug #2)
func expectOverflow(name: String, f: () -> Unit): Unit {
    var threw = false
    try {
        f()
    } catch (_: OverflowException) {
        threw = true
    }
    assertTrue(threw, "${name} must throw OverflowException")
}

func testDecimalScaleOverflow(): Unit {
    // Positive & negative overflow for each width
    let d8Pos = Decimal(BigInt(1), -8)
    let d8Neg = Decimal(BigInt(-1), -8)
    expectOverflow("toInt8(+1e8, Throwing)") { let _ = d8Pos.toInt8(overflowHandling: Throwing) }
    expectOverflow("toInt8(-1e8, Throwing)") { let _ = d8Neg.toInt8(overflowHandling: Throwing) }
    assertEq(d8Pos.toInt8(overflowHandling: Saturating), Int8.Max, "toInt8(+1e8, Saturating)")
    assertEq(d8Neg.toInt8(overflowHandling: Saturating), Int8.Min, "toInt8(-1e8, Saturating)")
    assertEq(d8Pos.toInt8(overflowHandling: Wrapping), 0i8, "toInt8(+1e8, Wrapping)")
    assertEq(d8Neg.toInt8(overflowHandling: Wrapping), 0i8, "toInt8(-1e8, Wrapping)")

    expectOverflow("toUInt8(+1e8, Throwing)") { let _ = d8Pos.toUInt8(overflowHandling: Throwing) }
    expectOverflow("toUInt8(-1e8, Throwing)") { let _ = d8Neg.toUInt8(overflowHandling: Throwing) }
    assertEq(d8Pos.toUInt8(overflowHandling: Saturating), UInt8.Max, "toUInt8(+1e8, Saturating)")
    assertEq(d8Neg.toUInt8(overflowHandling: Saturating), 0u8, "toUInt8(-1e8, Saturating)")
    assertEq(d8Pos.toUInt8(overflowHandling: Wrapping), 0u8, "toUInt8(+1e8, Wrapping)")

    let d16Pos = Decimal(BigInt(1), -16)
    let d16Neg = Decimal(BigInt(-1), -16)
    expectOverflow("toInt16(+1e16, Throwing)") { let _ = d16Pos.toInt16(overflowHandling: Throwing) }
    assertEq(d16Pos.toInt16(overflowHandling: Saturating), Int16.Max, "toInt16(+1e16, Saturating)")
    assertEq(d16Neg.toInt16(overflowHandling: Saturating), Int16.Min, "toInt16(-1e16, Saturating)")
    assertEq(d16Pos.toInt16(overflowHandling: Wrapping), 0i16, "toInt16(+1e16, Wrapping)")
    expectOverflow("toUInt16(+1e16, Throwing)") { let _ = d16Pos.toUInt16(overflowHandling: Throwing) }
    assertEq(d16Pos.toUInt16(overflowHandling: Saturating), UInt16.Max, "toUInt16(+1e16, Saturating)")
    assertEq(d16Neg.toUInt16(overflowHandling: Saturating), 0u16, "toUInt16(-1e16, Saturating)")

    let d32Pos = Decimal(BigInt(1), -32)
    let d32Neg = Decimal(BigInt(-1), -32)
    expectOverflow("toInt32(+1e32, Throwing)") { let _ = d32Pos.toInt32(overflowHandling: Throwing) }
    assertEq(d32Pos.toInt32(overflowHandling: Saturating), Int32.Max, "toInt32(+1e32, Saturating)")
    assertEq(d32Neg.toInt32(overflowHandling: Saturating), Int32.Min, "toInt32(-1e32, Saturating)")
    assertEq(d32Pos.toInt32(overflowHandling: Wrapping), 0i32, "toInt32(+1e32, Wrapping)")
    expectOverflow("toUInt32(+1e32, Throwing)") { let _ = d32Pos.toUInt32(overflowHandling: Throwing) }
    assertEq(d32Pos.toUInt32(overflowHandling: Saturating), UInt32.Max, "toUInt32(+1e32, Saturating)")
    assertEq(d32Neg.toUInt32(overflowHandling: Saturating), 0u32, "toUInt32(-1e32, Saturating)")

    let d64Pos = Decimal(BigInt(1), -64)
    let d64Neg = Decimal(BigInt(-1), -64)
    expectOverflow("toInt64(+1e64, Throwing)") { let _ = d64Pos.toInt64(overflowHandling: Throwing) }
    assertEq(d64Pos.toInt64(overflowHandling: Saturating), Int64.Max, "toInt64(+1e64, Saturating)")
    assertEq(d64Neg.toInt64(overflowHandling: Saturating), Int64.Min, "toInt64(-1e64, Saturating)")
    assertEq(d64Pos.toInt64(overflowHandling: Wrapping), 0i64, "toInt64(+1e64, Wrapping)")
    expectOverflow("toUInt64(+1e64, Throwing)") { let _ = d64Pos.toUInt64(overflowHandling: Throwing) }
    assertEq(d64Pos.toUInt64(overflowHandling: Saturating), UInt64.Max, "toUInt64(+1e64, Saturating)")
    assertEq(d64Neg.toUInt64(overflowHandling: Saturating), 0u64, "toUInt64(-1e64, Saturating)")

    expectOverflow("toIntNative(+1e64, Throwing)") { let _ = d64Pos.toIntNative(overflowHandling: Throwing) }
    assertEq(d64Pos.toIntNative(overflowHandling: Saturating), IntNative.Max, "toIntNative(+1e64, Saturating)")
    assertEq(d64Neg.toIntNative(overflowHandling: Saturating), IntNative.Min, "toIntNative(-1e64, Saturating)")
    assertEq(d64Pos.toIntNative(overflowHandling: Wrapping), 0, "toIntNative(+1e64, Wrapping)")
    expectOverflow("toUIntNative(+1e64, Throwing)") { let _ = d64Pos.toUIntNative(overflowHandling: Throwing) }
    assertEq(d64Pos.toUIntNative(overflowHandling: Saturating), UIntNative.Max, "toUIntNative(+1e64, Saturating)")
    assertEq(d64Neg.toUIntNative(overflowHandling: Saturating), 0, "toUIntNative(-1e64, Saturating)")

    // Zero with large negative scale and fractional-only must still return 0
    assertEq(Decimal(BigInt(0), -64).toInt64(overflowHandling: Throwing), 0, "0e64 toInt64")
    assertEq(Decimal(BigInt(5), 2).toInt8(overflowHandling: Throwing), 0i8, "0.05 toInt8")
}

// 3. Array.step(Int64.Max) overflow fix (Bug #3)
func testArrayStepOverflow(): Unit {
    let arr = [10, 20, 30]
    let stepped = arr.step(Int64.Max)
    assertEq(stepped.size, 1, "Array.step(Int64.Max).size")
    assertEq(stepped[0], 10, "Array.step(Int64.Max)[0]")
}

// 4. DateTime.format("YY") and ("yy") on negative years -2068..-1969 (Bug #4)
func testDateTimeTwoDigitNegativeYear(): Unit {
    let dtNeg2000 = DateTime.ofUTC(year: -2000, month: 6, dayOfMonth: 15)
    assertEq(dtNeg2000.format("YY"), "-2000", "-2000 YY")
    assertEq(dtNeg2000.format("yy"), "-2000", "-2000 yy")

    let dtNeg1969 = DateTime.ofUTC(year: -1969, month: 6, dayOfMonth: 15)
    assertEq(dtNeg1969.format("YY"), "-1969", "-1969 YY")
    assertEq(dtNeg1969.format("yy"), "-1969", "-1969 yy")

    let dtNeg2068 = DateTime.ofUTC(year: -2068, month: 6, dayOfMonth: 15)
    assertEq(dtNeg2068.format("YY"), "-2068", "-2068 YY")
    assertEq(dtNeg2068.format("yy"), "-2068", "-2068 yy")

    // Positive controls remain unchanged
    let dt2000 = DateTime.ofUTC(year: 2000, month: 6, dayOfMonth: 15)
    assertEq(dt2000.format("YY"), "0", "+2000 YY")
    assertEq(dt2000.format("yy"), "0", "+2000 yy")
    let dt1999 = DateTime.ofUTC(year: 1999, month: 6, dayOfMonth: 15)
    assertEq(dt1999.format("YY"), "99", "+1999 YY")
    assertEq(dt1999.format("yy"), "99", "+1999 yy")
}

// 5. Timer negative delay (Duration.Min / -10s) and Duration.Max interval (Bug #5)
func testTimerNegativeDelayAndMaxInterval(): Unit {
    // Burst with Duration.Min delay must repeat (not turn into one-shot)
    let burstCount = AtomicInt64(0)
    let tBurst = Timer.repeat(Duration.Min, Duration.millisecond * 10, { =>
        burstCount.fetchAdd(1)
    }, style: Burst)
    sleep(Duration.millisecond * 80)
    tBurst.cancel()
    assertTrue(burstCount.load() >= 3, "Timer.repeat(Duration.Min, 10ms, Burst) fired only ${burstCount.load()} times")

    // Skip with Duration.Min delay must repeat (not turn into one-shot)
    let skipCount = AtomicInt64(0)
    let tSkip = Timer.repeat(Duration.Min, Duration.millisecond * 10, { =>
        skipCount.fetchAdd(1)
    }, style: Skip)
    sleep(Duration.millisecond * 80)
    tSkip.cancel()
    assertTrue(skipCount.load() >= 3, "Timer.repeat(Duration.Min, 10ms, Skip) fired only ${skipCount.load()} times")

    // Negative delay (-10s) with Burst must NOT produce a burst of hundreds of spurious catchup ticks
    let negCount = AtomicInt64(0)
    let tNeg = Timer.repeat(Duration.second * (-10), Duration.millisecond * 20, { =>
        negCount.fetchAdd(1)
    }, style: Burst)
    sleep(Duration.millisecond * 70)
    tNeg.cancel()
    assertTrue(negCount.load() <= 10, "Timer.repeat(-10s, 20ms, Burst) fired ${negCount.load()} spurious catchup ticks")

    // Duration.Max interval with Burst / Skip / repeatDuring must not crash on next-tick computation
    let maxBurstFired = SyncCounter(1)
    let tMaxBurst = Timer.repeat(Duration.Zero, Duration.Max, { =>
        maxBurstFired.dec()
    }, style: Burst)
    maxBurstFired.waitUntilZero(timeout: Duration.second * 2)
    assertEq(maxBurstFired.count, 0, "Burst Duration.Max initial tick")
    sleep(Duration.millisecond * 20)
    tMaxBurst.cancel()

    let maxSkipFired = SyncCounter(1)
    let tMaxSkip = Timer.repeat(Duration.Zero, Duration.Max, { =>
        maxSkipFired.dec()
    }, style: Skip)
    maxSkipFired.waitUntilZero(timeout: Duration.second * 2)
    assertEq(maxSkipFired.count, 0, "Skip Duration.Max initial tick")
    sleep(Duration.millisecond * 20)
    tMaxSkip.cancel()

    let duringFired = SyncCounter(1)
    let tDuring = Timer.repeatDuring(Duration.second, Duration.Zero, Duration.Max, { =>
        duringFired.dec()
    }, style: Delay)
    duringFired.waitUntilZero(timeout: Duration.second * 2)
    assertEq(duringFired.count, 0, "repeatDuring Duration.Max initial tick")
    sleep(Duration.millisecond * 20)
    tDuring.cancel()
}

// 6. ConsoleReader.read() stale bytes past endIndex (Bug #6)
func runConsoleHelper(mode: String): Int64 {
    if (mode == "--console-env") {
        let reader = getStdIn()
        // Consume first 32-byte line starting with "é" (0xC3 0xA9) -> leaves 0xA9 at buffer[1]
        let line = reader.readln()
        if (line.isNone()) {
            println("ERR_NO_LINE")
            return 2
        }
        // Now stdin has 1 truncated byte 0xC3 followed by EOF.
        // Pre-fix reads stale buffer[1]=0xA9 and returns Some('é')!
        try {
            let r = reader.read()
            match (r) {
                case Some(ch) =>
                    println("BUG_DECODED_STALE:${UInt32(ch)}")
                    return 3
                case None =>
                    println("ERR_UNEXPECTED_NONE")
                    return 4
            }
        } catch (_: IllegalArgumentException) {
            println("OK_REJECTED_TRUNCATED")
            return 0
        }
    } else {
        let reader = Console.stdIn
        let line = reader.readln()
        if (line.isNone()) {
            println("ERR_NO_LINE")
            return 2
        }
        try {
            let r = reader.read()
            match (r) {
                case Some(ch) =>
                    println("BUG_DECODED_STALE:${UInt32(ch)}")
                    return 3
                case None =>
                    println("ERR_UNEXPECTED_NONE")
                    return 4
            }
        } catch (_: IllegalArgumentException) {
            println("OK_REJECTED_TRUNCATED")
            return 0
        }
    }
}

func testConsoleReaderStaleBytes(): Unit {
    let exePath = getCommand()
    // Build payload: 32-byte line starting with "é" (0xC3 0xA9) + 29 'a's + '\n' (total 32 bytes),
    // filling buffer[0..32) so reserve() resets startIndex=0, endIndex=0 leaving buffer[1]=0xA9,
    // followed by a single truncated 0xC3 byte and EOF!
    let payload = ArrayList<Byte>()
    payload.add(0xC3u8)
    payload.add(0xA9u8)
    for (_ in 0..29) {
        payload.add(b'a')
    }
    payload.add(b'\n')
    payload.add(0xC3u8)
    let inputBytes = payload.toArray()

    let tmpPath = "/tmp/wave3_console_reader_input_${getProcessId()}.bin"
    File.writeTo(tmpPath, inputBytes)
    try {
        for (flag in ["--console-env", "--console-legacy"]) {
            let inFile = File(tmpPath, Read)
            try {
                let (exitCode, outBytes, errBytes) = executeWithOutput(
                    exePath,
                    [flag],
                    stdIn: ProcessRedirect.FromFile(inFile),
                    stdOut: ProcessRedirect.Pipe,
                    stdErr: ProcessRedirect.Pipe
                )
                let outStr = String.fromUtf8(outBytes).trimAscii()
                let errStr = String.fromUtf8(errBytes).trimAscii()
                assertEq(exitCode, 0, "ConsoleReader ${flag} failed (out='${outStr}', err='${errStr}')")
                assertEq(outStr, "OK_REJECTED_TRUNCATED", "ConsoleReader ${flag} output")
            } finally {
                inFile.close()
            }
        }
    } finally {
        if (exists(tmpPath)) {
            remove(tmpPath)
        }
    }
}

func runCase(name: String, fn: () -> Unit): Bool {
    try {
        fn()
        println("PASS ${name}")
        true
    } catch (e: Exception) {
        println("FAIL ${name}: ${e}")
        false
    }
}

main(args: Array<String>): Int64 {
    if (!args.isEmpty() && (args[0] == "--console-env" || args[0] == "--console-legacy")) {
        return runConsoleHelper(args[0])
    }

    var failed = 0
    var ran = 0
    let cases: Array<(String, () -> Unit)> = [
        ("1a_resource_pool_no_deadlock", testResourcePoolNoDeadlock),
        ("1b_resource_pool_idle_trim_and_inflight", testResourcePoolIdleTrimAndInFlight),
        ("1c_resource_pool_concurrent_close_release", testResourcePoolConcurrentCloseRelease),
        ("2_decimal_scale_overflow", testDecimalScaleOverflow),
        ("3_array_step_overflow", testArrayStepOverflow),
        ("4_datetime_two_digit_negative_year", testDateTimeTwoDigitNegativeYear),
        ("5_timer_negative_delay_and_max_interval", testTimerNegativeDelayAndMaxInterval),
        ("6_console_reader_stale_bytes", testConsoleReaderStaleBytes)
    ]
    for ((name, fn) in cases) {
        var shouldRun = args.isEmpty()
        for (a in args) {
            if (name.startsWith(a)) {
                shouldRun = true
                break
            }
        }
        if (!shouldRun) {
            continue
        }
        ran++
        if (!runCase(name, fn)) {
            failed++
        }
    }
    println("SUMMARY: ${ran - failed}/${ran} passed, ${failed} failed")
    if (failed > 0) {
        return 1
    }
    return 0
}
