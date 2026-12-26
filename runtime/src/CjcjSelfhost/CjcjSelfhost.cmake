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

# CJCJ_SELFHOST_SCHED: full pure-Cangjie M:N CJThread scheduler, netpoll,
# timer wheel, and POSIX signal stack cutover (`rt_sched` + `rt_sys` + `rt_asm`).
# Defaults to ON whenever CJCJ_SELFHOST_RUNTIME=ON on Linux x86_64/AArch64 and
# TSan is disabled; fail-closed if explicitly requested with TSan.
set(_cjcj_sched_req "")
get_property(_cjcj_sched_cache_type CACHE CJCJ_SELFHOST_SCHED PROPERTY TYPE)
get_property(_cjcj_sched_cache_help CACHE CJCJ_SELFHOST_SCHED PROPERTY HELPSTRING)
if (DEFINED CJCJ_SELFHOST_SCHED AND NOT _cjcj_sched_cache_type)
    set(_cjcj_sched_req "${CJCJ_SELFHOST_SCHED}")
elseif (_cjcj_sched_cache_type AND (_cjcj_sched_cache_help STREQUAL "No help, variable specified on the command line."
                                    OR NOT _CJCJ_SELFHOST_SCHED_AUTO_DEFAULTED))
    set(_cjcj_sched_req "$CACHE{CJCJ_SELFHOST_SCHED}")
elseif (DEFINED ENV{CJCJ_SELFHOST_SCHED} AND NOT "$ENV{CJCJ_SELFHOST_SCHED}" STREQUAL "")
    set(_cjcj_sched_req "$ENV{CJCJ_SELFHOST_SCHED}")
endif()
string(TOUPPER "${_cjcj_sched_req}" _cjcj_sched_req_upper)
if ("${_cjcj_sched_req_upper}" STREQUAL "" OR "${_cjcj_sched_req_upper}" STREQUAL "AUTO")
    set(_CJCJ_SELFHOST_SCHED_AUTO_DEFAULTED ON CACHE INTERNAL "CJCJ_SELFHOST_SCHED resolved automatically")
    if (CJCJ_SELFHOST_RUNTIME AND NOT (TSAN_SUPPORT_FLAG MATCHES 1))
        set(_cjcj_sched_bool ON)
    else()
        set(_cjcj_sched_bool OFF)
    endif()
    set(CJCJ_SELFHOST_SCHED "${_cjcj_sched_bool}" CACHE BOOL
        "Cut over CJThread scheduler, netpoll, timer and signal stack to pure-Cangjie rt_sched" FORCE)
else()
    set(_CJCJ_SELFHOST_SCHED_AUTO_DEFAULTED OFF CACHE INTERNAL "CJCJ_SELFHOST_SCHED explicitly set by caller")
    if (_cjcj_sched_req)
        if (NOT CJCJ_SELFHOST_RUNTIME)
            message(FATAL_ERROR "CJCJ_SELFHOST_SCHED=ON requires CJCJ_SELFHOST_RUNTIME=ON")
        endif()
        if (TSAN_SUPPORT_FLAG MATCHES 1)
            message(FATAL_ERROR "CJCJ_SELFHOST_SCHED=ON is unsupported with TSan; pass -DCJCJ_SELFHOST_SCHED=OFF")
        endif()
        set(_cjcj_sched_bool ON)
    else()
        set(_cjcj_sched_bool OFF)
    endif()
    set(CJCJ_SELFHOST_SCHED "${_cjcj_sched_bool}" CACHE BOOL
        "Cut over CJThread scheduler, netpoll, timer and signal stack to pure-Cangjie rt_sched" FORCE)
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

# CJCJ_SELFHOST_LOADER: provide `ObjectModel` metadata accessors from pure-Cangjie `rt_loader`
# (`object_model.cj`) and compile out the C++ bodies. Only meaningful with
# CJCJ_SELFHOST_RUNTIME=ON; OFF keeps the C++ bodies (A/B control arm).
option(CJCJ_SELFHOST_LOADER "Provide ObjectModel metadata accessors from pure-Cangjie rt_loader" ON)

# `<C++ member symbol>:<pure_cj_mangled_sym>`.
set(CJCJ_SELFHOST_RT_OBJECT_MODEL_BINDINGS
    "_ZN12MapleRuntime11PackageInfo11GetTypeInfoEPKc:_CN9rt_loader26omPackageGetTypeInfoByNameHmm"
    "_ZN12MapleRuntime11PackageInfo15GetTypeTemplateEPKc:_CN9rt_loader30omPackageGetTypeTemplateByNameHmm"
    "_ZN12MapleRuntime11PackageInfo11GetTypeInfoEj:_CN9rt_loader20omPackageGetTypeInfoHmj"
    "_ZN12MapleRuntime11PackageInfo19GetGlobalMethodInfoEj:_CN9rt_loader28omPackageGetGlobalMethodInfoHmj"
    "_ZN12MapleRuntime11PackageInfo18GetGlobalFieldInfoEj:_CN9rt_loader27omPackageGetGlobalFieldInfoHmj"
    "_ZN12MapleRuntime11ReflectInfo13SetFieldNamesEPNS_10FieldNamesE:_CN9rt_loader22omReflectSetFieldNamesHmm"
    "_ZN12MapleRuntime11ReflectInfo21SetInstanceMethodInfoEjPNS_10MethodInfoE:_CN9rt_loader30omReflectSetInstanceMethodInfoHmjm"
    "_ZN12MapleRuntime11ReflectInfo19SetStaticMethodInfoEjPNS_10MethodInfoE:_CN9rt_loader28omReflectSetStaticMethodInfoHmjm"
    "_ZNK12MapleRuntime11ReflectInfo12GetFieldNameEj:_CN9rt_loader21omReflectGetFieldNameHmj"
    "_ZN12MapleRuntime11ReflectInfo20GetInstanceFieldInfoEj:_CN9rt_loader29omReflectGetInstanceFieldInfoHmj"
    "_ZN12MapleRuntime11ReflectInfo18GetStaticFieldInfoEj:_CN9rt_loader27omReflectGetStaticFieldInfoHmj"
    "_ZNK12MapleRuntime11ReflectInfo21GetInstanceMethodInfoEj:_CN9rt_loader30omReflectGetInstanceMethodInfoHmj"
    "_ZN12MapleRuntime11ReflectInfo19GetStaticMethodInfoEj:_CN9rt_loader28omReflectGetStaticMethodInfoHmj"
    "_ZNK12MapleRuntime11ReflectInfo17GetReflectVersionEv:_CN9rt_loader26omReflectGetReflectVersionHm"
    "_ZNK12MapleRuntime8EnumInfo17GetReflectVersionEv:_CN9rt_loader23omEnumGetReflectVersionHm"
    "_ZNK12MapleRuntime8EnumInfo21GetInstanceMethodInfoEj:_CN9rt_loader27omEnumGetInstanceMethodInfoHmj"
    "_ZN12MapleRuntime8EnumInfo19GetStaticMethodInfoEj:_CN9rt_loader25omEnumGetStaticMethodInfoHmj"
    "_ZN12MapleRuntime8EnumInfo21SetInstanceMethodInfoEjPNS_10MethodInfoE:_CN9rt_loader27omEnumSetInstanceMethodInfoHmjm"
    "_ZN12MapleRuntime8EnumInfo19SetStaticMethodInfoEjPNS_10MethodInfoE:_CN9rt_loader25omEnumSetStaticMethodInfoHmjm"
    "_ZN12MapleRuntime13EnumDebugInfo12SetEnumCtorsEPv:_CN9rt_loader23omEnumDebugSetEnumCtorsHmm"
    "_ZNK12MapleRuntime12TypeTemplate15ReflectIsEnableEv:_CN9rt_loader25omTemplateReflectIsEnableHm"
    "_ZNK12MapleRuntime12TypeTemplate10IsEnumCtorEv:_CN9rt_loader20omTemplateIsEnumCtorHm"
    "_ZNK12MapleRuntime8TypeInfo14GetReflectInfoEv:_CN9rt_loader20omTypeGetReflectInfoHm"
    "_ZNK12MapleRuntime8TypeInfo15ReflectIsEnableEv:_CN9rt_loader21omTypeReflectIsEnableHm"
    "_ZNK12MapleRuntime8TypeInfo20GetReflectionVersionEv:_CN9rt_loader26omTypeGetReflectionVersionHm"
    "_ZNK12MapleRuntime8TypeInfo11GetModifierEv:_CN9rt_loader17omTypeGetModifierHm"
    "_ZN12MapleRuntime8TypeInfo18SetFlagHasRefFieldEv:_CN9rt_loader24omTypeSetFlagHasRefFieldHm"
    "_ZNK12MapleRuntime8TypeInfo10IsEnumCtorEv:_CN9rt_loader16omTypeIsEnumCtorHm"
    "_ZNK12MapleRuntime8TypeInfo17GetFinalizeMethodEv:_CN9rt_loader23omTypeGetFinalizeMethodHm"
    "_ZN12MapleRuntime8TypeInfo26GetNumOfInstanceFieldInfosEv:_CN9rt_loader32omTypeGetNumOfInstanceFieldInfosHm"
    "_ZN12MapleRuntime8TypeInfo24GetNumOfStaticFieldInfosEv:_CN9rt_loader30omTypeGetNumOfStaticFieldInfosHm"
    "_ZN12MapleRuntime8TypeInfo27GetNumOfInstanceMethodInfosEv:_CN9rt_loader33omTypeGetNumOfInstanceMethodInfosHm"
    "_ZN12MapleRuntime8TypeInfo25GetNumOfStaticMethodInfosEv:_CN9rt_loader31omTypeGetNumOfStaticMethodInfosHm"
    "_ZN12MapleRuntime8TypeInfo20GetInstanceFieldInfoEj:_CN9rt_loader26omTypeGetInstanceFieldInfoHmj"
    "_ZN12MapleRuntime8TypeInfo18GetStaticFieldInfoEj:_CN9rt_loader24omTypeGetStaticFieldInfoHmj"
    "_ZN12MapleRuntime8TypeInfo21GetInstanceMethodInfoEj:_CN9rt_loader27omTypeGetInstanceMethodInfoHmj"
    "_ZN12MapleRuntime8TypeInfo19GetStaticMethodInfoEj:_CN9rt_loader25omTypeGetStaticMethodInfoHmj"
    "_ZNK12MapleRuntime17InstanceFieldInfo11GetModifierEv:_CN9rt_loader26omInstanceFieldGetModifierHm"
    "_ZN12MapleRuntime10MethodInfo13GetEntryPointEv:_CN9rt_loader21omMethodGetEntryPointHm"
    "_ZN12MapleRuntime10MethodInfo7HasSRetEv:_CN9rt_loader15omMethodHasSRetHm"
    "_ZN12MapleRuntime10MethodInfo13SetMethodNameEPKc:_CN9rt_loader21omMethodSetMethodNameHmm"
    "_ZN12MapleRuntime10MethodInfo23SetActualParameterInfosEm:_CN9rt_loader31omMethodSetActualParameterInfosHmm"
    "_ZN12MapleRuntime10MethodInfo24SetGenericParameterInfosEm:_CN9rt_loader32omMethodSetGenericParameterInfosHmm"
    "_ZN12MapleRuntime10MethodInfo23GetGenericParameterInfoEj:_CN9rt_loader31omMethodGetGenericParameterInfoHmj"
    "_ZN12MapleRuntime13ParameterInfo7SetNameEPKc:_CN9rt_loader18omParameterSetNameHmm")

