// Pure-Cangjie ABI Live Caller Test (ZERO `foreign func`, ZERO `@C`!)
//
// Imports pure-Cangjie runtime functions directly from `modules/*.cjo` across
// ALL 8 exported native runtime packages (`rt_obj`, `rt_sync`, `rt_loader`,
// `rt_eh`, `rt_zgc`, `rt_zgc_cycle`, `rt_sched`, `rt_api` — with `rt_asm`,
// `rt_sys`, `rt_mem` folded transitively: 11/11 native packages live!) and
// links ONLY against `libcangjie-runtime.so` (ZERO `librt_*.a`, ZERO
// `foreign func`, ZERO `@C`!). Exercises direct pure-Cangjie ABI execution
// including the Wave 11 `rt_obj` + `rt_loader` + `rt_eh` leaf decoders.

import rt_obj.{
    TypeInfoRaw,
    rtObjGetObjClass, rtObjGetTypeForAny, rtObjGetTypeName,
    rtObjIsInterface, rtObjIsClass, rtObjIsStruct, rtObjIsPrimitive,
    rtObjIsGeneric, rtObjIsEnum, rtObjIsFunction, rtObjIsTuple,
    rtObjIsReflectUnsupportedType, rtObjGetTypeArgs, rtObjGetSuperTypeInfo,
    rtObjIsWrapperClassForAutoEnv, rtObjGetNumOfFunctionSignatureTypes,
    rtObjGetFunctionSignatureTypes, rtStackMapDecodePrologue, rtStackMapDecodeLineNum
}
import rt_sync.{
    syncMutexInit, syncMutexTryLock, syncMutexLock, syncMutexCheckStatus, syncMutexUnlock,
    syncFutureInit, syncFutureIsComplete, syncFutureNotifyAll,
    syncSleepNanos, syncMonotonicNanos
}
import rt_loader.{
    loaderLiveImageCount, loaderFindFuncDesc, loaderIsStaticTypeInfo,
    cjHeaderIsValid, cjHeaderTableBegin, cjHeaderTableSize,
    cjHeaderReadGcFlagsPacked, cjHeaderValidateGcFlags, cjHeaderSdkVersionCStr,
    funcDescDecodeAtOffset, loaderGetTypeInfoModifier, loaderIsBox,
    loaderGetQualifiedNameLength, loaderGetMethodName, loaderGetMethodModifier,
    loaderMethodEntryPointIsNull, loaderGetNumOfActualParameters,
    loaderGetInstanceFieldModifier, loaderGetStaticFieldModifier,
    loaderGetParameterIndex, loaderGetNumOfEnumConstructorInfos
}
import rt_eh.{
    ehGetThreadWrapper, ehRecordThrow, ehClearWrapper,
    ehEndCatch, ehPersonalityV0, ehScanLsda,
    safepointPageInit, safepointPageArm, safepointPageIsArmed,
    safepointPageDisarm, safepointPageDestroy, classifySegvFault
}
import rt_zgc.{
    zIsPowerOf2, zAlignUp, zAlignDown, zHashUInt32, zForwardingNEntries,
    zPageAgeIsYoung, zPageAgeGeneration, zPageAgeNext,
    zStoreBarrierBufferCreate, zStoreBarrierBufferCurrent,
    zStoreBarrierBufferPending, zStoreBarrierBufferClear, zStoreBarrierBufferDestroy,
    zMarkStackCreate, zMarkStackIsEmpty, zMarkStackIsFull,
    zMarkStackSize, zMarkStackCapacity, zMarkStackDestroy,
    zMarkStripeSetCreate, zMarkStripeSetIsEmpty, zMarkStripeSetPopulation,
    zMarkStripeSetStripeIndexForAddress, zMarkStripeSetDestroy,
    zMarkTlsCreate, zMarkTlsIsEmpty, zMarkTlsDestroy
}
import rt_zgc_cycle.{
    ZH_STAT_MINOR, ZH_STAT_MAJOR, ZH_STAT_BAD_REFS, ZH_STAT_MARKED,
    zHeapCreate, zHeapDestroy, zMutatorCreate, zMutatorResume, zMutatorPark,
    zMutatorAlloc, zRootSet, zRootGet, zPageTypeFor, zPageSizeFor,
    zOffsetOf, zAddressOf, zPageOf, zIsYoungPage,
    zDriverCollectMinor, zDriverCollectMajor, zDriverStat
}
import rt_sched.{
    WorkStealDeque, RawSpinMutex, ReservedSizeLatch,
    DEQUE_STEAL_SUCCESS,
    dequeIsPowerOfTwo, dequeInit, dequeCapacity, dequeApproxLen, dequeIsEmpty,
    pushBottom, popBottom, stealTop,
    alignDownU64, alignUpU64, stableStackRetainTarget,
    reservedLatchInit, reservedLatchTrySet, reservedLatchFreeze,
    schedMonotonicNanos, schedSleepNanos,
    rawMutexTryLock, rawMutexUnlock, handshakeComputeSpinTimeNs
}
import rt_api.{
    RT_API_DEFAULT_HEAP_BYTES,
    rtApiIsInitialized, rtApiInit, rtApiShutdown,
    rtApiHeapBase, rtApiHeapSize, rtApiBootPid, rtApiBootTid,
    rtApiBootTlsBase, rtApiUptimeNanos,
    rtApiNewObject, rtApiGetObjClass,
    rtApiEnterSafe, rtApiLeaveSafe, rtApiRequestMinorCycle,
    rtApiSpawnTask, rtApiPopLocalTask, rtApiStealTask,
    rtApiGetAllocatedHeapSize, rtApiGetGCCount, rtApiGetHandshakesCompleted,
    rtApiGetActiveTaskCount, rtApiGetTlabZeroedBytes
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

@OverflowWrapping
public func probeZgcPageAgeNext(age: UInt8, tenuring: UInt8): UInt8 {
    return zPageAgeNext(age, tenuring)
}

@OverflowWrapping
public func probeRtApiInit(): Bool {
    return rtApiInit()
}

// Local 96-byte TypeInfo layout constants (MClass.h:1316-1354, Flags.h:15-50)
// used only to populate test buffers in memory.
const TI_WORDS: Int64 = 12       // 96 bytes / 8
const TI_OFF_NAME: Int64 = 0
const TI_OFF_KIND: Int64 = 8
const TI_OFF_FLAG: Int64 = 9
const TI_OFF_SIZE: Int64 = 12
const TI_OFF_GCTIB: Int64 = 16
const TI_OFF_TYPE_ARGS_NUM: Int64 = 29
const TI_OFF_ARGS: Int64 = 48
const TI_OFF_SUPER: Int64 = 64
const TI_OFF_REFLECT: Int64 = 88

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

const MIB: UInt64 = 1024u64 * 1024u64

unsafe func setKind(tiPtr: CPointer<Unit>, kind: Int8): Unit {
    CPointer<Int8>(CPointer<UInt8>(tiPtr) + TI_OFF_KIND).write(kind)
}

unsafe func setByte(tiPtr: CPointer<Unit>, off: Int64, val: UInt8): Unit {
    (CPointer<UInt8>(tiPtr) + off).write(val)
}

unsafe func setU32(tiPtr: CPointer<Unit>, off: Int64, val: UInt32): Unit {
    CPointer<UInt32>(CPointer<UInt8>(tiPtr) + off).write(val)
}

unsafe func setWord(tiPtr: CPointer<Unit>, off: Int64, val: UInt64): Unit {
    CPointer<UInt64>(CPointer<UInt8>(tiPtr) + off).write(val)
}

main(): Int64 {
    var rc: Int64 = 0
    unsafe {
        // --- [1] rt_obj: all 17 canonical pure-Cangjie ABI entrypoints + StackMap leaf decoders ---
        let tiWords = Array<UInt64>(5 * TI_WORDS, repeat: 0u64)
        let objWords = Array<UInt64>(2, repeat: 0u64)
        let nameBytes = Array<UInt8>(16, repeat: 0u8)
        nameBytes[0] = 68u8 // 'D'
        nameBytes[1] = 111u8 // 'o'
        nameBytes[2] = 103u8 // 'g'
        // cwName at +8: "p:$Cw$e\0"
        nameBytes[8] = 112u8; nameBytes[9] = 58u8; nameBytes[10] = 36u8; nameBytes[11] = 67u8
        nameBytes[12] = 119u8; nameBytes[13] = 36u8; nameBytes[14] = 101u8; nameBytes[15] = 0u8
        let argsWords = Array<UInt64>(4, repeat: 0u64)

        let hTi = acquireArrayRawData(tiWords)
        let hObj = acquireArrayRawData(objWords)
        let hName = acquireArrayRawData(nameBytes)
        let hArgs = acquireArrayRawData(argsWords)

        let base = CPointer<UInt8>(hTi.pointer)
        let superPtr = CPointer<Unit>(base + 0 * 96)
        let classPtr = CPointer<Unit>(base + 1 * 96)
        let funcPtr = CPointer<Unit>(base + 2 * 96)
        let closurePtr = CPointer<Unit>(base + 3 * 96)
        let sigPtr = CPointer<Unit>(base + 4 * 96)

        hArgs.pointer.write(0, UInt64(superPtr.toUIntNative()))
        hArgs.pointer.write(2, UInt64(sigPtr.toUIntNative()))

        setKind(superPtr, KIND_CLASS)
        setWord(classPtr, TI_OFF_NAME, UInt64(hName.pointer.toUIntNative()))
        setKind(classPtr, KIND_CLASS)
        setWord(classPtr, TI_OFF_ARGS, UInt64(hArgs.pointer.toUIntNative()))
        setWord(classPtr, TI_OFF_SUPER, UInt64(superPtr.toUIntNative()))

        setKind(sigPtr, KIND_TUPLE)
        (CPointer<UInt8>(sigPtr) + TI_OFF_TYPE_ARGS_NUM).write(2u8)
        setWord(sigPtr, TI_OFF_ARGS, UInt64(hArgs.pointer.toUIntNative()))

        setKind(funcPtr, KIND_FUNC)
        setWord(funcPtr, TI_OFF_ARGS, UInt64((hArgs.pointer + 2).toUIntNative()))
        setKind(closurePtr, KIND_CLASS)
        setWord(closurePtr, TI_OFF_NAME, UInt64((hName.pointer + 8).toUIntNative()))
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
        if (rc == 0 && (!rtObjIsWrapperClassForAutoEnv(closurePtr) || rtObjIsWrapperClassForAutoEnv(classPtr))) {
            println("FAIL: rtObjIsWrapperClassForAutoEnv"); rc = 18
        }
        if (rc == 0 && (rtObjGetNumOfFunctionSignatureTypes(funcPtr) != 2u32 ||
                        rtObjGetNumOfFunctionSignatureTypes(closurePtr) != 2u32 ||
                        rtObjGetFunctionSignatureTypes(closurePtr).toUIntNative() != hArgs.pointer.toUIntNative())) {
            println("FAIL: rtObjGetFunctionSignatureTypes"); rc = 19
        }
        if (rc == 0 && (rtStackMapDecodePrologue(CPointer<UInt8>(), CPointer<UInt32>(), CPointer<UInt32>(), 0u32) != 0u32 ||
                        rtStackMapDecodeLineNum(CPointer<UInt8>(), 0, 0, true) != 0u32)) {
            println("FAIL: rtStackMapDecode null guards"); rc = 19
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

        // --- [3a] rt_loader reflection metadata queries on synthetic ReflectInfo ---
        let riWords = Array<UInt64>(8, repeat: 0u64)
        let hRi = acquireArrayRawData(riWords)
        CPointer<UInt32>(CPointer<UInt8>(hRi.pointer) + 8).write(0x25u32) // MODIFIER_BOXCLASS (0x20) | 0x05
        (CPointer<UInt8>(classPtr) + TI_OFF_FLAG).write(0x40u8)           // FLAG_REFLECTION
        setWord(classPtr, TI_OFF_REFLECT, UInt64(hRi.pointer.toUIntNative()))
        if (rc == 0 && (loaderGetTypeInfoModifier(classPtr) != 0x25u32 || !loaderIsBox(classPtr))) {
            println("FAIL: loaderGetTypeInfoModifier/loaderIsBox"); rc = 33
        }
        if (rc == 0 && (loaderGetQualifiedNameLength(classPtr) != 0u32 ||
                        !loaderGetMethodName(CPointer<Unit>()).isNull() ||
                        loaderGetMethodModifier(CPointer<Unit>()) != 0u32 ||
                        !loaderMethodEntryPointIsNull(CPointer<Unit>()) ||
                        loaderGetNumOfActualParameters(CPointer<Unit>()) != 0u32 ||
                        loaderGetInstanceFieldModifier(CPointer<Unit>()) != 0u32 ||
                        loaderGetStaticFieldModifier(CPointer<Unit>()) != 0u32 ||
                        loaderGetParameterIndex(CPointer<Unit>()) != 0u32 ||
                        loaderGetNumOfEnumConstructorInfos(classPtr) != 0u32)) {
            println("FAIL: rt_loader reflect leaf null/type guards"); rc = 34
        }

        releaseArrayRawData(hRi)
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

        // --- [3b] rt_loader: direct pure-Cangjie image registry & CJFileHeaderV2 / MFuncDesc queries ---
        if (rc == 0) {
            let liveImgs = loaderLiveImageCount()
            if (liveImgs != 0u64) { println("FAIL: loaderLiveImageCount"); rc = 30 }
            if (loaderFindFuncDesc(0u64) != 0u64) { println("FAIL: loaderFindFuncDesc(0)"); rc = 31 }
            if (loaderIsStaticTypeInfo(0u64)) { println("FAIL: loaderIsStaticTypeInfo(0)"); rc = 32 }
            if (cjHeaderIsValid(0u64) ||
                cjHeaderTableBegin(0u64, 0) != 0u64 ||
                cjHeaderTableSize(0u64, 0) != 0u32 ||
                cjHeaderReadGcFlagsPacked(0u64) != 0u32 ||
                cjHeaderValidateGcFlags(0u64) == 0i32 ||
                !cjHeaderSdkVersionCStr(0u64).isNull() ||
                funcDescDecodeAtOffset(0u64, 8u32, CPointer<UInt8>(), 0) != 0) {
                println("FAIL: cjHeader*/funcDescDecodeAtOffset null guards"); rc = 35
            }
        }

        // --- [4] rt_eh: direct pure-Cangjie ExceptionWrapper, LSDA scanner & Safepoint/SEGV classifier ---
        if (rc == 0) {
            ehEndCatch()
            if (ehPersonalityV0() != 0i32) { println("FAIL: ehPersonalityV0"); rc = 48 }
            if (ehScanLsda(CPointer<UInt8>(), 0u64, 0u64, 0u64, CPointer<UInt64>(), CPointer<UInt64>())) {
                println("FAIL: ehScanLsda(null)"); rc = 49
            }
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

        // --- [5] rt_zgc: direct pure-Cangjie generational ZGC substrate ---
        if (rc == 0) {
            if (!zIsPowerOf2(4096u64) || zIsPowerOf2(3000u64)) { println("FAIL: zIsPowerOf2"); rc = 50 }
            if (rc == 0 && (zAlignUp(17u64, 16u64) != 32u64 || zAlignDown(31u64, 16u64) != 16u64)) {
                println("FAIL: zAlignUp/Down"); rc = 51
            }
            if (rc == 0 && (zHashUInt32(0x12345678u32) == 0u32 || zForwardingNEntries(5u64) < 8u64)) {
                println("FAIL: zHashUInt32/zForwardingNEntries"); rc = 52
            }
            if (rc == 0 && (!zPageAgeIsYoung(0u8) || zPageAgeGeneration(0u8) != 0u8 || probeZgcPageAgeNext(0u8, 3u8) != 1u8)) {
                println("FAIL: zPageAgeNext"); rc = 53
            }
            let sbb = zStoreBarrierBufferCreate(0x1000u64)
            let sbbNull = CPointer<Unit>(sbb).isNull()
            if (rc == 0 && (sbbNull || zStoreBarrierBufferPending(sbb) != 0u64)) {
                println("FAIL: zStoreBarrierBufferCreate"); rc = 54
            }
            if (!sbbNull) {
                let _ = zStoreBarrierBufferCurrent(sbb)
                zStoreBarrierBufferClear(sbb)
                zStoreBarrierBufferDestroy(sbb)
            }
            let ms = zMarkStackCreate(true)
            let msNull = CPointer<Unit>(ms).isNull()
            if (rc == 0 && (msNull || !zMarkStackIsEmpty(ms) || zMarkStackIsFull(ms) || zMarkStackSize(ms) != 0u64 || zMarkStackCapacity(ms) == 0u64)) {
                println("FAIL: zMarkStackCreate"); rc = 55
            }
            if (!msNull) { zMarkStackDestroy(ms) }
            let mset = zMarkStripeSetCreate(4u64)
            let mtls = zMarkTlsCreate(4u64)
            let msetNull = CPointer<Unit>(mset).isNull()
            let mtlsNull = CPointer<Unit>(mtls).isNull()
            if (rc == 0 && (msetNull || !zMarkStripeSetIsEmpty(mset) || zMarkStripeSetPopulation(mset) != 0u64 || zMarkStripeSetStripeIndexForAddress(mset, 0x200000u64) >= 4u64)) {
                println("FAIL: zMarkStripeSetCreate"); rc = 56
            }
            if (rc == 0 && (mtlsNull || !zMarkTlsIsEmpty(mtls))) {
                println("FAIL: zMarkTlsCreate"); rc = 57
            }
            if (!mtlsNull) { zMarkTlsDestroy(mtls) }
            if (!msetNull) { zMarkStripeSetDestroy(mset) }
        }

        // --- [6] rt_zgc_cycle: live pure-Cangjie minor & major ZGC cycle (isolated off-heap arena) ---
        if (rc == 0) {
            if (zPageTypeFor(64u64) != 0u8 || zPageSizeFor(0u8, 64u64) != 2u64 * MIB) {
                println("FAIL: zPageTypeFor/SizeFor"); rc = 60
            }
            let zTiWords = Array<UInt64>(TI_WORDS, repeat: 0u64)
            let hZTi = acquireArrayRawData(zTiWords)
            let zTiUnit = CPointer<Unit>(hZTi.pointer)
            // Leaf class: kind=0x80 (CLASS), flag=0 (no refs), size=24B, gctib=0
            setByte(zTiUnit, TI_OFF_KIND, 0x80u8)
            setByte(zTiUnit, TI_OFF_FLAG, 0u8)
            setU32(zTiUnit, TI_OFF_SIZE, 24u32)
            setWord(zTiUnit, TI_OFF_GCTIB, 0u64)
            let zTiAddr = UInt64(hZTi.pointer.toUIntNative())

            let zHeap = zHeapCreate(16u64 * MIB, 64u64 * MIB, 2u64)
            if (rc == 0 && zHeap == 0u64) { println("FAIL: zHeapCreate"); rc = 61 }
            if (rc == 0) {
                let zMut = zMutatorCreate(zHeap, 4u64)
                if (zMut == 0u64) { println("FAIL: zMutatorCreate"); rc = 62 }
                if (rc == 0) {
                    zMutatorResume(zMut)
                    let liveObj = zMutatorAlloc(zMut, zTiAddr, 0u64)
                    if (liveObj == 0u64) { println("FAIL: zMutatorAlloc"); rc = 63 }
                    if (rc == 0) {
                        let pg = zPageOf(zHeap, liveObj)
                        let off = zOffsetOf(zHeap, liveObj)
                        if (pg == 0u64 || !zIsYoungPage(pg) || zAddressOf(zHeap, off) != liveObj) {
                            println("FAIL: zPageOf/zOffsetOf"); rc = 64
                        }
                        zRootSet(zMut, 0u64, liveObj)
                        if (rc == 0 && zRootGet(zMut, 0u64) != liveObj) {
                            println("FAIL: zRootSet/Get"); rc = 65
                        }
                    }
                    zMutatorPark(zMut)
                    if (rc == 0 && !zDriverCollectMinor(zHeap)) {
                        println("FAIL: zDriverCollectMinor"); rc = 66
                    }
                    if (rc == 0 && (zDriverStat(zHeap, ZH_STAT_MINOR) != 1u64 || zDriverStat(zHeap, ZH_STAT_BAD_REFS) != 0u64 || zDriverStat(zHeap, ZH_STAT_MARKED) < 1u64)) {
                        println("FAIL: zDriverStat(minor)"); rc = 67
                    }
                    if (rc == 0 && !zDriverCollectMajor(zHeap)) {
                        println("FAIL: zDriverCollectMajor"); rc = 68
                    }
                    if (rc == 0 && (zDriverStat(zHeap, ZH_STAT_MAJOR) != 1u64 || zDriverStat(zHeap, ZH_STAT_BAD_REFS) != 0u64)) {
                        println("FAIL: zDriverStat(major)"); rc = 69
                    }
                }
                zHeapDestroy(zHeap)
            }
            releaseArrayRawData(hZTi)
        }

        // --- [7] rt_sched: direct pure-Cangjie Chase-Lev WorkStealDeque, SpinMutex, Latch & Clock ---
        if (rc == 0) {
            if (!dequeIsPowerOfTwo(64u64) || dequeIsPowerOfTwo(63u64)) { println("FAIL: dequeIsPowerOfTwo"); rc = 70 }
            if (rc == 0 && (alignDownU64(4099u64, 4096u64) != 4096u64 || alignUpU64(4097u64, 4096u64) != 8192u64)) {
                println("FAIL: alignUp/DownU64"); rc = 71
            }
            if (rc == 0 && (stableStackRetainTarget(65536u64, 4096u64) < 65536u64 || handshakeComputeSpinTimeNs(4u32) <= 0)) {
                println("FAIL: stableStackRetainTarget/handshakeSpin"); rc = 72
            }

            let schedBuf = Array<UInt64>(128, repeat: 0u64)
            let dqSlots = Array<UInt64>(16, repeat: 0u64)
            let hSched = acquireArrayRawData(schedBuf)
            let hSlots = acquireArrayRawData(dqSlots)

            let dqPtr = CPointer<WorkStealDeque>(hSched.pointer)
            let mtxPtr = CPointer<RawSpinMutex>(CPointer<UInt8>(hSched.pointer) + 512)
            let latchPtr = CPointer<ReservedSizeLatch>(CPointer<UInt8>(hSched.pointer) + 576)

            if (rc == 0 && (!dequeInit(dqPtr, hSlots.pointer, 16u64) || dequeCapacity(dqPtr) != 16u64 || !dequeIsEmpty(dqPtr))) {
                println("FAIL: dequeInit"); rc = 73
            }
            if (rc == 0 && (!pushBottom(dqPtr, 0xAA01u64) || !pushBottom(dqPtr, 0xBB02u64) || dequeApproxLen(dqPtr) != 2u64)) {
                println("FAIL: pushBottom"); rc = 74
            }
            if (rc == 0) {
                let st = stealTop(dqPtr)
                let pp = popBottom(dqPtr)
                if (st.status != DEQUE_STEAL_SUCCESS || st.item != 0xAA01u64 || !pp.ok || pp.item != 0xBB02u64 || !dequeIsEmpty(dqPtr)) {
                    println("FAIL: stealTop/popBottom"); rc = 75
                }
            }
            if (rc == 0) {
                if (!rawMutexTryLock(mtxPtr) || rawMutexTryLock(mtxPtr)) { println("FAIL: rawMutexTryLock"); rc = 76 }
                rawMutexUnlock(mtxPtr)
                if (rc == 0 && !rawMutexTryLock(mtxPtr)) { println("FAIL: rawMutexUnlock"); rc = 77 }
                rawMutexUnlock(mtxPtr)

                reservedLatchInit(latchPtr, 4096u64)
                if (rc == 0 && (!reservedLatchTrySet(latchPtr, 8192u64) || reservedLatchFreeze(latchPtr) != 8192u64)) {
                    println("FAIL: reservedLatch"); rc = 78
                }
                let s0 = schedMonotonicNanos()
                schedSleepNanos(1_000_000)
                let s1 = schedMonotonicNanos()
                if (rc == 0 && s1 <= s0) { println("FAIL: schedSleepNanos"); rc = 79 }
            }
            releaseArrayRawData(hSlots)
            releaseArrayRawData(hSched)
        }

        // --- [8] rt_api: live pure-Cangjie L0->L4 runtime API lifecycle (isolated off-heap arena) ---
        if (rc == 0) {
            if (rtApiIsInitialized()) { println("FAIL: rtApiIsInitialized(pre)"); rc = 80 }
            if (rc == 0 && (!probeRtApiInit() || !rtApiIsInitialized())) { println("FAIL: rtApiInit"); rc = 81 }
            if (rc == 0) {
                if (rtApiHeapBase() == 0u64 || rtApiHeapSize() != RT_API_DEFAULT_HEAP_BYTES || rtApiBootPid() == 0u64 || rtApiBootTid() == 0u64 || rtApiBootTlsBase() == 0u64) {
                    println("FAIL: rtApiBootTelemetry"); rc = 82
                }
                let _ = rtApiUptimeNanos()

                let apiTiWords = Array<UInt64>(TI_WORDS, repeat: 0u64)
                let hApiTi = acquireArrayRawData(apiTiWords)
                let apiTiUnit = CPointer<Unit>(hApiTi.pointer)
                setKind(apiTiUnit, KIND_CLASS)
                setU32(apiTiUnit, TI_OFF_SIZE, 24u32)
                let apiTiPtr = CPointer<TypeInfoRaw>(hApiTi.pointer)

                let obj = rtApiNewObject(apiTiPtr, 32u32)
                if (rc == 0 && (obj == 0u64 || CPointer<Unit>(rtApiGetObjClass(obj)).toUIntNative() != apiTiUnit.toUIntNative())) {
                    println("FAIL: rtApiNewObject/GetObjClass"); rc = 83
                }
                if (rc == 0 && (rtApiGetAllocatedHeapSize() == 0u64 || rtApiGetTlabZeroedBytes() == 0u64)) {
                    println("FAIL: rtApiAllocCounters"); rc = 84
                }
                if (rc == 0 && (!rtApiSpawnTask(0xCAFE_1234u64, false) || rtApiGetActiveTaskCount() != 1u64 || rtApiPopLocalTask() != 0xCAFE_1234u64)) {
                    println("FAIL: rtApiSpawn/PopTask"); rc = 85
                }
                if (rc == 0 && (!rtApiSpawnTask(0xBEEF_5678u64, true) || rtApiStealTask() != 0xBEEF_5678u64)) {
                    println("FAIL: rtApiStealTask"); rc = 86
                }
                if (rc == 0) {
                    var m: UInt64 = 0u64
                    while (m < 4u64) {
                        let _ = rtApiEnterSafe(m)
                        m = m + 1u64
                    }
                    let gcCount = rtApiRequestMinorCycle()
                    m = 0u64
                    while (m < 4u64) {
                        let _ = rtApiLeaveSafe(m)
                        m = m + 1u64
                    }
                    if (gcCount < 1u64 || rtApiGetGCCount() < 1u64 || rtApiGetHandshakesCompleted() < 1u64) {
                        println("FAIL: rtApiRequestMinorCycle"); rc = 87
                    }
                }
                releaseArrayRawData(hApiTi)

                if (rc == 0 && (!rtApiShutdown() || rtApiIsInitialized())) {
                    println("FAIL: rtApiShutdown"); rc = 88
                }
            }
        }
    }

    if (rc == 0) {
        println("PURE_CJABI_CALLER_8PKG_ALL11_PASS: OK")
    }
    return rc
}
