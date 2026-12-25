/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 */

import std.binary.*
import std.math.*
import std.unicode.*

var totalChecks: Int64 = 0
var failedSections: Int64 = 0

func assertCond(ok: Bool, section: String, detail: String): Bool {
    totalChecks++
    if (!ok) {
        println("FAIL [${section}]: ${detail}")
        return false
    }
    return true
}

const REF_WY_S0: UInt64 = 0xa0761d6478bd642fu64
const REF_WY_S1: UInt64 = 0xe7037ed1a0b428dbu64

@OverflowWrapping
func refWyMix(a: UInt64, b: UInt64): UInt64 {
    let ha = a >> 32
    let hb = b >> 32
    let la = UInt64(UInt32(a))
    let lb = UInt64(UInt32(b))
    let rh = ha * hb
    let rm0 = ha * lb
    let rm1 = hb * la
    let rl = la * lb
    let t = rl + (rm0 << 32)
    var c: UInt64 = if (t < rl) { 1 } else { 0 }
    let lo = t + (rm1 << 32)
    c += if (lo < t) { 1 } else { 0 }
    let hi = rh + (rm0 >> 32) + (rm1 >> 32) + c
    return lo ^ hi
}

@OverflowWrapping
func refWyrand(seed: Int64): Int64 {
    let v = UInt64(seed) + REF_WY_S0
    return Int64(refWyMix(v, v ^ REF_WY_S1))
}

