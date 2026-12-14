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

extend Int64 <: ToString {
    @Frozen
    @OverflowWrapping
    public func toString(): String {
        if (this >= 0) {
            if (this < 100) {
                if (this < 10) {
                    return String(DIGITS100_STR.myData, DIGITS100_STR.start + UInt32(this * 2 + 1), 1u32)
                }
                return String(DIGITS100_STR.myData, DIGITS100_STR.start + UInt32(this * 2), 2u32)
            }
            let unum = UInt64(this)
            let numLen = calcNumLen(unum)
            let raw = rawArrayAllocate<UInt8>(numLen)
            writeDigits64(unum, numLen, raw)
            return String(raw, 0u32, UInt32(numLen))
        } else {
            if (this >= -9) {
                return String(NEG_DIGITS10_STR.myData, NEG_DIGITS10_STR.start + UInt32((-this) * 2), 2u32)
            }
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
            if (this < 100i32) {
                if (this < 10i32) {
                    return String(DIGITS100_STR.myData, DIGITS100_STR.start + UInt32(this * 2i32 + 1i32), 1u32)
                }
                return String(DIGITS100_STR.myData, DIGITS100_STR.start + UInt32(this * 2i32), 2u32)
            }
            let unum = UInt32(this)
            let numLen = calcNumLen32(unum)
            let raw = rawArrayAllocate<UInt8>(numLen)
            writeDigits32(unum, numLen, raw)
            return String(raw, 0u32, UInt32(numLen))
        } else {
            if (this >= -9i32) {
                return String(NEG_DIGITS10_STR.myData, NEG_DIGITS10_STR.start + UInt32((-this) * 2i32), 2u32)
            }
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
        if (this < 100u64) {
            if (this < 10u64) {
                return String(DIGITS100_STR.myData, DIGITS100_STR.start + UInt32(this * 2u64 + 1u64), 1u32)
            }
            return String(DIGITS100_STR.myData, DIGITS100_STR.start + UInt32(this * 2u64), 2u32)
        }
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
        if (this < 100u32) {
            if (this < 10u32) {
                return String(DIGITS100_STR.myData, DIGITS100_STR.start + UInt32(this * 2u32 + 1u32), 1u32)
            }
            return String(DIGITS100_STR.myData, DIGITS100_STR.start + UInt32(this * 2u32), 2u32)
        }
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
    public func toString(): String {
        let p: CPointer<UInt8> = unsafe { CJ_CORE_Float64ToCPointer(this) }
        if (p.isNull()) {
            return String()
        }
        let s: String = unsafe { createStrFromCPointer(p) }
        unsafe { LibC.free(p) }
        return s
    }
    @When[local_mode_api == "on"]
    public exclave func toString(this @local?): String @local! {
        let p: CPointer<UInt8> = unsafe { CJ_CORE_Float64ToCPointer(this) }
        if (p.isNull()) {
            return String()
        }
        let s: String @local! = unsafe { createStrLocalFromCPointer(p) }
        unsafe { LibC.free(p) }
        return s
    }
}

extend Float32 <: ToString {
    public func toString(): String {
        return Float64(this).toString()
    }
    @When[local_mode_api == "on"]
    public exclave func toString(this @local?): String @local! {
        Float64(this).toString()
    }
}

extend Float16 <: ToString {
    public func toString(): String {
        return Float64(this).toString()
    }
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
