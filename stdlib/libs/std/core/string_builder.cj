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
 * This file defines StringBuilder.
 */
package std.core

const DIGITS100_STR: String = "00010203040506070809101112131415161718192021222324252627282930313233343536373839404142434445464748495051525354555657585960616263646566676869707172737475767778798081828384858687888990919293949596979899"
const NEG_DIGITS10_STR: String = "-0-1-2-3-4-5-6-7-8-9"

public class StringBuilder <: ToString {
    private var data: Array<UInt8>
    private var endIndex: Int64

    /* defines the buffer defaultCapacity */
    private static const defaultCapacity: Int64 = 32

    /**
     * Constructors
     */
    @Frozen
    public init() {
        this.data = Array<UInt8>(rawArrayAllocate<UInt8>(defaultCapacity), 0, defaultCapacity)
        this.endIndex = 0
    }

    // The buffer data stays heap-allocated: a plain field cannot hold an @local! array (type mismatch),
    // and the instance may outlive the region, so a local buffer would dangle.
    @When[local_mode_api == "on"]
    public exclave init(this @local!) {
        this.data = Array<UInt8>(defaultCapacity, repeat: 0)
        this.endIndex = 0
    }

    @Frozen
    public init(str: String) {
        let capacity = str.size + defaultCapacity
        this.data = Array<UInt8>(rawArrayAllocate<UInt8>(capacity), 0, capacity)
        unsafe { str.rawData().copyTo(this.data, 0, 0, str.size) }
        this.endIndex = str.size
    }

    @Frozen
    public init(r: Rune, n: Int64) {
        if (n < 0) {
            throw IllegalArgumentException("Invalid argument 'n': must be non-negative, got ${n}.")
        }
        let width = Rune.utf8Size(r)
        let size = width * n
        let capacity = size + defaultCapacity
        let bytes = rawArrayAllocate<UInt8>(capacity)
        if (n > 0) {
            Rune.writeUtf8Unchecked(UInt32(r), bytes, 0)
            repeatUtf8Prefix(bytes, width, size)
        }
        this.data = Array<UInt8>(bytes, 0, capacity)
        this.endIndex = size
    }

    @Frozen
    public init(value: Array<Rune>) {
        if (value.size == 0) {
            this.data = Array<UInt8>(defaultCapacity, repeat: 0)
            this.endIndex = 0
        } else {
            var temp = RunesToUtf8Bytes.getBytes(value)
            let capacity = temp.size + defaultCapacity
            this.data = Array<UInt8>(capacity, repeat: 0)
            unsafe { temp.copyTo(this.data, 0, 0, temp.size) }
            this.endIndex = temp.size
        }
    }

    @Frozen
    public init(capacity: Int64) {
        if (capacity <= 0) {
            throw IllegalArgumentException("The capacity should be positive.")
        }
        this.data = Array<UInt8>(rawArrayAllocate<UInt8>(capacity), 0, capacity)
        this.endIndex = 0
    }

    @When[local_mode_api == "on"]
    public exclave init(this @local!, capacity: Int64) {
        if (capacity <= 0) {
            throw IllegalArgumentException("The capacity should be positive.")
        }
        this.data = Array<UInt8>(capacity, repeat: 0)
        this.endIndex = 0
    }

    /**
     * Get UTF-8 code unit size.
     */
    @Frozen
    public prop size: Int64 {
        get() {
            return this.endIndex
        }
    }

    /**
     * Get capacity of this instance.
     */
    @Frozen
    public prop capacity: Int64 {
        get() {
            return this.data.size
        }
    }

    /**
     * Return a String managed by StringBuilder.
     *
     * @return a String managed by StringBuilder.
     */
    @Frozen
    public func toString(): String {
        if (endIndex > Int64(UInt32.Max)) {
            throw IllegalArgumentException("String size '${endIndex}' exceeds maximum allowed size '${UInt32.Max}'.")
        }
        // The builder owns a zero-based array. Appends only write beyond
        // this snapshot, and reset and growth replace the backing storage.
        return String(data.rawptr, 0u32, UInt32(endIndex))
    }

    @When[local_mode_api == "on"]
    public exclave func toString(this @local?): String @local! {
        let itemData: Array<UInt8> @local! = Array<UInt8>(this.endIndex, repeat: 0)
        this.data.copyTo(itemData, 0, 0, this.endIndex)
        String(itemData)
    }

    @When[local_mode_api == "on"]
    internal exclave func toStringLocal(this @local!): String @local! {
        let itemData: Array<UInt8> @local! = Array<UInt8>(this.endIndex, repeat: 0)
        this.data.copyTo(itemData, 0, 0, this.endIndex)
        String(itemData)
    }

