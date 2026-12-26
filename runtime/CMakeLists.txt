# Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
# This source file is part of the Cangjie project, licensed under Apache-2.0
# with Runtime Library Exception.
#
# See https://cangjie-lang.cn/pages/LICENSE for license information.

cmake_minimum_required(VERSION 3.19)
if (OHOS_FLAG MATCHES 1 OR OHOS_FLAG MATCHES 2 OR OHOS_FLAG MATCHES 3)
    # Target OHOS is Linux-like system.
    set(CMAKE_SYSTEM_NAME Linux)
    set(CMAKE_C_COMPILER_WORKS 1)
    set(CMAKE_CXX_COMPILER_WORKS 1)
    if (OHOS_PUBLIC_SDK)
        # Language/ABI detection must use the same SDK target and sysroot as
        # the later product compilation configured by config.cmake.
        if (OHOS_FLAG MATCHES 1)
            set(CMAKE_SYSTEM_PROCESSOR aarch64)
        elseif (OHOS_FLAG MATCHES 2)
            set(CMAKE_SYSTEM_PROCESSOR x86_64)
        else()
            set(CMAKE_SYSTEM_PROCESSOR arm)
        endif()
        set(CMAKE_SYSROOT "${OHOS_PUBLIC_SDK}/sysroot")
        set(CMAKE_C_COMPILER_TARGET "${CMAKE_SYSTEM_PROCESSOR}-linux-ohos")
        set(CMAKE_CXX_COMPILER_TARGET "${CMAKE_SYSTEM_PROCESSOR}-linux-ohos")
        set(CMAKE_C_COMPILER "${OHOS_PUBLIC_SDK}/llvm/bin/clang" CACHE FILEPATH "" FORCE)
        set(CMAKE_CXX_COMPILER "${OHOS_PUBLIC_SDK}/llvm/bin/clang++" CACHE FILEPATH "" FORCE)
        set(CMAKE_ASM_COMPILER "${OHOS_PUBLIC_SDK}/llvm/bin/clang" CACHE FILEPATH "" FORCE)
    endif()
endif()

# 1 means android_aarch64, 2 means android_x86_64, 3 means android_arm
if (ANDROID_FLAG MATCHES 1 OR ANDROID_FLAG MATCHES 2 OR ANDROID_FLAG MATCHES 3)
    set(ANDROID_OS "linux")
    if (CMAKE_ANDROID_API MATCHES 26)
        set(ANDROID_TARGET_API "android26")
    elseif (CMAKE_ANDROID_API MATCHES 31)
        set(ANDROID_TARGET_API "android31")
    elseif (CMAKE_ANDROID_API MATCHES 23)
        if (ANDROID_FLAG MATCHES 1 OR ANDROID_FLAG MATCHES 2)
            set(ANDROID_TARGET_API "android23")
        elseif (ANDROID_FLAG MATCHES 3)
            set(ANDROID_TARGET_API "androideabi23")
        endif()
    else ()
        message(FATAL_ERROR "ANDROID_TARGET_API is not set, please check the target option.")
    endif()
    set(CMAKE_SYSTEM_NAME Linux)
    set(CMAKE_C_COMPILER_WORKS 1)
    set(CMAKE_CXX_COMPILER_WORKS 1)
    if (ANDROID_FLAG MATCHES 1)
        set(ANDROID_ARCH "aarch64")
    elseif (ANDROID_FLAG MATCHES 2)
        set(ANDROID_ARCH "x86_64")
    elseif (ANDROID_FLAG MATCHES 3)
        set(ANDROID_ARCH "armv7a")
    endif()
endif()

if (WINDOWS_FLAG MATCHES 1)
    set(CMAKE_SYSTEM_NAME Windows)
    # The export collector consumes the actual normal runtime translation units
    # and COFF objects, including platform selection and compiler definitions.
    set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
    # build.py writes the file-api query before CMake starts, so cold builds
    # include the linked static-library graph even with the minimum CMake 3.19.
endif()
# Windows target must be set before project(CangjieRuntime).
if (WINDOWS_FLAG MATCHES 1)
    # Use target x86_64-w64-mingw32 instead of x86_64-windows-gnu
    # to make sure clang can find x86_64-w64-mingw32-ld (linker for cross-compiling)
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -static -target x86_64-w64-mingw32 -pthread -femulated-tls --rtlib=compiler-rt")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -static -target x86_64-w64-mingw32 -pthread -femulated-tls -stdlib=libc++ --rtlib=compiler-rt")
    set(CMAKE_ASM_FLAGS "${CMAKE_ASM_FLAGS} -static -target x86_64-w64-mingw32 --rtlib=compiler-rt")
    if (NOT CMAKE_AR_PATH)
        set(CMAKE_AR_PATH "llvm-ar.exe")
        set(WINDOWS_CALLER_AR "${CMAKE_AR}")
    endif()
    # project() always fills in these tools. Record which ones the caller chose, across reconfigures.
    foreach(tool C_COMPILER CXX_COMPILER ASM_COMPILER AR STRIP)
        # CMake gives a cache entry this help string whenever the command line sets it, so a retry can select a tool.
        get_property(help CACHE CMAKE_${tool} PROPERTY HELPSTRING)
        if (NOT DEFINED WINDOWS_EXPLICIT_${tool} OR help STREQUAL "No help, variable specified on the command line.")
            if (CMAKE_${tool})
                set(WINDOWS_EXPLICIT_${tool} ON CACHE INTERNAL "Caller selected CMAKE_${tool}")
            else()
                set(WINDOWS_EXPLICIT_${tool} OFF CACHE INTERNAL "Caller selected CMAKE_${tool}")
            endif()
        endif()
    endforeach()
endif ()

# Set the runtime's default prefix before CMake derives its system search
# paths. Choosing it later in config.cmake makes the first and second configure
# see different CMAKE_SYSTEM_PREFIX_PATH values for the same requested input.
if(NOT DEFINED CMAKE_INSTALL_PREFIX)
    set(CMAKE_INSTALL_PREFIX "${CMAKE_CURRENT_SOURCE_DIR}/output/cj"
        CACHE PATH "My default install prefix")
endif()

# project name: CangjieRuntime
project(CangjieRuntime C CXX ASM)
# Linux hosts have no Xcode: the Apple toolchain files supply Clang, ld64.lld and the LLVM binutils.
if (CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux" AND
    (MACOS_FLAG MATCHES 1 OR IOS_FLAG MATCHES 1 OR IOS_SIMULATOR_FLAG MATCHES 1 OR IOS_SIMULATOR_FLAG MATCHES 2))
    set(APPLE_CROSS_FROM_LINUX ON)
