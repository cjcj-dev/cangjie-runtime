/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

package std.core

@Frozen
public func print(str: String, flush!: Bool = false): Unit {
    unsafe {
        var cp = acquireArrayRawData(str.rawData())
        let ret = CJ_CORE_PrintUTF8(cp.pointer, str.size, false, flush)
        releaseArrayRawData(cp)
        if (ret == -1) {
            throw OutOfMemoryError()
        }
    }
}

@Frozen
@When[local_mode_api == "on"]
public func print(str: String @local?, flush!: Bool = false): Unit {
    unsafe {
        var cp = acquireArrayRawData(str.rawData())
        let ret = CJ_CORE_PrintUTF8(cp.pointer, str.size, false, flush)
        releaseArrayRawData(cp)
        if (ret == -1) {
            throw OutOfMemoryError()
        }
    }
}

@Frozen
public func println(): Unit {
    printRuneToStdout(r'\n', false, false)
}

@Frozen
public func println(str: String): Unit {
    unsafe {
        var cp = acquireArrayRawData(str.rawData())
        let ret = CJ_CORE_PrintUTF8(cp.pointer, str.size, true, false)
        releaseArrayRawData(cp)
        if (ret == -1) {
            throw OutOfMemoryError()
        }
    }
}

@Frozen
@When[local_mode_api == "on"]
public func println(str: String @local?): Unit {
    unsafe {
        var cp = acquireArrayRawData(str.rawData())
        let ret = CJ_CORE_PrintUTF8(cp.pointer, str.size, true, false)
        releaseArrayRawData(cp)
        if (ret == -1) {
            throw OutOfMemoryError()
        }
    }
}

// The `eprint` is used to print error message, such as exception throwing.
// The message will be printed to standard error text stream rather than standard output.
@Frozen
public func eprint(str: String, flush!: Bool = true): Unit {
    unsafe {
        var cp = acquireArrayRawData(str.rawData())
        let ret = CJ_CORE_ErrorPrintUTF8(cp.pointer, str.size, false, flush)
        releaseArrayRawData(cp)
        if (ret == -1) {
            throw OutOfMemoryError()
        }
    }
}

// The `eprintln` is used to print error message, such as exception throwing.
// The message will be printed to standard error text stream rather than standard output.
@Frozen
public func eprintln(str: String): Unit {
    unsafe {
        var cp = acquireArrayRawData(str.rawData())
        let ret = CJ_CORE_ErrorPrintUTF8(cp.pointer, str.size, true, true)
        releaseArrayRawData(cp)
        if (ret == -1) {
            throw OutOfMemoryError()
        }
    }
}

@Frozen
public func eprint<T>(arg: T, flush!: Bool = false): Unit where T <: ToString {
    eprint(arg.toString(), flush: flush)
}

@Frozen
public func eprintln<T>(arg: T): Unit where T <: ToString {
    eprintln(arg.toString())
}

@Frozen
public func print<T>(arg: T, flush!: Bool = false): Unit where T <: ToString {
    print(arg.toString(), flush: flush)
}

@Frozen
public func println<T>(arg: T): Unit where T <: ToString {
    println(arg.toString())
}

public func readln(): String {
    let ln = readFromConsole()
    if (ln.endsWith("\r\n")) {
        return ln[..ln.size - 2]
    } else if (ln.endsWith('\n')) {
        return ln[..ln.size - 1]
    }
    return ln
}

private func readFromConsole(): String {
    let build: StringBuilder = StringBuilder()
    let line: CPointer<StructureString> = unsafe { CJ_CONSOLE_Readline() }
    if (line.isNull()) {
        unsafe { CJ_CONSOLE_ClearstdInerr() }
        throw IllegalStateException("Failed to read from console: I/O error or EOF.")
    }
    let str = unsafe { line.read() }
    var itemLen = Int64(str.length)
    try {
        var buffer: Array<Byte> = Array<Byte>(itemLen, repeat: 0)
        var i: Int64 = 0
        while (i < itemLen) {
            var c = unsafe { str.buffer.read(i) }
            buffer[i] = c
            i++
        }
        build.appendFromUtf8(buffer)
    } finally {
        unsafe {
            LibC.free(str.buffer)
            LibC.free(line)
        }
    }
    return build.toString()
}

