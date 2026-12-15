import std.convert.*

@FastNative
foreign func CJ_CORE_Float64ToCPointer(num: Float64): CPointer<UInt8>

@FastNative
foreign func CJ_FORMAT_Float64Formatter(a: Float64, format: CString): CString

@FastNative
foreign func strlen(s: CPointer<UInt8>): UIntNative

var failures: Int64 = 0
var checksRun: Int64 = 0

func oracleFloat64ToString(x: Float64): String {
    unsafe {
        let p = CJ_CORE_Float64ToCPointer(x)
        if (p.isNull()) {
            return ""
        }
        let len = Int64(strlen(p))
        let arr = Array<UInt8>(len, repeat: 0u8)
        for (i in 0..len) {
            arr[i] = p.read(i)
        }
        LibC.free(p)
        return String.fromUtf8Unchecked(arr)
    }
}

func oracleFormatRaw(x: Float64, cfmt: String): String {
    unsafe {
        let f = LibC.mallocCString(cfmt)
        let res = CJ_FORMAT_Float64Formatter(x, f)
        LibC.free(f)
        if (res.isNull()) {
            return "<NULL>"
        }
        let s = res.toString()
        LibC.free(res)
        return s
    }
}

func appendGeneric<T>(sb: StringBuilder, v: T): Unit where T <: ToString {
    sb.append(v)
}

func verifyFloat64(x: Float64, tag: String): Unit {
    let expected = oracleFloat64ToString(x)
    let actual = x.toString()
    checksRun++
    if (actual != expected) {
        if (failures < 20) {
            println("FAIL toString [${tag}] bits=0x${x.toBits().format("x")}: expected='${expected}', actual='${actual}'")
        }
        failures++
    }
    let sb = StringBuilder()
    sb.append(x)
    let sbActual = sb.toString()
    checksRun++
    if (sbActual != expected) {
        if (failures < 20) {
            println("FAIL SB.append [${tag}] bits=0x${x.toBits().format("x")}: expected='${expected}', actual='${sbActual}'")
        }
        failures++
    }
    let sbGen = StringBuilder()
    sbGen.append("p=")
    appendGeneric<Float64>(sbGen, x)
    sbGen.append(";")
    let expectedGen = "p=${expected};"
    let actualGen = sbGen.toString()
    checksRun++
    if (actualGen != expectedGen) {
        if (failures < 20) {
            println("FAIL SB.append<T> [${tag}] bits=0x${x.toBits().format("x")}: expected='${expectedGen}', actual='${actualGen}'")
        }
        failures++
    }
}

func verifyFloat32(x: Float32, tag: String): Unit {
    let expected = oracleFloat64ToString(Float64(x))
    let actual = x.toString()
    checksRun++
    if (actual != expected) {
        if (failures < 20) {
            println("FAIL f32.toString [${tag}] bits=0x${x.toBits().format("x")}: expected='${expected}', actual='${actual}'")
        }
        failures++
    }
    let sb = StringBuilder()
    sb.append(x)
    let sbActual = sb.toString()
    checksRun++
    if (sbActual != expected) {
        if (failures < 20) {
            println("FAIL SB.append(f32) [${tag}] bits=0x${x.toBits().format("x")}: expected='${expected}', actual='${sbActual}'")
        }
        failures++
    }
}

func verifyFloat16(x: Float16): Unit {
    let expected = oracleFloat64ToString(Float64(x))
    let actual = x.toString()
    checksRun++
    if (actual != expected) {
        if (failures < 20) {
            println("FAIL f16.toString bits=0x${x.toBits().format("x")}: expected='${expected}', actual='${actual}'")
        }
        failures++
    }
    let sb = StringBuilder()
    sb.append(x)
    let sbActual = sb.toString()
    checksRun++
    if (sbActual != expected) {
        if (failures < 20) {
            println("FAIL SB.append(f16) bits=0x${x.toBits().format("x")}: expected='${expected}', actual='${sbActual}'")
        }
        failures++
    }
}

@OverflowWrapping
func nextSplitMix64(state: UInt64): UInt64 {
    var z = state + 0x9e3779b97f4a7c15u64
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9u64
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebu64
    return z ^ (z >> 31)
}

func checkEq(actual: String, expected: String, msg: String): Unit {
    checksRun++
    if (actual != expected) {
        if (failures < 20) {
            println("FAIL [${msg}]: expected='${expected}', actual='${actual}'")
        }
        failures++
    }
}

