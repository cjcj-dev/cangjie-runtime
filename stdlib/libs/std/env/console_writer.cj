/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

/**
 * @file
 *
 * This is a class for ConsoleWriter.
 */

package std.env

import std.io.OutputStream
@When[arch != "x86_64" && arch != "aarch64" && arch != "arm"]
import std.io.IOException
import std.sync.*

@When[arch == "x86_64" || arch == "aarch64" || arch == "arm"]
foreign func CJ_CONSOLE_Write(fd: Int32, c: CPointer<UInt8>, len: Int64, newLine: Bool): Unit

@When[arch != "x86_64" && arch != "aarch64" && arch != "arm"]
foreign func CJ_CONSOLE_Write(fd: Int32, c: CPointer<UInt8>, len: Int64, newLine: Bool): Bool

foreign func CJ_CONSOLE_Flush(fd: Int32): Unit

const ENV_DIGITS100: String =
    "0001020304050607080910111213141516171819202122232425262728293031323334353637383940414243444546474849" +
    "5051525354555657585960616263646566676869707172737475767778798081828384858687888990919293949596979899"

@Frozen
@OverflowWrapping
func envCalcNumLen(num: UInt64): Int64 {
    if (num < 10_000_000_000u64) {
        if (num < 100_000u64) {
            if (num < 100u64) {
                return if (num < 10u64) { 1 } else { 2 }
            } else if (num < 10_000u64) {
                return if (num < 1_000u64) { 3 } else { 4 }
            } else {
                return 5
            }
        } else {
            if (num < 10_000_000u64) {
                return if (num < 1_000_000u64) { 6 } else { 7 }
            } else if (num < 1_000_000_000u64) {
                return if (num < 100_000_000u64) { 8 } else { 9 }
            } else {
                return 10
            }
        }
    } else {
        if (num < 1_000_000_000_000_000u64) {
            if (num < 1_000_000_000_000u64) {
                return if (num < 100_000_000_000u64) { 11 } else { 12 }
            } else if (num < 100_000_000_000_000u64) {
                return if (num < 10_000_000_000_000u64) { 13 } else { 14 }
            } else {
                return 15
            }
        } else {
            if (num < 100_000_000_000_000_000u64) {
                return if (num < 10_000_000_000_000_000u64) { 16 } else { 17 }
            } else if (num < 10_000_000_000_000_000_000u64) {
                return if (num < 1_000_000_000_000_000_000u64) { 18 } else { 19 }
            } else {
                return 20
            }
        }
    }
}

@OverflowWrapping
func envWriteStackDigits64(number: UInt64, startPos: Int64, len: Int64): VArray<UInt8, $32> {
    var buf = VArray<UInt8, $32>(repeat: 0u8)
    var next = startPos + len - 1
    var value = number
    while (value >= 100u64) {
        let q = value / 100u64
        let r = Int64((value - q * 100u64) * 2u64)
        value = q
        buf[next] = ENV_DIGITS100[r + 1]
        buf[next - 1] = ENV_DIGITS100[r]
        next -= 2
    }
    if (value < 10u64) {
        buf[next] = b'0' + UInt8(value)
    } else {
        let r = Int64(value * 2u64)
        buf[next] = ENV_DIGITS100[r + 1]
        buf[next - 1] = ENV_DIGITS100[r]
    }
    return buf
}

public class ConsoleWriter <: OutputStream {
    private let mutex: Mutex = Mutex()

    /* Write buffer size is 512 bytes */
    private let bufferSize: Int64 = 512

    /* Write buffer */
    private let buffer: Array<UInt8> = Array<UInt8>(this.bufferSize, repeat: 0)

    private let fd: Int32

    /**
     * Init the ConsoleWriteStream, initialize the buffer.
     */
    init(fd: Int32) {
        this.fd = fd
    }

    public func flush(): Unit {
        synchronized(mutex) {
            unsafe { CJ_CONSOLE_Flush(this.fd) }
        }
    }