    /**
     * @throws IllegalMemoryException if there are some system errors.
     */
    @Frozen
    public func reset(capacity!: Option<Int64> = None): Unit {
        let newCapacity = if (let Some(v) <- capacity) {
            if (v <= 0) {
                throw IllegalArgumentException("Invalid argument 'capacity': must be positive, got ${capacity}.")
            }
            v
        } else {
            defaultCapacity
        }
        this.data = Array<UInt8>(rawArrayAllocate<UInt8>(newCapacity), 0, newCapacity)
        this.endIndex = 0
    }

    @OverflowWrapping
    @Frozen
    public func append(r: Rune): Unit {
        let byte = UInt32(r)
        if (byte <= UTF8_1_MAX) {
            this.grow(1)
            arraySetUnchecked(this.data.rawptr, this.data.start + this.endIndex, UInt8(byte))
            this.endIndex++
            return
        }
        appendMultibyte(r)
    }

    @OverflowWrapping
    private func appendMultibyte(r: Rune): Unit {
        let itemLen = Rune.utf8Size(r)
        grow(itemLen)
        Rune.writeUtf8Unchecked(UInt32(r), data.rawptr, data.start + endIndex)
        endIndex += itemLen
    }

    // Note: do not implement it by delegating to a same-named plain method — under an @local! receiver a same-named call resolves recursively to itself.
    @When[local_mode_api == "on"]
    internal exclave func growLocal(this @local!, minCapacity: Int64): Unit {
        if (this.data.size - this.endIndex >= minCapacity) {
            return
        }
        if (minCapacity > Int64.Max - this.endIndex) {
            throw OverflowException("StringBuilder capacity exceeds Int64.Max.")
        }
        let required = this.endIndex + minCapacity
        let oldCapacity = this.data.size
        var newCapacity = if (oldCapacity > Int64.Max - (oldCapacity >> 1)) {
            Int64.Max
        } else {
            oldCapacity + (oldCapacity >> 1)
        }
        if (newCapacity < required) {
            newCapacity = if (required > Int64.Max - (oldCapacity >> 1)) {
                Int64.Max
            } else {
                required + (oldCapacity >> 1)
            }
        }
        let itemData: Array<UInt8> @local! = Array<UInt8>(newCapacity, repeat: 0) @local!
        this.data.copyTo(itemData, 0, 0, this.endIndex)
        this.data = itemData
    }

    @OverflowWrapping
    @When[local_mode_api == "on"]
    internal exclave func appendRune(this @local!, r: Rune): Unit {
        let byte = UInt32(r)
        if (byte <= UTF8_1_MAX) {
            this.growLocal(1)
            data[endIndex] = UInt8(byte)
            this.endIndex++
            return
        }
        let itemLen = Rune.utf8Size(r)
        this.growLocal(itemLen)
        var _ = Rune.intoUtf8Array(r, this.data, this.endIndex)
        this.endIndex += itemLen
    }

    @OverflowWrapping
    @When[local_mode_api == "on"]
    internal exclave func appendString(this @local!, str: String @local?): Unit {
        if (str.isEmpty()) {
            return
        }
        let strData = unsafe { str.rawData() }
        let itemLen = strData.size
        this.growLocal(itemLen)
        strData.copyTo(this.data, 0, this.endIndex, itemLen)
        this.endIndex += itemLen
    }

    // Format into the builder's current buffer, reacquiring it after growth.
    @When[local_mode_api == "on"]
    @OverflowWrapping
    private exclave func appendInteger(this @local!, value: UInt64, negative: Bool): Unit {
        let width = calcNumLen(value) + if (negative) { 1 } else { 0 }
        growLocal(width)
        let pos = data.start + endIndex
        if (negative) { arraySetUnchecked(data.rawptr, pos, b'-') }
        writeDigits64Local(value, pos + width, data.rawptr)
        endIndex += width
    }

    @When[local_mode_api == "on"]
    @OverflowWrapping
    internal exclave func appendValue<T>(this @local!, v: T @local?): Unit where T <: ToString {
        match (v) {
            case n: Int64 => appendInteger(if (n < 0) { UInt64(-n) } else { UInt64(n) }, n < 0)
            case n: Int32 => appendInteger(if (n < 0) { UInt64(-Int64(n)) } else { UInt64(n) }, n < 0)
            case n: UInt64 => appendInteger(n, false)
            case n: UInt32 => appendInteger(UInt64(n), false)
            case _ => appendString(v.toString())
        }
    }

