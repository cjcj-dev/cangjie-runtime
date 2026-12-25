// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.
//
// Freestanding Pure-Cangjie ABI AArch64 Live Caller Test (ZERO `foreign func`, ZERO `@C`!)
//
// Compiled with `cjc --freestanding --target=aarch64-unknown-linux-gnu` at both
// `-O0` (out-of-line dynamic PLT calls) and `-O2` (`@Frozen` cross-package `.cjo`
// inlining), importing ONLY the staged AArch64 `.cjo` modules (`rt_obj`,
// `rt_sync`, `rt_loader`, `rt_eh`) and linking ONLY against the shared AArch64
// selfhost runtime object (`0` `librt_*.a`, `0` `foreign func`, `0` `@C`).

package a64_caller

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
    loaderLiveImageCount, loaderFindFuncDesc, loaderIsStaticTypeInfo,
    elfLocateMainMetadataHeader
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

@OverflowWrapping
unsafe func setKind(tiPtr: CPointer<Unit>, kind: Int8): Unit {
    CPointer<Int8>(CPointer<UInt8>(tiPtr) + TI_OFF_KIND).write(kind)
}

@OverflowWrapping
unsafe func setWord(tiPtr: CPointer<Unit>, off: Int64, val: UInt64): Unit {
    CPointer<UInt64>(CPointer<UInt8>(tiPtr) + off).write(val)
}

