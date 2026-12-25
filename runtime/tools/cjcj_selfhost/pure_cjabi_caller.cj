// Pure-Cangjie ABI Live Caller Test (ZERO `foreign func`, ZERO `@C`!)
//
// Imports pure-Cangjie runtime functions directly from `modules/*.cjo`
// (`rt_obj`, `rt_sync`, `rt_loader`, `rt_eh`) and links ONLY against
// `libcangjie-runtime.so` (ZERO `librt_*.a`, ZERO `foreign func`, ZERO `@C`!).
// Exercises direct pure-Cangjie ABI execution across all 4 exported runtime
// packages with zero FFI / saferegion / CalleeSavedStub overhead:
//   - Compiled at `-O0`: calls `_CN6rt_obj*`, `_CN7rt_sync*`, `_CN9rt_loader*`,
//     `_CN5rt_eh*` out-of-line dynamically in `libcangjie-runtime.so`.
//   - Compiled at `-O2`: inlines `@Frozen` `rt_obj` leaf queries from `rt_obj.cjo`
//     and calls `rt_sync`/`rt_loader`/`rt_eh` directly via native Cangjie ABI.

import rt_obj.{
    rtObjGetObjClass, rtObjGetTypeForAny, rtObjGetTypeName,
    rtObjIsInterface, rtObjIsClass, rtObjIsStruct, rtObjIsPrimitive,
    rtObjIsGeneric, rtObjIsEnum, rtObjIsFunction, rtObjIsTuple,
    rtObjIsReflectUnsupportedType, rtObjGetTypeArgs, rtObjGetSuperTypeInfo
}
import rt_sync.{
    syncMutexInit, syncMutexTryLock, syncMutexLock, syncMutexCheckStatus, syncMutexUnlock,
    syncFutureInit, syncFutureIsComplete, syncFutureNotifyAll,
    syncSleepNanos, syncMonotonicNanos
}
import rt_loader.{
    loaderLiveImageCount, loaderFindFuncDesc, loaderIsStaticTypeInfo
}
import rt_eh.{
    ehGetThreadWrapper, ehRecordThrow, ehClearWrapper,
    safepointPageInit, safepointPageArm, safepointPageIsArmed,
    safepointPageDisarm, safepointPageDestroy, classifySegvFault
}

@OverflowWrapping
public func probeClassPred(ti: CPointer<Unit>): Bool {
    return rtObjIsClass(ti)
}

@OverflowWrapping
public func probeSuperInfo(ti: CPointer<Unit>): CPointer<Unit> {
    return rtObjGetSuperTypeInfo(ti)
}

