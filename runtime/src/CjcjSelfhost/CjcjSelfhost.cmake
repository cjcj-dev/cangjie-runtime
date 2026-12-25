# Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
# This source file is part of the Cangjie project, licensed under Apache-2.0
# with Runtime Library Exception.
#
# See https://cangjie-lang.cn/pages/LICENSE for license information.

# CJCJ_SELFHOST_RUNTIME: compile all 11 pure-Cangjie native cjcj-runtime
# packages with `cjc --freestanding -O2`, emit their `.cjo` metadata, and link
# their direct Pure-Cangjie ABI exports (`_CN6rt_obj*`, `_CN7rt_sync*`,
# `_CN9rt_loader*`, `_CN5rt_eh*`, `_CN6rt_zgc*`, `_CN12rt_zgc_cycle*`,
# `_CN8rt_sched*`, `_CN6rt_api*`) + 1-byte `ret` freestanding package lifecycle
# stubs (`_CGP<len><pkg>{ii,il,if}Hv`) directly into libcangjie-runtime.{so,a}
# (with zero `@C` wrappers).
#
#   ON  (default on native Linux x86_64):
#       - Exports canonical Pure-Cangjie ABI symbols `_CN6rt_obj*` (14 rtObj*
#         + 11 leaf helpers) + `modules/rt_obj.cjo`.
#       - When CJCJ_SELFHOST_EXTENDED_PACKAGES is AUTO (default) or ON and
#         CJCJ_SELFHOST_CJC supports cross-package `--freestanding` `rt_mem`
#         (v0.0.8+ with FreestandingCore fix `2652075404`), folds in ALL 11
#         native pure-Cangjie packages (`rt_asm`, `rt_sys`, `rt_mem`, `rt_obj`,
#         `rt_loader`, `rt_zgc`, `rt_sched`, `rt_zgc_cycle`, `rt_sync`,
#         `rt_eh`, `rt_api`) and stages all 11 `.cjo` modules.
#       - Compiles out the replaced C++ TypeInfo leaf definitions in
#         CompilerCalls.cpp and CommonAlias.h under `CJCJ_SELFHOST_TYPEINFO_LEAF=1`.
#         (Legacy C++ ZGC/CJThread/Mutex/Monitor entrypoints remain intact with
#         zero heap-owner conflict.)
#       - When CJCJ_SELFHOST_LEGACY_C_ALIASES=ON (default), binds zero-byte
#         ELF `--defsym` aliases (`CJ_MCC_*` / `MCC_*` -> `_CN6rt_obj*`) so
#         unmigrated C++ callers and prebuilt binaries resolve to the exact
#         same pure-Cangjie machine code address with 0 wrapper instructions.
#   OFF: byte-for-byte the C++ runtime (A/B control arm).
#
# Inputs (cache variables; each falls back to the environment variable of the
# same name so build.py and CI can select them without editing this file):
#   CJCJ_SELFHOST_CJC               cjc that accepts --freestanding (v0.0.8+)
#   CJCJ_SELFHOST_CJC_LIBRARY_PATH  LD_LIBRARY_PATH for running that cjc
#   CJCJ_RUNTIME_DIR                cjcj-runtime checkout (packages/rt_obj, ...)
#   CJCJ_SELFHOST_EXTENDED_PACKAGES AUTO|ON|OFF (default AUTO)
#
# Fail-closed: when ON, a missing cjc, a cjc without --freestanding, or a
# missing cjcj-runtime package is a configure error, never a silent OFF.

set(_cjcj_selfhost_default OFF)
if (CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR STREQUAL "x86_64"
    AND NOT CMAKE_CROSSCOMPILING
    AND (NOT DEFINED OHOS_FLAG OR OHOS_FLAG MATCHES 0)
    AND (NOT DEFINED ANDROID_FLAG OR ANDROID_FLAG MATCHES 0)
    AND (NOT DEFINED WINDOWS_FLAG OR WINDOWS_FLAG MATCHES 0)
    AND (NOT DEFINED MACOS_FLAG OR MACOS_FLAG MATCHES 0))
    set(_cjcj_selfhost_default ON)
endif()
if (DEFINED ENV{CJCJ_SELFHOST_RUNTIME} AND NOT "$ENV{CJCJ_SELFHOST_RUNTIME}" STREQUAL "")
    set(_cjcj_selfhost_default "$ENV{CJCJ_SELFHOST_RUNTIME}")
endif()
option(CJCJ_SELFHOST_RUNTIME "Link pure-Cangjie cjcj-runtime ABI exports into libcangjie-runtime"
       ${_cjcj_selfhost_default})
option(CJCJ_SELFHOST_LEGACY_C_ALIASES
       "Emit zero-byte ELF --defsym aliases (CJ_MCC_*/MCC_* -> _CN6rt_obj*) for unmigrated C++/prebuilt callers"
       ON)
set(CJCJ_SELFHOST_EXTENDED_PACKAGES "AUTO" CACHE STRING
    "Fold all 11 native cjcj-runtime packages into libcangjie-runtime (AUTO|ON|OFF)")

# Canonical Pure-Cangjie ABI export table (`<legacy_CJ_MCC_name>:<pure_cj_mangled_sym>`).
set(CJCJ_SELFHOST_RT_OBJ_EXPORTS
    "CJ_MCC_GetObjClass:_CN6rt_obj16rtObjGetObjClassHPu"
    "CJ_MCC_GetTypeForAny:_CN6rt_obj18rtObjGetTypeForAnyHPu"
    "CJ_MCC_GetTypeName:_CN6rt_obj16rtObjGetTypeNameHPu"
    "CJ_MCC_IsInterface:_CN6rt_obj16rtObjIsInterfaceHPu"
    "CJ_MCC_IsClass:_CN6rt_obj12rtObjIsClassHPu"
    "CJ_MCC_IsStruct:_CN6rt_obj13rtObjIsStructHPu"
    "CJ_MCC_IsPrimitive:_CN6rt_obj16rtObjIsPrimitiveHPu"
    "CJ_MCC_IsGeneric:_CN6rt_obj14rtObjIsGenericHPu"
    "CJ_MCC_IsEnum:_CN6rt_obj11rtObjIsEnumHPu"
    "CJ_MCC_IsFunction:_CN6rt_obj15rtObjIsFunctionHPu"
    "CJ_MCC_IsTuple:_CN6rt_obj12rtObjIsTupleHPu"
    "CJ_MCC_IsReflectUnsupportedType:_CN6rt_obj29rtObjIsReflectUnsupportedTypeHPu"
    "CJ_MCC_GetTypeArgs:_CN6rt_obj16rtObjGetTypeArgsHPu"
    "CJ_MCC_GetSuperTypeInfo:_CN6rt_obj21rtObjGetSuperTypeInfoHPu")

