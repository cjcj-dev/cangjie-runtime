# Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
# This source file is part of the Cangjie project, licensed under Apache-2.0
# with Runtime Library Exception.
#
# See https://cangjie-lang.cn/pages/LICENSE for license information.

# CJCJ_SELFHOST_RUNTIME: compile all 12 pure-Cangjie native cjcj-runtime
# packages with `cjc --freestanding --target=<triple> -O2`, emit their `.cjo`
# metadata, and link their direct Pure-Cangjie ABI exports (`_CN6rt_obj*`,
# `_CN7rt_sync*`, `_CN9rt_loader*`, `_CN5rt_eh*`, `_CN6rt_zgc*`,
# `_CN12rt_zgc_cycle*`, `_CN8rt_sched*`, `_CN6rt_api*`) + minimal freestanding
# package lifecycle return stubs (`_CGP<len><pkg>{ii,il,if}Hv`: 1-byte `retq`
# on x86_64, 4-byte `ret` on AArch64) directly into libcangjie-runtime.{so,a}
# (with zero `@C` wrappers).
#
#   ON  (auto-default on native Linux x86_64 & Linux aarch64 when a
#        `--freestanding`-capable `cjc` and Pure-Cangjie-ABI `cjcj-runtime`
#        checkout are present):
#       - Exports canonical Pure-Cangjie ABI symbols `_CN6rt_obj*` (14 rtObj*
#         + 11 leaf helpers) + `modules/rt_obj.cjo`.
#       - Folds in ALL 12 native pure-Cangjie packages (`rt_asm` with
#         `x86_64.S`/`aarch64.S`, `rt_sys`, `rt_mem`, `rt_obj`, `rt_loader`,
#         `rt_zgc`, `rt_sched`, `rt_zgc_cycle`, `rt_sync`, `rt_eh`, `rt_api`,
#         `rt_diag`)
#         and stages all 12 `.cjo` modules.
#       - Compiles out the replaced C++ TypeInfo, Loader, StackMap, and EH leaf
#         definitions under `CJCJ_SELFHOST_TYPEINFO_LEAF=1` and
#         `CJCJ_SELFHOST_LOADER_EH_LEAF=1`.
#       - Binds zero-byte ELF `--defsym` aliases (`CJ_MCC_*` -> `_CN*`) so
#         unmigrated C++ callers and prebuilt binaries resolve to the exact
#         same pure-Cangjie machine code address with 0 wrapper instructions.
#   OFF (default on macOS, Windows, iOS, Android, OHOS, cross-builds, or CI
#        Stage-0 runtime builds before a v0.0.8 cjc exists):
#       - Byte-for-byte the C++ runtime (A/B control arm).
#
# ON needs two inputs, each a cache variable or an environment variable of the same name:
#   CANGJIE_HOME      SDK whose bin/cjc compiles the packages (see cmake/CjcjSelfhostCjc.cmake)
#   CJCJ_RUNTIME_DIR  cjcj-runtime checkout (packages/rt_obj, ...)
# Optional cross/arch overrides: CJCJ_SELFHOST_TARGET_ARCH, CJCJ_SELFHOST_LD, CJCJ_SELFHOST_OBJCOPY.
# A missing input when ON is a configure error, never a silent OFF.

include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/CjcjSelfhostCjc.cmake)

set(_CJCJ_SELFHOST_DIR "${CMAKE_CURRENT_LIST_DIR}")
get_filename_component(_CJCJ_RUNTIME_CMAKE_ROOT "${_CJCJ_SELFHOST_DIR}/../.." ABSOLUTE)

macro(_cjcj_normalize_arch raw_arch out_var)
    string(TOLOWER "${raw_arch}" _cjcj_arch_lc)
    if (_cjcj_arch_lc MATCHES "^(x86_64|amd64)$")
        set(${out_var} "x86_64")
    elseif (_cjcj_arch_lc MATCHES "^(aarch64|arm64)$")
        set(${out_var} "aarch64")
    else()
        set(${out_var} "")
    endif()
endmacro()