/**
 * overload primitive types for performance optimization
 * For example, when using `Bool` type as the argument of `print` function, there are two steps:
 * 1. call `toString()` method to create a String
 * 2. call `print(String)` function to do the printing
 * A few temporary objects like `Array<UInt8>` and `String` are created in above process.
 * If we provide a few overloaded `print` function below, these temporary objects can be avoided.
 */
@OverflowWrapping
func writeStackDigits64(number: UInt64, startOffset: Int64, len: Int64): VArray<UInt8, $32> {
    var buf: VArray<UInt8, $32> = VArray<UInt8, $32>(repeat: 0u8)
    let digits = DIGITS100_STR.myData
    let dStart = Int64(DIGITS100_STR.start)
    var next = startOffset + len - 1
    var value = number
    while (value >= 100u64) {
        let q = value / 100u64
        let r = Int64((value - q * 100u64) * 2u64) + dStart
        value = q
        buf[next] = arrayGetUnchecked(digits, r + 1)
        buf[next - 1] = arrayGetUnchecked(digits, r)
        next -= 2
    }
    if (value < 10u64) {
        buf[next] = b'0' + UInt8(value)
    } else {
        let r = Int64(value * 2u64) + dStart
        buf[next] = arrayGetUnchecked(digits, r + 1)
        buf[next - 1] = arrayGetUnchecked(digits, r)
    }
    return buf
}

@OverflowWrapping
func printSignedToStdout(i: Int64, newLine: Bool, flush: Bool): Unit {
    let neg = i < 0
    let mag: UInt64 = if (neg) { 0u64 - UInt64(i) } else { UInt64(i) }
    let digitsLen = calcNumLen(mag)
    let signOff = if (neg) { 1 } else { 0 }
    var buf = writeStackDigits64(mag, signOff, digitsLen)
    if (neg) {
        buf[0] = b'-'
    }
    var totalLen = signOff + digitsLen
    if (newLine) {
        buf[totalLen] = b'\n'
        totalLen += 1
    }
    unsafe {
        let ret = CJ_CORE_PrintUTF8(inout buf, totalLen, false, flush)
        if (ret == -1) {
            throw OutOfMemoryError()
        }
    }
}

@OverflowWrapping
func printUnsignedToStdout(u: UInt64, newLine: Bool, flush: Bool): Unit {
    let digitsLen = calcNumLen(u)
    var buf = writeStackDigits64(u, 0, digitsLen)
    var totalLen = digitsLen
    if (newLine) {
        buf[totalLen] = b'\n'
        totalLen += 1
    }
    unsafe {
        let ret = CJ_CORE_PrintUTF8(inout buf, totalLen, false, flush)
        if (ret == -1) {
            throw OutOfMemoryError()
        }
    }
}

func printBoolToStdout(b: Bool, newLine: Bool, flush: Bool): Unit {
    var buf: VArray<UInt8, $8> = VArray<UInt8, $8>(repeat: 0u8)
    var len: Int64
    if (b) {
        buf[0] = b't'
        buf[1] = b'r'
        buf[2] = b'u'
        buf[3] = b'e'
        len = 4
    } else {
        buf[0] = b'f'
        buf[1] = b'a'
        buf[2] = b'l'
        buf[3] = b's'
        buf[4] = b'e'
        len = 5
    }
    if (newLine) {
        buf[len] = b'\n'
        len += 1
    }
    unsafe {
        let ret = CJ_CORE_PrintUTF8(inout buf, len, false, flush)
        if (ret == -1) {
            throw OutOfMemoryError()
        }
    }
}

@OverflowWrapping
func printRuneToStdout(c: Rune, newLine: Bool, flush: Bool): Unit {
    var buf: VArray<UInt8, $8> = VArray<UInt8, $8>(repeat: 0u8)
    let ch = UInt32(c)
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
    if (newLine) {
        buf[len] = b'\n'
        len += 1
    }
    unsafe {
        let ret = CJ_CORE_PrintUTF8(inout buf, len, false, flush)
        if (ret == -1) {
            throw OutOfMemoryError()
        }
    }
}