# TypeInfo lookup leaves are called by ON-only C++ adapters. Keep these pure
# symbols live without exporting a zero-byte member alias; generic callback
# records still use the native slow resolver.
set(CJCJ_SELFHOST_RT_OBJECT_MODEL_PURE_EXPORTS
    _CN9rt_loader23loaderTypeInfoIsSubTypeHmm
    _CN9rt_loader23loaderTypeInfoGetMTableHmm
    _CN9rt_loader30loaderTypeInfoGetMethodOuterTIHmmm
    _CN9rt_loader33loaderTypeInfoGetMTableAndOuterTIHmmmm)

# CJCJ_SELFHOST_LOADER also covers `rt_loader/src/extension_meta.cj`: enum shape predicates, extension
# type-argument selection, loader table walking, version stability and generic instantiation names.
set(CJCJ_SELFHOST_RT_LOADER_FULL_BINDINGS
    "_ZN12MapleRuntime8TypeInfo19IsOptionLikeRefEnumEv:_CN9rt_loader25omTypeIsOptionLikeRefEnumHm"
    "_ZN12MapleRuntime8TypeInfo15IsZeroSizedEnumEv:_CN9rt_loader21omTypeIsZeroSizedEnumHm"
    "_ZN12MapleRuntime8TypeInfo16SetEnumDebugInfoEPNS_13EnumDebugInfoE:_CN9rt_loader22omTypeSetEnumDebugInfoHmm"
    "_ZN12MapleRuntime17CjSemanticVersion17IsUnstableVersionERNS_19SemanticVersionInfoE:_CN9rt_loader16semverIsUnstableHmm")

# `extension_meta.cj` functions the remaining C++ code calls by their Cangjie name.
set(CJCJ_SELFHOST_RT_LOADER_FULL_LEAVES
    _CN9rt_loader14extGenericArgsHmm
    _CN9rt_loader18extSameRootPackageHmm
    _CN9rt_loader15pkgIsSubPackageHmm
    _CN9rt_loader14extRelativeRefHm
    _CN9rt_loader11typeExtNextHmm
    _CN9rt_loader11tiNameBuildHmjmm)

# CJCJ_SELFHOST_LOADER also covers `rt_loader/src/type_layout.cj` and `cj_file_access.cj`: size, field layout, GC
# bitmap, generic key and metadata copies of runtime-created types, and the `CJFile` table accessors.
set(CJCJ_SELFHOST_RT_LOADER_LAYOUT_BINDINGS
    "_ZN12MapleRuntime6CJFile18GetPackageInfoBaseEv:_CN9rt_loader21cjFilePackageInfoBaseHm"
    "_ZN12MapleRuntime6CJFile23GetPackageInfoTotalSizeEv:_CN9rt_loader21cjFilePackageInfoSizeHm"
    "_ZN12MapleRuntime6CJFile20GetExtensionDataBaseEv:_CN9rt_loader23cjFileExtensionDataBaseHm"
    "_ZN12MapleRuntime6CJFile20GetExtensionDataSizeEv:_CN9rt_loader23cjFileExtensionDataSizeHm"
    "_ZN12MapleRuntime6CJFile26GetInnerTypeExtensionsBaseEv:_CN9rt_loader29cjFileInnerTypeExtensionsBaseHm"
    "_ZN12MapleRuntime6CJFile26GetInnerTypeExtensionsSizeEv:_CN9rt_loader29cjFileInnerTypeExtensionsSizeHm"
    "_ZN12MapleRuntime6CJFile26GetOuterTypeExtensionsBaseEv:_CN9rt_loader29cjFileOuterTypeExtensionsBaseHm"
    "_ZN12MapleRuntime6CJFile26GetOuterTypeExtensionsSizeEv:_CN9rt_loader29cjFileOuterTypeExtensionsSizeHm"
    "_ZN12MapleRuntime6CJFile15GetStaticGIBaseEv:_CN9rt_loader18cjFileStaticGIBaseHm"
    "_ZN12MapleRuntime6CJFile15GetStaticGISizeEv:_CN9rt_loader18cjFileStaticGISizeHm"
    "_ZN12MapleRuntime6CJFile15GetTypeInfoBaseEv:_CN9rt_loader18cjFileTypeInfoBaseHm"
    "_ZN12MapleRuntime6CJFile20GetTypeInfoTotalSizeEv:_CN9rt_loader18cjFileTypeInfoSizeHm"
    "_ZN12MapleRuntime6CJFile14GetTypeExtBaseEv:_CN9rt_loader17cjFileTypeExtBaseHm"
    "_ZN12MapleRuntime6CJFile19GetTypeExtTotalSizeEv:_CN9rt_loader17cjFileTypeExtSizeHm"
    "_ZN12MapleRuntime15TypeInfoManager20CopyLayoutExceptUUIDEPNS_8TypeInfoES2_:_CN9rt_loader22tiCopyLayoutExceptUuidHmmm")

# `type_layout.cj` and `cj_file_access.cj` functions the remaining C++ code calls by their Cangjie name.
set(CJCJ_SELFHOST_RT_LOADER_LAYOUT_LEAVES
    _CN9rt_loader10tiTypeSizeHm
    _CN9rt_loader11tiLayoutAddHmmjm
    _CN9rt_loader12tiLayoutArgsHmmjm
    _CN9rt_loader14tiLayoutFinishHmmj
    _CN9rt_loader12tiGcTibSlotsHm
    _CN9rt_loader12tiGcTibBuildHmm
    _CN9rt_loader9tiKeyHashHjmj
    _CN9rt_loader13tiKeyIdsEqualHmmj
    _CN9rt_loader16tiMethodInfoCopyHmmm
    _CN9rt_loader20tiParameterInfosCopyHmmm
    _CN9rt_loader21cjFileGlobalInitCountHm
    _CN9rt_loader20cjFileGlobalInitCopyHmm
    _CN9rt_loader17cjFileMergeConfigHjjjj)

# CJCJ_SELFHOST_LOADER also covers `rt_loader/src/field_info.cj`: field kinds, offsets and box sizes of `FieldInfo.cpp`, value
# record and receiver layout of `MethodInfo.cpp` and object header publication of `MObject.cpp`. `MFunc.cpp` and `PackageInfo.cpp` are not compiled at all.
set(CJCJ_SELFHOST_RT_LOADER_OBJMODEL_BINDINGS
    "_ZN12MapleRuntime10MethodInfo15ValueRecordSizeEPNS_8TypeInfoE:_CN9rt_loader17miValueRecordSizeHm"
    "_ZN12MapleRuntime17ScopedAllocBuffer20ValueRecordFootprintEm:_CN9rt_loader22miValueRecordFootprintHm")

# `field_info.cj` functions the remaining C++ code calls by their Cangjie name.
set(CJCJ_SELFHOST_RT_LOADER_OBJMODEL_LEAVES
    _CN9rt_loader13fiFieldOffsetHmm
    _CN9rt_loader11fiFieldTypeHmm
    _CN9rt_loader11fiValueKindHm
    _CN9rt_loader9fiBoxSizeHm
    _CN9rt_loader15fiArgFieldIndexHmm
    _CN9rt_loader19miArrayViewInBoundsHmmm
    _CN9rt_loader19miKnownEnumReceiverHmj
    _CN9rt_loader21miPassesValueReceiverHmj
    _CN9rt_loader14omTypeIsObjectHm
    _CN9rt_loader12omObjectInitHmm)

# CJCJ_SELFHOST_LOADER_ELF: provide the generic `TypeInfo` interning fast map, the `TypeInfo` residence
# ranges and the `CJFile` metadata section parsing from pure-Cangjie `rt_loader`
# (`type_info_fast_map.cj`, `cj_file_header.cj`) and compile out the C++ bodies. Only meaningful with
# CJCJ_SELFHOST_RUNTIME=ON; OFF keeps the C++ bodies (A/B control arm).
option(CJCJ_SELFHOST_LOADER_ELF "Provide CJFile metadata parsing and the generic TypeInfo fast map from pure-Cangjie rt_loader" ON)