endif()
if (CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux" AND WINDOWS_FLAG MATCHES 1)
    set(WINDOWS_CROSS_FROM_LINUX ON)
    if (NOT WINDOWS_EXPLICIT_STRIP)
        # project() may have found the host strip, which may not understand PE images.
        find_program(WINDOWS_STRIP NAMES llvm-strip x86_64-w64-mingw32-strip REQUIRED)
        set(CMAKE_STRIP "${WINDOWS_STRIP}" CACHE FILEPATH "" FORCE)
    endif()
    if (WINDOWS_EXPLICIT_AR AND WINDOWS_CALLER_AR)
        # config.cmake replaces CMAKE_AR with CMAKE_AR_PATH.
        set(CMAKE_AR_PATH "${WINDOWS_CALLER_AR}")
    endif()
endif()
# Resolve the host interpreter before any subdirectory or configure-time
# generator. build.py supplies its own interpreter; direct CMake callers may
# select Python3_EXECUTABLE through the standard FindPython3 interface.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
include(${CMAKE_CURRENT_SOURCE_DIR}/build/cmake/RuntimeOutputLayout.cmake)
get_property(_runtime_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
cj_runtime_require_single_config_generator("${_runtime_multi_config}")

# Use a compiler cache when one is on PATH. Rebuilds of this tree are dominated by recompiling
# translation units that did not change, which is exactly what the cache removes. Set
# CANGJIE_DISABLE_COMPILER_CACHE=ON to build without it.
if(NOT CANGJIE_DISABLE_COMPILER_CACHE AND NOT ((APPLE_CROSS_FROM_LINUX OR WINDOWS_CROSS_FROM_LINUX) AND
    (CMAKE_C_COMPILER_LAUNCHER OR CMAKE_CXX_COMPILER_LAUNCHER)))
    include(${CMAKE_CURRENT_SOURCE_DIR}/build/cmake/RuntimeCompilerCache.cmake)
    cj_runtime_resolve_compiler_cache(_runtime_compiler_cache)
    if(NOT _runtime_compiler_cache STREQUAL "")
        message(STATUS "Using compiler cache: ${_runtime_compiler_cache}")
        set(CMAKE_C_COMPILER_LAUNCHER "${_runtime_compiler_cache}")
        set(CMAKE_CXX_COMPILER_LAUNCHER "${_runtime_compiler_cache}")
    endif()
endif()

if(BUILD_GCC_TOOLCHAIN AND (CMAKE_C_COMPILER_ID STREQUAL "Clang" OR CMAKE_CXX_COMPILER_ID STREQUAL "Clang"))
    message(STATUS "Add compile option for clang, --gcc-toolchain=${BUILD_GCC_TOOLCHAIN}")
    add_compile_options(--gcc-toolchain=${BUILD_GCC_TOOLCHAIN})
    add_link_options(--gcc-toolchain=${BUILD_GCC_TOOLCHAIN})
endif()

include(${CMAKE_CURRENT_SOURCE_DIR}/config.cmake)
include(${CMAKE_CURRENT_SOURCE_DIR}/SetupAr.cmake)

if (MRT_GC_UNIT_OHOS_HOST)
    # Exercise the OHOS preprocessor control flow in the real product objects
    # while retaining the native Linux ABI/toolchain. The shim directory is
    # test-owned and is invisible when the option is OFF.
    add_compile_definitions(__OHOS__=1 MRT_GC_UNIT_OHOS_HOST=1)
    include_directories(BEFORE
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/gc_unit/ohos_host/include)
    add_compile_options(
        "$<$<COMPILE_LANGUAGE:CXX>:-include>"
        "$<$<COMPILE_LANGUAGE:CXX>:string>")
endif()

if (MRT_GC_UNIT_TESTS)
    # Test-only visibility for GC unit observers.
    # Correctness/diagnostic product paths must remain outside this definition.
    add_compile_definitions(MRT_GC_UNIT_TEST_ACCESS=1)
endif()


# The standalone suite selects its GC-unit shape from the product build stamp.
# Compile the complete observer/layout contract into the testable SO:
# enabling individual hooks would leave GCDriverPort and CollectorResources
# with different layouts in the product and the standalone executable.
# Keep the CMake option unchanged: MRT_TESTABLE_INTERNALS alone must not add
# the in-tree test targets below. The default product defines neither macro.
if (MRT_GC_UNIT_TESTS OR MRT_TESTABLE_INTERNALS)
    add_compile_definitions(MRT_GC_UNIT_TESTS=1)
endif()

if (MRT_TESTABLE_INTERNALS)
    # Distinguish the linked product shape from a fixture's access-only macro.
    # The standalone publication ELF enables MRT_TESTABLE_INTERNALS even when
    # it links the default SO; it must not import test-only scheduling hooks.
    add_compile_definitions(MRT_TESTABLE_INTERNALS=1 MRT_PRODUCT_TESTABLE_INTERNALS=1)
endif()


message("-- BUILD_CJTHREAD: " ${BUILD_CJTHREAD})
message("-- BUILD_RUNTIME: "   ${BUILD_RUNTIME})

if (SANITIZER_SUPPORT_FLAG MATCHES 1)
    add_compile_definitions(CANGJIE_SANITIZER_SUPPORT)
endif()

if (SANITIZER_SUPPORT_FLAG MATCHES 1 OR GWPASAN_SUPPORT_FLAG MATCHES 1)
    set(SANITIZER_LIB "-Wl,--whole-archive" "Sanitizer" "-Wl,--no-whole-archive")
    set(SANITIZER_LIB_STATIC "$<TARGET_OBJECTS:Sanitizer>")
endif ()

set(CJTHREAD_SAN_PRARM "cj")
set(SANITIZER_SUBPATH "")
if (ASAN_SUPPORT_FLAG MATCHES 1)
    set(CJTHREAD_SAN_PRARM "cjasan")
    add_compile_definitions(CANGJIE_ASAN_SUPPORT)
    add_compile_definitions(GENERAL_ASAN_SUPPORT_INTERFACE)
    set(SANITIZER_SUBPATH "/asan")
elseif (TSAN_SUPPORT_FLAG MATCHES 1)
    set(CJTHREAD_SAN_PRARM "cjtsan")
    add_compile_definitions(CANGJIE_TSAN_SUPPORT)
    set(SANITIZER_SUBPATH "/tsan")
elseif (HWASAN_SUPPORT_FLAG MATCHES 1)
    set(CJTHREAD_SAN_PRARM "cjhwasan")
    add_compile_definitions(CANGJIE_HWASAN_SUPPORT)
    add_compile_definitions(GENERAL_ASAN_SUPPORT_INTERFACE)
    set(SANITIZER_SUBPATH /hwasan)
elseif (GWPASAN_SUPPORT_FLAG MATCHES 1)
    add_compile_definitions(CANGJIE_GWPASAN_SUPPORT)
endif ()

set(OTHER_DEFINITIONS " -DRUNTIME_OUTPUT_ROOT=${CMAKE_OUTPUT_DIRECTORY}")
if (RUNTIME_FORWARD_PTRAUTH_CFI MATCHES 1)
    set(OTHER_DEFINITIONS "${OTHER_DEFINITIONS} -DRUNTIME_FORWARD_PTRAUTH_CFI=1")
    add_compile_definitions(ENABLE_FORWARD_PTRAUTH_CFI)
endif ()
if (RUNTIME_BACKWARD_PTRAUTH_CFI MATCHES 1)
    set(OTHER_DEFINITIONS "${OTHER_DEFINITIONS} -DRUNTIME_BACKWARD_PTRAUTH_CFI=1")
    add_compile_definitions(ENABLE_BACKWARD_PTRAUTH_CFI)
endif ()
if (ANDROID_FLAG IN_LIST ANDROID_FLAG_LIST)
    set(OTHER_DEFINITIONS "${OTHER_DEFINITIONS} -DCMAKE_C_COMPILER_FORCED=ON -DCMAKE_CXX_COMPILER_FORCED=ON")
endif ()
# On Linux the CJThread toolchain file supplies these.
if (NOT APPLE_CROSS_FROM_LINUX AND (IOS_FLAG MATCHES 1 OR IOS_SIMULATOR_FLAG MATCHES 1 OR IOS_SIMULATOR_FLAG MATCHES 2))
    set(OTHER_DEFINITIONS "${OTHER_DEFINITIONS} -DCMAKE_SYSTEM_NAME=${CMAKE_SYSTEM_NAME} -DCMAKE_OSX_SYSROOT=${CMAKE_OSX_SYSROOT} -DCMAKE_OSX_ARCHITECTURES=${CMAKE_OSX_ARCHITECTURES}")
endif ()

if (BUILD_DEMANGLE)
    message("-- BUILD_DEMANGLE: " ${BUILD_DEMANGLE})
    add_subdirectory(src)
endif() # BUILD_DEMANGLE

# The configure-time and static-library builds must use the same host tools.
if (MACOS_FLAG MATCHES 1 OR APPLE_CROSS_FROM_LINUX)
    if (IOS_FLAG MATCHES 1)
        set(_apple_cjthread_target ios_cangjie)
    elseif (IOS_SIMULATOR_FLAG MATCHES 2)
        set(_apple_cjthread_target ios_simulator_x86_64_cangjie)
    elseif (IOS_SIMULATOR_FLAG MATCHES 1)
        set(_apple_cjthread_target ios_simulator_aarch64_cangjie)
    else()
        set(_apple_cjthread_target "macos_${CMAKE_SYSTEM_PROCESSOR}")
    endif()
    set(_apple_cjthread "${CMAKE_COMMAND}" -E env)
    foreach(tool CMAKE_C_COMPILER CMAKE_CXX_COMPILER CMAKE_C_COMPILER_LAUNCHER
            CMAKE_CXX_COMPILER_LAUNCHER CMAKE_AR CMAKE_RANLIB CMAKE_STRIP CMAKE_OSX_SYSROOT
            CMAKE_INSTALL_NAME_TOOL)
        string(REPLACE ";" "\;" value "${${tool}}")
        list(APPEND _apple_cjthread "${tool}=${value}")
    endforeach()
    list(APPEND _apple_cjthread bash "${CMAKE_CURRENT_SOURCE_DIR}/build/build_cjthread.sh"
        -p "${_apple_cjthread_target}" "${CMAKE_BUILD_TYPE}" STATIC "${CJTHREAD_SAN_PRARM}"
        "${OTHER_DEFINITIONS}" "${CMAKE_INSTALL_PREFIX}" "${TARGET_ARCH}")
endif()

include(${CMAKE_CURRENT_SOURCE_DIR}/src/CjcjSelfhost/CjcjSelfhost.cmake)

if (BUILD_CJTHREAD AND (NOT CJCJ_SELFHOST_SCHED OR RUNTIME_TRACE_FLAG MATCHES 1)) # BUILD_CJTHREAD
unset(_cjthread_result)
set(_cjthread_previous_build_path "$ENV{CJTHREAD_BUILD_PATH}")
set(ENV{CJTHREAD_BUILD_PATH} "${CMAKE_BINARY_DIR}/cjthread-build")
set(_cjthread_previous_skip_scheduler "$ENV{CJTHREAD_SKIP_SCHEDULER_ARCHIVE}")
if (CJCJ_SELFHOST_SCHED)
    # rt_sched replaces the C++ scheduler; this build only supplies the trace and aio archives.
    set(ENV{CJTHREAD_SKIP_SCHEDULER_ARCHIVE} 1)
else ()
    set(ENV{CJTHREAD_SKIP_SCHEDULER_ARCHIVE} "")
endif ()
set(_cjthread_previous_public_sdk "$ENV{OHOS_PUBLIC_SDK}")
if (OHOS_FLAG IN_LIST OHOS_FLAG_LIST)
    set(ENV{OHOS_PUBLIC_SDK} "${OHOS_PUBLIC_SDK}")
endif()
# build cjthread
if (WINDOWS_FLAG MATCHES 1)
    if (CMAKE_HOST_SYSTEM_NAME MATCHES "Windows")
        message("build cjthread for windows on windows")
        # build\build_cjthread_windows.bat -p windows_x86_64 Debug STATIC
        execute_process(COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/build/build_cjthread_windows.bat" -p windows_x86_64 ${CMAKE_BUILD_TYPE} STATIC ${CJTHREAD_SAN_PRARM} "${OTHER_DEFINITIONS}" "${CMAKE_INSTALL_PREFIX}" "${TARGET_ARCH}"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" RESULT_VARIABLE _cjthread_result)
    elseif (CMAKE_HOST_SYSTEM_NAME MATCHES "Linux")
        message("build cjthread for windows on linux")
        set(_windows_cjthread "${CMAKE_COMMAND}" -E env)
        foreach(tool CMAKE_C_COMPILER CMAKE_CXX_COMPILER CMAKE_ASM_COMPILER CMAKE_RC_COMPILER
                CMAKE_C_COMPILER_LAUNCHER CMAKE_CXX_COMPILER_LAUNCHER CMAKE_AR CMAKE_RANLIB CMAKE_STRIP CMAKE_LINKER_TYPE)
            # An empty value hides an inherited variable; build_cjthread.sh ignores it. Never forward *-NOTFOUND.
            set(value "")
            if (${tool})
                string(REPLACE ";" "\\;" value "${${tool}}")
            endif()
            list(APPEND _windows_cjthread "${tool}=${value}")
        endforeach()
        execute_process(COMMAND ${_windows_cjthread} bash "${CMAKE_CURRENT_SOURCE_DIR}/build/build_cjthread.sh" -p cross_windows_x86_64 ${CMAKE_BUILD_TYPE} STATIC ${CJTHREAD_SAN_PRARM} "${OTHER_DEFINITIONS}" "${CMAKE_INSTALL_PREFIX}" ${TARGET_ARCH}
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" RESULT_VARIABLE _cjthread_result)
    else ()
        message("Only the Windows and Linux platforms are supported.")
    endif ()
elseif (OHOS_FLAG MATCHES 1) # for ohos-aarch64
    if (CMAKE_HOST_SYSTEM_NAME MATCHES "Windows")
        message("build cjthread for ohos on windows")
        execute_process(COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/build/build_cjthread_windows.bat" -p ohos_aarch64_cangjie ${CMAKE_BUILD_TYPE} STATIC ${CJTHREAD_SAN_PRARM} "${OTHER_DEFINITIONS}" "${CMAKE_INSTALL_PREFIX}" "${TARGET_ARCH}"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" RESULT_VARIABLE _cjthread_result)
    else ()
        message("build cjthread for ohos")
        execute_process(COMMAND bash "${CMAKE_CURRENT_SOURCE_DIR}/build/build_cjthread.sh" -p ohos_aarch64_cangjie ${CMAKE_BUILD_TYPE} STATIC ${CJTHREAD_SAN_PRARM} ${OTHER_DEFINITIONS} ${CMAKE_INSTALL_PREFIX} ${TARGET_ARCH}
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" RESULT_VARIABLE _cjthread_result)
    endif ()
elseif (OHOS_FLAG MATCHES 2) # for ohos-x86_64
    if (CMAKE_HOST_SYSTEM_NAME MATCHES "Windows")
        message("build cjthread for ohos on windows")
        execute_process(COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/build/build_cjthread_windows.bat" -p ohos_x86_64_cangjie ${CMAKE_BUILD_TYPE} STATIC ${CJTHREAD_SAN_PRARM} "${OTHER_DEFINITIONS}" "${CMAKE_INSTALL_PREFIX}" "${TARGET_ARCH}"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" RESULT_VARIABLE _cjthread_result)
    else ()
        message("build cjthread for ohos")
        execute_process(COMMAND bash "${CMAKE_CURRENT_SOURCE_DIR}/build/build_cjthread.sh" -p ohos_x86_64_cangjie ${CMAKE_BUILD_TYPE} STATIC ${CJTHREAD_SAN_PRARM} ${OTHER_DEFINITIONS} ${CMAKE_INSTALL_PREFIX} ${TARGET_ARCH}
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" RESULT_VARIABLE _cjthread_result)
    endif ()
elseif (OHOS_FLAG MATCHES 3) # for ohos-arm
    if (CMAKE_HOST_SYSTEM_NAME MATCHES "Windows")
        message("build cjthread for ohos on windows")
        execute_process(COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/build/build_cjthread_windows.bat" -p ohos_arm_cangjie ${CMAKE_BUILD_TYPE} STATIC ${CJTHREAD_SAN_PRARM} "${OTHER_DEFINITIONS}" "${CMAKE_INSTALL_PREFIX}" "${TARGET_ARCH}"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" RESULT_VARIABLE _cjthread_result)
    else ()
        message("build cjthread for ohos")
        execute_process(COMMAND bash "${CMAKE_CURRENT_SOURCE_DIR}/build/build_cjthread.sh" -p ohos_arm_cangjie ${CMAKE_BUILD_TYPE} STATIC ${CJTHREAD_SAN_PRARM} ${OTHER_DEFINITIONS} ${CMAKE_INSTALL_PREFIX} ${TARGET_ARCH}
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" RESULT_VARIABLE _cjthread_result)
    endif ()
elseif (ANDROID_FLAG MATCHES 1) # for android-aarch64
    message("build cjthread for ${ANDROID_TARGET_API}")
    set(ENV{ANDROID_ROOT} "${ANDROID_ROOT}")
    set(ENV{ANDROID_ARCH} "${ANDROID_ARCH}")
    set(ENV{ANDROID_TARGET_API} "${ANDROID_TARGET_API}")
    execute_process(COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/build/build_cjthread.sh" -p android_aarch64_cangjie ${CMAKE_BUILD_TYPE} STATIC ${CJTHREAD_SAN_PRARM} ${OTHER_DEFINITIONS} ${CMAKE_INSTALL_PREFIX} ${TARGET_ARCH}
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" RESULT_VARIABLE _cjthread_result)
elseif (ANDROID_FLAG MATCHES 2) # for android-x86_64
    message("build cjthread for ${ANDROID_TARGET_API}")
    set(ENV{ANDROID_ROOT} "${ANDROID_ROOT}")
    set(ENV{ANDROID_ARCH} "${ANDROID_ARCH}")
    set(ENV{ANDROID_TARGET_API} "${ANDROID_TARGET_API}")
    execute_process(COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/build/build_cjthread.sh" -p android_x86_64_cangjie ${CMAKE_BUILD_TYPE} STATIC ${CJTHREAD_SAN_PRARM} ${OTHER_DEFINITIONS} ${CMAKE_INSTALL_PREFIX} ${TARGET_ARCH}
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" RESULT_VARIABLE _cjthread_result)
elseif (ANDROID_FLAG MATCHES 3) # for android-armv7a
    message("build cjthread for ${ANDROID_TARGET_API}")
    set(ENV{ANDROID_ROOT} "${ANDROID_ROOT}")
    set(ENV{ANDROID_ARCH} "${ANDROID_ARCH}")
    set(ENV{ANDROID_TARGET_API} "${ANDROID_TARGET_API}")
    execute_process(COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/build/build_cjthread.sh" -p android_arm_cangjie ${CMAKE_BUILD_TYPE} STATIC ${CJTHREAD_SAN_PRARM} ${OTHER_DEFINITIONS} ${CMAKE_INSTALL_PREFIX} ${TARGET_ARCH}
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" RESULT_VARIABLE _cjthread_result)
elseif (DEFINED _apple_cjthread)
    execute_process(COMMAND ${_apple_cjthread}
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" RESULT_VARIABLE _cjthread_result)
elseif (IOS_FLAG MATCHES 1)
    message("build cjthread for ios")
    execute_process(COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/build/build_cjthread.sh" -p ios_cangjie ${CMAKE_BUILD_TYPE} STATIC ${CJTHREAD_SAN_PRARM} ${OTHER_DEFINITIONS} ${CMAKE_INSTALL_PREFIX} ${TARGET_ARCH}
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" RESULT_VARIABLE _cjthread_result)
elseif (IOS_SIMULATOR_FLAG MATCHES 2)
        message("build cjthread for ios simulator x86_64")
        execute_process(COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/build/build_cjthread.sh" -p ios_simulator_x86_64_cangjie ${CMAKE_BUILD_TYPE} STATIC ${CJTHREAD_SAN_PRARM} ${OTHER_DEFINITIONS} ${CMAKE_INSTALL_PREFIX} ${TARGET_ARCH}
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" RESULT_VARIABLE _cjthread_result)
elseif (IOS_SIMULATOR_FLAG MATCHES 1)
        message("build cjthread for ios simulator aarch64")
        execute_process(COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/build/build_cjthread.sh" -p ios_simulator_aarch64_cangjie ${CMAKE_BUILD_TYPE} STATIC ${CJTHREAD_SAN_PRARM} ${OTHER_DEFINITIONS} ${CMAKE_INSTALL_PREFIX} ${TARGET_ARCH}
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" RESULT_VARIABLE _cjthread_result)
else ()
    if (CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64")
        message("build cjthread for aarch64")
        # bash build/build_cjthread.sh -p linux_aarch64_cangjie Debug STATIC ${CJTHREAD_SAN_PRARM}
        execute_process(COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/build/build_cjthread.sh" -p linux_aarch64_cangjie ${CMAKE_BUILD_TYPE} STATIC ${CJTHREAD_SAN_PRARM} ${OTHER_DEFINITIONS} ${CMAKE_INSTALL_PREFIX} ${TARGET_ARCH}
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" RESULT_VARIABLE _cjthread_result)
    else ()
        # bash build/build_cjthread.sh -p linux_x86_64_cangjie Debug STATIC ${CJTHREAD_SAN_PRARM}
        message("build cjthread for x86_64")
        execute_process(COMMAND "${CMAKE_COMMAND}" -E env
            "CJTHREAD_PARENT_SOURCE_DIR=${CMAKE_SOURCE_DIR}"
            "CJTHREAD_PARENT_BINARY_DIR=${CMAKE_BINARY_DIR}"
            "CJTHREAD_C_LAUNCHER=${CMAKE_C_COMPILER_LAUNCHER}"
            "CJTHREAD_CXX_LAUNCHER=${CMAKE_CXX_COMPILER_LAUNCHER}"
            "CJTHREAD_ASM_LAUNCHER=${CMAKE_ASM_COMPILER_LAUNCHER}"
            bash "${CMAKE_CURRENT_SOURCE_DIR}/build/build_cjthread.sh" -p linux_x86_64_cangjie ${CMAKE_BUILD_TYPE} STATIC ${CJTHREAD_SAN_PRARM} "${OTHER_DEFINITIONS}" "${CMAKE_INSTALL_PREFIX}" "${TARGET_ARCH}"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" RESULT_VARIABLE _cjthread_result)
    endif ()
endif () # WINDOWS_FLAG

set(ENV{CJTHREAD_BUILD_PATH} "${_cjthread_previous_build_path}")
set(ENV{CJTHREAD_SKIP_SCHEDULER_ARCHIVE} "${_cjthread_previous_skip_scheduler}")
set(ENV{OHOS_PUBLIC_SDK} "${_cjthread_previous_public_sdk}")
# Only an executed child has a result (BUILD_CJTHREAD=OFF never enters here).
# Restore the caller's environment before reporting a child failure.
if (DEFINED _cjthread_result)
    if (NOT "${_cjthread_result}" STREQUAL "0")
        message(FATAL_ERROR "CJThread build failed: ${_cjthread_result}")
    endif()
    message("build cjthread done!!!")
endif()
endif() # BUILD_CJTHREAD

# CJThread is configured separately, so add its install rules explicitly.
# A runtime-only reconfigure can reuse an already built CJThread tree.
if (BUILD_CJTHREAD OR EXISTS "${CMAKE_BINARY_DIR}/cjthread-build/cmake_install.cmake")
    install(SCRIPT "${CMAKE_BINARY_DIR}/cjthread-build/cmake_install.cmake")
endif()

if (BUILD_RUNTIME)
include_directories(${DOPRA_INCLUDE})
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/include)

add_definitions(-DMRT_USE_CJTHREAD_RENAME)
if (MACOS_FLAG MATCHES 1 OR IOS_FLAG MATCHES 1 OR IOS_SIMULATOR_FLAG MATCHES 1 OR IOS_SIMULATOR_FLAG MATCHES 2)
    add_definitions(-D_XOPEN_SOURCE=600)
    add_definitions(-D_DARWIN_C_SOURCE)
    # add_definitions(-D__USE_GNU)
endif()

if (DUMPADDRESS_FLAG MATCHES 1)
    add_definitions(-DMRT_DUMP_ADDRESS)
endif ()

if (NOT CJ_SDK_VERSION)
    message(FATAL_ERROR "CJ_SDK_VERSION must be defined (pass -DCJ_SDK_VERSION=<version>)")
endif()
add_definitions(-DCJ_SDK_VERSION="${CJ_SDK_VERSION}")

# ⭐⭐⭐ 0809：把【源码 commit】烙进二进制。
#   ⛔ 起因（同一晚三次）：⭐ 修法在源码里，⭐ 而我们跑的是旧二进制 ——
#     ① `6e330098`（信号死锁）08-03 就在 main，⭐ 而现场 `sdk-stageA2` 的 runtime 早于它
#        ⇒ ⭐⭐ 死锁又发生了一次，⭐ 我们查了两小时
#     ② `opt` 的 uncolor base look-through 在 `bc65313a`，⭐ 活体 opt 是旧的
#        ⇒ ⭐⭐ derived 配对丢失，⭐ 害整条 C1 归因
#     ③ 更早：cjc / std / runtime 三份产物只换了一份
#   ⇒ ⭐⭐⭐ **根因不是"忘了重建"，⭐ 是【看着一枚 .so 说不出它是哪个 commit】**
#     ⭐ 它只有 GNU build-id（⭐ 能区分两枚，⛔ 说不出来自哪）
#   ⇒ ⭐ 于是任何"⭐ 这枚 runtime 含不含某修法"的问题都只能靠日期猜 —— ⭐ 而目录日期会骗人
#     （⭐ `sdk-stageA2` 目录是 08-07，⭐ 里面的 runtime 却更早）
#   ⇒ ⭐⭐ 判法从此是一条命令：`strings <so> | grep CJRT-COMMIT:`
# ⭐ 身份只从源码导出：有 `.git` 就采 build-time HEAD/status；无 `.git` 就对
#   runtime 的产品构建输入按路径排序做内容哈希，记为 `src-<sha256>`。
# ⭐ `-DCJ_RUNTIME_COMMIT` 与同名环境变量只是旧调用者的声明元数据，写入
#   `CJRT-DECLARED:`；它们不能覆盖 `CJRT-COMMIT:` 身份本体。
#
# ⭐⭐⭐ 章必须在 build 期求值。configure 与链接之间允许源码变化；若在这里把
# HEAD/status 冻进宏，后续不重跑 configure 的链接会继续携带旧章。生成器每次构建都会
# 运行，但只在内容变化时改写 .cpp，因此同一棵树的连续构建不会重编或重链。
set(CJ_RUNTIME_COMMIT_OVERRIDE "")
if (DEFINED CJ_RUNTIME_COMMIT AND NOT CJ_RUNTIME_COMMIT STREQUAL "")
    set(CJ_RUNTIME_COMMIT_OVERRIDE "${CJ_RUNTIME_COMMIT}")
endif()
set(CJ_RUNTIME_PROVENANCE_GENERATOR
    "${CMAKE_CURRENT_SOURCE_DIR}/build/cmake/GenerateRuntimeProvenance.cmake")
set(CJ_RUNTIME_PROVENANCE_SOURCE
    "${CMAKE_CURRENT_BINARY_DIR}/generated/RuntimeProvenance.cpp")
set(CJ_RUNTIME_PROVENANCE_COMMAND
    ${CMAKE_COMMAND}
    "-DREPOSITORY_DIR=${CMAKE_CURRENT_SOURCE_DIR}/.."
    "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}"
    "-DOUTPUT_FILE=${CJ_RUNTIME_PROVENANCE_SOURCE}"
    "-DCOMMIT_OVERRIDE=${CJ_RUNTIME_COMMIT_OVERRIDE}"
    -P "${CJ_RUNTIME_PROVENANCE_GENERATOR}")

# Seed the generated source so every CMake generator can inspect the object-library source list.
execute_process(
    COMMAND ${CJ_RUNTIME_PROVENANCE_COMMAND}
    RESULT_VARIABLE CJ_RUNTIME_PROVENANCE_CONFIGURE_RC)
if (NOT CJ_RUNTIME_PROVENANCE_CONFIGURE_RC EQUAL 0)
    message(FATAL_ERROR "initial runtime provenance generation failed")
endif()
add_custom_target(generate-runtime-provenance
    COMMAND ${CJ_RUNTIME_PROVENANCE_COMMAND}
    BYPRODUCTS "${CJ_RUNTIME_PROVENANCE_SOURCE}"
    COMMENT "Refreshing the runtime provenance stamp from the build-time tree state"
    VERBATIM)
set_source_files_properties("${CJ_RUNTIME_PROVENANCE_SOURCE}" PROPERTIES GENERATED TRUE)
add_library(runtime-provenance OBJECT "${CJ_RUNTIME_PROVENANCE_SOURCE}")
set_target_properties(runtime-provenance PROPERTIES POSITION_INDEPENDENT_CODE ON)
add_dependencies(runtime-provenance generate-runtime-provenance)

if (DISABLE_VERSION_CHECK MATCHES 1)
    add_definitions(-DDISABLE_VERSION_CHECK)
endif()

# add singal handle function for the coverage calculation
if (COV MATCHES 1)
    add_definitions(-DCOV_SIGNALHANDLE)
endif ()

link_directories(${DOPRA_LIBS})
link_directories(${CMAKE_LIBRARY_OUTPUT_DIRECTORY})
if (ANDROID_FLAG MATCHES 1)
    FILE(GLOB_RECURSE CLANG_LIB_FILES ${ANDROID_ROOT}/libclang_rt.builtins-aarch64-android.a)
    list(GET CLANG_LIB_FILES 0 FIRST_FILE)
    get_filename_component(CLANG_LIB_PARENT_DIR ${FIRST_FILE} DIRECTORY)
    link_directories(${CLANG_LIB_PARENT_DIR})
    set(CMAKE_SYSTEM_PROCESSOR "aarch64")
elseif (ANDROID_FLAG MATCHES 2)
    FILE(GLOB_RECURSE CLANG_LIB_FILES ${ANDROID_ROOT}/libclang_rt.builtins-x86_64-android.a)
    list(GET CLANG_LIB_FILES 0 FIRST_FILE)
    get_filename_component(CLANG_LIB_PARENT_DIR ${FIRST_FILE} DIRECTORY)
    link_directories(${CLANG_LIB_PARENT_DIR})
    set(CMAKE_SYSTEM_PROCESSOR "x86_64")
elseif (ANDROID_FLAG MATCHES 3)
    FILE(GLOB_RECURSE CLANG_LIB_FILES ${ANDROID_ROOT}/libclang_rt.builtins-arm-android.a)
    list(GET CLANG_LIB_FILES 0 FIRST_FILE)
    get_filename_component(CLANG_LIB_PARENT_DIR ${FIRST_FILE} DIRECTORY)
    link_directories(${CLANG_LIB_PARENT_DIR})
    set(CMAKE_SYSTEM_PROCESSOR "arm")
elseif (MACOS_FLAG MATCHES 1)
    if (CMAKE_OSX_SYSROOT)
        set(macos_sdk "${CMAKE_OSX_SYSROOT}")
    elseif (DEFINED ENV{SDKROOT} AND NOT "$ENV{SDKROOT}" STREQUAL "")
        set(macos_sdk "$ENV{SDKROOT}")
    else()
        execute_process(COMMAND xcrun --show-sdk-path OUTPUT_VARIABLE macos_sdk OUTPUT_STRIP_TRAILING_WHITESPACE)
    endif()
    link_directories("${macos_sdk}/usr/lib")
    if (NOT CMAKE_CROSSCOMPILING)
        link_directories(/usr/local/lib)
    endif()
    set(CMAKE_OSX_DEPLOYMENT_TARGET 12.0.0)
elseif (IOS_SIMULATOR_FLAG MATCHES 1 OR IOS_SIMULATOR_FLAG MATCHES 2)
    set(IOS_PLATFORM "SIMULATOR")
    set(IOS_PLATFORM_LOCATION "iPhoneSimulator.platform")
    set(CMAKE_IOS_SDK_ROOT "${CMAKE_OSX_SYSROOT}")
    set(CMAKE_OSX_DEPLOYMENT_TARGET "")
elseif (IOS_FLAG MATCHES 1)
    set(IOS ON)
    set(IOS_PLATFORM OS)
    set(IOS_PLATFORM_LOCATION "iPhoneOS.platform")
    set(CMAKE_IOS_SDK_ROOT "${CMAKE_OSX_SYSROOT}")
    set(CMAKE_OSX_DEPLOYMENT_TARGET "")
    set(CMAKE_SYSTEM_PROCESSOR "aarch64")
    message(STATUS "IOS_FLAG=${IOS_FLAG}: iOS real device (aarch64) config, force CMAKE_SYSTEM_PROCESSOR=${CMAKE_SYSTEM_PROCESSOR}, SDK=${CMAKE_IOS_SDK_ROOT}")
endif()
if (APPLE_CROSS_FROM_LINUX)
    # Darwin.cmake normally enables @rpath based on sw_vers, unavailable on Linux.
    set(CMAKE_SHARED_LIBRARY_RUNTIME_C_FLAG "-Wl,-rpath,")
    set(CMAKE_SHARED_LIBRARY_RUNTIME_CXX_FLAG "-Wl,-rpath,")
endif()

link_directories(${OHOS_LIB} ${OHOS_PUBLIC_LINK_DIRS})
# Only set this for a Release build paired with an approved Linux x86-64/glibc
# metadata producer. Native image retention on its own does not qualify C5.
# Use config.cmake's sanitizer flag: build.py passes the string None when unset.
set(_paired_fused_lookup_default OFF)
if ("$ENV{MRT_PAIRED_FUSED_LOOKUP}" STREQUAL "1")
    set(_paired_fused_lookup_default ON)
endif()
option(MRT_PAIRED_FUSED_LOOKUP "Enable fused MTable caching for an approved native producer pair"
       ${_paired_fused_lookup_default})
if (MRT_PAIRED_FUSED_LOOKUP AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT CMAKE_CROSSCOMPILING
    AND CMAKE_SYSTEM_PROCESSOR STREQUAL "x86_64" AND NOT MRT_TESTABLE_INTERNALS
    AND NOT MRT_GC_UNIT_TESTS AND NOT MRT_GC_UNIT_OHOS_HOST
    AND NOT ANDROID_FLAG AND NOT OHOS_FLAG AND NOT HWASAN_FLAG AND NOT ASAN_FLAG AND NOT COV
    AND NOT SANITIZER_SUPPORT_FLAG)
    add_compile_definitions("$<$<CONFIG:Release>:MRT_PAIRED_FUSED_LOOKUP_RELEASE>")
endif()

set(_cjcj_selfhost_diag_default ON)
if (SANITIZER_SUPPORT_FLAG MATCHES 1 OR GWPASAN_SUPPORT_FLAG MATCHES 1)
    set(_cjcj_selfhost_diag_default OFF)
endif()
option(CJCJ_SELFHOST_DIAG
    "Use the pure-Cangjie rt_diag package for Inspector, CpuProfiler, and Sanitizer cutover"
    ${_cjcj_selfhost_diag_default})
if (SANITIZER_SUPPORT_FLAG MATCHES 1 OR GWPASAN_SUPPORT_FLAG MATCHES 1)
    set(CJCJ_SELFHOST_DIAG OFF CACHE BOOL
        "Use the pure-Cangjie rt_diag package for Inspector, CpuProfiler, and Sanitizer cutover" FORCE)
endif()
include(${CMAKE_CURRENT_SOURCE_DIR}/src/CjcjSelfhost/CjcjSelfhost.cmake)

if (CJCJ_SELFHOST_SCHED)
    message(STATUS "CJCJ_SELFHOST_SCHED=ON: skipping libcangjie-thread.a link (pure-Cangjie rt_sched + rt_asm)")
    set(_cjcj_sched_hdr_root "${CMAKE_CURRENT_SOURCE_DIR}/src/CJThread/src")
    include_directories(
        "${_cjcj_sched_hdr_root}/aio/sock/include"
        "${_cjcj_sched_hdr_root}/base/external/include"
        "${_cjcj_sched_hdr_root}/base/log/include"
        "${_cjcj_sched_hdr_root}/base/mid/include"
        "${_cjcj_sched_hdr_root}/runtime/schedule/include"
        "${_cjcj_sched_hdr_root}/runtime/timer/include"
        "${_cjcj_sched_hdr_root}/runtime/waitqueue/include"
        "${_cjcj_sched_hdr_root}/sync/sema/include"
        "${_cjcj_sched_hdr_root}/syscall/include"
        "${_cjcj_sched_hdr_root}/syscall/include/linux")
    if (CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64")
        include_directories("${_cjcj_sched_hdr_root}/runtime/schedule/include/inner/gas/arm/arm64")
        set(_cjcj_ctx_hdr "${_cjcj_sched_hdr_root}/runtime/schedule/include/inner/gas/arm/arm64/cjthread_context.h")
    else()
        include_directories("${_cjcj_sched_hdr_root}/runtime/schedule/include/inner/gas/x86/x86_64")
        set(_cjcj_ctx_hdr "${_cjcj_sched_hdr_root}/runtime/schedule/include/inner/gas/x86/x86_64/cjthread_context.h")
    endif()
    file(MAKE_DIRECTORY "${CMAKE_OUTPUT_DIRECTORY}/include")
    file(COPY
        "${_cjcj_sched_hdr_root}/aio/sock/include/sock.h"
        "${_cjcj_sched_hdr_root}/base/external/include/external.h"
        "${_cjcj_sched_hdr_root}/base/log/include/log.h"
        "${_cjcj_sched_hdr_root}/base/mid/include/mid.h"
        "${_cjcj_sched_hdr_root}/base/mid/include/schedule_rename.h"
        "${_cjcj_sched_hdr_root}/base/mid/include/schedule_rename_part2.h"
        "${_cjcj_sched_hdr_root}/runtime/schedule/include/schedule.h"
        "${_cjcj_sched_hdr_root}/runtime/timer/include/timer.h"
        "${_cjcj_sched_hdr_root}/runtime/waitqueue/include/waitqueue.h"
        "${_cjcj_sched_hdr_root}/sync/sema/include/sema.h"
        "${_cjcj_sched_hdr_root}/syscall/include/mrt_syscall_common.h"
        "${_cjcj_sched_hdr_root}/syscall/include/linux/mrt_syscall.h"
        "${_cjcj_ctx_hdr}"
        DESTINATION "${CMAKE_OUTPUT_DIRECTORY}/include")
endif()

add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/src)
target_sources(cangjie-runtime PRIVATE $<TARGET_OBJECTS:runtime-provenance>)
cjcj_selfhost_attach(cangjie-runtime)
if (MRT_GC_UNIT_OHOS_HOST)
    # OHOS normally gets these definitions from platform-only components.
    # Keep the native-host substitutes in the test tree and in this product SO
    # only; the default product source list and link surface remain unchanged.
    target_sources(cangjie-runtime PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/gc_unit/ohos_host/ohos_host_stubs.cpp)
endif()
if (ANDROID_FLAG MATCHES 0 AND OHOS_FLAG MATCHES 0 AND WINDOWS_FLAG MATCHES 0 AND MACOS_FLAG MATCHES 0 AND IOS_FLAG MATCHES 0 AND IOS_SIMULATOR_FLAG MATCHES 0)
if (CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64")
    set(LINK_SCRIPTS "-Wl,-T${CMAKE_CURRENT_SOURCE_DIR}/build/lds/aarch64_linux/cjnative_runtime.lds")
    add_library(cjNativeStartAndEnd OBJECT ${CMAKE_CURRENT_SOURCE_DIR}/src/arch/aarch64_linux/CjNativeRuntimeStartAndEnd.S)
elseif (CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64")
    set(LINK_SCRIPTS "-Wl,-T${CMAKE_CURRENT_SOURCE_DIR}/build/lds/x86_64_linux/cjnative_runtime.lds")
    add_library(cjNativeStartAndEnd OBJECT ${CMAKE_CURRENT_SOURCE_DIR}/src/arch/x86_64_linux/CjNativeRuntimeStartAndEnd.S)
endif()
endif()

if (MACOS_FLAG MATCHES 1 OR IOS_FLAG MATCHES 1 OR IOS_SIMULATOR_FLAG MATCHES 1 OR IOS_SIMULATOR_FLAG MATCHES 2)
    set(COMMON_LINK_FLAGS "-rdynamic")
else()
    set(COMMON_LINK_FLAGS "-Wl,-z,relro -Wl,-z,now -Wl,-z,noexecstack -Wl,--gc-sections \
        -Wl,-Bsymbolic -Wl,--no-undefined -rdynamic ${LINK_SCRIPTS}")
endif()

if (COV MATCHES 1)
    set_target_properties(cangjie-runtime PROPERTIES LINK_FLAGS "${COMMON_LINK_FLAGS} ${CMAKE_COV_FLAGS}")
    target_compile_definitions(cangjie-runtime PUBLIC COMPILE_DYNAMIC)
    target_compile_options(cangjie-runtime PUBLIC "SHELL:${CMAKE_COV_FLAGS}")
    target_compile_options(Base PUBLIC "SHELL:${CMAKE_COV_FLAGS}")
    target_compile_options(CjFile PUBLIC "SHELL:${CMAKE_COV_FLAGS}")
    target_compile_options(Common PUBLIC "SHELL:${CMAKE_COV_FLAGS}")
    target_compile_options(Exception PUBLIC "SHELL:${CMAKE_COV_FLAGS}")
    target_compile_options(Heap PUBLIC "SHELL:${CMAKE_COV_FLAGS}")
    target_compile_options(Loader PUBLIC "SHELL:${CMAKE_COV_FLAGS}")
    target_compile_options(Mutator PUBLIC "SHELL:${CMAKE_COV_FLAGS}")
    target_compile_options(ObjectModel PUBLIC "SHELL:${CMAKE_COV_FLAGS}")
    target_compile_options(Inspector PUBLIC "SHELL:${CMAKE_COV_FLAGS}")
    target_compile_options(Signal PUBLIC "SHELL:${CMAKE_COV_FLAGS}")
    target_compile_options(BinaryFile PUBLIC "SHELL:${CMAKE_COV_FLAGS}")
    target_compile_options(CjFileLoader PUBLIC "SHELL:${CMAKE_COV_FLAGS}")
    target_compile_options(UnwindStack PUBLIC "SHELL:${CMAKE_COV_FLAGS}")
    target_compile_options(Sync PUBLIC "SHELL:${CMAKE_COV_FLAGS}")
    target_compile_options(CjSemanticVersion PUBLIC "SHELL:${CMAKE_COV_FLAGS}")
    target_compile_options(CpuProfiler PUBLIC "SHELL:${CMAKE_COV_FLAGS}")
    target_compile_options(cjthreadmodel PUBLIC "SHELL:${CMAKE_COV_FLAGS}")
else ()
    target_compile_definitions(cangjie-runtime PUBLIC COMPILE_DYNAMIC)
    if (WINDOWS_FLAG MATCHES 1)
        set_target_properties(cangjie-runtime PROPERTIES LINK_FLAGS " -Wl,--gc-sections")
    elseif (WINDOWS_FLAG MATCHES 0)
        set_target_properties(cangjie-runtime PROPERTIES LINK_FLAGS "${COMMON_LINK_FLAGS}")
        target_compile_definitions(cangjie-runtime PUBLIC COMPILE_DYNAMIC)
    endif ()
endif ()

# Difference in Windows: remove signal module
# Signal processing use sigaction() as signal-catching function currently, it`s linux related, which can get context when signal was triggered. In Windows, signal() is the only function we can use, but there is no context.
if (WINDOWS_FLAG MATCHES 1)
    list(APPEND LINK_LIBS "Base" "Common" "Loader" "Inspector" "Exception" "Heap" "Mutator" "ObjectModel" "UnwindStack"
    "BinaryFile" "CjFile" "CjFileLoader" "CjSemanticVersion" "Sync" "dbghelp" "ws2_32" "shlwapi" "CpuProfiler" "Interpreter" ${SANITIZER_LIB})
elseif (WINDOWS_FLAG MATCHES 0)
    list(APPEND LINK_LIBS "Base" "Common" "Loader" "Inspector" "Exception" "Heap" "Mutator" "ObjectModel" "UnwindStack" "Signal"
    "BinaryFile" "CjFile" "CjFileLoader" "CjSemanticVersion" "Sync" "CpuProfiler" "Interpreter" ${SANITIZER_LIB})
endif()

if (CJCJ_SELFHOST_SCHED)
    list(APPEND LINK_LIBS "cjthreadmodel")
elseif (MACOS_FLAG MATCHES 1 OR IOS_FLAG MATCHES 1 OR IOS_SIMULATOR_FLAG MATCHES 1 OR IOS_SIMULATOR_FLAG MATCHES 2)
    list(APPEND LINK_LIBS "cjthreadmodel" "cangjie-thread")
else()
    list(APPEND LINK_LIBS "cjthreadmodel" "-Wl,--whole-archive" "cangjie-thread" "-Wl,--no-whole-archive")
endif()

if (ASAN_FLAG MATCHES 1)
    list(APPEND LINK_LIBS "-fsanitize=address")
endif()

if (HWASAN_FLAG MATCHES 1)
    list(APPEND LINK_LIBS "-shared-libsan -fsanitize=hwaddress -fno-emulated-tls -fno-lto -fno-sanitize=cfi -mllvm -hwasan-globals=0 -fno-whole-program-vtables")
endif()

if (ANDROID_FLAG MATCHES 1)
    list(APPEND LINK_LIBS "clang_rt.builtins-aarch64-android")
endif()
if (ANDROID_FLAG MATCHES 2)
    list(APPEND LINK_LIBS "clang_rt.builtins-x86_64-android")
endif()
if (ANDROID_FLAG MATCHES 3)
    list(APPEND LINK_LIBS "clang_rt.builtins-arm-android")
endif()

if (OHOS_FLAG MATCHES 0 AND WINDOWS_FLAG MATCHES 0) # linux
    if (COV MATCHES 1) # linux - cov
        target_link_libraries(cangjie-runtime "-Wl,--start-group -Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/src/local_export.map"
            "-lstdc++ -lpthread -ldl" ${LINK_LIBS} "cjNativeStartAndEnd" "-Wl,--end-group")
    else ()
        if (ANDROID_FLAG IN_LIST ANDROID_FLAG_LIST) # android
            if (ANDROID_FLAG MATCHES 3) # arm
                target_link_libraries(cangjie-runtime
                    "-Wl,--start-group -Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/src/arm_local_export.map"
                    ${LINK_LIBS} "-Wl,--end-group -nodefaultlibs -Wl,-Bdynamic -lc++ -lunwind -lm -lc -ldl -landroid -llog")
            else()
                target_link_libraries(cangjie-runtime
                    "-Wl,--start-group -Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/src/local_export.map"
                    ${LINK_LIBS} "-Wl,--end-group -nodefaultlibs -Wl,-Bdynamic -lc++ -lunwind -lm -lc -ldl -landroid -llog")
            endif()
        elseif (MACOS_FLAG MATCHES 1 OR IOS_FLAG MATCHES 1 OR IOS_SIMULATOR_FLAG MATCHES 1 OR IOS_SIMULATOR_FLAG MATCHES 2) # macos,ios
            target_link_libraries(cangjie-runtime ${LINK_LIBS} "-Wl,-no_compact_unwind -nodefaultlibs -lc++ -lm -lc -lpthread -ldl")
        else() # normal
            target_link_libraries(cangjie-runtime "-Wl,--start-group -Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/src/${EXPORT_MAP}"
                ${LINK_LIBS} "cjNativeStartAndEnd" "-Wl,--end-group -nodefaultlibs -Wl,-Bdynamic -lstdc++ -lm -lc -lgcc_s -lpthread -ldl")
        endif()
    endif ()
elseif (OHOS_FLAG IN_LIST OHOS_FLAG_LIST AND WINDOWS_FLAG MATCHES 0) # OHOS
    target_link_libraries(cangjie-runtime "-Wl,--start-group -Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/src/${EXPORT_MAP}"
        "-lc++" ${LINK_LIBS} "-Wl,--end-group -lunwind -lclang_rt.builtins -lhilog_ndk.z -lhitrace_ndk.z")
elseif (OHOS_FLAG MATCHES 0 AND WINDOWS_FLAG MATCHES 1) # Windows
    set(WINDOWS_EXPORT_DEFINITION "${CMAKE_CURRENT_SOURCE_DIR}/src/windows_x86_64_exports.def")
    set(WINDOWS_EXPORT_DEFINITION_RAW "${CMAKE_CURRENT_BINARY_DIR}/windows_x86_64_exports.raw.def")
    set(WINDOWS_EXPORT_GENERATOR "${CMAKE_CURRENT_SOURCE_DIR}/build/generate_windows_exports.py")
    set(WINDOWS_EXPORT_RETIRED "${CMAKE_CURRENT_SOURCE_DIR}/src/windows_retired_exports.def")
    set(WINDOWS_EXPORT_LINK_DEFINITION "${CMAKE_CURRENT_BINARY_DIR}/windows_x86_64_exports.link.def")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${WINDOWS_EXPORT_DEFINITION}" "${WINDOWS_EXPORT_RETIRED}" "${WINDOWS_EXPORT_GENERATOR}")
    execute_process(COMMAND "${Python3_EXECUTABLE}" "${WINDOWS_EXPORT_GENERATOR}" link-definition
        "${WINDOWS_EXPORT_DEFINITION}" "${WINDOWS_EXPORT_LINK_DEFINITION}"
        --retired "${WINDOWS_EXPORT_RETIRED}" RESULT_VARIABLE WINDOWS_EXPORT_LINK_RESULT)
    if (NOT WINDOWS_EXPORT_LINK_RESULT EQUAL 0)
        message(FATAL_ERROR "Windows historical export link definition failed: ${WINDOWS_EXPORT_LINK_RESULT}")
    endif()
    target_sources(cangjie-runtime PRIVATE "${WINDOWS_EXPORT_LINK_DEFINITION}")
    target_link_libraries(cangjie-runtime PRIVATE "-Wl,--start-group"
        "-Wl,--export-all-symbols,--output-def=${WINDOWS_EXPORT_DEFINITION_RAW}"
        "-lc++" "-lc++abi" "-lunwind" ${LINK_LIBS} "-Wl,--end-group -Wl,--no-insert-timestamp")
    set_property(TARGET cangjie-runtime APPEND PROPERTY LINK_DEPENDS
        "${WINDOWS_EXPORT_DEFINITION}" "${WINDOWS_EXPORT_GENERATOR}" "${WINDOWS_EXPORT_RETIRED}"
        "${WINDOWS_EXPORT_LINK_DEFINITION}"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/windows_export_references.json")
endif ()


# setting for cjthread trace
if (RUNTIME_TRACE_FLAG MATCHES 1)
    set(CANGJIE_TRACE_STUB "${CMAKE_CURRENT_BINARY_DIR}/generated/cangjie_trace_stub.c")
    if (NOT EXISTS "${CANGJIE_TRACE_STUB}")
        file(WRITE "${CANGJIE_TRACE_STUB}" "")
    endif()
    add_library(cangjie-trace SHARED "${CANGJIE_TRACE_STUB}")
    if (MACOS_FLAG MATCHES 1 OR IOS_FLAG MATCHES 1 OR IOS_SIMULATOR_FLAG MATCHES 1 OR IOS_SIMULATOR_FLAG MATCHES 2)
        target_link_libraries(cangjie-trace PRIVATE "-Wl,-force_load" "${DOPRA_LIBS}/libcjthread-trace.a" cangjie-runtime)
    elseif(WINDOWS_FLAG MATCHES 1)
        target_link_libraries(cangjie-trace PRIVATE "-Wl,--whole-archive" cjthread-trace "-Wl,--no-whole-archive" cangjie-runtime)
        target_link_options(cangjie-trace PRIVATE "-Wl,--no-insert-timestamp")
    else()
        target_link_libraries(cangjie-trace PRIVATE "-Wl,--whole-archive" cjthread-trace "-Wl,--no-whole-archive")
        target_link_options(cangjie-trace PRIVATE "-Wl,-z,relro" "-Wl,-z,now")
    endif()
    install(TARGETS cangjie-trace DESTINATION runtime/lib/${TARGET_ARCH}${SANITIZER_SUBPATH})
endif()

install(TARGETS cangjie-runtime DESTINATION runtime/lib/${TARGET_ARCH}${SANITIZER_SUBPATH})

# Compiler copies of the generated ABI header must match these compiled assertions.
add_custom_target(runtime-layout-check ALL
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/generate-runtime-layout.py"
    VERBATIM)
add_dependencies(cangjie-runtime runtime-layout-check)

install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/src/RuntimeConfig.h
        ${CMAKE_CURRENT_SOURCE_DIR}/src/Cangjie.h
        ${CMAKE_CURRENT_SOURCE_DIR}/include/CangjieRuntimeLayout.h
        ${CMAKE_CURRENT_SOURCE_DIR}/include/Interpreter/RuntimeAPI.h
        ${CMAKE_CURRENT_SOURCE_DIR}/include/Interpreter/RTInterface.h
        DESTINATION include)

if (EULER_FLAG MATCHES 1)
    install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/build/scripts/envsetup.sh DESTINATION runtime)
endif()

if (WINDOWS_FLAG MATCHES 1)
    add_library(cjstart OBJECT ${CMAKE_CURRENT_SOURCE_DIR}/src/arch/x86_64_windows/Cjstart.S)
    # Separate from cjstart.o: executables must not acquire a reference to the
    # DLL CRT entry. The paired compiler links this object only for DLL output.
    add_library(cjstartdllentry OBJECT ${CMAKE_CURRENT_SOURCE_DIR}/src/arch/x86_64_windows/CjDllEntry.S)
    install(PROGRAMS $<TARGET_OBJECTS:cjstartdllentry>
            RENAME cjstartdllentry.o DESTINATION lib/${TARGET_ARCH})
elseif (MACOS_FLAG MATCHES 1)
    if (CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64")
        add_library(cjstart OBJECT ${CMAKE_CURRENT_SOURCE_DIR}/src/arch/x86_64_macos/Cjstart.S)
    else()
        add_library(cjstart OBJECT ${CMAKE_CURRENT_SOURCE_DIR}/src/arch/aarch64_macos/Cjstart.S)
    endif()
elseif (IOS_FLAG MATCHES 1 OR IOS_SIMULATOR_FLAG MATCHES 1 OR IOS_SIMULATOR_FLAG MATCHES 2)
    if (CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64")
        add_library(cjstart OBJECT ${CMAKE_CURRENT_SOURCE_DIR}/src/arch/x86_64_ios/Cjstart.S)
    else()
        if (IOS_SIMULATOR_FLAG MATCHES 2)
            add_library(cjstart OBJECT ${CMAKE_CURRENT_SOURCE_DIR}/src/arch/x86_64_ios/Cjstart.S)
        else ()
            add_library(cjstart OBJECT ${CMAKE_CURRENT_SOURCE_DIR}/src/arch/aarch64_ios/Cjstart.S)
        endif()
    endif()
elseif (CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64")
    add_library(cjstart OBJECT ${CMAKE_CURRENT_SOURCE_DIR}/src/arch/aarch64_linux/Cjstart.S)
    install(PROGRAMS ${CMAKE_CURRENT_SOURCE_DIR}/build/lds/aarch64_linux/discard_eh_frame.lds
            DESTINATION lib/${TARGET_ARCH})
    if (OHOS_FLAG IN_LIST OHOS_FLAG_LIST)
    add_library(cjpgo OBJECT ${CMAKE_CURRENT_SOURCE_DIR}/src/arch/aarch64_linux/Cjpgo.S)
    install(PROGRAMS $<TARGET_OBJECTS:cjpgo>
        RENAME cjpgo.o
        DESTINATION lib/${TARGET_ARCH})
    endif()
elseif (CMAKE_SYSTEM_PROCESSOR MATCHES "arm")
    add_library(cjstart OBJECT ${CMAKE_CURRENT_SOURCE_DIR}/src/arch/arm_linux/Cjstart.S)
    install(PROGRAMS ${CMAKE_CURRENT_SOURCE_DIR}/build/lds/arm_linux/discard_eh_frame.lds
        DESTINATION lib/${TARGET_ARCH})
else()
    add_library(cjstart OBJECT ${CMAKE_CURRENT_SOURCE_DIR}/src/arch/x86_64_linux/Cjstart.S)
    install(PROGRAMS ${CMAKE_CURRENT_SOURCE_DIR}/build/lds/x86_64_linux/discard_eh_frame.lds
            DESTINATION lib/${TARGET_ARCH})
    if (OHOS_FLAG IN_LIST OHOS_FLAG_LIST)
    add_library(cjpgo OBJECT ${CMAKE_CURRENT_SOURCE_DIR}/src/arch/x86_64_linux/Cjpgo.S)
    install(PROGRAMS $<TARGET_OBJECTS:cjpgo>
        RENAME cjpgo.o
        DESTINATION lib/${TARGET_ARCH})
    endif()
endif()
install(PROGRAMS $<TARGET_OBJECTS:cjstart>
        RENAME cjstart.o
        DESTINATION lib/${TARGET_ARCH})

# Resolve the installation prefix when cmake --install executes: build.py may
# override the configured prefix, and packaging may prepend DESTDIR. Keep tool
# failures visible to the normal install caller instead of accepting a partial
# archive/package.
function(install_runtime_postprocess component program relative_path)
    set(arguments "")
    foreach(argument IN LISTS ARGN)
        string(APPEND arguments " \"${argument}\"")
    endforeach()
    install(CODE "
        execute_process(COMMAND \"${program}\"${arguments}
            \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${relative_path}\"
            RESULT_VARIABLE postprocess_result)
        if(NOT \"\${postprocess_result}\" STREQUAL \"0\")
            message(FATAL_ERROR \"${program}: ${relative_path}: \${postprocess_result}\")
        endif()"
        COMPONENT ${component})
endfunction()

set(STRIP_PROGRAM "${CMAKE_STRIP}")
if (NOT STRIP_PROGRAM)
    set(STRIP_PROGRAM strip)
endif()

if (CMAKE_BUILD_TYPE MATCHES "^(Release|MinSizeRel)$")
    message("strip: ${CMAKE_INSTALL_PREFIX}")
    if(OHOS_FLAG IN_LIST OHOS_FLAG_LIST)
        # System installed `strip` may not support aarch64 targets. We use llvm-strip in OHOS toolchain.
        if (OHOS_PUBLIC_SDK)
            set(STRIP_PROGRAM "${OHOS_PUBLIC_SDK}/llvm/bin/llvm-strip")
        elseif (CMAKE_HOST_SYSTEM_NAME MATCHES "Windows")
            set(STRIP_PROGRAM $ENV{OHOS_ROOT}/prebuilts/clang/ohos/windows-x86_64/llvm/bin/llvm-strip)
        elseif (CMAKE_HOST_SYSTEM_NAME MATCHES "Linux")
            set(STRIP_PROGRAM $ENV{OHOS_ROOT}/prebuilts/clang/ohos/linux-x86_64/llvm/bin/llvm-strip)
        elseif (CMAKE_HOST_SYSTEM_NAME MATCHES "Darwin")
            set(STRIP_PROGRAM $ENV{OHOS_ROOT}/prebuilts/clang/ohos/${CMAKE_HOST_SYSTEM_NAME}-${CMAKE_HOST_SYSTEM_PROCESSOR}/llvm/bin/llvm-strip)
        endif()
    endif()
    if (ANDROID_FLAG IN_LIST ANDROID_FLAG_LIST)
        if (CMAKE_HOST_SYSTEM_NAME MATCHES "Darwin")
            set(STRIP_PROGRAM $ENV{ANDROID_ROOT}/llvm/prebuilt/darwin-x86_64/bin/llvm-strip)
        else()
            set(STRIP_PROGRAM $ENV{ANDROID_ROOT}/llvm/prebuilt/linux-x86_64/bin/llvm-strip)
        endif()
    endif()
    if (WINDOWS_FLAG MATCHES 1)
        install_runtime_postprocess(cangjie-runtime "${STRIP_PROGRAM}"
            "runtime/lib/${TARGET_ARCH}/libcangjie-runtime.dll" -p)
        if (ASAN_SUPPORT_FLAG MATCHES 0)
        install_runtime_postprocess(cjfilt "${STRIP_PROGRAM}"
            "bin/cjfilt.exe")
        endif()
        if (RUNTIME_TRACE_FLAG MATCHES 1)
        install_runtime_postprocess(cangjie-trace "${STRIP_PROGRAM}"
            "runtime/lib/${TARGET_ARCH}/libcangjie-trace.dll" -p)
        endif()
    elseif (APPLE_CROSS_FROM_LINUX)
        # Strip before ld64.lld signs arm64 images. Installation must not rewrite them.
        foreach(image cangjie-runtime cangjie-trace cjfilt)
            if (TARGET ${image})
                target_link_options(${image} PRIVATE "-Wl,-x,-S")
            endif()
        endforeach()
    elseif (MACOS_FLAG MATCHES 1 OR IOS_FLAG MATCHES 1 OR IOS_SIMULATOR_FLAG MATCHES 1 OR IOS_SIMULATOR_FLAG MATCHES 2)
        install_runtime_postprocess(cangjie-runtime "${STRIP_PROGRAM}"
            "runtime/lib/${TARGET_ARCH}/libcangjie-runtime.dylib" -x)
        if (ASAN_SUPPORT_FLAG MATCHES 0)
        if (IOS_FLAG MATCHES 1 OR IOS_SIMULATOR_FLAG MATCHES 1 OR IOS_SIMULATOR_FLAG MATCHES 2)
            # CMake installs iOS executables as bundles, including simulator
            # targets. Postprocess the installed executable inside that bundle.
            install_runtime_postprocess(cjfilt "${STRIP_PROGRAM}"
                "bin/$<TARGET_BUNDLE_DIR_NAME:cjfilt>/$<TARGET_FILE_NAME:cjfilt>" -x)
        else()
            install_runtime_postprocess(cjfilt "${STRIP_PROGRAM}"
                "bin/cjfilt" -x)
        endif()
        endif()
        if (RUNTIME_TRACE_FLAG MATCHES 1)
        install_runtime_postprocess(cangjie-trace "${STRIP_PROGRAM}"
            "runtime/lib/${TARGET_ARCH}/libcangjie-trace.dylib" -x)
        endif()
    else()
        install_runtime_postprocess(cangjie-runtime "${STRIP_PROGRAM}"
            "runtime/lib/${TARGET_ARCH}${SANITIZER_SUBPATH}/libcangjie-runtime.so")
        install_runtime_postprocess(cjstart "${STRIP_PROGRAM}"
            "lib/${TARGET_ARCH}/cjstart.o" -g)
        if (OHOS_FLAG IN_LIST OHOS_FLAG_LIST)
        install_runtime_postprocess(cangjie-demangle "${STRIP_PROGRAM}"
            "runtime/lib/${TARGET_ARCH}/libcangjie-demangle.so")
        install_runtime_postprocess(cjpgo "${STRIP_PROGRAM}"
            "lib/${TARGET_ARCH}/cjpgo.o" -g)
        endif()
        if (ASAN_SUPPORT_FLAG MATCHES 0)
        install_runtime_postprocess(cjfilt "${STRIP_PROGRAM}"
            "bin/cjfilt")
        endif()
        if (RUNTIME_TRACE_FLAG MATCHES 1)
        install_runtime_postprocess(cangjie-trace "${STRIP_PROGRAM}"
            "runtime/lib/${TARGET_ARCH}${SANITIZER_SUBPATH}/libcangjie-trace.so")
        endif()
    endif()
endif () # CMAKE_BUILD_TYPE MATCHES "^(Release|MinSizeRel)$"


if (IOS_FLAG MATCHES 1 OR IOS_SIMULATOR_FLAG MATCHES 1 OR IOS_SIMULATOR_FLAG MATCHES 2 OR WINDOWS_FLAG MATCHES 1
    OR MACOS_FLAG MATCHES 1 OR (ANDROID_FLAG MATCHES 0 AND OHOS_FLAG MATCHES 0))
    add_library(cangjie-runtime-static STATIC)
    target_sources(cangjie-runtime-static PRIVATE $<TARGET_OBJECTS:runtime-provenance>)
    cjcj_selfhost_attach(cangjie-runtime-static)
    if (WINDOWS_FLAG MATCHES 1)
        target_sources(cangjie-runtime-static PRIVATE
            $<TARGET_OBJECTS:runtime>
            $<TARGET_OBJECTS:Base>
            $<TARGET_OBJECTS:CjFile>
            $<TARGET_OBJECTS:Common>
            $<TARGET_OBJECTS:Exception>
            $<TARGET_OBJECTS:Heap>
            $<TARGET_OBJECTS:Loader>
            $<TARGET_OBJECTS:Inspector>
            $<TARGET_OBJECTS:Mutator>
            $<TARGET_OBJECTS:ObjectModel>
            $<TARGET_OBJECTS:BinaryFile>
            $<TARGET_OBJECTS:CjFileLoader>
            $<TARGET_OBJECTS:UnwindStack>
            $<TARGET_OBJECTS:Sync>
            $<TARGET_OBJECTS:cjthreadmodel>
            $<TARGET_OBJECTS:CjSemanticVersion>
            $<TARGET_OBJECTS:CpuProfiler>
            $<TARGET_OBJECTS:Interpreter>
            ${SANITIZER_LIB_STATIC}
        )
    else()
        target_sources(cangjie-runtime-static PRIVATE
            $<TARGET_OBJECTS:runtime>
            $<TARGET_OBJECTS:Base>
            $<TARGET_OBJECTS:CjFile>
            $<TARGET_OBJECTS:Common>
            $<TARGET_OBJECTS:Exception>
            $<TARGET_OBJECTS:Heap>
            $<TARGET_OBJECTS:Loader>
            $<TARGET_OBJECTS:Inspector>
            $<TARGET_OBJECTS:Mutator>
            $<TARGET_OBJECTS:ObjectModel>
            $<TARGET_OBJECTS:Signal>
            $<TARGET_OBJECTS:BinaryFile>
            $<TARGET_OBJECTS:CjFileLoader>
            $<TARGET_OBJECTS:UnwindStack>
            $<TARGET_OBJECTS:Sync>
            $<TARGET_OBJECTS:cjthreadmodel>
            $<TARGET_OBJECTS:CjSemanticVersion>
            $<TARGET_OBJECTS:CpuProfiler>
            $<TARGET_OBJECTS:Interpreter>
            ${SANITIZER_LIB_STATIC}
        )
    endif()
    if (DEFINED _apple_cjthread)
        add_custom_command(TARGET cangjie-runtime-static POST_BUILD
            COMMAND ${_apple_cjthread} apple_static_lib
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" VERBATIM)
    elseif (IOS_FLAG MATCHES 1)
        add_custom_command(TARGET cangjie-runtime-static POST_BUILD
            COMMAND sh build/build_cjthread.sh -p ios_cangjie ${CMAKE_BUILD_TYPE} STATIC ${CJTHREAD_SAN_PRARM} ${OTHER_DEFINITIONS} ${CMAKE_INSTALL_PREFIX} ${TARGET_ARCH} "apple_static_lib" WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
            VERBATIM
        )
    elseif (IOS_SIMULATOR_FLAG MATCHES 2)
        add_custom_command(TARGET cangjie-runtime-static POST_BUILD
            COMMAND sh ${CMAKE_SOURCE_DIR}/build/build_cjthread.sh -p ios_simulator_x86_64_cangjie ${CMAKE_BUILD_TYPE} STATIC ${CJTHREAD_SAN_PRARM} ${OTHER_DEFINITIONS} ${CMAKE_INSTALL_PREFIX} ${TARGET_ARCH} "apple_static_lib" WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
            VERBATIM
        )
    elseif (IOS_SIMULATOR_FLAG MATCHES 1)
        add_custom_command(TARGET cangjie-runtime-static POST_BUILD
            COMMAND sh ${CMAKE_SOURCE_DIR}/build/build_cjthread.sh -p ios_simulator_aarch64_cangjie ${CMAKE_BUILD_TYPE} STATIC ${CJTHREAD_SAN_PRARM} ${OTHER_DEFINITIONS} ${CMAKE_INSTALL_PREFIX} ${TARGET_ARCH} "apple_static_lib" WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
            VERBATIM
        )
    endif()
    install(TARGETS cangjie-runtime-static ARCHIVE DESTINATION lib/${TARGET_ARCH}${SANITIZER_SUBPATH})
    set_target_properties(cangjie-runtime-static PROPERTIES OUTPUT_NAME "cangjie-runtime")

    if((CMAKE_BUILD_TYPE MATCHES "Release" OR CMAKE_BUILD_TYPE MATCHES "MinSizeRel") AND NOT (WINDOWS_FLAG MATCHES 1))
        if (MACOS_FLAG MATCHES 1 OR IOS_FLAG MATCHES 1 OR IOS_SIMULATOR_FLAG MATCHES 1 OR IOS_SIMULATOR_FLAG MATCHES 2)
        install_runtime_postprocess(cangjie-runtime "${STRIP_PROGRAM}"
            "lib/${TARGET_ARCH}${SANITIZER_SUBPATH}/libcangjie-runtime.a" -x)
        else()
        install_runtime_postprocess(cangjie-runtime "${STRIP_PROGRAM}"
            "lib/${TARGET_ARCH}${SANITIZER_SUBPATH}/libcangjie-runtime.a" -D --strip-unneeded)
        endif()
    endif()
endif()

# ── slot-type discipline gate ────────────────────────────────────────────────
# 22615583 added runtime/tests/slot_type_split_compile_probe.cpp and nothing ever
# compiled it; the same is true of all seven runtime/tests/run_*.sh probes (grep:
# 0 references outside themselves). A guard that is present but never runs looks
# exactly like a guard that passes, so this wires the probe into the build that
# everyone already does instead of adding a parallel gate nobody invokes.
#
# Three arms, because a non-zero exit does NOT distinguish "the type stopped it"
# from "the include path was wrong" -- both fail. Every negative therefore also
# has to name the symbol the discipline is supposed to hide.
#
# Cost: one try_compile per arm at configure time only.
# ── runtime/tests accounting ─────────────────────────────────────────────────
# Every file under tests/ must appear in tests/PROBES.manifest with a status.
# This does not force a probe to run -- it forces someone to say, on one line,
# that it does not. Adding an unrun probe stays possible; adding one *silently*
# does not, which is how this directory reached 21 items with 1 of them running.
#
# Deliberately a pure name-vs-manifest diff: it can only fire when a file is added
# or removed without touching the manifest, so it cannot become a noise source.
set(TESTS_MANIFEST ${CMAKE_CURRENT_SOURCE_DIR}/tests/PROBES.manifest)
if (EXISTS ${TESTS_MANIFEST})
    file(STRINGS ${TESTS_MANIFEST} MANIFEST_LINES REGEX "^[A-Za-z]")
    set(MANIFEST_FILES "")
    set(N_CONFIGURE 0)
    set(N_MANUAL 0)
    set(N_ORPHAN 0)
    foreach(line IN LISTS MANIFEST_LINES)
        string(REGEX MATCH "^([^ \t]+)[ \t]+([^ \t]+)" _m "${line}")
        list(APPEND MANIFEST_FILES "${CMAKE_MATCH_1}")
        if (CMAKE_MATCH_2 STREQUAL "configure")
            math(EXPR N_CONFIGURE "${N_CONFIGURE}+1")
        elseif (CMAKE_MATCH_2 STREQUAL "manual")
            math(EXPR N_MANUAL "${N_MANUAL}+1")
        elseif (CMAKE_MATCH_2 STREQUAL "orphan")
            math(EXPR N_ORPHAN "${N_ORPHAN}+1")
        else()
            message(FATAL_ERROR
                "PROBES.manifest: '${CMAKE_MATCH_1}' has unknown status '${CMAKE_MATCH_2}' "
                "(expected configure|manual|orphan).")
        endif()
        if (NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/${CMAKE_MATCH_1})
            message(FATAL_ERROR
                "PROBES.manifest lists '${CMAKE_MATCH_1}', which no longer exists. Remove the "
                "line deliberately -- a stale manifest hides the next unrun probe.")
        endif()
    endforeach()

    file(GLOB TESTS_PRESENT RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}/tests
         ${CMAKE_CURRENT_SOURCE_DIR}/tests/*.cpp
         ${CMAKE_CURRENT_SOURCE_DIR}/tests/*.cj
         ${CMAKE_CURRENT_SOURCE_DIR}/tests/*.sh)
    # Directories too. The first version globbed only *.cpp/*.cj/*.sh, so tests/gc_unit
    # -- a whole test suite behind a default-OFF option -- was invisible to the very
    # check meant to account for this directory, and any future tests/<subdir>/ would
    # have been just as invisible. A blind spot in the accounting is the thing the
    # accounting exists to prevent.
    file(GLOB TESTS_ENTRIES RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}/tests
         LIST_DIRECTORIES true ${CMAKE_CURRENT_SOURCE_DIR}/tests/*)
    foreach(e IN LISTS TESTS_ENTRIES)
        if (IS_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/tests/${e})
            list(APPEND TESTS_PRESENT "${e}")
        endif()
    endforeach()
    foreach(f IN LISTS TESTS_PRESENT)
        list(FIND MANIFEST_FILES "${f}" idx)
        if (idx EQUAL -1)
            message(FATAL_ERROR
                "runtime/tests/${f} is not in tests/PROBES.manifest. Add a line saying whether "
                "anything runs it (configure|manual|orphan) and what it needs. A probe nobody "
                "runs is indistinguishable from a probe that passes.")
        endif()
    endforeach()

    # Print the debt, not just PASS: orphan>0 is a standing bill, and a number that
    # nobody ever sees is a number nobody ever pays.
    message(STATUS
        "TESTS_MANIFEST=PASS configure=${N_CONFIGURE} manual=${N_MANUAL} orphan=${N_ORPHAN} "
        "(manual/orphan do NOT run in this build)")
else()
    message(FATAL_ERROR "tests/PROBES.manifest is missing; runtime/tests would go unaccounted again.")
endif()

set(SLOT_PROBE_SRC ${CMAKE_CURRENT_SOURCE_DIR}/tests/slot_type_split_compile_probe.cpp)
if (EXISTS ${SLOT_PROBE_SRC})
    # Reuse the build's own directory-scope include dirs so a moved header does not
    # need a second edit here. src/ is added explicitly because the runtime adds it
    # per-target, not at directory scope -- the control arm caught exactly this
    # omission the first time this gate ran.
    get_property(SLOT_PROBE_INCS DIRECTORY PROPERTY INCLUDE_DIRECTORIES)
    list(APPEND SLOT_PROBE_INCS ${CMAKE_CURRENT_SOURCE_DIR}/src)
    set(SLOT_PROBE_INC_ARG "${SLOT_PROBE_INCS}")

    # The probe has no main(); build a static library so try_compile never links.
    # Otherwise every arm "fails" at the link step and the negatives look like they
    # passed for the wrong reason -- the same trap the control arm exists to catch.
    set(SLOT_PROBE_SAVED_TARGET_TYPE "${CMAKE_TRY_COMPILE_TARGET_TYPE}")
    set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

    # arm 1: control -- must compile. This is the arm that catches a broken probe
    # setup; without it a missing header reads as "all negatives passed".
    try_compile(SLOT_PROBE_CONTROL_OK ${CMAKE_CURRENT_BINARY_DIR}/slotprobe/control
        SOURCES ${SLOT_PROBE_SRC}
        CMAKE_FLAGS "-DINCLUDE_DIRECTORIES=${SLOT_PROBE_INC_ARG}"
        CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
        OUTPUT_VARIABLE SLOT_PROBE_CONTROL_OUT)
    if (NOT SLOT_PROBE_CONTROL_OK)
        message(FATAL_ERROR
            "SLOT_TYPE_PROBE control arm FAILED to compile -- the probe apparatus is broken, "
            "so the negative arms below prove nothing. Output:\n${SLOT_PROBE_CONTROL_OUT}")
    endif()

    # arm 2: witness -- a documented, deliberate bypass that must keep compiling.
    try_compile(SLOT_PROBE_WITNESS_OK ${CMAKE_CURRENT_BINARY_DIR}/slotprobe/witness
        SOURCES ${SLOT_PROBE_SRC}
        CMAKE_FLAGS "-DINCLUDE_DIRECTORIES=${SLOT_PROBE_INC_ARG}"
        COMPILE_DEFINITIONS -DMRT_EXPLICIT_ROOT_COLOUR_BYPASS
        CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
        OUTPUT_VARIABLE SLOT_PROBE_WITNESS_OUT)
    if (NOT SLOT_PROBE_WITNESS_OK)
        message(FATAL_ERROR
            "SLOT_TYPE_PROBE witness arm (MRT_EXPLICIT_ROOT_COLOUR_BYPASS) stopped compiling. "
            "That bypass is documented as reachable; if it is now blocked, update the probe "
            "rather than deleting this check. Output:\n${SLOT_PROBE_WITNESS_OUT}")
    endif()

    # arm 3: negatives -- "<macro>|<token the diagnostic must contain>".
    set(SLOT_PROBE_NEGATIVES
        "MRT_NEGATIVE_ROOT_COLOURED_WRITE|StorePlain"
        "MRT_NEGATIVE_STATIC_STRUCT_CAS_COLOURED|CompareExchange"
        "MRT_NEGATIVE_HEAP_CAS_PLAIN_DESIRED|HeapSlot"
        "MRT_NEGATIVE_DERIVED_RAW_STORE|StoreDerived"
        "MRT_NEGATIVE_READONLY_ROOT_WRITE|StorePlain")
    set(SLOT_PROBE_NEG_COUNT 0)
    foreach(entry IN LISTS SLOT_PROBE_NEGATIVES)
        string(REPLACE "|" ";" parts "${entry}")
        list(GET parts 0 macro)
        list(GET parts 1 token)
        try_compile(one_ok ${CMAKE_CURRENT_BINARY_DIR}/slotprobe/${macro}
            SOURCES ${SLOT_PROBE_SRC}
            CMAKE_FLAGS "-DINCLUDE_DIRECTORIES=${SLOT_PROBE_INC_ARG}"
            COMPILE_DEFINITIONS -D${macro}
            CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
            OUTPUT_VARIABLE one_out)
        if (one_ok)
            message(FATAL_ERROR
                "SLOT_TYPE_PROBE ${macro}: this wrong spelling COMPILED. The slot-type "
                "discipline it guards has been weakened -- see ops/design/SLOT_TYPE_SPLIT.md.")
        endif()
        string(FIND "${one_out}" "${token}" tok_at)
        if (tok_at EQUAL -1)
            message(FATAL_ERROR
                "SLOT_TYPE_PROBE ${macro}: failed to compile, but the diagnostic never mentions "
                "'${token}' -- so it probably failed for an unrelated reason (a missing header "
                "gives a non-zero exit too). Output:\n${one_out}")
        endif()
        math(EXPR SLOT_PROBE_NEG_COUNT "${SLOT_PROBE_NEG_COUNT}+1")
    endforeach()

    set(CMAKE_TRY_COMPILE_TARGET_TYPE "${SLOT_PROBE_SAVED_TARGET_TYPE}")

    # Proof-of-life: without a line naming the counts, a gate that silently stops
    # running is indistinguishable from a gate that passes.
    message(STATUS
        "SLOT_TYPE_PROBE=PASS control=1 witness=1 negatives=${SLOT_PROBE_NEG_COUNT} "
        "(each rejected AND diagnosed on the expected symbol)")
else()
    message(FATAL_ERROR
        "SLOT_TYPE_PROBE: ${SLOT_PROBE_SRC} is missing. Deleting the probe silently retires the "
        "three-slot discipline; remove this block deliberately if that is the intent.")
endif()


# P01 removes EpochColours/ComputeBadMasks and the duplicated C4 action model.
# Its runtime mask/flip checks now exercise product ZGlobalsPointers in
# tests/gc_unit/test_colour_address.cpp (ported ZGC test_zAddress.cpp).

endif() # BUILD_RUNTIME

# GC unit tests — independent of BUILD_RUNTIME product link; default OFF.
if (MRT_GC_UNIT_TESTS)
    message(STATUS "MRT_GC_UNIT_TESTS=ON: building runtime/tests/gc_unit")
    # Test hooks alter only testability. Keep them out of the default product
    # build and compile both the product call site and ObjectModel definition
    # with the same shape when the deterministic suite is requested.
    target_compile_definitions(cangjie-runtime PRIVATE MRT_GC_UNIT_TESTS=1)
    target_compile_definitions(runtime PRIVATE MRT_GC_UNIT_TESTS=1)
    target_compile_definitions(Common PRIVATE MRT_GC_UNIT_TESTS=1)
    target_compile_definitions(ObjectModel PRIVATE MRT_GC_UNIT_TESTS=1)
    target_compile_definitions(Mutator PRIVATE MRT_GC_UNIT_TESTS=1)
    target_compile_definitions(Heap PRIVATE MRT_GC_UNIT_TESTS=1)
    add_subdirectory(tests/gc_unit)
endif()

# All directory, source and target inputs now exist, including unit hooks.
cj_runtime_finalize_output_layout()