@OverflowWrapping
func formatStackFixed6(sign: Bool, intPart: UInt64, fracPart: UInt32, intLen: Int64, newLine: Bool): (VArray<UInt8, $32>, Int64) {
    let signOff = if (sign) { 1 } else { 0 }
    var buf = writeStackDigits64(intPart, signOff, intLen)
    if (sign) {
        buf[0] = b'-'
    }
    let dotPos = signOff + intLen
    buf[dotPos] = b'.'
    if (fracPart == 0u32) {
        buf[dotPos + 1] = b'0'
        buf[dotPos + 2] = b'0'
        buf[dotPos + 3] = b'0'
        buf[dotPos + 4] = b'0'
        buf[dotPos + 5] = b'0'
        buf[dotPos + 6] = b'0'
    } else {
        let digits = DIGITS100_STR.myData
        let dStart = Int64(DIGITS100_STR.start)
        let hi2 = fracPart / 10000u32
        let rem4 = fracPart - hi2 * 10000u32
        let mid2 = rem4 / 100u32
        let lo2 = rem4 - mid2 * 100u32
        let r0 = Int64(hi2 * 2u32) + dStart
        let r1 = Int64(mid2 * 2u32) + dStart
        let r2 = Int64(lo2 * 2u32) + dStart
        buf[dotPos + 1] = arrayGetUnchecked(digits, r0)
        buf[dotPos + 2] = arrayGetUnchecked(digits, r0 + 1)
        buf[dotPos + 3] = arrayGetUnchecked(digits, r1)
        buf[dotPos + 4] = arrayGetUnchecked(digits, r1 + 1)
        buf[dotPos + 5] = arrayGetUnchecked(digits, r2)
        buf[dotPos + 6] = arrayGetUnchecked(digits, r2 + 1)
    }
    var totalLen = dotPos + 7
    if (newLine) {
        buf[totalLen] = b'\n'
        totalLen += 1
    }
    return (buf, totalLen)
}

@OverflowWrapping
func printFloatToStdout(f: Float64, newLine: Bool, flush: Bool): Unit {
    let bits = bitCast<Float64, UInt64>(f)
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
        let intLen = if (intPart < 10u64) { 1 } else { calcNumLen(intPart) }
        var (buf, len) = formatStackFixed6(sign, intPart, fracPart, intLen, newLine)
        unsafe {
            let ret = CJ_CORE_PrintUTF8(inout buf, len, false, flush)
            if (ret == -1) {
                throw OutOfMemoryError()
            }
        }
        return
    }
    if (exp < 1002) {
        var (buf, len) = formatStackFixed6(sign, 0u64, 0u32, 1, newLine)
        unsafe {
            let ret = CJ_CORE_PrintUTF8(inout buf, len, false, flush)
            if (ret == -1) {
                throw OutOfMemoryError()
            }
        }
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
        var (buf, len) = formatStackFixed6(sign, 0u64, UInt32(q), 1, newLine)
        unsafe {
            let ret = CJ_CORE_PrintUTF8(inout buf, len, false, flush)
            if (ret == -1) {
                throw OutOfMemoryError()
            }
        }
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
        let intLen = calcNumLen(intPart)
        var (buf, len) = formatStackFixed6(sign, intPart, fracPart, intLen, newLine)
        unsafe {
            let ret = CJ_CORE_PrintUTF8(inout buf, len, false, flush)
            if (ret == -1) {
                throw OutOfMemoryError()
            }
        }
        return
    }
    if (exp == 0x7FF) {
        var buf: VArray<UInt8, $8> = VArray<UInt8, $8>(repeat: 0u8)
        var len: Int64
        if ((bits & 0x000F_FFFF_FFFF_FFFFu64) != 0u64) {
            buf[0] = b'n'
            buf[1] = b'a'
            buf[2] = b'n'
            len = 3
        } else if (sign) {
            buf[0] = b'-'
            buf[1] = b'i'
            buf[2] = b'n'
            buf[3] = b'f'
            len = 4
        } else {
            buf[0] = b'i'
            buf[1] = b'n'
            buf[2] = b'f'
            len = 3
        }
        if (newLine) {
            buf[len] = b'\n'
            len += 1
        }
        unsafe {
            let ret = CJ_CORE_PrintUTF8(inout buf, len, false, flush)
            if (ret == -1) {
                throw OutOfMemoryError()
            }
        }
        return
    }
    unsafe {
        var stackBuf: VArray<UInt8, $512> = VArray<UInt8, $512>(repeat: 0u8)
        var len = CJ_BUFFER_Float64ToCPointer(f, inout stackBuf, 511)
        if (len <= 0 || len >= 511) {
            return
        }
        if (newLine) {
            stackBuf[len] = b'\n'
            len += 1
        }
        let ret = CJ_CORE_PrintUTF8(inout stackBuf, len, false, flush)
        if (ret == -1) {
            throw OutOfMemoryError()
        }
    }
}