@OverflowWrapping
func testFloatAndPrimitiveHash(): Unit {
    let sec = "float_hash"
    var ok = true

    // Signed zero normalization (+0.0 and -0.0 must hash identically to wyrand(0))
    let zHash = refWyrand(0)
    ok = assertCond((0.0f64).hashCode() == zHash && (-0.0f64).hashCode() == zHash, sec, "Float64 +-0.0") && ok
    ok = assertCond((0.0f32).hashCode() == zHash && (-0.0f32).hashCode() == zHash, sec, "Float32 +-0.0") && ok
    ok = assertCond((Float16.fromBits(0x0000u16)).hashCode() == zHash && (Float16.fromBits(0x8000u16)).hashCode() == zHash, sec, "Float16 +-0.0") && ok

    // Critical negative Float32 & Float16 sign-extension parity with C (int64_t)(*(int32_t*)&x)
    let negF32Bits: Array<UInt32> = [
        0xBF800000u32, // -1.0f32
        0xC0000000u32, // -2.0f32
        0xFF800000u32, // -Inf
        0x80000001u32, // -MinDenormal
        0x80800000u32, // -MinNormal
        0xFF7FFFFFu32, // Float32.Min
        0xFFC00001u32, // negative quiet NaN
        0x3F800000u32, // +1.0f32
        0x7F800000u32, // +Inf
        0x7FC01234u32  // positive quiet NaN
    ]
    for (bits in negF32Bits) {
        let f = Float32.fromBits(bits)
        let expected = refWyrand(Int64(Int32(bits)))
        ok = assertCond(f.hashCode() == expected, sec, "Float32 bits=${bits}") && ok
    }

    let f16Cases: Array<(UInt16, UInt32)> = [
        (0xBC00u16, 0xBF800000u32), // -1.0f16
        (0xBE00u16, 0xBFC00000u32), // -1.5f16
        (0xFC00u16, 0xFF800000u32), // -Inf
        (0x8001u16, 0xB3800000u32), // -MinDenormal (-2^-24)
        (0x0001u16, 0x33800000u32), // +MinDenormal (+2^-24)
        (0x03FFu16, 0x387FC000u32), // max subnormal
        (0x0400u16, 0x38800000u32), // +MinNormal (+2^-14)
        (0xFBFFu16, 0xC77FE000u32), // Float16.Min (-65504.0)
        (0x7BFFu16, 0x477FE000u32), // Float16.Max (+65504.0)
        (0xFE01u16, 0xFFC02000u32), // negative NaN
        (0x3C00u16, 0x3F800000u32), // +1.0f16
        (0x7C00u16, 0x7F800000u32)  // +Inf
    ]
    for ((b16, expF32Bits) in f16Cases) {
        let f = Float16.fromBits(b16)
        let expected = refWyrand(Int64(Int32(expF32Bits)))
        ok = assertCond(f.hashCode() == expected, sec, "Float16 bits=${b16}") && ok
    }

    var state: UInt64 = 0x9E3779B97F4A7C15u64
    for (_ in 0..256) {
        state ^= state << 13
        state ^= state >> 7
        state ^= state << 17
        let f64 = Float64.fromBits(state)
        let exp64 = if (f64 == 0.0f64) { zHash } else { refWyrand(Int64(state)) }
        ok = assertCond(f64.hashCode() == exp64, sec, "Float64 rand bits=${state}") && ok

        let b32 = UInt32(state >> 16)
        let f32 = Float32.fromBits(b32)
        let exp32 = if (f32 == 0.0f32) { zHash } else { refWyrand(Int64(Int32(b32))) }
        ok = assertCond(f32.hashCode() == exp32, sec, "Float32 rand bits=${b32}") && ok
    }

    // Verify Float64/Float32/Float16 IEEE-754 properties & predicates after bitCast constant folding
    ok = assertCond(Float64.Max.toBits() == 0x7FEFFFFFFFFFFFFFu64, sec, "Float64.Max bits") && ok
    ok = assertCond(Float64.Min.toBits() == 0xFFEFFFFFFFFFFFFFu64, sec, "Float64.Min bits") && ok
    ok = assertCond(Float64.MinDenormal.toBits() == 0x0000000000000001u64, sec, "Float64.MinDenormal bits") && ok
    ok = assertCond(Float64.MinNormal.toBits() == 0x0010000000000000u64, sec, "Float64.MinNormal bits") && ok
    ok = assertCond(Float64.Inf.isInf() && (-Float64.Inf).isInf() && !Float64.Max.isInf() && Float64.NaN.isNaN(), sec, "Float64.isInf/isNaN") && ok
    ok = assertCond(Float64.MinNormal.isNormal() && !Float64.MinDenormal.isNormal() && !Float64.Inf.isNormal() && !Float64.NaN.isNormal(), sec, "Float64.isNormal") && ok
    ok = assertCond(Float32.Max.toBits() == 0x7F7FFFFFu32, sec, "Float32.Max bits") && ok
    ok = assertCond(Float32.Min.toBits() == 0xFF7FFFFFu32, sec, "Float32.Min bits") && ok
    ok = assertCond(Float32.MinDenormal.toBits() == 0x00000001u32, sec, "Float32.MinDenormal bits") && ok
    ok = assertCond(Float32.MinNormal.toBits() == 0x00800000u32, sec, "Float32.MinNormal bits") && ok
    ok = assertCond(Float32.Inf.isInf() && (-Float32.Inf).isInf() && !Float32.Max.isInf() && Float32.NaN.isNaN(), sec, "Float32.isInf/isNaN") && ok
    ok = assertCond(Float32.MinNormal.isNormal() && !Float32.MinDenormal.isNormal() && !Float32.Inf.isNormal() && !Float32.NaN.isNormal(), sec, "Float32.isNormal") && ok
    ok = assertCond(Float16.Max.toBits() == 0x7BFFu16, sec, "Float16.Max bits") && ok
    ok = assertCond(Float16.Min.toBits() == 0xFBFFu16, sec, "Float16.Min bits") && ok
    ok = assertCond(Float16.MinDenormal.toBits() == 0x0001u16, sec, "Float16.MinDenormal bits") && ok
    ok = assertCond(Float16.MinNormal.toBits() == 0x0400u16, sec, "Float16.MinNormal bits") && ok
    ok = assertCond(Float16.Inf.isInf() && (-Float16.Inf).isInf() && !Float16.Max.isInf() && Float16.NaN.isNaN(), sec, "Float16.isInf/isNaN") && ok

    var h1 = DefaultHasher()
    h1.write(-1.5f32)
    h1.write(-2.25f64)
    h1.write(Int64.Min)
    var h2 = DefaultHasher()
    h2.write(-1.5f32)
    h2.write(-2.25f64)
    h2.write(Int64.Min)
    ok = assertCond(h1.finish() == h2.finish() && h1.finish() != 0, sec, "DefaultHasher determinism") && ok

    if (ok) {
        println("PASS [${sec}]")
    } else {
        failedSections++
    }
}

