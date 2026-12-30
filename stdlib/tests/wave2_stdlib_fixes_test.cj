/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

package wave2stdlibtest

import std.collection.*
import std.env.*
import std.io.*
import std.net.*
import std.process.*
import std.reflect.*
import std.sync.*
import std.time.*

foreign func CJ_OS_GetProcessAliveStatus(pid: Int32, lastTime: Int64): Int8

@Annotation
public class Wave2Tag {
    public const init() {}
}

public interface Wave2Iface {
    func ifaceOp(): Int64
}

sealed interface Wave2SealedIface {}

sealed abstract class Wave2SealedBase {
    public init() {}
}

@Wave2Tag
public class Wave2Derived <: Wave2SealedBase & Wave2Iface & Wave2SealedIface {
    public var instVar: Int64 = 10
    public static var staticVar: Int64 = 20

    public init() {
        super()
    }

    public init(v: Int64) {
        super()
        instVar = v
    }

    public func ifaceOp(): Int64 {
        instVar
    }

    public static func staticAdd(a: Int64, b: Int64): Int64 {
        a + b
    }

    public mut prop instProp: Int64 {
        get() { instVar }
        set(v) { instVar = v }
    }

    public static mut prop staticProp: Int64 {
        get() { staticVar }
        set(v) { staticVar = v }
    }
}

public struct Wave2Struct {
    public var x: Int64
    public static var s: Int64 = 7
    public init(x: Int64) {
        this.x = x
    }
}

public enum Wave2Enum {
    | Empty
    | Pair(Int64, String)
}

public var wave2GlobalVar: Int64 = 99
public func wave2GlobalFn(a: Int64, b: String): String {
    "${a}:${b}"
}

class StaleSizeCollection<T> <: Collection<T> {
    private let reportedSize: Int64
    private let items: Array<T>

    init(reportedSize: Int64, items: Array<T>) {
        this.reportedSize = reportedSize
        this.items = items
    }

    public prop size: Int64 {
        get() { reportedSize }
    }

    public func isEmpty(): Bool {
        items.isEmpty()
    }

    public func iterator(): Iterator<T> {
        items.iterator()
    }

    public override func toArray(): Array<T> {
        items
    }
}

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

// 1. TimerScheduler early-wakeup stress (Bug #1)
func testTimerEarlyWakeup(): Unit {
    let longTimers = ArrayList<Timer>()
    try {
        // Create 64 long timers (1 per scheduler shard) interleaved with short timers
        // across multiple rounds to exercise the consume() -> schedule() -> wait() window.
        for (round in 0..4) {
            let shortCount = 64
            let fired = AtomicInt64(0)
            let done = SyncCounter(shortCount)
            for (_ in 0..shortCount) {
                longTimers.add(Timer.once(Duration.hour) {})
                let _ = Timer.once(Duration.millisecond * 5) {
                    fired.fetchAdd(1)
                    done.dec()
                }
            }
            done.waitUntilZero(timeout: Duration.second * 3)
            assertEq(fired.load(), shortCount, "round ${round}: short timer missed wakeup (fired=${fired.load()}/${shortCount})")
        }
    } finally {
        for (t in longTimers) {
            t.cancel()
        }
    }
}

// 2. Timer zero-delay cancel, negative-delay cancel, Duration.Max reload (Bug #2)
func testTimerZeroDelayCancel(): Unit {
    let count = AtomicInt64(0)
    let started = SyncCounter(1)
    let firstFired = AtomicBool(false)
    let t = Timer.after(Duration.Zero) {
        count.fetchAdd(1)
        if (firstFired.compareAndSwap(false, true)) {
            started.dec()
        }
        sleep(Duration.millisecond)
        return Some(Duration.Zero)
    }
    started.waitUntilZero(timeout: Duration.second * 2)
    assertTrue(firstFired.load(), "zero-delay timer never started")
    sleep(Duration.millisecond * 10)
    t.cancel()
    sleep(Duration.millisecond * 30)
    let c1 = count.load()
    sleep(Duration.millisecond * 80)
    let c2 = count.load()
    assertEq(c2, c1, "zero-delay timer kept firing after cancel() (c1=${c1}, c2=${c2})")

    // Also test reload(Duration.Max) does not crash with ArithmeticException
    let maxStarted = SyncCounter(1)
    let tMax = Timer.after(Duration.Zero) {
        maxStarted.dec()
        return Some(Duration.Max)
    }
    maxStarted.waitUntilZero(timeout: Duration.second * 2)
    assertEq(maxStarted.count, 0, "Duration.Max reload timer never started")
    sleep(Duration.millisecond * 20)
    tMax.cancel()
}