# `<C++ member symbol>:<pure_cj_mangled_sym>`.
set(CJCJ_SELFHOST_RT_LOADER_ELF_BINDINGS
    "_ZN12MapleRuntime15TypeInfoManager20GenericTiDescFastMap17NormalizeCapacityEm:_CN9rt_loader26tiFastMapNormalizeCapacityHm"
    "_ZN12MapleRuntime15TypeInfoManager20GenericTiDescFastMap11ComputeHashEPNS_12TypeTemplateEjPPNS_8TypeInfoE:_CN9rt_loader20tiFastMapComputeHashHmjm"
    "_ZNK12MapleRuntime15TypeInfoManager20GenericTiDescFastMap5Entry7MatchesEmPNS_12TypeTemplateEjPPNS_8TypeInfoE:_CN9rt_loader21tiFastMapEntryMatchesHmmmjm"
    "_ZN12MapleRuntime15TypeInfoManager20GenericTiDescFastMap11FindInTableEPNS1_5TableEmPNS_12TypeTemplateEjPPNS_8TypeInfoE:_CN9rt_loader20tiFastMapFindInTableHmmmjm"
    "_ZN12MapleRuntime15TypeInfoManager20GenericTiDescFastMap15InsertIntoTableEPNS1_5TableEPNS1_5EntryE:_CN9rt_loader24tiFastMapInsertIntoTableHmm"
    "_ZNK12MapleRuntime15TypeInfoManager20GenericTiDescFastMap3GetEPNS_12TypeTemplateEjPPNS_8TypeInfoERm:_CN9rt_loader12tiFastMapGetHmmjmm")

# `rt_loader` functions the remaining C++ code calls by their Cangjie name.
set(CJCJ_SELFHOST_RT_LOADER_ELF_LEAVES
    _CN9rt_loader13tiRangesBuildHmmm
    _CN9rt_loader14cjFileMetaLoadHmm
    _CN9rt_loader24cjFileRecordMetaSectionsHmm
    _CN9rt_loader25cjFileMetaSectionsContainHmmm)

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

# C symbol -> `sync_store.cj` / `sync_thread.cj` entry. Together with the list
# above these replace Sync.cpp, which CJCJ_SELFHOST_SCHED=ON does not compile.
set(CJCJ_SELFHOST_RT_SYNC_SCHED_BINDINGS
    "CJCJ_SyncRetireDead:_CN7rt_sync18syncLiveRetireDeadHv"
    "MRT_SetCJThreadName:_CN7rt_sync21syncLiveSetThreadNameHmmm"
    "CJ_MRT_SetCJThreadName:_CN7rt_sync21syncLiveSetThreadNameHmmm"
    "MRT_GetCJThreadId:_CN7rt_sync19syncLiveGetThreadIdHm"
    "CJ_MRT_GetCJThreadId:_CN7rt_sync19syncLiveGetThreadIdHm"
    "MRT_GetCJThreadState:_CN7rt_sync22syncLiveGetThreadStateHm"
    "CJ_MRT_GetCJThreadState:_CN7rt_sync22syncLiveGetThreadStateHm"
    "MRT_GetCurrentCJThread:_CN7rt_sync21syncLiveCurrentThreadHv"
    "CJ_MRT_GetCurrentCJThread:_CN7rt_sync21syncLiveCurrentThreadHv"
    "MRT_ThreadWait:_CN7rt_sync18syncLiveThreadWaitHv"
    "MRT_ThreadResumeAndWait:_CN7rt_sync27syncLiveThreadResumeAndWaitHm"
    "MRT_ThreadReady:_CN7rt_sync19syncLiveThreadReadyHm")