// `scratch` points to a zeroed >= 8192-byte 8-byte-aligned buffer provided by the AArch64 runner.
@OverflowWrapping
public func runPureCjAbiAarch64Checks(scratch: CPointer<UInt8>): Int64 {
    unsafe {
        // --- [1] rt_obj: all 14 canonical pure-Cangjie ABI entrypoints ---
        let superPtr = CPointer<Unit>(scratch + 0)
        let classPtr = CPointer<Unit>(scratch + 96)
        let funcPtr = CPointer<Unit>(scratch + 192)
        let closurePtr = CPointer<Unit>(scratch + 288)
        let objWords = CPointer<UInt64>(scratch + 512)
        let namePtr = scratch + 544
        let argsPtr = CPointer<UInt64>(scratch + 576)

        namePtr.write(0, 68u8)  // 'D'
        namePtr.write(1, 111u8) // 'o'
        namePtr.write(2, 103u8) // 'g'
        namePtr.write(3, 0u8)
        argsPtr.write(0, UInt64(superPtr.toUIntNative()))

        setKind(superPtr, KIND_CLASS)
        setWord(classPtr, TI_OFF_NAME, UInt64(namePtr.toUIntNative()))
        setKind(classPtr, KIND_CLASS)
        setWord(classPtr, TI_OFF_ARGS, UInt64(argsPtr.toUIntNative()))
        setWord(classPtr, TI_OFF_SUPER, UInt64(superPtr.toUIntNative()))

        setKind(funcPtr, KIND_FUNC)
        setKind(closurePtr, KIND_CLASS)
        setWord(closurePtr, TI_OFF_SUPER, UInt64(funcPtr.toUIntNative()))

        objWords.write(0, UInt64(classPtr.toUIntNative()) | (0x00A5u64 << 48))
        let objPtr = CPointer<Unit>(objWords)

        if (rtObjGetObjClass(objPtr).toUIntNative() != classPtr.toUIntNative()) { return 1 }
        if (rtObjGetTypeForAny(objPtr).toUIntNative() != classPtr.toUIntNative()) { return 2 }
        if (rtObjGetTypeName(classPtr).toUIntNative() != namePtr.toUIntNative()) { return 3 }
        if (rtObjGetTypeArgs(classPtr).toUIntNative() != argsPtr.toUIntNative()) { return 4 }
        if (probeSuperInfo(classPtr).toUIntNative() != superPtr.toUIntNative()) { return 5 }
        if (!probeClassPred(classPtr) || rtObjIsStruct(classPtr) || rtObjIsInterface(classPtr)) { return 6 }
        if (!rtObjIsFunction(funcPtr) || !rtObjIsFunction(closurePtr) || rtObjIsFunction(classPtr)) { return 7 }

        setKind(superPtr, KIND_EXPORTED_REF)
        if (!probeClassPred(superPtr)) { return 8 }
        setKind(superPtr, KIND_FOREIGN_PROXY)
        if (!probeClassPred(superPtr)) { return 9 }
        setKind(superPtr, KIND_INTERFACE)
        if (!rtObjIsInterface(superPtr) || probeClassPred(superPtr)) { return 10 }
        setKind(superPtr, KIND_STRUCT)
        if (!rtObjIsStruct(superPtr)) { return 11 }
        setKind(superPtr, KIND_INT64)
        if (!rtObjIsPrimitive(superPtr)) { return 12 }
        setKind(superPtr, KIND_GENERIC_TI)
        if (!rtObjIsGeneric(superPtr)) { return 13 }
        setKind(superPtr, KIND_ENUM)
        if (!rtObjIsEnum(superPtr)) { return 14 }
        setKind(superPtr, KIND_TEMP_ENUM)
        if (!rtObjIsEnum(superPtr)) { return 15 }
        setKind(superPtr, KIND_TUPLE)
        if (!rtObjIsTuple(superPtr)) { return 16 }
        setKind(superPtr, KIND_VARRAY)
        if (!rtObjIsReflectUnsupportedType(superPtr) || rtObjIsReflectUnsupportedType(classPtr)) { return 17 }

        // --- [2] rt_sync: live AArch64 futex(98), nanosleep(101), clock_gettime(113) ---
        let mtxAddr = UInt64((scratch + 1024).toUIntNative())
        let futAddr = UInt64((scratch + 1152).toUIntNative())

        if (syncMutexInit(mtxAddr) != 0i32) { return 20 }
        if (syncMutexCheckStatus(mtxAddr)) { return 21 }
        if (!syncMutexTryLock(mtxAddr)) { return 22 }
        if (!syncMutexCheckStatus(mtxAddr)) { return 23 }
        syncMutexLock(mtxAddr) // reentrant depth 2
        syncMutexUnlock(mtxAddr)
        if (!syncMutexCheckStatus(mtxAddr)) { return 24 }
        syncMutexUnlock(mtxAddr)
        if (syncMutexCheckStatus(mtxAddr)) { return 25 }

        syncFutureInit(futAddr)
        if (syncFutureIsComplete(futAddr)) { return 26 }
        syncFutureNotifyAll(futAddr)
        if (!syncFutureIsComplete(futAddr)) { return 27 }
        let t0 = syncMonotonicNanos()
        probeSyncSleep(2_000_000) // 2 ms via AArch64 SYS_nanosleep (101)
        let t1 = syncMonotonicNanos()
        if (t1 <= t0) { return 28 }

        // --- [3] rt_loader: image registry + AArch64 ELF64 /proc/self/exe openat(56)/lseek(62)/mmap(222) ---
        if (loaderLiveImageCount() != 0u64) { return 30 }
        if (loaderFindFuncDesc(0u64) != 0u64) { return 31 }
        if (loaderIsStaticTypeInfo(0u64)) { return 32 }
        let elfScratch = UInt64((scratch + 4096).toUIntNative())
        if (elfLocateMainMetadataHeader(elfScratch) != 0u64) { return 33 }

        // --- [4] rt_eh: AArch64 tpidr_el0 thread wrapper + safepoint page mmap(222)/mprotect(226) ---
        let w1 = ehGetThreadWrapper()
        let w2 = ehGetThreadWrapper()
        if (w1 == 0u64 || w1 != w2) { return 40 }
        let _ = ehRecordThrow(0xDEAD_BEEFu64)
        ehClearWrapper(w1)

        let spPage = safepointPageInit()
        if (spPage == 0u64 || safepointPageIsArmed()) { return 41 }
        if (!safepointPageArm() || !safepointPageIsArmed()) { return 42 }
        let gBase = 0x7FFF_0000_0000u64
        let gSize = 16384u64
        if (classifySegvFault(spPage + 8u64, SEGV_ACCERR, gBase, gSize) != FAULT_SAFEPOINT) { return 43 }
        if (classifySegvFault(gBase + 64u64, SEGV_ACCERR, gBase, gSize) != FAULT_STACK_OVF) { return 44 }
        if (classifySegvFault(0u64, SEGV_MAPERR, gBase, gSize) != FAULT_NULL) { return 45 }
        if (classifySegvFault(0u64, SI_KERNEL_CODE, gBase, gSize) != FAULT_NONCANON) { return 46 }
        if (!safepointPageDisarm() || safepointPageIsArmed()) { return 47 }
        safepointPageDestroy()
    }
    return 0
}