    @OverflowWrapping
    @Frozen
    public func append(str: String): Unit {
        let itemLen = str.size
        if (itemLen == 0) { return }
        let dest = endIndex
        if (data.size - dest < itemLen) {
            return appendGrowing(unsafe { str.rawData() }, itemLen)
        }
        // All builders own their entire backing array (start is zero).
        let src = Int64(str.start)
        let dst = data.rawptr
        // Fixed-size head/tail copies overlap only within the destination.
        if (itemLen == 1) {
            arraySetUnchecked(dst, dest, arrayGetUnchecked(str.myData, src))
        } else if (itemLen <= 4) {
            intrinsicBuiltInCopyTo<UInt8>(str.myData, dst, src, dest, 2)
            intrinsicBuiltInCopyTo<UInt8>(str.myData, dst, src + itemLen - 2, dest + itemLen - 2, 2)
        } else if (itemLen <= 8) {
            intrinsicBuiltInCopyTo<UInt8>(str.myData, dst, src, dest, 4)
            intrinsicBuiltInCopyTo<UInt8>(str.myData, dst, src + itemLen - 4, dest + itemLen - 4, 4)
        } else if (itemLen <= 16) {
            intrinsicBuiltInCopyTo<UInt8>(str.myData, dst, src, dest, 8)
            intrinsicBuiltInCopyTo<UInt8>(str.myData, dst, src + itemLen - 8, dest + itemLen - 8, 8)
        } else if (itemLen <= 32) {
            intrinsicBuiltInCopyTo<UInt8>(str.myData, dst, src, dest, 16)
            intrinsicBuiltInCopyTo<UInt8>(str.myData, dst, src + itemLen - 16, dest + itemLen - 16, 16)
        } else if (itemLen <= 64) {
            intrinsicBuiltInCopyTo<UInt8>(str.myData, dst, src, dest, 32)
            intrinsicBuiltInCopyTo<UInt8>(str.myData, dst, src + itemLen - 32, dest + itemLen - 32, 32)
        } else {
            intrinsicBuiltInCopyTo<UInt8>(str.myData, dst, src, dest, itemLen)
        }
        endIndex = dest + itemLen
    }

    // Keep allocation and the backing array write barrier on the cold path.
    private func appendGrowing(src: Array<Byte>, len: Int64): Unit {
        if (len > Int64.Max - endIndex) {
            throw OverflowException("StringBuilder capacity exceeds Int64.Max.")
        }
        let required = endIndex + len
        let doubled = if (data.size > (Int64.Max >> 1)) { Int64.Max } else { data.size << 1 }
        let capacity = if (doubled < required) { required } else { doubled }
        let next = Array<Byte>(rawArrayAllocate<Byte>(capacity), 0, capacity)
        data.copyTo(next, 0, 0, endIndex)
        src.copyTo(next, 0, endIndex, len)
        data = next
        endIndex = required
    }

    // Kept for binaries that inlined the previous @Frozen append. Package
    // initializers must be able to grow a builder before this field is set.
    internal static let growForAppend = { builder: StringBuilder, extra: Int64 => builder.expand(extra) }

    @OverflowWrapping
    @Frozen
    @When[local_mode_api == "on"]
    public func append(str: String @local?): Unit {
        if (str.isEmpty()) {
            return
        }
        let strData = unsafe { str.rawData() }
        let itemLen = strData.size
        this.grow(itemLen)
        strData.copyTo(this.data, 0, this.endIndex, itemLen)
        this.endIndex += itemLen
    }

    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave func append(this @local!, str: String @local?): Unit {
        this.appendString(str)
    }

    @OverflowWrapping
    @Frozen
    public func append(sb: StringBuilder): Unit {
        let itemLen = sb.endIndex
        if (itemLen == 0) {
            return
        }
        if (data.size - endIndex < itemLen) {
            return appendGrowing(sb.data, itemLen)
        }
        sb.data.copyTo(this.data, 0, this.endIndex, itemLen)
        this.endIndex += itemLen
    }

    /*
     * @throws IllegalArgumentException if there is an invalid utf8 leading code
     *         in array "arr[i]".
     */
    @OverflowWrapping
    @Frozen
    public func appendFromUtf8(arr: Array<Byte>): Unit {
        if (arr.size == 0) {
            return
        }
        checkInvalid(arr.rawptr, arr.start, arr.start + arr.size)
        var arrSize = arr.size
        this.grow(arrSize)
        arr.copyTo(this.data, 0, this.endIndex, arrSize)
        this.endIndex += arrSize
    }

    @OverflowWrapping
    @Frozen
    public unsafe func appendFromUtf8Unchecked(arr: Array<Byte>): Unit {
        if (arr.size == 0) {
            return
        }
        var itemLen = arr.size
        this.grow(itemLen)
        arr.copyTo(this.data, 0, this.endIndex, itemLen)
        this.endIndex += itemLen
        return
    }