# Zero-byte ELF --defsym bindings for pure-Cangjie M:N CJThread scheduler,
# netpoll, timer wheel, waitqueue/sema, and POSIX signal stack (`rt_sched` + `rt_asm`).
# Active when CJCJ_SELFHOST_SCHED=ON (replaces libcangjie-thread.a, CjTimer.cpp, SignalStack.cpp).
set(CJCJ_SELFHOST_RT_SCHED_LIVE_BINDINGS
    # Exported ABI globals (exact C++ sizes & offsets)
    "CJ_GScheduleManager:_CN8rt_sched17g_schedManagerAbiE"
    "CJ_GGetTlsFunc:_CN8rt_sched12g_getTlsFuncE"
    "CJ_GPageSize:_CN8rt_sched10g_pageSizeE"
    "CJ_GCJThreadStackReservedSize:_CN8rt_sched27g_cjthreadStackReservedSizeE"
    "CJ_GCJThreadKeys:_CN8rt_sched17g_cjthreadKeysAbiE"
    "CJ_GLogFunc:_CN8rt_sched9g_logFuncE"
    "CJ_GLogEnable:_CN8rt_sched11g_logEnableE"
    "CJ_GLogLevel:_CN8rt_sched10g_logLevelE"
    "CJ_GTryExit:_CN8rt_sched13g_tryExitFlagE"
    "CJ_GRandSeed:_CN8rt_sched10g_randSeedE"
    # Internal bridge helpers for CJThreadModel.cpp & SignalManager.cpp
    "CJCJ_SchedLiveSetActive:_CN8rt_sched18schedLiveSetActiveHm"
    "CJCJ_SchedAttrInitWithParams:_CN8rt_sched35schedLiveScheduleAttrInitWithParamsHmmmjbb"
    "CJCJ_SchedGetMutatorOf:_CN8rt_sched29schedLiveCJThreadGetMutatorOfHm"
    "CJCJ_SchedSetMutatorOf:_CN8rt_sched29schedLiveCJThreadSetMutatorOfHmm"
    "CJCJ_SchedGetParkedMutator:_CN8rt_sched33schedLiveCJThreadGetParkedMutatorHm"
    "CJCJ_SchedSetParkedMutator:_CN8rt_sched33schedLiveCJThreadSetParkedMutatorHmm"
    "CJCJ_SchedIsDefaultSchedule:_CN8rt_sched34schedLiveCJThreadIsDefaultScheduleHm"
    "CJCJ_SchedGetCreatorFrame:_CN8rt_sched32schedLiveCJThreadGetCreatorFrameHm"
    "CJCJ_SchedCarrierWakeIfNotSearching:_CN8rt_sched34schedLiveCarrierWakeIfNotSearchingHm"
    "CJCJ_SchedProcClaimNextForTail:_CN8rt_sched29schedLiveProcClaimNextForTailHmm"
    "CJCJ_SchedAwaitingFirst:_CN8rt_sched30schedLiveCJThreadAwaitingFirstHm"
    "CJCJ_SchedProcRestoreNextAfterTail:_CN8rt_sched33schedLiveProcRestoreNextAfterTailHmm"
    "CJCJ_SignalStartDispatcher:_CN8rt_sched30schedLiveSignalStartDispatcherHv"
    "CJCJ_SignalStopDispatcher:_CN8rt_sched29schedLiveSignalStopDispatcherHv"
    "CJCJ_SignalMarkSig:_CN8rt_sched22schedLiveSignalMarkSigHi"
    "CJCJ_SignalAddHandler:_CN8rt_sched25schedLiveSignalAddHandlerHim"
    "CJCJ_SignalRemoveHandler:_CN8rt_sched28schedLiveSignalRemoveHandlerHim"
    # POSIX signal interposition
    "sigaction:_CN8rt_sched18schedLiveSigactionHimm"
    "signal:_CN8rt_sched15schedLiveSignalHim"
    "sigprocmask:_CN8rt_sched20schedLiveSigprocmaskHimm"
    # rt_asm context switch & trampoline entries
    "CJ_CJThreadMcall:CJThreadMcall"
    "CJ_CJThreadMcallNosave:CJThreadMcallNosave"
    "CJ_CJThreadExecute:CJThreadExecute"
    "CJ_CJThreadContextInit:CJThreadContextInit"
    "CJ_CJThreadContextGet:CJThreadContextGet"
    "CJ_CJThreadContextSet:CJThreadContextSet"
    # Schedule lifecycle & queries
    "CJ_ScheduleAttrInit:_CN8rt_sched25schedLiveScheduleAttrInitHm"
    "CJ_ScheduleNew:_CN8rt_sched20schedLiveScheduleNewHim"
    "CJ_ScheduleStart:_CN8rt_sched22schedLiveScheduleStartHv"
    "CJ_ScheduleStartNoWait:_CN8rt_sched28schedLiveScheduleStartNoWaitHm"
    "CJ_ScheduleStop:_CN8rt_sched21schedLiveScheduleStopHm"
    "CJ_ScheduleStopOutside:_CN8rt_sched28schedLiveScheduleStopOutsideHm"
    "CJ_ScheduleSuspend:_CN8rt_sched24schedLiveScheduleSuspendHv"
    "CJ_ScheduleResume:_CN8rt_sched23schedLiveScheduleResumeHv"
    "CJ_ScheduleGetType:_CN8rt_sched24schedLiveScheduleGetTypeHm"
    "CJ_ScheduleGetProcessorNum:_CN8rt_sched32schedLiveScheduleGetProcessorNumHv"
    "CJ_ScheduleSetToCurrentThread:_CN8rt_sched35schedLiveScheduleSetToCurrentThreadHm"
    "CJ_ScheduleNonDefaultFree:_CN8rt_sched31schedLiveScheduleNonDefaultFreeHm"
    "CJ_ScheduleAnyCJThreadOrTimer:_CN8rt_sched35schedLiveScheduleAnyCJThreadOrTimerHv"
    "CJ_ScheduleCJThreadCountPublic:_CN8rt_sched36schedLiveScheduleCJThreadCountPublicHi"
    "CJ_ScheduleRunningOSThreadCount:_CN8rt_sched37schedLiveScheduleRunningOSThreadCountHv"
    "CJ_ScheduleGlobalWrite:_CN8rt_sched28schedLiveScheduleGlobalWriteHmj"
    "CJ_ScheduleNetpollInit:_CN8rt_sched28schedLiveScheduleNetpollInitHv"
    "CJ_ScheduleGetTlsHookRegister:_CN8rt_sched27schedLiveGetTlsHookRegisterHm"
    "CJ_ScheduleExitMode:_CN8rt_sched25schedLiveScheduleExitModeHm"
    "CJ_ScheduleAllCJThreadVisit:_CN8rt_sched33schedLiveScheduleAllCJThreadVisitHmm"
    "CJ_ScheduleRecursiveLockCreate:_CN8rt_sched36schedLiveScheduleRecursiveLockCreateHm"
    "CJ_ScheduleTraceEvent:_CN8rt_sched27schedLiveScheduleTraceEventHjimi"
    "CJ_ScheduleStartTrace:_CN8rt_sched19schedLiveStartTraceHt"
    "CJ_ScheduleStopTrace:_CN8rt_sched18schedLiveStopTraceHv"
    "CJ_ScheduleDumpTrace:_CN8rt_sched18schedLiveDumpTraceHm"
    "CJ_SetSchedulerState:_CN8rt_sched26schedLiveSetSchedulerStateHi"
    "CJ_GetCJThreadScheduler:_CN8rt_sched29schedLiveGetCJThreadSchedulerHv"
    "CJ_RebindCJThread:_CN8rt_sched23schedLiveRebindCJThreadHm"
    "CJForeignThreadExit:_CN8rt_sched28schedLiveCJForeignThreadExitHm"
    "RunResolveCycle:_CN8rt_sched24schedLiveRunResolveCycleHm"
    # Processor & hooks
    "CJ_ProcessorWake:_CN8rt_sched22schedLiveProcessorWakeHmm"
    "CJ_ProcessorLocalWrite:_CN8rt_sched28schedLiveProcessorLocalWriteHmb"
    "CJ_ProcessorCanSpin:_CN8rt_sched16schedLiveCanSpinHv"
    "CJ_ProcessorSchedule:_CN8rt_sched26schedLiveProcessorScheduleHv"
    "CJ_CJThreadSchdHookRegister:_CN8rt_sched25schedLiveSchdHookRegisterHmj"
    "CJ_CJThreadDestructorHookRegister:_CN8rt_sched31schedLiveDestructorHookRegisterHm"
    "CJ_CJThreadGetMutatorStatusHookRegister:_CN8rt_sched34schedLiveMutatorStatusHookRegisterHm"
    "CJ_LogRegister:_CN8rt_sched20schedLiveLogRegisterHmbi"
    "CJ_LogInfoWritable:_CN8rt_sched24schedLiveLogInfoWritableHv"
    "CJ_LogWrite:_CN8rt_sched17schedLiveLogWriteHijmtm"
    "RegisterEventHandlerCallbacks:_CN8rt_sched29schedLiveRegisterEventHandlerHmm"
    "CJRegisterStackInfoCallbacks:_CN8rt_sched26schedLiveRegisterStackInfoHm"
    "CJRegisterArkVMInRuntime:_CN8rt_sched22schedLiveRegisterArkVMHm"
    # CJThread lifecycle, attributes, state, roots, preemption, OS bind
    "CJ_CJThreadAttrInit:_CN8rt_sched25schedLiveCJThreadAttrInitHm"
    "CJ_CJThreadAttrNameSet:_CN8rt_sched28schedLiveCJThreadAttrNameSetHmm"
    "CJ_CJThreadAttrStackSizeSet:_CN8rt_sched33schedLiveCJThreadAttrStackSizeSetHmj"
    "CJ_CJThreadAttrCJFromCSet:_CN8rt_sched31schedLiveCJThreadAttrCjFromCSetHmb"
    "CJ_CJThreadAttrSpecificSet:_CN8rt_sched32schedLiveCJThreadAttrSpecificSetHmjm"
    "CJ_CJThreadNew:_CN8rt_sched20schedLiveCJThreadNewHmmmmjjm"
    "CJ_CJThreadNewToSchedule:_CN8rt_sched20schedLiveCJThreadNewHmmmmjjm"
    "CJ_CJThreadNewToDefault:_CN8rt_sched29schedLiveCJThreadNewToDefaultHmmmj"
    "CJThreadNewWithCreator:_CN8rt_sched31schedLiveCJThreadNewWithCreatorHmmmmjjmm"
    "CJ_CJThreadPark:_CN8rt_sched21schedLiveCJThreadParkHmjm"
    "CJ_CJThreadReady:_CN8rt_sched22schedLiveCJThreadReadyHm"
    "CJ_CJThreadResched:_CN8rt_sched16schedLiveReschedHv"
    "CJThreadTryResched:_CN8rt_sched19schedLiveTryReschedHv"
    "CJ_CJThreadPreemptResched:_CN8rt_sched23schedLivePreemptReschedHv"
    "CJ_CJThreadPreemptOffCntAdd:_CN8rt_sched22schedLivePreemptOffAddHv"
    "CJ_CJThreadPreemptOffCntSub:_CN8rt_sched22schedLivePreemptOffSubHv"
    "CJ_CJThreadAddBatch:_CN8rt_sched25schedLiveCJThreadAddBatchHmj"
    "CJ_CJThreadWait:_CN8rt_sched21schedLiveCJThreadWaitHv"
    "CJ_CJThreadResumeAndWait:_CN8rt_sched30schedLiveCJThreadResumeAndWaitHm"
    "CJ_CJThreadId:_CN8rt_sched17schedLiveThreadIdHv"
    "CJ_CJThreadGetId:_CN8rt_sched22schedLiveCJThreadGetIdHm"
    "CJ_CJThreadGetHandle:_CN8rt_sched26schedLiveCJThreadGetHandleHv"
    "CJ_CJThreadGetArg:_CN8rt_sched23schedLiveCJThreadGetArgHv"
    "CJ_CJThreadGetMutator:_CN8rt_sched27schedLiveCJThreadGetMutatorHv"
    "CJ_CJThreadSetMutator:_CN8rt_sched27schedLiveCJThreadSetMutatorHm"
    "CJ_CJThreadSetName:_CN8rt_sched24schedLiveCJThreadSetNameHmmm"
    "CJThreadGetName:_CN8rt_sched24schedLiveCJThreadGetNameHm"
    "CJThreadGetState:_CN8rt_sched25schedLiveCJThreadGetStateHm"
    "CJThreadSetState:_CN8rt_sched25schedLiveCJThreadSetStateHmi"
    "CJThreadHasLiveMutator:_CN8rt_sched31schedLiveCJThreadHasLiveMutatorHv"
    "CJThreadRootsAreArmed:_CN8rt_sched30schedLiveCJThreadRootsAreArmedHmm"
    "CJThreadVisitRoots:_CN8rt_sched27schedLiveCJThreadVisitRootsHmmm"
    "CJ_BindOSThread:_CN8rt_sched21schedLiveBindOSThreadHv"
    "CJ_UnbindOSThread:_CN8rt_sched23schedLiveUnbindOSThreadHv"
    # Semi-coroutine (Lua-style CJThread) APIs
    "CJ_CJThreadCreate:_CN8rt_sched18schedLiveLuaCreateHmmm"
    "CJ_CJThreadResume:_CN8rt_sched18schedLiveLuaResumeHm"
    "CJ_CJThreadYield:_CN8rt_sched17schedLiveLuaYieldHv"
    "CJ_CJThreadStateGet:_CN8rt_sched20schedLiveLuaStateGetHm"
    "CJ_CJThreadResultGet:_CN8rt_sched21schedLiveLuaResultGetHm"
    "CJ_CJThreadDestroy:_CN8rt_sched19schedLiveLuaDestroyHm"
    # Exclusive CJThread APIs
    "ExclusiveCJThreadNew:_CN8rt_sched29schedLiveExclusiveCJThreadNewHmmjm"
    "IsExclusiveCJThread:_CN8rt_sched28schedLiveIsExclusiveCJThreadHm"
    "ExclusiveGetThreadContext:_CN8rt_sched34schedLiveExclusiveGetThreadContextHmm"
    "ExclusiveExecutor:_CN8rt_sched26schedLiveExclusiveExecutorHm"
    "ExclusiveRestore:_CN8rt_sched25schedLiveExclusiveRestoreHmmm"
    # Stack grow, shrink & guard APIs
    "CJThreadTryStackGrow:_CN8rt_sched21schedLiveTryStackGrowHmm"
    "CJ_CJThreadStackGrow:_CN8rt_sched18schedLiveStackGrowHm"
    "CJThreadHasStableStack:_CN8rt_sched23schedLiveHasStableStackHv"
    "CJ_CJThreadStackGuardExpand:_CN8rt_sched25schedLiveStackGuardExpandHv"
    "CJ_CJThreadStackGuardRecover:_CN8rt_sched26schedLiveStackGuardRecoverHv"
    "CJ_CJThreadStackGuardGet:_CN8rt_sched22schedLiveStackGuardGetHv"
    "CJ_CJThreadIsStackGuardAddress:_CN8rt_sched28schedLiveIsStackGuardAddressHm"
    "CJ_CJThreadStackReversedSet:_CN8rt_sched25schedLiveStackReversedSetHm"
    "CJ_CJThreadStackReversedGet:_CN8rt_sched25schedLiveStackReversedGetHv"
    "CJ_CJThreadStackAddrGet:_CN8rt_sched21schedLiveStackAddrGetHv"
    "CJ_CJThreadStackAddrGetByCJThrd:_CN8rt_sched29schedLiveStackAddrGetByCJThrdHm"
    "CJ_CJThreadStackBaseAddrGet:_CN8rt_sched25schedLiveStackBaseAddrGetHv"
    "CJ_CJThreadStackBaseAddrGetByCJThrd:_CN8rt_sched33schedLiveStackBaseAddrGetByCJThrdHm"
    "CJ_CJThreadStackSizeGet:_CN8rt_sched21schedLiveStackSizeGetHv"
    "CJ_CJThreadStackSizeGetByCJThrd:_CN8rt_sched29schedLiveStackSizeGetByCJThrdHm"
    "CJThreadStackSizeForLow:_CN8rt_sched24schedLiveStackSizeForLowHmmmmm"
    "CJ_CJThreadSetStackGrow:_CN8rt_sched21schedLiveSetStackGrowHb"
    "CJ_CJThreadOldStackFree:_CN8rt_sched21schedLiveOldStackFreeHmm"
    "CJ_CJThreadStackAdjust:_CN8rt_sched20schedLiveStackAdjustHmmmm"
    # CJThreadKey TLS APIs
    "CJ_CJThreadKeyCreateInner:_CN8rt_sched18schedLiveKeyCreateHmm"
    "CJ_CJThreadSetSpecificInner:_CN8rt_sched20schedLiveSetSpecificHjm"
    "CJ_CJThreadGetSpecificInner:_CN8rt_sched20schedLiveGetSpecificHj"
    # Waitqueue & Sema
    "CJ_WaitqueueNew:_CN8rt_sched21schedLiveWaitqueueNewHm"
    "CJ_WaitqueueDelete:_CN8rt_sched24schedLiveWaitqueueDeleteHm"
    "CJ_WaitqueueGetWaitNum:_CN8rt_sched28schedLiveWaitqueueGetWaitNumHm"
    "CJ_WaitqueuePark:_CN8rt_sched22schedLiveWaitqueueParkHmlmmb"
    "CJ_WaitqueueWakeOne:_CN8rt_sched25schedLiveWaitqueueWakeOneHmmm"
    "CJ_WaitqueueWakeAll:_CN8rt_sched25schedLiveWaitqueueWakeAllHmmm"
    "CJ_SemaNew:_CN8rt_sched16schedLiveSemaNewHmj"
    "CJ_SemaTryAcquire:_CN8rt_sched23schedLiveSemaTryAcquireHm"
    "CJ_SemaAcquire:_CN8rt_sched20schedLiveSemaAcquireHmb"
    "CJ_SemaRelease:_CN8rt_sched20schedLiveSemaReleaseHm"
    "CJ_SemaDelete:_CN8rt_sched19schedLiveSemaDeleteHm"
    "CJ_SemaGetValue:_CN8rt_sched21schedLiveSemaGetValueHmm"
    # Syscall Enter/Exit & TaskResultWait
    "CJ_SyscallEnter:_CN8rt_sched21schedLiveSyscallEnterHv"
    "CJ_SyscallExit:_CN8rt_sched20schedLiveSyscallExitHv"
    "CJ_WakeIdleProcessorBeforeBlock:_CN8rt_sched28schedLiveWakeIdleBeforeBlockHv"
    "EnterTaskResultWait:_CN8rt_sched28schedLiveEnterTaskResultWaitHv"
    "ExitTaskResultWait:_CN8rt_sched27schedLiveExitTaskResultWaitHv"
    # Netpoll & Schdpoll & SchdfdManager (std.net ABI)
    "CJ_NetpollCreate:_CN8rt_sched22schedLiveNetpollCreateHv"
    "CJ_NetpollExit:_CN8rt_sched20schedLiveNetpollExitHm"
    "CJ_NetpollAdd:_CN8rt_sched19schedLiveNetpollAddHmimj"
    "CJ_NetpollDel:_CN8rt_sched19schedLiveNetpollDelHmi"
    "CJ_NetpollWait:_CN8rt_sched20schedLiveNetpollWaitHmmii"
    "CJ_SchdpollInit:_CN8rt_sched21schedLiveSchdpollInitHv"
    "CJ_SchdpollAdd:_CN8rt_sched20schedLiveSchdpollAddHi"
    "CJ_SchdpollDel:_CN8rt_sched20schedLiveSchdpollDelHmimi"
    "CJ_SchdpollWait:_CN8rt_sched21schedLiveSchdpollWaitHmi"
    "CJ_SchdpollReady:_CN8rt_sched22schedLiveSchdpollReadyHmib"
    "CJ_SchdpollAcquire:_CN8rt_sched24schedLiveSchdpollAcquireHmmji"
    "CJ_SchdpollNotifyAdd:_CN8rt_sched26schedLiveSchdpollNotifyAddHiimm"
    "CJ_SchdpollNotifyDel:_CN8rt_sched26schedLiveSchdpollNotifyDelHim"
    # Timer wheel & clock
    "CJ_TimerNew:_CN8rt_sched17schedLiveTimerNewHmmmm"
    "CJ_TimerTryStop:_CN8rt_sched21schedLiveTimerTryStopHm"
    "CJ_TimerStop:_CN8rt_sched18schedLiveTimerStopHm"
    "CJ_TimerReset:_CN8rt_sched19schedLiveTimerResetHmmmmm"
    "CJ_TimerRelease:_CN8rt_sched21schedLiveTimerReleaseHm"
    "CJ_TimerSleep:_CN8rt_sched19schedLiveTimerSleepHl"
    "CJ_CurrentNanotimeGet:_CN8rt_sched27schedLiveCurrentNanotimeGetHv"
    "CJ_CurrentCPUTicks:_CN8rt_sched24schedLiveCurrentCPUTicksHv")

