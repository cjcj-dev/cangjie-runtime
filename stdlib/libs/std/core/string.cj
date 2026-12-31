/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

package std.core

@When[local_mode_api == "on"]
@Intrinsic
func vectorCompare32(arr1: RawArray<Byte> @local?, offset1: Int64, arr2: RawArray<Byte> @local?, offset2: Int64): Int64

@When[local_mode_api != "on"]
@Intrinsic
func vectorCompare32(arr1: RawArray<Byte>, offset1: Int64, arr2: RawArray<Byte>, offset2: Int64): Int64

@Intrinsic
func vectorIndexByte32(arr: RawArray<Byte>, offset: Int64, target: Byte): Int64

@When[backend == "cjnative"]
const UNICODE_TO_UTF8_MAX_LEN: Int64 = 4
@When[backend == "cjnative"]
@ConstSafe
const IS_SIMD_SUPPORTED: Bool = unsafe { CJ_CORE_CanUseSIMD() }
@When[backend == "cjnative"]
const VECTOR_OFFSET_32: Int64 = 32

@When[backend == "cjnative"]
@ConstSafe
public struct String <: Collection<Byte> & Comparable<String> & Hashable & ToString {
    let myData: RawArray<UInt8>
    let start: UInt32
    let length: UInt32

    public static const empty: String = String()

    /**
     * Constructors
     */

