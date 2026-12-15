/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

import std.random.*
import std.sort.*

// Independent reference MT19937-64 implementing the exact baseline algorithm.
class RefMt19937 {
    private static const N: Int64 = 0x138
    private static const M: Int64 = 0x9C
    private static const MATRIX: UInt64 = 0xB5026F5AA96619E9
    private static const UPPER_MASK: UInt64 = 0xffffffff80000000
    private static const LOWER_MASK: UInt64 = 0x7fffffff
    private static const MAX_MASK: UInt64 = 0xffffffffffffffff
    private static const TEMPERING_MASK_A: UInt64 = 0x5555555555555555
    private static const TEMPERING_MASK_B: UInt64 = 0x71D67FFFEDA60000
    private static const TEMPERING_MASK_C: UInt64 = 0xFFF7EEE000000000

    private var mt: Array<UInt64>
    private var mti: Int64

    @OverflowWrapping
    public init(seed: UInt64) {
        mt = Array<UInt64>(N, repeat: 0u64)
        mt[0] = seed
        var i: Int64 = 1
        while (i < N) {
            mt[i] = UInt64(6364136223846793005) * (mt[i - 1] ^ (mt[i - 1] >> 62)) + UInt64(i)
            i++
        }
        mti = N
    }

    @OverflowWrapping
    public func nextBits(bits: UInt64): UInt64 {
        if (mti >= N) {
            var kk: Int64 = 0
            while (kk < N) {
                let y = (mt[kk] & UPPER_MASK) | (mt[(kk + 1) % N] & LOWER_MASK)
                if (y % 2 == 0) {
                    mt[kk] = mt[(kk + M) % N] ^ (y >> 1)
                } else {
                    mt[kk] = mt[(kk + M) % N] ^ (y >> 1) ^ MATRIX
                }
                kk++
            }
            mti = 0
        }
        var yy = mt[mti]
        mti++
        yy ^= (yy >> 29) & TEMPERING_MASK_A
        yy ^= (yy << 17) & TEMPERING_MASK_B
        yy ^= (yy << 37) & TEMPERING_MASK_C
        yy ^= (yy >> 43)
        return yy & (MAX_MASK >> (64 - bits))
    }
}

@OverflowWrapping
func mixDigest(h: UInt64, v: UInt64): UInt64 {
    return (h ^ v) * 0x100000001b3u64
}

func fail(msg: String): Nothing {
    throw Exception("TEST_FAIL: ${msg}")
}