// 3. StringReader.position mid-buffer, seek, and EOF (Bug #3)
func testStringReaderPosition(): Unit {
    let data = "hello world\nsecond line"
    let bb = ByteBuffer()
    bb.write(data.toArray())
    let sr = StringReader(bb)

    assertEq(sr.position, 0, "initial StringReader.position")
    let r0 = sr.read()
    assertEq(r0, Some(r'h'), "first rune")
    assertEq(sr.position, 1, "position after 1 rune")

    // Read 5 more runes: "ello "
    for (expected in [r'e', r'l', r'l', r'o', r' ']) {
        assertEq(sr.read(), Some(expected), "sequential rune")
    }
    assertEq(sr.position, 6, "position after 6 bytes")
    // Calling position must not rewind or corrupt subsequent reads
    assertEq(sr.position, 6, "repeated position read")
    assertEq(sr.read(), Some(r'w'), "rune after position read")
    assertEq(sr.position, 7, "position after reading 'w'")

    let restOfLine = sr.readln()
    assertEq(restOfLine, Some("orld"), "readln after mid-line read")
    assertEq(sr.position, 12, "position after readln")

    let tail = sr.readToEnd()
    assertEq(tail, "second line", "readToEnd tail")
    assertEq(sr.position, data.size, "position after readToEnd")
    assertEq(sr.read(), None, "read at EOF")
    assertEq(sr.position, data.size, "position after EOF read (availLen == -1)")
    assertEq(sr.position, data.size, "position stays at EOF on repeated query")

    assertEq(sr.seek(Begin(6)), 6, "seek(Begin(6))")
    assertEq(sr.position, 6, "position after seek")
    assertEq(sr.read(), Some(r'w'), "read after seek")
    assertEq(sr.position, 7, "position after seek + read")
}

// 4. ByteBuffer seek past EOF: read, readByte, bytes (Bug #4)
func testByteBufferSeekPastEof(): Unit {
    let bb = ByteBuffer()
    bb.write("abc".toArray())
    let pos = bb.seek(Begin(10))
    assertEq(pos, 10, "seek past EOF returns 10")

    let buf = Array<Byte>(4, repeat: 0)
    let n = bb.read(buf)
    assertEq(n, 0, "ByteBuffer.read after seek past EOF")

    let b = bb.readByte()
    assertEq(b, None, "ByteBuffer.readByte after seek past EOF")

    let slice = bb.bytes()
    assertEq(slice.size, 0, "ByteBuffer.bytes after seek past EOF")

    // Writing after seek past EOF must still work
    bb.write("xy".toArray())
    assertEq(bb.seek(Begin(10)), 10, "seek back to 10")
    let out = Array<Byte>(4, repeat: 0)
    let readN = bb.read(out)
    assertEq(readN, 2, "read written bytes after seek past EOF")
    assertEq(out[0], b'x', "first written byte")
    assertEq(out[1], b'y', "second written byte")
}

// 5. CJ_OS_GetProcessAliveStatus for non-existent PID with lastTime == 0 (Bug #5)
func testProcessAliveStatusZeroTime(): Unit {
    let _ = ProcessRedirect.Inherit
    let nonexistentPid: Int32 = 2147483647i32
    let status = unsafe { CJ_OS_GetProcessAliveStatus(nonexistentPid, 0) }
    // PROCESS_STATUS_ALIVE = 0, PROCESS_STATUS_NOT_EXIST = -1, PROCESS_STATUS_PID_REUSED = -2
    assertEq(status, -1i8, "non-existent PID with lastTime=0 must be PROCESS_STATUS_NOT_EXIST (-1)")

    let selfPid = Int32(getProcessId())
    let selfStatus = unsafe { CJ_OS_GetProcessAliveStatus(selfPid, 0) }
    assertEq(selfStatus, 0i8, "current PID with lastTime=0 must be PROCESS_STATUS_ALIVE (0)")
}