# ZGC heap hot paths under CJCJ_SELFHOST_ZGC_HEAP. The C++ objects remain
# authoritative; these bindings pass only scalar fields and raw backing arrays.
set(CJCJ_SELFHOST_RT_ZGC_LIVE_BINDINGS
    "CJCJ_ZForwardingNEntries:_CN6rt_zgc19zForwardingNEntriesHm"
    "CJCJ_ZForwardingFind:_CN6rt_zgc19zForwardingLiveFindHPmmm"
    "CJCJ_ZForwardingInsert:_CN6rt_zgc21zForwardingLiveInsertHPmmmmPm"
    "CJCJ_ZGranuleMapLiveGet:_CN6rt_zgc18zGranuleMapLiveGetHPmmm"
    "CJCJ_ZGranuleMapLiveGetAcquire:_CN6rt_zgc25zGranuleMapLiveGetAcquireHPmmm"
    "CJCJ_ZGranuleMapLivePut:_CN6rt_zgc18zGranuleMapLivePutHPmmmm"
    "CJCJ_ZGranuleMapLiveReleasePut:_CN6rt_zgc25zGranuleMapLiveReleasePutHPmmmm"
    "CJCJ_ZGranuleMapLivePutRange:_CN6rt_zgc23zGranuleMapLivePutRangeHPmmmmm"
    "CJCJ_ZGranuleMapLiveReleasePutRange:_CN6rt_zgc30zGranuleMapLiveReleasePutRangeHPmmmmm"
    "CJCJ_ZMarkStackCreate:_CN6rt_zgc19zMarkStackCreateAbiHb"
    "CJCJ_ZMarkStackDestroy:_CN6rt_zgc20zMarkStackDestroyAbiHm"
    "CJCJ_ZMarkStackIsEmpty:_CN6rt_zgc20zMarkStackIsEmptyAbiHm"
    "CJCJ_ZMarkStackIsFull:_CN6rt_zgc19zMarkStackIsFullAbiHm"
    "CJCJ_ZMarkStackSize:_CN6rt_zgc17zMarkStackSizeAbiHm"
    "CJCJ_ZMarkStackCapacity:_CN6rt_zgc21zMarkStackCapacityAbiHm"
    "CJCJ_ZMarkStackPushRaw:_CN6rt_zgc17zMarkStackPushAbiHmm"
    "CJCJ_ZMarkStackPopRaw:_CN6rt_zgc16zMarkStackPopAbiHmPm"
    "CJCJ_ZMarkStackEntryObjectRaw:_CN6rt_zgc24zMarkStackEntryObjectRawHmbbbb"
    "CJCJ_ZMarkStackEntryPartialRaw:_CN6rt_zgc25zMarkStackEntryPartialRawHmmbh"
    "CJCJ_ZBarrierLiveIsLoadGoodOrNull:_CN6rt_zgc28zBarrierLiveIsLoadGoodOrNullHmm"
    "CJCJ_ZBarrierLiveIsMarkGood:_CN6rt_zgc22zBarrierLiveIsMarkGoodHmm"
    "CJCJ_ZBarrierLiveIsStoreGood:_CN6rt_zgc23zBarrierLiveIsStoreGoodHmm"
    "CJCJ_ZBarrierLiveIsMarkYoungGood:_CN6rt_zgc27zBarrierLiveIsMarkYoungGoodHmmm"
    "CJCJ_ZBarrierLiveIsFinalizableGood:_CN6rt_zgc29zBarrierLiveIsFinalizableGoodHmmm"
    "CJCJ_ZBarrierLiveLoadAtomic:_CN6rt_zgc22zBarrierLiveLoadAtomicHPm"
    "CJCJ_ZPageLiveAllocObjectAtomic:_CN6rt_zgc26zPageLiveAllocObjectAtomicHPmmmmmm"
    "CJCJ_ZLiveMapLiveGet:_CN6rt_zgc15zLiveMapLiveGetHPmPmmmj"
    "CJCJ_ZLiveMapLiveSet:_CN6rt_zgc15zLiveMapLiveSetHPmPmmmb"
    "CJCJ_ZLiveMapLiveInc:_CN6rt_zgc15zLiveMapLiveIncHPjPmjm"
    "CJCJ_ZMarkPrefetchRingSwap:_CN6rt_zgc21zMarkPrefetchRingSwapHPmmmm"
    "CJCJ_ZMarkPrefetchRingTake:_CN6rt_zgc21zMarkPrefetchRingTakeHPm"
    "CJCJ_ZStoreBarrierBufferLiveCurrent:_CN6rt_zgc30zStoreBarrierBufferLiveCurrentHPh"
    "CJCJ_ZStoreBarrierBufferLivePending:_CN6rt_zgc30zStoreBarrierBufferLivePendingHPh"
    "CJCJ_ZStoreBarrierBufferLiveTryPush:_CN6rt_zgc30zStoreBarrierBufferLiveTryPushHPhmm"
    "CJCJ_ZStoreBarrierBufferLivePop:_CN6rt_zgc26zStoreBarrierBufferLivePopHPhPmPm"
    "CJCJ_ZStoreBarrierBufferLiveClear:_CN6rt_zgc28zStoreBarrierBufferLiveClearHPh"
    "CJCJ_ZStoreBarrierBufferLiveInstallColor:_CN6rt_zgc35zStoreBarrierBufferLiveInstallColorHPhm"
    "CJCJ_ZThreadLocalAllocBufferLiveAllocate:_CN6rt_zgc35zThreadLocalAllocBufferLiveAllocateHPmmm"
    "CJCJ_ZThreadLocalAllocBufferLiveUsed:_CN6rt_zgc31zThreadLocalAllocBufferLiveUsedHmm"
    "CJCJ_ZThreadLocalAllocBufferLiveInitialWaste:_CN6rt_zgc39zThreadLocalAllocBufferLiveInitialWasteHmm"
    "CJCJ_ZRememberedSetLiveTest:_CN12rt_zgc_cycle22zRememberedSetLiveTestHPmmm"
    "CJCJ_ZRememberedSetLiveSet:_CN12rt_zgc_cycle21zRememberedSetLiveSetHPmmm"
    "CJCJ_ZRememberedSetLiveClear:_CN12rt_zgc_cycle23zRememberedSetLiveClearHPmmm"
    "CJCJ_ZRememberedSetLiveClearRange:_CN12rt_zgc_cycle28zRememberedSetLiveClearRangeHPmmmm"
    "CJCJ_ZRememberedSetLiveNext:_CN12rt_zgc_cycle22zRememberedSetLiveNextHPmmm"
    "CJCJ_ZRememberedSetLiveCopyAndClear:_CN12rt_zgc_cycle30zRememberedSetLiveCopyAndClearHPmPmm"
    # ZRelocate and ZPageAllocator under CJCJ_SELFHOST_ZGC_CYCLE; every parameter and result is one UInt64.
    "CJCJ_ZRelocateCopyObject:_CN12rt_zgc_cycle23zRelocateLiveCopyObjectHmmmm"
    "CJCJ_ZRelocateToAge:_CN12rt_zgc_cycle18zRelocateLiveToAgeHmm"
    "CJCJ_ZRelocateDroppedAge:_CN12rt_zgc_cycle23zRelocateLiveDroppedAgeHm"
    "CJCJ_ZPartitionIncreaseCapacity:_CN12rt_zgc_cycle30zPartitionLiveIncreaseCapacityHmmm"
    "CJCJ_ZPartitionDecreaseCapacity:_CN12rt_zgc_cycle30zPartitionLiveDecreaseCapacityHmmmm"
    "CJCJ_ZPartitionHarvestTarget:_CN12rt_zgc_cycle27zPartitionLiveHarvestTargetHmmmmm"
    "CJCJ_ZPartitionChargeUsed:_CN12rt_zgc_cycle24zPartitionLiveChargeUsedHmm"
    "CJCJ_ZPartitionReleaseUsed:_CN12rt_zgc_cycle25zPartitionLiveReleaseUsedHmm"
    "CJCJ_ZPageAllocatorPartitionIndex:_CN12rt_zgc_cycle32zPageAllocatorLivePartitionIndexHmmm"
    # Relocation set selection, mark stripes, heuristics and heap statistics (z_cycle_live.cj).
    "CJCJ_ZCycleSelect:_CN12rt_zgc_cycle16zCycleLiveSelectHm"
    "CJCJ_ZCycleMarkNStripes:_CN12rt_zgc_cycle22zCycleLiveMarkNStripesHmm"
    "CJCJ_ZCycleMarkStripeIndex:_CN12rt_zgc_cycle25zCycleLiveMarkStripeIndexHmmm"
    "CJCJ_ZCycleHeurMediumPageSize:_CN12rt_zgc_cycle28zCycleLiveHeurMediumPageSizeHmm"
    "CJCJ_ZCycleHeurEffectiveMedium:_CN12rt_zgc_cycle29zCycleLiveHeurEffectiveMediumHmmm"
    "CJCJ_ZCycleHeurInitialSoftMax:_CN12rt_zgc_cycle28zCycleLiveHeurInitialSoftMaxHmm"
    "CJCJ_ZCycleHeurShardCount:_CN12rt_zgc_cycle24zCycleLiveHeurShardCountHmmm"
    "CJCJ_ZCycleHeurTenuringLimit:_CN12rt_zgc_cycle27zCycleLiveHeurTenuringLimitHmmm"
    "CJCJ_ZCycleStatHeapDerive:_CN12rt_zgc_cycle24zCycleLiveStatHeapDeriveHm"
    # Reference processing, stack watermarks and thread-local masks (z_roots_live.cj).
    "CJCJ_ZRootsReferenceInactive:_CN12rt_zgc_cycle27zRootsLiveReferenceInactiveHmm"
    "CJCJ_ZRootsReferenceSoftlyLive:_CN12rt_zgc_cycle29zRootsLiveReferenceSoftlyLiveHmm"
    "CJCJ_ZRootsListAppend:_CN12rt_zgc_cycle20zRootsLiveListAppendHmm"
    "CJCJ_ZRootsListTake:_CN12rt_zgc_cycle18zRootsLiveListTakeHm"
    "CJCJ_ZRootsPendingPublish:_CN12rt_zgc_cycle24zRootsLivePendingPublishHmmmm"
    "CJCJ_ZRootsCountersReset:_CN12rt_zgc_cycle23zRootsLiveCountersResetHmmm"
    "CJCJ_ZRootsCountersSum:_CN12rt_zgc_cycle21zRootsLiveCountersSumHmmmm"
    "CJCJ_ZRootsWorkerGate:_CN12rt_zgc_cycle20zRootsLiveWorkerGateHmmmm"
    "CJCJ_ZRootsPendingPresent:_CN12rt_zgc_cycle24zRootsLivePendingPresentHmm"
    "CJCJ_ZRootsWatermarkReset:_CN12rt_zgc_cycle24zRootsLiveWatermarkResetHmm"
    "CJCJ_ZRootsWatermarkColor:_CN12rt_zgc_cycle24zRootsLiveWatermarkColorHmmm"
    "CJCJ_ZRootsWatermarkSave:_CN12rt_zgc_cycle23zRootsLiveWatermarkSaveHmmmm"
    "CJCJ_ZRootsWatermarkShift:_CN12rt_zgc_cycle24zRootsLiveWatermarkShiftHmmm"
    "CJCJ_ZRootsInstallMasks:_CN12rt_zgc_cycle22zRootsLiveInstallMasksHmm")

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