@OverflowWrapping
func testRandomExactParity(): UInt64 {
    let seeds: Array<UInt64> = [0u64, 1u64, 42u64, 49734321u64, 0x123456789ABCDEF0u64, UInt64.Max]
    var digest: UInt64 = 0xcbf29ce484222325u64

    for (seed in seeds) {
        // 1. 10,500 consecutive nextUInt64 / nextInt64 calls (33+ twist boundaries)
        let r1 = Random(seed)
        let ref1 = RefMt19937(seed)
        for (i in 0..10500) {
            let gotU = r1.nextUInt64()
            let expU = ref1.nextBits(64)
            if (gotU != expU) {
                fail("nextUInt64 mismatch seed=${seed} step=${i}: got=${gotU} exp=${expU}")
            }
            digest = mixDigest(digest, gotU)

            let gotI = r1.nextInt64()
            let expI = Int64(ref1.nextBits(64))
            if (gotI != expI) {
                fail("nextInt64 mismatch seed=${seed} step=${i}: got=${gotI} exp=${expI}")
            }
            digest = mixDigest(digest, UInt64(gotI))
        }

        // 2. All bit widths 1..64 across multiple twist boundaries (64 * 16 = 1024 calls)
        let r2 = Random(seed)
        let ref2 = RefMt19937(seed)
        for (round in 0..16) {
            for (b in 1u64..=64u64) {
                let got = r2.nextBits(b)
                let exp = ref2.nextBits(b)
                if (got != exp) {
                    fail("nextBits(${b}) mismatch seed=${seed} round=${round}: got=${got} exp=${exp}")
                }
                digest = mixDigest(digest, got)
            }
        }

        // 3. Mixed typed methods across twist boundaries
        let r3 = Random(seed)
        let ref3 = RefMt19937(seed)
        for (i in 0..400) {
            if (r3.nextBool() != (ref3.nextBits(1) != 0)) {
                fail("nextBool mismatch seed=${seed} i=${i}")
            }
            let u8 = r3.nextUInt8()
            if (u8 != UInt8(ref3.nextBits(8))) {
                fail("nextUInt8 mismatch seed=${seed} i=${i}")
            }
            let i8 = r3.nextInt8()
            if (i8 != Int8(ref3.nextBits(8))) {
                fail("nextInt8 mismatch seed=${seed} i=${i}")
            }
            let u16 = r3.nextUInt16()
            if (u16 != UInt16(ref3.nextBits(16))) {
                fail("nextUInt16 mismatch seed=${seed} i=${i}")
            }
            let i16 = r3.nextInt16()
            if (i16 != Int16(ref3.nextBits(16))) {
                fail("nextInt16 mismatch seed=${seed} i=${i}")
            }
            let u32 = r3.nextUInt32()
            if (u32 != UInt32(ref3.nextBits(32))) {
                fail("nextUInt32 mismatch seed=${seed} i=${i}")
            }
            let i32 = r3.nextInt32()
            if (i32 != Int32(ref3.nextBits(32))) {
                fail("nextInt32 mismatch seed=${seed} i=${i}")
            }
            let f16 = r3.nextFloat16()
            let expF16 = Float16(Float64(ref3.nextBits(11)) / Float64(1 << 11))
            if (f16.toBits() != expF16.toBits()) {
                fail("nextFloat16 mismatch seed=${seed} i=${i}")
            }
            let f32 = r3.nextFloat32()
            let expF32 = Float32(Float64(ref3.nextBits(24)) / Float64(1 << 24))
            if (f32.toBits() != expF32.toBits()) {
                fail("nextFloat32 mismatch seed=${seed} i=${i}")
            }
            let f64 = r3.nextFloat64()
            let expF64 = Float64(ref3.nextBits(53)) / Float64(1 << 53)
            if (f64.toBits() != expF64.toBits()) {
                fail("nextFloat64 mismatch seed=${seed} i=${i}")
            }
            digest = mixDigest(digest, f64.toBits() ^ UInt64(u32) ^ UInt64(u8))
        }

        // 4. Gaussian & bounded range digest (cross-checked against sdk_w6 stdout)
        let r4 = Random(seed)
        for (_ in 0..100) {
            digest = mixDigest(digest, r4.nextGaussianFloat64().toBits())
            digest = mixDigest(digest, UInt64(r4.nextInt64(1000000)))
            digest = mixDigest(digest, r4.nextUInt64(1000000u64))
        }
    }

    // 5. Argument validation exceptions
    let rErr = Random(1u64)
    var threw0 = false
    try {
        let _ = rErr.nextBits(0)
    } catch (_: IllegalArgumentException) {
        threw0 = true
    }
    if (!threw0) { fail("nextBits(0) did not throw IllegalArgumentException") }

    var threw65 = false
    try {
        let _ = rErr.nextBits(65)
    } catch (_: IllegalArgumentException) {
        threw65 = true
    }
    if (!threw65) { fail("nextBits(65) did not throw IllegalArgumentException") }

    return digest
}

@OverflowWrapping
func multisetHashInt64(arr: Array<Int64>): (UInt64, UInt64) {
    var s: UInt64 = 0u64
    var x: UInt64 = 0u64
    for (v in arr) {
        let u = UInt64(v)
        let m = (u ^ (u >> 30)) * 0xbf58476d1ce4e5b9u64
        s += m
        x ^= m
    }
    return (s, x)
}