// 7. std.reflect multi-thread concurrent reflection stress (Bug #7)
func testReflectConcurrentStress(): Unit {
    let threads = 32
    let gate = Barrier(threads)
    let jobs = Array<Future<Unit>>(threads) { _ =>
        spawn {
            gate.wait()
            for (_ in 0..200) {
                let cls = ClassTypeInfo.of<Wave2Derived>()
                assertEq(cls.staticFunctions.size, 1, "staticFunctions.size")
                assertEq(cls.staticProperties.size, 1, "staticProperties.size")
                assertEq(cls.staticVariables.size, 1, "staticVariables.size")
                assertTrue(cls.superClass.isSome(), "superClass.isSome")
                assertTrue(cls.superInterfaces.size >= 2, "superInterfaces.size")
                assertTrue(cls.modifiers.size >= 0, "modifiers")
                assertEq(cls.constructors.size, 2, "constructors.size")

                let sf = cls.getStaticFunction("staticAdd", [TypeInfo.of<Int64>(), TypeInfo.of<Int64>()])
                assertEq(sf.returnType, TypeInfo.of<Int64>(), "sf.returnType")
                assertEq(sf.parameters.size, 2, "sf.parameters.size")
                assertEq(sf.parameters[0].index, 0, "param0.index")
                assertEq(sf.parameters[1].index, 1, "param1.index")
                assertEq(sf.parameters[0].typeInfo, TypeInfo.of<Int64>(), "param0.typeInfo")
                assertTrue(sf.annotations.size == 0, "sf.annotations")
                assertTrue(sf.modifiers.size >= 1, "sf.modifiers")

                let sp = cls.getStaticProperty("staticProp")
                assertEq(sp.typeInfo, TypeInfo.of<Int64>(), "sp.typeInfo")
                assertTrue(sp.isMutable(), "sp.isMutable")
                assertTrue(sp.modifiers.size >= 1, "sp.modifiers")
                assertTrue(sp.annotations.size == 0, "sp.annotations")

                let ip = cls.getInstanceProperty("instProp")
                assertEq(ip.typeInfo, TypeInfo.of<Int64>(), "ip.typeInfo")
                assertTrue(ip.modifiers.size >= 1, "ip.modifiers")
                assertTrue(ip.annotations.size == 0, "ip.annotations")

                let sv = cls.getStaticVariable("staticVar")
                assertEq(sv.name, "staticVar", "sv.name")
                assertEq(sv.typeInfo, TypeInfo.of<Int64>(), "sv.typeInfo")
                assertTrue(sv.isMutable(), "sv.isMutable")
                assertTrue(sv.modifiers.size >= 0, "sv.modifiers")
                assertTrue(sv.annotations.size == 0, "sv.annotations")

                let iv = cls.getInstanceVariable("instVar")
                assertEq(iv.typeInfo, TypeInfo.of<Int64>(), "iv.typeInfo")
                assertTrue(iv.isMutable(), "iv.isMutable")
                assertTrue(iv.modifiers.size >= 0, "iv.modifiers")
                assertTrue(iv.annotations.size == 0, "iv.annotations")

                let st = StructTypeInfo.of<Wave2Struct>()
                assertEq(st.staticVariables.size, 1, "struct staticVariables.size")

                let sealedCls = ClassTypeInfo.of<Wave2SealedBase>()
                assertTrue(sealedCls.sealedSubclasses.size >= 1, "sealedSubclasses")

                let sealedIf = InterfaceTypeInfo.of<Wave2SealedIface>()
                assertTrue(sealedIf.sealedSubtypes.size >= 1, "sealedSubtypes")

                let en = EnumTypeInfo.of<Wave2Enum>()
                assertEq(en.constructors.size, 2, "enum constructors")
                for (ctor in en.constructors) {
                    assertTrue(ctor.name == "Empty" || ctor.name == "Pair", "enum ctor name")
                }

                let fti = FunctionTypeInfo.of<(Int64, String) -> Bool>()
                assertEq(fti.parameters.size, 2, "fn type params")
                assertEq(fti.returnType, TypeInfo.of<Bool>(), "fn type return")

                let pkg = PackageInfo.get("wave2stdlibtest")
                assertEq(pkg.name, "wave2stdlibtest", "pkg.name")
                assertEq(pkg.qualifiedName, "wave2stdlibtest", "pkg.qualifiedName")
                assertTrue(pkg.typeInfos.size > 0, "pkg.typeInfos")
                assertTrue(pkg.variables.size >= 1, "pkg.variables")
                assertTrue(pkg.functions.size >= 1, "pkg.functions")
                let gv = pkg.getVariable("wave2GlobalVar")
                assertEq(gv.name, "wave2GlobalVar", "gv.name")
                assertEq(gv.typeInfo, TypeInfo.of<Int64>(), "gv.typeInfo")
                assertTrue(gv.isMutable(), "gv.isMutable")
                let gf = pkg.getFunction("wave2GlobalFn", [TypeInfo.of<Int64>(), TypeInfo.of<String>()])
                assertEq(gf.returnType, TypeInfo.of<String>(), "gf.returnType")
                assertEq(gf.parameters.size, 2, "gf.parameters.size")
            }
        }
    }
    for (j in jobs) {
        j.get(Duration.second * 60)
    }
}

