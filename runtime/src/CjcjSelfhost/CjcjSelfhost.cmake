# Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
# This source file is part of the Cangjie project, licensed under Apache-2.0
# with Runtime Library Exception.
#
# See https://cangjie-lang.cn/pages/LICENSE for license information.

# CJCJ_SELFHOST_RUNTIME: link pure-Cangjie cjcj-runtime code into
# libcangjie-runtime.so / libcangjie-runtime.a and compile out the C++
# definitions it replaces.
#
#   ON  (default on native Linux x86_64): the entrypoints listed in
#       CJCJ_SELFHOST_CUTOVER_SYMBOLS are defined by objects compiled with
#       `cjc --freestanding` from CjcjSelfhost/*.cj and cjcj-runtime packages.
#   OFF: byte-for-byte the C++ runtime (A/B control arm).
#
# Inputs (cache variables; each falls back to the environment variable of the
# same name so build.py and CI can select them without editing this file):
#   CJCJ_SELFHOST_CJC           cjc that accepts --freestanding (v0.0.8+)
#   CJCJ_SELFHOST_CJC_LIBRARY_PATH  LD_LIBRARY_PATH for running that cjc
#   CJCJ_RUNTIME_DIR            cjcj-runtime checkout (packages/rt_obj, ...)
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
option(CJCJ_SELFHOST_RUNTIME "Link pure-Cangjie cjcj-runtime entrypoints into libcangjie-runtime"
       ${_cjcj_selfhost_default})

# Entry points defined by pure-Cangjie objects when ON. verify_cutover.sh
# checks the built SO against exactly this list (and its MCC_* twins).
set(CJCJ_SELFHOST_CUTOVER_SYMBOLS
    CJ_MCC_GetObjClass CJ_MCC_GetTypeForAny CJ_MCC_GetTypeName
    CJ_MCC_IsInterface CJ_MCC_IsClass CJ_MCC_IsStruct CJ_MCC_IsPrimitive
    CJ_MCC_IsGeneric CJ_MCC_IsEnum CJ_MCC_IsFunction CJ_MCC_IsTuple
    CJ_MCC_IsReflectUnsupportedType CJ_MCC_GetTypeArgs CJ_MCC_GetSuperTypeInfo)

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
    set(_cutover_src "${CMAKE_SOURCE_DIR}/src/CjcjSelfhost/cjcj_cutover.cj")
    set(_cjc ${CMAKE_COMMAND} -E env ${_env} "${CJCJ_SELFHOST_CJC}" --freestanding -O2)
    set(_keep_file "${_out}/keep_symbols.txt")
    set(_ld_undefs)
    set(_keep_lines "")
    foreach(_sym IN LISTS CJCJ_SELFHOST_CUTOVER_SYMBOLS)
        list(APPEND _ld_undefs -u "${_sym}")
        string(APPEND _keep_lines "${_sym}\n")
        if (_sym MATCHES "^CJ_MCC_")
            string(REGEX REPLACE "^CJ_" "" _twin "${_sym}")
            list(APPEND _ld_undefs -u "${_twin}")
            string(APPEND _keep_lines "${_twin}\n")
        endif()
    endforeach()
    file(MAKE_DIRECTORY "${_out}")
    file(WRITE "${_keep_file}" "${_keep_lines}")
    find_program(_cjcj_ld NAMES ld REQUIRED)
    find_program(_cjcj_objcopy NAMES objcopy llvm-objcopy REQUIRED)
    # Each cjc staticlib holds one object named after its package. Partial-link
    # with --gc-sections + --strip-unneeded so only reachable cutover code and
    # its rt_obj helpers enter libcangjie-runtime.{so,a}, with zero internal
    # symbol leaks and zero unreferenced external symbols.
    add_custom_command(
        OUTPUT "${_out}/rt_obj.o" "${_out}/rt_obj.cjo"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${_out}"
        COMMAND ${_cjc} "${_rt_obj_src}" --output-type=staticlib -o "${_out}/librt_obj.a"
        COMMAND "${CMAKE_AR}" x "${_out}/librt_obj.a" rt_obj.o
        WORKING_DIRECTORY "${_out}"
        DEPENDS "${_rt_obj_src}"
        COMMENT "cjc --freestanding: cjcj-runtime rt_obj"
        VERBATIM)
    add_custom_command(
        OUTPUT "${_out}/cjcj_cutover.o"
        COMMAND ${_cjc} "${_cutover_src}" --import-path "${_out}" --output-type=staticlib
            -o "${_out}/libcjcj_cutover.a"
        COMMAND "${CMAKE_AR}" x "${_out}/libcjcj_cutover.a" cjcj_cutover.o
        WORKING_DIRECTORY "${_out}"
        DEPENDS "${_cutover_src}" "${_out}/rt_obj.o" "${_out}/rt_obj.cjo"
        COMMENT "cjc --freestanding: CjcjSelfhost cutover entrypoints"
        VERBATIM)
    add_custom_command(
        OUTPUT "${_out}/cjcj_selfhost_merged.o"
        COMMAND "${_cjcj_ld}" -r --gc-sections ${_ld_undefs}
            "${_out}/cjcj_cutover.o" "${_out}/rt_obj.o" -o "${_out}/cjcj_selfhost_merged.o"
        COMMAND "${_cjcj_objcopy}" --strip-unneeded "--keep-global-symbols=${_keep_file}"
            "${_out}/cjcj_selfhost_merged.o"
        WORKING_DIRECTORY "${_out}"
        DEPENDS "${_out}/cjcj_cutover.o" "${_out}/rt_obj.o" "${_keep_file}"
        COMMENT "Linking pure-Cangjie runtime cutover object (cjcj_selfhost_merged.o)"
        VERBATIM)
    set(_objs "${_out}/cjcj_selfhost_merged.o")
    set_source_files_properties(${_objs} PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
    add_custom_target(cjcj-selfhost-objects DEPENDS ${_objs})
    set(CJCJ_SELFHOST_OBJECTS ${_objs} PARENT_SCOPE)
    message(STATUS "CJCJ_SELFHOST_RUNTIME=ON: cjc=${CJCJ_SELFHOST_CJC} cjcj-runtime=${CJCJ_RUNTIME_DIR}")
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
