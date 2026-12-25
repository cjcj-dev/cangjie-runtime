# Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
# This source file is part of the Cangjie project, licensed under Apache-2.0
# with Runtime Library Exception.
#
# See https://cangjie-lang.cn/pages/LICENSE for license information.

# CJCJ_SELFHOST_RUNTIME: compile pure-Cangjie cjcj-runtime packages with
# `cjc --freestanding -O2`, emit their `.cjo` metadata, and link their
# direct Pure-Cangjie ABI exports (`_CN6rt_obj*`, ...) + 1-byte `ret`
# freestanding package lifecycle stubs (`_CGP6rt_obj{ii,il,if}Hv`) directly
# into libcangjie-runtime.so / libcangjie-runtime.a (with zero `@C` wrappers).
#
#   ON  (default on native Linux x86_64):
#       - Exports canonical Pure-Cangjie ABI symbols `_CN6rt_obj*` + `.cjo`
#         metadata (`${CMAKE_BINARY_DIR}/cjcj_selfhost/modules/rt_obj.cjo` and
#         `${CMAKE_BINARY_DIR}/runtime-staging/modules/rt_obj.cjo`).
#       - Compiles out the replaced C++ definitions in CompilerCalls.cpp and
#         CommonAlias.h under `CJCJ_SELFHOST_TYPEINFO_LEAF=1`.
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

# Canonical Pure-Cangjie ABI export table (`<legacy_CJ_MCC_name>:<pure_cj_mangled_sym>`).
# Every entry is defined directly in `cjcj-runtime/packages/rt_obj/object_header.cj`
# with zero `@C` wrappers.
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
# `rt_obj.cjo` so `-O2` cross-package callers link cleanly whether LLVM inlines
# them or emits a direct out-of-line call.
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

# Package lifecycle no-op (`ret`) stubs allowing hosted Cangjie callers (`stdlib`
# or user code) to `import rt_obj.*` directly against `libcangjie-runtime.so`.
set(CJCJ_SELFHOST_PKG_LIFECYCLE_STUBS
    "_CGP6rt_objiiHv"
    "_CGP6rt_objilHv"
    "_CGP6rt_objifHv")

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
    foreach(_stub IN LISTS CJCJ_SELFHOST_PKG_LIFECYCLE_STUBS)
        list(APPEND _ld_flags -u "${_stub}")
        string(APPEND _keep_lines "${_stub}\n")
    endforeach()

    file(MAKE_DIRECTORY "${_out}" "${_mod_out}" "${_stage_mod_out}")
    file(WRITE "${_keep_file}" "${_keep_lines}")
    find_program(_cjcj_ld NAMES ld REQUIRED)
    find_program(_cjcj_objcopy NAMES objcopy llvm-objcopy REQUIRED)

    # 1. Compile cjcj-runtime `rt_obj` directly with `cjc --freestanding -O2`
    #    producing BOTH pure-Cangjie ABI machine code (`rt_obj.o`) and `.cjo`
    #    metadata (`rt_obj.cjo`) for hosted Cangjie callers (`stdlib` / user).
    add_custom_command(
        OUTPUT "${_out}/rt_obj.o" "${_out}/rt_obj.cjo"
               "${_mod_out}/rt_obj.cjo" "${_stage_mod_out}/rt_obj.cjo"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${_out}" "${_mod_out}" "${_stage_mod_out}"
        COMMAND ${_cjc} "${_rt_obj_src}" --output-type=staticlib -o "${_out}/librt_obj.a"
        COMMAND "${CMAKE_AR}" x "${_out}/librt_obj.a" rt_obj.o
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_obj.cjo" "${_mod_out}/rt_obj.cjo"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_out}/rt_obj.cjo" "${_stage_mod_out}/rt_obj.cjo"
        WORKING_DIRECTORY "${_out}"
        DEPENDS "${_rt_obj_src}"
        COMMENT "cjc --freestanding -O2: cjcj-runtime rt_obj (pure-Cangjie ABI + rt_obj.cjo)"
        VERBATIM)

    # 2. Assemble the 1-byte `ret` freestanding package lifecycle stubs.
    add_custom_command(
        OUTPUT "${_out}/cjcj_abi_bridge.o"
        COMMAND "${CMAKE_C_COMPILER}" -c "${_bridge_src}" -o "${_out}/cjcj_abi_bridge.o"
        WORKING_DIRECTORY "${_out}"
        DEPENDS "${_bridge_src}"
        COMMENT "Assembling freestanding package lifecycle stubs (cjcj_abi_bridge.S)"
        VERBATIM)

    # 3. Partial-link with --gc-sections + zero-byte `--defsym` legacy aliases +
    #    --strip-unneeded so ONLY the canonical pure-Cangjie ABI symbols
    #    (`_CN6rt_obj*`), lifecycle stubs (`_CGP6rt_obj*`), and optional zero-byte
    #    legacy aliases enter libcangjie-runtime.{so,a}, with 0 undefs and 0 leaks.
    add_custom_command(
        OUTPUT "${_out}/cjcj_selfhost_merged.o"
        COMMAND "${_cjcj_ld}" -r --gc-sections ${_ld_flags}
            "${_out}/rt_obj.o" "${_out}/cjcj_abi_bridge.o" -o "${_out}/cjcj_selfhost_merged.o"
        COMMAND "${_cjcj_objcopy}" --strip-unneeded "--keep-global-symbols=${_keep_file}"
            "${_out}/cjcj_selfhost_merged.o"
        WORKING_DIRECTORY "${_out}"
        DEPENDS "${_out}/rt_obj.o" "${_out}/cjcj_abi_bridge.o" "${_keep_file}"
                "${_mod_out}/rt_obj.cjo" "${_stage_mod_out}/rt_obj.cjo"
        COMMENT "Linking pure-Cangjie ABI runtime object (cjcj_selfhost_merged.o)"
        VERBATIM)

    set(_objs "${_out}/cjcj_selfhost_merged.o")
    set_source_files_properties(${_objs} PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
    add_custom_target(cjcj-selfhost-objects DEPENDS ${_objs} "${_mod_out}/rt_obj.cjo" "${_stage_mod_out}/rt_obj.cjo")
    set(CJCJ_SELFHOST_OBJECTS ${_objs} PARENT_SCOPE)
    set(CJCJ_SELFHOST_MODULES_DIR "${_mod_out}" PARENT_SCOPE)
    message(STATUS "CJCJ_SELFHOST_RUNTIME=ON (Pure-Cangjie ABI, legacy_aliases=${CJCJ_SELFHOST_LEGACY_C_ALIASES}): "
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