// 8. Future.get(Duration.Max) (Bug #8)
func testFutureGetDurationMax(): Unit {
    let f = spawn {
        sleep(Duration.millisecond * 30)
        42
    }
    let v = f.get(Duration.Max)
    assertEq(v, 42, "Future.get(Duration.Max)")

    let f2 = spawn {
        sleep(Duration.millisecond * 10)
        99
    }
    let bigTimeout = Duration.nanosecond * Int64.Max + Duration.second
    assertEq(f2.get(bigTimeout), 99, "Future.get(> Int64.Max ns)")
}

// 9. RawSocket readTimeout/writeTimeout with Duration.Max (Bug #9)
func testRawSocketDurationMax(): Unit {
    let sock = RawSocket(SocketDomain.IPV4, SocketType.DATAGRAM, ProtocolType.UDP)
    try {
        sock.readTimeout = Duration.Max
        sock.writeTimeout = Duration.Max
        assertTrue(sock.readTimeout.isSome(), "readTimeout should be Some")
        assertTrue(sock.writeTimeout.isSome(), "writeTimeout should be Some")

        // Bind to 127.0.0.1:0 (sockaddr_in: AF_INET=2, port=0, 127.0.0.1)
        let addrBytes = Array<Byte>(16, repeat: 0)
        addrBytes[0] = 2u8 // AF_INET (little-endian uint16)
        addrBytes[1] = 0u8
        addrBytes[4] = 127u8
        addrBytes[5] = 0u8
        addrBytes[6] = 0u8
        addrBytes[7] = 1u8
        sock.bind(RawAddress(addrBytes))
        let bound = sock.localAddress
        let payload = "ping".toArray()
        sock.sendTo(bound, payload, 0)
        let recvBuf = Array<Byte>(16, repeat: 0)
        let (_, n) = sock.receiveFrom(recvBuf, 0)
        assertEq(n, 4, "RawSocket receiveFrom with Duration.Max timeout")
    } finally {
        sock.close()
    }
}

// 10. DateTime(0, 1, 1).format("YYYY") == "-0001" (Bug #10)
func testDateTimeISOYear0000(): Unit {
    let dt1 = DateTime.ofUTC(year: 0, month: 1, dayOfMonth: 1)
    assertEq(dt1.format("YYYY"), "-0001", "0000-01-01 YYYY")

    let dt2 = DateTime.ofUTC(year: 0, month: 1, dayOfMonth: 2)
    assertEq(dt2.format("YYYY"), "-0001", "0000-01-02 YYYY")

    let dt3 = DateTime.ofUTC(year: 0, month: 1, dayOfMonth: 3)
    assertEq(dt3.format("YYYY"), "0000", "0000-01-03 YYYY")

    let dtNeg = DateTime.ofUTC(year: -1, month: 12, dayOfMonth: 31)
    assertEq(dtNeg.format("YYYY"), "-0001", "-0001-12-31 YYYY")
}

// 11. ArrayList.step(Int64.Max) and ArrayList.add(all:) stale size (Bug #11)
func testArrayListStepAndAddAll(): Unit {
    let list = ArrayList<Int64>([1, 2, 3])
    let stepped = list.step(Int64.Max)
    assertEq(stepped.size, 1, "ArrayList.step(Int64.Max).size")
    assertEq(stepped[0], 1, "ArrayList.step(Int64.Max)[0]")

    // Stale size larger than actual toArray()
    let list1 = ArrayList<Int64>([10])
    let shrinkCol = StaleSizeCollection<Int64>(10, [20, 30])
    list1.add(all: shrinkCol)
    assertEq(list1.size, 3, "add(all:) with shrinking collection size")
    assertEq(list1[1], 20, "add(all:) shrink elem 1")
    assertEq(list1[2], 30, "add(all:) shrink elem 2")

    // Stale size smaller than actual toArray()
    let list2 = ArrayList<Int64>([10])
    let growCol = StaleSizeCollection<Int64>(1, [20, 30, 40])
    list2.add(all: growCol)
    assertEq(list2.size, 4, "add(all:) with growing collection size")
    assertEq(list2[3], 40, "add(all:) grow elem 3")
}