@OverflowWrapping
func testEndianAndSwapBytes(): Unit {
    let sec = "endian_swap"
    var ok = true

    let isLittle = match (Endian.Platform) {
        case Little => true
        case Big => false
    }
    ok = assertCond(isLittle, sec, "Endian.Platform is Little") && ok

    ok = assertCond(0x0123456789ABCDEFu64.swapBytes() == 0xEFCDAB8967452301u64, sec, "UInt64.swapBytes") && ok
    ok = assertCond(Int64.Min.swapBytes() == 0x80i64, sec, "Int64.Min.swapBytes") && ok
    ok = assertCond((-1i64).swapBytes() == -1i64, sec, "Int64(-1).swapBytes") && ok
    ok = assertCond(0x12345678u32.swapBytes() == 0x78563412u32, sec, "UInt32.swapBytes") && ok
    ok = assertCond(Int32.Min.swapBytes() == 0x80i32, sec, "Int32.Min.swapBytes") && ok
    ok = assertCond(0x1234u16.swapBytes() == 0x3412u16, sec, "UInt16.swapBytes") && ok
    ok = assertCond(Int16.Min.swapBytes() == 0x80i16, sec, "Int16.Min.swapBytes") && ok
    ok = assertCond(0xABu8.swapBytes() == 0xABu8 && Int8.Min.swapBytes() == Int8.Min, sec, "UInt8/Int8.swapBytes") && ok

    let buf = Array<Byte>(8, repeat: 0)
    var x: UInt64 = 0xCAFEBABEDEADBEEFu64
    for (_ in 0..128) {
        x = x * 6364136223846793005u64 + 1442695040888963407u64
        x.writeBigEndian(buf)
        let expected64 = UInt64.readLittleEndian(buf)
        ok = assertCond(x.swapBytes() == expected64 && x.swapBytes().swapBytes() == x, sec, "UInt64 swap differential") && ok
        ok = assertCond(Int64(x).swapBytes() == Int64(expected64), sec, "Int64 swap differential") && ok

        let x32 = UInt32(x >> 20)
        x32.writeBigEndian(buf)
        let expected32 = UInt32.readLittleEndian(buf)
        ok = assertCond(x32.swapBytes() == expected32, sec, "UInt32 swap differential") && ok
        ok = assertCond(Int32(x32).swapBytes() == Int32(expected32), sec, "Int32 swap differential") && ok

        let x16 = UInt16(x >> 36)
        x16.writeBigEndian(buf)
        let expected16 = UInt16.readLittleEndian(buf)
        ok = assertCond(x16.swapBytes() == expected16, sec, "UInt16 swap differential") && ok
        ok = assertCond(Int16(x16).swapBytes() == Int16(expected16), sec, "Int16 swap differential") && ok
    }

    if (ok) {
        println("PASS [${sec}]")
    } else {
        failedSections++
    }
}