function(_cjcj_detect_target out_supported out_host_arch out_target_arch out_triple out_asm_rel out_reason)
    _cjcj_normalize_arch("${CMAKE_HOST_SYSTEM_PROCESSOR}" _host_arch)

    set(_raw_target_arch "")
    if (DEFINED CJCJ_SELFHOST_TARGET_ARCH AND NOT "${CJCJ_SELFHOST_TARGET_ARCH}" STREQUAL "")
        set(_raw_target_arch "${CJCJ_SELFHOST_TARGET_ARCH}")
    elseif (DEFINED ENV{CJCJ_SELFHOST_TARGET_ARCH} AND NOT "$ENV{CJCJ_SELFHOST_TARGET_ARCH}" STREQUAL "")
        set(_raw_target_arch "$ENV{CJCJ_SELFHOST_TARGET_ARCH}")
    elseif (DEFINED CMAKE_C_COMPILER_TARGET AND "${CMAKE_C_COMPILER_TARGET}" MATCHES "^(aarch64|arm64)([-_]|$)")
        set(_raw_target_arch "aarch64")
    elseif (DEFINED CMAKE_C_COMPILER_TARGET AND "${CMAKE_C_COMPILER_TARGET}" MATCHES "^(x86_64|amd64)([-_]|$)")
        set(_raw_target_arch "x86_64")
    else()
        set(_raw_target_arch "${CMAKE_SYSTEM_PROCESSOR}")
    endif()
    _cjcj_normalize_arch("${_raw_target_arch}" _target_arch)

    set(_supported OFF)
    set(_triple "")
    set(_asm_rel "")
    set(_reason "")

    if (NOT CMAKE_SYSTEM_NAME STREQUAL "Linux"
        OR APPLE OR WIN32
        OR (DEFINED MACOS_FLAG AND NOT "${MACOS_FLAG}" STREQUAL "" AND NOT "${MACOS_FLAG}" STREQUAL "0")
        OR (DEFINED WINDOWS_FLAG AND NOT "${WINDOWS_FLAG}" STREQUAL "" AND NOT "${WINDOWS_FLAG}" STREQUAL "0")
        OR (DEFINED OHOS_FLAG AND NOT "${OHOS_FLAG}" STREQUAL "" AND NOT "${OHOS_FLAG}" STREQUAL "0")
        OR (DEFINED ANDROID_FLAG AND NOT "${ANDROID_FLAG}" STREQUAL "" AND NOT "${ANDROID_FLAG}" STREQUAL "0")
        OR (DEFINED IOS_FLAG AND NOT "${IOS_FLAG}" STREQUAL "" AND NOT "${IOS_FLAG}" STREQUAL "0")
        OR (DEFINED IOS_SIMULATOR_FLAG AND NOT "${IOS_SIMULATOR_FLAG}" STREQUAL "" AND NOT "${IOS_SIMULATOR_FLAG}" STREQUAL "0")
        OR MRT_GC_UNIT_OHOS_HOST)
        set(_reason "target '${CMAKE_SYSTEM_NAME}/${CMAKE_SYSTEM_PROCESSOR}' is not native Linux GNU ELF (MACOS_FLAG='${MACOS_FLAG}' WINDOWS_FLAG='${WINDOWS_FLAG}' OHOS_FLAG='${OHOS_FLAG}' ANDROID_FLAG='${ANDROID_FLAG}' IOS_FLAG='${IOS_FLAG}')")
    elseif (NOT CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux" OR "${_host_arch}" STREQUAL "")
        set(_reason "host '${CMAKE_HOST_SYSTEM_NAME}/${CMAKE_HOST_SYSTEM_PROCESSOR}' cannot execute Linux host cjc")
    elseif ("${_target_arch}" STREQUAL "x86_64")
        set(_supported ON)
        set(_triple "x86_64-unknown-linux-gnu")
        set(_asm_rel "packages/rt_asm/src/x86_64.S")
    elseif ("${_target_arch}" STREQUAL "aarch64")
        set(_supported ON)
        set(_triple "aarch64-unknown-linux-gnu")
        set(_asm_rel "packages/rt_asm/src/aarch64.S")
    else()
        set(_reason "target architecture '${_raw_target_arch}' (CMAKE_SYSTEM_PROCESSOR='${CMAKE_SYSTEM_PROCESSOR}') is not x86_64 or aarch64")
    endif()

    set(${out_supported} "${_supported}" PARENT_SCOPE)
    set(${out_host_arch} "${_host_arch}" PARENT_SCOPE)
    set(${out_target_arch} "${_target_arch}" PARENT_SCOPE)
    set(${out_triple} "${_triple}" PARENT_SCOPE)
    set(${out_asm_rel} "${_asm_rel}" PARENT_SCOPE)
    set(${out_reason} "${_reason}" PARENT_SCOPE)
endfunction()

function(_cjcj_resolve_rt_dir out_rt_dir)
    set(_rt_dir_val "${CJCJ_RUNTIME_DIR}")
    if (NOT _rt_dir_val)
        if (DEFINED ENV{CJCJ_RUNTIME_DIR} AND NOT "$ENV{CJCJ_RUNTIME_DIR}" STREQUAL "")
            set(_rt_dir_val "$ENV{CJCJ_RUNTIME_DIR}")
        else()
            get_filename_component(_rt_dir_val "${_CJCJ_RUNTIME_CMAKE_ROOT}/../../cjcj-runtime" ABSOLUTE)
        endif()
    endif()
    set(${out_rt_dir} "${_rt_dir_val}" PARENT_SCOPE)
endfunction()

# Determine whether the caller explicitly passed CJCJ_SELFHOST_RUNTIME (CLI/cache/env)
# or left it to platform/CI auto-detection.
set(_cjcj_requested_mode "")
get_property(_cjcj_cache_type CACHE CJCJ_SELFHOST_RUNTIME PROPERTY TYPE)
get_property(_cjcj_cache_help CACHE CJCJ_SELFHOST_RUNTIME PROPERTY HELPSTRING)
if (DEFINED CJCJ_SELFHOST_RUNTIME AND NOT _cjcj_cache_type)
    set(_cjcj_requested_mode "${CJCJ_SELFHOST_RUNTIME}")
elseif (_cjcj_cache_type AND (_cjcj_cache_help STREQUAL "No help, variable specified on the command line."
                              OR NOT _CJCJ_SELFHOST_AUTO_DEFAULTED))
    set(_cjcj_requested_mode "$CACHE{CJCJ_SELFHOST_RUNTIME}")
elseif (DEFINED ENV{CJCJ_SELFHOST_RUNTIME} AND NOT "$ENV{CJCJ_SELFHOST_RUNTIME}" STREQUAL "")
    set(_cjcj_requested_mode "$ENV{CJCJ_SELFHOST_RUNTIME}")
endif()

string(TOUPPER "${_cjcj_requested_mode}" _cjcj_requested_upper)
_cjcj_detect_target(_cjcj_target_ok _cjcj_host_arch _cjcj_target_arch _cjcj_target_triple _cjcj_rt_asm_rel _cjcj_target_reason)

set(_cjcj_auto_off_reason "")
if ("${_cjcj_requested_upper}" STREQUAL "" OR "${_cjcj_requested_upper}" STREQUAL "AUTO")
    set(_CJCJ_SELFHOST_AUTO_DEFAULTED ON CACHE INTERNAL "CJCJ_SELFHOST_RUNTIME was resolved automatically")
    set(_cjcj_resolved_bool OFF)
    if (NOT _cjcj_target_ok)
        set(_cjcj_auto_off_reason "${_cjcj_target_reason}")
    elseif (CMAKE_CROSSCOMPILING OR NOT "${_cjcj_host_arch}" STREQUAL "${_cjcj_target_arch}")
        set(_cjcj_auto_off_reason "cross-compiling (${_cjcj_host_arch} -> ${_cjcj_target_arch})")
    else()
        _cjcj_resolve_rt_dir(_probe_rt_dir)
        set(_probe_cjhome "${CANGJIE_HOME}")
        if (NOT _probe_cjhome AND DEFINED ENV{CANGJIE_HOME})
            set(_probe_cjhome "$ENV{CANGJIE_HOME}")
        endif()
        if (NOT EXISTS "${_probe_rt_dir}/packages/rt_obj/object_header.cj")
            set(_cjcj_auto_off_reason "cjcj-runtime checkout not found at '${_probe_rt_dir}'")
        elseif (NOT _probe_cjhome OR NOT EXISTS "${_probe_cjhome}/bin/cjc")
            set(_cjcj_auto_off_reason "host cjc not found (set CANGJIE_HOME)")
        else()
            set(_cjcj_resolved_bool ON)
        endif()
    endif()
    set(CJCJ_SELFHOST_RUNTIME "${_cjcj_resolved_bool}" CACHE BOOL
        "Link pure-Cangjie cjcj-runtime ABI exports into libcangjie-runtime" FORCE)
else()
    set(_CJCJ_SELFHOST_AUTO_DEFAULTED OFF CACHE INTERNAL "CJCJ_SELFHOST_RUNTIME was explicitly set by caller")
    if (_cjcj_requested_mode)
        set(_cjcj_explicit_bool ON)
    else()
        set(_cjcj_explicit_bool OFF)
    endif()
    set(CJCJ_SELFHOST_RUNTIME "${_cjcj_explicit_bool}" CACHE BOOL
        "Link pure-Cangjie cjcj-runtime ABI exports into libcangjie-runtime" FORCE)
endif()

if (NOT CJCJ_SELFHOST_RUNTIME)
    set(CJCJ_SELFHOST_DIAG OFF CACHE BOOL
        "Use the pure-Cangjie rt_diag package for Inspector, CpuProfiler, and Sanitizer cutover" FORCE)
elseif (SANITIZER_SUPPORT_FLAG MATCHES 1 OR GWPASAN_SUPPORT_FLAG MATCHES 1)
    # The sanitizer runtimes own compiler hooks and TLS state.  Keep those C++
    # implementations intact for ASan/TSan/HWASan/GWPASan builds.
    set(CJCJ_SELFHOST_DIAG OFF CACHE BOOL
        "Use the pure-Cangjie rt_diag package for Inspector, CpuProfiler, and Sanitizer cutover" FORCE)
endif()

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
    "CJ_MCC_GetSuperTypeInfo:_CN6rt_obj21rtObjGetSuperTypeInfoHPu"
    "CJ_MCC_IsWrapperClassForAutoEnv:_CN6rt_obj29rtObjIsWrapperClassForAutoEnvHPu"
    "CJ_MCC_GetNumOfFunctionSignatureTypes:_CN6rt_obj35rtObjGetNumOfFunctionSignatureTypesHPu"
    "CJ_MCC_GetFunctionSignatureTypes:_CN6rt_obj30rtObjGetFunctionSignatureTypesHPu")