    // Create an empty string which is an empty sequence of character.
    @Frozen
    public const init() {
        (myData, start, length) = (EMPTY_UINT8_RAW_ARRAY, 0u32, 0u32)
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave const init(this @local!) {
        myData = rawArrayAllocate2<UInt8>(0)
        start = 0
        length = 0
    }

    @Frozen
    @OverflowWrapping
    public init(value: Array<Rune>) {
        if (value.size == 0) {
            (myData, start, length) = (EMPTY_UINT8_RAW_ARRAY, 0u32, 0u32)
            return
        }
        let data = RunesToUtf8Bytes.getBytes(value)
        if (data.size > Int64(UInt32.Max)) {
            throw IllegalArgumentException("String size '${data.size}' exceeds maximum allowed size '${UInt32.Max}'.")
        }
        this.myData = data.rawptr
        this.start = UInt32(data.start)
        this.length = UInt32(data.len)
    }

    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave init(this @local!, value: Array<Rune> @local?) {
        if (value.size == 0) {
            myData = rawArrayAllocate2<UInt8>(0)
            start = 0u32
            length = 0u32
            return
        }
        let data = RunesToUtf8Bytes.getBytesLocal(value)
        if (data.size > Int64(UInt32.Max)) {
            throw IllegalArgumentException("The size of String is too large.")
        }
        this.myData = data.rawptr
        this.start = UInt32(data.start)
        this.length = UInt32(data.len)
    }

    @Frozen
    @OverflowWrapping
    public init(value: Collection<Rune>) {
        let data = RunesToUtf8Bytes.getBytes(value)
        if (data.size > Int64(UInt32.Max)) {
            throw IllegalArgumentException("String size '${data.size}' exceeds maximum allowed size '${UInt32.Max}'.")
        }
        this.myData = data.rawptr
        this.start = UInt32(data.start)
        this.length = UInt32(data.len)
    }

    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave init(this @local!, value: Collection<Rune> @local?) {
        match (value) {
            case runes: Array<Rune> =>
                let data = RunesToUtf8Bytes.getBytesLocal(runes)
                if (data.size > Int64(UInt32.Max)) {
                    throw IllegalArgumentException("The size of String is too large.")
                }
                this.myData = data.rawptr
                this.start = UInt32(data.start)
                this.length = UInt32(data.len)
            case _ =>
                let data = RunesToUtf8Bytes.getBytesLocalCollection(value)
                if (data.size > Int64(UInt32.Max)) {
                    throw IllegalArgumentException("The size of String is too large.")
                }
                this.myData = data.rawptr
                this.start = UInt32(data.start)
                this.length = UInt32(data.len)
        }
    }

    @Frozen
    init(value: RawArray<UInt8>) {
        let len = arraySize(value)
        if (len > Int64(UInt32.Max)) {
            throw IllegalArgumentException("String size '${len}' exceeds maximum allowed size '${UInt32.Max}'.")
        }
        (myData, start, length) = (value, 0u32, UInt32(len))
    }

    @When[local_mode_api == "on"]
    @Frozen
    init(this @local!, value: RawArray<UInt8> @local!) {
        exclave {
            let len = arraySize(value)
            if (len > Int64(UInt32.Max)) {
                throw IllegalArgumentException("The size of String is too large.")
            }
            myData = value
            start = 0u32
            length = UInt32(len)
        }
    }

    @Frozen
    init(value: RawArray<UInt8>, start: UInt32, len: UInt32) {
        (this.myData, this.start, this.length) = (value, start, len)
    }

    @When[local_mode_api == "on"]
    public exclave init(this @local!, value: String @local?) {
        let newRawPtr = rawArrayAllocate2<UInt8>(value.size)
        rawArrayInitByValue<UInt8>(newRawPtr, value.size, 0)
        intrinsicBuiltInCopyTo<UInt8>(value.myData, newRawPtr, Int64(value.start), 0, Int64(value.length))
        myData = newRawPtr
        start = 0u32
        length = value.length
    }

    @When[local_mode_api == "on"]
    public init(value: String @local?) {
        let newRawPtr = rawArrayAllocate<UInt8>(value.size)
        rawArrayInitByValue<UInt8>(newRawPtr, value.size, 0)
        intrinsicBuiltInCopyTo<UInt8>(value.myData, newRawPtr, Int64(value.start), 0, Int64(value.length))
        (this.myData, this.start, this.length) = (newRawPtr, 0u32, value.length)
    }

    @When[local_mode_api == "on"]
    @Frozen
    exclave init(this @local!, value: RawArray<UInt8> @local!, start: UInt32, len: UInt32) {
        myData = value
        this.start = start
        length = len
    }

    @When[local_mode_api == "on"]
    @Frozen
    exclave init(this @local?, value: RawArray<UInt8> @local?, start: UInt32, len: UInt32) {
        (this.myData, this.start, this.length) = (value, start, len)
    }

    /**
     * @throws IllegalMemoryException if memory alloc fails.
     */
    @Frozen
    init(ptr: CPointer<UInt8>, cSize: Int64) {
        if (cSize < 0) {
            throw IllegalArgumentException("String size '${cSize}' cannot be negative.")
        }
        if (cSize > Int64(UInt32.Max)) {
            throw IllegalArgumentException("String size '${cSize}' exceeds maximum allowed size '${UInt32.Max}'.")
        }
        if (cSize > 0 && ptr.isNull()) {
            throw IllegalArgumentException("String pointer must not be null when size is positive.")
        }
        if (cSize == 0) {
            (myData, start, length) = (EMPTY_UINT8_RAW_ARRAY, 0u32, 0u32)
        } else if (cSize < STRING_C_THRESHOLD) {
            this.myData = rawArrayAllocate<UInt8>(cSize)
            rawArrayInitByValue(this.myData, cSize, 0)
            for (i in 0..cSize) {
                arraySetUnchecked(myData, i, unsafe { ptr.read(i) })
            }
            this.start = 0
            this.length = UInt32(cSize)
        } else {
            this.myData = rawArrayAllocate<UInt8>(cSize)
            rawArrayInitByValue(this.myData, cSize, 0)
            unsafe {
                let itemP: CPointer<UInt8> = acquireRawData(myData)
                memcpy_s(itemP, UIntNative(cSize), ptr, UIntNative(cSize))
                releaseRawData(myData, itemP)
            }
            this.start = 0
            this.length = UInt32(cSize)
        }
    }

    @When[local_mode_api == "on"]
    @Frozen
    exclave init(this @local!, ptr: CPointer<UInt8>, cSize: Int64) {
        if (cSize < 0) {
            throw IllegalArgumentException("The size of String cannot be negative.")
        }
        if (cSize > Int64(UInt32.Max)) {
            throw IllegalArgumentException("The size of String is too large.")
        }
        if (cSize > 0 && ptr.isNull()) {
            throw IllegalArgumentException("The String pointer must not be null when size is positive.")
        }
        if (cSize == 0) {
            myData = rawArrayAllocate2<UInt8>(0)
            start = 0
            length = 0
        } else if (cSize < STRING_C_THRESHOLD) {
            this.myData = rawArrayAllocate2<UInt8>(cSize)
            rawArrayInitByValue(this.myData, cSize, 0)
            for (i in 0..cSize) {
                arraySetUnchecked(myData, i, unsafe { ptr.read(i) })
            }
            this.start = 0
            this.length = UInt32(cSize)
        } else {
            this.myData = rawArrayAllocate2<UInt8>(cSize)
            rawArrayInitByValue(this.myData, cSize, 0)
            unsafe {
                let itemP: CPointer<UInt8> = acquireRawData(myData)
                memcpy_s(itemP, UIntNative(cSize), ptr, UIntNative(cSize))
                releaseRawData<UInt8>(myData, itemP)
            }
            this.start = 0
            this.length = UInt32(cSize)
        }
    }

    /**
     * Create a local String by copying a null-terminated C string via memcpy.
     * @throws IllegalArgumentException if the C string length exceeds UInt32.Max.
     */
    @Frozen
    @When[local_mode_api == "on"]
    public exclave init(this @local!, ptr: CPointer<UInt8>) {
        let cSize = if (ptr.isNull()) {
            0
        } else {
            unsafe { Int64(strlen(ptr)) }
        }
        if (cSize > Int64(UInt32.Max)) {
            throw IllegalArgumentException("The size of String is too large.")
        }
        if (cSize == 0) {
            myData = rawArrayAllocate2<UInt8>(0)
            start = 0
            length = 0
        } else {
            myData = rawArrayAllocate2<UInt8>(cSize)
            unsafe {
                let itemP: CPointer<UInt8> = acquireRawData(myData)
                memcpy_s(itemP, UIntNative(cSize), ptr, UIntNative(cSize))
                releaseRawData<UInt8>(myData, itemP)
            }
            start = 0
            length = UInt32(cSize)
        }
    }

    @Frozen
    init(value: Array<UInt8>) {
        if (value.len > Int64(UInt32.Max)) {
            throw IllegalArgumentException("String size '${value.len}' exceeds maximum allowed size '${UInt32.Max}'.")
        }
        (myData, start, length) = (value.rawptr, UInt32(value.start), UInt32(value.len))
    }

    @When[local_mode_api == "on"]
    @Frozen
    init(this @local!, value: Array<UInt8> @local!) {
        exclave {
            if (value.len > Int64(UInt32.Max)) {
                throw IllegalArgumentException("The size of String is too large.")
            }
            myData = value.rawptr
            start = UInt32(value.start)
            length = UInt32(value.len)
        }
    }

    @When[local_mode_api == "on"]
    @Frozen
    exclave init(this @local?, value: Array<UInt8> @local?) {
        if (value.len > Int64(UInt32.Max)) {
            throw IllegalArgumentException("The size of String is too large.")
        }
        myData = value.rawptr
        start = UInt32(value.start)
        length = UInt32(value.len)
    }

    // Returns the byte at the specified index.
    @Frozen
    @OverflowWrapping
    public func get(index: Int64): Option<Byte> {
        if (UInt64(index) >= UInt64(length)) {
            return None
        }
        return arrayGetUnchecked(this.myData, Int64(this.start) + index)
    }

    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public func get(this @local?, index: Int64): Option<Byte> {
        if (UInt64(index) >= UInt64(length)) {
            return None<Byte>
        }
        Some<Byte>(arrayGetUnchecked<Byte>(this.myData, Int64(this.start) + index))
    }
    @Frozen
    @OverflowWrapping
    internal func acquireRaw(): CPointer<UInt8> {
        unsafe { acquireRawData<UInt8>(this.myData) + Int64(this.start) }
    }

    @Frozen
    @OverflowWrapping
    internal func releaseRaw(ptr: CPointer<UInt8>): Unit {
        unsafe { releaseRawData<UInt8>(this.myData, ptr - Int64(start)) }
    }

    @When[local_mode_api == "on"]
    @Frozen
    @OverflowWrapping
    internal func acquireRaw(this @local?): CPointer<UInt8> {
        unsafe { acquireRawData<UInt8>(this.myData) + Int64(this.start) }
    }

    @When[local_mode_api == "on"]
    @Frozen
    @OverflowWrapping
    internal func releaseRaw(this @local?, ptr: CPointer<UInt8>): Unit {
        unsafe { releaseRawData<UInt8>(this.myData, ptr - Int64(start)) }
    }

    /**
     * Returns the sequence of characters in this string in the form of an array of characters.
     * @throws IllegalArgumentException if there is an invalid utf8 leading code
     *         in array `this.myData`.
     */
    @Frozen
    @OverflowWrapping
    public func toRuneArray(): Array<Rune> {
        if (this.isAscii()) {
            let runes: Array<Rune> = Array<Rune>(Int64(length), repeat: unsafe { zeroValue<Rune>() })
            var i: Int64 = 0
            let base = Int64(start)
            while (i < Int64(length)) {
                runes[i] = Rune(arrayGetUnchecked<UInt8>(myData, base + i))
                i++
            }
            return runes
        }
        let runeSize = utf8RuneSize(myData, Int64(start), Int64(length))
        let runes: Array<Rune> = Array<Rune>(runeSize, repeat: unsafe { zeroValue<Rune>() })
        var i: Int64 = Int64(start)
        var end: Int64 = Int64(start) + Int64(length)
        var j: Int64 = 0
        var utf8Size: Int64 = 0
        while (i < end) {
            (runes[j], utf8Size) = Rune.fromUtf8(myData, i, end)
            i = i + utf8Size
            j++
        }
        return runes
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave func toRuneArray(this @local!): Array<Rune> @local! {
        if (this.isAscii()) {
            let runes: Array<Rune> @local! = Array<Rune>(Int64(length), repeat: unsafe { zeroValue2<Rune>() })
            var i: Int64 = 0
            let base = Int64(start)
            while (i < Int64(length)) {
                arraySet<Rune>(runes.rawptr, i, Rune(arrayGetUnchecked<UInt8>(myData, base + i)))
                i++
            }
            return runes
        }
        var runeSize: Int64 = 0
        for (i in Int64(length) - 1..=0 : -1) {
            if ((arrayGetUnchecked<UInt8>(myData, Int64(start) + i) & 0xC0) != 0x80) {
                runeSize++
            }
        }
        let runes: Array<Rune> @local! = Array<Rune>(runeSize, repeat: unsafe { zeroValue2<Rune>() })
        var i: Int64 = Int64(start)
        var end: Int64 = Int64(start) + Int64(length)
        var j: Int64 = 0
        while (i < end) {
            let (r, sz): (Rune, Int64) = Rune.fromUtf8(myData, i, end)
            arraySet<Rune>(runes.rawptr, j, r)
            i = i + sz
            j++
        }
        runes
    }

    @Frozen
    public func toArray(): Array<Byte> {
        let newRawPtr = rawArrayAllocate<UInt8>(this.size)
        rawArrayInitByValue(newRawPtr, this.size, 0)
        intrinsicBuiltInCopyTo<Byte>(this.myData, newRawPtr, Int64(this.start), 0, Int64(length))
        return Array<Byte>(newRawPtr, 0, size)
    }

    @Frozen
    @When[local_mode_api == "on"]
    public exclave func toArray(this @local!): Array<Byte> @local! {
        let newRawPtr = rawArrayAllocate2<UInt8>(this.size)
        rawArrayInitByValue(newRawPtr, this.size, 0)
        intrinsicBuiltInCopyTo<Byte>(this.myData, newRawPtr, Int64(this.start), 0, Int64(length))
        return Array<Byte>(newRawPtr, 0, size)
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave func toArray(this @local?): Array<Byte> @local? {
        let newRawPtr = rawArrayAllocate3<UInt8>(Int64(length))
        rawArrayInitByValue<UInt8>(newRawPtr, Int64(length), 0)
        intrinsicBuiltInCopyTo<Byte>(this.myData, newRawPtr, Int64(this.start), 0, Int64(length))
        return Array<Byte>(newRawPtr, 0, Int64(length))
    }

    @Frozen
    public func toString(): String {
        return this
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave func toString(this @local?): String @local! {
        let newRawPtr = rawArrayAllocate2<UInt8>(this.size)
        rawArrayInitByValue<UInt8>(newRawPtr, this.size, 0)
        intrinsicBuiltInCopyTo<UInt8>(this.myData, newRawPtr, Int64(this.start), 0, Int64(this.length))
        String(newRawPtr, 0, this.length)
    }

    @When[local_mode_api == "on"]
    internal exclave func toLocal(): String @local! {
        let newRawPtr = rawArrayAllocate2<UInt8>(this.size)
        rawArrayInitByValue<UInt8>(newRawPtr, this.size, 0)
        intrinsicBuiltInCopyTo<UInt8>(this.myData, newRawPtr, Int64(start), 0, Int64(length))
        return String(newRawPtr, 0, length)
    }


    @Frozen
    public func iterator(): Iterator<Byte> {
        return StringByteIterator(StringIteratorData(unsafe { rawData() }))
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave func iterator(this @local!): Iterator<Byte> @local! {
        return StringByteIterator(StringIteratorData(unsafe { rawData() }) @local!) @local!
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave func iterator(this @local?): Iterator<Byte> @local? {
        return StringByteIterator(StringIteratorData(unsafe { rawData() }) @local?) @local?
    }

    @Frozen
    public func runes(): Iterator<Rune> {
        return StringRuneIterator(StringIteratorData(unsafe { rawData() }))
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave func runes(this @local!): Iterator<Rune> @local! {
        return StringRuneIterator(StringIteratorData(unsafe { rawData() }) @local!) @local!
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave func runes(this @local?): Iterator<Rune> @local? {
        return StringRuneIterator(StringIteratorData(unsafe { rawData() }) @local?) @local?
    }

    @Frozen
    public func lines(): Iterator<String> {
        return StringLineIterator(StringIteratorData(unsafe { rawData() }))
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave func lines(this @local!): Iterator<String> @local! {
        return StringLineIterator(StringIteratorData(unsafe { rawData() }) @local!) @local!
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave func lines(this @local?): Iterator<String> @local? {
        return StringLineIterator(StringIteratorData(unsafe { rawData() }) @local?) @local?
    }

    // Returns the byte counts of this string.
    @Frozen
    public prop size: Int64 {
        get() {
            Int64(length)
        }
    }

    @Frozen
    @When[local_mode_api == "on"]
    public prop size: Int64 @local? {
        get() {
            Int64(length)
        }
    }

    // Returns true if and only if this string is an empty string.
    @Frozen
    public func isEmpty(): Bool {
        return length == 0
    }

    // Returns true if and only if this string is an empty string.
    @Frozen
    @When[local_mode_api == "on"]
    public func isEmpty(this @local?): Bool {
        return length == 0
    }

    @Frozen
    @OverflowWrapping
    private static func readWord4LE(data: RawArray<UInt8>, offset: Int64): UInt32 {
        return UInt32(arrayGetUnchecked<UInt8>(data, offset)) |
            (UInt32(arrayGetUnchecked<UInt8>(data, offset + 1)) << 8) |
            (UInt32(arrayGetUnchecked<UInt8>(data, offset + 2)) << 16) |
            (UInt32(arrayGetUnchecked<UInt8>(data, offset + 3)) << 24)
    }

    @Frozen
    @OverflowWrapping
    private static func readWord8LE(data: RawArray<UInt8>, offset: Int64): UInt64 {
        return UInt64(arrayGetUnchecked<UInt8>(data, offset)) |
            (UInt64(arrayGetUnchecked<UInt8>(data, offset + 1)) << 8) |
            (UInt64(arrayGetUnchecked<UInt8>(data, offset + 2)) << 16) |
            (UInt64(arrayGetUnchecked<UInt8>(data, offset + 3)) << 24) |
            (UInt64(arrayGetUnchecked<UInt8>(data, offset + 4)) << 32) |
            (UInt64(arrayGetUnchecked<UInt8>(data, offset + 5)) << 40) |
            (UInt64(arrayGetUnchecked<UInt8>(data, offset + 6)) << 48) |
            (UInt64(arrayGetUnchecked<UInt8>(data, offset + 7)) << 56)
    }

    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    private static func readWord4LE(data: RawArray<UInt8> @local?, offset: Int64): UInt32 {
        return UInt32(arrayGetUnchecked<UInt8>(data, offset)) |
            (UInt32(arrayGetUnchecked<UInt8>(data, offset + 1)) << 8) |
            (UInt32(arrayGetUnchecked<UInt8>(data, offset + 2)) << 16) |
            (UInt32(arrayGetUnchecked<UInt8>(data, offset + 3)) << 24)
    }

    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    private static func readWord8LE(data: RawArray<UInt8> @local?, offset: Int64): UInt64 {
        return UInt64(arrayGetUnchecked<UInt8>(data, offset)) |
            (UInt64(arrayGetUnchecked<UInt8>(data, offset + 1)) << 8) |
            (UInt64(arrayGetUnchecked<UInt8>(data, offset + 2)) << 16) |
            (UInt64(arrayGetUnchecked<UInt8>(data, offset + 3)) << 24) |
            (UInt64(arrayGetUnchecked<UInt8>(data, offset + 4)) << 32) |
            (UInt64(arrayGetUnchecked<UInt8>(data, offset + 5)) << 40) |
            (UInt64(arrayGetUnchecked<UInt8>(data, offset + 6)) << 48) |
            (UInt64(arrayGetUnchecked<UInt8>(data, offset + 7)) << 56)
    }

    /**
     * Determine if the string is an Ascii string,
     * return true if there are no characters other than Ascii in the string,
     * return true if the string is empty.
     */
    @Frozen
    @OverflowWrapping
    public func isAscii(): Bool {
        let len = Int64(length)
        let base = Int64(start)
        let end = base + len
        let data = this.myData
        if (len >= 8) {
            var i = base
            let end32 = end - 32
            while (i <= end32) {
                let word = readWord8LE(data, i) | readWord8LE(data, i + 8) |
                    readWord8LE(data, i + 16) | readWord8LE(data, i + 24)
                if ((word & 0x8080_8080_8080_8080u64) != 0u64) {
                    return false
                }
                i += 32
            }
            let end8 = end - 8
            while (i < end8) {
                if ((readWord8LE(data, i) & 0x8080808080808080u64) != 0) {
                    return false
                }
                i += 8
            }
            return (readWord8LE(data, end8) & 0x8080808080808080u64) == 0
        }
        if (len >= 4) {
            return (readWord4LE(data, base) & 0x80808080u32) == 0 &&
                (readWord4LE(data, end - 4) & 0x80808080u32) == 0
        }
        if (len == 0) {
            return true
        }
        let b = arrayGetUnchecked<UInt8>(data, base) |
            arrayGetUnchecked<UInt8>(data, base + (len >> 1)) |
            arrayGetUnchecked<UInt8>(data, end - 1)
        return (b & 0x80u8) == 0
    }

    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public func isAscii(this @local?): Bool {
        let len = Int64(length)
        let base = Int64(start)
        let end = base + len
        let data = this.myData
        if (len >= 8) {
            var i = base
            let end32 = end - 32
            while (i <= end32) {
                if ((readWord8LE(data, i) & 0x8080808080808080u64) != 0 ||
                    (readWord8LE(data, i + 8) & 0x8080808080808080u64) != 0 ||
                    (readWord8LE(data, i + 16) & 0x8080808080808080u64) != 0 ||
                    (readWord8LE(data, i + 24) & 0x8080808080808080u64) != 0) {
                    return false
                }
                i += 32
            }
            let end8 = end - 8
            while (i < end8) {
                if ((readWord8LE(data, i) & 0x8080808080808080u64) != 0) {
                    return false
                }
                i += 8
            }
            return (readWord8LE(data, end8) & 0x8080808080808080u64) == 0
        }
        if (len >= 4) {
            return (readWord4LE(data, base) & 0x80808080u32) == 0 &&
                (readWord4LE(data, end - 4) & 0x80808080u32) == 0
        }
        if (len == 0) {
            return true
        }
        let b = arrayGetUnchecked<UInt8>(data, base) |
            arrayGetUnchecked<UInt8>(data, base + (len >> 1)) |
            arrayGetUnchecked<UInt8>(data, end - 1)
        return (b & 0x80u8) == 0
    }

    @Frozen
    public func isAsciiBlank(): Bool {
        let base = Int64(start)
        var end = base + size
        while (end - base >= 8) {
            end -= 8
            if (swarAsciiWhitespaceFlags(swarRead8(myData, end)) != 0x0101_0101_0101_0101u64) {
                return false
            }
        }
        for (i in end - 1..=base : -1) {
            if (!arrayGetUnchecked(this.myData, i).isAsciiWhiteSpace()) {
                return false
            }
        }
        return true
    }
    @Frozen
    @When[local_mode_api == "on"]
    public func isAsciiBlank(this @local?): Bool {
        let base = Int64(start)
        var end = base + size
        while (end - base >= 8) {
            end -= 8
            if (swarAsciiWhitespaceFlags(swarRead8Local(myData, end)) != 0x0101_0101_0101_0101u64) {
                return false
            }
        }
        for (i in end - 1..=base : -1) {
            if (!arrayGetUnchecked<UInt8>(this.myData, i).isAsciiWhiteSpace()) {
                return false
            }
        }
        true
    }

    @Frozen
    public func clone(): String {
        let newRawPtr = rawArrayAllocate<UInt8>(this.size)
        rawArrayInitByValue(newRawPtr, this.size, 0)
        intrinsicBuiltInCopyTo<UInt8>(this.myData, newRawPtr, Int64(start), 0, Int64(length))
        return String(newRawPtr, 0, length)
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave func clone(this @local!): String @local! {
        let newRawPtr = rawArrayAllocate2<UInt8>(this.size)
        rawArrayInitByValue(newRawPtr, this.size, 0)
        intrinsicBuiltInCopyTo<UInt8>(this.myData, newRawPtr, Int64(start), 0, Int64(length))
        String(newRawPtr, 0, length)
    }

    /**
     * Returns a String whose backing is the canonical byte array for this
     * content. Empty strings stay empty. A sliced String is first detached
     * from its larger backing. This value is not modified.
     */
    public func deduplicated(): String {
        if (length == 0) {
            return String.empty
        }
        let wholeBacking = start == 0u32 && Int64(length) == arraySize(myData)
        let candidate = if (wholeBacking) { this } else { clone() }
        return canonicalizeString(candidate)
    }

    /**
     * Use wyhash to generate a hash value for a string.
     */
    @Frozen
    @OverflowWrapping
    public func hashCode(): Int64 {
        return Int64(wyhash(myData, Int64(start), Int64(length), 0))
    }


    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave func hashCode(this @local!): Int64 {
        Int64(wyhash(myData, Int64(start), Int64(length), 0))
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public func hashCode(this @local?): Int64 {
        Int64(wyhash(myData, Int64(start), Int64(length), 0))
    }

    /**
     * Construct a string from a utf8-compliant bytecode sequence
     * @Param utf8Data - UTF8 bytecode sequence
     * @throws IllegalArgumentException If the array is an invalid UTF8 sequence
     * @return a String
     */
    @Frozen
    public static func fromUtf8(utf8Data: Array<UInt8>): String {
        let len = utf8Data.size
        if (len == 0) { return String.empty }
        let raw = utf8Data.rawptr
        let first = utf8Data.start
        let end = first + len
        // For short ASCII inputs cover both ends with overlapping loads.
        // Any high bit falls back to validation with the original offsets.
        let valid = match {
            case len >= 32 => checkUtf8Encoding(utf8Data)
            case len >= 16 =>
                let word = swarRead8(raw, first) | swarRead8(raw, first + 8) |
                    swarRead8(raw, end - 16) | swarRead8(raw, end - 8)
                (word & 0x8080_8080_8080_8080u64) == 0u64
            case len >= 8 => ((swarRead8(raw, first) | swarRead8(raw, end - 8)) & 0x8080_8080_8080_8080u64) == 0u64
            case len >= 4 => ((readWord4LE(raw, first) | readWord4LE(raw, end - 4)) & 0x8080_8080u32) == 0u32
            case _ => ((arrayGetUnchecked(raw, first) | arrayGetUnchecked(raw, first + (len >> 1)) |
                arrayGetUnchecked(raw, end - 1)) & 0x80u8) == 0u8
        }
        if (!valid) {
            checkInvalid(raw, first, end)
        }
        // The copy initializes every byte. Avoid zero-filling the array first.
        let bytes = rawArrayAllocate<UInt8>(len)
        intrinsicBuiltInCopyTo<UInt8>(raw, bytes, first, 0, len)
        return String(bytes)
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave static func fromUtf8(utf8Data: Array<UInt8> @local!): String @local! {
        checkInvalid(utf8Data.rawptr, utf8Data.start, utf8Data.start + utf8Data.size)
        return String(utf8Data.clone())
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave static func fromUtf8(utf8Data: Array<UInt8> @local?): String @local! {
        checkInvalid(utf8Data.rawptr, utf8Data.start, utf8Data.start + utf8Data.size)
        let ret: Array<UInt8> @local! = utf8Data.cloneToLocal()
        String(ret)
    }

    @Frozen
    public unsafe func rawData(): Array<Byte> {
        return Array<Byte>(myData, Int64(start), Int64(length))
    }

    @Frozen
    public unsafe static func fromUtf8Unchecked(utf8Data: Array<UInt8>): String {
        return String(utf8Data.clone())
    }

    @Frozen
    @When[local_mode_api == "on"]
    public exclave unsafe func rawData(this @local!): Array<Byte> @local! {
        Array<Byte>(myData, Int64(start), Int64(length))
    }

    @Frozen
    @When[local_mode_api == "on"]
    public exclave unsafe func rawData(this @local?): Array<Byte> @local? {
        Array<Byte>(myData, Int64(start), Int64(length))
    }

    @Frozen
    @When[local_mode_api == "on"]
    public exclave unsafe static func fromUtf8Unchecked(utf8Data: Array<UInt8> @local!): String @local! {
        // `fromUtf8Unchecked` keeps its copy semantics for every receiver mode: the caller may
        // still hold and mutate `utf8Data` after this returns (verified: adopting the array made
        // an existing string change when the buffer was rewritten). Use `withRawData` when the
        // no-copy contract is what you want.
        let ret: Array<UInt8> @local! = utf8Data.cloneToLocal()
        String(ret)
    }

    @Frozen
    @When[local_mode_api == "on"]
    public exclave unsafe static func fromUtf8Unchecked(utf8Data: Array<UInt8> @local?): String @local! {
        let ret: Array<UInt8> @local! = utf8Data.cloneToLocal()
        String(ret)
    }
    // Returns the index of the first occurrence of the specified byte.
    // Return `Option<Int64>.None` if the specified byte is absent.
    @Frozen
    public func indexOf(b: Byte): Option<Int64> {
        return match (indexOfImpl(b, 0)) {
            case -1 => None
            case val => Some(val)
        }
    }
    // The vectorIndexByte32 intrinsic has no @local? form; the @local? indexOf degrades to a byte-by-byte scan.
    @Frozen
    @When[local_mode_api == "on"]
    public func indexOf(this @local?, b: Byte): Option<Int64> {
        let base = Int64(start)
        let end = base + size
        for (i in base..end) {
            if (arrayGetUnchecked<UInt8>(this.myData, i) == b) {
                return Some<Int64>(i - base)
            }
        }
        return None<Int64>
    }

    // Returns the index of the first occurrence of the specified byte at or after the specified index.
    // Returns `Option<Int64>.None` if the specified byte is absent at or after the specified index.
    @Frozen
    public func indexOf(b: Byte, fromIndex: Int64): Option<Int64> {
        if (fromIndex >= size) {
            return None
        }
        let start = if (fromIndex < 0) { 0 } else { fromIndex }
        return match (indexOfImpl(b, start)) {
            case -1 => None
            case val => Some(val)
        }
    }

    // The parameter `fromIndex` should be [0..size) and will not be checked
    // Returns -1 if the specified byte is absent
    @Frozen
    private func indexOfImpl(b: Byte, fromIndex: Int64): Int64 {
        return if (IS_SIMD_SUPPORTED) {
            indexOfFast(b, fromIndex)
        } else {
            indexOfCommon(b, fromIndex)
        }
    }

    @Frozen
    @OverflowWrapping
    private func indexOfCommon(b: Byte, fromIndex: Int64): Int64 {
        for (i in fromIndex..size) {
            if (arrayGetUnchecked(this.myData, Int64(start) + i) == b) {
                return i
            }
        }
        return -1
    }

    @Frozen
    @OverflowWrapping
    private func indexOfFast(b: Byte, fromIndex: Int64): Int64 {
        var i = fromIndex
        let rawptr = this.myData
        var begin = Int64(this.start) + i
        let len = size
        while (i + 128 <= len) {
            let r0 = vectorIndexByte32(rawptr, begin, b)
            if (r0 != 32) {
                return i + r0
            }
            let r1 = vectorIndexByte32(rawptr, begin + 32, b)
            if (r1 != 32) {
                return i + 32 + r1
            }
            let r2 = vectorIndexByte32(rawptr, begin + 64, b)
            if (r2 != 32) {
                return i + 64 + r2
            }
            let r3 = vectorIndexByte32(rawptr, begin + 96, b)
            if (r3 != 32) {
                return i + 96 + r3
            }
            i += 128
            begin += 128
        }
        while (i + VECTOR_OFFSET_32 <= len) {
            let vecCmpRes: Int64 = vectorIndexByte32(rawptr, begin, b)
            if (vecCmpRes != 32) {
                return i + vecCmpRes
            }
            i += VECTOR_OFFSET_32
            begin += VECTOR_OFFSET_32
        }
        // Previously scanned lanes are known misses, so the final
        // vector may overlap them without changing the first match.
        if (i < len && i > fromIndex) {
            let tail = len - VECTOR_OFFSET_32
            let hit = vectorIndexByte32(rawptr, Int64(start) + tail, b)
            return if (hit == VECTOR_OFFSET_32) { -1 } else { tail + hit }
        }
        while (i + 8 <= len) {
            let flags = swarZeroByteFlags(swarRead8(rawptr, begin) ^ swarSplat(b))
            if (flags != 0u64) { return i + swarFirstFlag(flags) }
            begin += 8
            i += 8
        }
        for (j in i..len) {
            if (arrayGetUnchecked(rawptr, Int64(this.start) + j) == b) {
                return j
            }
        }
        return -1
    }

    // Returns the index of the first occurrence of the specified substring `str`.
    // Return `Option<Int64>.None` if `str` is absent.
    @Frozen
    public func indexOf(str: String): Option<Int64> {
        if (str.isEmpty()) {
            return Option<Int64>.Some(0)
        }
        if (str.size == 1) {
            return indexOf(arrayGetUnchecked(str.myData, Int64(str.start)))
        }
        var index: Int64 = indexOfString(str)
        if (index < 0) {
            return Option<Int64>.None
        }
        return Option<Int64>.Some(index)
    }

    // Returns the index of the first occurrence of the specified substring `str` at or after the specified index.
    // Return `Option<Int64>.None` if the specified string is absent at or after the specified index.
    @Frozen
    public func indexOf(str: String, fromIndex: Int64): Option<Int64> {
        if (str.length == 0) {
            if (fromIndex < 0) {
                return Option<Int64>.Some(0)
            } else if (fromIndex > size) {
                return Option<Int64>.None
            } else {
                return Option<Int64>.Some(fromIndex)
            }
        }
        if (str.size == 1) {
            return indexOf(arrayGetUnchecked(str.myData, Int64(str.start)), fromIndex)
        }
        if (fromIndex < 0) {
            return this.indexOf(str)
        } else if (fromIndex >= size) {
            return Option<Int64>.None
        }
        var index: Int64 = indexOfString(str, startIndex: fromIndex)
        if (index < 0) {
            return Option<Int64>.None
        }
        return Option<Int64>.Some(index)
    }

    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public func indexOf(this @local?, str: String @local?): Option<Int64> {
        let strSize = str.size
        if (strSize == 0) {
            return Some<Int64>(0)
        }
        if (this.size < strSize) {
            return None<Int64>
        }
        let index = indexOfSubstrLocal(this.myData, Int64(this.start), this.size, str.myData, Int64(str.start), strSize, 0)
        if (index < 0) {
            return None<Int64>
        }
        Some<Int64>(index)
    }

    // Returns the index of the last occurrence of the specified byte.
    // Return `Option<Int64>.None` if specified byte is absent.
    @Frozen
    public func lastIndexOf(b: Byte): Option<Int64> {
        return lastIndexOf(b, 0)
    }

    // Returns the index of the last occurrence of the specified byte at or after the specified index.
    // Return `Option<Int64>.None` if specified byte is absent at or after the specified index.
    @Frozen
    @OverflowWrapping
    public func lastIndexOf(b: Byte, fromIndex: Int64): Option<Int64> {
        if (fromIndex < 0) {
            return lastIndexOf(b, 0)
        } else if (fromIndex >= size) {
            return None
        }
        let base = Int64(start)
        let target = swarSplat(b)
        var end = size
        while (end - fromIndex >= 8) {
            end -= 8
            let diff = swarRead8(myData, base + end) ^ target
            if (swarHasZeroByte(diff)) {
                return Some(end + swarLastFlag(swarZeroByteFlags(diff)))
            }
        }
        for (i in end - 1..=fromIndex : -1) {
            if (arrayGetUnchecked(myData, Int64(start) + i) == b) {
                return i
            }
        }
        return None
    }

    // Returns the index of the last occurrence of the specified substring `str`.
    // Return `Option<Int64>.None` if specified substring is absent.
    @Frozen
    public func lastIndexOf(str: String): Option<Int64> {
        if (str.isEmpty()) {
            return Option<Int64>.Some(size)
        }
        if (str.size == 1) {
            return lastIndexOf(arrayGetUnchecked<UInt8>(str.myData, Int64(str.start)))
        }
        var index: Int64 = indexOfString(str, fromLast: true)
        if (index < 0) {
            return Option<Int64>.None
        }
        return Option<Int64>.Some(index)
    }

    // Returns the index of the last occurrence of the specified substring `str` at or after the specified index.
    // Return `Option<Int64>.None` if specified substring is absent at or after the specified index.
    // Search last substring from the beginning when 'fromIndex' is less than 0.
    @Frozen
    public func lastIndexOf(str: String, fromIndex: Int64): Option<Int64> {
        if (str.isEmpty()) {
            if (fromIndex > size) {
                return Option<Int64>.None
            } else {
                return Option<Int64>.Some(size)
            }
        }
        if (fromIndex < 0) {
            return this.lastIndexOf(str)
        } else if (fromIndex >= size) {
            return Option<Int64>.None
        }
        if (str.size == 1) {
            return lastIndexOf(arrayGetUnchecked<UInt8>(str.myData, Int64(str.start)), fromIndex)
        }
        var index: Int64 = indexOfString(str, startIndex: fromIndex, fromLast: true)
        if (index < 0) {
            return Option<Int64>.None
        }
        return Option<Int64>.Some(index)
    }

    // Returns the number of non-overlapping occurrences of the given substring `str` in the string.
    // If `str` is an empty string, returns the number of Unicode code points in this string + 1.
    @Frozen
    @OverflowWrapping
    public func count(str: String): Int64 {
        let strSize = Int64(str.length)
        if (strSize == 0) {
            return utf8RuneSize(myData, Int64(start), Int64(length)) + 1
        }
        if (strSize == 1) {
            let b = arrayGetUnchecked(str.myData, Int64(str.start))
            return countOfByte(myData, Int64(start), size, b)
        }
        let orgBase = Int64(start)
        let patBase = Int64(str.start)
        var total: Int64 = 0
        var cursor: Int64 = 0
        while (cursor <= size - strSize) {
            let pos = indexOfSubstr(myData, orgBase, size, str.myData, patBase, strSize, cursor)
            if (pos < 0) {
                break
            }
            total++
            cursor = pos + strSize
        }
        return total
    }

    /**
     * @return an array of strings which are the result of separating this string using the specified
     *         separator. If the separator is not empty and is absent in this string, returns an array
     *         which only contains this string. If the separator is empty, split after each character.
     *         If both this string and separator are empty, returns an empty array.
     * @throws OutOfMemoryError if failed to call `this.splitOfString`.
     */
    @Frozen
    public func split(str: String, removeEmpty!: Bool = false): Array<String> {
        if (size == 0) {
            return EMPTY_STRING_ARRAY
        }
        return this.splitOfString(str, -1, removeEmpty)
    }

    // Count segments before allocating the result array; slices share the source buffer.
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave func split(this @local!, str: String @local?, removeEmpty!: Bool = false): Array<String> @local! {
        if (size == 0) {
            return Array<String>()
        }
        let strLen: Int64 = str.size
        var i: Int64 = 0
        if (strLen == 0) {
            // Split at UTF-8 rune boundaries when the separator is empty.
            var count: Int64 = 0
            let runeEnd: Int64 = Int64(start) + Int64(length)
            i = 0
            while (i < size) {
                let (_, num): (Rune, Int64) = Rune.fromUtf8(myData, Int64(start) + i, runeEnd)
                count++
                i = i + num
            }
            let ret: Array<String> @local! = Array<String>(count, repeat: unsafe { String() @local! })
            var idx: Int64 = 0
            i = 0
            while (i < size) {
                let (_, num): (Rune, Int64) = Rune.fromUtf8(myData, Int64(start) + i, runeEnd)
                ret[idx] = String(myData, start + UInt32(i), UInt32(num)) @local!
                idx++
                i = i + num
            }
            return ret
        }
        // Count segments, including empty ones unless removeEmpty is set.
        let orgBase = Int64(start)
        let patBase = Int64(str.start)
        var segCount: Int64 = 0
        var segStart: Int64 = 0
        i = 0
        while (i <= size - strLen) {
            let pos = indexOfSubstrLocal(myData, orgBase, size, str.myData, patBase, strLen, i)
            if (pos < 0) {
                break
            }
            let segLen = pos - segStart
            if (!removeEmpty || segLen > 0) {
                segCount++
            }
            i = pos + strLen
            segStart = i
        }
        let tailLen = size - segStart
        if (!removeEmpty || tailLen > 0) {
            segCount++
        }
        // Use the same empty-segment rule as the counting pass.
        let ret: Array<String> @local! = Array<String>(segCount, repeat: unsafe { String() @local! })
        segStart = 0
        var fillIdx: Int64 = 0
        i = 0
        while (i <= size - strLen) {
            let pos = indexOfSubstrLocal(myData, orgBase, size, str.myData, patBase, strLen, i)
            if (pos < 0) {
                break
            }
            let segLen = pos - segStart
            if (!removeEmpty || segLen > 0) {
                ret[fillIdx] = String(myData, start + UInt32(segStart), UInt32(segLen)) @local!
                fillIdx++
            }
            i = pos + strLen
            segStart = i
        }
        let tailLen2 = size - segStart
        if (!removeEmpty || tailLen2 > 0) {
            ret[fillIdx] = String(myData, start + UInt32(segStart), UInt32(tailLen2)) @local!
        }
        ret
    }

    /**
     * @return an array of strings which are the result of separating this string using the specified
     *         separator with maximum split number `maxSplits`.
     * @throws OutOfMemoryError if failed to call `this.splitOfString`.
     */
    @Frozen
    public func split(str: String, maxSplits: Int64, removeEmpty!: Bool = false): Array<String> {
        if (size == 0 || maxSplits == 0) {
            return EMPTY_STRING_ARRAY
        }
        return this.splitOfString(str, maxSplits, removeEmpty)
    }

    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave func split(this @local!, str: String @local?, maxSplits: Int64, removeEmpty!: Bool = false): Array<String> @local! {
        if (size == 0 || maxSplits == 0) {
            return Array<String>()
        }
        let strLen: Int64 = str.size
        var i: Int64 = 0
        let unlimited: Bool = maxSplits < 0
        let emptyLimit: Int64 = if (!unlimited && maxSplits < size) { maxSplits } else { size }
        if (strLen == 0) {
            var count: Int64 = 0
            let runeEnd: Int64 = Int64(start) + Int64(length)
            i = 0
            while (i < size) {
                let (_, num): (Rune, Int64) = Rune.fromUtf8(myData, Int64(start) + i, runeEnd)
                count++
                i = i + num
            }
            let segTotal: Int64 = if (count < emptyLimit) { count } else { emptyLimit }
            let ret: Array<String> @local! = Array<String>(segTotal, repeat: unsafe { String() @local! })
            var idx: Int64 = 0
            i = 0
            while (i < size && idx < segTotal) {
                let (_, num): (Rune, Int64) = Rune.fromUtf8(myData, Int64(start) + i, runeEnd)
                if (idx == segTotal - 1) {
                    ret[idx] = String(myData, start + UInt32(i), UInt32(size - i)) @local!
                    idx++
                    break
                }
                ret[idx] = String(myData, start + UInt32(i), UInt32(num)) @local!
                idx++
                i = i + num
            }
            return ret
        }
        let orgBase = Int64(start)
        let patBase = Int64(str.start)
        var segCount: Int64 = 0
        var segStart: Int64 = 0
        i = 0
        while (i <= size - strLen) {
            let pos = indexOfSubstrLocal(myData, orgBase, size, str.myData, patBase, strLen, i)
            if (pos < 0) {
                break
            }
            let segLen = pos - segStart
            if (!removeEmpty || segLen > 0) {
                segCount++
            }
            i = pos + strLen
            segStart = i
        }
        let tailLen = size - segStart
        if (!removeEmpty || tailLen > 0) {
            segCount++
        }
        // The limit counts retained segments, so empty segments do not consume it.
        let resultCount = if (!unlimited && maxSplits < segCount) { maxSplits } else { segCount }
        let ret: Array<String> @local! = Array<String>(resultCount, repeat: unsafe { String() @local! })
        if (resultCount == 0) {
            return ret
        }
        if (maxSplits == 1) {
            ret[0] = String(myData, start, length) @local!
            return ret
        }
        segStart = 0
        var fillIdx: Int64 = 0
        i = 0
        while (i <= size - strLen) {
            let pos = indexOfSubstrLocal(myData, orgBase, size, str.myData, patBase, strLen, i)
            if (pos < 0) {
                break
            }
            let segLen = pos - segStart
            if (!removeEmpty || segLen > 0) {
                let itemLen = if (fillIdx == resultCount - 1 && segCount > resultCount) {
                    size - segStart
                } else {
                    segLen
                }
                ret[fillIdx] = String(myData, start + UInt32(segStart), UInt32(itemLen)) @local!
                fillIdx++
                if (fillIdx == resultCount) {
                    return ret
                }
            }
            i = pos + strLen
            segStart = i
        }
        let tailLen2 = size - segStart
        if (!removeEmpty || tailLen2 > 0) {
            ret[fillIdx] = String(myData, start + UInt32(segStart), UInt32(tailLen2)) @local!
        }
        ret
    }

    @Frozen
    public func lazySplit(str: String, removeEmpty!: Bool = false): Iterator<String> {
        if (size == 0) {
            return EMPTY_STRING_ARRAY.iterator()
        }
        return StringLazySplitIterator(unsafe { rawData() }, size, str, -1, removeEmpty)
    }

    @Frozen
    public func lazySplit(str: String, maxSplits: Int64, removeEmpty!: Bool = false): Iterator<String> {
        if (size == 0 || maxSplits == 0) {
            return EMPTY_STRING_ARRAY.iterator()
        }
        return StringLazySplitIterator(unsafe { rawData() }, size, str, maxSplits, removeEmpty)
    }

    @Frozen
    public func replace(old: String, new: String): String {
        if (size == 0) {
            if (old.size == 0) {
                return new
            } else {
                return this
            }
        }

        if (old.size == 0) {
            return insertString(new)
        } else {
            return replaceString(old, new)
        }
    }

    @Frozen
    @When[local_mode_api == "on"]
    public exclave func replace(this @local!, old: String @local?, new: String @local?): String @local! {
        let oldLen: Int64 = old.size
        let newLen: Int64 = new.size
        if (size == 0) {
            if (oldLen == 0) {
                return String(new)
            }
            return String() @local!
        }

        let base = Int64(start)
        let end = base + size
        let newStart = Int64(new.start)
        if (oldLen == 0) {
            var runeCount: Int64 = 0
            // Scan must start at the view origin: with pos starting at 0 the loop
            // walks the whole backing array up to start+length instead of just this
            // view. That inflates runeCount (so the result length and allocation are
            // sized by the backing array), and can make Rune.fromUtf8 fail when pos
            // lands inside a multi-byte character.
            var pos = base
            while (pos < end) {
                let (_, num): (Rune, Int64) = Rune.fromUtf8(myData, pos, end)
                runeCount++
                pos = pos + num
            }

            // Check the multiplication before allocating: with empty `old` the insertion count is
            // runeCount + 1, so a large `new` overflows the byte budget long before the UInt32
            // conversion at the end. Same guard as the plain `insertString`.
            let insertCount: Int64 = runeCount + 1
            let maxSize: Int64 = Int64(UInt32.Max) - size
            if (insertCount > 0 && newLen > maxSize / insertCount) {
                throw IllegalArgumentException("The size of String is too large.")
            }
            let newSize: Int64 = size + newLen * insertCount
            let newRawPtr = rawArrayAllocate2<UInt8>(newSize)
            rawArrayInitByValue(newRawPtr, newSize, 0)
            intrinsicBuiltInCopyTo<UInt8>(new.myData, newRawPtr, newStart, 0, newLen)
            var cursor = newLen
            pos = base
            while (pos < end) {
                let (_, num): (Rune, Int64) = Rune.fromUtf8(myData, pos, end)
                intrinsicBuiltInCopyTo<UInt8>(myData, newRawPtr, pos, cursor, num)
                cursor += num
                intrinsicBuiltInCopyTo<UInt8>(new.myData, newRawPtr, newStart, cursor, newLen)
                cursor += newLen
                pos += num
            }
            return String(newRawPtr, 0, UInt32(cursor))
        }

        let patBase = Int64(old.start)
        var count: Int64 = 0
        var relPos: Int64 = 0
        while (relPos <= size - oldLen) {
            let hit = indexOfSubstrLocal(myData, base, size, old.myData, patBase, oldLen, relPos)
            if (hit < 0) {
                break
            }
            count++
            relPos = hit + oldLen
        }
        if (count == 0) {
            return clone()
        }

        let resultLen: Int64 = size + (newLen - oldLen) * count
        if (resultLen > Int64(UInt32.Max)) {
            throw IllegalArgumentException("The size of String is too large.")
        }
        let resultPtr = rawArrayAllocate2<UInt8>(resultLen)
        rawArrayInitByValue(resultPtr, resultLen, 0)
        var cursor: Int64 = 0
        var srcRel: Int64 = 0
        relPos = 0
        while (relPos <= size - oldLen) {
            let hit = indexOfSubstrLocal(myData, base, size, old.myData, patBase, oldLen, relPos)
            if (hit < 0) {
                break
            }
            let unchanged = hit - srcRel
            if (unchanged > 0) {
                intrinsicBuiltInCopyTo<UInt8>(myData, resultPtr, base + srcRel, cursor, unchanged)
                cursor += unchanged
            }
            if (newLen > 0) {
                intrinsicBuiltInCopyTo<UInt8>(new.myData, resultPtr, newStart, cursor, newLen)
                cursor += newLen
            }
            relPos = hit + oldLen
            srcRel = relPos
        }
        let tail = size - srcRel
        if (tail > 0) {
            intrinsicBuiltInCopyTo<UInt8>(myData, resultPtr, base + srcRel, cursor, tail)
        }
        String(resultPtr, 0, UInt32(resultLen))
    }

    @Frozen
    @OverflowWrapping
    private func insertString(new: String): String {
        let newArr: Array<UInt8> = unsafe { new.rawData() }
        let newSize: Int64 = new.size
        var total: Int64 = this.count("")

        let maxSize = Int64(UInt32.Max) - size
        if (total > 0 && newSize > maxSize / total) {
            throw IllegalArgumentException("String size exceeds maximum allowed size '${UInt32.Max}'.")
        }

        let countSize: Int64 = size + newSize * total
        var itemArray: Array<UInt8> = Array<UInt8>(countSize, repeat: 0)
        var start: Int64 = 0
        var oneSize: Int64 = 0
        var i: Int64 = 0
        itemArray[..newSize] = newArr[..newSize]
        i += newSize
        let data = unsafe { rawData() }
        while (start < size) {
            oneSize = Rune.utf8Size(data, start)
            itemArray[i..(i + oneSize)] = data[start..(start + oneSize)]
            i += oneSize
            itemArray[i..(i + newSize)] = newArr[..newSize]
            i += newSize
            start += oneSize
        }
        return String(itemArray)
    }

    @Frozen
    @OverflowWrapping
    private func replaceString(old: String, new: String): String {
        let oldSize: Int64 = old.size
        if (oldSize > size) {
            return this
        }
        let newSize: Int64 = new.size
        if (oldSize == 1 && newSize == 1) {
            let target = arrayGetUnchecked<UInt8>(old.myData, Int64(old.start))
            let replacement = arrayGetUnchecked<UInt8>(new.myData, Int64(new.start))
            if (target == replacement) {
                return this
            }
            var pos = indexOfImpl(target, 0)
            if (pos < 0) {
                return this
            }
            // Replace matching lanes while copying. Both single-byte
            // strings are ASCII, so all offsets remain UTF-8 boundaries.
            let out = rawArrayAllocate<UInt8>(size)
            let base = Int64(start)
            if (pos > 0) {
                intrinsicBuiltInCopyTo<UInt8>(myData, out, base, 0, pos)
            }
            let mask = swarSplat(target)
            let delta = UInt64(target ^ replacement)
            while (pos + 8 <= size) {
                let word = swarRead8(myData, base + pos)
                let flags = swarZeroByteFlags(word ^ mask)
                swarWrite8(out, pos, word ^ (flags * delta))
                pos += 8
            }
            while (pos < size) {
                let b = arrayGetUnchecked(myData, base + pos)
                arraySetUnchecked(out, pos, if (b == target) { replacement } else { b })
                pos++
            }
            return String(out, 0, length)
        }
        let orgBase = Int64(this.start)
        let oldBase = Int64(old.start)
        var stackIdx = VArray<Int64, $32>(repeat: 0)
        var heapIdx = EMPTY_INT64_ARRAY
        var total: Int64 = 0
        var cursor: Int64 = 0
        if (oldSize == 1) {
            let b = arrayGetUnchecked<UInt8>(old.myData, oldBase)
            while (cursor < size) {
                let pos = indexOfImpl(b, cursor)
                if (pos < 0) {
                    break
                }
                if (total < 32) {
                    stackIdx[total] = pos
                } else {
                    let spillIdx = total - 32
                    if (spillIdx >= heapIdx.size) {
                        let nextCap = if (heapIdx.size == 0) { 64 } else { heapIdx.size << 1 }
                        let grown = Array<Int64>(nextCap, repeat: 0)
                        if (heapIdx.size > 0) {
                            heapIdx.copyTo(grown, 0, 0, heapIdx.size)
                        }
                        heapIdx = grown
                    }
                    heapIdx[spillIdx] = pos
                }
                total++
                cursor = pos + 1
            }
        } else {
            while (cursor <= size - oldSize) {
                let pos = indexOfSubstr(this.myData, orgBase, size, old.myData, oldBase, oldSize, cursor)
                if (pos < 0) {
                    break
                }
                if (total < 32) {
                    stackIdx[total] = pos
                } else {
                    let spillIdx = total - 32
                    if (spillIdx >= heapIdx.size) {
                        let nextCap = if (heapIdx.size == 0) { 64 } else { heapIdx.size << 1 }
                        let grown = Array<Int64>(nextCap, repeat: 0)
                        if (heapIdx.size > 0) {
                            heapIdx.copyTo(grown, 0, 0, heapIdx.size)
                        }
                        heapIdx = grown
                    }
                    heapIdx[spillIdx] = pos
                }
                total++
                cursor = pos + oldSize
            }
        }
        if (total == 0) {
            return this
        }

        let diff: Int64 = newSize - oldSize
        if (diff > 0) {
            let maxSize = Int64(UInt32.Max) - size
            if (diff > maxSize / total) {
                throw IllegalArgumentException("String size exceeds maximum allowed size '${UInt32.Max}'.")
            }
        }
        let countSize: Int64 = size + diff * total
        let outRaw = rawArrayAllocate<UInt8>(countSize)
        let newBase = Int64(new.start)
        var itemStart: Int64 = 0
        var orgStart: Int64 = 0
        let cached = if (total < 32) { total } else { 32 }
        for (i in 0..cached) {
            let index = stackIdx[i]
            let segLen = index - orgStart
            if (segLen > 0) {
                intrinsicBuiltInCopyTo<UInt8>(this.myData, outRaw, orgBase + orgStart, itemStart, segLen)
                itemStart += segLen
            }
            if (newSize > 0) {
                intrinsicBuiltInCopyTo<UInt8>(new.myData, outRaw, newBase, itemStart, newSize)
                itemStart += newSize
            }
            orgStart = index + oldSize
        }
        for (i in 32..total) {
            let index = heapIdx[i - 32]
            let segLen = index - orgStart
            if (segLen > 0) {
                intrinsicBuiltInCopyTo<UInt8>(this.myData, outRaw, orgBase + orgStart, itemStart, segLen)
                itemStart += segLen
            }
            if (newSize > 0) {
                intrinsicBuiltInCopyTo<UInt8>(new.myData, outRaw, newBase, itemStart, newSize)
                itemStart += newSize
            }
            orgStart = index + oldSize
        }
        let tailLen = size - orgStart
        if (tailLen > 0) {
            intrinsicBuiltInCopyTo<UInt8>(this.myData, outRaw, orgBase + orgStart, itemStart, tailLen)
        }
        return String(outRaw, 0u32, UInt32(countSize))
    }

    @Frozen
    @OverflowWrapping
    public func toAsciiLower(): String {
        let base = Int64(start)
        var i = 0
        while (i + 8 <= size) {
            let word = swarRead8(myData, base + i)
            let flags = swarAsciiRangeFlags(word, ASCII_A, ASCII_Z + 1)
            if (flags != 0u64) {
                let out = rawArrayAllocate<UInt8>(size)
                if (i > 0) {
                    intrinsicBuiltInCopyTo<UInt8>(myData, out, base, 0, i)
                }
                swarWrite8(out, i, word ^ (flags << 5))
                i += 8
                while (i + 8 <= size) {
                    let next = swarRead8(myData, base + i)
                    swarWrite8(out, i, next ^ (swarAsciiRangeFlags(next, ASCII_A, ASCII_Z + 1) << 5))
                    i += 8
                }
                // The final word may overlap the previous one. Always read the original.
                if (i < size) {
                    let tail = swarRead8(myData, base + size - 8)
                    swarWrite8(out, size - 8, tail ^ (swarAsciiRangeFlags(tail, ASCII_A, ASCII_Z + 1) << 5))
                }
                return String(out, 0, length)
            }
            i += 8
            // Skip unchanged blocks without branching on each word.
            while (i + 32 <= size) {
                let changes = swarAsciiRangeFlags(swarRead8(myData, base + i), ASCII_A, ASCII_Z + 1) |
                    swarAsciiRangeFlags(swarRead8(myData, base + i + 8), ASCII_A, ASCII_Z + 1) |
                    swarAsciiRangeFlags(swarRead8(myData, base + i + 16), ASCII_A, ASCII_Z + 1) |
                    swarAsciiRangeFlags(swarRead8(myData, base + i + 24), ASCII_A, ASCII_Z + 1)
                if (changes != 0u64) { break }
                i += 32
            }
        }
        while (i < size) {
            let c = arrayGetUnchecked(myData, base + i)
            if (c >= ASCII_A && c <= ASCII_Z) { break }
            i++
        }
        if (i == size) { return this }
        let out = rawArrayAllocate<UInt8>(size)
        if (i > 0) {
            intrinsicBuiltInCopyTo<UInt8>(myData, out, base, 0, i)
        }
        while (i < size) {
            let c = arrayGetUnchecked(myData, base + i)
            arraySetUnchecked(out, i, if (c >= ASCII_A && c <= ASCII_Z) { c ^ 0x20 } else { c })
            i++
        }
        return String(out, 0, length)
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave func toAsciiLower(this @local!): String @local! {
        let base = Int64(start)
        var first: Int64 = 0
        while (first + 8 <= size) {
            if (swarAsciiRangeFlags(swarRead8Local(myData, base + first), ASCII_A, ASCII_Z + 1) != 0u64) {
                break
            }
            first += 8
        }
        while (first < size) {
            let c = arrayGetUnchecked<UInt8>(myData, base + first)
            if (c >= ASCII_A && c <= ASCII_Z) {
                break
            }
            first++
        }
        if (first == size) {
            return this
        }
        let newRawPtr = rawArrayAllocate2<UInt8>(this.size)
        if (first > 0) {
            intrinsicBuiltInCopyTo<UInt8>(myData, newRawPtr, base, 0, first)
        }
        var i = first
        while (i + 8 <= size) {
            let word = swarRead8Local(myData, base + i)
            let flip = swarAsciiRangeFlags(word, ASCII_A, ASCII_Z + 1) << 5
            swarWrite8Local(newRawPtr, i, word ^ flip)
            i += 8
        }
        while (i < size) {
            let c = arrayGetUnchecked<UInt8>(myData, base + i)
            arraySetUnchecked(newRawPtr, i, if (ASCII_A <= c && c <= ASCII_Z) {
                c + ASCII_UPPER_LOWER_DIFFERENCE
            } else {
                c
            })
            i++
        }
        String(newRawPtr, 0, length)
    }

    @Frozen
    @OverflowWrapping
    public func toAsciiUpper(): String {
        let base = Int64(start)
        var i = 0
        while (i + 8 <= size) {
            let word = swarRead8(myData, base + i)
            let flags = swarAsciiRangeFlags(word, ASCII_a, ASCII_z + 1)
            if (flags != 0u64) {
                let out = rawArrayAllocate<UInt8>(size)
                if (i > 0) {
                    intrinsicBuiltInCopyTo<UInt8>(myData, out, base, 0, i)
                }
                swarWrite8(out, i, word ^ (flags << 5))
                i += 8
                while (i + 8 <= size) {
                    let next = swarRead8(myData, base + i)
                    swarWrite8(out, i, next ^ (swarAsciiRangeFlags(next, ASCII_a, ASCII_z + 1) << 5))
                    i += 8
                }
                // The final word may overlap the previous one. Always read the original.
                if (i < size) {
                    let tail = swarRead8(myData, base + size - 8)
                    swarWrite8(out, size - 8, tail ^ (swarAsciiRangeFlags(tail, ASCII_a, ASCII_z + 1) << 5))
                }
                return String(out, 0, length)
            }
            i += 8
            // Skip unchanged blocks without branching on each word.
            while (i + 32 <= size) {
                let changes = swarAsciiRangeFlags(swarRead8(myData, base + i), ASCII_a, ASCII_z + 1) |
                    swarAsciiRangeFlags(swarRead8(myData, base + i + 8), ASCII_a, ASCII_z + 1) |
                    swarAsciiRangeFlags(swarRead8(myData, base + i + 16), ASCII_a, ASCII_z + 1) |
                    swarAsciiRangeFlags(swarRead8(myData, base + i + 24), ASCII_a, ASCII_z + 1)
                if (changes != 0u64) { break }
                i += 32
            }
        }
        while (i < size) {
            let c = arrayGetUnchecked(myData, base + i)
            if (c >= ASCII_a && c <= ASCII_z) { break }
            i++
        }
        if (i == size) { return this }
        let out = rawArrayAllocate<UInt8>(size)
        if (i > 0) {
            intrinsicBuiltInCopyTo<UInt8>(myData, out, base, 0, i)
        }
        while (i < size) {
            let c = arrayGetUnchecked(myData, base + i)
            arraySetUnchecked(out, i, if (c >= ASCII_a && c <= ASCII_z) { c ^ 0x20 } else { c })
            i++
        }
        return String(out, 0, length)
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave func toAsciiUpper(this @local!): String @local! {
        let base = Int64(start)
        var first: Int64 = 0
        while (first + 8 <= size) {
            if (swarAsciiRangeFlags(swarRead8Local(myData, base + first), ASCII_a, ASCII_z + 1) != 0u64) {
                break
            }
            first += 8
        }
        while (first < size) {
            let c = arrayGetUnchecked<UInt8>(myData, base + first)
            if (c >= ASCII_a && c <= ASCII_z) {
                break
            }
            first++
        }
        if (first == size) {
            return this
        }
        let newRawPtr = rawArrayAllocate2<UInt8>(this.size)
        if (first > 0) {
            intrinsicBuiltInCopyTo<UInt8>(myData, newRawPtr, base, 0, first)
        }
        var i = first
        while (i + 8 <= size) {
            let word = swarRead8Local(myData, base + i)
            let flip = swarAsciiRangeFlags(word, ASCII_a, ASCII_z + 1) << 5
            swarWrite8Local(newRawPtr, i, word ^ flip)
            i += 8
        }
        while (i < size) {
            let c = arrayGetUnchecked<UInt8>(myData, base + i)
            arraySetUnchecked(newRawPtr, i, if (ASCII_a <= c && c <= ASCII_z) {
                c - ASCII_UPPER_LOWER_DIFFERENCE
            } else {
                c
            })
            i++
        }
        String(newRawPtr, 0, length)
    }

    @Frozen
    @OverflowWrapping
    public func toAsciiTitle(): String {
        var i: Int64 = 0
        let newRawPtr = rawArrayAllocate<UInt8>(this.size)
        rawArrayInitByValue(newRawPtr, this.size, 0)
        var next: Bool = true
        while (i < size) {
            var c: UInt8 = arrayGetUnchecked(this.myData, i + Int64(start))
            arraySetUnchecked(newRawPtr, i, c)
            if (ASCII_a <= c && c <= ASCII_z) {
                if (next) {
                    arraySetUnchecked(newRawPtr, i, c - ASCII_UPPER_LOWER_DIFFERENCE)
                    next = false
                }
            } else if (ASCII_A <= c && c <= ASCII_Z) {
                if (!next) {
                    arraySetUnchecked(newRawPtr, i, c + ASCII_UPPER_LOWER_DIFFERENCE)
                } else {
                    next = false
                }
            } else {
                next = true
            }
            i++
        }
        return String(newRawPtr, 0, length)
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave func toAsciiTitle(this @local!): String @local! {
        var i: Int64 = 0
        let newRawPtr = rawArrayAllocate2<UInt8>(this.size)
        rawArrayInitByValue(newRawPtr, this.size, 0)
        var next: Bool = true
        while (i < size) {
            var c = arrayGetUnchecked(this.myData, i + Int64(start))
            arraySetUnchecked(newRawPtr, i, c)
            if (ASCII_a <= c && c <= ASCII_z) {
                if (next) {
                    arraySetUnchecked(newRawPtr, i, c - ASCII_UPPER_LOWER_DIFFERENCE)
                    next = false
                }
            } else if (ASCII_A <= c && c <= ASCII_Z) {
                if (!next) {
                    arraySetUnchecked(newRawPtr, i, c + ASCII_UPPER_LOWER_DIFFERENCE)
                } else {
                    next = false
                }
            } else {
                next = true
            }
            i++
        }
        String(newRawPtr, 0, length)
    }

    @Frozen
    public func trimAscii(): String {
        this.trimAsciiStart().trimAsciiEnd()
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave func trimAscii(this @local!): String @local! {
        trimAsciiStart().trimAsciiEnd()
    }

    @Frozen
    @OverflowWrapping
    public func trimAsciiStart(): String {
        let base = Int64(this.start)
        var trimStart: Int64 = 0
        while (trimStart + 8 <= size &&
            swarAsciiWhitespaceFlags(swarRead8(myData, base + trimStart)) == 0x0101_0101_0101_0101u64) {
            trimStart += 8
        }
        while (trimStart < size && arrayGetUnchecked<UInt8>(myData, base + trimStart).isAsciiWhiteSpace()) {
            trimStart++
        }
        if (trimStart == size) {
            return String.empty
        }
        String(myData, this.start + UInt32(trimStart), length - UInt32(trimStart))
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave func trimAsciiStart(this @local!): String @local! {
        let base = Int64(this.start)
        var trimStart: Int64 = 0
        while (trimStart + 8 <= size &&
            swarAsciiWhitespaceFlags(swarRead8Local(myData, base + trimStart)) == 0x0101_0101_0101_0101u64) {
            trimStart += 8
        }
        while (trimStart < size && arrayGetUnchecked<UInt8>(myData, base + trimStart).isAsciiWhiteSpace()) {
            trimStart++
        }
        if (trimStart == size) {
            return String() @local!
        }
        String(myData, this.start + UInt32(trimStart), length - UInt32(trimStart))
    }

    @Frozen
    @OverflowWrapping
    public func trimAsciiEnd(): String {
        let base = Int64(this.start)
        var trimEnd = size
        while (trimEnd >= 8 &&
            swarAsciiWhitespaceFlags(swarRead8(myData, base + trimEnd - 8)) == 0x0101_0101_0101_0101u64) {
            trimEnd -= 8
        }
        while (trimEnd > 0 && arrayGetUnchecked<UInt8>(myData, base + trimEnd - 1).isAsciiWhiteSpace()) {
            trimEnd--
        }
        if (trimEnd == 0) {
            return String.empty
        }
        String(myData, this.start, UInt32(trimEnd))
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave func trimAsciiEnd(this @local!): String @local! {
        let base = Int64(this.start)
        var trimEnd = size
        while (trimEnd >= 8 &&
            swarAsciiWhitespaceFlags(swarRead8Local(myData, base + trimEnd - 8)) == 0x0101_0101_0101_0101u64) {
            trimEnd -= 8
        }
        while (trimEnd > 0 && arrayGetUnchecked<UInt8>(myData, base + trimEnd - 1).isAsciiWhiteSpace()) {
            trimEnd--
        }
        if (trimEnd == 0) {
            return String() @local!
        }
        String(myData, this.start, UInt32(trimEnd))
    }

    @Frozen
    @OverflowWrapping
    public func trimStart(set: Array<Rune>): String {
        var start = Int64(this.start)
        let end = start + Int64(this.length)
        var trim = false
        while (start < end) {
            let (rune, utf8Size) = Rune.fromUtf8(myData, start, end)
            for (i in 0..set.size) {
                if (set[i] == rune) {
                    start += utf8Size
                    trim = true
                    break
                }
                trim = false
            }
            if (!trim) {
                return String(myData, UInt32(start), UInt32(end - start))
            }
        }
        return String.empty
    }

    @Frozen
    public func trimEnd(set: Array<Rune>): String {
        String(toRuneArray().trimEnd(set))
    }

    @Frozen
    public func trimStart(set: String): String {
        trimStart(set.toRuneArray())
    }

    @Frozen
    public func trimEnd(set: String): String {
        trimEnd(set.toRuneArray())
    }

    @Frozen
    public func trimStart(predicate: (Rune) -> Bool): String {
        var start = this.start
        var end = start + this.length
        while (start < end) {
            let (rune, utf8Size) = Rune.fromUtf8(myData, Int64(start), Int64(end))
            if (!predicate(rune)) {
                return String(myData, start, end - start)
            }
            start += UInt32(utf8Size)
        }
        return String.empty
    }

    @Frozen
    public func trimEnd(predicate: (Rune) -> Bool): String {
        return String(toRuneArray().trimEnd(predicate))
    }

    @Frozen
    public func removePrefix(prefix: String): String {
        if (this.startsWith(prefix)) {
            return this[prefix.size..]
        }
        return this
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave func removePrefix(this @local!, prefix: String @local?): String @local! {
        if (this.startsWith(prefix)) {
            return String(this.myData, this.start + UInt32(prefix.size), this.length - UInt32(prefix.size))
        }
        this
    }

    @Frozen
    public func removeSuffix(suffix: String): String {
        if (this.endsWith(suffix)) {
            return this[0..this.size - suffix.size]
        }
        return this
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave func removeSuffix(this @local!, suffix: String @local?): String @local! {
        if (this.endsWith(suffix)) {
            return String(this.myData, this.start, this.length - UInt32(suffix.size))
        }
        this
    }

    @Frozen
    public func contains(str: String): Bool {
        if (str.isEmpty()) {
            return true
        }
        match (this.indexOf(str)) {
            case None => false
            case _ => true
        }
    }
    @Frozen
    @When[local_mode_api == "on"]
    public func contains(this @local?, str: String @local?): Bool {
        // Empty pattern and over-long pattern are already handled by `indexOf`.
        this.indexOf(str).isSome()
    }

    // Returns true if and only if this string starts with the given `prefix`.
    @Frozen
    @OverflowWrapping
    public func startsWith(prefix: String): Bool {
        let strLen: Int64 = prefix.size
        if (strLen == 0) {
            return true
        }
        if (size < strLen) {
            return false
        }
        if (intrinsicRefEqRawArray(myData, prefix.myData) && Int64(this.start) == Int64(prefix.start)) {
            return true
        }
        return equalBlocks(this.myData, Int64(this.start), prefix.myData, Int64(prefix.start), strLen)
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave func startsWith(this @local!, prefix: String @local?): Bool {
        let strLen: Int64 = prefix.size
        if (strLen == 0) {
            return true
        }
        if (size < strLen) {
            return false
        }
        compareBytes(this.myData, Int64(this.start), prefix.myData, Int64(prefix.start), strLen) == 0
    }

    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public func startsWith(this @local?, prefix: String @local?): Bool {
        let strLen: Int64 = prefix.size
        if (strLen == 0) {
            return true
        }
        if (size < strLen) {
            return false
        }
        compareBytes(this.myData, Int64(this.start), prefix.myData, Int64(prefix.start), strLen) == 0
    }

    // Returns true if and only if this string ends with the given `suffix`.
    @Frozen
    @OverflowWrapping
    public func endsWith(suffix: String): Bool {
        let strLen: Int64 = suffix.size
        if (strLen == 0) {
            return true
        }
        if (size < strLen) {
            return false
        }
        let distance: Int64 = size - strLen
        if (intrinsicRefEqRawArray(myData, suffix.myData) && Int64(this.start) + distance == Int64(suffix.start)) {
            return true
        }
        return equalBlocks(this.myData, Int64(this.start) + distance, suffix.myData, Int64(suffix.start), strLen)
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave func endsWith(this @local!, suffix: String @local?): Bool {
        let strLen: Int64 = suffix.size
        if (strLen == 0) {
            return true
        }
        if (size < strLen) {
            return false
        }
        let distance: Int64 = size - strLen
        compareBytes(this.myData, Int64(this.start) + distance, suffix.myData, Int64(suffix.start), strLen) == 0
    }

    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public func endsWith(this @local?, suffix: String @local?): Bool {
        let strLen: Int64 = suffix.size
        if (strLen == 0) {
            return true
        }
        if (size < strLen) {
            return false
        }
        let distance: Int64 = size - strLen
        compareBytes(this.myData, Int64(this.start) + distance, suffix.myData, Int64(suffix.start), strLen) == 0
    }

    /**
     * @return a new string which is the result of padding zero or more `padding` to this string on the left.
     * @throws IllegalArgumentException if `totalWidth` < 0.
     */
    @Frozen
    public func padStart(totalWidth: Int64, padding!: String = " "): String {
        // Left padding validates width before inspecting the padding bytes.
        if (totalWidth < 0) {
            throw IllegalArgumentException("Invalid argument 'totalWidth': expected a non-negative value, got '${totalWidth}'.")
        }
        if (totalWidth == 0 || this.size > totalWidth) {
            return this
        }
        // Padding length is based on the UTF-8 byte count stored by String.
        let runeLen = padding.size
        // Empty padding cannot advance the prefix fill loop.
        if (runeLen == 0) {
            throw IllegalArgumentException("Padding string cannot be empty.")
        }
        if (totalWidth > Int64(UInt32.Max)) {
            throw IllegalArgumentException("String size '${totalWidth}' exceeds maximum allowed size '${UInt32.Max}'.")
        }
        if (runeLen == 1) {
            let byte = arrayGetUnchecked(padding.myData, Int64(padding.start))
            let bytes = Array<Byte>(totalWidth, repeat: byte)
            intrinsicBuiltInCopyTo<UInt8>(this.myData, bytes.rawptr, Int64(this.start), totalWidth - this.size, this.size)
            return String(bytes)
        }
        let padLen: Int64 = (totalWidth - this.size + runeLen - 1) / runeLen
        let totalBytes: Int64 = runeLen * padLen + size
        if (totalBytes > Int64(UInt32.Max)) {
            throw IllegalArgumentException("String size '${totalBytes}' exceeds maximum allowed size '${UInt32.Max}'.")
        }

        // padStart reserves the whole result before writing padding and source bytes.
        // Build the prefix padding before appending the receiver bytes.
        var itemBytes: Array<UInt8> = Array<UInt8>(totalBytes, repeat: 0)
        var k: Int64 = 0
        let paddingdata = unsafe { padding.rawData() }
        for (_ in 0..padLen) {
            itemBytes[k..(k + padding.size)] = paddingdata
            k += runeLen
        }
        itemBytes[k..(k + size)] = unsafe { this.rawData() }
        return String(itemBytes)
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave func padStart(this @local!, totalWidth: Int64, padding!: String @local? = " "): String @local! {
        if (totalWidth < 0) {
            throw IllegalArgumentException("Negative totalWidth.")
        }
        if (totalWidth == 0 || this.size > totalWidth) {
            return this
        }
        let runeLen = padding.size
        if (runeLen == 0) {
            throw IllegalArgumentException("Padding string cannot be empty.")
        }
        if (totalWidth > Int64(UInt32.Max)) {
            throw IllegalArgumentException("The size of String is too large.")
        }
        let padLen: Int64 = (totalWidth - this.size + runeLen - 1) / runeLen
        let totalBytes: Int64 = runeLen * padLen + size
        if (totalBytes > Int64(UInt32.Max)) {
            throw IllegalArgumentException("The size of String is too large.")
        }

        let newRawPtr = rawArrayAllocate2<UInt8>(totalBytes)
        rawArrayInitByValue(newRawPtr, totalBytes, 0)
        var k: Int64 = 0
        for (_ in 0..padLen) {
            intrinsicBuiltInCopyTo<UInt8>(padding.myData, newRawPtr, Int64(padding.start), k, runeLen)
            k += runeLen
        }
        intrinsicBuiltInCopyTo<UInt8>(this.myData, newRawPtr, Int64(start), k, size)
        String(newRawPtr, 0, UInt32(totalBytes))
    }

    /**
     * @return a new string which is the result of padding zero or more `padding` to this string on the right.
     * @throws IllegalArgumentException if `totalWidth` < 0.
     */
    @Frozen
    public func padEnd(totalWidth: Int64, padding!: String = " "): String {
        // Right padding keeps the receiver bytes at the beginning of the result.
        if (totalWidth < 0) {
            throw IllegalArgumentException("Invalid argument 'totalWidth': expected a non-negative value, got '${totalWidth}'.")
        }
        if (totalWidth == 0 || this.size > totalWidth) {
            return this
        }
        // Padding is measured in bytes because String stores UTF-8 data.
        let runeLen = padding.size
        if (runeLen == 0) {
            throw IllegalArgumentException("Padding string cannot be empty.")
        }
        if (totalWidth > Int64(UInt32.Max)) {
            throw IllegalArgumentException("String size '${totalWidth}' exceeds maximum allowed size '${UInt32.Max}'.")
        }
        let padLen: Int64 = (totalWidth - this.size + runeLen - 1) / runeLen
        let totalBytes: Int64 = runeLen * padLen + size
        if (totalBytes > Int64(UInt32.Max)) {
            throw IllegalArgumentException("String size '${totalBytes}' exceeds maximum allowed size '${UInt32.Max}'.")
        }

        // Copy the original bytes first, then append repeated padding bytes.
        var itemBytes: Array<UInt8> = Array<UInt8>(totalBytes, repeat: 0)
        itemBytes[..size] = unsafe { this.rawData() }
        var k: Int64 = size
        let paddingdata = unsafe { padding.rawData() }
        for (_ in 0..padLen) {
            itemBytes[k..(k + padding.size)] = paddingdata
            k += runeLen
        }
        return String(itemBytes)
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave func padEnd(this @local!, totalWidth: Int64, padding!: String @local? = " "): String @local! {
        if (totalWidth < 0) {
            throw IllegalArgumentException("Negative totalWidth.")
        }
        if (totalWidth == 0 || this.size > totalWidth) {
            return this
        }
        let runeLen = padding.size
        if (runeLen == 0) {
            throw IllegalArgumentException("Padding string cannot be empty.")
        }
        if (totalWidth > Int64(UInt32.Max)) {
            throw IllegalArgumentException("The size of String is too large.")
        }
        let padLen: Int64 = (totalWidth - this.size + runeLen - 1) / runeLen
        let totalBytes: Int64 = runeLen * padLen + size
        if (totalBytes > Int64(UInt32.Max)) {
            throw IllegalArgumentException("The size of String is too large.")
        }

        let newRawPtr = rawArrayAllocate2<UInt8>(totalBytes)
        rawArrayInitByValue(newRawPtr, totalBytes, 0)
        var k: Int64 = 0
        intrinsicBuiltInCopyTo<UInt8>(this.myData, newRawPtr, Int64(start), k, size)
        k += size
        for (_ in 0..padLen) {
            intrinsicBuiltInCopyTo<UInt8>(padding.myData, newRawPtr, Int64(padding.start), k, runeLen)
            k += runeLen
        }
        String(newRawPtr, 0, UInt32(totalBytes))
    }

    @Frozen
    @OverflowWrapping
    public func equalsIgnoreAsciiCase(other: String): Bool {
        if (this.length != other.length) {
            return false
        }
        var idx1 = Int64(this.start)
        var idx2 = Int64(other.start)
        while (idx1 < Int64(this.start + this.length)) {
            let b1 = arrayGetUnchecked(this.myData, idx1)
            let b2 = arrayGetUnchecked(other.myData, idx2)
            if (!byteEqualsIgnoreAsciiCase(b1, b2)) {
                return false
            }
            idx1++
            idx2++
        }
        return true
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public func equalsIgnoreAsciiCase(this @local?, other: String @local?): Bool {
        if (this.length != other.length) {
            return false
        }
        var idx1 = Int64(this.start)
        var idx2 = Int64(other.start)
        while (idx1 < Int64(this.start + this.length)) {
            let b1 = arrayGetUnchecked<UInt8>(this.myData, idx1)
            let b2 = arrayGetUnchecked<UInt8>(other.myData, idx2)
            if (!byteEqualsIgnoreAsciiCase(b1, b2)) {
                return false
            }
            idx1++
            idx2++
        }
        true
    }

    @Frozen
    private func byteEqualsIgnoreAsciiCase(b1: Byte, b2: Byte): Bool {
        if (b1 == b2) {
            return true
        }
        // b1 in 'A' ~ 'Z', and the lower case of b1 equals to b2
        if (b1 >= b'A' && b1 <= b'Z' && (b1 + ASCII_UPPER_TO_LOWER_DIFF) == b2) {
            return true
        }
        if (b2 >= b'A' && b2 <= b'Z' && (b2 + ASCII_UPPER_TO_LOWER_DIFF) == b1) {
            return true
        }
        return false
    }
    @When[local_mode_api == "on"]
    @Frozen
    private func byteEqualsIgnoreAsciiCase(this @local?, b1: Byte, b2: Byte): Bool {
        if (b1 == b2) {
            return true
        }
        // b1 in 'A' ~ 'Z', and the lower case of b1 equals to b2
        if (b1 >= b'A' && b1 <= b'Z' && (b1 + ASCII_UPPER_TO_LOWER_DIFF) == b2) {
            return true
        }
        if (b2 >= b'A' && b2 <= b'Z' && (b2 + ASCII_UPPER_TO_LOWER_DIFF) == b1) {
            return true
        }
        return false
    }

    // compare `num` bytes of ptr1[start1..] to ptr2[start2..],
    // returning zero if they are all equal
    // or a positive value representing ptr1[start1..] is greater
    @Frozen
    static const func compareBytes(ptr1: RawArray<Byte>, start1: Int64, ptr2: RawArray<Byte>, start2: Int64, num: Int64): Int64 {
        return if (IS_SIMD_SUPPORTED) {
            compareBytesFast(ptr1, start1, ptr2, start2, num)
        } else {
            compareBytesCommon(ptr1, start1, ptr2, start2, num)
        }
    }

    @Frozen
    @OverflowWrapping
    static const func compareBytesCommon(ptr1: RawArray<Byte>, start1: Int64,
                                    ptr2: RawArray<Byte>, start2: Int64, num: Int64): Int64 {
        var offset1 = start1
        var offset2 = start2
        for (_ in 0..num) {
            let b1 = arrayGetUnchecked(ptr1, offset1)
            let b2 = arrayGetUnchecked(ptr2, offset2)
            if (b1 != b2) {
                return if (b1 > b2) { 1 } else { -1 }
            }
            offset1++
            offset2++
        }
        return 0
    }

    // Little-endian word loads for equality checks where byte order is irrelevant.
    @Frozen
    @OverflowWrapping
    private static const func readU32LE(data: RawArray<Byte>, offset: Int64): UInt32 {
        return UInt32(arrayGetUnchecked(data, offset)) |
            (UInt32(arrayGetUnchecked(data, offset + 1)) << 8) |
            (UInt32(arrayGetUnchecked(data, offset + 2)) << 16) |
            (UInt32(arrayGetUnchecked(data, offset + 3)) << 24)
    }

    @Frozen
    @OverflowWrapping
    private static const func readU64LE(data: RawArray<Byte>, offset: Int64): UInt64 {
        return UInt64(arrayGetUnchecked(data, offset)) |
            (UInt64(arrayGetUnchecked(data, offset + 1)) << 8) |
            (UInt64(arrayGetUnchecked(data, offset + 2)) << 16) |
            (UInt64(arrayGetUnchecked(data, offset + 3)) << 24) |
            (UInt64(arrayGetUnchecked(data, offset + 4)) << 32) |
            (UInt64(arrayGetUnchecked(data, offset + 5)) << 40) |
            (UInt64(arrayGetUnchecked(data, offset + 6)) << 48) |
            (UInt64(arrayGetUnchecked(data, offset + 7)) << 56)
    }

    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    private static const func readU32LELocal(data: RawArray<Byte> @local?, offset: Int64): UInt32 {
        return UInt32(arrayGetUnchecked<Byte>(data, offset)) |
            (UInt32(arrayGetUnchecked<Byte>(data, offset + 1)) << 8) |
            (UInt32(arrayGetUnchecked<Byte>(data, offset + 2)) << 16) |
            (UInt32(arrayGetUnchecked<Byte>(data, offset + 3)) << 24)
    }

    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    private static const func readU64LELocal(data: RawArray<Byte> @local?, offset: Int64): UInt64 {
        return UInt64(arrayGetUnchecked<Byte>(data, offset)) |
            (UInt64(arrayGetUnchecked<Byte>(data, offset + 1)) << 8) |
            (UInt64(arrayGetUnchecked<Byte>(data, offset + 2)) << 16) |
            (UInt64(arrayGetUnchecked<Byte>(data, offset + 3)) << 24) |
            (UInt64(arrayGetUnchecked<Byte>(data, offset + 4)) << 32) |
            (UInt64(arrayGetUnchecked<Byte>(data, offset + 5)) << 40) |
            (UInt64(arrayGetUnchecked<Byte>(data, offset + 6)) << 48) |
            (UInt64(arrayGetUnchecked<Byte>(data, offset + 7)) << 56)
    }

    // Use byte loads so unaligned slices are valid on every target. Packing in
    // big-endian order lets an unsigned word comparison preserve byte order.
    @Frozen
    @OverflowWrapping
    private static const func readWord(data: RawArray<Byte>, offset: Int64): UInt64 {
        return UInt64(arrayGetUnchecked(data, offset)) << 56 |
            UInt64(arrayGetUnchecked(data, offset + 1)) << 48 |
            UInt64(arrayGetUnchecked(data, offset + 2)) << 40 |
            UInt64(arrayGetUnchecked(data, offset + 3)) << 32 |
            UInt64(arrayGetUnchecked(data, offset + 4)) << 24 |
            UInt64(arrayGetUnchecked(data, offset + 5)) << 16 |
            UInt64(arrayGetUnchecked(data, offset + 6)) << 8 |
            UInt64(arrayGetUnchecked(data, offset + 7))
    }

    @Frozen
    @OverflowWrapping
    private static const func compareShort(ptr1: RawArray<Byte>, start1: Int64,
                                          ptr2: RawArray<Byte>, start2: Int64, num: Int64): Int64 {
        if (num < 8) {
            return compareBytesCommon(ptr1, start1, ptr2, start2, num)
        }
        let last = num - 8
        var i = 0
        while (true) {
            let a = readWord(ptr1, start1 + i)
            let b = readWord(ptr2, start2 + i)
            if (a != b) {
                return if (a < b) { -1 } else { 1 }
            }
            if (i == last) {
                break
            }
            i = if (i + 8 < last) { i + 8 } else { last }
        }
        return 0
    }

    @Frozen
    @OverflowWrapping
    static const func compareBytesFast(ptr1: RawArray<Byte>, start1: Int64,
                                      ptr2: RawArray<Byte>, start2: Int64, num: Int64): Int64 {
        if (intrinsicRefEqRawArray(ptr1, ptr2) && start1 == start2) {
            return 0
        }
        if (num < VECTOR_OFFSET_32) {
            return compareShort(ptr1, start1, ptr2, start2, num)
        }
        let diff = firstDifference(ptr1, start1, ptr2, start2, num)
        if (diff == num) {
            return 0
        }
        return Int64(arrayGetUnchecked(ptr1, start1 + diff)) - Int64(arrayGetUnchecked(ptr2, start2 + diff))
    }

    // Retain the mismatching lane so ordering never needs a second vector load.
    @Frozen
    @OverflowWrapping
    private static const func blockDifference(a: RawArray<Byte>, x: Int64, b: RawArray<Byte>, y: Int64): Int64 {
        let d0 = vectorCompare32(a, x, b, y)
        if (d0 != 32) {
            return d0
        }
        let d1 = vectorCompare32(a, x + 32, b, y + 32)
        if (d1 != 32) {
            return 32 + d1
        }
        let d2 = vectorCompare32(a, x + 64, b, y + 64)
        if (d2 != 32) {
            return 64 + d2
        }
        let d3 = vectorCompare32(a, x + 96, b, y + 96)
        if (d3 != 32) {
            return 96 + d3
        }
        return 128
    }

    // Both callers have already checked SIMD support and at least one full vector.
    @Frozen
    @OverflowWrapping
    private static const func firstDifference(a: RawArray<Byte>, x: Int64, b: RawArray<Byte>, y: Int64,
                                             count: Int64): Int64 {
        var i = 0
        while (i + 128 <= count) {
            let diff = blockDifference(a, x + i, b, y + i)
            if (diff != 128) {
                return i + diff
            }
            i += 128
        }
        while (i + 32 <= count) {
            let diff = vectorCompare32(a, x + i, b, y + i)
            if (diff != 32) {
                return i + diff
            }
            i += 32
        }
        if (i == count) {
            return count
        }
        // Only overlap bytes that have already compared equal.
        let last = count - 32
        return last + vectorCompare32(a, x + last, b, y + last)
    }

    // compare `num` bytes of ptr1[start1..] to ptr2[start2..],
    // returning zero if they are all equal
    // or a positive value representing ptr1[start1..] is greater
    @Frozen
    @When[local_mode_api == "on"]
    static const func compareBytes(ptr1: RawArray<Byte> @local?, start1: Int64, ptr2: RawArray<Byte> @local?, start2: Int64, num: Int64): Int64 {
        return if (IS_SIMD_SUPPORTED) {
            compareBytesFast(ptr1, start1, ptr2, start2, num)
        } else {
            compareBytesCommon(ptr1, start1, ptr2, start2, num)
        }
    }

    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    static const func compareBytesCommon(ptr1: RawArray<Byte> @local?, start1: Int64,
                                    ptr2: RawArray<Byte> @local?, start2: Int64, num: Int64): Int64 {
        var offset1 = start1
        var offset2 = start2
        for (_ in 0..num) {
            let b1 = arrayGetUnchecked<Byte>(ptr1, offset1)
            let b2 = arrayGetUnchecked<Byte>(ptr2, offset2)
            if (b1 != b2) {
                return if (b1 > b2) { 1 } else { -1 }
            }
            offset1++
            offset2++
        }
        return 0
    }

    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    static const func compareBytesFast(ptr1: RawArray<Byte> @local?, start1: Int64,
                                    ptr2: RawArray<Byte> @local?, start2: Int64, num: Int64): Int64 {
        var i = 0
        var offset1 = start1
        var offset2 = start2
        while (i + VECTOR_OFFSET_32 <= num) {
            let vecCmpRes: Int64 = vectorCompare32(ptr1, offset1, ptr2, offset2)
            // If any byte is not matched, return a value different from 32
            if (vecCmpRes != 32) {
                let b1 = arrayGetUnchecked<Byte>(ptr1, offset1 + vecCmpRes)
                let b2 = arrayGetUnchecked<Byte>(ptr2, offset2 + vecCmpRes)
                return if (b1 > b2) { 1 } else { -1 }
            }
            i += VECTOR_OFFSET_32
            offset1 += VECTOR_OFFSET_32
            offset2 += VECTOR_OFFSET_32
        }

        for (_ in i..num) {
            let b1 = arrayGetUnchecked<Byte>(ptr1, offset1)
            let b2 = arrayGetUnchecked<Byte>(ptr2, offset2)
            if (b2 != b1) {
                return if (b1 > b2) { 1 } else { -1 }
            }
            offset1++
            offset2++
        }
        return 0
    }

    /**
     * Compare the relationship between two instance of String, lexically byte-wise.
     *
     * @param str Instance of String compared with this.
     * @return Value indicating the relationship between two instance of String.
     *
     * @throws IllegalArgumentException if there is an invalid utf8 leading code
     *         in array `arr1` or `arr2`.
     *
     * @since 0.27.3
     */
    @Frozen
    public func compare(str: String): Ordering {
        if (IS_SIMD_SUPPORTED) {
            if (length == str.length) {
                return compareEqualLengths(str)
            }
        }
        return compareSlices(str)
    }

    // One vector and one unrolled block can both skip the variable-length scan.
    @Frozen
    private func compareEqualLengths(str: String): Ordering {
        return match (length) {
            case 128 => compareBlock(str)
            case 32 => compareVector(str)
            case _ => compareSlices(str)
        }
    }

    // At most two overlapping loads cover 8..16 bytes without crossing either slice.
    @Frozen
    @OverflowWrapping
    private func compareWords(str: String): Ordering {
        let x = Int64(start)
        let y = Int64(str.start)
        let a = readWord(myData, x)
        let b = readWord(str.myData, y)
        if (a != b) {
            return if (a < b) { Ordering.LT } else { Ordering.GT }
        }
        if (length == 8) {
            return Ordering.EQ
        }
        let last = size - 8
        return readWord(myData, x + last).compare(readWord(str.myData, y + last))
    }

    @Frozen
    private func compareVector(str: String): Ordering {
        let diff = firstVectorDiff(str)
        if (diff == VECTOR_OFFSET_32) {
            return Ordering.EQ
        }
        return compareAt(str, diff)
    }

    @Frozen
    @OverflowWrapping
    private func compareBlock(str: String): Ordering {
        if (sameStorage(str)) {
            return Ordering.EQ
        }
        // Test equality masks first and locate a byte only in the unequal vector.
        let pos = firstUnequalVector(myData, Int64(start), str.myData, Int64(str.start), 128)
        if (pos == 128) {
            return Ordering.EQ
        }
        let lane = vectorCompare32(myData, Int64(start) + pos, str.myData, Int64(str.start) + pos)
        return compareAt(str, pos + lane)
    }

    @Frozen
    private func compareSlices(str: String): Ordering {
        if (length >= 8 && length <= 16 && length == str.length) {
            return compareWords(str)
        }
        if (IS_SIMD_SUPPORTED && length > 128 && length == str.length) {
            return compareLong(str)
        }
        let count = if (size < str.size) { size } else { str.size }
        let diff = compareBytes(myData, Int64(start), str.myData, Int64(str.start), count)
        if (diff != 0) {
            return if (diff < 0) { Ordering.LT } else { Ordering.GT }
        }
        if (length == str.length) {
            return Ordering.EQ
        }
        return if (length < str.length) { Ordering.LT } else { Ordering.GT }
    }

    // For multiple blocks, scan masks and order just the first unequal vector by words.
    @Frozen
    @OverflowWrapping
    private func compareLong(str: String): Ordering {
        if (sameStorage(str)) {
            return Ordering.EQ
        }
        let x = Int64(start)
        let y = Int64(str.start)
        let pos = firstUnequalVector(myData, x, str.myData, y, size)
        if (pos == size) {
            return Ordering.EQ
        }
        let diff = compareShort(myData, x + pos, str.myData, y + pos, VECTOR_OFFSET_32)
        return if (diff < 0) { Ordering.LT } else { Ordering.GT }
    }

    @Frozen
    private const func firstVectorDiff(other: String): Int64 {
        return vectorCompare32(myData, Int64(start), other.myData, Int64(other.start))
    }

    @Frozen
    @OverflowWrapping
    private func compareAt(str: String, diff: Int64): Ordering {
        let a = arrayGetUnchecked(myData, Int64(start) + diff)
        let b = arrayGetUnchecked(str.myData, Int64(str.start) + diff)
        return if (a < b) { Ordering.LT } else { Ordering.GT }
    }

    // Bulk >= 32 B equality kept out of equalBytes so the 0..31 B overlapping-word
    // fast path stays loop-free without frame spills or GC safepoint polling.
    @OverflowWrapping
    private static const func equalLongBlocks(a: RawArray<Byte>, x: Int64, b: RawArray<Byte>, y: Int64,
                                              size: Int64): Bool {
        if (IS_SIMD_SUPPORTED) {
            if (size <= 64) {
                return vectorCompare32(a, x, b, y) == 32 &&
                    vectorCompare32(a, x + size - 32, b, y + size - 32) == 32
            }
            return firstUnequalVector(a, x, b, y, size) == size
        }
        let last = size - 8
        var i = 0
        while (i < last) {
            if (readU64LE(a, x + i) != readU64LE(b, y + i)) {
                return false
            }
            i += 8
        }
        return readU64LE(a, x + last) == readU64LE(b, y + last)
    }

    // Branch-minimal overlapping-word byte equality for short slices (0..31 B),
    // with vectorized 32-byte/128-byte comparison for >= 32 B. Every read stays
    // strictly inside [0, size) with zero out-of-bounds accesses.
    @Frozen
    @OverflowWrapping
    private static const func equalBlocks(a: RawArray<Byte>, x: Int64, b: RawArray<Byte>, y: Int64,
                                         size: Int64): Bool {
        if (size < 17) {
            if (size >= 8) {
                let last = size - 8
                return ((readU64LE(a, x) ^ readU64LE(b, y)) |
                    (readU64LE(a, x + last) ^ readU64LE(b, y + last))) == 0u64
            }
            if (size >= 4) {
                let last = size - 4
                return ((readU32LE(a, x) ^ readU32LE(b, y)) |
                    (readU32LE(a, x + last) ^ readU32LE(b, y + last))) == 0u32
            }
            if (size == 0) {
                return true
            }
            let mid = size >> 1
            return ((arrayGetUnchecked(a, x) ^ arrayGetUnchecked(b, y)) |
                (arrayGetUnchecked(a, x + mid) ^ arrayGetUnchecked(b, y + mid)) |
                (arrayGetUnchecked(a, x + size - 1) ^ arrayGetUnchecked(b, y + size - 1))) == 0u8
        }
        if (size < 32) {
            return ((readU64LE(a, x) ^ readU64LE(b, y)) |
                (readU64LE(a, x + 8) ^ readU64LE(b, y + 8)) |
                (readU64LE(a, x + size - 16) ^ readU64LE(b, y + size - 16)) |
                (readU64LE(a, x + size - 8) ^ readU64LE(b, y + size - 8))) == 0u64
        }
        return equalLongBlocks(a, x, b, y, size)
    }

    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    private static const func equalBlocksLocal(a: RawArray<Byte> @local?, x: Int64,
                                              b: RawArray<Byte> @local?, y: Int64, size: Int64): Bool {
        if (size == 0) {
            return true
        }
        if (size >= 8 && size <= 16) {
            let last = size - 8
            return ((readU64LELocal(a, x) ^ readU64LELocal(b, y)) |
                (readU64LELocal(a, x + last) ^ readU64LELocal(b, y + last))) == 0u64
        }
        if (size >= 4 && size < 8) {
            let last = size - 4
            return ((readU32LELocal(a, x) ^ readU32LELocal(b, y)) |
                (readU32LELocal(a, x + last) ^ readU32LELocal(b, y + last))) == 0u32
        }
        if (size < 4) {
            let mid = size >> 1
            return ((arrayGetUnchecked<Byte>(a, x) ^ arrayGetUnchecked<Byte>(b, y)) |
                (arrayGetUnchecked<Byte>(a, x + mid) ^ arrayGetUnchecked<Byte>(b, y + mid)) |
                (arrayGetUnchecked<Byte>(a, x + size - 1) ^ arrayGetUnchecked<Byte>(b, y + size - 1))) == 0u8
        }
        if (size < 32) {
            return ((readU64LELocal(a, x) ^ readU64LELocal(b, y)) |
                (readU64LELocal(a, x + 8) ^ readU64LELocal(b, y + 8)) |
                (readU64LELocal(a, x + size - 16) ^ readU64LELocal(b, y + size - 16)) |
                (readU64LELocal(a, x + size - 8) ^ readU64LELocal(b, y + size - 8))) == 0u64
        }
        return compareBytes(a, x, b, y, size) == 0
    }

    // Long common prefixes only need one mask test per vector.
    @Frozen
    @OverflowWrapping
    private static const func firstUnequalVector(a: RawArray<Byte>, x: Int64, b: RawArray<Byte>, y: Int64,
                                                size: Int64): Int64 {
        var i = 0
        while (i + 128 <= size) {
            if (vectorCompare32(a, x + i, b, y + i) != 32) {
                return i
            }
            if (vectorCompare32(a, x + i + 32, b, y + i + 32) != 32) {
                return i + 32
            }
            if (vectorCompare32(a, x + i + 64, b, y + i + 64) != 32) {
                return i + 64
            }
            if (vectorCompare32(a, x + i + 96, b, y + i + 96) != 32) {
                return i + 96
            }
            i += 128
        }
        while (i < size) {
            let pos = if (i > size - 32) { size - 32 } else { i }
            if (vectorCompare32(a, x + pos, b, y + pos) != 32) {
                return pos
            }
            i += 32
        }
        return size
    }

    @Frozen
    private const func sameStorage(other: String): Bool {
        return intrinsicRefEqRawArray(myData, other.myData) && start == other.start
    }

    @Frozen
    @When[local_mode_api == "on"]
    public func compare(this @local?, str: String @local?): Ordering {
        let minSize: Int64 = if (this.size < str.size) {
            this.size
        } else {
            str.size
        }

        let res = compareBytes(this.myData, Int64(this.start), str.myData, Int64(str.start), minSize)

        if (res > 0) {
            return Ordering.GT
        } else if (res < 0) {
            return Ordering.LT
        }

        if (this.size > minSize) {
            return Ordering.GT
        } else if (str.size > minSize) {
            return Ordering.LT
        }

        return Ordering.EQ
    }

    // Return a string which is the result of concatenating `left` and `right`.
    @Frozen
    @OverflowWrapping
    public operator const func +(other: String): String {
        if (length == 0) {
            return other
        }
        if (other.length == 0) {
            return this
        }
        let newLen = this.size + other.size
        if (newLen > Int64(UInt32.Max)) {
            throw IllegalArgumentException("String size '${newLen}' exceeds maximum allowed size '${UInt32.Max}'.")
        }

        let newData = rawArrayAllocate<Byte>(newLen)
        rawArrayInitByValue(newData, newLen, 0)
        intrinsicBuiltInCopyTo<UInt8>(this.myData, newData, Int64(this.start), 0, this.size)
        intrinsicBuiltInCopyTo<UInt8>(other.myData, newData, Int64(other.start), this.size, other.size)
        return String(newData, 0, UInt32(newLen))
    }
    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave operator const func +(this @local!, other: String @local?): String @local! {
        let newLen = size + other.size
        if (newLen > Int64(UInt32.Max)) {
            throw IllegalArgumentException("The size of String is too large.")
        }

        let newData = rawArrayAllocate2<Byte>(newLen)
        rawArrayInitByValue(newData, newLen, 0)
        intrinsicBuiltInCopyTo<UInt8>(myData, newData, Int64(start), 0, size)
        intrinsicBuiltInCopyTo<UInt8>(other.myData, newData, Int64(other.start), size, other.size)
        String(newData, 0, UInt32(newLen))
    }

    @Frozen
    public operator const func *(count: Int64): String {
        if (count < 0) {
            throw IllegalArgumentException("Invalid argument 'count': expected a non-negative value, got '${count}'.")
        }
        if (this.size == 0 || count == 0) {
            return String.empty
        }

        if (count > Int64(UInt32.Max) / this.size) {
            throw IllegalArgumentException("String size exceeds maximum allowed size '${UInt32.Max}'.")
        }

        let newLen = this.size * count
        let newData = rawArrayAllocate<Byte>(newLen)
        intrinsicBuiltInCopyTo<UInt8>(myData, newData, Int64(start), 0, size)
        repeatUtf8Prefix(newData, size, newLen)
        return String(newData, 0, UInt32(newLen))
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave operator const func *(this @local!, count: Int64): String @local! {
        if (count < 0) {
            throw IllegalArgumentException("Negative count.")
        }
        if (this.size == 0 || count == 0) {
            return String() @local!
        }

        if (count > Int64(UInt32.Max) / this.size) {
            throw IllegalArgumentException("The size of String is too large.")
        }

        let newLen = this.size * count
        let newData = rawArrayAllocate2<Byte>(newLen)
        rawArrayInitByValue(newData, newLen, 0)
        var itemStart: Int64 = 0
        let byteSize: Int64 = size
        for (_ in 0..count) {
            intrinsicBuiltInCopyTo<UInt8>(this.myData, newData, Int64(this.start), itemStart, byteSize)
            itemStart += byteSize
        }
        String(newData, 0, UInt32(newLen))
    }

    // Returns true if and only if string `left` is less than `right` with the lexicographical order.
    @Frozen
    public operator const func <(other: String): Bool {
        let count = if (size < other.size) { size } else { other.size }
        let diff = compareBytes(myData, Int64(start), other.myData, Int64(other.start), count)
        return diff < 0 || (diff == 0 && length < other.length)
    }

    // Returns true if and only if string `left` is less than or equal to `right` with the lexicographical order.
    @Frozen
    public operator const func <=(other: String): Bool {
        return match (this.compare(other)) {
            case GT => return false
            case _ => return true
        }
    }

    // Returns true if and only if string `left` is greater than `right` with the lexicographical order.
    @Frozen
    public operator const func >(other: String): Bool {
        return match (this.compare(other)) {
            case GT => return true
            case _ => return false
        }
    }

    // Returns true if and only if string `left` is greater than or equal to `right` with the lexicographical order.
    @Frozen
    public operator const func >=(other: String): Bool {
        return match (this.compare(other)) {
            case LT => return false
            case _ => return true
        }
    }

    // Returns true if and only if the two string are identical.
    @Frozen
    public operator const func ==(other: String): Bool {
        if (length != other.length) {
            return false
        }
        if (length == 32) {
            if (IS_SIMD_SUPPORTED) {
                return sameVector(other)
            }
        }
        return equalBytes(other)
    }

    // Keep the single vector and the raw-array fallback small enough to inline across packages.
    @Frozen
    private const func sameVector(other: String): Bool {
        return sameStorage(other) || firstVectorDiff(other) == VECTOR_OFFSET_32
    }

    // Loop-free overlapping-word byte equality for 0..31 B; >= 32 B calls equalLongBlocks
    // so short-string comparisons avoid frame setup, register spills, and safepoint polling.
    @Frozen
    @OverflowWrapping
    private const func equalBytes(other: String): Bool {
        let n = Int64(length)
        if (n == 0 || sameStorage(other)) {
            return true
        }
        let a = myData
        let x = Int64(start)
        let b = other.myData
        let y = Int64(other.start)
        if (n < 17) {
            if (n >= 8) {
                let last = n - 8
                return ((readU64LE(a, x) ^ readU64LE(b, y)) |
                    (readU64LE(a, x + last) ^ readU64LE(b, y + last))) == 0u64
            }
            if (n >= 4) {
                let last = n - 4
                return ((readU32LE(a, x) ^ readU32LE(b, y)) |
                    (readU32LE(a, x + last) ^ readU32LE(b, y + last))) == 0u32
            }
            let mid = n >> 1
            return ((arrayGetUnchecked(a, x) ^ arrayGetUnchecked(b, y)) |
                (arrayGetUnchecked(a, x + mid) ^ arrayGetUnchecked(b, y + mid)) |
                (arrayGetUnchecked(a, x + n - 1) ^ arrayGetUnchecked(b, y + n - 1))) == 0u8
        }
        if (n < 32) {
            return ((readU64LE(a, x) ^ readU64LE(b, y)) |
                (readU64LE(a, x + 8) ^ readU64LE(b, y + 8)) |
                (readU64LE(a, x + n - 16) ^ readU64LE(b, y + n - 16)) |
                (readU64LE(a, x + n - 8) ^ readU64LE(b, y + n - 8))) == 0u64
        }
        return equalLongBlocks(a, x, b, y, n)
    }

    @Frozen
    @When[local_mode_api == "on"]
    public exclave operator const func ==(this @local!, other: String @local!): Bool {
        if (this.length != other.length) {
            return false
        }
        if (this.length == 0 || (intrinsicRefEqRawArray(this.myData, other.myData) && this.start == other.start)) {
            return true
        }
        return equalBlocksLocal(this.myData, Int64(this.start), other.myData, Int64(other.start), Int64(this.length))
    }

    @Frozen
    @When[local_mode_api == "on"]
    public operator const func ==(this @local?, other: String @local?): Bool {
        if (this.length != other.length) {
            return false
        }
        if (this.length == 0 || (intrinsicRefEqRawArray(this.myData, other.myData) && this.start == other.start)) {
            return true
        }
        return equalBlocksLocal(this.myData, Int64(this.start), other.myData, Int64(other.start), Int64(this.length))
    }

    // Returns true if and only if the two string are not identical.
    @Frozen
    public operator const func !=(other: String): Bool {
        return !(this == other)
    }
    @Frozen
    @When[local_mode_api == "on"]
    public exclave operator const func !=(this @local!, other: String @local!): Bool {
        return !(this == other)
    }

    @Frozen
    @When[local_mode_api == "on"]
    public operator const func <(this @local?, other: String @local?): Bool {
        return match (this.compare(other)) {
            case LT => true
            case _ => false
        }
    }
    @Frozen
    @When[local_mode_api == "on"]
    public operator const func <=(this @local?, other: String @local?): Bool {
        return match (this.compare(other)) {
            case GT => false
            case _ => true
        }
    }
    @Frozen
    @When[local_mode_api == "on"]
    public operator const func >(this @local?, other: String @local?): Bool {
        return match (this.compare(other)) {
            case GT => true
            case _ => false
        }
    }
    @Frozen
    @When[local_mode_api == "on"]
    public operator const func >=(this @local?, other: String @local?): Bool {
        return match (this.compare(other)) {
            case LT => false
            case _ => true
        }
    }
    @Frozen
    @When[local_mode_api == "on"]
    public operator const func !=(this @local?, other: String @local?): Bool {
        !(this == other)
    }

    /**
     * @return the `Byte` value at the specified index.
     * @throws IndexOutOfBoundsException if `index` is out of bounds.
     */
    @Frozen
    @OverflowWrapping
    public operator const func [](index: Int64): Byte {
        if (index < 0 || index >= size) {
            throw IndexOutOfBoundsException(stringIndexOutOfBoundsExceptionMessage(index, size))
        }
        return arrayGetUnchecked(myData, index + Int64(start))
    }

    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public operator const func [](this @local?, index: Int64): Byte {
        if (index < 0 || index >= size) {
            throw IndexOutOfBoundsException(stringIndexOutOfBoundsExceptionMessage(index, size))
        }
        arrayGetUnchecked<Byte>(myData, index + Int64(start))
    }

    // Considering the performance，this method do not check the parameters.
    // Use this method only with valid parameters.
    @Frozen
    private func sliceUnchecked(startIndex: Int64, len: Int64) {
        // A subrange of this String already fits the String length field.
        return String(myData, UInt32(Int64(this.start) + startIndex), UInt32(len))
    }

@When[local_mode_api == "on"]
    @Frozen
    private exclave func sliceUnchecked(this @local?, startIndex: Int64, len: Int64): String @local? {
        String(Array<Byte>(myData, Int64(this.start) + startIndex, len) @local?)
    }

@When[local_mode_api == "on"]
    @Frozen
    private exclave func sliceUnchecked(this @local!, startIndex: Int64, len: Int64): String @local! {
        String(Array<Byte>(myData, Int64(this.start) + startIndex, len) @local!) @local!
    }
    /**
     * @return the `String` value at the specified range.
     * @throws IllegalArgumentException if `step` is not equal to one.
     * @throws IndexOutOfBoundsException if `range` is out of bounds.
     * @throws IllegalArgumentException if the start or end point of the range is not the code point boundary.
     */
    @OverflowWrapping
    @Frozen
    public operator const func [](range: Range<Int64>): String {
        let start: Int64 = range.start
        var end: Int64 = range.end
        let step: Int64 = range.step
        let isClosed: Bool = range.isClosed

        if (step != 1) {
            throw IllegalArgumentException("String slice step must be 1, got '${step}'.")
        }

        if (isClosed) {
            end += 1
        }
        // If end is omitted, end = size of array.
        if (!range.hasEnd) {
            end = size
        }

        if (start < 0 || end < start || end > size) {
            throw IndexOutOfBoundsException("Invalid range: start is '${start}', end is '${end}', but size is '${size}'.")
        }
        if (start < size && (arrayGetUnchecked(myData, start + Int64(this.start)) >> 6) == 0b10) {
            // 0b10 means the start position is not the code point boundary
            throw IllegalArgumentException("Invalid UTF-8 byte sequence: index '${start}' is not a code point boundary.")
        }
        if (end < size && (arrayGetUnchecked(myData, end + Int64(this.start)) >> 6) == 0b10) {
            // 0b10 means the end position is not the code point boundary
            throw IllegalArgumentException("Invalid UTF-8 byte sequence: index '${end}' is not a code point boundary.")
        }
        if (end - start == 0) {
            return String.empty
        }
        return sliceUnchecked(start, end - start)
    }

    @OverflowWrapping
    @Frozen
    @When[local_mode_api == "on"]
    public operator const func [](this @local?, range: Range<Int64>): String @local? {
        let start: Int64 = range.start
        var end: Int64 = range.end
        let step: Int64 = range.step
        let isClosed: Bool = range.isClosed

        if (step != 1) {
            throw IllegalArgumentException("the value of the step should be '1'")
        }

        if (isClosed) {
            end += 1
        }
        // If end is omitted, end = size of array.
        if (!range.hasEnd) {
            end = size
        }

        if (start < 0 || end < start || end > size) {
            throw IndexOutOfBoundsException("Invalid range start: ${start} or end: ${end}")
        }
        if (start < size && (arrayGetUnchecked<UInt8>(myData, start + Int64(this.start)) >> 6) == 0b10) {
            // 0b10 means the start position is not the code point boundary
            throw IllegalArgumentException("Invalid utf8 byte sequence.")
        }
        if (end < size && (arrayGetUnchecked<UInt8>(myData, end + Int64(this.start)) >> 6) == 0b10) {
            // 0b10 means the end position is not the code point boundary
            throw IllegalArgumentException("Invalid utf8 byte sequence.")
        }
        if (end - start == 0) {
            return String.empty
        }
        exclave { sliceUnchecked(start, end - start) }
    }

    @OverflowWrapping
    @Frozen
    @When[local_mode_api == "on"]
    public exclave operator const func [](this @local!, range: Range<Int64>): String @local! {
        let start: Int64 = range.start
        var end: Int64 = range.end
        let step: Int64 = range.step
        let isClosed: Bool = range.isClosed

        if (step != 1) {
            throw IllegalArgumentException("the value of the step should be '1'")
        }

        if (isClosed) {
            end += 1
        }
        // If end is omitted, end = size of array.
        if (!range.hasEnd) {
            end = size
        }

        if (start < 0 || end < start || end > size) {
            throw IndexOutOfBoundsException("Invalid range start: ${start} or end: ${end}")
        }
        if (start < size && (arrayGetUnchecked<UInt8>(myData, start + Int64(this.start)) >> 6) == 0b10) {
            // 0b10 means the start position is not the code point boundary
            throw IllegalArgumentException("Invalid utf8 byte sequence.")
        }
        if (end < size && (arrayGetUnchecked<UInt8>(myData, end + Int64(this.start)) >> 6) == 0b10) {
            // 0b10 means the end position is not the code point boundary
            throw IllegalArgumentException("Invalid utf8 byte sequence.")
        }
        if (end - start == 0) {
            return String() @local!
        }
        sliceUnchecked(start, end - start)
    }
    @Frozen
    @OverflowWrapping
    public static func join(strArray: Array<String>, delimiter!: String = String.empty): String {
        let strArraySize: Int64 = strArray.size
        if (strArraySize == 0) {
            return String.empty
        }
        var sizeOfBytes: Int64 = 0
        for (i in strArraySize - 1..=0 : -1) {
            let strSize = strArray[i].size
            if (sizeOfBytes > Int64(UInt32.Max) - strSize) {
                throw IllegalArgumentException("String size exceeds maximum allowed size '${UInt32.Max}'.")
            }
            sizeOfBytes += strSize
        }

        let delimiterCount = strArraySize - 1
        if (delimiterCount > 0 && delimiter.size > Int64(UInt32.Max) / delimiterCount) {
            throw IllegalArgumentException("String size exceeds maximum allowed size '${UInt32.Max}'.")
        }

        let delimiterTotal = delimiter.size * delimiterCount
        if (sizeOfBytes > Int64(UInt32.Max) - delimiterTotal) {
            throw IllegalArgumentException("String size exceeds maximum allowed size '${UInt32.Max}'.")
        }

        sizeOfBytes += delimiterTotal

        if (sizeOfBytes == 0) {
            return String.empty
        } else if (sizeOfBytes > Int64(UInt32.Max)) {
            throw IllegalArgumentException("String size '${sizeOfBytes}' exceeds maximum allowed size '${UInt32.Max}'.")
        }

        let delimiterBytes: Array<UInt8> = unsafe { delimiter.rawData() }
        let sizeOfDelimiterByte: Int64 = delimiterBytes.size
        let bytes: Array<UInt8> = Array<UInt8>(sizeOfBytes, repeat: 0)
        var cursor: Int64 = 0
        // Concatenate strings and delimiters except the last string
        for (i in 0..(strArraySize - 1)) {
            let sz: Int64 = strArray[i].size
            bytes[cursor..(cursor + sz)] = unsafe { strArray[i].rawData() }
            cursor += sz
            // Append the delimiter
            bytes[cursor..(cursor + sizeOfDelimiterByte)] = delimiterBytes
            cursor += sizeOfDelimiterByte
        }
        // Append the last string
        let lastStr: String = strArray[strArraySize - 1]
        bytes[cursor..(cursor + lastStr.size)] = unsafe { lastStr.rawData() }
        return String(bytes)
    }

    @Frozen
    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave static func join(strArray: Array<String> @local!, delimiter!: String @local?): String @local! {
        let strArraySize: Int64 = strArray.size
        if (strArraySize == 0) {
            return String() @local!
        }
        var sizeOfBytes: Int64 = 0
        for (i in strArraySize - 1..=0 : -1) {
            let strSize = strArray[i].size
            if (sizeOfBytes > Int64(UInt32.Max) - strSize) {
                throw IllegalArgumentException("The size of String is too large.")
            }
            sizeOfBytes += strSize
        }

        let delimiterCount = strArraySize - 1
        if (delimiterCount > 0 && delimiter.size > Int64(UInt32.Max) / delimiterCount) {
            throw IllegalArgumentException("The size of String is too large.")
        }

        let delimiterTotal = delimiter.size * delimiterCount
        if (sizeOfBytes > Int64(UInt32.Max) - delimiterTotal) {
            throw IllegalArgumentException("The size of String is too large.")
        }

        sizeOfBytes += delimiterTotal

        if (sizeOfBytes == 0) {
            return String() @local!
        } else if (sizeOfBytes > Int64(UInt32.Max)) {
            throw IllegalArgumentException("The size of target string is too large.")
        }

        let newRawPtr = rawArrayAllocate2<UInt8>(sizeOfBytes)
        rawArrayInitByValue(newRawPtr, sizeOfBytes, 0)
        let sizeOfDelimiterByte: Int64 = Int64(delimiter.length)
        var cursor: Int64 = 0
        // Concatenate strings and delimiters except the last string
        for (i in 0..(strArraySize - 1)) {
            let sz: Int64 = Int64(strArray[i].length)
            for (j in 0..sz) {
                arraySetUnchecked<UInt8>(newRawPtr, cursor + j, arrayGetUnchecked<UInt8>(strArray[i].myData, Int64(strArray[i].start) + j))
            }
            cursor += sz
            // Append the delimiter
            for (j in 0..sizeOfDelimiterByte) {
                arraySetUnchecked<UInt8>(newRawPtr, cursor + j, arrayGetUnchecked<UInt8>(delimiter.myData, Int64(delimiter.start) + j))
            }
            cursor += sizeOfDelimiterByte
        }
        // Append the last string
        let lastStr: String @local! = strArray[strArraySize - 1]
        for (j in 0..Int64(lastStr.length)) {
            arraySetUnchecked<UInt8>(newRawPtr, cursor + j, arrayGetUnchecked<UInt8>(lastStr.myData, Int64(lastStr.start) + j))
        }
        String(newRawPtr, 0, UInt32(sizeOfBytes))
    }

    @Frozen
    @OverflowWrapping
    private func indexOfString(str: String, startIndex!: Int64 = 0, fromLast!: Bool = false): Int64 {
        let strSize: Int64 = str.size
        if (strSize == 0 || strSize > this.size || startIndex < 0 || startIndex > this.size - strSize) {
            return -1
        }
        let orgBase = Int64(this.start)
        let patBase = Int64(str.start)
        if (strSize == 1 && !fromLast) {
            return indexOfImpl(arrayGetUnchecked<UInt8>(str.myData, patBase), startIndex)
        }
        if (fromLast) {
            return lastIndexOfSubstr(this.myData, orgBase, this.size, str.myData, patBase, strSize, startIndex)
        }
        return indexOfSubstr(this.myData, orgBase, this.size, str.myData, patBase, strSize, startIndex)
    }

    @Frozen
    @OverflowWrapping
    private func splitOfString(str: String, maxSplits: Int64, removeEmpty: Bool): Array<String> {
        let strLen: Int64 = str.size
        if (strLen == 0) {
            return this.splitOfStringForOneRune(maxSplits)
        }
        if (strLen == 1) {
            let delim = arrayGetUnchecked<UInt8>(str.myData, Int64(str.start))
            return this.splitOfByte(delim, maxSplits, removeEmpty)
        }
        let orgBase = Int64(this.start)
        let patBase = Int64(str.start)
        if (!removeEmpty) {
            if (maxSplits == 1 || strLen > size) {
                return [this]
            }
            var stackBuf = VArray<Int64, $32>(repeat: 0)
            var heapBuf = EMPTY_INT64_ARRAY
            let maxDelims = if (maxSplits > 0) { maxSplits - 1 } else { size }
            var count: Int64 = 0
            var cursor: Int64 = 0
            while (count < maxDelims && cursor <= size - strLen) {
                let pos = indexOfSubstr(this.myData, orgBase, size, str.myData, patBase, strLen, cursor)
                if (pos < 0) {
                    break
                }
                if (count < 32) {
                    stackBuf[count] = pos
                } else {
                    let spillIdx = count - 32
                    if (spillIdx >= heapBuf.size) {
                        let nextCap = if (heapBuf.size == 0) { 64 } else { heapBuf.size << 1 }
                        let grown = Array<Int64>(nextCap, repeat: 0)
                        if (heapBuf.size > 0) {
                            heapBuf.copyTo(grown, 0, 0, heapBuf.size)
                        }
                        heapBuf = grown
                    }
                    heapBuf[spillIdx] = pos
                }
                count++
                cursor = pos + strLen
            }
            if (count == 0) {
                return [this]
            }
            let resLen = count + 1
            let resArr = Array<String>(resLen, repeat: String.empty)
            var itemStart: Int64 = 0
            let cached = if (count < 32) { count } else { 32 }
            for (j in 0..cached) {
                let pos = stackBuf[j]
                resArr[j] = String(this.myData, UInt32(itemStart) + start, UInt32(pos - itemStart))
                itemStart = pos + strLen
            }
            for (j in 32..count) {
                let pos = heapBuf[j - 32]
                resArr[j] = String(this.myData, UInt32(itemStart) + start, UInt32(pos - itemStart))
                itemStart = pos + strLen
            }
            resArr[count] = String(this.myData, UInt32(itemStart) + start, length - UInt32(itemStart))
            return resArr
        }

        // removeEmpty == true
        if (strLen > size) {
            return [this]
        }
        var starts = VArray<Int64, $32>(repeat: 0)
        var ends = VArray<Int64, $32>(repeat: 0)
        var heapStarts = EMPTY_INT64_ARRAY
        var heapEnds = EMPTY_INT64_ARRAY
        let stopAfter = if (maxSplits > 0 && maxSplits < Int64.Max) { maxSplits + 1 } else { Int64.Max }
        var segCount: Int64 = 0
        var cursor: Int64 = 0
        while (cursor <= size && segCount < stopAfter) {
            while (cursor <= size - strLen &&
                compareBytes(this.myData, orgBase + cursor, str.myData, patBase, strLen) == 0) {
                cursor += strLen
            }
            if (cursor >= size) {
                break
            }
            if (maxSplits == 1) {
                return [this]
            }
            let segStart = cursor
            let pos = indexOfSubstr(this.myData, orgBase, size, str.myData, patBase, strLen, cursor)
            let segEnd = if (pos < 0) { size } else { pos }
            if (segCount < 32) {
                starts[segCount] = segStart
                ends[segCount] = segEnd
            } else {
                let spillIdx = segCount - 32
                if (spillIdx >= heapStarts.size) {
                    let nextCap = if (heapStarts.size == 0) { 64 } else { heapStarts.size << 1 }
                    let grownStarts = Array<Int64>(nextCap, repeat: 0)
                    let grownEnds = Array<Int64>(nextCap, repeat: 0)
                    if (heapStarts.size > 0) {
                        heapStarts.copyTo(grownStarts, 0, 0, heapStarts.size)
                        heapEnds.copyTo(grownEnds, 0, 0, heapEnds.size)
                    }
                    heapStarts = grownStarts
                    heapEnds = grownEnds
                }
                heapStarts[spillIdx] = segStart
                heapEnds[spillIdx] = segEnd
            }
            segCount++
            cursor = if (pos < 0) { size } else { pos + strLen }
        }
        if (segCount == 0) {
            return EMPTY_STRING_ARRAY
        }
        if (maxSplits == 1) {
            return [this]
        }
        let truncated = maxSplits > 0 && segCount > maxSplits
        let resLen = if (truncated) { maxSplits } else { segCount }
        let resArr = Array<String>(resLen, repeat: String.empty)
        let cached = if (resLen < 32) { resLen } else { 32 }
        for (j in 0..cached) {
            let segStart = starts[j]
            let segEnd = if (j == resLen - 1 && truncated) { size } else { ends[j] }
            resArr[j] = String(this.myData, UInt32(segStart) + start, UInt32(segEnd - segStart))
        }
        for (j in 32..resLen) {
            let segStart = heapStarts[j - 32]
            let segEnd = if (j == resLen - 1 && truncated) { size } else { heapEnds[j - 32] }
            resArr[j] = String(this.myData, UInt32(segStart) + start, UInt32(segEnd - segStart))
        }
        return resArr
    }

    @Frozen
    @OverflowWrapping
    private func splitOfByte(delim: UInt8, maxSplits: Int64, removeEmpty: Bool): Array<String> {
        if (!removeEmpty) {
            if (maxSplits == 1) {
                return [this]
            }
            var buf = VArray<Int64, $32>(repeat: 0)
            let maxDelims = if (maxSplits > 0) { maxSplits - 1 } else { size }
            var count: Int64 = 0
            var cursor: Int64 = 0
            // Avoid dispatching a separate search per field on short strings.
            if (size <= 128) {
                while (cursor < size && count < maxDelims && count < 32) {
                    if (arrayGetUnchecked(myData, Int64(start) + cursor) == delim) {
                        buf[count] = cursor
                        count++
                    }
                    cursor++
                }
            }
            while (count < maxDelims && cursor < size) {
                let pos = indexOfImpl(delim, cursor)
                if (pos < 0) {
                    break
                }
                if (count < 32) {
                    buf[count] = pos
                }
                count++
                cursor = pos + 1
                if (count == 32 && maxSplits < 0) {
                    count += countOfByte(myData, Int64(start) + cursor, size - cursor, delim)
                    break
                }
            }
            if (count == 0) {
                return [this]
            }
            let resLen = count + 1
            // Every slot is assigned below, including the trailing field.
            let resArr = Array<String>(rawArrayAllocate<String>(resLen), 0, resLen)
            var itemStart: Int64 = 0
            let cached = if (count < 32) { count } else { 32 }
            for (j in 0..cached) {
                let pos = buf[j]
                resArr[j] = String(this.myData, UInt32(itemStart) + start, UInt32(pos - itemStart))
                itemStart = pos + 1
            }
            var j = cached
            while (j < count) {
                let pos = indexOfImpl(delim, itemStart)
                resArr[j] = String(this.myData, UInt32(itemStart) + start, UInt32(pos - itemStart))
                j++
                itemStart = pos + 1
            }
            resArr[count] = String(this.myData, UInt32(itemStart) + start, length - UInt32(itemStart))
            return resArr
        }

        // removeEmpty == true
        if (maxSplits == 1) {
            let base = Int64(start)
            for (i in 0..size) {
                if (arrayGetUnchecked<UInt8>(myData, base + i) != delim) {
                    return [this]
                }
            }
            return EMPTY_STRING_ARRAY
        }

        var starts = VArray<Int64, $32>(repeat: 0)
        var ends = VArray<Int64, $32>(repeat: 0)
        let stopAfter = if (maxSplits > 0 && maxSplits < Int64.Max) { maxSplits + 1 } else { Int64.Max }
        let base = Int64(start)
        var segCount: Int64 = 0
        var cursor: Int64 = 0
        while (cursor < size && segCount < stopAfter) {
            while (cursor < size && arrayGetUnchecked<UInt8>(myData, base + cursor) == delim) {
                cursor++
            }
            if (cursor >= size) {
                break
            }
            let segStart = cursor
            let pos = indexOfImpl(delim, cursor)
            let segEnd = if (pos < 0) { size } else { pos }
            if (segCount < 32) {
                starts[segCount] = segStart
                ends[segCount] = segEnd
            }
            segCount++
            cursor = if (pos < 0) { size } else { pos + 1 }
        }
        if (segCount == 0) {
            return EMPTY_STRING_ARRAY
        }
        let truncated = maxSplits > 0 && segCount > maxSplits
        let resLen = if (truncated) { maxSplits } else { segCount }
        let resArr = Array<String>(resLen, repeat: String.empty)
        let cached = if (resLen < 32) { resLen } else { 32 }
        for (j in 0..cached) {
            let segStart = starts[j]
            let segEnd = if (j == resLen - 1 && truncated) { size } else { ends[j] }
            resArr[j] = String(this.myData, UInt32(segStart) + start, UInt32(segEnd - segStart))
        }
        if (cached < resLen) {
            var j = cached
            cursor = ends[cached - 1] + 1
            while (j < resLen) {
                while (cursor < size && arrayGetUnchecked<UInt8>(myData, base + cursor) == delim) {
                    cursor++
                }
                let segStart = cursor
                if (j == resLen - 1 && truncated) {
                    resArr[j] = String(this.myData, UInt32(segStart) + start, length - UInt32(segStart))
                    break
                }
                let pos = indexOfImpl(delim, cursor)
                let segEnd = if (pos < 0) { size } else { pos }
                resArr[j] = String(this.myData, UInt32(segStart) + start, UInt32(segEnd - segStart))
                j++
                cursor = if (pos < 0) { size } else { pos + 1 }
            }
        }
        return resArr
    }

    /**
     * Assumes that `this.myData` holds valid UTF-8 data: every string built
     * through safe APIs is guaranteed valid, so the per-character length is
     * derived from the leading byte without further checks. For strings that
     * carry invalid or truncated UTF-8 — reachable only through unsafe
     * construction APIs such as `String.fromUtf8Unchecked` and
     * `String.withRawData` — the inferred length may exceed the remaining
     * data. Keep the final slice within this string even in that case.
     */
    @Frozen
    @OverflowWrapping
    private func splitOfStringForOneRune(maxSplits: Int64): Array<String> {
        let resLen = if (0 < maxSplits && maxSplits < size) {
            maxSplits
        } else {
            size
        }
        let resArr: Array<String> = Array<String>(resLen, repeat: unsafe { zeroValue<String>() })
        var i: Int64 = 0
        var index: Int64 = 0
        var itemStart: Int64 = 0
        while (index < resLen && i < size) {
            if (index == resLen - 1) {
                resArr[index] = String(this.myData, UInt32(itemStart) + start, length - UInt32(itemStart))
                index++
                break
            }
            let byte = arrayGetUnchecked(myData, i + Int64(start))
            let oneCharLen = if (byte.isAscii()) {
                1
            } else {
                min(Rune.utf8SizeUnchecked(byte), size - i)
            }
            resArr[index] = sliceUnchecked(itemStart, oneCharLen)
            itemStart += oneCharLen
            i += oneCharLen
            index++
        }
        return resArr[..index]
    }

    @Frozen
    public static unsafe func withRawData(rawData: Array<UInt8>): String {
        return String(rawData)
    }

    @Frozen
    @When[local_mode_api == "on"]
    public exclave static unsafe func withRawData(rawData: Array<UInt8> @local!): String @local! {
        String(rawData)
    }

    @Frozen
    public static func checkUtf8Encoding(data: Array<UInt8>): Bool {
        let arr = data.rawptr
        let endIndex = data.start + data.size

        var i = data.start
        // Test four words with a single branch on long ASCII runs.
        while (i + 32 <= endIndex) {
            let word = swarRead8(arr, i) | swarRead8(arr, i + 8) |
                swarRead8(arr, i + 16) | swarRead8(arr, i + 24)
            if ((word & 0x8080_8080_8080_8080u64) != 0u64) { break }
            i += 32
        }
        while (i < endIndex) {
            let nowByte = arrayGetUnchecked<UInt8>(arr, i)
            match {
                // Only skip words at code point boundaries. Resume the word
                // scan after multibyte runs, including those crossing a word.
                case nowByte < HIGH_1_UInt8 =>
                    if (i + 8 <= endIndex && (swarRead8(arr, i) & 0x8080_8080_8080_8080u64) == 0u64) {
                        i += 8
                    } else {
                        i++
                    }
                case nowByte < HIGH_2_UInt8 => return false
                case nowByte < HIGH_3_UInt8 =>
                    if (!checkUtf8Of2BytesWithoutException(arr, i, endIndex)) {
                        return false
                    }
                    i += 2
                case nowByte < HIGH_4_UInt8 =>
                    if (!checkUtf8Of3BytesWithoutException(arr, i, endIndex)) {
                        return false
                    }
                    i += 3
                case nowByte < HIGH_5_UInt8 =>
                    if (!checkUtf8Of4BytesWithoutException(arr, i, endIndex)) {
                        return false
                    }
                    i += 4
                case _ => return false
            }
        }
        return true
    }
}

@When[backend == "cjnative"]
const PRIME_RK64: UInt64 = 0x9E37_79B1_85EB_CA87u64

@When[backend == "cjnative"]
const SWAR_ONES: UInt64 = 0x0101_0101_0101_0101u64

// Longest needle whose bytes are all covered by the four probes of swarProbeForward/swarProbeBackward.
@When[backend == "cjnative"]
const SWAR_EXACT_LEN: Int64 = 4

@When[backend == "cjnative"]
@Frozen
@OverflowWrapping
func rkPow64(len: Int64): UInt64 {
    var pow: UInt64 = 1u64
    var sq: UInt64 = PRIME_RK64
    var n: UInt64 = UInt64(len)
    while (n > 0u64) {
        if ((n & 1u64) != 0u64) {
            pow *= sq
        }
        sq *= sq
        n >>= 1
    }
    return pow
}

@When[backend == "cjnative"]
@Frozen
@OverflowWrapping
func scanByteInRange(arr: RawArray<UInt8>, base: Int64, end: Int64, target: UInt8): Int64 {
    var pos = base
    if (IS_SIMD_SUPPORTED) {
        while (pos + 128 <= end) {
            let r0 = vectorIndexByte32(arr, pos, target)
            if (r0 != 32) {
                return pos + r0
            }
            let r1 = vectorIndexByte32(arr, pos + 32, target)
            if (r1 != 32) {
                return pos + 32 + r1
            }
            let r2 = vectorIndexByte32(arr, pos + 64, target)
            if (r2 != 32) {
                return pos + 64 + r2
            }
            let r3 = vectorIndexByte32(arr, pos + 96, target)
            if (r3 != 32) {
                return pos + 96 + r3
            }
            pos += 128
        }
        while (pos + VECTOR_OFFSET_32 <= end) {
            let r = vectorIndexByte32(arr, pos, target)
            if (r != 32) {
                return pos + r
            }
            pos += VECTOR_OFFSET_32
        }
    } else if (end - pos >= 8) {
        let splat: UInt64 = UInt64(target) * 0x0101_0101_0101_0101u64
        while (pos + 8 <= end) {
            if (swarZeroByteFlags(swarRead8(arr, pos) ^ splat) != 0u64) {
                break
            }
            pos += 8
        }
    }
    while (pos < end) {
        if (arrayGetUnchecked<UInt8>(arr, pos) == target) {
            return pos
        }
        pos++
    }
    return -1
}

@When[backend == "cjnative"]
@Frozen
@OverflowWrapping
func firstSubstrDiff(a: RawArray<UInt8>, x: Int64, b: RawArray<UInt8>, y: Int64, count: Int64): Int64 {
    var i: Int64 = 0
    if (IS_SIMD_SUPPORTED) {
        while (i + VECTOR_OFFSET_32 <= count) {
            let d = vectorCompare32(a, x + i, b, y + i)
            if (d != 32) {
                return i + d
            }
            i += VECTOR_OFFSET_32
        }
    }
    while (i + 8 <= count) {
        let delta = swarRead8(a, x + i) ^ swarRead8(b, y + i)
        if (delta != 0u64) {
            return i + swarFirstFlag(swarZeroByteFlags(delta) ^ SWAR_ONES)
        }
        i += 8
    }
    while (i < count) {
        if (arrayGetUnchecked<UInt8>(a, x + i) != arrayGetUnchecked<UInt8>(b, y + i)) {
            return i
        }
        i++
    }
    return count
}

@When[backend == "cjnative"]
@OverflowWrapping
func rkIndexOfSubstr(
    orgRaw: RawArray<UInt8>, orgBase: Int64, orgLen: Int64,
    patRaw: RawArray<UInt8>, patBase: Int64, patLen: Int64, startIndex: Int64
): Int64 {
    if (startIndex < 0 || patLen <= 0 || startIndex + patLen > orgLen) {
        return -1
    }
    var hashP: UInt64 = 0u64
    var hashO: UInt64 = 0u64
    for (j in 0..patLen) {
        hashP = hashP * PRIME_RK64 + UInt64(arrayGetUnchecked<UInt8>(patRaw, patBase + j))
        hashO = hashO * PRIME_RK64 + UInt64(arrayGetUnchecked<UInt8>(orgRaw, orgBase + startIndex + j))
    }
    if (hashO == hashP && String.compareBytes(orgRaw, orgBase + startIndex, patRaw, patBase, patLen) == 0) {
        return startIndex
    }
    let pow = rkPow64(patLen)
    var i = startIndex + patLen
    while (i < orgLen) {
        let enterB = UInt64(arrayGetUnchecked<UInt8>(orgRaw, orgBase + i))
        let leaveB = UInt64(arrayGetUnchecked<UInt8>(orgRaw, orgBase + i - patLen))
        hashO = hashO * PRIME_RK64 + enterB - pow * leaveB
        i++
        let pos = i - patLen
        if (hashO == hashP && String.compareBytes(orgRaw, orgBase + pos, patRaw, patBase, patLen) == 0) {
            return pos
        }
    }
    return -1
}

@When[backend == "cjnative"]
@OverflowWrapping
func rkLastIndexOfSubstr(
    orgRaw: RawArray<UInt8>, orgBase: Int64, orgLen: Int64,
    patRaw: RawArray<UInt8>, patBase: Int64, patLen: Int64, startIndex: Int64
): Int64 {
    if (startIndex < 0 || patLen <= 0 || startIndex + patLen > orgLen) {
        return -1
    }
    var hashP: UInt64 = 0u64
    var j = patLen - 1
    while (j >= 0) {
        hashP = hashP * PRIME_RK64 + UInt64(arrayGetUnchecked<UInt8>(patRaw, patBase + j))
        j--
    }
    var hashO: UInt64 = 0u64
    j = orgLen - 1
    let initStop = orgLen - patLen
    while (j >= initStop) {
        hashO = hashO * PRIME_RK64 + UInt64(arrayGetUnchecked<UInt8>(orgRaw, orgBase + j))
        j--
    }
    if (hashO == hashP && String.compareBytes(orgRaw, orgBase + initStop, patRaw, patBase, patLen) == 0) {
        return initStop
    }
    let pow = rkPow64(patLen)
    var pos = initStop - 1
    while (pos >= startIndex) {
        let enterB = UInt64(arrayGetUnchecked<UInt8>(orgRaw, orgBase + pos))
        let leaveB = UInt64(arrayGetUnchecked<UInt8>(orgRaw, orgBase + pos + patLen))
        hashO = hashO * PRIME_RK64 + enterB - pow * leaveB
        if (hashO == hashP && String.compareBytes(orgRaw, orgBase + pos, patRaw, patBase, patLen) == 0) {
            return pos
        }
        pos--
    }
    return -1
}

// Substring search runs in up to three stages, each of which hands over once its verification work outgrows the
// bytes it has scanned, so the total stays linear in the haystack:
//   1. simdProbeSubstr: 32-byte scan for one needle byte; fastest while that byte is rare.
//   2. swarProbe*: tests four needle bytes at eight candidates per step without calls or branches per byte. The
//      probes at 0, len/3, 2*len/3 and len-1 cover every byte of a needle of up to SWAR_EXACT_LEN bytes, so such
//      a hit is already a match.
//   3. rk*IndexOfSubstr: Rabin-Karp, for periodic inputs that defeat the probes.
// The probes return an absolute candidate offset or -1. They only read words that lie inside the haystack:
// `floor`/`ceiling` is the lowest/highest candidate whose word may be read.
@When[backend == "cjnative"]
@OverflowWrapping
func swarProbeForward(
    arr: RawArray<UInt8>, from: Int64, last: Int64, floor: Int64,
    off1: Int64, off2: Int64, off3: Int64, splat0: UInt64, splat1: UInt64, splat2: UInt64, splat3: UInt64
): Int64 {
    var pos = from
    let lastWord = last - 7
    while (pos <= lastWord) {
        let miss = (swarRead8(arr, pos) ^ splat0) | (swarRead8(arr, pos + off1) ^ splat1) |
            (swarRead8(arr, pos + off2) ^ splat2) | (swarRead8(arr, pos + off3) ^ splat3)
        if (swarHasZeroByte(miss)) {
            return pos + swarFirstFlag(swarZeroByteFlags(miss))
        }
        pos += 8
    }
    if (pos > last) {
        return -1
    }
    if (lastWord >= floor) {
        // Fewer than 8 candidates are left: reread the last full word and drop the candidates before `pos`.
        let miss = (swarRead8(arr, lastWord) ^ splat0) | (swarRead8(arr, lastWord + off1) ^ splat1) |
            (swarRead8(arr, lastWord + off2) ^ splat2) | (swarRead8(arr, lastWord + off3) ^ splat3)
        let flags = swarZeroByteFlags(miss) >> UInt64((pos - lastWord) * 8)
        return if (flags == 0u64) { -1 } else { pos + swarFirstFlag(flags) }
    }
    while (pos <= last) {
        if (arrayGetUnchecked<UInt8>(arr, pos) == UInt8(splat0 & 0xFFu64) &&
            arrayGetUnchecked<UInt8>(arr, pos + off1) == UInt8(splat1 & 0xFFu64) &&
            arrayGetUnchecked<UInt8>(arr, pos + off2) == UInt8(splat2 & 0xFFu64) &&
            arrayGetUnchecked<UInt8>(arr, pos + off3) == UInt8(splat3 & 0xFFu64)) {
            return pos
        }
        pos++
    }
    return -1
}

@When[backend == "cjnative"]
@OverflowWrapping
func swarProbeBackward(
    arr: RawArray<UInt8>, from: Int64, first: Int64, ceiling: Int64,
    off1: Int64, off2: Int64, off3: Int64, splat0: UInt64, splat1: UInt64, splat2: UInt64, splat3: UInt64
): Int64 {
    var word = from - 7
    while (word >= first) {
        let miss = (swarRead8(arr, word) ^ splat0) | (swarRead8(arr, word + off1) ^ splat1) |
            (swarRead8(arr, word + off2) ^ splat2) | (swarRead8(arr, word + off3) ^ splat3)
        if (swarHasZeroByte(miss)) {
            return word + swarLastFlag(swarZeroByteFlags(miss))
        }
        word -= 8
    }
    var pos = word + 7
    if (pos < first) {
        return -1
    }
    if (first + 7 <= ceiling) {
        // Fewer than 8 candidates are left: reread the first full word and drop the candidates after `pos`.
        let miss = (swarRead8(arr, first) ^ splat0) | (swarRead8(arr, first + off1) ^ splat1) |
            (swarRead8(arr, first + off2) ^ splat2) | (swarRead8(arr, first + off3) ^ splat3)
        let keep = (1u64 << UInt64((pos - first + 1) * 8)) - 1u64
        let flags = swarZeroByteFlags(miss) & keep
        return if (flags == 0u64) { -1 } else { first + swarLastFlag(flags) }
    }
    while (pos >= first) {
        if (arrayGetUnchecked<UInt8>(arr, pos) == UInt8(splat0 & 0xFFu64) &&
            arrayGetUnchecked<UInt8>(arr, pos + off1) == UInt8(splat1 & 0xFFu64) &&
            arrayGetUnchecked<UInt8>(arr, pos + off2) == UInt8(splat2 & 0xFFu64) &&
            arrayGetUnchecked<UInt8>(arr, pos + off3) == UInt8(splat3 & 0xFFu64)) {
            return pos
        }
        pos--
    }
    return -1
}

@When[backend == "cjnative"]
@OverflowWrapping
func simdProbeSubstr(
    orgRaw: RawArray<UInt8>, orgEnd: Int64, from: Int64, last: Int64,
    patRaw: RawArray<UInt8>, patBase: Int64, patLen: Int64
): Int64 {
    var probeOff = patLen - 1
    var probeByte = arrayGetUnchecked<UInt8>(patRaw, patBase + probeOff)
    var guardOff: Int64 = 0
    var guardByte = arrayGetUnchecked<UInt8>(patRaw, patBase)
    var guardMisses: Int64 = 0
    var work: Int64 = 0
    var pos = from
    while (pos <= last) {
        let hit = scanByteInRange(orgRaw, pos + probeOff, orgEnd, probeByte)
        if (hit < 0) {
            return -1
        }
        let cand = hit - probeOff
        if (cand > last) {
            return -1
        }
        work += VECTOR_OFFSET_32
        if (arrayGetUnchecked<UInt8>(orgRaw, cand + guardOff) == guardByte) {
            let diff = firstSubstrDiff(orgRaw, cand, patRaw, patBase, patLen)
            if (diff == patLen) {
                return cand
            }
            work += diff
            guardOff = probeOff
            guardByte = probeByte
            probeOff = diff
            probeByte = arrayGetUnchecked<UInt8>(patRaw, patBase + diff)
            guardMisses = 0
        } else {
            guardMisses++
            if (guardMisses == 4) {
                (probeOff, guardOff) = (guardOff, probeOff)
                (probeByte, guardByte) = (guardByte, probeByte)
                guardMisses = 0
            }
        }
        pos = cand + 1
        if (work > pos - from + 256) {
            // Hand over: every candidate before `pos` has been rejected.
            return -2 - pos
        }
    }
    return -1
}

@When[backend == "cjnative"]
@OverflowWrapping
func indexOfSubstr(
    orgRaw: RawArray<UInt8>, orgBase: Int64, orgLen: Int64,
    patRaw: RawArray<UInt8>, patBase: Int64, patLen: Int64, startIndex: Int64
): Int64 {
    if (patLen <= 0 || patLen > orgLen || startIndex < 0 || startIndex > orgLen - patLen) {
        return -1
    }
    let orgEnd = orgBase + orgLen
    if (patLen == 1) {
        let b = arrayGetUnchecked<UInt8>(patRaw, patBase)
        let hit = scanByteInRange(orgRaw, orgBase + startIndex, orgEnd, b)
        return if (hit < 0) { -1 } else { hit - orgBase }
    }
    if (patLen == 2 && orgBase + startIndex + 9 <= orgEnd) {
        let first = swarSplat(arrayGetUnchecked<UInt8>(patRaw, patBase))
        let second = swarSplat(arrayGetUnchecked<UInt8>(patRaw, patBase + 1))
        var i = orgBase + startIndex
        // Dense delimiters often match in the first word. For long
        // searches keep the SIMD probe available beyond this first word.
        let limit = if (orgEnd - i >= 256) { i + 9 } else { orgEnd }
        while (i + 9 <= limit) {
            let miss = (swarRead8(orgRaw, i) ^ first) | (swarRead8(orgRaw, i + 1) ^ second)
            if (swarHasZeroByte(miss)) {
                return i - orgBase + swarFirstFlag(swarZeroByteFlags(miss))
            }
            i += 8
        }
        if (limit == orgEnd) {
            let tail = orgEnd - 9
            let miss = (swarRead8(orgRaw, tail) ^ first) | (swarRead8(orgRaw, tail + 1) ^ second)
            return if (swarHasZeroByte(miss)) {
                tail - orgBase + swarFirstFlag(swarZeroByteFlags(miss))
            } else {
                -1
            }
        }
    }
    var off1 = patLen / 3
    var off2 = (patLen * 2) / 3
    let off3 = patLen - 1
    let splat0 = swarSplat(arrayGetUnchecked<UInt8>(patRaw, patBase))
    var splat1 = swarSplat(arrayGetUnchecked<UInt8>(patRaw, patBase + off1))
    var splat2 = swarSplat(arrayGetUnchecked<UInt8>(patRaw, patBase + off2))
    let splat3 = swarSplat(arrayGetUnchecked<UInt8>(patRaw, patBase + off3))
    let last = orgEnd - patLen
    var pos = orgBase + startIndex
    var origin = pos
    // Look for a nearby match first, so that dense matches do not pay for starting up the SIMD stage.
    var stageEnd = if (IS_SIMD_SUPPORTED && last - pos >= 256) { pos + 127 } else { last }
    var work: Int64 = 0
    while (true) {
        let cand = swarProbeForward(orgRaw, pos, stageEnd, orgBase, off1, off2, off3, splat0, splat1, splat2, splat3)
        if (cand < 0) {
            if (stageEnd == last) {
                return -1
            }
            let hit = simdProbeSubstr(orgRaw, orgEnd, stageEnd + 1, last, patRaw, patBase, patLen)
            if (hit >= 0) {
                return hit - orgBase
            }
            if (hit == -1) {
                return -1
            }
            pos = -2 - hit
            if (pos > last) {
                return -1
            }
            origin = pos
            stageEnd = last
            work = 0
            continue
        }
        if (patLen <= SWAR_EXACT_LEN) {
            return cand - orgBase
        }
        let diff = firstSubstrDiff(orgRaw, cand, patRaw, patBase, patLen)
        if (diff == patLen) {
            return cand - orgBase
        }
        pos = cand + 1
        work += diff + 16
        if (work > (pos - origin) * 4 + 1024) {
            return rkIndexOfSubstr(orgRaw, orgBase, orgLen, patRaw, patBase, patLen, pos - orgBase)
        }
        // Probe the byte that just disagreed instead of the older of the two inner probes.
        off1 = off2
        splat1 = splat2
        off2 = diff
        splat2 = swarSplat(arrayGetUnchecked<UInt8>(patRaw, patBase + diff))
    }
    return -1
}

@When[backend == "cjnative"]
@OverflowWrapping
func lastIndexOfSubstr(
    orgRaw: RawArray<UInt8>, orgBase: Int64, orgLen: Int64,
    patRaw: RawArray<UInt8>, patBase: Int64, patLen: Int64, startIndex: Int64
): Int64 {
    if (patLen <= 0 || patLen > orgLen || startIndex < 0 || startIndex > orgLen - patLen) {
        return -1
    }
    var off1 = patLen / 3
    var off2 = (patLen * 2) / 3
    let off3 = patLen - 1
    let splat0 = swarSplat(arrayGetUnchecked<UInt8>(patRaw, patBase))
    var splat1 = swarSplat(arrayGetUnchecked<UInt8>(patRaw, patBase + off1))
    var splat2 = swarSplat(arrayGetUnchecked<UInt8>(patRaw, patBase + off2))
    let splat3 = swarSplat(arrayGetUnchecked<UInt8>(patRaw, patBase + off3))
    let first = orgBase + startIndex
    let last = orgBase + orgLen - patLen
    var pos = last
    var work: Int64 = 0
    while (true) {
        let cand = swarProbeBackward(orgRaw, pos, first, last, off1, off2, off3, splat0, splat1, splat2, splat3)
        if (cand < 0) {
            return -1
        }
        if (patLen <= SWAR_EXACT_LEN) {
            return cand - orgBase
        }
        let diff = firstSubstrDiff(orgRaw, cand, patRaw, patBase, patLen)
        if (diff == patLen) {
            return cand - orgBase
        }
        if (cand == first) {
            return -1
        }
        pos = cand - 1
        work += diff + 16
        if (work > (last - pos) * 4 + 1024) {
            let restLen = pos - orgBase + patLen
            return rkLastIndexOfSubstr(orgRaw, orgBase, restLen, patRaw, patBase, patLen, startIndex)
        }
        // Probe the byte that just disagreed instead of the older of the two inner probes.
        off1 = off2
        splat1 = splat2
        off2 = diff
        splat2 = swarSplat(arrayGetUnchecked<UInt8>(patRaw, patBase + diff))
    }
    return -1
}

@When[backend == "cjnative" && local_mode_api == "on"]
@OverflowWrapping
func rkIndexOfSubstrLocal(
    orgRaw: RawArray<UInt8> @local?, orgBase: Int64, orgLen: Int64,
    patRaw: RawArray<UInt8> @local?, patBase: Int64, patLen: Int64, startIndex: Int64
): Int64 {
    if (startIndex < 0 || patLen <= 0 || startIndex + patLen > orgLen) {
        return -1
    }
    var hashP: UInt64 = 0u64
    var hashO: UInt64 = 0u64
    for (j in 0..patLen) {
        hashP = hashP * PRIME_RK64 + UInt64(arrayGetUnchecked<UInt8>(patRaw, patBase + j))
        hashO = hashO * PRIME_RK64 + UInt64(arrayGetUnchecked<UInt8>(orgRaw, orgBase + startIndex + j))
    }
    if (hashO == hashP && String.compareBytes(orgRaw, orgBase + startIndex, patRaw, patBase, patLen) == 0) {
        return startIndex
    }
    let pow = rkPow64(patLen)
    var i = startIndex + patLen
    while (i < orgLen) {
        let enterB = UInt64(arrayGetUnchecked<UInt8>(orgRaw, orgBase + i))
        let leaveB = UInt64(arrayGetUnchecked<UInt8>(orgRaw, orgBase + i - patLen))
        hashO = hashO * PRIME_RK64 + enterB - pow * leaveB
        i++
        let pos = i - patLen
        if (hashO == hashP && String.compareBytes(orgRaw, orgBase + pos, patRaw, patBase, patLen) == 0) {
            return pos
        }
    }
    return -1
}

@When[backend == "cjnative" && local_mode_api == "on"]
@Frozen
@OverflowWrapping
func swarRead8Local(arr: RawArray<UInt8> @local?, offset: Int64): UInt64 {
    return UInt64(arrayGetUnchecked<UInt8>(arr, offset)) |
        (UInt64(arrayGetUnchecked<UInt8>(arr, offset + 1)) << 8) |
        (UInt64(arrayGetUnchecked<UInt8>(arr, offset + 2)) << 16) |
        (UInt64(arrayGetUnchecked<UInt8>(arr, offset + 3)) << 24) |
        (UInt64(arrayGetUnchecked<UInt8>(arr, offset + 4)) << 32) |
        (UInt64(arrayGetUnchecked<UInt8>(arr, offset + 5)) << 40) |
        (UInt64(arrayGetUnchecked<UInt8>(arr, offset + 6)) << 48) |
        (UInt64(arrayGetUnchecked<UInt8>(arr, offset + 7)) << 56)
}

@When[backend == "cjnative" && local_mode_api == "on"]
@OverflowWrapping
func swarProbeForwardLocal(
    arr: RawArray<UInt8> @local?, from: Int64, last: Int64, floor: Int64,
    off1: Int64, off2: Int64, off3: Int64, splat0: UInt64, splat1: UInt64, splat2: UInt64, splat3: UInt64
): Int64 {
    var pos = from
    let lastWord = last - 7
    while (pos <= lastWord) {
        let miss = (swarRead8Local(arr, pos) ^ splat0) | (swarRead8Local(arr, pos + off1) ^ splat1) |
            (swarRead8Local(arr, pos + off2) ^ splat2) | (swarRead8Local(arr, pos + off3) ^ splat3)
        if (swarHasZeroByte(miss)) {
            return pos + swarFirstFlag(swarZeroByteFlags(miss))
        }
        pos += 8
    }
    if (pos > last) {
        return -1
    }
    if (lastWord >= floor) {
        // Fewer than 8 candidates are left: reread the last full word and drop the candidates before `pos`.
        let miss = (swarRead8Local(arr, lastWord) ^ splat0) | (swarRead8Local(arr, lastWord + off1) ^ splat1) |
            (swarRead8Local(arr, lastWord + off2) ^ splat2) | (swarRead8Local(arr, lastWord + off3) ^ splat3)
        let flags = swarZeroByteFlags(miss) >> UInt64((pos - lastWord) * 8)
        return if (flags == 0u64) { -1 } else { pos + swarFirstFlag(flags) }
    }
    while (pos <= last) {
        if (arrayGetUnchecked<UInt8>(arr, pos) == UInt8(splat0 & 0xFFu64) &&
            arrayGetUnchecked<UInt8>(arr, pos + off1) == UInt8(splat1 & 0xFFu64) &&
            arrayGetUnchecked<UInt8>(arr, pos + off2) == UInt8(splat2 & 0xFFu64) &&
            arrayGetUnchecked<UInt8>(arr, pos + off3) == UInt8(splat3 & 0xFFu64)) {
            return pos
        }
        pos++
    }
    return -1
}

@When[backend == "cjnative" && local_mode_api == "on"]
@OverflowWrapping
func indexOfSubstrLocal(
    orgRaw: RawArray<UInt8> @local?, orgBase: Int64, orgLen: Int64,
    patRaw: RawArray<UInt8> @local?, patBase: Int64, patLen: Int64, startIndex: Int64
): Int64 {
    if (patLen <= 0 || patLen > orgLen || startIndex < 0 || startIndex > orgLen - patLen) {
        return -1
    }
    var off1 = patLen / 3
    var off2 = (patLen * 2) / 3
    let off3 = patLen - 1
    let splat0 = swarSplat(arrayGetUnchecked<UInt8>(patRaw, patBase))
    var splat1 = swarSplat(arrayGetUnchecked<UInt8>(patRaw, patBase + off1))
    var splat2 = swarSplat(arrayGetUnchecked<UInt8>(patRaw, patBase + off2))
    let splat3 = swarSplat(arrayGetUnchecked<UInt8>(patRaw, patBase + off3))
    let last = orgBase + orgLen - patLen
    let origin = orgBase + startIndex
    var pos = origin
    var work: Int64 = 0
    while (true) {
        let cand = swarProbeForwardLocal(orgRaw, pos, last, orgBase, off1, off2, off3, splat0, splat1, splat2, splat3)
        if (cand < 0) {
            return -1
        }
        if (patLen <= SWAR_EXACT_LEN) {
            return cand - orgBase
        }
        var diff: Int64 = 0
        while (diff + 8 <= patLen && swarRead8Local(orgRaw, cand + diff) == swarRead8Local(patRaw, patBase + diff)) {
            diff += 8
        }
        while (diff < patLen &&
            arrayGetUnchecked<UInt8>(orgRaw, cand + diff) == arrayGetUnchecked<UInt8>(patRaw, patBase + diff)) {
            diff++
        }
        if (diff == patLen) {
            return cand - orgBase
        }
        pos = cand + 1
        work += diff + 16
        if (work > (pos - origin) * 4 + 1024) {
            return rkIndexOfSubstrLocal(orgRaw, orgBase, orgLen, patRaw, patBase, patLen, pos - orgBase)
        }
        // Probe the byte that just disagreed instead of the older of the two inner probes.
        off1 = off2
        splat1 = splat2
        off2 = diff
        splat2 = swarSplat(arrayGetUnchecked<UInt8>(patRaw, patBase + diff))
    }
    return -1
}

@When[backend == "cjnative"]
@Frozen
@OverflowWrapping
func swarRead8(arr: RawArray<UInt8>, offset: Int64): UInt64 {
    return UInt64(arrayGetUnchecked<UInt8>(arr, offset)) |
        (UInt64(arrayGetUnchecked<UInt8>(arr, offset + 1)) << 8) |
        (UInt64(arrayGetUnchecked<UInt8>(arr, offset + 2)) << 16) |
        (UInt64(arrayGetUnchecked<UInt8>(arr, offset + 3)) << 24) |
        (UInt64(arrayGetUnchecked<UInt8>(arr, offset + 4)) << 32) |
        (UInt64(arrayGetUnchecked<UInt8>(arr, offset + 5)) << 40) |
        (UInt64(arrayGetUnchecked<UInt8>(arr, offset + 6)) << 48) |
        (UInt64(arrayGetUnchecked<UInt8>(arr, offset + 7)) << 56)
}

@When[backend == "cjnative"]
@Frozen
@OverflowWrapping
func swarZeroByteFlags(x: UInt64): UInt64 {
    let m7f: UInt64 = 0x7F7F_7F7F_7F7F_7F7Fu64
    return (!(((x & m7f) + m7f) | x | m7f)) >> 7
}

@When[backend == "cjnative"]
@Frozen
@OverflowWrapping
func swarSplat(b: UInt8): UInt64 {
    return UInt64(b) * SWAR_ONES
}

// The low seven bits plus a bias never carry into another lane. The two
// high bits test >= lo and >= hi respectively. Exclude non-ASCII bytes.
@When[backend == "cjnative"]
@Frozen
@OverflowWrapping
func swarAsciiRangeFlags(x: UInt64, lo: UInt8, hi: UInt8): UInt64 {
    let low = x & 0x7F7F_7F7F_7F7F_7F7Fu64
    let lower = low + swarSplat(0x80u8 - lo)
    let upper = low + swarSplat(0x80u8 - hi)
    return ((lower & !upper & !x) >> 7) & SWAR_ONES
}

@When[backend == "cjnative"]
@Frozen
@OverflowWrapping
func swarAsciiWhitespaceFlags(x: UInt64): UInt64 {
    return swarZeroByteFlags(x ^ swarSplat(b' ')) | swarAsciiRangeFlags(x, 9, 14)
}

@When[backend == "cjnative"]
@Frozen
@OverflowWrapping
func swarWrite8(dst: RawArray<UInt8>, offset: Int64, x: UInt64): Unit {
    arraySetUnchecked(dst, offset, UInt8(x))
    arraySetUnchecked(dst, offset + 1, UInt8(x >> 8))
    arraySetUnchecked(dst, offset + 2, UInt8(x >> 16))
    arraySetUnchecked(dst, offset + 3, UInt8(x >> 24))
    arraySetUnchecked(dst, offset + 4, UInt8(x >> 32))
    arraySetUnchecked(dst, offset + 5, UInt8(x >> 40))
    arraySetUnchecked(dst, offset + 6, UInt8(x >> 48))
    arraySetUnchecked(dst, offset + 7, UInt8(x >> 56))
}

@When[backend == "cjnative" && local_mode_api == "on"]
@Frozen
@OverflowWrapping
exclave func swarWrite8Local(dst: RawArray<UInt8> @local!, offset: Int64, x: UInt64): Unit {
    arraySetUnchecked(dst, offset, UInt8(x))
    arraySetUnchecked(dst, offset + 1, UInt8(x >> 8))
    arraySetUnchecked(dst, offset + 2, UInt8(x >> 16))
    arraySetUnchecked(dst, offset + 3, UInt8(x >> 24))
    arraySetUnchecked(dst, offset + 4, UInt8(x >> 32))
    arraySetUnchecked(dst, offset + 5, UInt8(x >> 40))
    arraySetUnchecked(dst, offset + 6, UInt8(x >> 48))
    arraySetUnchecked(dst, offset + 7, UInt8(x >> 56))
}

// Cheaper than swarZeroByteFlags(x) != 0, but does not tell which byte is zero.
@When[backend == "cjnative"]
@Frozen
@OverflowWrapping
func swarHasZeroByte(x: UInt64): Bool {
    return ((x - SWAR_ONES) & !x & 0x8080_8080_8080_8080u64) != 0u64
}

// Index of the lowest/highest byte set in `flags`, which holds 0 or 1 per byte and is not zero.
@When[backend == "cjnative"]
@Frozen
@OverflowWrapping
func swarFirstFlag(flags: UInt64): Int64 {
    return Int64(((flags & (0u64 - flags)) * 0x0001_0203_0405_0607u64) >> 56)
}

@When[backend == "cjnative"]
@Frozen
@OverflowWrapping
func swarLastFlag(flags: UInt64): Int64 {
    var x = flags | (flags >> 8)
    x |= x >> 16
    x |= x >> 32
    return Int64((x * SWAR_ONES) >> 56) - 1
}

@When[backend == "cjnative"]
@OverflowWrapping
func countOfByte(arr: RawArray<UInt8>, start: Int64, length: Int64, target: Byte): Int64 {
    if (length <= 0) {
        return 0
    }
    let end = start + length
    var pos = start
    var total: Int64 = 0
    let splat: UInt64 = UInt64(target) * 0x0101_0101_0101_0101u64

    if (IS_SIMD_SUPPORTED && length >= VECTOR_OFFSET_32) {
        var acc: UInt64 = 0u64
        var blocks: Int64 = 0
        while (pos + VECTOR_OFFSET_32 <= end) {
            if (vectorIndexByte32(arr, pos, target) != 32) {
                acc += swarZeroByteFlags(swarRead8(arr, pos) ^ splat)
                acc += swarZeroByteFlags(swarRead8(arr, pos + 8) ^ splat)
                acc += swarZeroByteFlags(swarRead8(arr, pos + 16) ^ splat)
                acc += swarZeroByteFlags(swarRead8(arr, pos + 24) ^ splat)
                blocks++
                if (blocks == 7) {
                    total += Int64((acc * 0x0101_0101_0101_0101u64) >> 56)
                    acc = 0u64
                    blocks = 0
                }
            }
            pos += VECTOR_OFFSET_32
        }
        if (blocks != 0) {
            total += Int64((acc * 0x0101_0101_0101_0101u64) >> 56)
        }
    } else if (length >= 8) {
        var acc: UInt64 = 0u64
        var words: Int64 = 0
        while (pos + 8 <= end) {
            acc += swarZeroByteFlags(swarRead8(arr, pos) ^ splat)
            words++
            if (words == 28) {
                total += Int64((acc * 0x0101_0101_0101_0101u64) >> 56)
                acc = 0u64
                words = 0
            }
            pos += 8
        }
        if (words != 0) {
            total += Int64((acc * 0x0101_0101_0101_0101u64) >> 56)
        }
    }

    while (pos < end) {
        if (arrayGetUnchecked<UInt8>(arr, pos) == target) {
            total++
        }
        pos++
    }
    return total
}

@When[backend == "cjnative"]
@OverflowWrapping
func utf8RuneSize(arr: RawArray<UInt8>, start: Int64, length: Int64): Int64 {
    if (length <= 0) {
        return 0
    }
    let end = start + length
    var pos = start
    var contTotal: Int64 = 0
    if (length >= 8) {
        while (pos + 32 <= end) {
            if ((swarRead8(arr, pos) & 0x8080_8080_8080_8080u64) != 0u64 ||
                (swarRead8(arr, pos + 8) & 0x8080_8080_8080_8080u64) != 0u64 ||
                (swarRead8(arr, pos + 16) & 0x8080_8080_8080_8080u64) != 0u64 ||
                (swarRead8(arr, pos + 24) & 0x8080_8080_8080_8080u64) != 0u64) {
                break
            }
            pos += 32
        }
        while (pos + 8 <= end &&
            (swarRead8(arr, pos) & 0x8080_8080_8080_8080u64) == 0u64) {
            pos += 8
        }
        if (pos == end) {
            return length
        }
        var acc: UInt64 = 0u64
        var words: Int64 = 0
        while (pos + 8 <= end) {
            let w = swarRead8(arr, pos)
            acc += ((w & !(w << 1)) & 0x8080_8080_8080_8080u64) >> 7
            words++
            if (words == 28) {
                contTotal += Int64((acc * 0x0101_0101_0101_0101u64) >> 56)
                acc = 0u64
                words = 0
            }
            pos += 8
        }
        if (words != 0) {
            contTotal += Int64((acc * 0x0101_0101_0101_0101u64) >> 56)
        }
    }
    while (pos < end) {
        if ((arrayGetUnchecked<UInt8>(arr, pos) & 0xC0u8) == 0x80u8) {
            contTotal++
        }
        pos++
    }
    return length - contTotal
}

// The first unit is already encoded. Each non-overlapping copy doubles the
// initialized prefix or fills the remaining whole units on the last iteration.
@Frozen
@When[backend == "cjnative"]
func repeatUtf8Prefix(bytes: RawArray<UInt8>, width: Int64, size: Int64): Unit {
    var used = width
    while (used < size) {
        let count = min(used, size - used)
        intrinsicBuiltInCopyTo<UInt8>(bytes, bytes, 0, used, count)
        used += count
    }
}

@When[backend == "cjnative"]
struct RunesToUtf8Bytes {
    @OverflowWrapping
    public static func getBytes(runes: Array<Rune>): Array<UInt8> {
        var itemBytes: Array<UInt8> = Array<UInt8>(getSize(runes), repeat: 0)
        var itemLen: Int64 = 0
        for (i in 0..runes.size) {
            let r = runes[i]
            if (r.isAscii()) {
                itemBytes[itemLen] = UInt8(UInt32(r))
                itemLen++
            } else {
                itemLen += Rune.intoUtf8Array(r, itemBytes, itemLen)
            }
        }
        return itemBytes
    }

    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave static func getBytesLocal(runes: Array<Rune> @local?): Array<UInt8> @local! {
        var itemBytes: Array<UInt8> @local! = Array<UInt8>(getSize(runes), repeat: 0)
        var itemLen: Int64 = 0
        for (i in 0..Int64(runes.size)) {
            let r = runes[i]
            if (r.isAscii()) {
                itemBytes[itemLen] = UInt8(UInt32(r))
                itemLen++
            } else {
                itemLen += Rune.intoUtf8Array(r, itemBytes, itemLen)
            }
        }
        itemBytes
    }

    @OverflowWrapping
    public static func getBytes(elements: Collection<Rune>): Array<UInt8> {
        let itemBytes: Array<UInt8> = Array<UInt8>(UNICODE_TO_UTF8_MAX_LEN * elements.size, repeat: 0)
        var itemLen: Int64 = 0
        let it = elements.iterator()
        while (true) {
            var c: Rune = match (it.next()) {
                case Some(v) => v
                case None => break
            }
            itemLen += Rune.intoUtf8Array(c, itemBytes, itemLen)
        }
        var bytes: Array<UInt8> = Array<UInt8>(itemLen, repeat: 0)
        bytes[..itemLen] = itemBytes[..itemLen]
        return bytes
    }

    @OverflowWrapping
    @When[local_mode_api == "on"]
    public exclave static func getBytesLocalCollection(value: Collection<Rune> @local?): Array<UInt8> @local! {
        // `size` prop is not dispatchable on a `@local?` interface receiver, so run two
        // passes with fresh iterators: one to count UTF-8 bytes, one to fill the buffer.
        var total: Int64 = 0
        let countIt = value.iterator()
        while (true) {
            let r: Rune = match (countIt.next()) {
                case Some(v) => v
                case None => break
            }
            total += Rune.utf8Size(r)
        }
        var itemBytes: Array<UInt8> @local! = Array<UInt8>(total, repeat: 0)
        var itemLen: Int64 = 0
        let fillIt = value.iterator()
        while (true) {
            let r: Rune = match (fillIt.next()) {
                case Some(v) => v
                case None => break
            }
            itemLen += Rune.intoUtf8Array(r, itemBytes, itemLen)
        }
        itemBytes
    }

    @OverflowWrapping
    public static func getSize(runes: Array<Rune>): Int64 {
        var size: Int64 = 0
        /* Back-to-front traversal can reduce boundary checks and improve performance */
        for (i in runes.size - 1..=0 : -1) {
            size += Rune.utf8Size(runes[i])
        }
        return size
    }

    @OverflowWrapping
    @When[local_mode_api == "on"]
    public static func getSize(runes: Array<Rune> @local?): Int64 {
        var size: Int64 = 0
        /* Back-to-front traversal can reduce boundary checks and improve performance */
        for (i in runes.size - 1..=0 : -1) {
            size += Rune.utf8Size(runes[i])
        }
        return size
    }
}

private func stringIndexOutOfBoundsExceptionMessage(index: Int64, len: Int64): String {
    "The length of the string is ${len}, but the index is ${index}."
}