# Supporting `@Frozen` pure-Cangjie leaf helpers referenced by `rtObj*` in
# `rt_obj.cjo` and directly by `cjc --runtime-abi=cangjie` (`CangjieRuntimeABI.cj`).
set(CJCJ_SELFHOST_RT_OBJ_HELPERS
    "_CN6rt_obj25stateWordBitsTypeInfoAddrHm"
    "_CN6rt_obj19typeKindIsInterfaceHa"
    "_CN6rt_obj15typeKindIsClassHa"
    "_CN6rt_obj16typeKindIsStructHa"
    "_CN6rt_obj23typeKindIsPrimitiveTypeHa"
    "_CN6rt_obj17typeKindIsGenericHa"
    "_CN6rt_obj14typeKindIsEnumHa"
    "_CN6rt_obj18typeKindIsTempEnumHa"
    "_CN6rt_obj14typeKindIsFuncHa"
    "_CN6rt_obj15typeKindIsTupleHa"
    "_CN6rt_obj32typeKindIsReflectUnsupportedTypeHa")

# Phase 2 Pure-Cangjie ABI exports (`rt_sync`, `rt_loader`, `rt_eh`).
set(CJCJ_SELFHOST_RT_SYNC_EXPORTS
    "_CN7rt_sync14syncFutureInitHm"
    "_CN7rt_sync20syncFutureIsCompleteHm"
    "_CN7rt_sync14syncFutureWaitHml"
    "_CN7rt_sync19syncFutureNotifyAllHm"
    "_CN7rt_sync13syncMutexInitHm"
    "_CN7rt_sync13syncMutexLockHm"
    "_CN7rt_sync18syncMutexLockCountHmm"
    "_CN7rt_sync21syncMutexLockSlowPathHm"
    "_CN7rt_sync16syncMutexTryLockHm"
    "_CN7rt_sync20syncMutexCheckStatusHm"
    "_CN7rt_sync15syncMutexUnlockHm"
    "_CN7rt_sync20syncMutexUnlockCountHmm"
    "_CN7rt_sync27syncWaitQueueForMonitorInitHm"
    "_CN7rt_sync17syncWaitQueueInitHm"
    "_CN7rt_sync15syncMonitorWaitHml"
    "_CN7rt_sync17syncMonitorNotifyHm"
    "_CN7rt_sync20syncMonitorNotifyAllHm"
    "_CN7rt_sync29syncMultiConditionMonitorWaitHmml"
    "_CN7rt_sync31syncMultiConditionMonitorNotifyHmm"
    "_CN7rt_sync34syncMultiConditionMonitorNotifyAllHmm"
    "_CN7rt_sync14syncSleepNanosHl"
    "_CN7rt_sync18syncMonotonicNanosHv")

set(CJCJ_SELFHOST_RT_LOADER_EXPORTS
    "_CN9rt_loader19loaderRegisterImageHm"
    "_CN9rt_loader21loaderUnregisterImageHm"
    "_CN9rt_loader18loaderFindFuncDescHm"
    "_CN9rt_loader19loaderFindFuncStartHm"
    "_CN9rt_loader20loaderLiveImageCountHv"
    "_CN9rt_loader22loaderIsStaticTypeInfoHm"
    "_CN9rt_loader27elfLocateMainMetadataHeaderHm")

set(CJCJ_SELFHOST_RT_EH_EXPORTS
    "_CN5rt_eh18ehGetThreadWrapperHv"
    "_CN5rt_eh13ehRecordThrowHm"
    "_CN5rt_eh14ehClearWrapperHm"
    "_CN5rt_eh16unwindCapturePcsHmmlb"
    "_CN5rt_eh14unwindDecodePcHmPhlPhl"
    "_CN5rt_eh18ehLookupLandingPadHmm"
    "_CN5rt_eh17safepointPageInitHv"
    "_CN5rt_eh16safepointPageArmHv"
    "_CN5rt_eh19safepointPageDisarmHv"
    "_CN5rt_eh20safepointPageIsArmedHv"
    "_CN5rt_eh16g_safepointArmedE"
    "_CN5rt_eh20safepointPageDestroyHv"
    "_CN5rt_eh17classifySegvFaultHmimm")

# Wave 11 Pure-Cangjie ABI exports (`rt_zgc`, `rt_zgc_cycle`, `rt_sched`, `rt_api`).
set(CJCJ_SELFHOST_RT_ZGC_EXPORTS
    "_CN6rt_zgc11zIsPowerOf2Hm"
    "_CN6rt_zgc8zAlignUpHmm"
    "_CN6rt_zgc10zAlignDownHmm"
    "_CN6rt_zgc11zHashUInt32Hj"
    "_CN6rt_zgc19zForwardingNEntriesHm"
    "_CN6rt_zgc15zPageAgeIsYoungHh"
    "_CN6rt_zgc18zPageAgeGenerationHh"
    "_CN6rt_zgc12zPageAgeNextHhh"
    "_CN6rt_zgc25zStoreBarrierBufferCreateHm"
    "_CN6rt_zgc26zStoreBarrierBufferDestroyHPRNY_19ZStoreBarrierBufferE"
    "_CN6rt_zgc26zStoreBarrierBufferCurrentHPRNY_19ZStoreBarrierBufferE"
    "_CN6rt_zgc26zStoreBarrierBufferPendingHPRNY_19ZStoreBarrierBufferE"
    "_CN6rt_zgc24zStoreBarrierBufferClearHPRNY_19ZStoreBarrierBufferE"
    "_CN6rt_zgc16zMarkStackCreateHb"
    "_CN6rt_zgc17zMarkStackDestroyHPRNY_16ZMarkStripeStackE"
    "_CN6rt_zgc17zMarkStackIsEmptyHPRNY_16ZMarkStripeStackE"
    "_CN6rt_zgc16zMarkStackIsFullHPRNY_16ZMarkStripeStackE"
    "_CN6rt_zgc14zMarkStackSizeHPRNY_16ZMarkStripeStackE"
    "_CN6rt_zgc18zMarkStackCapacityHPRNY_16ZMarkStripeStackE"
    "_CN6rt_zgc20zMarkStripeSetCreateHm"
    "_CN6rt_zgc21zMarkStripeSetDestroyHPRNY_14ZMarkStripeSetE"
    "_CN6rt_zgc21zMarkStripeSetIsEmptyHPRNY_14ZMarkStripeSetE"
    "_CN6rt_zgc24zMarkStripeSetPopulationHPRNY_14ZMarkStripeSetE"
    "_CN6rt_zgc35zMarkStripeSetStripeIndexForAddressHPRNY_14ZMarkStripeSetEm"
    "_CN6rt_zgc14zMarkTlsCreateHm"
    "_CN6rt_zgc15zMarkTlsDestroyHPRNY_22ZMarkThreadLocalStacksE"
    "_CN6rt_zgc15zMarkTlsIsEmptyHPRNY_22ZMarkThreadLocalStacksE"
    "_CN6rt_zgc12zU64ToU64PtrHm"
    "_CN6rt_zgc13zU64ToBytePtrHm"
    "_CN6rt_zgc15zRawCallocBytesHmm"
    "_CN6rt_zgc13zRawFreeBytesHPh"
    "_CN6rt_zgc19zMarkStripeSetStealHPRNY_14ZMarkStripeSetEm"
    "_CN6rt_zgc17Z_PAGE_SIZE_SMALLE"
    "_CN6rt_zgc25Z_OBJECT_SIZE_LIMIT_SMALLE"
    "_CN6rt_zgc28Z_STORE_BARRIER_BUFFER_BYTESE"
    "_CN6rt_zgc19Z_MARK_STRIPE_SHIFTE")