    @OverflowWrapping
    @Frozen
    public func append(runeArr: Array<Rune>): Unit {
        let n = runeArr.size
        if (n == 0) { return }
        var pos = endIndex
        // Skip sizing only when even four bytes per rune cannot cause growth.
        if (n <= (data.size - pos) >> 2) {
            let dst = data.rawptr
            for (i in 0..n) {
                let ch = UInt32(arrayGetUnchecked(runeArr.rawptr, runeArr.start + i))
                pos += Rune.writeUtf8Unchecked(ch, dst, pos)
            }
        } else {
            grow(RunesToUtf8Bytes.getSize(runeArr))
            let dst = data
            for (i in 0..n) {
                let c = arrayGetUnchecked(runeArr.rawptr, runeArr.start + i)
                // A mutable source may have changed width since the sizing pass.
                if (dst.size - pos >= 4) {
                    pos += Rune.writeUtf8Unchecked(UInt32(c), dst.rawptr, pos)
                } else {
                    pos += Rune.intoUtf8Array(c, dst, pos)
                }
            }
        }
        endIndex = pos
    }

    @Frozen
    public func append(cstr: CString): Unit {
        this.append(cstr.toString())
    }

    @Frozen
    public func append<T>(v: T): Unit where T <: ToString {
        match (v) {
            case i64: Int64 => this.append(i64)
            case i32: Int32 => this.append(i32)
            case i16: Int16 => this.append(i16)
            case i8: Int8 => this.append(i8)
            case u64: UInt64 => this.append(u64)
            case u32: UInt32 => this.append(u32)
            case u16: UInt16 => this.append(u16)
            case u8: UInt8 => this.append(u8)
            case f64: Float64 => this.append(f64)
            case f32: Float32 => this.append(f32)
            case f16: Float16 => this.append(f16)
            case r: Rune => this.append(r)
            case b: Bool => this.append(b)
            case _ => this.append(v.toString())
        }
    }

    @When[local_mode_api == "on"]
    public exclave func append<T>(this @local!, v: T @local?): Unit where T <: ToString {
        this.appendValue<T>(v)
    }

    @Frozen
    public func append<T>(val: Array<T>): Unit where T <: ToString {
        for (v in val) {
            this.append(v)
        }
    }

    @Frozen
    public func append(b: Bool): Unit {
        if (b) {
            this.append("true")
        } else {
            this.append("false")
        }
    }

    @Frozen
    @OverflowWrapping
    private func appendPair(n: UInt32): Unit {
        grow(2)
        let src = Int64(DIGITS100_STR.start) + Int64(n) * 2
        intrinsicBuiltInCopyTo<UInt8>(DIGITS100_STR.myData, data.rawptr, src, endIndex, 2)
        endIndex += 2
    }

    @Frozen
    @OverflowWrapping
    public func append(n: Int64): Unit {
        if (n >= 0 && n < 10) {
            this.grow(1)
            arraySetUnchecked(this.data.rawptr, this.data.start + this.endIndex, b'0' + UInt8(n))
            this.endIndex++
            return
        }
        if (n >= 0 && n < 100) { return appendPair(UInt32(n)) }
        let negative = n < 0
        let value = if (negative) { UInt64(-n) } else { UInt64(n) }
        let width = calcNumLen(value) + if (negative) { 1 } else { 0 }
        let pos = endIndex
        grow(width)
        let dst = data.rawptr
        if (negative) { arraySetUnchecked(dst, pos, b'-') }
        writeDigits64(value, pos + width, dst)
        endIndex = pos + width
    }

    @Frozen
    @OverflowWrapping
    public func append(n: Int32): Unit {
        if (n >= 0i32 && n < 10i32) {
            this.grow(1)
            arraySetUnchecked(this.data.rawptr, this.data.start + this.endIndex, b'0' + UInt8(n))
            this.endIndex++
            return
        }
        if (n >= 0 && n < 100) { return appendPair(UInt32(n)) }
        let negative = n < 0
        let value = if (negative) { UInt32(-n) } else { UInt32(n) }
        let width = calcNumLen32(value) + if (negative) { 1 } else { 0 }
        let pos = endIndex
        grow(width)
        let dst = data.rawptr
        if (negative) { arraySetUnchecked(dst, pos, b'-') }
        writeDigits32(value, pos + width, dst)
        endIndex = pos + width
    }

    @Frozen
    public func append(n: Int16): Unit {
        return this.append(Int32(n))
    }

    @Frozen
    public func append(n: Int8): Unit {
        return this.append(Int32(n))
    }

    @OverflowWrapping
    @Frozen
    public func append(n: UInt64): Unit {
        if (n < 10u64) {
            this.grow(1)
            arraySetUnchecked(this.data.rawptr, this.data.start + this.endIndex, b'0' + UInt8(n))
            this.endIndex++
            return
        }
        if (n < 100) { return appendPair(UInt32(n)) }
        let width = calcNumLen(n)
        let pos = endIndex
        grow(width)
        writeDigits64(n, pos + width, data.rawptr)
        endIndex = pos + width
    }