# C++ frame, unwind and catch entry points that `rt_eh` (`frame_unwind.cj`,
# `exception_throw.cj`, `stack_stream.cj`) defines when
# CJCJ_SELFHOST_EH_FRAME is on. The C++ definitions are then not compiled.
set(CJCJ_SELFHOST_RT_EH_FRAME_BINDINGS
    "_ZNK12MapleRuntime12MachineFrame14IsN2CStubFrameEv:_CN5rt_eh12ehFrameIsN2CHm"
    "_ZNK12MapleRuntime12MachineFrame14IsC2NStubFrameEv:_CN5rt_eh12ehFrameIsC2NHm"
    "_ZNK12MapleRuntime12MachineFrame14IsC2RStubFrameEv:_CN5rt_eh12ehFrameIsC2RHm"
    "_ZNK12MapleRuntime12MachineFrame20IsExclusiveStubFrameEv:_CN5rt_eh18ehFrameIsExclusiveHm"
    "_ZNK12MapleRuntime12MachineFrame20IsStackGrowStubFrameEv:_CN5rt_eh18ehFrameIsStackGrowHm"
    "_ZNK12MapleRuntime12MachineFrame27IsSafepointHandlerStubFrameEv:_CN5rt_eh18ehFrameIsSafepointHm"
    "_ZNK12MapleRuntime12MachineFrame33IsReturnSafepointHandlerStubFrameEv:_CN5rt_eh24ehFrameIsReturnSafepointHm"
    "_ZNK12MapleRuntime12MachineFrame14IsRuntimeFrameEv:_CN5rt_eh16ehFrameIsRuntimeHm"
    "_ZNK12MapleRuntime12MachineFrame18IsInterpreterFrameEv:_CN5rt_eh20ehFrameIsInterpreterHm"
    "_ZNK12MapleRuntime12MachineFrame14IsC2IStubFrameEv:_CN5rt_eh12ehFrameIsC2IHm"
    "_ZNK12MapleRuntime12MachineFrame10IsI2IFrameEv:_CN5rt_eh12ehFrameIsI2IHm"
    "_ZNK12MapleRuntime12MachineFrame10IsI2NFrameEv:_CN5rt_eh12ehFrameIsI2NHm"
    "_ZNK12MapleRuntime12MachineFrame13IsAnchorFrameEPKj:_CN5rt_eh15ehFrameIsAnchorHmm"
    "_ZNK12MapleRuntime12MachineFrame26UnwindToCallerMachineFrameERS0_:_CN5rt_eh13ehFrameUnwindHmm"
    "_ZNK12MapleRuntime13UnwindContext21UnwindToCallerContextERS0_:_CN5rt_eh15ehContextUnwindHmm"
    "_ZNK12MapleRuntime13UnwindContext32UnwindToCallerContextFromN2CStubERS0_:_CN5rt_eh18ehContextUnwindN2CHmm"
    "_ZN12MapleRuntime13UnwindContext17GoIntoManagedCodeEv:_CN5rt_eh21ehContextEnterManagedHm"
    "_ZN12MapleRuntime13UnwindContext16GoIntoNativeCodeEPKjPv:_CN5rt_eh20ehContextEnterNativeHmmm"
    "_ZN12MapleRuntime12StackManager14IsRuntimeFrameEm:_CN5rt_eh13ehPcIsRuntimeHm"
    "_ZN12MapleRuntime12StackManager21IsInterpreterCodeAddrEm:_CN5rt_eh17ehPcIsInterpreterHm"
    "_ZN12MapleRuntime16StackFrameStream22AnalyseAndSetFrameTypeERNS_13UnwindContextE:_CN5rt_eh16ehStreamClassifyHmm"
    "_ZNK12MapleRuntime16StackFrameStream12IsN2CContextERKNS_13UnwindContextE:_CN5rt_eh20ehStreamIsN2CContextHmm"
    "_ZN12MapleRuntime16ExceptionManager10BeginCatchEPNS_16ExceptionWrapperE:_CN5rt_eh12ehBeginCatchHm"
    "MRT_GetTopManagedPC:_CN5rt_eh14ehTopManagedPcHv"
    "_ZN12MapleRuntime16ExceptionManager14ThrowExceptionERKPNS_7MObjectE:_CN5rt_eh11ehThrowSlotHm"
    "MCC_ThrowException:_CN5rt_eh13ehThrowObjectHm"
    "MRT_ThrowPendingException:_CN5rt_eh14ehThrowPendingHm"
    "_ZN12MapleRuntime11EHStackInfo16FillInStackTraceEv:_CN5rt_eh11ehWalkThrowHm"
    "_ZN12MapleRuntime14PrintStackInfo16FillInStackTraceEv:_CN5rt_eh11ehWalkPrintHm"
    "_ZN12MapleRuntime16StackFrameStream28CheckTopUnwindContextAndInitERNS_13UnwindContextE:_CN5rt_eh11ehStreamTopHmm"
    "_ZNK12MapleRuntime9StackInfo29ExtractLiteFrameInfoFromStackERSt6vectorImSaImEEm:_CN5rt_eh12ehLiteFramesHmmm"
    "_ZN12MapleRuntime16StackFrameStream5StartEv:_CN5rt_eh13ehStreamStartHm"
    "_ZN12MapleRuntime16StackFrameStream4NextEv:_CN5rt_eh12ehStreamNextHm"
    "_ZN12MapleRuntime16StackFrameStream6RebaseEl:_CN5rt_eh14ehStreamRebaseHmm"
    "_ZN12MapleRuntime16StackFrameStream17UpdateRegisterMapERKNS_9FrameInfoE:_CN5rt_eh17ehStreamUpdateMapHmm"
    "_ZNK12MapleRuntime16StackFrameStream18CheckRegisterRootsEv:_CN5rt_eh18ehStreamCheckRootsHm"
    "_ZNK12MapleRuntime16StackFrameStream29GetAnchorFAFromMutatorContextEv:_CN5rt_eh20ehStreamThreadAnchorHm"
    "_ZN12MapleRuntime9StackInfo18ProcessOnIterationERKNS_9FrameInfoE:_CN5rt_eh18ehStackOnIterationHmm"
    "_ZN12MapleRuntime9StackInfo28GetStackTraceByLiteFrameInfoEmmmRNS_17StackTraceElementE:_CN5rt_eh14ehDescribeLiteHmmmm"
    "_ZN12MapleRuntime9StackInfo29GetStackTraceByLiteFrameInfosERKSt6vectorImSaImEERS1_INS_17StackTraceElementESaIS6_EE:_CN5rt_eh20ehDescribeLiteFramesHmm"
    "_ZN12MapleRuntime16ExceptionManager22ThrowImplicitExceptionENS0_21ImplicitExceptionTypeE:_CN5rt_eh15ehRaiseImplicitHh"
    "_ZN12MapleRuntime16ExceptionManager11OutOfMemoryEv:_CN5rt_eh13ehOutOfMemoryHm"
    "_ZN12MapleRuntime16ExceptionManager22LocalRegionOutOfMemoryEv:_CN5rt_eh24ehLocalRegionOutOfMemoryHm"
    "_ZN12MapleRuntime16ExceptionManager13StackOverflowEjPv:_CN5rt_eh15ehStackOverflowHjm"
    "_ZN12MapleRuntime16ExceptionManager28IncompatiblePackageExpectionENS_7CStringE:_CN5rt_eh21ehIncompatiblePackageHm"
    "_ZN12MapleRuntime16ExceptionManager13DumpExceptionEv:_CN5rt_eh15ehDumpExceptionHm"
    "MCC_ThrowStackOverflowError:_CN5rt_eh20ehThrowStackOverflowHj")