@Frozen
public func print(b: Bool, flush!: Bool = false): Unit {
    printBoolToStdout(b, false, flush)
}

@Frozen
public func println(b: Bool): Unit {
    printBoolToStdout(b, true, false)
}

@Frozen
public func print(c: Rune, flush!: Bool = false): Unit {
    printRuneToStdout(c, false, flush)
}

@Frozen
public func println(c: Rune): Unit {
    printRuneToStdout(c, true, false)
}

@Frozen
public func print(f: Float16, flush!: Bool = false): Unit {
    printFloatToStdout(Float64(f), false, flush)
}

@Frozen
public func println(f: Float16): Unit {
    printFloatToStdout(Float64(f), true, false)
}

@Frozen
public func print(f: Float32, flush!: Bool = false): Unit {
    printFloatToStdout(Float64(f), false, flush)
}

@Frozen
public func println(f: Float32): Unit {
    printFloatToStdout(Float64(f), true, false)
}

@Frozen
public func print(f: Float64, flush!: Bool = false): Unit {
    printFloatToStdout(f, false, flush)
}

@Frozen
public func println(f: Float64): Unit {
    printFloatToStdout(f, true, false)
}

@Frozen
public func print(i: Int8, flush!: Bool = false): Unit {
    printSignedToStdout(Int64(i), false, flush)
}

@Frozen
public func print(i: Int16, flush!: Bool = false): Unit {
    printSignedToStdout(Int64(i), false, flush)
}

@Frozen
public func print(i: Int32, flush!: Bool = false): Unit {
    printSignedToStdout(Int64(i), false, flush)
}

@Frozen
public func print(i: Int64, flush!: Bool = false): Unit {
    printSignedToStdout(i, false, flush)
}

@Frozen
public func print(i: UInt8, flush!: Bool = false): Unit {
    printUnsignedToStdout(UInt64(i), false, flush)
}

@Frozen
public func print(i: UInt16, flush!: Bool = false): Unit {
    printUnsignedToStdout(UInt64(i), false, flush)
}

@Frozen
public func print(i: UInt32, flush!: Bool = false): Unit {
    printUnsignedToStdout(UInt64(i), false, flush)
}

@Frozen
public func print(i: UInt64, flush!: Bool = false): Unit {
    printUnsignedToStdout(i, false, flush)
}

@Frozen
public func println(i: Int8): Unit {
    printSignedToStdout(Int64(i), true, false)
}

@Frozen
public func println(i: Int16): Unit {
    printSignedToStdout(Int64(i), true, false)
}

@Frozen
public func println(i: Int32): Unit {
    printSignedToStdout(Int64(i), true, false)
}

@Frozen
public func println(i: Int64): Unit {
    printSignedToStdout(i, true, false)
}

@Frozen
public func println(i: UInt8): Unit {
    printUnsignedToStdout(UInt64(i), true, false)
}

@Frozen
public func println(i: UInt16): Unit {
    printUnsignedToStdout(UInt64(i), true, false)
}

@Frozen
public func println(i: UInt32): Unit {
    printUnsignedToStdout(UInt64(i), true, false)
}

@Frozen
public func println(i: UInt64): Unit {
    printUnsignedToStdout(i, true, false)
}
