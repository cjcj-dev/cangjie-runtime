/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

package std.core

/**
 * This file introduces 'ToString' interface, which has a 'toString' function declaration.
 * 'toString' function is used to provide string representation for various types.
 * For primitive types, we provide standard toString implementation. For composite types
 * or user-defined types, they have to to implement toString function by themselves.
 */
public interface ToString {
    func toString(): String

    /**
     * Returns a String @local! bound to the caller's region.
     * Default implementation throws; concrete types bound to `local!`
     * (e.g. via `append<T>(this @local!, v: T @local?)`) should override
     * this to return a real `local!` String.
     */
    @When[local_mode_api == "on"]
    func toString(this @local?): String @local! {
        throw UnimplementedException("Current Type does not implement 'toString' method for its @local? instance")
    }
}

// Complete the byte range and the negative two-digit range with immutable
// triples. Slices of these constants require no per-conversion storage.
const BYTE_TRIPLES: String = "100101102103104105106107108109110111112113114115116117118119120121122123124125126127128129" +
    "130131132133134135136137138139140141142143144145146147148149150151152153154155156157158159" +
    "160161162163164165166167168169170171172173174175176177178179180181182183184185186187188189" +
    "190191192193194195196197198199200201202203204205206207208209210211212213214215216217218219" +
    "220221222223224225226227228229230231232233234235236237238239240241242243244245246247248249" +
    "250251252253254255"
const NEGATIVE_TRIPLES: String = "-99-98-97-96-95-94-93-92-91-90-89-88-87-86-85-84-83-82-81-80-79-78-77-76-75-74-73-72-71-70" +
    "-69-68-67-66-65-64-63-62-61-60-59-58-57-56-55-54-53-52-51-50-49-48-47-46-45-44-43-42-41-40" +
    "-39-38-37-36-35-34-33-32-31-30-29-28-27-26-25-24-23-22-21-20-19-18-17-16-15-14-13-12-11-10"

@Frozen
@OverflowWrapping
func smallUnsignedString(n: UInt32): String {
    if (n < 10u32) {
        return String(DIGITS100_STR.myData, DIGITS100_STR.start + n * 2u32 + 1u32, 1u32)
    }
    if (n < 100u32) {
        return String(DIGITS100_STR.myData, DIGITS100_STR.start + n * 2u32, 2u32)
    }
    return String(BYTE_TRIPLES.myData, BYTE_TRIPLES.start + (n - 100u32) * 3u32, 3u32)
}

@Frozen
@OverflowWrapping
func smallNegativeString(magnitude: UInt32): String {
    if (magnitude < 10u32) {
        return String(NEG_DIGITS10_STR.myData, NEG_DIGITS10_STR.start + magnitude * 2u32, 2u32)
    }
    return String(NEGATIVE_TRIPLES.myData, NEGATIVE_TRIPLES.start + (99u32 - magnitude) * 3u32, 3u32)
}