    public func write(buffer: Array<Byte>): Unit {
        synchronized(mutex) {
            directWrite(buffer, buffer.size)
        }
    }

    public func writeln(buffer: Array<Byte>): Unit {
        synchronized(mutex) {
            directWrite(buffer, buffer.size, newline: true)
        }
    }

    public func write(v: String): Unit {
        if (v.isEmpty()) {
            return
        }
        write(unsafe { v.rawData() })
    }

    public func write<T>(v: T): Unit where T <: ToString {
        write(v.toString())
    }

    public func write(v: Bool): Unit {
        write(if (v) {
            "true"
        } else {
            "false"
        })
    }

    public func write(v: Int8): Unit {
        write(Int64(v))
    }

    public func write(v: Int16): Unit {
        write(Int64(v))
    }

    public func write(v: Int32): Unit {
        write(Int64(v))
    }

    public func write(v: Int64): Unit {
        writeInt64(v, newline: false)
    }

    public func write(v: UInt8): Unit {
        write(UInt64(v))
    }

    public func write(v: UInt16): Unit {
        write(UInt64(v))
    }

    public func write(v: UInt32): Unit {
        write(UInt64(v))
    }

    public func write(v: UInt64): Unit {
        writeUInt64(v, newline: false)
    }

    public func write(v: Float16): Unit {
        write(Float64(v))
    }

    public func write(v: Float32): Unit {
        write(Float64(v))
    }

    public func write(v: Float64): Unit {
        writeFloat64(v, newline: false)
    }

    public func write(v: Rune): Unit {
        writeRune(v, newline: false)
    }

    public func writeln(v: String): Unit {
        writeln(unsafe { v.rawData() })
    }

    public func writeln<T>(v: T): Unit where T <: ToString {
        writeln(v.toString())
    }

    public func writeln(v: Bool): Unit {
        writeln(if (v) {
            "true"
        } else {
            "false"
        })
    }

    public func writeln(v: Int8): Unit {
        writeln(Int64(v))
    }

    public func writeln(v: Int16): Unit {
        writeln(Int64(v))
    }

    public func writeln(v: Int32): Unit {
        writeln(Int64(v))
    }

    public func writeln(v: Int64): Unit {
        writeInt64(v, newline: true)
    }

    public func writeln(v: UInt8): Unit {
        writeln(UInt64(v))
    }

    public func writeln(v: UInt16): Unit {
        writeln(UInt64(v))
    }

    public func writeln(v: UInt32): Unit {
        writeln(UInt64(v))
    }

    public func writeln(v: UInt64): Unit {
        writeUInt64(v, newline: true)
    }

    public func writeln(v: Float16): Unit {
        writeln(Float64(v))
    }

    public func writeln(v: Float32): Unit {
        writeln(Float64(v))
    }

    public func writeln(v: Float64): Unit {
        writeFloat64(v, newline: true)
    }

    public func writeln(v: Rune): Unit {
        writeRune(v, newline: true)
    }

    @OverflowWrapping
    private func writeRune(v: Rune, newline!: Bool): Unit {
        var buf = VArray<UInt8, $32>(repeat: 0u8)
        let ch = UInt32(v)
        var len: Int64
        if (ch <= 0x7Fu32) {
            buf[0] = UInt8(ch)
            len = 1
        } else if (ch <= 0x7FFu32) {
            buf[0] = UInt8(((ch >> 6) & 0x1Fu32) | 0xC0u32)
            buf[1] = UInt8((ch & 0x3Fu32) | 0x80u32)
            len = 2
        } else if (ch <= 0xFFFFu32) {
            buf[0] = UInt8(((ch >> 12) & 0x0Fu32) | 0xE0u32)
            buf[1] = UInt8(((ch >> 6) & 0x3Fu32) | 0x80u32)
            buf[2] = UInt8((ch & 0x3Fu32) | 0x80u32)
            len = 3
        } else {
            buf[0] = UInt8(((ch >> 18) & 0x07u32) | 0xF0u32)
            buf[1] = UInt8(((ch >> 12) & 0x3Fu32) | 0x80u32)
            buf[2] = UInt8(((ch >> 6) & 0x3Fu32) | 0x80u32)
            buf[3] = UInt8((ch & 0x3Fu32) | 0x80u32)
            len = 4
        }
        if (newline) {
            buf[len] = b'\n'
            len += 1
        }
        synchronized(mutex) {
            writeStack32(buf, len)
        }
    }

