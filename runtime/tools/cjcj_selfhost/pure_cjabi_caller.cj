// Pure-Cangjie ABI Live Caller Test (ZERO `foreign func`, ZERO `@C`!)
//
// Imports ONLY the 14 canonical pure-Cangjie ABI functions from `rt_obj.cjo`
// and links ONLY against `libcangjie-runtime.so` (no `librt_obj.a`).
// Exercises all 14 `_CN6rt_obj*` exports with zero FFI / saferegion /
// CalleeSavedStub overhead:
//   - Compiled at `-O0`: calls `_CN6rt_obj*` out-of-line dynamically in
//     `libcangjie-runtime.so` (verified via `nm -D -u` + disassembly + live R2G).
//   - Compiled at `-O2`: inlines `@Frozen` `rtObj*` bodies directly from
//     `rt_obj.cjo` into the caller (verified via disassembly).

import rt_obj.{
    rtObjGetObjClass, rtObjGetTypeForAny, rtObjGetTypeName,
    rtObjIsInterface, rtObjIsClass, rtObjIsStruct, rtObjIsPrimitive,
    rtObjIsGeneric, rtObjIsEnum, rtObjIsFunction, rtObjIsTuple,
    rtObjIsReflectUnsupportedType, rtObjGetTypeArgs, rtObjGetSuperTypeInfo
}

@OverflowWrapping
public func probeClassPred(ti: CPointer<Unit>): Bool {
    return rtObjIsClass(ti)
}

@OverflowWrapping
public func probeSuperInfo(ti: CPointer<Unit>): CPointer<Unit> {
    return rtObjGetSuperTypeInfo(ti)
}

// Local 96-byte TypeInfo layout constants (MClass.h:1316-1354, Flags.h:15-50)
// used only to populate test buffers in memory.
const TI_WORDS: Int64 = 12       // 96 bytes / 8
const TI_OFF_NAME: Int64 = 0
const TI_OFF_KIND: Int64 = 8
const TI_OFF_ARGS: Int64 = 48
const TI_OFF_SUPER: Int64 = 64

const KIND_INT64: Int8 = 12i8
const KIND_VARRAY: Int8 = 20i8
const KIND_TUPLE: Int8 = 21i8
const KIND_STRUCT: Int8 = 22i8
const KIND_ENUM: Int8 = 23i8
const KIND_CLASS: Int8 = -128i8
const KIND_INTERFACE: Int8 = -127i8
const KIND_FUNC: Int8 = -125i8
const KIND_TEMP_ENUM: Int8 = -124i8
const KIND_FOREIGN_PROXY: Int8 = -122i8
const KIND_EXPORTED_REF: Int8 = -121i8
const KIND_GENERIC_TI: Int8 = -1i8

unsafe func setKind(tiPtr: CPointer<Unit>, kind: Int8): Unit {
    CPointer<Int8>(CPointer<UInt8>(tiPtr) + TI_OFF_KIND).write(kind)
}

unsafe func setWord(tiPtr: CPointer<Unit>, off: Int64, val: UInt64): Unit {
    CPointer<UInt64>(CPointer<UInt8>(tiPtr) + off).write(val)
}