# Pure-Cangjie `rt_loader` reflection & metadata table leaf exports (`reflect_meta.cj`).
set(CJCJ_SELFHOST_RT_LOADER_ALIAS_EXPORTS
    "CJ_MCC_GetTypeInfoModifier:_CN9rt_loader25loaderGetTypeInfoModifierHPu"
    "CJ_MCC_IsBox:_CN9rt_loader11loaderIsBoxHPu"
    "CJ_MCC_GetQualifiedNameLength:_CN9rt_loader28loaderGetQualifiedNameLengthHPu"
    "CJ_MCC_GetQualifiedName:_CN9rt_loader22loaderGetQualifiedNameHPuPh"
    "CJ_MCC_GetNumOfInstanceMethodInfos:_CN9rt_loader33loaderGetNumOfInstanceMethodInfosHPu"
    "CJ_MCC_GetInstanceMethodInfo:_CN9rt_loader27loaderGetInstanceMethodInfoHPuj"
    "CJ_MCC_GetNumOfStaticMethodInfos:_CN9rt_loader31loaderGetNumOfStaticMethodInfosHPu"
    "CJ_MCC_GetStaticMethodInfo:_CN9rt_loader25loaderGetStaticMethodInfoHPuj"
    "CJ_MCC_GetMethodName:_CN9rt_loader19loaderGetMethodNameHPu"
    "CJ_MCC_GetMethodModifier:_CN9rt_loader23loaderGetMethodModifierHPu"
    "CJ_MCC_MethodEntryPointIsNull:_CN9rt_loader28loaderMethodEntryPointIsNullHPu"
    "CJ_MCC_GetNumOfActualParameters:_CN9rt_loader30loaderGetNumOfActualParametersHPu"
    "CJ_MCC_GetNumOfGenericParameters:_CN9rt_loader31loaderGetNumOfGenericParametersHPu"
    "CJ_MCC_GetGenericParameterInfo:_CN9rt_loader29loaderGetGenericParameterInfoHPuj"
    "CJ_MCC_GetNumOfInstanceFieldInfos:_CN9rt_loader32loaderGetNumOfInstanceFieldInfosHPu"
    "CJ_MCC_GetInstanceFieldInfo:_CN9rt_loader26loaderGetInstanceFieldInfoHPuj"
    "CJ_MCC_GetNumOfStaticFieldInfos:_CN9rt_loader30loaderGetNumOfStaticFieldInfosHPu"
    "CJ_MCC_GetStaticFieldInfo:_CN9rt_loader24loaderGetStaticFieldInfoHPuj"
    "CJ_MCC_GetInstanceFieldModifier:_CN9rt_loader30loaderGetInstanceFieldModifierHPu"
    "CJ_MCC_GetInstanceFieldName:_CN9rt_loader26loaderGetInstanceFieldNameHPuPu"
    "CJ_MCC_GetInstanceFieldType:_CN9rt_loader26loaderGetInstanceFieldTypeHPuPu"
    "CJ_MCC_GetStaticFieldModifier:_CN9rt_loader28loaderGetStaticFieldModifierHPu"
    "CJ_MCC_GetStaticFieldName:_CN9rt_loader24loaderGetStaticFieldNameHPu"
    "CJ_MCC_GetStaticFieldType:_CN9rt_loader24loaderGetStaticFieldTypeHPu"
    "CJ_MCC_GetParameterName:_CN9rt_loader22loaderGetParameterNameHPu"
    "CJ_MCC_GetParameterIndex:_CN9rt_loader23loaderGetParameterIndexHPu"
    "CJ_MCC_GetParameterType:_CN9rt_loader22loaderGetParameterTypeHPu"
    "CJ_MCC_GetNumOfEnumConstructorInfos:_CN9rt_loader34loaderGetNumOfEnumConstructorInfosHPu"
    "CJ_MCC_GetEnumConstructorInfo:_CN9rt_loader28loaderGetEnumConstructorInfoHPuj"
    "CJ_MCC_GetEnumConstructorName:_CN9rt_loader28loaderGetEnumConstructorNameHPu")

# Pure-Cangjie `rt_eh` exception ABI exports (`exception_state.cj`).
set(CJCJ_SELFHOST_RT_EH_ALIAS_EXPORTS
    "CJ_MCC_EndCatch:_CN5rt_eh10ehEndCatchHv"
    "__ccc_personality_v0:_CN5rt_eh15ehPersonalityV0Hv")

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

set(CJCJ_SELFHOST_EXTENDED_RT_OBJ_EXPORTS
    "_CN6rt_obj24rtStackMapDecodePrologueHPhPjPjj"
    "_CN6rt_obj23rtStackMapDecodeLineNumHPhrrb"
    "_CN6rt_obj11scanEhTableHPhrrPRNY_11TypeInfoRawE")

# C symbol -> `sync_live.cj` entry. These replace the bodies that Sync.cpp,
# CommonAlias.h and CjTimer.cpp compile out under CJCJ_SELFHOST_SYNC. The six
# parking entries keep their `CalleeSavedRegistersStub` (it saves the callee-saved
# registers that stack maps describe); only the function each stub calls changes.
set(CJCJ_SELFHOST_RT_SYNC_LIVE_BINDINGS
    "MCC_FutureInit:_CN7rt_sync18syncLiveFutureInitHm"
    "CJ_MCC_FutureInit:_CN7rt_sync18syncLiveFutureInitHm"
    "MCC_FutureIsComplete:_CN7rt_sync24syncLiveFutureIsCompleteHm"
    "CJ_MCC_FutureIsComplete:_CN7rt_sync24syncLiveFutureIsCompleteHm"
    "MRT_FutureWait:_CN7rt_sync18syncLiveFutureWaitHml"
    "MCC_FutureNotifyAll:_CN7rt_sync23syncLiveFutureNotifyAllHm"
    "CJ_MCC_FutureNotifyAll:_CN7rt_sync23syncLiveFutureNotifyAllHm"
    "MCC_MutexInit:_CN7rt_sync17syncLiveMutexInitHm"
    "CJ_MCC_MutexInit:_CN7rt_sync17syncLiveMutexInitHm"
    "MCC_MutexLock:_CN7rt_sync17syncLiveMutexLockHm"
    "MCC_MutexLockSlowPath:_CN7rt_sync25syncLiveMutexLockSlowPathHm"
    "MCC_MutexTryLock:_CN7rt_sync20syncLiveMutexTryLockHm"
    "CJ_MCC_MutexTryLock:_CN7rt_sync20syncLiveMutexTryLockHm"
    "MCC_MutexCheckStatus:_CN7rt_sync24syncLiveMutexCheckStatusHm"
    "CJ_MCC_MutexCheckStatus:_CN7rt_sync24syncLiveMutexCheckStatusHm"
    "MCC_MutexUnlock:_CN7rt_sync19syncLiveMutexUnlockHm"
    "CJ_MCC_MutexUnlock:_CN7rt_sync19syncLiveMutexUnlockHm"
    "MCC_WaitQueueInit:_CN7rt_sync21syncLiveWaitQueueInitHm"
    "CJ_MCC_WaitQueueInit:_CN7rt_sync21syncLiveWaitQueueInitHm"
    "MCC_WaitQueueForMonitorInit:_CN7rt_sync31syncLiveWaitQueueForMonitorInitHm"
    "CJ_MCC_WaitQueueForMonitorInit:_CN7rt_sync31syncLiveWaitQueueForMonitorInitHm"
    "MonitorWait:_CN7rt_sync19syncLiveMonitorParkHmml"
    "MCC_MonitorWait:_CN7rt_sync19syncLiveMonitorWaitHml"
    "MCC_MonitorNotify:_CN7rt_sync21syncLiveMonitorNotifyHm"
    "CJ_MCC_MonitorNotify:_CN7rt_sync21syncLiveMonitorNotifyHm"
    "MCC_MonitorNotifyAll:_CN7rt_sync24syncLiveMonitorNotifyAllHm"
    "CJ_MCC_MonitorNotifyAll:_CN7rt_sync24syncLiveMonitorNotifyAllHm"
    "MCC_MultiConditionMonitorWait:_CN7rt_sync24syncLiveMultiMonitorWaitHmml"
    "MCC_MultiConditionMonitorNotify:_CN7rt_sync26syncLiveMultiMonitorNotifyHmm"
    "CJ_MCC_MultiConditionMonitorNotify:_CN7rt_sync26syncLiveMultiMonitorNotifyHmm"
    "MCC_MultiConditionMonitorNotifyAll:_CN7rt_sync29syncLiveMultiMonitorNotifyAllHmm"
    "CJ_MCC_MultiConditionMonitorNotifyAll:_CN7rt_sync29syncLiveMultiMonitorNotifyAllHmm"
    "MRT_Sleep:_CN7rt_sync13syncLiveSleepHl"
    "CJCJ_SyncFutureNodeIsComplete:_CN7rt_sync28syncLiveFutureNodeIsCompleteHm"
    "CJCJ_SyncMutexFullyUnlock:_CN7rt_sync24syncLiveMutexFullyUnlockHm"
    "CJCJ_SyncSetSaferegionHooks:_CN7rt_sync22syncSetSaferegionHooksHFCmmmEY2_m"
    "CJCJ_SyncSetRefResolveHook:_CN7rt_sync21syncSetRefResolveHookHFCmmmEm")