set(CJCJ_SELFHOST_RT_ZGC_CYCLE_EXPORTS
    "_CN12rt_zgc_cycle11zHeapCreateHmmm"
    "_CN12rt_zgc_cycle12zHeapDestroyHm"
    "_CN12rt_zgc_cycle14zMutatorCreateHmm"
    "_CN12rt_zgc_cycle14zMutatorResumeHm"
    "_CN12rt_zgc_cycle12zMutatorParkHm"
    "_CN12rt_zgc_cycle12zMutatorPollHm"
    "_CN12rt_zgc_cycle13zMutatorAllocHmmm"
    "_CN12rt_zgc_cycle9zRootSlotHmm"
    "_CN12rt_zgc_cycle8zRootSetHmmm"
    "_CN12rt_zgc_cycle8zRootGetHmm"
    "_CN12rt_zgc_cycle10zFieldLoadHmm"
    "_CN12rt_zgc_cycle11zFieldStoreHmmm"
    "_CN12rt_zgc_cycle11zTypeInfoOfHm"
    "_CN12rt_zgc_cycle11zObjectSizeHm"
    "_CN12rt_zgc_cycle10zAllocPageHmhmh"
    "_CN12rt_zgc_cycle9zFreePageHmm"
    "_CN12rt_zgc_cycle9zUncommitHmm"
    "_CN12rt_zgc_cycle12zPageTypeForHm"
    "_CN12rt_zgc_cycle12zPageSizeForHhm"
    "_CN12rt_zgc_cycle12zLoadBarrierHmm"
    "_CN12rt_zgc_cycle9zRememberHmm"
    "_CN12rt_zgc_cycle9zOffsetOfHmm"
    "_CN12rt_zgc_cycle10zAddressOfHmm"
    "_CN12rt_zgc_cycle7zPageOfHmm"
    "_CN12rt_zgc_cycle10zIsOldPageHm"
    "_CN12rt_zgc_cycle12zIsYoungPageHm"
    "_CN12rt_zgc_cycle19zDriverCollectMinorHm"
    "_CN12rt_zgc_cycle19zDriverCollectMajorHm"
    "_CN12rt_zgc_cycle11zDriverStatHmm"
    "_CN12rt_zgc_cycle13ZH_STAT_MINORE"
    "_CN12rt_zgc_cycle13ZH_STAT_MAJORE"
    "_CN12rt_zgc_cycle16ZH_STAT_BAD_REFSE"
    "_CN12rt_zgc_cycle14ZH_STAT_MARKEDE"
    "_CN12rt_zgc_cycle13zCollectYoungHmb"
    "_CN12rt_zgc_cycle11zCollectOldHm"
    "_CN12rt_zgc_cycle4zAddHmm"
    "_CN12rt_zgc_cycle6zLdAcqHm")

set(CJCJ_SELFHOST_RT_SCHED_EXPORTS
    "_CN8rt_sched17dequeIsPowerOfTwoHm"
    "_CN8rt_sched9dequeInitHPRNY_14WorkStealDequeEPmm"
    "_CN8rt_sched13dequeCapacityHPRNY_14WorkStealDequeE"
    "_CN8rt_sched14dequeApproxLenHPRNY_14WorkStealDequeE"
    "_CN8rt_sched12dequeIsEmptyHPRNY_14WorkStealDequeE"
    "_CN8rt_sched10pushBottomHPRNY_14WorkStealDequeEm"
    "_CN8rt_sched9popBottomHPRNY_14WorkStealDequeE"
    "_CN8rt_sched8stealTopHPRNY_14WorkStealDequeE"
    "_CN8rt_sched14stealHalfBatchHPRNY_14WorkStealDequeEPmm"
    "_CN8rt_sched12alignDownU64Hmm"
    "_CN8rt_sched10alignUpU64Hmm"
    "_CN8rt_sched23stableStackRetainTargetHmm"
    "_CN8rt_sched17reservedLatchInitHPRNY_17ReservedSizeLatchEm"
    "_CN8rt_sched19reservedLatchTrySetHPRNY_17ReservedSizeLatchEm"
    "_CN8rt_sched19reservedLatchFreezeHPRNY_17ReservedSizeLatchE"
    "_CN8rt_sched19schedMonotonicNanosHv"
    "_CN8rt_sched15schedSleepNanosHl"
    "_CN8rt_sched16schedThreadYieldHv"
    "_CN8rt_sched15rawMutexTryLockHPRNY_12RawSpinMutexE"
    "_CN8rt_sched12rawMutexLockHPRNY_12RawSpinMutexE"
    "_CN8rt_sched14rawMutexUnlockHPRNY_12RawSpinMutexE"
    "_CN8rt_sched26handshakeComputeSpinTimeNsHj"
    "_CN8rt_sched18handshakeEnterSafeHPRNY_14HandshakeStateE"
    "_CN8rt_sched18handshakeLeaveSafeHPRNY_14HandshakeStateE"
    "_CN8rt_sched21handshakeObservedSafeHPRNY_14HandshakeStateE"
    "_CN8rt_sched21handshakeHasOperationHPRNY_14HandshakeStateE"
    "_CN8rt_sched18handshakeStateInitHPRNY_14HandshakeStateEPRNY_22HandshakeTargetMutatorEPRNY_18HandshakeQueueNodeEm"
    "_CN8rt_sched17targetMutatorInitHPRNY_22HandshakeTargetMutatorEmmPm"
    "_CN8rt_sched21processorRunQueueInitHPRNY_17ProcessorRunQueueEPmm"
    "_CN8rt_sched21processorEnqueueLocalHPRNY_17ProcessorRunQueueEmb"
    "_CN8rt_sched17processorPopLocalHPRNY_17ProcessorRunQueueE"
    "_CN8rt_sched13prunqDequePtrHPRNY_17ProcessorRunQueueE"
    "_CN8rt_sched19DEQUE_STEAL_SUCCESSE"
    "_CN8rt_sched13atomicLoadI64HPli"
    "_CN8rt_sched13atomicLoadU64HPmi"
    "_CN8rt_sched14atomicStoreI32HPiii"
    "_CN8rt_sched14atomicStoreU64HPmmi"
    "_CN8rt_sched15atomicCasValU64HPmmm"
    "_CN8rt_sched18schedAtomicLoadPtrHPPui")