func checkSortedInt64(arr: Array<Int64>, descending: Bool, label: String): Unit {
    for (i in 1..arr.size) {
        if (descending) {
            if (arr[i - 1] < arr[i]) {
                fail("${label}: desc order broken at ${i}: ${arr[i - 1]} < ${arr[i]}")
            }
        } else {
            if (arr[i - 1] > arr[i]) {
                fail("${label}: asc order broken at ${i}: ${arr[i - 1]} > ${arr[i]}")
            }
        }
    }
}

func makePatternInt64(n: Int64, pat: Int64, rng: Random): Array<Int64> {
    let arr = Array<Int64>(n, repeat: 0)
    if (pat == 0) {
        for (i in 0..n) { arr[i] = rng.nextInt64() }
    } else if (pat == 1) {
        for (i in 0..n) { arr[i] = 42 }
    } else if (pat == 2) {
        for (i in 0..n) { arr[i] = i }
    } else if (pat == 3) {
        for (i in 0..n) { arr[i] = n - i }
    } else if (pat == 4) {
        let half = n >> 1
        for (i in 0..n) { arr[i] = if (i < half) { i } else { n - i } }
    } else if (pat == 5) {
        for (i in 0..n) { arr[i] = rng.nextInt64(5) }
    } else if (pat == 6) {
        // Adversarial median-of-3 killer
        let half = n >> 1
        for (i in 0..n) {
            if ((i & 1) == 0) {
                arr[i] = i >> 1
            } else {
                arr[i] = half + (i >> 1)
            }
        }
    } else {
        for (i in 0..n) { arr[i] = (i * 17) % 13 - 6 }
    }
    return arr
}

@OverflowWrapping
func testSortInt64Exhaustive(): UInt64 {
    let rng = Random(20261215u64)
    var digest: UInt64 = 0x811c9dc5u64

    // All sizes 0..=100, plus larger sizes
    let sizes = Array<Int64>(105, { idx =>
        if (idx <= 100) { idx }
        else if (idx == 101) { 128 }
        else if (idx == 102) { 256 }
        else if (idx == 103) { 1024 }
        else { 65536 }
    })

    for (n in sizes) {
        let maxPat = if (n > 1024) { 3 } else { 8 }
        for (pat in 0..maxPat) {
            for (desc in [false, true]) {
                let arr = makePatternInt64(n, pat, rng)
                let before = multisetHashInt64(arr)
                sort(arr, stable: false, descending: desc)
                checkSortedInt64(arr, desc, "Int64 n=${n} pat=${pat} desc=${desc}")
                let after = multisetHashInt64(arr)
                if (before[0] != after[0] || before[1] != after[1]) {
                    fail("Int64 multiset corrupted n=${n} pat=${pat} desc=${desc}")
                }
                if (n > 0) {
                    digest = mixDigest(digest, UInt64(arr[0]) ^ UInt64(arr[n - 1]))
                }
            }
        }
    }

    // Slice isolation tests: prefix & suffix around slice must stay untouched
    for (n in [0, 1, 2, 3, 4, 5, 6, 15, 16, 17, 24, 25, 31, 32, 33, 64, 129, 256]) {
        for (desc in [false, true]) {
            let pad = 7
            let full = Array<Int64>(n + 2 * pad, repeat: 0)
            for (i in 0..pad) { full[i] = -999999 - i }
            for (i in 0..n) { full[pad + i] = rng.nextInt64() }
            for (i in 0..pad) { full[pad + n + i] = 888888 + i }
            let slice = full[pad..(pad + n)]
            let before = multisetHashInt64(slice)
            sort(slice, stable: false, descending: desc)
            checkSortedInt64(slice, desc, "Slice n=${n} desc=${desc}")
            let after = multisetHashInt64(slice)
            if (before[0] != after[0] || before[1] != after[1]) {
                fail("Slice multiset corrupted n=${n} desc=${desc}")
            }
            for (i in 0..pad) {
                if (full[i] != -999999 - i) { fail("Slice clobbered left guard at ${i}") }
                if (full[pad + n + i] != 888888 + i) { fail("Slice clobbered right guard at ${i}") }
            }
        }
    }

    return digest
}