@OverflowWrapping
func refFastPowRecursive(x: Float64, y: Int64): Float64 {
    if (y == 0) {
        return 1.0
    }
    if (x.isNaN()) {
        return Float64.NaN
    }
    let bits = x.toBits()
    let sign = (bits >> 63) != 0u64
    let mag = bits & 0x7FFFFFFFFFFFFFFFu64
    let odd = (UInt64(y) & 1u64) != 0u64
    if (mag == 0u64) {
        if (!sign || !odd) {
            return if (y < 0) { Float64.Inf } else { 0.0 }
        }
        return if (y < 0) { -Float64.Inf } else { -0.0 }
    }
    if (mag == 0x7FF0000000000000u64) {
        if (!sign || !odd) {
            return if (y > 0) { Float64.Inf } else { 0.0 }
        }
        return if (y > 0) { -Float64.Inf } else { -0.0 }
    }
    var t = refFastPowRecursive(x, y / 2)
    t *= t
    if (!odd) {
        return t
    }
    return if (y > 0) { x * t } else { t / x }
}

@OverflowWrapping
func testPowFloat64Int64(): Unit {
    let sec = "math_pow_i64"
    var ok = true

    // Zero exponent on special values
    ok = assertCond(pow(Float64.NaN, 0).toBits() == (1.0f64).toBits(), sec, "pow(NaN, 0)") && ok
    ok = assertCond(pow(0.0, 0).toBits() == (1.0f64).toBits(), sec, "pow(+0.0, 0)") && ok
    ok = assertCond(pow(-0.0, 0).toBits() == (1.0f64).toBits(), sec, "pow(-0.0, 0)") && ok
    ok = assertCond(pow(-Float64.Inf, 0).toBits() == (1.0f64).toBits(), sec, "pow(-Inf, 0)") && ok
    ok = assertCond(pow(Float64.NaN, 5).isNaN() && pow(Float64.NaN, Int64.Min).isNaN(), sec, "pow(NaN, nz)") && ok

    // Signed zero & signed infinity exact bit patterns
    let specialBases: Array<Float64> = [0.0, -0.0, Float64.Inf, -Float64.Inf, 1.0, -1.0, 2.0, -2.0, 0.5, -0.5, 1e160, 1e-160]
    let specialExps: Array<Int64> = [Int64.Min, Int64.Min + 1, -64, -63, -4, -3, -2, -1, 0, 1, 2, 3, 4, 63, 64, Int64.Max - 1, Int64.Max]
    for (b in specialBases) {
        for (e in specialExps) {
            let got = pow(b, e)
            let exp = refFastPowRecursive(b, e)
            if (exp.isNaN()) {
                ok = assertCond(got.isNaN(), sec, "NaN parity b=${b} e=${e}") && ok
            } else {
                ok = assertCond(got.toBits() == exp.toBits(), sec, "bit parity b=${b} e=${e} got=${got.toBits()} exp=${exp.toBits()}") && ok
            }
        }
    }

    // Subnormal preservation on negative exponent: (1.0 / 1e160)^2 == 1e-320 > 0, whereas 1.0 / (1e160^2) == 0.0
    ok = assertCond(pow(1e160, -2) > 0.0 && pow(1e160, -2).toBits() == refFastPowRecursive(1e160, -2).toBits(), sec, "pow(1e160, -2) subnormal") && ok

    // Exhaustive ULP-for-ULP parity across non-trivial bases and exponents -65..65
    let bases: Array<Float64> = [1.0000001192092896, -1.3333333333333333, 3.141592653589793, -0.7071067811865476]
    for (b in bases) {
        for (e in -65..=65) {
            let got = pow(b, e)
            let exp = refFastPowRecursive(b, e)
            ok = assertCond(got.toBits() == exp.toBits(), sec, "ULP parity b=${b} e=${e}") && ok
        }
    }

    if (ok) {
        println("PASS [${sec}]")
    } else {
        failedSections++
    }
}