func checkThrowsIAE(msg: String, expectedSubstr: String, f: () -> Unit): Unit {
    checksRun++
    try {
        f()
        println("FAIL [${msg}]: expected IllegalArgumentException('${expectedSubstr}'), but succeeded")
        failures++
    } catch (e: IllegalArgumentException) {
        if (!e.message.contains(expectedSubstr)) {
            println("FAIL [${msg}]: unexpected IAE '${e.message}', expected '${expectedSubstr}'")
            failures++
        }
    } catch (e: Exception) {
        println("FAIL [${msg}]: unexpected exception ${e}")
        failures++
    }
}

main(): Int64 {
    // 1. Exact special & boundary Float64 values
    let specialBits: Array<UInt64> = [
        0x0000_0000_0000_0000u64, // +0.0
        0x8000_0000_0000_0000u64, // -0.0
        0x0000_0000_0000_0001u64, // +MinDenormal
        0x8000_0000_0000_0001u64, // -MinDenormal
        0x000F_FFFF_FFFF_FFFFu64, // +MaxDenormal
        0x800F_FFFF_FFFF_FFFFu64, // -MaxDenormal
        0x0010_0000_0000_0000u64, // +MinNormal
        0x8010_0000_0000_0000u64, // -MinNormal
        0x7FF0_0000_0000_0000u64, // +Inf
        0xFFF0_0000_0000_0000u64, // -Inf
        0x7FF8_0000_0000_0000u64, // +qNaN
        0xFFF8_0000_0000_0000u64, // -qNaN
        0x7FF0_0000_0000_0001u64, // +sNaN
        0xFFF0_0000_0000_0001u64, // -sNaN
        0x7FFF_FFFF_FFFF_FFFFu64, // +payload NaN
        0xFFFF_FFFF_FFFF_FFFFu64, // -payload NaN
        0x7FEF_FFFF_FFFF_FFFFu64, // Float64.Max
        0xFFEF_FFFF_FFFF_FFFFu64, // -Float64.Max
        // Exact 5e-7 rounding threshold neighbors
        0x3ea0c6f7a0b5ed8au64,
        0x3ea0c6f7a0b5ed8bu64,
        0x3ea0c6f7a0b5ed8cu64,
        0x3ea0c6f7a0b5ed8du64, // just below 5e-7 -> 0.000000
        0x3ea0c6f7a0b5ed8eu64, // just above 5e-7 -> 0.000001
        0x3ea0c6f7a0b5ed8fu64,
        0xbea0c6f7a0b5ed8du64, // -just below 5e-7 -> -0.000000
        0xbea0c6f7a0b5ed8eu64  // -just above 5e-7 -> -0.000001
    ]
    for (b in specialBits) {
        verifyFloat64(Float64.fromBits(b), "special")
    }

    // Explicit sanity assertions on key literals
    checkEq((0.0).toString(), "0.000000", "lit +0.0")
    checkEq((-0.0).toString(), "-0.000000", "lit -0.0")
    checkEq(Float64.NaN.toString(), "nan", "lit +NaN")
    checkEq((-Float64.NaN).toString(), "nan", "lit -NaN")
    checkEq(Float64.Inf.toString(), "inf", "lit +Inf")
    checkEq((-Float64.Inf).toString(), "-inf", "lit -Inf")
    checkEq((3.141592653589793).toString(), "3.141593", "lit pi")
    checkEq((-3.141592653589793).toString(), "-3.141593", "lit -pi")
    checkEq((0.9999996).toString(), "1.000000", "carry 0.9999996")
    checkEq((9.9999996).toString(), "10.000000", "carry 9.9999996")
    checkEq((999999999.9999996).toString(), "1000000000.000000", "carry 1e9")

    // 2. Exact round-half-to-even ties across multiple scales
    for (k in -256..=256) {
        verifyFloat64(Float64(k) / 128.0, "tie_128")
        verifyFloat64(Float64(k) / 256.0, "tie_256")
        verifyFloat64(Float64(k) / 64.0, "exact_64")
        verifyFloat64(Float64(k) / 1024.0, "frac_1024")
    }
    // Ties in Range B (exp = 1067, 1068, 1069..1074)
    let base44 = Float64.fromBits(UInt64(1067) << 52) // 2^44
    let base45 = Float64.fromBits(UInt64(1068) << 52) // 2^45
    for (k in 0..256) {
        verifyFloat64(base44 + Float64(k) / 256.0, "rangeB_44_pos")
        verifyFloat64(-(base44 + Float64(k) / 256.0), "rangeB_44_neg")
    }
    for (k in 0..128) {
        verifyFloat64(base45 + Float64(k) / 128.0, "rangeB_45_pos")
        verifyFloat64(-(base45 + Float64(k) / 128.0), "rangeB_45_neg")
    }

    // 3. Every exponent boundary across all 2048 biased exponents (min, max, mid mantissas)
    let mantissas: Array<UInt64> = [
        0x0000_0000_0000_0000u64,
        0x0000_0000_0000_0001u64,
        0x0000_0000_0000_0002u64,
        0x0008_0000_0000_0000u64,
        0x0008_0000_0000_0001u64,
        0x000F_FFFF_FFFF_FFFEu64,
        0x000F_FFFF_FFFF_FFFFu64
    ]
    for (e in 0..2048) {
        let eBits = UInt64(e) << 52
        for (m in mantissas) {
            verifyFloat64(Float64.fromBits(eBits | m), "exp_pos")
            verifyFloat64(Float64.fromBits(0x8000_0000_0000_0000u64 | eBits | m), "exp_neg")
        }
    }

    // 4. Dense differential sweep in critical exponents 1001..1090 + random full 64-bit patterns (60,000 values)
    var rng: UInt64 = 0x123456789ABCDEF0u64
    for (_ in 0..30000) {
        rng = nextSplitMix64(rng)
        let exp = 1001u64 + (rng % 90u64) // covers 1001..1090 densely
        rng = nextSplitMix64(rng)
        let signBit = (rng & 1u64) << 63
        let mant = (rng >> 12) & 0x000F_FFFF_FFFF_FFFFu64
        verifyFloat64(Float64.fromBits(signBit | (exp << 52) | mant), "dense_rng")
    }
    for (_ in 0..30000) {
        rng = nextSplitMix64(rng)
        verifyFloat64(Float64.fromBits(rng), "full_rng")
    }

    // 5. Exhaustive ALL 65,536 Float16 bit patterns!
    for (bits in 0..65536) {
        verifyFloat16(Float16.fromBits(UInt16(bits)))
    }

    // 6. Float32 boundary + 20,000 pseudo-random bit patterns
    let f32Special: Array<UInt32> = [
        0x0000_0000u32, 0x8000_0000u32, 0x0000_0001u32, 0x8000_0001u32,
        0x007F_FFFFu32, 0x0080_0000u32, 0x3F80_0000u32, 0xBF80_0000u32,
        0x7F7F_FFFFu32, 0xFF7F_FFFFu32, 0x7F80_0000u32, 0xFF80_0000u32,
        0x7FC0_0000u32, 0xFFC0_0000u32
    ]
    for (b in f32Special) {
        verifyFloat32(Float32.fromBits(b), "f32_special")
    }
    for (_ in 0..20000) {
        rng = nextSplitMix64(rng)
        verifyFloat32(Float32.fromBits(UInt32(rng & 0xFFFF_FFFFu64)), "f32_rng")
    }

    // 7. Float64/Float32/Float16.format() parity tests
    let fmtValues: Array<Float64> = [
        0.0, -0.0, 1.0, -1.0, 3.141592653589793, -3.141592653589793,
        0.0078125, -0.0234375, 123456789.123456, -123456789.123456,
        1e-9, -1e-9, 1e20, -1e20, 1e100, -1e100,
        Float64.Inf, -Float64.Inf, Float64.NaN, -Float64.NaN
    ]
    // Verify basic decimal/scientific/general formatters against CJ_FORMAT_Float64Formatter
    for (v in fmtValues) {
        if (!v.isNaN()) {
            checkEq(v.format(""), oracleFloat64ToString(v), "fmt empty")
            checkEq(v.format(".6"), oracleFloat64ToString(v), "fmt .6")
            checkEq(v.format("#.6"), oracleFloat64ToString(v), "fmt #.6")
            let isNeg = (v.toBits() >> 63) != 0u64
            let u = if (isNeg) { -v } else { v }
            let prefix = if (isNeg) { "-" } else { "" }
            checkEq(v.format(".0"), prefix + oracleFormatRaw(u, "%.0f"), "fmt .0")
            checkEq(v.format(".2"), prefix + oracleFormatRaw(u, "%.2f"), "fmt .2")
            checkEq(v.format(".9"), prefix + oracleFormatRaw(u, "%.9f"), "fmt .9")
            checkEq(v.format(".3e"), prefix + oracleFormatRaw(u, "%.3e"), "fmt .3e")
            checkEq(v.format(".4E"), prefix + oracleFormatRaw(u, "%.4E"), "fmt .4E")
            checkEq(v.format(".5g"), prefix + oracleFormatRaw(u, "%.5g"), "fmt .5g")
            checkEq(v.format(".6G"), prefix + oracleFormatRaw(u, "%.6G"), "fmt .6G")
        }
    }
    checkEq((1.5).format("+.2"), "+1.50", "fmt +.2")
    checkEq((-1.5).format("+.2"), "-1.50", "fmt -+.2")
    checkEq((1.5).format("08.2"), "00001.50", "fmt 08.2")
    checkEq((-1.5).format("08.2"), "-0001.50", "fmt -08.2")
    checkEq((1.5).format("8.2"), "    1.50", "fmt 8.2")
    checkEq((1.5).format("-8.2"), "1.50    ", "fmt -8.2")
    checkEq((-0.169075164).format("9.9"), "-0.169075164", "fmt nbody 9.9")
    checkEq((1.274224153).format("9.9"), "1.274224153", "fmt spectralnorm 9.9")
    checkEq(Float64.NaN.format(""), "nan", "fmt +NaN")
    checkEq(Float64.NaN.format("+"), "+nan", "fmt +NaN +")
    checkEq((-Float64.NaN).format(""), oracleFormatRaw(-Float64.NaN, "%.6f"), "fmt -NaN")
    checkEq(Float32(3.1415926f32).format(".3"), "3.142", "fmt f32 .3")
    checkEq(Float16(1.5f16).format("06.2"), "001.50", "fmt f16 06.2")
    checkEq(Float64.Inf.format("08.2"), "00000inf", "fmt Inf 08.2")
    checkEq((-Float64.Inf).format("08.2"), "-0000inf", "fmt -Inf 08.2")

    // Invalid format error tests
    checkThrowsIAE("fmt invalid dot", "Wrong format string '.' for 'float' type.", { => let _ = (1.0).format(".") })
    checkThrowsIAE("fmt invalid 00", "Wrong format string '00' for 'float' type.", { => let _ = (1.0).format("00") })
    checkThrowsIAE("fmt invalid tab", "Wrong format string '\\t' for 'float' type.", { => let _ = (1.0).format("\t") })
    checkThrowsIAE("fmt width > max", "Format width 100001 exceeds maximum allowed value 100000.", { => let _ = (1.0).format("100001.2") })
    checkThrowsIAE("fmt prec > max", "Format precision 351 exceeds maximum allowed value 350.", { => let _ = (1.0).format(".351") })
    // 19-digit width/precision overflow boundary tests (must throw IllegalArgumentException, NOT OverflowException)
    checkThrowsIAE("fmt 19-digit width", "The part of value convert failed.", { => let _ = (1.0).format("9999999999999999999") })
    checkThrowsIAE("fmt 19-digit width invalid suffix", "Wrong format string '9999999999999999999xyz' for 'float' type.", { => let _ = (1.0).format("9999999999999999999xyz") })
    checkThrowsIAE("fmt 19-digit prec", "The part of value convert failed.", { => let _ = (1.0).format(".9999999999999999999") })
    checkThrowsIAE("fmt 19-digit prec invalid suffix", "Wrong format string '.9999999999999999999xyz' for 'float' type.", { => let _ = (1.0).format(".9999999999999999999xyz") })
    // Float64.Max.format(".350") exceeds 512-byte buffer -> must match baseline IllegalMemoryException
    checksRun++
    try {
        let _ = Float64.Max.format(".350")
        println("FAIL [fmt Float64.Max .350]: expected IllegalMemoryException, but succeeded")
        failures++
    } catch (_: IllegalMemoryException) {
        // expected parity with baseline BUFFER_SIZE=512
    } catch (e: Exception) {
        println("FAIL [fmt Float64.Max .350]: unexpected exception ${e}")
        failures++
    }

    // 8. Multi-append StringBuilder stress across buffer growth
    let bigSb = StringBuilder()
    let refSb = StringBuilder()
    let seqVals: Array<Float64> = [
        0.0, -0.0, 1.25, -42.5, 0.000001, -0.0000004,
        123456789012.345678, 1.7592186e13, 4.5035996e15, 1e18, 1e25, -1e100,
        Float64.Inf, -Float64.Inf, Float64.NaN
    ]
    for (v in seqVals) {
        bigSb.append(v)
        bigSb.append(',')
        refSb.append(oracleFloat64ToString(v))
        refSb.append(',')
    }
    checkEq(bigSb.toString(), refSb.toString(), "multi-append StringBuilder")

    println("test_float_tostring_w5: checks=${checksRun}, failures=${failures}")
    if (failures > 0) {
        return 1
    }
    return 0
}