set(CJCJ_SELFHOST_RT_EH_EXPORTS
    "_CN5rt_eh16ehBindFrameTableHm"
    "_CN5rt_eh10ehDispatchHmm"
    "_CN5rt_eh15ehThrowRequiredHm"
    "_CN5rt_eh10ehDemangleHmmmmmm"
    "_CN5rt_eh18ehGetThreadWrapperHv"
    "_CN5rt_eh13ehRecordThrowHm"
    "_CN5rt_eh14ehClearWrapperHm"
    "_CN5rt_eh16unwindCapturePcsHmmlb"
    "_CN5rt_eh14unwindDecodePcHmPhlPhl"
    "_CN5rt_eh18ehLookupLandingPadHmm"
    "_CN5rt_eh10ehScanLsdaHPhmmmPmPm"
    "_CN5rt_eh18ehDecodeLineNumberHPhrrb"
    "_CN5rt_eh17safepointPageInitHv"
    "_CN5rt_eh16safepointPageArmHv"
    "_CN5rt_eh19safepointPageDisarmHv"
    "_CN5rt_eh20safepointPageIsArmedHv"
    "_CN5rt_eh16g_safepointArmedE"
    "_CN5rt_eh20safepointPageDestroyHv"
    "_CN5rt_eh17classifySegvFaultHmimm")