set(CJCJ_SELFHOST_RT_API_EXPORTS
    "_CN6rt_api18rtApiIsInitializedHv"
    "_CN6rt_api9rtApiInitHv"
    "_CN6rt_api13rtApiShutdownHv"
    "_CN6rt_api13rtApiHeapBaseHv"
    "_CN6rt_api13rtApiHeapSizeHv"
    "_CN6rt_api12rtApiBootPidHv"
    "_CN6rt_api12rtApiBootTidHv"
    "_CN6rt_api16rtApiBootTlsBaseHv"
    "_CN6rt_api16rtApiUptimeNanosHv"
    "_CN6rt_api14rtApiNewObjectHPRN6rt_obj11TypeInfoRawEj"
    "_CN6rt_api13rtApiNewArrayHPRN6rt_obj11TypeInfoRawElj"
    "_CN6rt_api16rtApiGetObjClassHm"
    "_CN6rt_api14rtApiIsSubTypeHPRN6rt_obj11TypeInfoRawEY2_"
    "_CN6rt_api17rtApiReadRefFieldHm"
    "_CN6rt_api25rtApiLoadBarrierPreloadedHmm"
    "_CN6rt_api28rtApiFlushStoreBarrierBufferHv"
    "_CN6rt_api20rtApiIsSlotStoreGoodHm"
    "_CN6rt_api28rtApiStoreBarrierOnHeapFieldHm"
    "_CN6rt_api18rtApiWriteRefFieldHmm"
    "_CN6rt_api23rtApiRelocateEdenObjectHmm"
    "_CN6rt_api14rtApiEnterSafeHm"
    "_CN6rt_api14rtApiLeaveSafeHm"
    "_CN6rt_api22rtApiRequestMinorCycleHv"
    "_CN6rt_api14rtApiSpawnTaskHmb"
    "_CN6rt_api17rtApiPopLocalTaskHv"
    "_CN6rt_api14rtApiStealTaskHv"
    "_CN6rt_api25rtApiGetAllocatedHeapSizeHv"
    "_CN6rt_api15rtApiGetGCCountHv"
    "_CN6rt_api27rtApiGetHandshakesCompletedHv"
    "_CN6rt_api27rtApiGetStoreBarrierFlushesHv"
    "_CN6rt_api23rtApiGetActiveTaskCountHv"
    "_CN6rt_api23rtApiGetTlabZeroedBytesHv"
    "_CN6rt_api22zRuntimeCallbacksResetHPRNY_17ZRuntimeCallbacksE"
    "_CN6rt_api25zRuntimeCallbacksRegisterHPRNY_17ZRuntimeCallbacksEmmmmm"
    "_CN6rt_api24zRuntimeCallbacksIsWiredHPRNY_17ZRuntimeCallbacksE"
    "_CN6rt_api27zRuntimeCallbacksRecordCallHPRNY_17ZRuntimeCallbacksE"
    "_CN6rt_api28zRuntimeCallbacksInvocationsHPRNY_17ZRuntimeCallbacksE"
    "_CN6rt_api25RT_API_DEFAULT_HEAP_BYTESE"
    "_CN6rt_api14rtApiStateInitHv"
    "_CN6rt_api18rtApiStateShutdownHv"
    "_CN6rt_api19rtApiDecActiveTasksHv"
    "_CN6rt_api14g_ctrlSlabAddrE"
    "_CN6rt_api14g_heapBaseAddrE"
    "_CN6rt_api11g_heapBytesE")

set(CJCJ_SELFHOST_RT_OBJ_STUBS
    "_CGP6rt_objiiHv"
    "_CGP6rt_objilHv"
    "_CGP6rt_objifHv")

set(CJCJ_SELFHOST_EXTENDED_STUBS
    "_CGP6rt_asmiiHv" "_CGP6rt_asmilHv" "_CGP6rt_asmifHv"
    "_CGP6rt_sysiiHv" "_CGP6rt_sysilHv" "_CGP6rt_sysifHv"
    "_CGP6rt_memiiHv" "_CGP6rt_memilHv" "_CGP6rt_memifHv"
    "_CGP9rt_loaderiiHv" "_CGP9rt_loaderilHv" "_CGP9rt_loaderifHv"
    "_CGP6rt_zgciiHv" "_CGP6rt_zgcilHv" "_CGP6rt_zgcifHv"
    "_CGP8rt_schediiHv" "_CGP8rt_schedilHv" "_CGP8rt_schedifHv"
    "_CGP12rt_zgc_cycleiiHv" "_CGP12rt_zgc_cycleilHv" "_CGP12rt_zgc_cycleifHv"
    "_CGP7rt_synciiHv" "_CGP7rt_syncilHv" "_CGP7rt_syncifHv"
    "_CGP5rt_ehiiHv" "_CGP5rt_ehilHv" "_CGP5rt_ehifHv"
    "_CGP6rt_apiiiHv" "_CGP6rt_apiilHv" "_CGP6rt_apiifHv")