    @OverflowWrapping
    private func writeInt64(v: Int64, newline!: Bool = false): Unit {
        let neg = v < 0
        let mag: UInt64 = if (neg) { 0u64 - UInt64(v) } else { UInt64(v) }
        let digitsLen = envCalcNumLen(mag)
        let signOff = if (neg) { 1 } else { 0 }
        var buf = envWriteStackDigits64(mag, signOff, digitsLen)
        if (neg) {
            buf[0] = b'-'
        }
        var len = signOff + digitsLen
        if (newline) {
            buf[len] = b'\n'
            len += 1
        }
        synchronized(mutex) {
            writeStack32(buf, len)
        }
    }

    @OverflowWrapping
    private func writeUInt64(v: UInt64, newline!: Bool = false): Unit {
        let digitsLen = envCalcNumLen(v)
        var buf = envWriteStackDigits64(v, 0, digitsLen)
        var len = digitsLen
        if (newline) {
            buf[len] = b'\n'
            len += 1
        }
        synchronized(mutex) {
            writeStack32(buf, len)
        }
    }

    private func writeFloat64(v: Float64, newline!: Bool = false): Unit {
        let s = v.toString()
        if (newline) {
            writeln(s)
        } else {
            write(s)
        }
    }

    @When[arch == "x86_64" || arch == "aarch64" || arch == "arm"]
    private func writeStack32(buf: VArray<UInt8, $32>, cnt: Int64): Unit {
        var localBuf = buf
        unsafe {
            CJ_CONSOLE_Write(this.fd, inout localBuf, cnt, false)
        }
    }

    @When[arch != "x86_64" && arch != "aarch64" && arch != "arm"]
    private func writeStack32(buf: VArray<UInt8, $32>, cnt: Int64): Unit {
        var localBuf = buf
        let success = unsafe {
            CJ_CONSOLE_Write(this.fd, inout localBuf, cnt, false)
        }
        if (!success) {
            throw IOException("Failed to write to the console.")
        }
    }

    /**
     * Write buffer data into stdOut.
     *
     * @param arr write Array.
     * @param off The write data is placed into b from the index.
     * @param cnt write cnt bytes.
     *
     * @return Int64
     *
     * @since 0.24.1
     */
    @When[arch == "x86_64" || arch == "aarch64" || arch == "arm"]
    private func directWrite(arr: Array<UInt8>, cnt: Int64, newline!: Bool = false): Int64 {
        unsafe {
            var pos: Int64 = 0
            var ptr = acquireArrayRawData(arr)

            while (cnt - pos >= Int64(Int32.Max)) {
                CJ_CONSOLE_Write(this.fd, ptr.pointer + pos, Int64(Int32.Max), false)
                pos += Int64(Int32.Max)
            }

            CJ_CONSOLE_Write(this.fd, ptr.pointer + pos, cnt - pos, newline)
            releaseArrayRawData(ptr)
        }
        return cnt
    }

    @When[arch != "x86_64" && arch != "aarch64" && arch != "arm"]
    private func directWrite(arr: Array<UInt8>, cnt: Int64, newline!: Bool = false): Int64 {
        let success = unsafe {
            let ptr = acquireArrayRawData(arr)
            try {
                CJ_CONSOLE_Write(this.fd, ptr.pointer, cnt, newline)
            } finally {
                releaseArrayRawData(ptr)
            }
        }
        if (!success) {
            throw IOException("Failed to write to the console.")
        }
        return cnt
    }
}