    @Frozen
    @OverflowWrapping
    protected func appendDecimal(n: UInt64, minWidth: Int64): Unit {
        let digits = calcNumLen(n)
        let width = if (minWidth > digits) { minWidth } else { digits }
        this.grow(width)
        let base = this.data.start + this.endIndex
        let padEnd = base + width - digits
        for (i in base..padEnd) {
            arraySetUnchecked(this.data.rawptr, i, b'0')
        }
        writeDigits64(n, base + width, this.data.rawptr)
        this.endIndex += width
    }

    @Frozen
    @OverflowWrapping
    public func append(n: UInt32): Unit {
        if (n < 10u32) {
            this.grow(1)
            arraySetUnchecked(this.data.rawptr, this.data.start + this.endIndex, b'0' + UInt8(n))
            this.endIndex++
            return
        }
        if (n < 100) { return appendPair(UInt32(n)) }
        let width = calcNumLen32(n)
        let pos = endIndex
        grow(width)
        writeDigits32(n, pos + width, data.rawptr)
        endIndex = pos + width
    }

    @Frozen
    public func append(n: UInt16): Unit {
        return this.append(UInt32(n))
    }

    @Frozen
    @OverflowWrapping
    public func append(n: UInt8): Unit {
        let len: Int64 = if (n < 10) { 1 } else if (n < 100) { 2 } else { 3 }
        grow(len)
        let dest = data.start + endIndex
        if (len == 1) {
            arraySetUnchecked(data.rawptr, dest, b'0' + n)
        } else {
            let r = Int64(DIGITS100_STR.start) + Int64(n % 100) * 2
            if (len == 3) {
                arraySetUnchecked(data.rawptr, dest, b'0' + n / 100)
            }
            arraySetUnchecked(data.rawptr, dest + len - 2, arrayGetUnchecked(DIGITS100_STR.myData, r))
            arraySetUnchecked(data.rawptr, dest + len - 1, arrayGetUnchecked(DIGITS100_STR.myData, r + 1))
        }
        endIndex += len
    }

    @Frozen
    @OverflowWrapping
    public func append(n: Float64): Unit {
        let bits = bitCast<Float64, UInt64>(n)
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
            this.grow(totalLen)
            writeFloat64Fixed6(sign, intPart, fracPart, this.data.rawptr, this.data.start + this.endIndex, intLen)
            this.endIndex += totalLen
            return
        }
        if (exp < 1002) {
            if (sign) {
                this.append("-0.000000")
            } else {
                this.append("0.000000")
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
            let totalLen = (if (sign) { 1 } else { 0 }) + 8
            this.grow(totalLen)
            writeFloat64Fixed6(sign, 0u64, UInt32(q), this.data.rawptr, this.data.start + this.endIndex, 1)
            this.endIndex += totalLen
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
            let totalLen = (if (sign) { 1 } else { 0 }) + intLen + 7
            this.grow(totalLen)
            writeFloat64Fixed6(sign, intPart, fracPart, this.data.rawptr, this.data.start + this.endIndex, intLen)
            this.endIndex += totalLen
            return
        }
        if (exp == 0x7FF) {
            if ((bits & 0x000F_FFFF_FFFF_FFFFu64) != 0u64) {
                this.append("nan")
            } else if (sign) {
                this.append("-inf")
            } else {
                this.append("inf")
            }
            return
        }
        this.appendLargeFloat64(n)
    }

    private func appendLargeFloat64(n: Float64): Unit {
        let (buf, len) = formatLargeFloat64(n)
        this.grow(len)
        let start = this.data.start + this.endIndex
        for (i in 0..len) {
            arraySetUnchecked(this.data.rawptr, start + i, buf[i])
        }
        this.endIndex += len
    }

    @Frozen
    public func append(n: Float32): Unit {
        return this.append(Float64(n))
    }

    @Frozen
    public func append(n: Float16): Unit {
        return this.append(Float64(n))
    }

    /**
     * Ensure room for additional bytes. Non-positive counts leave the capacity unchanged.
     */
    @Frozen
    @OverflowThrowing
    public func reserve(additional: Int64): Unit {
        if (this.data.size - this.endIndex >= additional) {
            return
        }
        if (additional > Int64.Max - this.endIndex) {
            throw OverflowException("StringBuilder capacity exceeds Int64.Max.")
        }
        let required = this.endIndex + additional
        let oldCapacity = this.data.size
        var newCapacity = if (oldCapacity > Int64.Max - (oldCapacity >> 1)) {
            Int64.Max
        } else {
            oldCapacity + (oldCapacity >> 1)
        }
        if (newCapacity < required) {
            newCapacity = required
        }
        let newRaw = rawArrayAllocate<UInt8>(newCapacity)
        if (this.endIndex > 0) {
            intrinsicBuiltInCopyTo<UInt8>(this.data.rawptr, newRaw, this.data.start, 0, this.endIndex)
        }
        this.data = Array<UInt8>(newRaw, 0, newCapacity)
    }