set(CJCJ_SELFHOST_RT_LOADER_EXPORTS
    "_CN9rt_loader19loaderRegisterImageHm"
    "_CN9rt_loader21loaderUnregisterImageHm"
    "_CN9rt_loader18loaderFindFuncDescHm"
    "_CN9rt_loader19loaderFindFuncStartHm"
    "_CN9rt_loader20loaderLiveImageCountHv"
    "_CN9rt_loader22loaderIsStaticTypeInfoHm"
    "_CN9rt_loader27elfLocateMainMetadataHeaderHm"
    "_CN9rt_loader15cjHeaderIsValidHm"
    "_CN9rt_loader18cjHeaderTableBeginHml"
    "_CN9rt_loader17cjHeaderTableSizeHml"
    "_CN9rt_loader25cjHeaderReadGcFlagsPackedHm"
    "_CN9rt_loader23cjHeaderValidateGcFlagsHm"
    "_CN9rt_loader22cjHeaderSdkVersionCStrHm"
    "_CN9rt_loader22funcDescDecodeAtOffsetHmjPhl"
    "_CN9rt_loader13strPoolDecodeHmmPhl")

set(CJCJ_SELFHOST_RT_EH_EXPORTS
    "_CN5rt_eh18ehGetThreadWrapperHv"
    "_CN5rt_eh13ehRecordThrowHm"
    "_CN5rt_eh14ehClearWrapperHm"
    "_CN5rt_eh16unwindCapturePcsHmmlb"
    "_CN5rt_eh14unwindDecodePcHmPhlPhl"
    "_CN5rt_eh18ehLookupLandingPadHmm"
    "_CN5rt_eh10ehScanLsdaHPhmmmPmPm"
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
    "_CN6rt_api11g_heapBytesE"
    # Wave 13 Track 7 (`rt_base_os.cj` + `rt_live_api.cj`): Base, Common, OS & Core Lifecycle API
    "_CN6rt_api13rtApiOsGetPidHv"
    "_CN6rt_api13rtApiOsGetTidHv"
    "_CN6rt_api12rtApiOsFutexHmii"
    "_CN6rt_api18rtApiTimeMonoNanosHv"
    "_CN6rt_api19rtApiTimeMonoMicrosHv"
    "_CN6rt_api19rtApiTimeMonoMillisHv"
    "_CN6rt_api18rtApiTimeSleepNanoHm"
    "_CN6rt_api11rtApiMemSetHmmim"
    "_CN6rt_api12rtApiMemCopyHmmmm"
    "_CN6rt_api13rtApiMapPagesHm"
    "_CN6rt_api15rtApiUnmapPagesHmm"
    "_CN6rt_api19rtApiInitRunTypeMapHmmmjmj"
    "_CN6rt_api19rtApiSwsSynchronizeHmmmm"
    "_CN6rt_api25rtApiOsInitProcessorCountHv"
    "_CN6rt_api28rtApiOsInitialProcessorCountHv"
    "_CN6rt_api23rtApiOsGetTotalRamBytesHv"
    "_CN6rt_api21rtApiOsGetLoadAverageHmi"
    "_CN6rt_api19rtApiOsPathBaseNameHmmm"
    "_CN6rt_api12rtApiCStrLenHm"
    "_CN6rt_api17rtApiCStrFindCharHmmhm"
    "_CN6rt_api19rtApiCStrFindSubstrHmmmm"
    "_CN6rt_api20rtApiCStrRFindSubstrHmmm"
    "_CN6rt_api21rtApiCStrRemoveSpacesHmmm"
    "_CN6rt_api16rtApiIsPosNumberHmm"
    "_CN6rt_api13rtApiIsNumberHmm"
    "_CN6rt_api21rtApiParseFlagFromEnvHm"
    "_CN6rt_api20rtApiParseNumFromEnvHm"
    "_CN6rt_api23rtApiParsePosNumFromEnvHm"
    "_CN6rt_api21rtApiParseSizeFromEnvHm"
    "_CN6rt_api21rtApiParseTimeFromEnvHm"
    "_CN6rt_api18rtApiParseLogLevelHm"
    "_CN6rt_api24rtApiHasCommandInjectionHm"
    "_CN6rt_api12rtApiWriteFdHimm"
    "_CN6rt_api19rtApiLogGetMinLevelHv"
    "_CN6rt_api19rtApiLogSetMinLevelHi"
    "_CN6rt_api21rtApiLogCheckMinLevelHi"
    "_CN6rt_api21rtApiLogFileIsEnabledHi"
    "_CN6rt_api22rtApiLogFileSetEnabledHib"
    "_CN6rt_api22rtApiLogFileGetMaxSizeHi"
    "_CN6rt_api22rtApiLogFileSetMaxSizeHim"
    "_CN6rt_api21rtApiLogFileGetCurPosHi"
    "_CN6rt_api21rtApiLogFileSetCurPosHim"
    "_CN6rt_api23rtApiLogFileGetLogLevelHv"
    "_CN6rt_api23rtApiLogFileSetLogLevelHi"
    "_CN6rt_api20rtApiFormatPrettyU64Hmmm"
    "_CN6rt_api26rtApiFormatPrettyOrderInfoHmmmm"
    "_CN6rt_api30rtApiFormatPrettyOrderMathNanoHmmmm"
    "_CN6rt_api15rtApiCmdArgsSetHim"
    "_CN6rt_api15rtApiCmdArgsGetHv"
    "_CN6rt_api17rtApiCmdArgsCountHv"
    "_CN6rt_api16rtApiCmdArgsFreeHv"
    "_CN6rt_api18rtApiTaskSlotAllocHmm"
    "_CN6rt_api18rtApiTaskSlotGetFnHm"
    "_CN6rt_api19rtApiTaskSlotGetArgHm"
    "_CN6rt_api23rtApiTaskSlotGetPendingHm"
    "_CN6rt_api23rtApiTaskSlotSetPendingHmm"
    "_CN6rt_api21rtApiTaskSlotCompleteHmm"
    "_CN6rt_api20rtApiCheckInitConfigHm"
    "_CN6rt_api28rtApiLiveGetGCThresholdBytesHv")