# Object, TLAB and array allocation and the safepoint requester, under
# CJCJ_SELFHOST_ZGC_ALLOC. Leaf code over native objects; the C++ callers keep
# page allocation, locking and everything that can block.
set(CJCJ_SELFHOST_RT_ZGC_CYCLE_LIVE_BINDINGS
    "CJCJ_ZObjectAllocatorAlloc:_CN12rt_zgc_cycle25zObjectAllocatorLiveAllocHmmmm"
    "CJCJ_ZObjectAllocatorInstall:_CN12rt_zgc_cycle27zObjectAllocatorLiveInstallHmmmmm"
    "CJCJ_ZObjectAllocatorRemaining:_CN12rt_zgc_cycle29zObjectAllocatorLiveRemainingHm"
    "CJCJ_ZTlabAllocate:_CN12rt_zgc_cycle17zTlabLiveAllocateHmm"
    "CJCJ_ZTlabFill:_CN12rt_zgc_cycle13zTlabLiveFillHmmmm"
    "CJCJ_ZTlabExtendedEnd:_CN12rt_zgc_cycle20zTlabLiveExtendedEndHmmm"
    "CJCJ_ZObjArrayFillPairs:_CN12rt_zgc_cycle22zObjArrayLiveFillPairsHmmmm"
    "CJCJ_ZMutatorSetSuspension:_CN12rt_zgc_cycle25zMutatorLiveSetSuspensionHmm"
    "CJCJ_ZMutatorClearSuspension:_CN12rt_zgc_cycle27zMutatorLiveClearSuspensionHmm"
    "CJCJ_ZMutatorRequestAll:_CN12rt_zgc_cycle22zMutatorLiveRequestAllHmmmm"
    "CJCJ_ZMutatorCompactRunning:_CN12rt_zgc_cycle26zMutatorLiveCompactRunningHmmmm")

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
    "_CGP7rt_diagiiHv" "_CGP7rt_diagilHv" "_CGP7rt_diagifHv" "_CGP7rt_diagir2Hv"
    "_CGP_cjcj_cpu_gate")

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

    set(_object_model_bindings)
    if (CJCJ_SELFHOST_LOADER)
        set(_object_model_bindings ${CJCJ_SELFHOST_RT_OBJECT_MODEL_BINDINGS} ${CJCJ_SELFHOST_RT_LOADER_FULL_BINDINGS}
            ${CJCJ_SELFHOST_RT_LOADER_LAYOUT_BINDINGS} ${CJCJ_SELFHOST_RT_LOADER_OBJMODEL_BINDINGS})
        foreach(_sym IN LISTS CJCJ_SELFHOST_RT_LOADER_FULL_LEAVES CJCJ_SELFHOST_RT_LOADER_LAYOUT_LEAVES
                CJCJ_SELFHOST_RT_LOADER_OBJMODEL_LEAVES)
            list(APPEND _ld_flags -u "${_sym}")
            string(APPEND _keep_lines "${_sym}\n")
        endforeach()
    endif()
    set(_loader_elf_bindings)
    if (CJCJ_SELFHOST_LOADER_ELF)
        set(_loader_elf_bindings ${CJCJ_SELFHOST_RT_LOADER_ELF_BINDINGS})
        foreach(_sym IN LISTS CJCJ_SELFHOST_RT_LOADER_ELF_LEAVES)
            list(APPEND _ld_flags -u "${_sym}")
            string(APPEND _keep_lines "${_sym}\n")
        endforeach()
    endif()
    foreach(_entry IN LISTS CJCJ_SELFHOST_RT_LOADER_ALIAS_EXPORTS CJCJ_SELFHOST_RT_EH_ALIAS_EXPORTS
            _object_model_bindings _loader_elf_bindings)
        string(REGEX REPLACE ":.*$" "" _legacy "${_entry}")
        string(REGEX REPLACE "^[^:]+:" "" _cj_sym "${_entry}")
        list(APPEND _ld_flags -u "${_cj_sym}")
        string(APPEND _keep_lines "${_cj_sym}\n")
        list(APPEND _ld_flags "--defsym" "${_legacy}=${_cj_sym}")
        string(APPEND _keep_lines "${_legacy}\n")
    endforeach()
    foreach(_sym IN LISTS CJCJ_SELFHOST_RT_OBJECT_MODEL_PURE_EXPORTS)
        list(APPEND _ld_flags -u "${_sym}")
        string(APPEND _keep_lines "${_sym}\n")
    endforeach()
    set(_live_bindings ${CJCJ_SELFHOST_RT_SYNC_LIVE_BINDINGS})
    if (CJCJ_SELFHOST_EH_FRAME)
        list(APPEND _live_bindings ${CJCJ_SELFHOST_RT_EH_FRAME_BINDINGS})
    endif()
    if (CJCJ_SELFHOST_ZGC_FORWARDING)
        list(APPEND _live_bindings ${CJCJ_SELFHOST_RT_ZGC_LIVE_BINDINGS})
    endif()
    if (CJCJ_SELFHOST_ZGC_ALLOC)
        list(APPEND _live_bindings ${CJCJ_SELFHOST_RT_ZGC_CYCLE_LIVE_BINDINGS})
    endif()
    foreach(_entry IN LISTS _live_bindings)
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
    if (CJCJ_SELFHOST_SCHED)
        foreach(_entry IN LISTS CJCJ_SELFHOST_RT_SCHED_LIVE_BINDINGS CJCJ_SELFHOST_RT_SYNC_SCHED_BINDINGS)
            string(REGEX REPLACE ":.*$" "" _c_sym "${_entry}")
            string(REGEX REPLACE "^[^:]+:" "" _cj_sym "${_entry}")
            list(APPEND _ld_flags -u "${_cj_sym}" --defsym "${_c_sym}=${_cj_sym}")
            string(APPEND _keep_lines "${_cj_sym}\n${_c_sym}\n")
        endforeach()
        list(APPEND _ld_flags -u cj_sched_set_hooks)
        string(APPEND _keep_lines "cj_sched_set_hooks\n")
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
            "${CJCJ_RUNTIME_DIR}/packages/rt_sched/cjthread.cj"
            "${CJCJ_RUNTIME_DIR}/packages/rt_sched/sched_live.cj"
            "${CJCJ_RUNTIME_DIR}/packages/rt_sched/netpoll_live.cj"
            "${CJCJ_RUNTIME_DIR}/packages/rt_sched/timer_live.cj"
            "${CJCJ_RUNTIME_DIR}/packages/rt_sched/signal_live.cj")
        set(_rt_asm_s "${CJCJ_RUNTIME_DIR}/${_cjcj_rt_asm_rel}")
        set(_rt_asm_o "${_out}/rt_asm_${_cjcj_target_arch}.o")
        set(_rt_cpu_gate_s "${CJCJ_RUNTIME_DIR}/packages/rt_asm/src/cpu_gate_${_cjcj_target_arch}.S")
        set(_rt_cpu_gate_o "${_out}/rt_asm_cpu_gate_${_cjcj_target_arch}.o")

        add_custom_command(
            OUTPUT "${_rt_asm_o}"
            COMMAND "${CMAKE_C_COMPILER}" ${_cjcj_asm_flags} -c "${_rt_asm_s}" -o "${_rt_asm_o}"
            WORKING_DIRECTORY "${_out}"
            DEPENDS "${_rt_asm_s}"
            COMMENT "Assembling cjcj-runtime ${_cjcj_rt_asm_rel}"
            VERBATIM)

        add_custom_command(
            OUTPUT "${_rt_cpu_gate_o}"
            COMMAND "${CMAKE_C_COMPILER}" ${_cjcj_asm_flags} -c "${_rt_cpu_gate_s}" -o "${_rt_cpu_gate_o}"
            WORKING_DIRECTORY "${_out}"
            DEPENDS "${_rt_cpu_gate_s}"
            COMMENT "Assembling cjcj-runtime packages/rt_asm/src/cpu_gate_${_cjcj_target_arch}.S"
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
            WORKING_DIRECTORY "${_out}" DEPENDS ${_rt_sync_srcs} "${_out}/rt_sched.cjo" "${_out}/rt_mem.cjo" "${_out}/rt_sys.cjo" "${_out}/rt_asm.cjo"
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
                "${_rt_asm_o}" "${_rt_cpu_gate_o}" "${_out}/cjcj_abi_bridge.o"
                -o "${_out}/cjcj_selfhost_merged.o"
            COMMAND "${_cjcj_objcopy}" --strip-unneeded "--keep-global-symbols=${_keep_file}"
                "${_out}/cjcj_selfhost_merged.o"
            WORKING_DIRECTORY "${_out}"
            DEPENDS "${_out}/librt_api.a" "${_out}/librt_eh.a" "${_out}/librt_sync.a"
                    "${_out}/librt_zgc_cycle.a" "${_out}/librt_sched.a" "${_out}/librt_zgc.a"
                    "${_out}/librt_loader.a" "${_out}/librt_obj.a" "${_out}/librt_mem.a"
                    "${_out}/librt_sys.a" "${_out}/librt_asm.a" "${_out}/librt_diag.a"
                    "${_rt_asm_o}" "${_rt_cpu_gate_o}" "${_out}/cjcj_abi_bridge.o" "${_keep_file}" ${_all_cjos}
            COMMENT "Linking 12-package pure-Cangjie ABI runtime object (${_cjcj_target_arch}: cjcj_selfhost_merged.o)"
            VERBATIM)

    set(_objs "${_out}/cjcj_selfhost_merged.o")
    set_source_files_properties(${_objs} PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
    add_custom_target(cjcj-selfhost-objects DEPENDS ${_objs} ${_all_cjos})
    set(CJCJ_SELFHOST_OBJECTS ${_objs} PARENT_SCOPE)
    set(CJCJ_SELFHOST_MODULES_DIR "${_mod_out}" PARENT_SCOPE)
    set(CJCJ_SELFHOST_TARGET_ARCH_RESOLVED "${_cjcj_target_arch}" PARENT_SCOPE)
    message(STATUS "CJCJ_SELFHOST_RUNTIME=ON (Pure-Cangjie ABI, arch=${_cjcj_target_arch}, triple=${_cjcj_target_triple}, sched=${CJCJ_SELFHOST_SCHED}): "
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

option(CJCJ_SELFHOST_EH "Use the pure-Cangjie rt_eh exception and unwind code in the runtime" ON)
# `rt_eh` neither strips signed return addresses nor untags HWASan pointers, so those
# configurations keep the C++ frame code.
set(CJCJ_SELFHOST_EH_FRAME OFF)
if (CJCJ_SELFHOST_EH AND NOT RUNTIME_BACKWARD_PTRAUTH_CFI MATCHES 1 AND NOT HWASAN_SUPPORT_FLAG MATCHES 1)
    set(CJCJ_SELFHOST_EH_FRAME ON)
endif()

option(CJCJ_SELFHOST_ZGC_FORWARDING "Serve the ZGC forwarding table from pure-Cangjie rt_zgc" ON)
option(CJCJ_SELFHOST_ZGC_HEAP "Serve ZGC heap hot paths from pure-Cangjie rt_zgc" ON)
option(CJCJ_SELFHOST_ZGC_ALLOC "Serve ZGC allocation and safepoint requests from pure-Cangjie rt_zgc_cycle" ON)
option(CJCJ_SELFHOST_ZGC_CYCLE "Serve ZGC relocation, page allocation, set selection, mark stripe, heuristic and heap statistic logic from pure-Cangjie rt_zgc_cycle" ON)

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
    if (CJCJ_SELFHOST_SCHED)
        add_compile_definitions(CJCJ_SELFHOST_SCHED=1)
    endif()
    if (CJCJ_SELFHOST_ZGC_FORWARDING)
        add_compile_definitions(CJCJ_SELFHOST_ZGC_FORWARDING=1)
    endif()
    if (CJCJ_SELFHOST_ZGC_HEAP)
        add_compile_definitions(CJCJ_SELFHOST_ZGC_HEAP=1)
    endif()
    if (CJCJ_SELFHOST_ZGC_ALLOC)
        add_compile_definitions(CJCJ_SELFHOST_ZGC_ALLOC=1)
    endif()
    if (CJCJ_SELFHOST_ZGC_CYCLE)
        add_compile_definitions(CJCJ_SELFHOST_ZGC_CYCLE=1)
    endif()
endif()

# Pure-Cangjie `rt_eh` for symbol demangling, frame classification, unwinding and catch entry.
if (CJCJ_SELFHOST_RUNTIME AND CJCJ_SELFHOST_EH)
    add_compile_definitions(CJCJ_SELFHOST_EH=1)
    if (CJCJ_SELFHOST_EH_FRAME)
        add_compile_definitions(CJCJ_SELFHOST_EH_FRAME=1)
    endif()
    if (CJCJ_SELFHOST_LOADER)
        add_compile_definitions(CJCJ_SELFHOST_LOADER=1)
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