function(cjcj_selfhost_configure)
    if (NOT CJCJ_SELFHOST_RUNTIME)
        message(STATUS "CJCJ_SELFHOST_RUNTIME=OFF: C++ runtime only (control arm)")
        return()
    endif()

    if (NOT CJCJ_SELFHOST_CJC)
        if (DEFINED ENV{CJCJ_SELFHOST_CJC} AND NOT "$ENV{CJCJ_SELFHOST_CJC}" STREQUAL "")
            set(_cjc_cand "$ENV{CJCJ_SELFHOST_CJC}")
        elseif (DEFINED ENV{CANGJIE_HOME} AND EXISTS "$ENV{CANGJIE_HOME}/bin/cjc")
            set(_cjc_cand "$ENV{CANGJIE_HOME}/bin/cjc")
        else()
            find_program(_cjc_cand NAMES cjc)
        endif()
        if (_cjc_cand)
            set(CJCJ_SELFHOST_CJC "${_cjc_cand}" CACHE FILEPATH "cjc with --freestanding" FORCE)
        endif()
    endif()
    if (NOT CJCJ_SELFHOST_CANGJIE_HOME)
        if (DEFINED ENV{CJCJ_SELFHOST_CANGJIE_HOME} AND NOT "$ENV{CJCJ_SELFHOST_CANGJIE_HOME}" STREQUAL "")
            set(_cjhome "$ENV{CJCJ_SELFHOST_CANGJIE_HOME}")
        elseif (DEFINED ENV{CANGJIE_HOME} AND NOT "$ENV{CANGJIE_HOME}" STREQUAL "")
            set(_cjhome "$ENV{CANGJIE_HOME}")
        elseif (CJCJ_SELFHOST_CJC)
            get_filename_component(_cjc_bin "${CJCJ_SELFHOST_CJC}" DIRECTORY)
            get_filename_component(_cjhome "${_cjc_bin}/.." ABSOLUTE)
        endif()
        set(CJCJ_SELFHOST_CANGJIE_HOME "${_cjhome}" CACHE PATH "CANGJIE_HOME for CJCJ_SELFHOST_CJC" FORCE)
    endif()
    if (NOT CJCJ_SELFHOST_CJC_LIBRARY_PATH)
        if (DEFINED ENV{CJCJ_SELFHOST_CJC_LIBRARY_PATH} AND NOT "$ENV{CJCJ_SELFHOST_CJC_LIBRARY_PATH}" STREQUAL "")
            set(_cjc_ld "$ENV{CJCJ_SELFHOST_CJC_LIBRARY_PATH}")
        elseif (CJCJ_SELFHOST_CANGJIE_HOME)
            set(_cjc_ld "${CJCJ_SELFHOST_CANGJIE_HOME}/runtime/lib/linux_x86_64_cjnative:${CJCJ_SELFHOST_CANGJIE_HOME}/third_party/llvm/lib")
        endif()
        set(CJCJ_SELFHOST_CJC_LIBRARY_PATH "${_cjc_ld}" CACHE STRING
            "LD_LIBRARY_PATH for CJCJ_SELFHOST_CJC" FORCE)
    endif()
    if (NOT CJCJ_RUNTIME_DIR)
        if (DEFINED ENV{CJCJ_RUNTIME_DIR})
            set(_dir "$ENV{CJCJ_RUNTIME_DIR}")
        else()
            get_filename_component(_dir "${CMAKE_SOURCE_DIR}/../../cjcj-runtime" ABSOLUTE)
        endif()
        set(CJCJ_RUNTIME_DIR "${_dir}" CACHE PATH "cjcj-runtime checkout" FORCE)
    endif()

    set(_hint "pass -DCJCJ_SELFHOST_RUNTIME=OFF (or CJCJ_SELFHOST_RUNTIME=OFF) for the C++-only runtime")
    if (NOT CJCJ_SELFHOST_CJC OR NOT EXISTS "${CJCJ_SELFHOST_CJC}")
        message(FATAL_ERROR "CJCJ_SELFHOST_RUNTIME=ON needs CJCJ_SELFHOST_CJC (a cjc with --freestanding); "
            "got '${CJCJ_SELFHOST_CJC}'. ${_hint}")
    endif()
    set(_env "LD_LIBRARY_PATH=${CJCJ_SELFHOST_CJC_LIBRARY_PATH}"
             "CANGJIE_HOME=${CJCJ_SELFHOST_CANGJIE_HOME}")
    execute_process(COMMAND ${CMAKE_COMMAND} -E env ${_env} "${CJCJ_SELFHOST_CJC}" --help
        OUTPUT_VARIABLE _help ERROR_VARIABLE _help_err RESULT_VARIABLE _rc)
    if (NOT _rc EQUAL 0 OR NOT _help MATCHES "--freestanding")
        message(FATAL_ERROR "CJCJ_SELFHOST_CJC='${CJCJ_SELFHOST_CJC}' does not run or lacks --freestanding "
            "(rc=${_rc}): ${_help_err}. ${_hint}")
    endif()
    set(_rt_obj_src "${CJCJ_RUNTIME_DIR}/packages/rt_obj/object_header.cj")
    if (NOT EXISTS "${_rt_obj_src}")
        message(FATAL_ERROR "CJCJ_RUNTIME_DIR='${CJCJ_RUNTIME_DIR}' has no packages/rt_obj/object_header.cj. ${_hint}")
    endif()

    set(_out "${CMAKE_BINARY_DIR}/cjcj_selfhost")
    set(_mod_out "${_out}/modules")
    set(_stage_mod_out "${CMAKE_BINARY_DIR}/runtime-staging/modules")
    set(_bridge_src "${CMAKE_SOURCE_DIR}/src/CjcjSelfhost/cjcj_abi_bridge.S")
    set(_cjc ${CMAKE_COMMAND} -E env ${_env} "${CJCJ_SELFHOST_CJC}" --freestanding -O2)
    file(MAKE_DIRECTORY "${_out}" "${_mod_out}" "${_stage_mod_out}")

    # Probe cross-package `--freestanding -O2` support for `rt_mem` + `rt_sync` +
    # `rt_loader` + `rt_eh` (requires FreestandingCore export-map fix `2652075404`).
    set(_enable_extended OFF)
    string(TOUPPER "${CJCJ_SELFHOST_EXTENDED_PACKAGES}" _ext_mode)
    if (NOT _ext_mode STREQUAL "OFF")
        set(_has_ext_srcs ON)
        foreach(_rel "packages/rt_asm/src/x86_64.S" "packages/rt_sys/src/syscall_linux.cj"
                     "packages/rt_mem/src/raw_ptr.cj" "packages/rt_loader/src/image_registry.cj"
                     "packages/rt_zgc/src/z_address.cj" "packages/rt_sched/work_deque.cj"
                     "packages/rt_zgc_cycle/src/z_driver.cj" "packages/rt_sync/src/sync_primitives.cj"
                     "packages/rt_eh/src/stack_unwind.cj" "packages/rt_api/src/rt_entrypoints.cj")
            if (NOT EXISTS "${CJCJ_RUNTIME_DIR}/${_rel}")
                set(_has_ext_srcs OFF)
            endif()
        endforeach()
        if (_has_ext_srcs)
            set(_probe_dir "${_out}/probe_ext")
            file(MAKE_DIRECTORY "${_probe_dir}")
            file(WRITE "${_probe_dir}/p_a.cj"
                "package p_a\n@Frozen public func pRead(p: CPointer<UInt64>): UInt64 { return unsafe { p.read() } }\n")
            file(WRITE "${_probe_dir}/p_b.cj"
                "package p_b\nimport p_a.pRead\npublic func pUse(p: CPointer<UInt64>): UInt64 { return pRead(p) }\n")
            execute_process(COMMAND ${_cjc} "${_probe_dir}/p_a.cj" --output-type=staticlib
                -o "${_probe_dir}/libp_a.a" WORKING_DIRECTORY "${_probe_dir}"
                OUTPUT_QUIET ERROR_QUIET RESULT_VARIABLE _pa_rc)
            set(_pb_rc 1)
            if (_pa_rc EQUAL 0)
                execute_process(COMMAND ${_cjc} "${_probe_dir}/p_b.cj" --import-path "${_probe_dir}"
                    --output-type=staticlib -o "${_probe_dir}/libp_b.a" WORKING_DIRECTORY "${_probe_dir}"
                    OUTPUT_QUIET ERROR_VARIABLE _pb_err RESULT_VARIABLE _pb_rc)
            endif()
            file(REMOVE_RECURSE "${_probe_dir}")
            if (_pb_rc EQUAL 0)
                set(_enable_extended ON)
            elseif (_ext_mode STREQUAL "ON")
                message(FATAL_ERROR "CJCJ_SELFHOST_EXTENDED_PACKAGES=ON requested, but CJCJ_SELFHOST_CJC='${CJCJ_SELFHOST_CJC}' "
                    "failed cross-package --freestanding CPointer probe (needs FreestandingCore fix 2652075404): ${_pb_err}")
            else()
                message(STATUS "CJCJ_SELFHOST_EXTENDED_PACKAGES=AUTO: cjc lacks cross-package --freestanding rt_mem support; exporting rt_obj only")
            endif()
        elseif (_ext_mode STREQUAL "ON")
            message(FATAL_ERROR "CJCJ_SELFHOST_EXTENDED_PACKAGES=ON requested, but CJCJ_RUNTIME_DIR='${CJCJ_RUNTIME_DIR}' lacks all 11 native cjcj-runtime package sources")
        endif()
    endif()

    set(_keep_file "${_out}/keep_symbols.txt")
    set(_ld_flags)
    set(_keep_lines "")

    foreach(_entry IN LISTS CJCJ_SELFHOST_RT_OBJ_EXPORTS)
        string(REGEX REPLACE ":.*$" "" _legacy "${_entry}")
        string(REGEX REPLACE "^[^:]+:" "" _cj_sym "${_entry}")
        list(APPEND _ld_flags -u "${_cj_sym}")
        string(APPEND _keep_lines "${_cj_sym}\n")
        if (CJCJ_SELFHOST_LEGACY_C_ALIASES)
            list(APPEND _ld_flags "--defsym" "${_legacy}=${_cj_sym}")
            string(APPEND _keep_lines "${_legacy}\n")
            if (_legacy MATCHES "^CJ_MCC_")
                string(REGEX REPLACE "^CJ_" "" _twin "${_legacy}")
                list(APPEND _ld_flags "--defsym" "${_twin}=${_cj_sym}")
                string(APPEND _keep_lines "${_twin}\n")
            endif()
        endif()
    endforeach()
    foreach(_helper IN LISTS CJCJ_SELFHOST_RT_OBJ_HELPERS)
        list(APPEND _ld_flags -u "${_helper}")
        string(APPEND _keep_lines "${_helper}\n")
    endforeach()
    foreach(_stub IN LISTS CJCJ_SELFHOST_RT_OBJ_STUBS)
        list(APPEND _ld_flags -u "${_stub}")
        string(APPEND _keep_lines "${_stub}\n")
    endforeach()

    if (_enable_extended)
        foreach(_sym IN LISTS CJCJ_SELFHOST_RT_SYNC_EXPORTS CJCJ_SELFHOST_RT_LOADER_EXPORTS
                              CJCJ_SELFHOST_RT_EH_EXPORTS CJCJ_SELFHOST_RT_ZGC_EXPORTS
                              CJCJ_SELFHOST_RT_ZGC_CYCLE_EXPORTS CJCJ_SELFHOST_RT_SCHED_EXPORTS
                              CJCJ_SELFHOST_RT_API_EXPORTS CJCJ_SELFHOST_EXTENDED_STUBS)
            list(APPEND _ld_flags -u "${_sym}")
            string(APPEND _keep_lines "${_sym}\n")
        endforeach()
    endif()

    file(WRITE "${_keep_file}" "${_keep_lines}")
    find_program(_cjcj_ld NAMES ld REQUIRED)
    find_program(_cjcj_objcopy NAMES objcopy llvm-objcopy REQUIRED)

    # Assemble freestanding package lifecycle stubs + internal x86_64 atomic load helpers.
    add_custom_command(
        OUTPUT "${_out}/cjcj_abi_bridge.o"
        COMMAND "${CMAKE_C_COMPILER}" -c "${_bridge_src}" -o "${_out}/cjcj_abi_bridge.o"
        WORKING_DIRECTORY "${_out}"
        DEPENDS "${_bridge_src}"
        COMMENT "Assembling freestanding package lifecycle stubs (cjcj_abi_bridge.S)"
        VERBATIM)

    if (_enable_extended)
        # Full 11-package native pure-Cangjie ABI fold-in:
        #   rt_asm (+ x86_64.S) -> rt_sys -> rt_mem -> rt_obj -> rt_loader
        #   -> rt_zgc -> rt_sched -> rt_zgc_cycle -> rt_sync -> rt_eh -> rt_api
        file(GLOB _rt_asm_srcs "${CJCJ_RUNTIME_DIR}/packages/rt_asm/src/*.cj")
        file(GLOB _rt_sys_srcs "${CJCJ_RUNTIME_DIR}/packages/rt_sys/src/*.cj")
        file(GLOB _rt_mem_srcs "${CJCJ_RUNTIME_DIR}/packages/rt_mem/src/*.cj")
        file(GLOB _rt_loader_srcs "${CJCJ_RUNTIME_DIR}/packages/rt_loader/src/*.cj")
        file(GLOB _rt_zgc_cycle_srcs "${CJCJ_RUNTIME_DIR}/packages/rt_zgc_cycle/src/*.cj")
        file(GLOB _rt_sync_srcs "${CJCJ_RUNTIME_DIR}/packages/rt_sync/src/*.cj")
        file(GLOB _rt_eh_srcs "${CJCJ_RUNTIME_DIR}/packages/rt_eh/src/*.cj")
        file(GLOB _rt_api_srcs "${CJCJ_RUNTIME_DIR}/packages/rt_api/src/*.cj")
        set(_rt_obj_srcs
            "${CJCJ_RUNTIME_DIR}/packages/rt_obj/object_header.cj"
            "${CJCJ_RUNTIME_DIR}/packages/rt_obj/stackmap.cj"
            "${CJCJ_RUNTIME_DIR}/packages/rt_obj/eh_lsda.cj")
        set(_rt_zgc_srcs
            "${CJCJ_RUNTIME_DIR}/packages/rt_zgc/src/z_address.cj"
            "${CJCJ_RUNTIME_DIR}/packages/rt_zgc/src/z_granule_map.cj"
            "${CJCJ_RUNTIME_DIR}/packages/rt_zgc/src/z_page.cj"
            "${CJCJ_RUNTIME_DIR}/packages/rt_zgc/src/z_page_table.cj"
            "${CJCJ_RUNTIME_DIR}/packages/rt_zgc/src/z_forwarding.cj"
            "${CJCJ_RUNTIME_DIR}/packages/rt_zgc/src/z_barrier.cj"
            "${CJCJ_RUNTIME_DIR}/packages/rt_zgc/src/z_mark_stack.cj")
        set(_rt_sched_srcs
            "${CJCJ_RUNTIME_DIR}/packages/rt_sched/atomic_prim.cj"
            "${CJCJ_RUNTIME_DIR}/packages/rt_sched/work_deque.cj"
            "${CJCJ_RUNTIME_DIR}/packages/rt_sched/handshake.cj"
            "${CJCJ_RUNTIME_DIR}/packages/rt_sched/cjthread.cj")
        set(_rt_asm_s "${CJCJ_RUNTIME_DIR}/packages/rt_asm/src/x86_64.S")

        add_custom_command(
            OUTPUT "${_out}/rt_asm_x86_64.o"
            COMMAND "${CMAKE_C_COMPILER}" -c "${_rt_asm_s}" -o "${_out}/rt_asm_x86_64.o"
            WORKING_DIRECTORY "${_out}"
            DEPENDS "${_rt_asm_s}"
            COMMENT "Assembling cjcj-runtime rt_asm/src/x86_64.S"
            VERBATIM)

        add_custom_command(
            OUTPUT "${_out}/librt_asm.a" "${_out}/rt_asm.cjo" "${_mod_out}/rt_asm.cjo" "${_stage_mod_out}/rt_asm.cjo"
            COMMAND ${_cjc} -p "${CJCJ_RUNTIME_DIR}/packages/rt_asm/src" --output-type=staticlib -o "${_out}/librt_asm.a"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_asm.cjo" "${_mod_out}/rt_asm.cjo"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_asm.cjo" "${_stage_mod_out}/rt_asm.cjo"
            WORKING_DIRECTORY "${_out}" DEPENDS ${_rt_asm_srcs}
            COMMENT "cjc --freestanding -O2: cjcj-runtime rt_asm" VERBATIM)

        add_custom_command(
            OUTPUT "${_out}/librt_sys.a" "${_out}/rt_sys.cjo" "${_mod_out}/rt_sys.cjo" "${_stage_mod_out}/rt_sys.cjo"
            COMMAND ${_cjc} -p "${CJCJ_RUNTIME_DIR}/packages/rt_sys/src" --import-path "${_out}" --output-type=staticlib -o "${_out}/librt_sys.a"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_sys.cjo" "${_mod_out}/rt_sys.cjo"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_sys.cjo" "${_stage_mod_out}/rt_sys.cjo"
            WORKING_DIRECTORY "${_out}" DEPENDS ${_rt_sys_srcs} "${_out}/rt_asm.cjo"
            COMMENT "cjc --freestanding -O2: cjcj-runtime rt_sys" VERBATIM)

        add_custom_command(
            OUTPUT "${_out}/librt_mem.a" "${_out}/rt_mem.cjo" "${_mod_out}/rt_mem.cjo" "${_stage_mod_out}/rt_mem.cjo"
            COMMAND ${_cjc} -p "${CJCJ_RUNTIME_DIR}/packages/rt_mem/src" --import-path "${_out}" --output-type=staticlib -o "${_out}/librt_mem.a"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_mem.cjo" "${_mod_out}/rt_mem.cjo"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_mem.cjo" "${_stage_mod_out}/rt_mem.cjo"
            WORKING_DIRECTORY "${_out}" DEPENDS ${_rt_mem_srcs} "${_out}/rt_sys.cjo" "${_out}/rt_asm.cjo"
            COMMENT "cjc --freestanding -O2: cjcj-runtime rt_mem" VERBATIM)

        add_custom_command(
            OUTPUT "${_out}/librt_obj.a" "${_out}/rt_obj.cjo" "${_mod_out}/rt_obj.cjo" "${_stage_mod_out}/rt_obj.cjo"
            COMMAND ${_cjc} ${_rt_obj_srcs} --import-path "${_out}" --output-type=staticlib -o "${_out}/librt_obj.a"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_obj.cjo" "${_mod_out}/rt_obj.cjo"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_obj.cjo" "${_stage_mod_out}/rt_obj.cjo"
            WORKING_DIRECTORY "${_out}" DEPENDS ${_rt_obj_srcs}
            COMMENT "cjc --freestanding -O2: cjcj-runtime rt_obj (pure-Cangjie ABI + rt_obj.cjo)" VERBATIM)

        add_custom_command(
            OUTPUT "${_out}/librt_loader.a" "${_out}/rt_loader.cjo" "${_mod_out}/rt_loader.cjo" "${_stage_mod_out}/rt_loader.cjo"
            COMMAND ${_cjc} -p "${CJCJ_RUNTIME_DIR}/packages/rt_loader/src" --import-path "${_out}" --output-type=staticlib -o "${_out}/librt_loader.a"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_loader.cjo" "${_mod_out}/rt_loader.cjo"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_loader.cjo" "${_stage_mod_out}/rt_loader.cjo"
            WORKING_DIRECTORY "${_out}" DEPENDS ${_rt_loader_srcs} "${_out}/rt_mem.cjo" "${_out}/rt_sys.cjo" "${_out}/rt_asm.cjo"
            COMMENT "cjc --freestanding -O2: cjcj-runtime rt_loader" VERBATIM)

        add_custom_command(
            OUTPUT "${_out}/librt_zgc.a" "${_out}/rt_zgc.cjo" "${_mod_out}/rt_zgc.cjo" "${_stage_mod_out}/rt_zgc.cjo"
            COMMAND ${_cjc} ${_rt_zgc_srcs} --import-path "${_out}" --output-type=staticlib -o "${_out}/librt_zgc.a"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_zgc.cjo" "${_mod_out}/rt_zgc.cjo"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_zgc.cjo" "${_stage_mod_out}/rt_zgc.cjo"
            WORKING_DIRECTORY "${_out}" DEPENDS ${_rt_zgc_srcs} "${_out}/rt_mem.cjo" "${_out}/rt_sys.cjo" "${_out}/rt_asm.cjo"
            COMMENT "cjc --freestanding -O2: cjcj-runtime rt_zgc" VERBATIM)

        add_custom_command(
            OUTPUT "${_out}/librt_sched.a" "${_out}/rt_sched.cjo" "${_mod_out}/rt_sched.cjo" "${_stage_mod_out}/rt_sched.cjo"
            COMMAND ${_cjc} ${_rt_sched_srcs} --import-path "${_out}" --output-type=staticlib -o "${_out}/librt_sched.a"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_sched.cjo" "${_mod_out}/rt_sched.cjo"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_sched.cjo" "${_stage_mod_out}/rt_sched.cjo"
            WORKING_DIRECTORY "${_out}" DEPENDS ${_rt_sched_srcs} "${_out}/rt_mem.cjo" "${_out}/rt_sys.cjo" "${_out}/rt_asm.cjo"
            COMMENT "cjc --freestanding -O2: cjcj-runtime rt_sched" VERBATIM)

        add_custom_command(
            OUTPUT "${_out}/librt_zgc_cycle.a" "${_out}/rt_zgc_cycle.cjo" "${_mod_out}/rt_zgc_cycle.cjo" "${_stage_mod_out}/rt_zgc_cycle.cjo"
            COMMAND ${_cjc} -p "${CJCJ_RUNTIME_DIR}/packages/rt_zgc_cycle/src" --import-path "${_out}" --output-type=staticlib -o "${_out}/librt_zgc_cycle.a"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_zgc_cycle.cjo" "${_mod_out}/rt_zgc_cycle.cjo"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_zgc_cycle.cjo" "${_stage_mod_out}/rt_zgc_cycle.cjo"
            WORKING_DIRECTORY "${_out}" DEPENDS ${_rt_zgc_cycle_srcs} "${_out}/rt_zgc.cjo" "${_out}/rt_sched.cjo" "${_out}/rt_obj.cjo" "${_out}/rt_mem.cjo" "${_out}/rt_sys.cjo" "${_out}/rt_asm.cjo"
            COMMENT "cjc --freestanding -O2: cjcj-runtime rt_zgc_cycle" VERBATIM)

        add_custom_command(
            OUTPUT "${_out}/librt_sync.a" "${_out}/rt_sync.cjo" "${_mod_out}/rt_sync.cjo" "${_stage_mod_out}/rt_sync.cjo"
            COMMAND ${_cjc} -p "${CJCJ_RUNTIME_DIR}/packages/rt_sync/src" --import-path "${_out}" --output-type=staticlib -o "${_out}/librt_sync.a"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_sync.cjo" "${_mod_out}/rt_sync.cjo"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_sync.cjo" "${_stage_mod_out}/rt_sync.cjo"
            WORKING_DIRECTORY "${_out}" DEPENDS ${_rt_sync_srcs} "${_out}/rt_mem.cjo" "${_out}/rt_sys.cjo" "${_out}/rt_asm.cjo"
            COMMENT "cjc --freestanding -O2: cjcj-runtime rt_sync" VERBATIM)

        add_custom_command(
            OUTPUT "${_out}/librt_eh.a" "${_out}/rt_eh.cjo" "${_mod_out}/rt_eh.cjo" "${_stage_mod_out}/rt_eh.cjo"
            COMMAND ${_cjc} -p "${CJCJ_RUNTIME_DIR}/packages/rt_eh/src" --import-path "${_out}" --output-type=staticlib -o "${_out}/librt_eh.a"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_eh.cjo" "${_mod_out}/rt_eh.cjo"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_eh.cjo" "${_stage_mod_out}/rt_eh.cjo"
            WORKING_DIRECTORY "${_out}" DEPENDS ${_rt_eh_srcs} "${_out}/rt_loader.cjo" "${_out}/rt_obj.cjo" "${_out}/rt_mem.cjo" "${_out}/rt_sys.cjo" "${_out}/rt_asm.cjo"
            COMMENT "cjc --freestanding -O2: cjcj-runtime rt_eh" VERBATIM)

        add_custom_command(
            OUTPUT "${_out}/librt_api.a" "${_out}/rt_api.cjo" "${_mod_out}/rt_api.cjo" "${_stage_mod_out}/rt_api.cjo"
            COMMAND ${_cjc} -p "${CJCJ_RUNTIME_DIR}/packages/rt_api/src" --import-path "${_out}" --output-type=staticlib -o "${_out}/librt_api.a"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_api.cjo" "${_mod_out}/rt_api.cjo"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_api.cjo" "${_stage_mod_out}/rt_api.cjo"
            WORKING_DIRECTORY "${_out}" DEPENDS ${_rt_api_srcs} "${_out}/rt_sched.cjo" "${_out}/rt_zgc.cjo" "${_out}/rt_obj.cjo" "${_out}/rt_mem.cjo" "${_out}/rt_sys.cjo" "${_out}/rt_asm.cjo"
            COMMENT "cjc --freestanding -O2: cjcj-runtime rt_api" VERBATIM)

        set(_all_cjos
            "${_mod_out}/rt_asm.cjo" "${_stage_mod_out}/rt_asm.cjo"
            "${_mod_out}/rt_sys.cjo" "${_stage_mod_out}/rt_sys.cjo"
            "${_mod_out}/rt_mem.cjo" "${_stage_mod_out}/rt_mem.cjo"
            "${_mod_out}/rt_obj.cjo" "${_stage_mod_out}/rt_obj.cjo"
            "${_mod_out}/rt_loader.cjo" "${_stage_mod_out}/rt_loader.cjo"
            "${_mod_out}/rt_zgc.cjo" "${_stage_mod_out}/rt_zgc.cjo"
            "${_mod_out}/rt_sched.cjo" "${_stage_mod_out}/rt_sched.cjo"
            "${_mod_out}/rt_zgc_cycle.cjo" "${_stage_mod_out}/rt_zgc_cycle.cjo"
            "${_mod_out}/rt_sync.cjo" "${_stage_mod_out}/rt_sync.cjo"
            "${_mod_out}/rt_eh.cjo" "${_stage_mod_out}/rt_eh.cjo"
            "${_mod_out}/rt_api.cjo" "${_stage_mod_out}/rt_api.cjo")

        add_custom_command(
            OUTPUT "${_out}/cjcj_selfhost_merged.o"
            COMMAND "${_cjcj_ld}" -r --gc-sections ${_ld_flags}
                --start-group
                "${_out}/librt_api.a" "${_out}/librt_eh.a" "${_out}/librt_sync.a"
                "${_out}/librt_zgc_cycle.a" "${_out}/librt_sched.a" "${_out}/librt_zgc.a"
                "${_out}/librt_loader.a" "${_out}/librt_obj.a" "${_out}/librt_mem.a"
                "${_out}/librt_sys.a" "${_out}/librt_asm.a"
                --end-group
                "${_out}/rt_asm_x86_64.o" "${_out}/cjcj_abi_bridge.o"
                -o "${_out}/cjcj_selfhost_merged.o"
            COMMAND "${_cjcj_objcopy}" --strip-unneeded "--keep-global-symbols=${_keep_file}"
                "${_out}/cjcj_selfhost_merged.o"
            WORKING_DIRECTORY "${_out}"
            DEPENDS "${_out}/librt_api.a" "${_out}/librt_eh.a" "${_out}/librt_sync.a"
                    "${_out}/librt_zgc_cycle.a" "${_out}/librt_sched.a" "${_out}/librt_zgc.a"
                    "${_out}/librt_loader.a" "${_out}/librt_obj.a" "${_out}/librt_mem.a"
                    "${_out}/librt_sys.a" "${_out}/librt_asm.a"
                    "${_out}/rt_asm_x86_64.o" "${_out}/cjcj_abi_bridge.o" "${_keep_file}" ${_all_cjos}
            COMMENT "Linking 11-package pure-Cangjie ABI runtime object (cjcj_selfhost_merged.o)"
            VERBATIM)
    else()
        # rt_obj-only fallback for pre-2652075404 cjc binaries.
        add_custom_command(
            OUTPUT "${_out}/rt_obj.o" "${_out}/rt_obj.cjo"
                   "${_mod_out}/rt_obj.cjo" "${_stage_mod_out}/rt_obj.cjo"
            COMMAND ${_cjc} "${_rt_obj_src}" --output-type=staticlib -o "${_out}/librt_obj.a"
            COMMAND "${CMAKE_AR}" x "${_out}/librt_obj.a" rt_obj.o
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_obj.cjo" "${_mod_out}/rt_obj.cjo"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_obj.cjo" "${_stage_mod_out}/rt_obj.cjo"
            WORKING_DIRECTORY "${_out}"
            DEPENDS "${_rt_obj_src}"
            COMMENT "cjc --freestanding -O2: cjcj-runtime rt_obj (pure-Cangjie ABI + rt_obj.cjo)"
            VERBATIM)
        set(_all_cjos "${_mod_out}/rt_obj.cjo" "${_stage_mod_out}/rt_obj.cjo")
        add_custom_command(
            OUTPUT "${_out}/cjcj_selfhost_merged.o"
            COMMAND "${_cjcj_ld}" -r --gc-sections ${_ld_flags}
                "${_out}/rt_obj.o" "${_out}/cjcj_abi_bridge.o" -o "${_out}/cjcj_selfhost_merged.o"
            COMMAND "${_cjcj_objcopy}" --strip-unneeded "--keep-global-symbols=${_keep_file}"
                "${_out}/cjcj_selfhost_merged.o"
            WORKING_DIRECTORY "${_out}"
            DEPENDS "${_out}/rt_obj.o" "${_out}/cjcj_abi_bridge.o" "${_keep_file}" ${_all_cjos}
            COMMENT "Linking pure-Cangjie ABI runtime object (cjcj_selfhost_merged.o)"
            VERBATIM)
    endif()

    set(_objs "${_out}/cjcj_selfhost_merged.o")
    set_source_files_properties(${_objs} PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
    add_custom_target(cjcj-selfhost-objects DEPENDS ${_objs} ${_all_cjos})
    set(CJCJ_SELFHOST_OBJECTS ${_objs} PARENT_SCOPE)
    set(CJCJ_SELFHOST_MODULES_DIR "${_mod_out}" PARENT_SCOPE)
    set(CJCJ_SELFHOST_EXTENDED_ACTIVE "${_enable_extended}" PARENT_SCOPE)
    message(STATUS "CJCJ_SELFHOST_RUNTIME=ON (Pure-Cangjie ABI, extended_11pkg=${_enable_extended}, legacy_aliases=${CJCJ_SELFHOST_LEGACY_C_ALIASES}): "
                   "cjc=${CJCJ_SELFHOST_CJC} cjcj-runtime=${CJCJ_RUNTIME_DIR}")
endfunction()

cjcj_selfhost_configure()
if (CJCJ_SELFHOST_RUNTIME)
    add_compile_definitions(CJCJ_SELFHOST_TYPEINFO_LEAF=1)
endif()

# Attach the pure-Cangjie objects to a runtime library target.
function(cjcj_selfhost_attach target)
    if (CJCJ_SELFHOST_RUNTIME)
        set_source_files_properties(${CJCJ_SELFHOST_OBJECTS}
            TARGET_DIRECTORY ${target}
            PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
        target_sources(${target} PRIVATE ${CJCJ_SELFHOST_OBJECTS})
        add_dependencies(${target} cjcj-selfhost-objects)
    endif()
endfunction()