# Wave 13 Track 7: C symbol -> pure-Cangjie `rt_api` live bindings (`CJCJ_SELFHOST_CORE_API`).
# Bound via zero-byte ELF `--defsym` aliases (same model as `CJCJ_SELFHOST_RT_SYNC_LIVE_BINDINGS`).
set(CJCJ_SELFHOST_RT_API_LIVE_BINDINGS
    "SetRuntimeInitFlag:_CN6rt_api27rtApiLiveSetRuntimeInitFlagHv"
    "SetRuntimeFiniFlag:_CN6rt_api27rtApiLiveSetRuntimeFiniFlagHv"
    "MRT_CheckRuntimeFinished:_CN6rt_api26rtApiLiveIsRuntimeFinishedHv"
    "NotifyRuntimeSchedulerReady:_CN6rt_api29rtApiLiveNotifySchedulerReadyHm"
    "InitCJRuntime:_CN6rt_api22rtApiLiveInitCJRuntimeHm"
    "InitCJInterpreter:_CN6rt_api26rtApiLiveInitCJInterpreterHm"
    "FiniCJRuntime:_CN6rt_api22rtApiLiveFiniCJRuntimeHv"
    "SetCJCommandLineArgs:_CN6rt_api29rtApiLiveSetCJCommandLineArgsHim"
    "InitUIScheduler:_CN6rt_api24rtApiLiveInitUISchedulerHv"
    "RunUIScheduler:_CN6rt_api23rtApiLiveRunUISchedulerHm"
    "RunCJTask:_CN6rt_api18rtApiLiveRunCJTaskHmm"
    "RunCJTaskToSchedule:_CN6rt_api28rtApiLiveRunCJTaskToScheduleHmmm"
    "RunCJTaskWithLocal:_CN6rt_api27rtApiLiveRunCJTaskWithLocalHmmmi"
    "GetTaskRet:_CN6rt_api19rtApiLiveGetTaskRetHmm"
    "GetTaskRetWithTimeout:_CN6rt_api30rtApiLiveGetTaskRetWithTimeoutHmml"
    "ReleaseHandle:_CN6rt_api22rtApiLiveReleaseHandleHm"
    "CreateCJThread:_CN6rt_api23rtApiLiveCreateCJThreadHmmmi"
    "SuspendCJThread:_CN6rt_api24rtApiLiveSuspendCJThreadHv"
    "ResumeCJThread:_CN6rt_api23rtApiLiveResumeCJThreadHm"
    "GetCJThreadState:_CN6rt_api25rtApiLiveGetCJThreadStateHm"
    "GetCJThreadResult:_CN6rt_api26rtApiLiveGetCJThreadResultHm"
    "DestoryCJThread:_CN6rt_api24rtApiLiveDestoryCJThreadHm"
    "SuspendSchedule:_CN6rt_api24rtApiLiveSuspendScheduleHv"
    "ResumeSchedule:_CN6rt_api23rtApiLiveResumeScheduleHv"
    "AnyTask:_CN6rt_api16rtApiLiveAnyTaskHv"
    "NetPollNotifyAdd:_CN6rt_api25rtApiLiveNetPollNotifyAddHiimm"
    "NetPollNotifyDel:_CN6rt_api25rtApiLiveNetPollNotifyDelHim"
    "LoadCJLibrary:_CN6rt_api22rtApiLiveLoadCJLibraryHm"
    "LoadCJLibraryWithInit:_CN6rt_api30rtApiLiveLoadCJLibraryWithInitHm"
    "InitCJLibrary:_CN6rt_api22rtApiLiveInitCJLibraryHm"
    "FindCJSymbol:_CN6rt_api21rtApiLiveFindCJSymbolHmm"
    "UnloadCJLibrary:_CN6rt_api24rtApiLiveUnloadCJLibraryHm"
    "RegisterStackInfoCallbacks:_CN6rt_api35rtApiLiveRegisterStackInfoCallbacksHm"
    "RegisterArkVMInRuntime:_CN6rt_api31rtApiLiveRegisterArkVMInRuntimeHm"
    "CJThreadKeyCreate:_CN6rt_api26rtApiLiveCJThreadKeyCreateHmm"
    "CJThreadSetspecific:_CN6rt_api28rtApiLiveCJThreadSetspecificHjm"
    "CJThreadGetspecific:_CN6rt_api28rtApiLiveCJThreadGetspecificHj"
    "AddHandlerToSignalStack:_CN6rt_api32rtApiLiveAddHandlerToSignalStackHim"
    "RemoveHandlerFromSignalStack:_CN6rt_api37rtApiLiveRemoveHandlerFromSignalStackHim"
    "CJ_MCC_ReleaseFreeHeap:_CN6rt_api24rtApiLiveReleaseFreeHeapHm"
    "CJ_MRT_DemangleHandle:_CN6rt_api23rtApiLiveDemangleHandleHm"
    "CJ_MRT_DumpHeapSnapshot:_CN6rt_api25rtApiLiveDumpHeapSnapshotHi"
    "CJ_MRT_ForceFullGC:_CN6rt_api20rtApiLiveForceFullGCHv"
    "CJ_MRT_EnterBlockingSyscall:_CN6rt_api29rtApiLiveEnterBlockingSyscallHv"
    "CJ_MRT_ExitBlockingSyscall:_CN6rt_api28rtApiLiveExitBlockingSyscallHv"
    "MRT_DumpLog:_CN6rt_api16rtApiLiveDumpLogHm"
    "MCC_SetGCThreshold:_CN6rt_api23rtApiLiveSetGCThresholdHm"
    "CJ_MCC_SetGCThreshold:_CN6rt_api23rtApiLiveSetGCThresholdHm"
    "MCC_StartCpuProfiling:_CN6rt_api26rtApiLiveStartCpuProfilingHv"
    "MCC_StopCpuProfiling:_CN6rt_api25rtApiLiveStopCpuProfilingHi"
    "CJ_MCC_SignalKill:_CN6rt_api19rtApiLiveSignalKillHii"
    "CJ_MCC_SignalRaise:_CN6rt_api20rtApiLiveSignalRaiseHi"
    "CJ_MCC_SignalRegister:_CN6rt_api23rtApiLiveSignalRegisterHim"
    "CJ_MCC_SignalProcMask:_CN6rt_api23rtApiLiveSignalProcMaskHimm"
    "CJ_MCC_AddSignalHandler:_CN6rt_api25rtApiLiveAddSignalHandlerHim"
    "CJ_MCC_RemoveSignalHandler:_CN6rt_api28rtApiLiveRemoveSignalHandlerHim")

set(CJCJ_SELFHOST_RT_DIAG_EXPORTS
    "_CN7rt_diag12diagDumpHeapHi"
    "_CN7rt_diag21diagStartCpuProfilingHv"
    "_CN7rt_diag20diagStopCpuProfilingHi"
    "_CN7rt_diag18diagIsCpuProfilingHv"
    "_CN7rt_diag15g_diagProfilingE"
    "_CN7rt_diag16g_diagBufferAddrE")

# Signal routing and mutator state (`rt_signal_mutator.cj`), called from C++ under
# `CJCJ_SELFHOST_MUTATOR_SIG`.
set(CJCJ_SELFHOST_RT_MUTATOR_SIG_EXPORTS
    "_CN6rt_api10rtSigRouteHi"
    "_CN6rt_api15rtSigPendingAddHmi"
    "_CN6rt_api16rtSigPendingTakeHmi"
    "_CN6rt_api19rtSigMaskDropMarkedHmmmi"
    "_CN6rt_api14rtSigChainPlanHmjim"
    "_CN6rt_api16rtSigHandlerFindHmmmm"
    "_CN6rt_api15rtSigCodeNameIdHii"
    "_CN6rt_api18rtMutSetSaferegionHmj"
    "_CN6rt_api17rtMutInSaferegionHm"
    "_CN6rt_api17rtMutPublishLeaveHmm"
    "_CN6rt_api15rtMutSuspendSetHmj"
    "_CN6rt_api17rtMutSuspendClearHmj"
    "_CN6rt_api16rtMutSuspendLoadHm"
    "_CN6rt_api18rtMutSuspendActionHjb"
    "_CN6rt_api13rtMutParkNextHbb"
    "_CN6rt_api23rtMutWatermarkNeedsPollHbmmm"
    "_CN6rt_api17rtMutEnumYoungSetHmb"
    "_CN6rt_api17rtMutEnumYoungGetHm"
    "_CN6rt_api15rtMgrReaderSlotHmm"
    "_CN6rt_api18rtMgrReadersActiveHmmmm")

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
list(APPEND CJCJ_SELFHOST_EXTENDED_STUBS
    "_CGP7rt_diagiiHv" "_CGP7rt_diagilHv" "_CGP7rt_diagifHv" "_CGP7rt_diagir2Hv")