// 12. LinkedList.forward(otherNode) / backward(otherNode) (Bug #12)
func testLinkedListForeignNode(): Unit {
    let a = LinkedList<Int64>([1, 2])
    let b = LinkedList<Int64>([10, 20, 30])

    var forwardThrew = false
    try {
        let _ = a.forward(b.firstNode.getOrThrow())
    } catch (_: IllegalArgumentException) {
        forwardThrew = true
    }
    assertTrue(forwardThrew, "LinkedList.forward(otherNode) must throw IllegalArgumentException")

    var backwardThrew = false
    try {
        let _ = a.backward(b.lastNode.getOrThrow())
    } catch (_: IllegalArgumentException) {
        backwardThrew = true
    }
    assertTrue(backwardThrew, "LinkedList.backward(otherNode) must throw IllegalArgumentException")

    // Removed node still throws IllegalStateException
    let removed = b.firstNode.getOrThrow()
    b.remove(removed)
    var removedThrew = false
    try {
        let _ = b.forward(removed)
    } catch (_: IllegalStateException) {
        removedThrew = true
    }
    assertTrue(removedThrew, "LinkedList.forward(removedNode) must throw IllegalStateException")

    // Valid node still works
    let it = a.forward(a.firstNode.getOrThrow())
    assertEq(it.next(), Some(1), "valid forward elem 0")
    assertEq(it.next(), Some(2), "valid forward elem 1")
    assertEq(it.next(), None, "valid forward end")
}

// 13. Array.slice(1, Int64.Max) throws IndexOutOfBoundsException, not OverflowException (Bug #13)
func testArraySliceOverflow(): Unit {
    let arr = [1, 2, 3]
    var threwIOOB = false
    try {
        let _ = arr.slice(1, Int64.Max)
    } catch (_: IndexOutOfBoundsException) {
        threwIOOB = true
    } catch (e: Exception) {
        throw Exception("Expected IndexOutOfBoundsException, got ${e}")
    }
    assertTrue(threwIOOB, "Array.slice(1, Int64.Max) must throw IndexOutOfBoundsException")

    var threwIOOB2 = false
    try {
        let _ = arr.slice(Int64.Max, 1)
    } catch (_: IndexOutOfBoundsException) {
        threwIOOB2 = true
    } catch (e: Exception) {
        throw Exception("Expected IndexOutOfBoundsException, got ${e}")
    }
    assertTrue(threwIOOB2, "Array.slice(Int64.Max, 1) must throw IndexOutOfBoundsException")
}

// 14. ReadWriteLockCondition.wait() while holding read lock fails BEFORE releasing write lock (Bug #14)
func testRwLockConditionWaitWithReadLock(): Unit {
    let rw = ReadWriteLock()
    rw.writeLock.lock()
    rw.readLock.lock()
    let cond = rw.writeLock.condition()

    let start = MonoTime.now()
    var threw = false
    try {
        let _ = cond.wait(timeout: Duration.millisecond * 200)
    } catch (_: IllegalSynchronizationStateException) {
        threw = true
    }
    let elapsed = MonoTime.now() - start
    assertTrue(threw, "cond.wait() while holding read lock must throw IllegalSynchronizationStateException")
    assertTrue(elapsed < Duration.millisecond * 100, "cond.wait() slept ${elapsed} instead of failing immediately")

    // Write lock must STILL be held by current thread!
    rw.readLock.unlock()
    rw.writeLock.unlock()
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
    var failed = 0
    var ran = 0
    let cases: Array<(String, () -> Unit)> = [
        ("1_timer_early_wakeup", testTimerEarlyWakeup),
        ("2_timer_zero_delay_cancel", testTimerZeroDelayCancel),
        ("3_string_reader_position", testStringReaderPosition),
        ("4_byte_buffer_seek_past_eof", testByteBufferSeekPastEof),
        ("5_process_alive_status_zero_time", testProcessAliveStatusZeroTime),
        ("7_reflect_concurrent_stress", testReflectConcurrentStress),
        ("8_future_get_duration_max", testFutureGetDurationMax),
        ("9_raw_socket_duration_max", testRawSocketDurationMax),
        ("10_datetime_iso_year_0000", testDateTimeISOYear0000),
        ("11_array_list_step_and_add_all", testArrayListStepAndAddAll),
        ("12_linked_list_foreign_node", testLinkedListForeignNode),
        ("13_array_slice_overflow", testArraySliceOverflow),
        ("14_rwlock_cond_wait_with_read_lock", testRwLockConditionWaitWithReadLock)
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