    @OverflowWrapping
    @Frozen
    private func grow(minCapacity: Int64): Unit {
        if (this.data.size - this.endIndex >= minCapacity) {
            return
        }
        expand(minCapacity)
    }

    private func expand(minCapacity: Int64): Unit {
        if (minCapacity > Int64.Max - this.endIndex) {
            throw OverflowException("StringBuilder capacity exceeds Int64.Max.")
        }
        let required = this.endIndex + minCapacity
        let oldCapacity = this.data.size
        var newCapacity = if (oldCapacity > (Int64.Max >> 1)) { Int64.Max } else { oldCapacity << 1 }
        if (newCapacity < required) {
            newCapacity = required
        }
        let newRaw = rawArrayAllocate<UInt8>(newCapacity)
        if (this.endIndex > 0) {
            intrinsicBuiltInCopyTo<UInt8>(this.data.rawptr, newRaw, this.data.start, 0, this.endIndex)
        }
        this.data = Array<UInt8>(newRaw, 0, newCapacity)
    }
}

@Frozen
@OverflowWrapping
func calcNumLen(num: UInt64): Int64 {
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

@Frozen
@OverflowWrapping
func calcNumLen32(num: UInt32): Int64 {
    if (num < 100_000u32) {
        if (num < 100u32) {
            return if (num < 10u32) { 1 } else { 2 }
        } else if (num < 10_000u32) {
            return if (num < 1_000u32) { 3 } else { 4 }
        } else {
            return 5
        }
    } else {
        if (num < 10_000_000u32) {
            return if (num < 1_000_000u32) { 6 } else { 7 }
        } else if (num < 1_000_000_000u32) {
            return if (num < 100_000_000u32) { 8 } else { 9 }
        } else {
            return 10
        }
    }
}

@Frozen
@OverflowWrapping
func writeFourDigits(value: UInt32, dst: RawArray<UInt8>, pos: Int64): Unit {
    let digits = DIGITS100_STR.myData
    let dStart = Int64(DIGITS100_STR.start)
    let high = value / 100u32
    let lo = dStart + Int64((value - high * 100u32) * 2u32)
    let hi = dStart + Int64(high * 2u32)
    arraySetUnchecked(dst, pos, arrayGetUnchecked(digits, hi))
    arraySetUnchecked(dst, pos + 1, arrayGetUnchecked(digits, hi + 1))
    arraySetUnchecked(dst, pos + 2, arrayGetUnchecked(digits, lo))
    arraySetUnchecked(dst, pos + 3, arrayGetUnchecked(digits, lo + 1))
}

@Frozen
@OverflowWrapping
func writeDigits32(number: UInt32, endOffset: Int64, dst: RawArray<UInt8>): Unit {
    var next = endOffset
    var value = number
    // The quotient fits in six digits after the first division.
    if (value >= 10_000u32) {
        let q = value / 10_000u32
        writeFourDigits(value - q * 10_000u32, dst, next - 4)
        next -= 4
        value = q
        if (value >= 10_000u32) {
            let top = value / 10_000u32
            writeFourDigits(value - top * 10_000u32, dst, next - 4)
            next -= 4
            value = top
        }
    }
    writeLeadingDigits(value, dst, next)
}

@Frozen
@OverflowWrapping
func writeDigits64(number: UInt64, endOffset: Int64, dst: RawArray<UInt8>): Unit {
    // Emit eight digits per wide division. Each four-digit half
    // includes leading zeros and can be computed independently.
    var next = endOffset
    var value = number
    while (value >= 100_000_000u64) {
        let q = value / 100_000_000u64
        let rem = UInt32(value - q * 100_000_000u64)
        let high = rem / 10_000u32
        next -= 8
        writeFourDigits(high, dst, next)
        writeFourDigits(rem - high * 10_000u32, dst, next + 4)
        value = q
    }
    var top = UInt32(value)
    if (top >= 10_000u32) {
        let q = top / 10_000u32
        next -= 4
        writeFourDigits(top - q * 10_000u32, dst, next)
        top = q
    }
    writeLeadingDigits(top, dst, next)
}

// The most significant group has one to four digits and no padding.
@Frozen
@OverflowWrapping
func writeLeadingDigits(value: UInt32, dst: RawArray<UInt8>, endOffset: Int64): Unit {
    var next = endOffset
    let digits = DIGITS100_STR.myData
    let dStart = Int64(DIGITS100_STR.start)
    var top = value
    if (top >= 100u32) {
        let q = top / 100u32
        let r = dStart + Int64((top - q * 100u32) * 2u32)
        arraySetUnchecked(dst, next - 2, arrayGetUnchecked(digits, r))
        arraySetUnchecked(dst, next - 1, arrayGetUnchecked(digits, r + 1))
        top = q
        next -= 2
    }
    if (top < 10u32) {
        arraySetUnchecked(dst, next - 1, b'0' + UInt8(top))
    } else {
        let r = dStart + Int64(top * 2u32)
        arraySetUnchecked(dst, next - 2, arrayGetUnchecked(digits, r))
        arraySetUnchecked(dst, next - 1, arrayGetUnchecked(digits, r + 1))
    }
}

@Frozen
@OverflowWrapping
func numberToString(number: UInt64, endIndex: Int64, buffer: Array<Byte>): Unit {
    writeDigits64(number, buffer.start + endIndex, buffer.rawptr)
}

@Frozen
@OverflowWrapping
@When[local_mode_api == "on"]
exclave func writeDigits32Local(number: UInt32, endOffset: Int64, dst: RawArray<UInt8> @local!): Unit {
    let digits = DIGITS100_STR.myData
    let dStart = Int64(DIGITS100_STR.start)
    var next = endOffset - 1
    var value = number
    while (value >= 100u32) {
        let q = value / 100u32
        let r = Int64((value - q * 100u32) * 2u32) + dStart
        value = q
        arraySetUnchecked(dst, next, arrayGetUnchecked(digits, r + 1))
        arraySetUnchecked(dst, next - 1, arrayGetUnchecked(digits, r))
        next -= 2
    }
    if (value < 10u32) {
        arraySetUnchecked(dst, next, b'0' + UInt8(value))
    } else {
        let r = Int64(value * 2u32) + dStart
        arraySetUnchecked(dst, next, arrayGetUnchecked(digits, r + 1))
        arraySetUnchecked(dst, next - 1, arrayGetUnchecked(digits, r))
    }
}

@Frozen
@OverflowWrapping
@When[local_mode_api == "on"]
exclave func writeDigits64Local(number: UInt64, endOffset: Int64, dst: RawArray<UInt8> @local!): Unit {
    if (number <= 0xFFFF_FFFFu64) {
        writeDigits32Local(UInt32(number), endOffset, dst)
        return
    }
    let digits = DIGITS100_STR.myData
    let dStart = Int64(DIGITS100_STR.start)
    // Split four digits off in one wide division. The two table lookups
    // are independent of the next quotient and include leading zeros.
    var next = endOffset
    var value = number
    while (value > 0xFFFF_FFFFu64) {
        let q = value / 10_000u64
        let rem = UInt32(value - q * 10_000u64)
        let high = rem / 100u32
        let lo = dStart + Int64((rem - high * 100u32) * 2u32)
        let hi = dStart + Int64(high * 2u32)
        next -= 4
        arraySetUnchecked(dst, next, arrayGetUnchecked(digits, hi))
        arraySetUnchecked(dst, next + 1, arrayGetUnchecked(digits, hi + 1))
        arraySetUnchecked(dst, next + 2, arrayGetUnchecked(digits, lo))
        arraySetUnchecked(dst, next + 3, arrayGetUnchecked(digits, lo + 1))
        value = q
    }
    writeDigits32Local(UInt32(value), next, dst)
}

@Frozen
@OverflowWrapping
@When[local_mode_api == "on"]
exclave func numberToString(number: UInt64, endIndex: Int64, buffer: Array<Byte> @local!): Unit {
    writeDigits64Local(number, buffer.start + endIndex, buffer.rawptr)
}

@Frozen
@OverflowWrapping
func writeFloat64Fixed6(sign: Bool, intPart: UInt64, fracPart: UInt32, dst: RawArray<UInt8>, startOffset: Int64, intLen: Int64): Unit {
    var pos = startOffset
    if (sign) {
        arraySetUnchecked(dst, pos, b'-')
        pos += 1
    }
    if (intPart < 10u64) {
        arraySetUnchecked(dst, pos, b'0' + UInt8(intPart))
    } else {
        writeDigits64(intPart, pos + intLen, dst)
    }
    pos += intLen
    arraySetUnchecked(dst, pos, b'.')
    if (fracPart == 0u32) {
        arraySetUnchecked(dst, pos + 1, b'0')
        arraySetUnchecked(dst, pos + 2, b'0')
        arraySetUnchecked(dst, pos + 3, b'0')
        arraySetUnchecked(dst, pos + 4, b'0')
        arraySetUnchecked(dst, pos + 5, b'0')
        arraySetUnchecked(dst, pos + 6, b'0')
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
        arraySetUnchecked(dst, pos + 1, arrayGetUnchecked(digits, r0))
        arraySetUnchecked(dst, pos + 2, arrayGetUnchecked(digits, r0 + 1))
        arraySetUnchecked(dst, pos + 3, arrayGetUnchecked(digits, r1))
        arraySetUnchecked(dst, pos + 4, arrayGetUnchecked(digits, r1 + 1))
        arraySetUnchecked(dst, pos + 5, arrayGetUnchecked(digits, r2))
        arraySetUnchecked(dst, pos + 6, arrayGetUnchecked(digits, r2 + 1))
    }
}

// Finite magnitudes >= 2^64 are integral. Expand the 53-bit significand
// in base 10^9, then apply the remaining binary exponent in chunks.
// At most 309 digits fit in 35 limbs. Allow a sign, ".000000" and newline.
@Frozen
@OverflowWrapping
func formatLargeFloat64(num: Float64): (VArray<UInt8, $320>, Int64) {
    let bits = num.toBits()
    let mantissa = (bits & 0x000F_FFFF_FFFF_FFFFu64) | 0x0010_0000_0000_0000u64
    var shift = Int64((bits >> 52) & 0x7FFu64) - 1075
    let base = 1_000_000_000u64
    var limbs = VArray<UInt64, $35>(repeat: 0u64)
    limbs[0] = mantissa % base
    limbs[1] = mantissa / base
    var count = 2
    while (shift > 0) {
        // 2^29 < base, so the carry always fits in one more limb.
        let step = if (shift > 29) { 29 } else { shift }
        var carry = 0u64
        for (i in 0..count) {
            let product = (limbs[i] << step) + carry
            limbs[i] = product % base
            carry = product / base
        }
        if (carry != 0) {
            limbs[count] = carry
            count++
        }
        shift -= step
    }

    var buf = VArray<UInt8, $320>(repeat: b'0')
    let negative = (bits >> 63) != 0
    if (negative) {
        buf[0] = b'-'
    }
    let dot = (if (negative) { 1 } else { 0 }) + (count - 1) * 9 + calcNumLen(limbs[count - 1])
    buf[dot] = b'.'
    var end = dot
    for (i in 0..count) {
        var limb = UInt32(limbs[i])
        var pos = end
        while (limb != 0) {
            pos--
            buf[pos] = b'0' + UInt8(limb % 10)
            limb /= 10
        }
        end -= 9
    }
    return (buf, dot + 7)
}

func formatLargeFloat64ToString(num: Float64): String {
    let (buf, len) = formatLargeFloat64(num)
    let raw = rawArrayAllocate<UInt8>(len)
    for (i in 0..len) {
        arraySetUnchecked(raw, i, buf[i])
    }
    return String(raw, 0u32, UInt32(len))
}

@Frozen
@OverflowWrapping
@When[local_mode_api == "on"]
exclave func writeFloat64Fixed6Local(sign: Bool, intPart: UInt64, fracPart: UInt32, dst: RawArray<UInt8> @local!, startOffset: Int64, intLen: Int64): Unit {
    var pos = startOffset
    if (sign) {
        arraySetUnchecked(dst, pos, b'-')
        pos += 1
    }
    if (intPart < 10u64) {
        arraySetUnchecked(dst, pos, b'0' + UInt8(intPart))
    } else {
        writeDigits64Local(intPart, pos + intLen, dst)
    }
    pos += intLen
    arraySetUnchecked(dst, pos, b'.')
    if (fracPart == 0u32) {
        arraySetUnchecked(dst, pos + 1, b'0')
        arraySetUnchecked(dst, pos + 2, b'0')
        arraySetUnchecked(dst, pos + 3, b'0')
        arraySetUnchecked(dst, pos + 4, b'0')
        arraySetUnchecked(dst, pos + 5, b'0')
        arraySetUnchecked(dst, pos + 6, b'0')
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
        arraySetUnchecked(dst, pos + 1, arrayGetUnchecked(digits, r0))
        arraySetUnchecked(dst, pos + 2, arrayGetUnchecked(digits, r0 + 1))
        arraySetUnchecked(dst, pos + 3, arrayGetUnchecked(digits, r1))
        arraySetUnchecked(dst, pos + 4, arrayGetUnchecked(digits, r1 + 1))
        arraySetUnchecked(dst, pos + 5, arrayGetUnchecked(digits, r2))
        arraySetUnchecked(dst, pos + 6, arrayGetUnchecked(digits, r2 + 1))
    }
}

@When[local_mode_api == "on"]
exclave func formatLargeFloat64ToStringLocal(num: Float64): String @local! {
    let (buf, len) = formatLargeFloat64(num)
    let raw = rawArrayAllocate2<UInt8>(len)
    for (i in 0..len) {
        arraySetUnchecked(raw, i, buf[i])
    }
    String(raw, 0u32, UInt32(len))
}