function(cjcj_selfhost_configure)
    if (NOT CJCJ_SELFHOST_RUNTIME)
        if (NOT "${_cjcj_auto_off_reason}" STREQUAL "")
            message(STATUS "CJCJ_SELFHOST_RUNTIME=OFF (auto: ${_cjcj_auto_off_reason}; "
                "pass -DCJCJ_SELFHOST_RUNTIME=ON -DCJCJ_RUNTIME_DIR=<dir> -DCANGJIE_HOME=<sdk> "
                "to require pure-Cangjie selfhost fail-closed)")
        else()
            message(STATUS "CJCJ_SELFHOST_RUNTIME=OFF: C++ runtime only (control arm)")
        endif()
        return()
    endif()

    if (NOT _cjcj_target_ok)
        message(FATAL_ERROR "CJCJ_SELFHOST_RUNTIME=ON requires a Linux x86_64 or aarch64 ELF target: "
            "${_cjcj_target_reason}. Pass -DCJCJ_SELFHOST_RUNTIME=OFF for the C++-only runtime")
    endif()

    cjcj_selfhost_cjc(_cjc_base _cjc_path)
    set(_cjc ${_cjc_base} "--target=${_cjcj_target_triple}")
    _cjcj_resolve_rt_dir(_resolved_rt_dir)
    set(CJCJ_RUNTIME_DIR "${_resolved_rt_dir}" CACHE PATH "cjcj-runtime checkout" FORCE)

    foreach(_pkg rt_asm rt_sys rt_mem rt_obj rt_loader rt_zgc rt_sched rt_zgc_cycle rt_sync rt_eh rt_api rt_diag)
        if (NOT IS_DIRECTORY "${CJCJ_RUNTIME_DIR}/packages/${_pkg}")
            message(FATAL_ERROR "CJCJ_RUNTIME_DIR='${CJCJ_RUNTIME_DIR}' has no packages/${_pkg}. "
                "Pass -DCJCJ_SELFHOST_RUNTIME=OFF for the C++-only runtime")
        endif()
    endforeach()

    set(_out "${CMAKE_BINARY_DIR}/cjcj_selfhost")
    set(_mod_out "${_out}/modules")
    set(_stage_mod_out "${CMAKE_BINARY_DIR}/runtime-staging/modules")
    set(_bridge_src "${_CJCJ_SELFHOST_DIR}/cjcj_abi_bridge.S")
    file(MAKE_DIRECTORY "${_out}" "${_mod_out}" "${_stage_mod_out}")

    set(_cjcj_asm_flags)
    if (CMAKE_C_COMPILER_ID MATCHES "Clang")
        if (CMAKE_C_COMPILER_TARGET)
            list(APPEND _cjcj_asm_flags "--target=${CMAKE_C_COMPILER_TARGET}")
        else()
            list(APPEND _cjcj_asm_flags "--target=${_cjcj_target_triple}")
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
        list(APPEND _ld_flags "--defsym" "${_legacy}=${_cj_sym}")
        string(APPEND _keep_lines "${_legacy}\n")
    endforeach()
    foreach(_helper IN LISTS CJCJ_SELFHOST_RT_OBJ_HELPERS)
        list(APPEND _ld_flags -u "${_helper}")
        string(APPEND _keep_lines "${_helper}\n")
    endforeach()
    foreach(_stub IN LISTS CJCJ_SELFHOST_RT_OBJ_STUBS)
        list(APPEND _ld_flags -u "${_stub}")
        string(APPEND _keep_lines "${_stub}\n")
    endforeach()

    foreach(_entry IN LISTS CJCJ_SELFHOST_RT_LOADER_ALIAS_EXPORTS CJCJ_SELFHOST_RT_EH_ALIAS_EXPORTS)
        string(REGEX REPLACE ":.*$" "" _legacy "${_entry}")
        string(REGEX REPLACE "^[^:]+:" "" _cj_sym "${_entry}")
        list(APPEND _ld_flags -u "${_cj_sym}")
        string(APPEND _keep_lines "${_cj_sym}\n")
        list(APPEND _ld_flags "--defsym" "${_legacy}=${_cj_sym}")
        string(APPEND _keep_lines "${_legacy}\n")
    endforeach()
    foreach(_entry IN LISTS CJCJ_SELFHOST_RT_SYNC_LIVE_BINDINGS)
        string(REGEX REPLACE ":.*$" "" _c_sym "${_entry}")
        string(REGEX REPLACE "^[^:]+:" "" _cj_sym "${_entry}")
        list(APPEND _ld_flags -u "${_cj_sym}" --defsym "${_c_sym}=${_cj_sym}")
        string(APPEND _keep_lines "${_cj_sym}\n${_c_sym}\n")
    endforeach()
    list(APPEND _ld_flags -u cj_sync_set_hooks)
    string(APPEND _keep_lines "cj_sync_set_hooks\n")
    if (CJCJ_SELFHOST_CORE_API)
        foreach(_entry IN LISTS CJCJ_SELFHOST_RT_API_LIVE_BINDINGS)
            string(REGEX REPLACE ":.*$" "" _c_sym "${_entry}")
            string(REGEX REPLACE "^[^:]+:" "" _cj_sym "${_entry}")
            list(APPEND _ld_flags -u "${_cj_sym}" --defsym "${_c_sym}=${_cj_sym}")
            string(APPEND _keep_lines "${_cj_sym}\n${_c_sym}\n")
        endforeach()
        list(APPEND _ld_flags -u cj_api_set_hooks)
        string(APPEND _keep_lines "cj_api_set_hooks\n")
    endif()
    foreach(_sym IN LISTS CJCJ_SELFHOST_EXTENDED_RT_OBJ_EXPORTS CJCJ_SELFHOST_RT_SYNC_EXPORTS
                          CJCJ_SELFHOST_RT_LOADER_EXPORTS CJCJ_SELFHOST_RT_EH_EXPORTS
                          CJCJ_SELFHOST_RT_ZGC_EXPORTS CJCJ_SELFHOST_RT_ZGC_CYCLE_EXPORTS
                          CJCJ_SELFHOST_RT_SCHED_EXPORTS CJCJ_SELFHOST_RT_API_EXPORTS
                          CJCJ_SELFHOST_RT_DIAG_EXPORTS
                          CJCJ_SELFHOST_EXTENDED_STUBS)
        list(APPEND _ld_flags -u "${_sym}")
        string(APPEND _keep_lines "${_sym}\n")
    endforeach()
    if (CJCJ_SELFHOST_MUTATOR_SIG)
        foreach(_sym IN LISTS CJCJ_SELFHOST_RT_MUTATOR_SIG_EXPORTS)
            list(APPEND _ld_flags -u "${_sym}")
            string(APPEND _keep_lines "${_sym}\n")
        endforeach()
    endif()

    file(WRITE "${_keep_file}" "${_keep_lines}")

    set(_llvm_bin_hints)
    if (CANGJIE_HOME AND EXISTS "${CANGJIE_HOME}/third_party/llvm/bin")
        list(APPEND _llvm_bin_hints "${CANGJIE_HOME}/third_party/llvm/bin")
    endif()

    set(_cjcj_ld "${CJCJ_SELFHOST_LD}")
    if (NOT _cjcj_ld AND DEFINED ENV{CJCJ_SELFHOST_LD} AND NOT "$ENV{CJCJ_SELFHOST_LD}" STREQUAL "")
        set(_cjcj_ld "$ENV{CJCJ_SELFHOST_LD}")
    endif()
    if (NOT _cjcj_ld)
        if ("${_cjcj_host_arch}" STREQUAL "${_cjcj_target_arch}")
            find_program(_cjcj_ld_${_cjcj_target_arch}
                NAMES ld ld.lld "${_cjcj_target_arch}-linux-gnu-ld"
                HINTS ${_llvm_bin_hints} REQUIRED)
        else()
            find_program(_cjcj_ld_${_cjcj_target_arch}
                NAMES "${_cjcj_target_arch}-linux-gnu-ld" ld.lld
                HINTS ${_llvm_bin_hints} REQUIRED)
        endif()
        set(_cjcj_ld "${_cjcj_ld_${_cjcj_target_arch}}")
    endif()

    set(_cjcj_objcopy "${CJCJ_SELFHOST_OBJCOPY}")
    if (NOT _cjcj_objcopy AND DEFINED ENV{CJCJ_SELFHOST_OBJCOPY} AND NOT "$ENV{CJCJ_SELFHOST_OBJCOPY}" STREQUAL "")
        set(_cjcj_objcopy "$ENV{CJCJ_SELFHOST_OBJCOPY}")
    endif()
    if (NOT _cjcj_objcopy)
        if ("${_cjcj_host_arch}" STREQUAL "${_cjcj_target_arch}")
            find_program(_cjcj_objcopy_${_cjcj_target_arch}
                NAMES objcopy llvm-objcopy "${_cjcj_target_arch}-linux-gnu-objcopy"
                HINTS ${_llvm_bin_hints} REQUIRED)
        else()
            find_program(_cjcj_objcopy_${_cjcj_target_arch}
                NAMES "${_cjcj_target_arch}-linux-gnu-objcopy" llvm-objcopy
                HINTS ${_llvm_bin_hints} REQUIRED)
        endif()
        set(_cjcj_objcopy "${_cjcj_objcopy_${_cjcj_target_arch}}")
    endif()

    # Assemble freestanding package lifecycle stubs + internal hardware atomic helpers.
    add_custom_command(
        OUTPUT "${_out}/cjcj_abi_bridge.o"
        COMMAND "${CMAKE_C_COMPILER}" ${_cjcj_asm_flags} -c "${_bridge_src}" -o "${_out}/cjcj_abi_bridge.o"
        WORKING_DIRECTORY "${_out}"
        DEPENDS "${_bridge_src}"
        COMMENT "Assembling freestanding package lifecycle stubs (${_cjcj_target_arch}: cjcj_abi_bridge.S)"
        VERBATIM)

    # Full 12-package native pure-Cangjie ABI fold-in:
        #   rt_asm (+ x86_64.S / aarch64.S) -> rt_sys -> rt_mem -> rt_obj -> rt_loader
        #   -> rt_zgc -> rt_sched -> rt_zgc_cycle -> rt_sync -> rt_eh -> rt_api -> rt_diag
        file(GLOB _rt_asm_srcs "${CJCJ_RUNTIME_DIR}/packages/rt_asm/src/*.cj")
        file(GLOB _rt_sys_srcs "${CJCJ_RUNTIME_DIR}/packages/rt_sys/src/*.cj")
        file(GLOB _rt_mem_srcs "${CJCJ_RUNTIME_DIR}/packages/rt_mem/src/*.cj")
        file(GLOB _rt_loader_srcs "${CJCJ_RUNTIME_DIR}/packages/rt_loader/src/*.cj")
        file(GLOB _rt_zgc_cycle_srcs "${CJCJ_RUNTIME_DIR}/packages/rt_zgc_cycle/src/*.cj")
        file(GLOB _rt_sync_srcs "${CJCJ_RUNTIME_DIR}/packages/rt_sync/src/*.cj")
        file(GLOB _rt_eh_srcs "${CJCJ_RUNTIME_DIR}/packages/rt_eh/src/*.cj")
        file(GLOB _rt_api_srcs "${CJCJ_RUNTIME_DIR}/packages/rt_api/src/*.cj")
        file(GLOB _rt_diag_srcs "${CJCJ_RUNTIME_DIR}/packages/rt_diag/src/*.cj")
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
        set(_rt_asm_s "${CJCJ_RUNTIME_DIR}/${_cjcj_rt_asm_rel}")
        set(_rt_asm_o "${_out}/rt_asm_${_cjcj_target_arch}.o")

        add_custom_command(
            OUTPUT "${_rt_asm_o}"
            COMMAND "${CMAKE_C_COMPILER}" ${_cjcj_asm_flags} -c "${_rt_asm_s}" -o "${_rt_asm_o}"
            WORKING_DIRECTORY "${_out}"
            DEPENDS "${_rt_asm_s}"
            COMMENT "Assembling cjcj-runtime ${_cjcj_rt_asm_rel}"
            VERBATIM)

        add_custom_command(
            OUTPUT "${_out}/librt_asm.a" "${_out}/rt_asm.cjo" "${_mod_out}/rt_asm.cjo" "${_stage_mod_out}/rt_asm.cjo"
            COMMAND ${_cjc} -p "${CJCJ_RUNTIME_DIR}/packages/rt_asm/src" --output-type=staticlib -o "${_out}/librt_asm.a"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_asm.cjo" "${_mod_out}/rt_asm.cjo"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_asm.cjo" "${_stage_mod_out}/rt_asm.cjo"
            WORKING_DIRECTORY "${_out}" DEPENDS ${_rt_asm_srcs}
            COMMENT "cjc --freestanding --target=${_cjcj_target_triple} -O2: cjcj-runtime rt_asm" VERBATIM)

        add_custom_command(
            OUTPUT "${_out}/librt_sys.a" "${_out}/rt_sys.cjo" "${_mod_out}/rt_sys.cjo" "${_stage_mod_out}/rt_sys.cjo"
            COMMAND ${_cjc} -p "${CJCJ_RUNTIME_DIR}/packages/rt_sys/src" --import-path "${_out}" --output-type=staticlib -o "${_out}/librt_sys.a"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_sys.cjo" "${_mod_out}/rt_sys.cjo"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_sys.cjo" "${_stage_mod_out}/rt_sys.cjo"
            WORKING_DIRECTORY "${_out}" DEPENDS ${_rt_sys_srcs} "${_out}/rt_asm.cjo"
            COMMENT "cjc --freestanding --target=${_cjcj_target_triple} -O2: cjcj-runtime rt_sys" VERBATIM)

        add_custom_command(
            OUTPUT "${_out}/librt_mem.a" "${_out}/rt_mem.cjo" "${_mod_out}/rt_mem.cjo" "${_stage_mod_out}/rt_mem.cjo"
            COMMAND ${_cjc} -p "${CJCJ_RUNTIME_DIR}/packages/rt_mem/src" --import-path "${_out}" --output-type=staticlib -o "${_out}/librt_mem.a"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_mem.cjo" "${_mod_out}/rt_mem.cjo"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_mem.cjo" "${_stage_mod_out}/rt_mem.cjo"
            WORKING_DIRECTORY "${_out}" DEPENDS ${_rt_mem_srcs} "${_out}/rt_sys.cjo" "${_out}/rt_asm.cjo"
            COMMENT "cjc --freestanding --target=${_cjcj_target_triple} -O2: cjcj-runtime rt_mem" VERBATIM)

        add_custom_command(
            OUTPUT "${_out}/librt_obj.a" "${_out}/rt_obj.cjo" "${_mod_out}/rt_obj.cjo" "${_stage_mod_out}/rt_obj.cjo"
            COMMAND ${_cjc} ${_rt_obj_srcs} --import-path "${_out}" --output-type=staticlib -o "${_out}/librt_obj.a"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_obj.cjo" "${_mod_out}/rt_obj.cjo"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_obj.cjo" "${_stage_mod_out}/rt_obj.cjo"
            WORKING_DIRECTORY "${_out}" DEPENDS ${_rt_obj_srcs}
            COMMENT "cjc --freestanding --target=${_cjcj_target_triple} -O2: cjcj-runtime rt_obj (pure-Cangjie ABI + rt_obj.cjo)" VERBATIM)

        add_custom_command(
            OUTPUT "${_out}/librt_loader.a" "${_out}/rt_loader.cjo" "${_mod_out}/rt_loader.cjo" "${_stage_mod_out}/rt_loader.cjo"
            COMMAND ${_cjc} -p "${CJCJ_RUNTIME_DIR}/packages/rt_loader/src" --import-path "${_out}" --output-type=staticlib -o "${_out}/librt_loader.a"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_loader.cjo" "${_mod_out}/rt_loader.cjo"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_loader.cjo" "${_stage_mod_out}/rt_loader.cjo"
            WORKING_DIRECTORY "${_out}" DEPENDS ${_rt_loader_srcs} "${_out}/rt_mem.cjo" "${_out}/rt_sys.cjo" "${_out}/rt_asm.cjo"
            COMMENT "cjc --freestanding --target=${_cjcj_target_triple} -O2: cjcj-runtime rt_loader" VERBATIM)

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
            COMMENT "cjc --freestanding --target=${_cjcj_target_triple} -O2: cjcj-runtime rt_sync" VERBATIM)

        add_custom_command(
            OUTPUT "${_out}/librt_eh.a" "${_out}/rt_eh.cjo" "${_mod_out}/rt_eh.cjo" "${_stage_mod_out}/rt_eh.cjo"
            COMMAND ${_cjc} -p "${CJCJ_RUNTIME_DIR}/packages/rt_eh/src" --import-path "${_out}" --output-type=staticlib -o "${_out}/librt_eh.a"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_eh.cjo" "${_mod_out}/rt_eh.cjo"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_eh.cjo" "${_stage_mod_out}/rt_eh.cjo"
            WORKING_DIRECTORY "${_out}" DEPENDS ${_rt_eh_srcs} "${_out}/rt_loader.cjo" "${_out}/rt_obj.cjo" "${_out}/rt_mem.cjo" "${_out}/rt_sys.cjo" "${_out}/rt_asm.cjo"
            COMMENT "cjc --freestanding --target=${_cjcj_target_triple} -O2: cjcj-runtime rt_eh" VERBATIM)

        add_custom_command(
            OUTPUT "${_out}/librt_api.a" "${_out}/rt_api.cjo" "${_mod_out}/rt_api.cjo" "${_stage_mod_out}/rt_api.cjo"
            COMMAND ${_cjc} -p "${CJCJ_RUNTIME_DIR}/packages/rt_api/src" --import-path "${_out}" --output-type=staticlib -o "${_out}/librt_api.a"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_api.cjo" "${_mod_out}/rt_api.cjo"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_api.cjo" "${_stage_mod_out}/rt_api.cjo"
            WORKING_DIRECTORY "${_out}" DEPENDS ${_rt_api_srcs} "${_out}/rt_sched.cjo" "${_out}/rt_zgc.cjo" "${_out}/rt_obj.cjo" "${_out}/rt_mem.cjo" "${_out}/rt_sys.cjo" "${_out}/rt_asm.cjo"
            COMMENT "cjc --freestanding -O2: cjcj-runtime rt_api" VERBATIM)

        add_custom_command(
            OUTPUT "${_out}/librt_diag.a" "${_out}/rt_diag.cjo" "${_mod_out}/rt_diag.cjo" "${_stage_mod_out}/rt_diag.cjo"
            COMMAND ${_cjc} -p "${CJCJ_RUNTIME_DIR}/packages/rt_diag/src" --import-path "${_out}" --output-type=staticlib -o "${_out}/librt_diag.a"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_diag.cjo" "${_mod_out}/rt_diag.cjo"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_diag.cjo" "${_stage_mod_out}/rt_diag.cjo"
            WORKING_DIRECTORY "${_out}" DEPENDS ${_rt_diag_srcs} "${_out}/rt_sys.cjo" "${_out}/rt_mem.cjo"
            COMMENT "cjc --freestanding -O2: cjcj-runtime rt_diag" VERBATIM)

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
            "${_mod_out}/rt_api.cjo" "${_stage_mod_out}/rt_api.cjo"
            "${_mod_out}/rt_diag.cjo" "${_stage_mod_out}/rt_diag.cjo")

        add_custom_command(
            OUTPUT "${_out}/cjcj_selfhost_merged.o"
            COMMAND "${_cjcj_ld}" -r --gc-sections ${_ld_flags}
                --start-group
                "${_out}/librt_api.a" "${_out}/librt_eh.a" "${_out}/librt_sync.a"
                "${_out}/librt_zgc_cycle.a" "${_out}/librt_sched.a" "${_out}/librt_zgc.a"
                "${_out}/librt_loader.a" "${_out}/librt_obj.a" "${_out}/librt_mem.a"
                "${_out}/librt_sys.a" "${_out}/librt_asm.a" "${_out}/librt_diag.a"
                --end-group
                "${_rt_asm_o}" "${_out}/cjcj_abi_bridge.o"
                -o "${_out}/cjcj_selfhost_merged.o"
            COMMAND "${_cjcj_objcopy}" --strip-unneeded "--keep-global-symbols=${_keep_file}"
                "${_out}/cjcj_selfhost_merged.o"
            WORKING_DIRECTORY "${_out}"
            DEPENDS "${_out}/librt_api.a" "${_out}/librt_eh.a" "${_out}/librt_sync.a"
                    "${_out}/librt_zgc_cycle.a" "${_out}/librt_sched.a" "${_out}/librt_zgc.a"
                    "${_out}/librt_loader.a" "${_out}/librt_obj.a" "${_out}/librt_mem.a"
                    "${_out}/librt_sys.a" "${_out}/librt_asm.a" "${_out}/librt_diag.a"
                    "${_rt_asm_o}" "${_out}/cjcj_abi_bridge.o" "${_keep_file}" ${_all_cjos}
            COMMENT "Linking 12-package pure-Cangjie ABI runtime object (${_cjcj_target_arch}: cjcj_selfhost_merged.o)"
            VERBATIM)

    set(_objs "${_out}/cjcj_selfhost_merged.o")
    set_source_files_properties(${_objs} PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
    add_custom_target(cjcj-selfhost-objects DEPENDS ${_objs} ${_all_cjos})
    set(CJCJ_SELFHOST_OBJECTS ${_objs} PARENT_SCOPE)
    set(CJCJ_SELFHOST_MODULES_DIR "${_mod_out}" PARENT_SCOPE)
    set(CJCJ_SELFHOST_TARGET_ARCH_RESOLVED "${_cjcj_target_arch}" PARENT_SCOPE)
    message(STATUS "CJCJ_SELFHOST_RUNTIME=ON (Pure-Cangjie ABI, arch=${_cjcj_target_arch}, triple=${_cjcj_target_triple}): "
                   "cjc=${_cjc_path} ld=${_cjcj_ld} objcopy=${_cjcj_objcopy} cjcj-runtime=${CJCJ_RUNTIME_DIR}")
endfunction()

option(CJCJ_SELFHOST_CORE_API
    "Cut over Base/Common/OS/CangjieRuntimeApi/Log/leaf CompilerCalls to pure-Cangjie rt_api" ON)
if (NOT CJCJ_SELFHOST_RUNTIME)
    set(CJCJ_SELFHOST_CORE_API OFF CACHE BOOL
        "Cut over Base/Common/OS/CangjieRuntimeApi/Log/leaf CompilerCalls to pure-Cangjie rt_api" FORCE)
endif()

option(CJCJ_SELFHOST_MUTATOR_SIG
    "Cut over signal routing and mutator saferegion/suspension state to pure-Cangjie rt_api" ON)
if (NOT CJCJ_SELFHOST_RUNTIME)
    set(CJCJ_SELFHOST_MUTATOR_SIG OFF CACHE BOOL
        "Cut over signal routing and mutator saferegion/suspension state to pure-Cangjie rt_api" FORCE)
endif()

cjcj_selfhost_configure()
if (CJCJ_SELFHOST_RUNTIME)
    add_compile_definitions(CJCJ_SELFHOST_TYPEINFO_LEAF=1)
    add_compile_definitions(CJCJ_SELFHOST_LOADER_EH_LEAF=1)
    add_compile_definitions(CJCJ_SELFHOST_SYNC=1)
    if (CJCJ_SELFHOST_DIAG)
        add_compile_definitions(CJCJ_SELFHOST_DIAG=1)
    endif()
    if (CJCJ_SELFHOST_CORE_API)
        add_compile_definitions(CJCJ_SELFHOST_CORE_API=1)
    endif()
    if (CJCJ_SELFHOST_MUTATOR_SIG)
        add_compile_definitions(CJCJ_SELFHOST_MUTATOR_SIG=1)
    endif()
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