@OverflowWrapping
func testStringStartsEndsAndCString(): Unit {
    let sec = "string_memcmp"
    var ok = true

    // Build deterministic 320-byte buffer and test sliced startsWith/endsWith across all SIMD boundaries
    let raw = Array<Byte>(320, {i => UInt8(b'a' + UInt8(i % 26))})
    let full = String.fromUtf8(raw)
    let view = full[5..305] // non-zero start=5, length=300

    let lengths: Array<Int64> = [0, 1, 2, 7, 8, 15, 16, 31, 32, 33, 63, 64, 65, 127, 128, 129, 255, 300]
    for (len in lengths) {
        // Fresh distinct copy so intrinsicRefEqRawArray does NOT short-circuit
        let preCopy = String.fromUtf8(raw[5..(5 + len)].toArray())
        let sufCopy = String.fromUtf8(raw[(305 - len)..305].toArray())
        ok = assertCond(view.startsWith(preCopy), sec, "startsWith match len=${len}") && ok
        ok = assertCond(view.endsWith(sufCopy), sec, "endsWith match len=${len}") && ok

        // Flip first, middle, and last byte of preCopy and sufCopy to verify exact mismatch detection
        if (len > 0) {
            let positions: Array<Int64> = [0, len / 2, len - 1]
            for (pos in positions) {
                let badPreArr = raw[5..(5 + len)].toArray()
                badPreArr[pos] = b'Z'
                let badPre = String.fromUtf8(badPreArr)
                ok = assertCond(!view.startsWith(badPre), sec, "startsWith mismatch len=${len} pos=${pos}") && ok

                let badSufArr = raw[(305 - len)..305].toArray()
                badSufArr[pos] = b'Z'
                let badSuf = String.fromUtf8(badSufArr)
                ok = assertCond(!view.endsWith(badSuf), sec, "endsWith mismatch len=${len} pos=${pos}") && ok
            }
        }
    }
    ok = assertCond(!("short".startsWith("longer")) && !("short".endsWith("longer")), sec, "overlong prefix/suffix") && ok

    // CString.isEmpty() and CString.startsWith()
    let nullCStr = CString(CPointer<UInt8>())
    let cEmpty = unsafe { LibC.mallocCString("") }
    let cShort = unsafe { LibC.mallocCString("ab") }
    let cFull = unsafe { LibC.mallocCString("abcdef_0123456789") }
    let cPreOk = unsafe { LibC.mallocCString("abcdef") }
    let cPreLong = unsafe { LibC.mallocCString("abc") }
    let cPreBad = unsafe { LibC.mallocCString("abcdez") }
    try {
        ok = assertCond(nullCStr.isEmpty() && !nullCStr.isNotEmpty(), sec, "null CString.isEmpty") && ok
        ok = assertCond(cEmpty.isEmpty() && !cShort.isEmpty(), sec, "CString.isEmpty O(1)") && ok
        ok = assertCond(!nullCStr.startsWith(cEmpty) && !cFull.startsWith(nullCStr) && !nullCStr.startsWith(nullCStr), sec, "CString null startsWith") && ok
        ok = assertCond(cFull.startsWith(cEmpty) && cEmpty.startsWith(cEmpty), sec, "CString empty prefix") && ok
        ok = assertCond(cFull.startsWith(cFull) && cFull.startsWith(cPreOk), sec, "CString startsWith match") && ok
        ok = assertCond(!cShort.startsWith(cPreLong) && !cFull.startsWith(cPreBad) && !cEmpty.startsWith(cShort), sec, "CString startsWith mismatch/shorter") && ok
    } finally {
        unsafe {
            LibC.free(cEmpty)
            LibC.free(cShort)
            LibC.free(cFull)
            LibC.free(cPreOk)
            LibC.free(cPreLong)
            LibC.free(cPreBad)
        }
    }

    if (ok) {
        println("PASS [${sec}]")
    } else {
        failedSections++
    }
}