@OverflowWrapping
func testSortAllPrimitives(): UInt64 {
    let rng = Random(99887766u64)
    var digest: UInt64 = 0x12345678u64
    let sizes: Array<Int64> = [0, 1, 2, 3, 4, 5, 6, 7, 8, 15, 16, 17, 23, 24, 25, 31, 32, 33, 47, 48, 63, 64, 65, 100, 256, 1024]

    for (n in sizes) {
        for (desc in [false, true]) {
            for (stab in [false, true]) {
                // UInt64
                let aU64 = Array<UInt64>(n, { _ => rng.nextUInt64() })
                var sumU64: UInt64 = 0u64
                for (v in aU64) { sumU64 += v }
                sort(aU64, stable: stab, descending: desc)
                var sumU64After: UInt64 = 0u64
                for (i in 0..n) {
                    sumU64After += aU64[i]
                    if (i > 0 && ((desc && aU64[i - 1] < aU64[i]) || (!desc && aU64[i - 1] > aU64[i]))) {
                        fail("UInt64 order broken n=${n} desc=${desc} stab=${stab}")
                    }
                }
                if (sumU64 != sumU64After) { fail("UInt64 sum mismatch n=${n}") }

                // Int32
                let aI32 = Array<Int32>(n, { _ => rng.nextInt32() })
                var sumI32: Int64 = 0
                for (v in aI32) { sumI32 += Int64(v) }
                sort(aI32, stable: stab, descending: desc)
                var sumI32After: Int64 = 0
                for (i in 0..n) {
                    sumI32After += Int64(aI32[i])
                    if (i > 0 && ((desc && aI32[i - 1] < aI32[i]) || (!desc && aI32[i - 1] > aI32[i]))) {
                        fail("Int32 order broken n=${n} desc=${desc} stab=${stab}")
                    }
                }
                if (sumI32 != sumI32After) { fail("Int32 sum mismatch n=${n}") }

                // UInt32
                let aU32 = Array<UInt32>(n, { _ => rng.nextUInt32() })
                var sumU32: UInt64 = 0u64
                for (v in aU32) { sumU32 += UInt64(v) }
                sort(aU32, stable: stab, descending: desc)
                var sumU32After: UInt64 = 0u64
                for (i in 0..n) {
                    sumU32After += UInt64(aU32[i])
                    if (i > 0 && ((desc && aU32[i - 1] < aU32[i]) || (!desc && aU32[i - 1] > aU32[i]))) {
                        fail("UInt32 order broken n=${n} desc=${desc} stab=${stab}")
                    }
                }
                if (sumU32 != sumU32After) { fail("UInt32 sum mismatch n=${n}") }

                // Int16
                let aI16 = Array<Int16>(n, { _ => rng.nextInt16() })
                var sumI16: Int64 = 0
                for (v in aI16) { sumI16 += Int64(v) }
                sort(aI16, stable: stab, descending: desc)
                var sumI16After: Int64 = 0
                for (i in 0..n) {
                    sumI16After += Int64(aI16[i])
                    if (i > 0 && ((desc && aI16[i - 1] < aI16[i]) || (!desc && aI16[i - 1] > aI16[i]))) {
                        fail("Int16 order broken n=${n} desc=${desc} stab=${stab}")
                    }
                }
                if (sumI16 != sumI16After) { fail("Int16 sum mismatch n=${n}") }

                // Int8
                let aI8 = Array<Int8>(n, { _ => rng.nextInt8() })
                var sumI8: Int64 = 0
                for (v in aI8) { sumI8 += Int64(v) }
                sort(aI8, stable: stab, descending: desc)
                var sumI8After: Int64 = 0
                for (i in 0..n) {
                    sumI8After += Int64(aI8[i])
                    if (i > 0 && ((desc && aI8[i - 1] < aI8[i]) || (!desc && aI8[i - 1] > aI8[i]))) {
                        fail("Int8 order broken n=${n} desc=${desc} stab=${stab}")
                    }
                }
                if (sumI8 != sumI8After) { fail("Int8 sum mismatch n=${n}") }

                // Float64 (normal values)
                let aF64 = Array<Float64>(n, { _ => rng.nextFloat64() * 2000.0 - 1000.0 })
                sort(aF64, stable: stab, descending: desc)
                for (i in 1..n) {
                    if ((desc && aF64[i - 1] < aF64[i]) || (!desc && aF64[i - 1] > aF64[i])) {
                        fail("Float64 order broken n=${n} desc=${desc} stab=${stab}")
                    }
                }

                // Float32 (normal values)
                let aF32 = Array<Float32>(n, { _ => rng.nextFloat32() * 2000.0f32 - 1000.0f32 })
                sort(aF32, stable: stab, descending: desc)
                for (i in 1..n) {
                    if ((desc && aF32[i - 1] < aF32[i]) || (!desc && aF32[i - 1] > aF32[i])) {
                        fail("Float32 order broken n=${n} desc=${desc} stab=${stab}")
                    }
                }

                if (n > 0) {
                    digest = mixDigest(digest, aU64[0] ^ aF64[n - 1].toBits())
                }
            }
        }
    }

    // Float64 / Float32 NaN, +-0.0, +-Inf checks
    for (desc in [false, true]) {
        for (stab in [false, true]) {
            let f64Edge: Array<Float64> = [
                Float64.NaN, -0.0, 0.0, -1.0, 1.0, Float64.Inf, -Float64.Inf,
                Float64.NaN, 3.5, -3.5, 0.0, -0.0, 100.0, -100.0, 0.25, -0.25,
                Float64.NaN, 42.0, -42.0, 7.0
            ]
            sort(f64Edge, stable: stab, descending: desc)
            var nanCount = 0
            for (v in f64Edge) { if (v.isNaN()) { nanCount++ } }
            if (nanCount != 3) { fail("Float64 NaN count lost: ${nanCount}") }
            for (i in 1..f64Edge.size) {
                let cmp = f64Edge[i - 1].compare(f64Edge[i])
                if (desc) {
                    if (cmp == Ordering.LT) { fail("Float64 NaN/edge desc order broken at ${i}") }
                } else {
                    if (cmp == Ordering.GT) { fail("Float64 NaN/edge asc order broken at ${i}") }
                }
                digest = mixDigest(digest, f64Edge[i].toBits())
            }

            let f32Edge: Array<Float32> = [
                Float32.NaN, -0.0f32, 0.0f32, -1.0f32, 1.0f32, Float32.Inf, -Float32.Inf,
                Float32.NaN, 2.5f32, -2.5f32, 0.0f32, -0.0f32
            ]
            sort(f32Edge, stable: stab, descending: desc)
            var nanCount32 = 0
            for (v in f32Edge) { if (v.isNaN()) { nanCount32++ } }
            if (nanCount32 != 2) { fail("Float32 NaN count lost: ${nanCount32}") }
            for (i in 1..f32Edge.size) {
                let cmp = f32Edge[i - 1].compare(f32Edge[i])
                if (desc) {
                    if (cmp == Ordering.LT) { fail("Float32 NaN/edge desc order broken at ${i}") }
                } else {
                    if (cmp == Ordering.GT) { fail("Float32 NaN/edge asc order broken at ${i}") }
                }
            }
        }
    }

    return digest
}

main(): Unit {
    let d1 = testRandomExactParity()
    let d2 = testSortInt64Exhaustive()
    let d3 = testSortAllPrimitives()
    println("PASS random_digest=${d1} sort_i64_digest=${d2} sort_prim_digest=${d3}")
}
