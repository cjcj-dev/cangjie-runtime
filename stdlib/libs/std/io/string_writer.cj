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
 * This is a library for StringWriter.
 */

package std.io

const IO_DIGITS100: String =
    "0001020304050607080910111213141516171819202122232425262728293031323334353637383940414243444546474849" +
    "5051525354555657585960616263646566676869707172737475767778798081828384858687888990919293949596979899"

@Frozen
@OverflowWrapping
func ioCalcNumLen(num: UInt64): Int64 {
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
func ioWriteDigits64ToArray(number: UInt64, startPos: Int64, len: Int64, dst: Array<Byte>): Unit {
    var next = startPos + len - 1
    var value = number
    while (value >= 100u64) {
        let q = value / 100u64
        let r = Int64((value - q * 100u64) * 2u64)
        value = q
        dst[next] = IO_DIGITS100[r + 1]
        dst[next - 1] = IO_DIGITS100[r]
        next -= 2
    }
    if (value < 10u64) {
        dst[next] = b'0' + UInt8(value)
    } else {
        let r = Int64(value * 2u64)
        dst[next] = IO_DIGITS100[r + 1]
        dst[next - 1] = IO_DIGITS100[r]
    }
}

@OverflowWrapping
func ioWriteDigits64ToStack(number: UInt64, startPos: Int64, len: Int64): VArray<Byte, $32> {
    var buf = VArray<Byte, $32>(repeat: 0u8)
    var next = startPos + len - 1
    var value = number
    while (value >= 100u64) {
        let q = value / 100u64
        let r = Int64((value - q * 100u64) * 2u64)
        value = q
        buf[next] = IO_DIGITS100[r + 1]
        buf[next - 1] = IO_DIGITS100[r]
        next -= 2
    }
    if (value < 10u64) {
        buf[next] = b'0' + UInt8(value)
    } else {
        let r = Int64(value * 2u64)
        buf[next] = IO_DIGITS100[r + 1]
        buf[next - 1] = IO_DIGITS100[r]
    }
    return buf
}

/**
 * This class provides the ability to convert some types to strings with specified string encoding format
 *  and endian configuration and write them to the output stream.
 */
public class StringWriter<T> where T <: OutputStream {
    var outputBOS: BufferedOutputStream<T>

    /**
     * @throws IllegalArgumentException if encoding is UTF16 or UTF32
     */
    public init(output: T) {
        outputBOS = BufferedOutputStream(output)
    }

    public func flush(): Unit {
        this.outputBOS.flush()
    }

    @Frozen
    public func write(v: String): Unit {
        if (outputBOS.isOutputClosed()) {
            throw IOException("Cannot write to a closed StringWriter.")
        }
        if (v.isEmpty()) {
            return
        }
        this.outputBOS.write(unsafe { v.rawData() })
    }

    public func write<T>(v: T): Unit where T <: ToString {
        write(v.toString())
    }

    public func write(v: Bool): Unit {
        this.outputBOS.write(unsafe { (if (v) { "true" } else { "false" }).rawData() })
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

    @OverflowWrapping
    public func write(v: Int64): Unit {
        let neg = v < 0
        let mag: UInt64 = if (neg) { 0u64 - UInt64(v) } else { UInt64(v) }
        let digitsLen = ioCalcNumLen(mag)
        let signOff = if (neg) { 1 } else { 0 }
        let totalLen = signOff + digitsLen
        ensureEnoughOutBuf(totalLen)
        if (totalLen <= outputBOS.outBuf.size - outputBOS.curPos) {
            let pos = outputBOS.curPos
            if (neg) {
                outputBOS.outBuf[pos] = b'-'
            }
            ioWriteDigits64ToArray(mag, pos + signOff, digitsLen, outputBOS.outBuf)
            outputBOS.curPos = pos + totalLen
        } else {
            var buf = ioWriteDigits64ToStack(mag, signOff, digitsLen)
            if (neg) {
                buf[0] = b'-'
            }
            for (i in 0..totalLen) {
                outputBOS.writeByte(buf[i])
            }
        }
    }

    private func ensureEnoughOutBuf(dataSize: Int64): Unit {
        if (outputBOS.isOutputClosed()) {
            throw IOException("Cannot write to a closed StringWriter.")
        }
        if (dataSize > (outputBOS.outBuf.size - outputBOS.curPos)) {
            outputBOS.flushOutBuf()
        }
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

    @OverflowWrapping
    public func write(v: UInt64): Unit {
        let digitsLen = ioCalcNumLen(v)
        ensureEnoughOutBuf(digitsLen)
        if (digitsLen <= outputBOS.outBuf.size - outputBOS.curPos) {
            let pos = outputBOS.curPos
            ioWriteDigits64ToArray(v, pos, digitsLen, outputBOS.outBuf)
            outputBOS.curPos = pos + digitsLen
        } else {
            let buf = ioWriteDigits64ToStack(v, 0, digitsLen)
            for (i in 0..digitsLen) {
                outputBOS.writeByte(buf[i])
            }
        }
    }

    public func write(v: Float16): Unit {
        write(Float64(v))
    }

    public func write(v: Float32): Unit {
        write(Float64(v))
    }

    @OverflowWrapping
    private func writeFixed6Parts(sign: Bool, intPart: UInt64, fracPart: UInt32, intLen: Int64): Unit {
        let signOff = if (sign) { 1 } else { 0 }
        let totalLen = signOff + intLen + 7
        ensureEnoughOutBuf(totalLen)
        if (totalLen <= outputBOS.outBuf.size - outputBOS.curPos) {
            let out = outputBOS.outBuf
            let pos = outputBOS.curPos
            if (sign) {
                out[pos] = b'-'
            }
            ioWriteDigits64ToArray(intPart, pos + signOff, intLen, out)
            let dotPos = pos + signOff + intLen
            out[dotPos] = b'.'
            if (fracPart == 0u32) {
                out[dotPos + 1] = b'0'
                out[dotPos + 2] = b'0'
                out[dotPos + 3] = b'0'
                out[dotPos + 4] = b'0'
                out[dotPos + 5] = b'0'
                out[dotPos + 6] = b'0'
            } else {
                let hi2 = fracPart / 10000u32
                let rem4 = fracPart - hi2 * 10000u32
                let mid2 = rem4 / 100u32
                let lo2 = rem4 - mid2 * 100u32
                let r0 = Int64(hi2 * 2u32)
                let r1 = Int64(mid2 * 2u32)
                let r2 = Int64(lo2 * 2u32)
                out[dotPos + 1] = IO_DIGITS100[r0]
                out[dotPos + 2] = IO_DIGITS100[r0 + 1]
                out[dotPos + 3] = IO_DIGITS100[r1]
                out[dotPos + 4] = IO_DIGITS100[r1 + 1]
                out[dotPos + 5] = IO_DIGITS100[r2]
                out[dotPos + 6] = IO_DIGITS100[r2 + 1]
            }
            outputBOS.curPos = pos + totalLen
        } else {
            var buf = ioWriteDigits64ToStack(intPart, signOff, intLen)
            if (sign) {
                buf[0] = b'-'
            }
            let dotPos = signOff + intLen
            buf[dotPos] = b'.'
            let hi2 = fracPart / 10000u32
            let rem4 = fracPart - hi2 * 10000u32
            let mid2 = rem4 / 100u32
            let lo2 = rem4 - mid2 * 100u32
            let r0 = Int64(hi2 * 2u32)
            let r1 = Int64(mid2 * 2u32)
            let r2 = Int64(lo2 * 2u32)
            buf[dotPos + 1] = IO_DIGITS100[r0]
            buf[dotPos + 2] = IO_DIGITS100[r0 + 1]
            buf[dotPos + 3] = IO_DIGITS100[r1]
            buf[dotPos + 4] = IO_DIGITS100[r1 + 1]
            buf[dotPos + 5] = IO_DIGITS100[r2]
            buf[dotPos + 6] = IO_DIGITS100[r2 + 1]
            for (i in 0..totalLen) {
                outputBOS.writeByte(buf[i])
            }
        }
    }

    @OverflowWrapping
    public func write(v: Float64): Unit {
        let bits = v.toBits()
        let sign = (bits >> 63) != 0u64
        let exp = Int64((bits >> 52) & 0x7FFu64)
        if (exp >= 1006 && exp <= 1066) {
            let m = (bits & 0x000F_FFFF_FFFF_FFFFu64) | 0x0010_0000_0000_0000u64
            let mLo = m & 0xFFFF_FFFFu64
            let mHi = m >> 32
            let tLo = mLo * 15625u64
            let tHi = mHi * 15625u64 + (tLo >> 32)
            let pLo = (tHi << 32) | (tLo & 0xFFFF_FFFFu64)
            let pHi = tHi >> 32
            let rshift = 1069 - exp
            var q = (pHi << (64 - rshift)) | (pLo >> rshift)
            let half = 1u64 << (rshift - 1)
            let rem = pLo & ((1u64 << rshift) - 1u64)
            if (rem > half || (rem == half && (q & 1u64) != 0u64)) {
                q += 1u64
            }
            let intPart = q / 1_000_000u64
            let fracPart = UInt32(q - intPart * 1_000_000u64)
            let intLen = if (intPart < 10u64) { 1 } else { ioCalcNumLen(intPart) }
            writeFixed6Parts(sign, intPart, fracPart, intLen)
            return
        }
        if (exp < 1002) {
            write(if (sign) { "-0.000000" } else { "0.000000" })
            return
        }
        if (exp < 1006) {
            let m = (bits & 0x000F_FFFF_FFFF_FFFFu64) | 0x0010_0000_0000_0000u64
            let mLo = m & 0xFFFF_FFFFu64
            let mHi = m >> 32
            let tLo = mLo * 15625u64
            let tHi = mHi * 15625u64 + (tLo >> 32)
            let pLo = (tHi << 32) | (tLo & 0xFFFF_FFFFu64)
            let pHi = tHi >> 32
            var q: UInt64
            if (exp == 1005) {
                q = pHi
                if (pLo > 0x8000_0000_0000_0000u64 || (pLo == 0x8000_0000_0000_0000u64 && (q & 1u64) != 0u64)) {
                    q += 1u64
                }
            } else {
                let k = 1005 - exp
                q = pHi >> k
                let halfHi = 1u64 << (k - 1)
                let remHi = pHi & ((1u64 << k) - 1u64)
                if (remHi > halfHi || (remHi == halfHi && (pLo != 0u64 || (q & 1u64) != 0u64))) {
                    q += 1u64
                }
            }
            writeFixed6Parts(sign, 0u64, UInt32(q), 1)
            return
        }
        if (exp <= 1086) {
            let m = (bits & 0x000F_FFFF_FFFF_FFFFu64) | 0x0010_0000_0000_0000u64
            let intPart: UInt64
            var fracPart: UInt32 = 0u32
            if (exp <= 1074) {
                let fracShift = 1075 - exp
                intPart = m >> fracShift
                let fracBits = UInt32(m & ((1u64 << fracShift) - 1u64))
                let fracScaled = fracBits * 1_000_000u32
                fracPart = fracScaled >> fracShift
                let rem = fracScaled & ((1u32 << fracShift) - 1u32)
                let half = 1u32 << (fracShift - 1)
                if (rem > half || (rem == half && (fracPart & 1u32) != 0u32)) {
                    fracPart += 1u32
                }
            } else {
                intPart = m << (exp - 1075)
            }
            writeFixed6Parts(sign, intPart, fracPart, ioCalcNumLen(intPart))
            return
        }
        if (exp == 0x7FF) {
            if ((bits & 0x000F_FFFF_FFFF_FFFFu64) != 0u64) {
                write("nan")
            } else {
                write(if (sign) { "-inf" } else { "inf" })
            }
            return
        }
        write(v.toString())
    }

    public func write(v: Rune): Unit {
        ensureEnoughOutBuf(6) // up to 6 byte for one utf-8 rune
        var res: Int64 = Rune.intoUtf8Array(v, this.outputBOS.outBuf, this.outputBOS.curPos)
        this.outputBOS.curPos += res
    }

    public func writeln(): Unit {
        ensureEnoughOutBuf(1)
        this.outputBOS.outBuf[this.outputBOS.curPos] = b'\n'
        this.outputBOS.curPos += 1
    }

    @Frozen
    public func writeln(v: String): Unit {
        let out = outputBOS
        if (out.isOutputClosed()) {
            throw IOException("Cannot write to a closed StringWriter.")
        }
        let pos = out.curPos
        if (v.size < out.outBuf.size - pos) {
            let raw = unsafe { v.rawData() }
            raw.copyTo(out.outBuf, 0, pos, v.size)
            out.outBuf[pos + v.size] = b'\n'
            out.curPos = pos + v.size + 1
            return
        }
        write(v)
        writeln()
    }

    public func writeln<T>(v: T): Unit where T <: ToString {
        write(v.toString())
        writeln()
    }

    public func writeln(v: Bool): Unit {
        this.outputBOS.write(unsafe { (if (v) { "true\n" } else { "false\n" }).rawData() })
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
        write(v)
        writeln()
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
        write(v)
        writeln()
    }

    public func writeln(v: Float16): Unit {
        writeln(Float64(v))
    }

    public func writeln(v: Float32): Unit {
        writeln(Float64(v))
    }

    public func writeln(v: Float64): Unit {
        write(v)
        writeln()
    }

    public func writeln(v: Rune): Unit {
        write(v)
        writeln()
    }
}

extend<T> StringWriter<T> <: Resource where T <: Resource {
    /**
     * Close the current stream.
     */
    public func close(): Unit {
        outputBOS.close()
    }

    /**
     * Returns whether the current flow is closed.
     *
     * @return true if the current stream has been closed, otherwise returns false.
     */
    public func isClosed(): Bool {
        outputBOS.isClosed()
    }
}

extend<T> StringWriter<T> <: Seekable where T <: Seekable {
    /**
     * Seek to an offset, in bytes, in a stream.
     *
     * @params sp - Start position of the offset and size of the offset.
     *
     * @return the number of bytes in the stream from the beginning of the data to the cursor position.
     */
    public func seek(sp: SeekPosition): Int64 {
        outputBOS.seek(sp)
    }
}
