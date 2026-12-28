// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

import std.io.*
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

private func checkMutex(): Unit {
    let mutex: UniqueLock = Mutex()
    expectThrows<IllegalSynchronizationStateException>({ => mutex.unlock() }, "unlock without ownership")
    expectThrows<IllegalSynchronizationStateException>({ => mutex.condition(); () }, "condition without ownership")
    check(mutex.tryLock(), "tryLock on a free mutex")
    mutex.lock()
    check(mutex.tryLock(), "recursive tryLock")
    let condition = mutex.condition()
    let contender = spawn {
        let acquired = mutex.tryLock()
        if (acquired) {
            mutex.unlock()
        } else {
            expectThrows<IllegalSynchronizationStateException>({ => mutex.unlock() }, "unlock by another thread")
        }
        acquired
    }
    check(!contender.get(Duration.second * 3), "tryLock must fail while another thread owns the mutex")

    let notified = AtomicBool(false)
    let notifier = spawn {
        synchronized(mutex) {
            notified.store(true)
            condition.notify()
        }
    }
    check(condition.waitUntil({ => notified.load() }, timeout: Duration.second * 3), "condition notification")
    notifier.get(Duration.second * 3)
    mutex.unlock()
    mutex.unlock()
    let stillLocked = spawn {
        if (mutex.tryLock()) {
            mutex.unlock()
            return false
        }
        true
    }
    check(stillLocked.get(Duration.second * 3), "wait restored recursive lock depth")
    mutex.unlock()
    expectThrows<IllegalSynchronizationStateException>({ => condition.notifyAll() }, "notify without ownership")
    expectThrows<IllegalSynchronizationStateException>({ => mutex.unlock() }, "unlock after final release")
    check(mutex.tryLock(), "mutex is free after final release")
    mutex.unlock()
    println("PASS mutex ownership, recursion, contention and condition notification")
}

private func checkMonitors(): Unit {
    let monitor = Monitor()
    expectThrows<IllegalSynchronizationStateException>({ => monitor.notify() }, "monitor notify without ownership")
    check(monitor.tryLock(), "monitor tryLock")
    monitor.lock()
    check(!monitor.wait(timeout: Duration.millisecond), "monitor wait timeout")
    monitor.unlock()
    monitor.notifyAll()
    monitor.unlock()
    expectThrows<IllegalSynchronizationStateException>({ => monitor.unlock() }, "monitor unlock after final release")

    let multi = MultiConditionMonitor()
    multi.lock()
    let condition = multi.newCondition()
    check(!multi.wait(condition, timeout: Duration.millisecond), "multi-condition wait timeout")
    multi.notify(condition)
    multi.unlock()
    println("PASS legacy monitor and multi-condition monitor")
}

private func ascii(count: Int64): String {
    String.fromUtf8(Array<Byte>(count, repeat: 0x61))
}

private func checkStringReader(): Unit {
    let empty = StringReader(ByteBuffer())
    check(empty.readToEnd() == "" && empty.readln().isNone(), "empty input")

    let text = ascii(4095) + "😀" + ascii(4098)
    let reader = StringReader(ByteBuffer((text + "\r\nlast").toArray()))
    check(reader.readln() == Some(text), "long line with a UTF-8 sequence split at byte 4096")
    check(reader.readToEnd() == "last", "readToEnd from a partially consumed chunk")
    check(reader.readToEnd() == "", "readToEnd at EOF")
    let full = StringReader(ByteBuffer(text.toArray()))
    check(full.readToEnd() == text, "readToEnd across a split UTF-8 sequence and a short final chunk")

    let prefix = ascii(4095)
    let lines = StringReader(ByteBuffer((prefix + "\r\n\r\nlast").toArray()))
    check(lines.readln() == Some(prefix), "CRLF split across two chunks")
    check(lines.readln() == Some(""), "empty line")
    check(lines.readln() == Some("last") && lines.readln().isNone(), "unterminated final line")
    let bareCR = StringReader(ByteBuffer((prefix + "\rnext").toArray()))
    check(bareCR.readln() == Some(prefix) && bareCR.readln() == Some("next"), "bare CR at a chunk boundary")

    let invalid = StringReader(ByteBuffer([0xFFu8]))
    expectThrows<ContentFormatException>({ => invalid.readToEnd(); () }, "invalid UTF-8 in readToEnd")
    let invalidLine = StringReader(ByteBuffer([0xFFu8, 0x0Au8]))
    expectThrows<ContentFormatException>({ => invalidLine.readln(); () }, "invalid UTF-8 in readln")
    println("PASS StringReader chunking, line endings, EOF and UTF-8")
}