@OverflowWrapping
func testStringIndexCountAndUtf8RuneSize(): Unit {
    let sec = "string_byte_utf8"
    var ok = true

    // 1. String.indexOf(Byte) across > 2048 B without CJ_CORE_IndexOfByte
    let n = 4139
    let buf = Array<Byte>(n, repeat: b'.')
    let baseStr = String.fromUtf8(buf)
    ok = assertCond(baseStr.indexOf(b'#').isNone(), sec, "indexOf absent 4139B") && ok
    let probePositions: Array<Int64> = [0, 1, 31, 32, 127, 128, 511, 512, 513, 2047, 2048, 2049, 4095, 4096, 4138]
    for (p in probePositions) {
        buf[p] = b'#'
        let s = String.fromUtf8(buf)
        ok = assertCond(s.indexOf(b'#') == Some(p), sec, "indexOf pos=${p}") && ok
        if (p >= 11 && p < 4120) {
            let sub = s[11..4125]
            ok = assertCond(sub.indexOf(b'#') == Some(p - 11), sec, "sliced indexOf pos=${p}") && ok
        }
        buf[p] = b'.'
    }

    // 2. String.count(1-byte) including borrow-trap adjacent bytes (0x00 next to 0x01/0x7F/0x80/0xFF) & dense >255 runs
    let trapBytes = Array<Byte>(300, {i =>
        let r = i % 6
        if (r == 0) { 0x00u8 }
        else if (r == 1) { 0x01u8 }
        else if (r == 2) { 0x7Fu8 }
        else if (r == 3) { 0x80u8 }
        else if (r == 4) { 0xFFu8 }
        else { 0x01u8 }
    })
    let trapStr = unsafe { String.fromUtf8Unchecked(trapBytes) }
    let target0 = unsafe { String.fromUtf8Unchecked([0x00u8]) }
    let target1 = unsafe { String.fromUtf8Unchecked([0x01u8]) }
    let target7F = unsafe { String.fromUtf8Unchecked([0x7Fu8]) }
    let target80 = unsafe { String.fromUtf8Unchecked([0x80u8]) }
    let targetFF = unsafe { String.fromUtf8Unchecked([0xFFu8]) }
    ok = assertCond(trapStr.count(target0) == 50, sec, "SWAR borrow-trap count(0x00)") && ok
    ok = assertCond(trapStr.count(target1) == 100, sec, "SWAR borrow-trap count(0x01)") && ok
    ok = assertCond(trapStr.count(target7F) == 50, sec, "SWAR borrow-trap count(0x7F)") && ok
    ok = assertCond(trapStr.count(target80) == 50, sec, "SWAR borrow-trap count(0x80)") && ok
    ok = assertCond(trapStr.count(targetFF) == 50, sec, "SWAR borrow-trap count(0xFF)") && ok

    // Dense count > 255 to verify no 8-bit lane overflow during SWAR accumulation
    let dense = "," * 613
    ok = assertCond(dense.count(",") == 613 && dense[3..610].count(",") == 607, sec, "dense count > 255") && ok

    // 3. utf8RuneSize via toRuneArray().size and count("") across ASCII + 2/3/4-byte UTF-8 and slices
    let unit = "aé中🚀bΩ€𝄞" // 8 runes: 1+2+3+4+1+2+3+4 = 20 bytes
    let bigUtf8 = unit * 45 // 360 runes, 900 bytes
    ok = assertCond(bigUtf8.toRuneArray().size == 360 && bigUtf8.count("") == 361, sec, "bigUtf8 360 runes") && ok
    // Slice skipping first 'a' (1B) + 'é' (2B) = offset 3, dropping last '𝄞' (4B) = end 896 => 357 runes
    let slicedUtf8 = bigUtf8[3..896]
    ok = assertCond(slicedUtf8.toRuneArray().size == 357 && slicedUtf8.count("") == 358, sec, "slicedUtf8 357 runes") && ok

    for (reps in 0..=20) {
        let s = unit * reps
        ok = assertCond(s.toRuneArray().size == reps * 8 && s.count("") == reps * 8 + 1, sec, "utf8 reps=${reps}") && ok
    }

    if (ok) {
        println("PASS [${sec}]")
    } else {
        failedSections++
    }
}