main(): Int64 {
    var rc: Int64 = 0
    unsafe {
        let tiWords = Array<UInt64>(4 * TI_WORDS, repeat: 0u64)
        let objWords = Array<UInt64>(2, repeat: 0u64)
        let nameBytes = Array<UInt8>(8, repeat: 0u8)
        nameBytes[0] = 68u8 // 'D'
        nameBytes[1] = 111u8 // 'o'
        nameBytes[2] = 103u8 // 'g'
        let argsWords = Array<UInt64>(2, repeat: 0u64)

        let hTi = acquireArrayRawData(tiWords)
        let hObj = acquireArrayRawData(objWords)
        let hName = acquireArrayRawData(nameBytes)
        let hArgs = acquireArrayRawData(argsWords)

        let base = CPointer<UInt8>(hTi.pointer)
        let superPtr = CPointer<Unit>(base + 0 * 96)
        let classPtr = CPointer<Unit>(base + 1 * 96)
        let funcPtr = CPointer<Unit>(base + 2 * 96)
        let closurePtr = CPointer<Unit>(base + 3 * 96)

        hArgs.pointer.write(0, UInt64(superPtr.toUIntNative()))

        setKind(superPtr, KIND_CLASS)
        setWord(classPtr, TI_OFF_NAME, UInt64(hName.pointer.toUIntNative()))
        setKind(classPtr, KIND_CLASS)
        setWord(classPtr, TI_OFF_ARGS, UInt64(hArgs.pointer.toUIntNative()))
        setWord(classPtr, TI_OFF_SUPER, UInt64(superPtr.toUIntNative()))

        setKind(funcPtr, KIND_FUNC)
        setKind(closurePtr, KIND_CLASS)
        setWord(closurePtr, TI_OFF_SUPER, UInt64(funcPtr.toUIntNative()))

        // StateWord low 48 bits hold TypeInfo* address; upper 16 bits carry state bits.
        hObj.pointer.write(0, UInt64(classPtr.toUIntNative()) | (0x00A5u64 << 48))
        let objPtr = CPointer<Unit>(hObj.pointer)

        if (rtObjGetObjClass(objPtr).toUIntNative() != classPtr.toUIntNative()) {
            println("FAIL: rtObjGetObjClass"); rc = 1
        }
        if (rc == 0 && rtObjGetTypeForAny(objPtr).toUIntNative() != classPtr.toUIntNative()) {
            println("FAIL: rtObjGetTypeForAny"); rc = 2
        }
        if (rc == 0 && rtObjGetTypeName(classPtr).toUIntNative() != hName.pointer.toUIntNative()) {
            println("FAIL: rtObjGetTypeName"); rc = 3
        }
        if (rc == 0 && rtObjGetTypeArgs(classPtr).toUIntNative() != hArgs.pointer.toUIntNative()) {
            println("FAIL: rtObjGetTypeArgs"); rc = 4
        }
        if (rc == 0 && probeSuperInfo(classPtr).toUIntNative() != superPtr.toUIntNative()) {
            println("FAIL: rtObjGetSuperTypeInfo"); rc = 5
        }
        if (rc == 0 && (!probeClassPred(classPtr) || rtObjIsStruct(classPtr) || rtObjIsInterface(classPtr))) {
            println("FAIL: rtObjIsClass"); rc = 6
        }
        if (rc == 0 && (!rtObjIsFunction(funcPtr) || !rtObjIsFunction(closurePtr) || rtObjIsFunction(classPtr))) {
            println("FAIL: rtObjIsFunction"); rc = 7
        }

        // Verify all remaining TypeKind predicates (including v0.0.8 EXPORTED_REF/FOREIGN_PROXY).
        setKind(superPtr, KIND_EXPORTED_REF)
        if (rc == 0 && !probeClassPred(superPtr)) { println("FAIL: EXPORTED_REF"); rc = 8 }
        setKind(superPtr, KIND_FOREIGN_PROXY)
        if (rc == 0 && !probeClassPred(superPtr)) { println("FAIL: FOREIGN_PROXY"); rc = 9 }
        setKind(superPtr, KIND_INTERFACE)
        if (rc == 0 && (!rtObjIsInterface(superPtr) || probeClassPred(superPtr))) { println("FAIL: IsInterface"); rc = 10 }
        setKind(superPtr, KIND_STRUCT)
        if (rc == 0 && !rtObjIsStruct(superPtr)) { println("FAIL: IsStruct"); rc = 11 }
        setKind(superPtr, KIND_INT64)
        if (rc == 0 && !rtObjIsPrimitive(superPtr)) { println("FAIL: IsPrimitive"); rc = 12 }
        setKind(superPtr, KIND_GENERIC_TI)
        if (rc == 0 && !rtObjIsGeneric(superPtr)) { println("FAIL: IsGeneric"); rc = 13 }
        setKind(superPtr, KIND_ENUM)
        if (rc == 0 && !rtObjIsEnum(superPtr)) { println("FAIL: IsEnum"); rc = 14 }
        setKind(superPtr, KIND_TEMP_ENUM)
        if (rc == 0 && !rtObjIsEnum(superPtr)) { println("FAIL: IsTempEnum"); rc = 15 }
        setKind(superPtr, KIND_TUPLE)
        if (rc == 0 && !rtObjIsTuple(superPtr)) { println("FAIL: IsTuple"); rc = 16 }
        setKind(superPtr, KIND_VARRAY)
        if (rc == 0 && (!rtObjIsReflectUnsupportedType(superPtr) || rtObjIsReflectUnsupportedType(classPtr))) {
            println("FAIL: IsReflectUnsupportedType"); rc = 17
        }

        releaseArrayRawData(hArgs)
        releaseArrayRawData(hName)
        releaseArrayRawData(hObj)
        releaseArrayRawData(hTi)
    }

    if (rc == 0) {
        println("PURE_CJABI_CALLER_14_OF_14: OK")
    }
    return rc
}