@OverflowWrapping
public func probeSyncSleep(nanos: Int64): Unit {
    syncSleepNanos(nanos)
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

const SEGV_MAPERR: Int32 = 1i32
const SEGV_ACCERR: Int32 = 2i32
const SI_KERNEL_CODE: Int32 = 128i32
const FAULT_SAFEPOINT: Int32 = 1i32
const FAULT_STACK_OVF: Int32 = 2i32
const FAULT_NULL: Int32 = 3i32
const FAULT_NONCANON: Int32 = 4i32

unsafe func setKind(tiPtr: CPointer<Unit>, kind: Int8): Unit {
    CPointer<Int8>(CPointer<UInt8>(tiPtr) + TI_OFF_KIND).write(kind)
}

unsafe func setWord(tiPtr: CPointer<Unit>, off: Int64, val: UInt64): Unit {
    CPointer<UInt64>(CPointer<UInt8>(tiPtr) + off).write(val)
}

main(): Int64 {
    var rc: Int64 = 0
    unsafe {
        // --- [1] rt_obj: all 14 canonical pure-Cangjie ABI entrypoints ---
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

        // --- [2] rt_sync: direct pure-Cangjie Mutex, Future, MonotonicNanos, SleepNanos ---
        let syncBuf = Array<UInt64>(32, repeat: 0u64)
        let hSync = acquireArrayRawData(syncBuf)
        let mtxAddr = UInt64(hSync.pointer.toUIntNative())
        let futAddr = mtxAddr + 128u64

        if (rc == 0 && syncMutexInit(mtxAddr) != 0i32) { println("FAIL: syncMutexInit"); rc = 20 }
        if (rc == 0 && syncMutexCheckStatus(mtxAddr)) { println("FAIL: syncMutexCheckStatus(init)"); rc = 21 }
        if (rc == 0 && !syncMutexTryLock(mtxAddr)) { println("FAIL: syncMutexTryLock"); rc = 22 }
        if (rc == 0 && !syncMutexCheckStatus(mtxAddr)) { println("FAIL: syncMutexCheckStatus(held)"); rc = 23 }
        if (rc == 0) {
            syncMutexLock(mtxAddr) // reentrant depth 2
            syncMutexUnlock(mtxAddr)
            if (!syncMutexCheckStatus(mtxAddr)) { println("FAIL: syncMutexCheckStatus(depth1)"); rc = 24 }
            syncMutexUnlock(mtxAddr)
            if (syncMutexCheckStatus(mtxAddr)) { println("FAIL: syncMutexCheckStatus(unlocked)"); rc = 25 }
        }
        if (rc == 0) {
            syncFutureInit(futAddr)
            if (syncFutureIsComplete(futAddr)) { println("FAIL: syncFutureIsComplete(init)"); rc = 26 }
            syncFutureNotifyAll(futAddr)
            if (!syncFutureIsComplete(futAddr)) { println("FAIL: syncFutureIsComplete(done)"); rc = 27 }
            let t0 = syncMonotonicNanos()
            probeSyncSleep(2_000_000) // 2 ms via _CN7rt_sync14syncSleepNanosHl
            let t1 = syncMonotonicNanos()
            if (t1 <= t0) { println("FAIL: syncSleepNanos/Monotonic"); rc = 28 }
        }
        releaseArrayRawData(hSync)

        // --- [3] rt_loader: direct pure-Cangjie image registry & query calls ---
        if (rc == 0) {
            let liveImgs = loaderLiveImageCount()
            if (liveImgs != 0u64) { println("FAIL: loaderLiveImageCount"); rc = 30 }
            if (loaderFindFuncDesc(0u64) != 0u64) { println("FAIL: loaderFindFuncDesc(0)"); rc = 31 }
            if (loaderIsStaticTypeInfo(0u64)) { println("FAIL: loaderIsStaticTypeInfo(0)"); rc = 32 }
        }

        // --- [4] rt_eh: direct pure-Cangjie ExceptionWrapper & Safepoint/SEGV classifier ---
        if (rc == 0) {
            let w1 = ehGetThreadWrapper()
            let w2 = ehGetThreadWrapper()
            if (w1 == 0u64 || w1 != w2) { println("FAIL: ehGetThreadWrapper"); rc = 40 }
            let _ = ehRecordThrow(0xDEAD_BEEFu64)
            ehClearWrapper(w1)

            let spPage = safepointPageInit()
            if (spPage == 0u64 || safepointPageIsArmed()) { println("FAIL: safepointPageInit"); rc = 41 }
            if (!safepointPageArm() || !safepointPageIsArmed()) { println("FAIL: safepointPageArm"); rc = 42 }
            let gBase = 0x7FFF_0000_0000u64
            let gSize = 16384u64
            if (classifySegvFault(spPage + 8u64, SEGV_ACCERR, gBase, gSize) != FAULT_SAFEPOINT) {
                println("FAIL: classifySegvFault(safepoint)"); rc = 43
            }
            if (rc == 0 && classifySegvFault(gBase + 64u64, SEGV_ACCERR, gBase, gSize) != FAULT_STACK_OVF) {
                println("FAIL: classifySegvFault(stack)"); rc = 44
            }
            if (rc == 0 && classifySegvFault(0u64, SEGV_MAPERR, gBase, gSize) != FAULT_NULL) {
                println("FAIL: classifySegvFault(null)"); rc = 45
            }
            if (rc == 0 && classifySegvFault(0u64, SI_KERNEL_CODE, gBase, gSize) != FAULT_NONCANON) {
                println("FAIL: classifySegvFault(noncanon)"); rc = 46
            }
            if (rc == 0 && (!safepointPageDisarm() || safepointPageIsArmed())) {
                println("FAIL: safepointPageDisarm"); rc = 47
            }
            safepointPageDestroy()
        }
    }

    if (rc == 0) {
        println("PURE_CJABI_CALLER_4PKG_ALL_PASS: OK")
    }
    return rc
}