func expectIAE(section: String, label: String, fn: () -> Unit): Bool {
    totalChecks++
    try {
        fn()
        println("FAIL [${section}]: expected IllegalArgumentException for ${label}")
        return false
    } catch (_: IllegalArgumentException) {
        return true
    } catch (e: Exception) {
        println("FAIL [${section}]: unexpected exception for ${label}: ${e}")
        return false
    }
}

func testUnicodeCaseTrimAndRunePredicates(): Unit {
    let sec = "unicode_fastpath"
    var ok = true

    // Exhaustive ASCII 0..127 Rune classification & case mapping
    for (cp in 0u32..128u32) {
        let r = Rune(cp)
        let expLower = cp >= 0x61u32 && cp <= 0x7Au32
        let expUpper = cp >= 0x41u32 && cp <= 0x5Au32
        let expLetter = expLower || expUpper
        let expNum = cp >= 0x30u32 && cp <= 0x39u32
        let expWs = cp == 0x20u32 || (cp >= 0x09u32 && cp <= 0x0Du32)
        ok = assertCond(r.isLowerCase() == expLower, sec, "ASCII isLower cp=${cp}") && ok
        ok = assertCond(r.isUpperCase() == expUpper, sec, "ASCII isUpper cp=${cp}") && ok
        ok = assertCond(r.isLetter() == expLetter, sec, "ASCII isLetter cp=${cp}") && ok
        ok = assertCond(r.isNumber() == expNum, sec, "ASCII isNumber cp=${cp}") && ok
        ok = assertCond(!r.isTitleCase(), sec, "ASCII isTitle cp=${cp}") && ok
        ok = assertCond(r.isWhiteSpace() == expWs, sec, "ASCII isWhiteSpace cp=${cp}") && ok
        let expToUp = if (expLower) { Rune(cp - 32u32) } else { r }
        let expToLo = if (expUpper) { Rune(cp + 32u32) } else { r }
        ok = assertCond(r.toUpperCase() == expToUp && r.toTitleCase() == expToUp, sec, "ASCII toUpper/Title cp=${cp}") && ok
        ok = assertCond(r.toLowerCase() == expToLo, sec, "ASCII toLower cp=${cp}") && ok
    }

    // Non-ASCII Rune checks
    ok = assertCond(r'µ'.isLetter() && r'µ'.isLowerCase() && r'ǅ'.isTitleCase() && r'²'.isNumber(), sec, "Unicode Rune categories") && ok
    ok = assertCond(r'\u{0085}'.isWhiteSpace() && r'\u{00A0}'.isWhiteSpace() && r'\u{3000}'.isWhiteSpace(), sec, "Unicode Rune whitespace") && ok

    // String.toLower / toUpper / toTitle: pure ASCII already-cased, mixed ASCII, sliced ASCII, and mixed ASCII+Unicode
    let alreadyLower = "x-forwarded-for: 127.0.0.1"
    let alreadyUpper = "X-FORWARDED-FOR: 127.0.0.1"
    let mixedAscii = "Content-Type: Application/JSON"[0..30]
    ok = assertCond(alreadyLower.toLower() == alreadyLower, sec, "alreadyLower.toLower") && ok
    ok = assertCond(alreadyUpper.toUpper() == alreadyUpper, sec, "alreadyUpper.toUpper") && ok
    ok = assertCond(mixedAscii.toLower() == "content-type: application/json", sec, "mixedAscii.toLower") && ok
    ok = assertCond(mixedAscii.toUpper() == "CONTENT-TYPE: APPLICATION/JSON", sec, "mixedAscii.toUpper") && ok
    ok = assertCond("xxHello World!!"[2..13].toLower() == "hello world", sec, "sliced ASCII toLower") && ok
    ok = assertCond("xxHello World!!"[2..13].toUpper() == "HELLO WORLD", sec, "sliced ASCII toUpper") && ok

    // Special Unicode casing: German Eszett ß -> SS, Greek final vs medial Sigma, Turkish & Lithuanian options
    ok = assertCond("straße".toUpper() == "STRASSE" && "straße".toTitle() == "STRASsE", sec, "German Eszett upper/title") && ok
    ok = assertCond("ΟΔΥΣΣΕΥΣ".toLower() == "οδυσσευς" && "ΣΙΣΥΦΟΣ!".toLower() == "σισυφος!" && "ΣΑ".toLower() == "σα", sec, "Greek final sigma") && ok
    ok = assertCond("iI".toUpper(CasingOption.TR) == "İI" && "İI".toLower(CasingOption.AZ) == "iı", sec, "TR/AZ locale casing") && ok
    ok = assertCond("I\u{0307}".toLower(CasingOption.TR) == "i", sec, "TR I + dot_above") && ok
    ok = assertCond("I\u{0300}".toLower(CasingOption.LT) == "i\u{0307}\u{0300}", sec, "LT I + grave") && ok

    // String.trim / trimStart / trimEnd across ASCII, Unicode whitespace, and slices
    let clean = "no-spaces-here"
    ok = assertCond(clean.trim() == clean && clean.trimStart() == clean && clean.trimEnd() == clean, sec, "trim already clean") && ok
    let wsAscii = " \t\r\n  hello world \n\t "
    ok = assertCond(wsAscii.trim() == "hello world", sec, "trim ASCII") && ok
    ok = assertCond(wsAscii.trimStart() == "hello world \n\t ", sec, "trimStart ASCII") && ok
    ok = assertCond(wsAscii.trimEnd() == " \t\r\n  hello world", sec, "trimEnd ASCII") && ok
    let wsUni = "\u{3000}\u{00A0}  你好世界 \t\u{2003}\u{0085}"
    ok = assertCond(wsUni.trim() == "你好世界", sec, "trim Unicode") && ok
    ok = assertCond("   \t\u{3000}\u{00A0}  ".trim() == "", sec, "trim all whitespace") && ok
    ok = assertCond("xx  sliced trim  yy"[2..17].trim() == "sliced trim", sec, "trim sliced") && ok

    // Invalid UTF-8 via fromUtf8Unchecked MUST still throw IllegalArgumentException
    let badTail = unsafe { String.fromUtf8Unchecked([b'a', b'B', 0xFFu8]) }
    let badInterior = unsafe { String.fromUtf8Unchecked([b' ', b'a', 0xFFu8, b'b', b' ']) }
    ok = expectIAE(sec, "toLower invalid UTF-8 after ASCII", { => badTail.toLower() }) && ok
    ok = expectIAE(sec, "toUpper invalid UTF-8 after ASCII", { => badTail.toUpper() }) && ok
    ok = expectIAE(sec, "toTitle invalid UTF-8 after ASCII", { => badTail.toTitle() }) && ok
    ok = expectIAE(sec, "trim invalid interior UTF-8", { => badInterior.trim() }) && ok
    ok = expectIAE(sec, "trimStart invalid interior UTF-8", { => badInterior.trimStart() }) && ok
    ok = expectIAE(sec, "trimEnd invalid interior UTF-8", { => badInterior.trimEnd() }) && ok

    if (ok) {
        println("PASS [${sec}]")
    } else {
        failedSections++
    }
}

main(): Unit {
    testFloatAndPrimitiveHash()
    testEndianAndSwapBytes()
    testPowFloat64Int64()
    testStringStartsEndsAndCString()
    testStringIndexCountAndUtf8RuneSize()
    testUnicodeCaseTrimAndRunePredicates()
    println("SUMMARY checks=${totalChecks} failed_sections=${failedSections}")
    if (failedSections != 0) {
        throw Exception("${failedSections} section(s) failed")
    }
}