extend Int64 <: ToString {
    @Frozen
    @OverflowWrapping
    public func toString(): String {
        if (this >= 0) {
            if (this < 256) { return smallUnsignedString(UInt32(this)) }
            let unum = UInt64(this)
            let numLen = calcNumLen(unum)
            let raw = rawArrayAllocate<UInt8>(numLen)
            writeDigits64(unum, numLen, raw)
            return String(raw, 0u32, UInt32(numLen))
        } else {
            if (this > -100) { return smallNegativeString(UInt32(-this)) }
            let unum = UInt64(-this)
            let numLen = 1 + calcNumLen(unum)
            let raw = rawArrayAllocate<UInt8>(numLen)
            arraySetUnchecked(raw, 0, b'-')
            writeDigits64(unum, numLen, raw)
            return String(raw, 0u32, UInt32(numLen))
        }
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave func toString(this @local?): String @local! {
        if (this < 0) {
            let unum = UInt64(-this)
            let numLen = 1 + calcNumLen(unum)
            let raw = rawArrayAllocate2<UInt8>(numLen)
            arraySetUnchecked(raw, 0, b'-')
            writeDigits64Local(unum, numLen, raw)
            String(raw, 0u32, UInt32(numLen))
        } else {
            let unum = UInt64(this)
            let numLen = calcNumLen(unum)
            let raw = rawArrayAllocate2<UInt8>(numLen)
            writeDigits64Local(unum, numLen, raw)
            String(raw, 0u32, UInt32(numLen))
        }
    }
}

extend IntNative <: ToString {
    @Frozen
    @OverflowWrapping
    public func toString(): String {
        return Int64(this).toString()
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave func toString(this @local?): String @local! {
        Int64(this).toString()
    }
}

extend Int32 <: ToString {
    @Frozen
    @OverflowWrapping
    public func toString(): String {
        if (this >= 0i32) {
            if (this < 256) { return smallUnsignedString(UInt32(this)) }
            let unum = UInt32(this)
            let numLen = calcNumLen32(unum)
            let raw = rawArrayAllocate<UInt8>(numLen)
            writeDigits32(unum, numLen, raw)
            return String(raw, 0u32, UInt32(numLen))
        } else {
            if (this > -100) { return smallNegativeString(UInt32(-this)) }
            let unum = UInt32(-this)
            let numLen = 1 + calcNumLen32(unum)
            let raw = rawArrayAllocate<UInt8>(numLen)
            arraySetUnchecked(raw, 0, b'-')
            writeDigits32(unum, numLen, raw)
            return String(raw, 0u32, UInt32(numLen))
        }
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave func toString(this @local?): String @local! {
        if (this < 0i32) {
            let unum = UInt32(-this)
            let numLen = 1 + calcNumLen32(unum)
            let raw = rawArrayAllocate2<UInt8>(numLen)
            arraySetUnchecked(raw, 0, b'-')
            writeDigits32Local(unum, numLen, raw)
            String(raw, 0u32, UInt32(numLen))
        } else {
            let unum = UInt32(this)
            let numLen = calcNumLen32(unum)
            let raw = rawArrayAllocate2<UInt8>(numLen)
            writeDigits32Local(unum, numLen, raw)
            String(raw, 0u32, UInt32(numLen))
        }
    }
}

extend Int16 <: ToString {
    @Frozen
    public func toString(): String {
        return Int32(this).toString()
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave func toString(this @local?): String @local! {
        Int32(this).toString()
    }
}

extend Int8 <: ToString {
    @Frozen
    public func toString(): String {
        return Int32(this).toString()
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave func toString(this @local?): String @local! {
        Int32(this).toString()
    }
}

extend UInt64 <: ToString {
    @Frozen
    @OverflowWrapping
    public func toString(): String {
        if (this < 256) { return smallUnsignedString(UInt32(this)) }
        let numLen = calcNumLen(this)
        let raw = rawArrayAllocate<UInt8>(numLen)
        writeDigits64(this, numLen, raw)
        return String(raw, 0u32, UInt32(numLen))
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave func toString(this @local?): String @local! {
        let numLen = calcNumLen(this)
        let raw = rawArrayAllocate2<UInt8>(numLen)
        writeDigits64Local(this, numLen, raw)
        String(raw, 0u32, UInt32(numLen))
    }
}

extend UIntNative <: ToString {
    @Frozen
    @OverflowWrapping
    public func toString(): String {
        return UInt64(this).toString()
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave func toString(this @local?): String @local! {
        UInt64(this).toString()
    }
}

extend UInt32 <: ToString {
    @Frozen
    @OverflowWrapping
    public func toString(): String {
        if (this < 256) { return smallUnsignedString(UInt32(this)) }
        let numLen = calcNumLen32(this)
        let raw = rawArrayAllocate<UInt8>(numLen)
        writeDigits32(this, numLen, raw)
        return String(raw, 0u32, UInt32(numLen))
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave func toString(this @local?): String @local! {
        let numLen = calcNumLen32(this)
        let raw = rawArrayAllocate2<UInt8>(numLen)
        writeDigits32Local(this, numLen, raw)
        String(raw, 0u32, UInt32(numLen))
    }
}

extend UInt16 <: ToString {
    @Frozen
    public func toString(): String {
        return UInt32(this).toString()
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave func toString(this @local?): String @local! {
        UInt32(this).toString()
    }
}

extend UInt8 <: ToString {
    @Frozen
    public func toString(): String {
        return UInt32(this).toString()
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave func toString(this @local?): String @local! {
        UInt32(this).toString()
    }
}

extend Float64 <: ToString {
    @Frozen
    @OverflowWrapping
    public func toString(): String {
        let bits = bitCast<Float64, UInt64>(this)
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
            let totalLen = (if (sign) { 1 } else { 0 }) + intLen + 7
            let raw = rawArrayAllocate<UInt8>(totalLen)
            writeFloat64Fixed6(sign, intPart, fracPart, raw, 0, intLen)
            return String(raw, 0u32, UInt32(totalLen))
        }
        if (exp < 1002) {
            return if (sign) { "-0.000000" } else { "0.000000" }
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
            if (q == 0u64) {
                return if (sign) { "-0.000000" } else { "0.000000" }
            }
            let totalLen = (if (sign) { 1 } else { 0 }) + 8
            let raw = rawArrayAllocate<UInt8>(totalLen)
            writeFloat64Fixed6(sign, 0u64, UInt32(q), raw, 0, 1)
            return String(raw, 0u32, UInt32(totalLen))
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
            let totalLen = (if (sign) { 1 } else { 0 }) + intLen + 7
            let raw = rawArrayAllocate<UInt8>(totalLen)
            writeFloat64Fixed6(sign, intPart, fracPart, raw, 0, intLen)
            return String(raw, 0u32, UInt32(totalLen))
        }
        if (exp == 0x7FF) {
            if ((bits & 0x000F_FFFF_FFFF_FFFFu64) != 0u64) {
                return "nan"
            }
            return if (sign) { "-inf" } else { "inf" }
        }
        return formatLargeFloat64ToString(this)
    }

    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave func toString(this @local?): String @local! {
        let bits = bitCast<Float64, UInt64>(this)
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
            let totalLen = (if (sign) { 1 } else { 0 }) + intLen + 7
            let raw = rawArrayAllocate2<UInt8>(totalLen)
            writeFloat64Fixed6Local(sign, intPart, fracPart, raw, 0, intLen)
            return String(raw, 0u32, UInt32(totalLen))
        }
        if (exp < 1002) {
            return if (sign) { "-0.000000" } else { "0.000000" }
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
            if (q == 0u64) {
                return if (sign) { "-0.000000" } else { "0.000000" }
            }
            let totalLen = (if (sign) { 1 } else { 0 }) + 8
            let raw = rawArrayAllocate2<UInt8>(totalLen)
            writeFloat64Fixed6Local(sign, 0u64, UInt32(q), raw, 0, 1)
            return String(raw, 0u32, UInt32(totalLen))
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
            let totalLen = (if (sign) { 1 } else { 0 }) + intLen + 7
            let raw = rawArrayAllocate2<UInt8>(totalLen)
            writeFloat64Fixed6Local(sign, intPart, fracPart, raw, 0, intLen)
            return String(raw, 0u32, UInt32(totalLen))
        }
        if (exp == 0x7FF) {
            if ((bits & 0x000F_FFFF_FFFF_FFFFu64) != 0u64) {
                return "nan"
            }
            return if (sign) { "-inf" } else { "inf" }
        }
        return formatLargeFloat64ToStringLocal(this)
    }
}

extend Float32 <: ToString {
    @Frozen
    public func toString(): String {
        return Float64(this).toString()
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave func toString(this @local?): String @local! {
        Float64(this).toString()
    }
}

extend Float16 <: ToString {
    @Frozen
    public func toString(): String {
        return Float64(this).toString()
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave func toString(this @local?): String @local! {
        Float64(this).toString()
    }
}

extend Bool <: ToString {
    public func toString(): String {
        return if (this) {
            "true"
        } else {
            "false"
        }
    }
    @When[local_mode_api == "on"]
    public exclave func toString(this @local?): String @local! {
        if (this) {
            "true"
        } else {
            "false"
        }
    }
}

extend Rune <: ToString {
    public func toString(): String {
        return String([this])
    }
    @When[local_mode_api == "on"]
    public exclave func toString(this @local?): String @local! {
        let m: Array<Rune> @local! = [this]
        return String(m)
    }
}

extend Unit <: ToString {
    public func toString(): String {
        return "()"
    }
    @When[local_mode_api == "on"]
    public exclave func toString(this @local?): String @local! {
        "()"
    }
}