private func checkBufferedSeek(): Unit {
    let source = ByteBuffer("abcdef".toArray())
    let input = BufferedInputStream(source, 4)
    check(input.readByte() == Some(b'a') && source.position == 4, "read ahead three bytes")
    check(input.position == 1 && input.remainLength == 5, "logical position with unread data")
    expectThrows<IOException>({ => input.seek(Current(-2)); () }, "seek before logical start")
    check(input.position == 1 && input.readByte() == Some(b'b'), "failed seek preserves unread data")
    check(input.seek(Current(1)) == 3 && input.readByte() == Some(b'd'), "seek relative to logical cursor")
    check(input.seek(Current(-2)) == 2 && input.readByte() == Some(b'c'), "backward seek with unread data")
    check(input.read(Array<Byte>(4, repeat: 0)) == 3 && input.readByte().isNone(), "reach EOF")
    check(input.position == 6 && input.remainLength == 0, "EOF has no unread bytes")
    check(input.seek(Current(-1)) == 5 && input.readByte() == Some(b'f'), "relative seek clears EOF")
    println("PASS BufferedInputStream relative seek, failed seek and EOF")
}

private func checkByteBuffer(): Unit {
    let buffer = ByteBuffer(2)
    buffer.write([11, 22, 33])
    buffer.reserve(6)
    check(buffer.capacity >= 9, "reserve after a write")
    let output = Array<Byte>(4, repeat: 99)
    check(buffer.read(output) == 3, "short read")
    check(output[0] == 11 && output[1] == 22 && output[2] == 33 && output[3] == 99, "copied bytes")
    check(buffer.read(Array<Byte>()) == 0, "empty destination at EOF")
    buffer.seek(Begin(10))
    expectThrows<IndexOutOfBoundsException>({ => buffer.bytes(); () }, "out of bounds view")
    buffer.write([44])
    buffer.seek(Begin(9))
    check(buffer.read(output) == 2 && output[0] == 0 && output[1] == 44, "write after seeking past the end")
    expectThrows<IllegalArgumentException>({ => buffer.reserve(-1) }, "negative reserve")
    expectThrows<OverflowException>({ => buffer.reserve(Int64.Max) }, "capacity overflow")
    println("PASS ByteBuffer read, write, seek, reserve and bounds")
}

@When[local_mode_api == "on"]
private func checkLocalByteBuffer(): Unit {
    let buffer: ByteBuffer @local! = ByteBuffer(2) @local!
    let localInput: Array<Byte> @local! = Array<Byte>(2, repeat: 22) @local!
    let heapInput = Array<Byte>(1, repeat: 11)
    buffer.write(heapInput)
    buffer.write(localInput)
    buffer.reserve(6)
    let output: Array<Byte> @local! = Array<Byte>(4, repeat: 99) @local!
    check(buffer.read(output) == 3, "local short read")
    check(output[0] == 11 && output[1] == 22 && output[2] == 22 && output[3] == 99, "local copied bytes")
    buffer.seek(Begin(10))
    try {
        buffer.read(output)
        throw IllegalStateException("local read after seeking past the end")
    } catch (error: IllegalArgumentException) {
        check(error.message.contains("got '-7'"), "local copy bounds message")
    }
    buffer.write(localInput)
    buffer.seek(Begin(9))
    check(buffer.read(output) == 3 && output[0] == 0 && output[1] == 22 && output[2] == 22, "local sparse write")
    try {
        buffer.reserve(-1)
        throw IllegalStateException("local negative reserve")
    } catch (error: IllegalArgumentException) {
        check(error.message == "The additional must be greater than or equal to 0.", "local reserve message")
    }
    try {
        buffer.reserve(Int64.Max)
        throw IllegalStateException("local capacity overflow")
    } catch (_: OverflowException) {}
    buffer.write(localInput)
    let empty: Array<Byte> @local! = Array<Byte>() @local!
    try {
        buffer.read(empty)
        throw IllegalStateException("local read into an empty array")
    } catch (error: IllegalArgumentException) {
        check(error.message == "The buffer is empty.", "local empty read message")
    }
    println("PASS local ByteBuffer read, both writes, reserve and exceptions")
}

@When[local_mode_api != "on"]
private func checkLocalByteBuffer(): Unit {}

main(args: Array<String>): Int64 {
    match (args[0]) {
        case "sync" =>
            checkMutex()
            checkMonitors()
        case "reader" => checkStringReader()
        case "buffer" =>
            checkBufferedSeek()
            checkByteBuffer()
            checkLocalByteBuffer()
        case _ => return 2
    }
    return 0
}
