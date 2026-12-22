# Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
#
# This source file is part of the Cangjie project, licensed under Apache-2.0
# with Runtime Library Exception.
#

# Shared by the Darwin and iOS toolchain files when the build host is Linux, where neither Xcode nor
# xcrun exists: use Clang's Apple targets, ld64.lld and the LLVM binutils against an unpacked SDK.

# Cache defaults only, so explicit -DCMAKE_<LANG>_COMPILER and tool paths take precedence.
foreach(tool "C;CC;clang" "CXX;CXX;clang++")
    list(GET tool 0 lang)
    list(GET tool 1 variable)
    list(GET tool 2 default)
    if(NOT CMAKE_${lang}_COMPILER)
        if(NOT "$ENV{${variable}}" STREQUAL "")
            set(default "$ENV{${variable}}")
        endif()
        if(CANGJIE_TARGET_TOOLCHAIN)
            find_program(APPLE_${lang}_DRIVER "${default}" HINTS ${CANGJIE_TARGET_TOOLCHAIN})
            if(APPLE_${lang}_DRIVER)
                set(default "${APPLE_${lang}_DRIVER}")
            endif()
        endif()
        set(CMAKE_${lang}_COMPILER "${default}" CACHE STRING "Apple ${lang} compiler")
    endif()
endforeach()

# Prefer the tools matching a versioned compiler (clang-19 -> llvm-ar-19), then those installed beside it.
# Distributions may provide llvm-install-name-tool only in the real LLVM directory.
string(REGEX MATCH "-[0-9]+$" APPLE_LLVM_SUFFIX "${CMAKE_C_COMPILER}")
find_program(APPLE_CLANG_PATH "${CMAKE_C_COMPILER}" HINTS ${CANGJIE_TARGET_TOOLCHAIN})
get_filename_component(APPLE_LLVM_BIN "${APPLE_CLANG_PATH}" REALPATH)
get_filename_component(APPLE_LLVM_BIN "${APPLE_LLVM_BIN}" DIRECTORY)
set(APPLE_TOOL_HINTS ${CANGJIE_TARGET_TOOLCHAIN} "${APPLE_LLVM_BIN}")
find_program(CMAKE_AR NAMES llvm-ar${APPLE_LLVM_SUFFIX} llvm-ar HINTS ${APPLE_TOOL_HINTS} REQUIRED)
find_program(CMAKE_RANLIB NAMES llvm-ranlib${APPLE_LLVM_SUFFIX} llvm-ranlib HINTS ${APPLE_TOOL_HINTS} REQUIRED)
find_program(CMAKE_STRIP NAMES llvm-strip${APPLE_LLVM_SUFFIX} llvm-strip HINTS ${APPLE_TOOL_HINTS} REQUIRED)
find_program(CMAKE_INSTALL_NAME_TOOL
    NAMES llvm-install-name-tool${APPLE_LLVM_SUFFIX} llvm-install-name-tool install_name_tool
    HINTS ${APPLE_TOOL_HINTS} REQUIRED)
find_program(CANGJIE_DSYMUTIL
    NAMES dsymutil${APPLE_LLVM_SUFFIX} llvm-dsymutil${APPLE_LLVM_SUFFIX} dsymutil llvm-dsymutil
    HINTS ${APPLE_TOOL_HINTS} REQUIRED)
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES CANGJIE_TARGET_SYSROOT CANGJIE_TARGET_TOOLCHAIN
    CMAKE_AR CMAKE_RANLIB CMAKE_STRIP CMAKE_INSTALL_NAME_TOOL CANGJIE_DSYMUTIL)

set(LINK_FLAGS "-fuse-ld=lld")
set(CMAKE_SHARED_LINKER_FLAGS "${LINK_FLAGS}")
set(CMAKE_MODULE_LINKER_FLAGS "${LINK_FLAGS}")
# Strip before ld64.lld signs arm64 images; rewriting an image later invalidates its ad-hoc signature.
set(STRIP_FLAG "-Wl,-x,-S")
set(CMAKE_MACOSX_RPATH ON)
set(CMAKE_INSTALL_NAME_DIR "@rpath")
set(CMAKE_BUILD_WITH_INSTALL_NAME_DIR ON)
set(CMAKE_FIND_FRAMEWORK FIRST)
set(CMAKE_USER_MAKE_RULES_OVERRIDE "${CMAKE_CURRENT_LIST_DIR}/apple_linux_host_rules.cmake")

# Select the Clang target and the SDK. Called once the toolchain file knows both.
macro(use_apple_target triple)
    foreach(lang C CXX ASM)
        set(CMAKE_${lang}_COMPILER_TARGET "${triple}")
    endforeach()
    if(CANGJIE_TARGET_SYSROOT)
        set(CMAKE_OSX_SYSROOT "${CANGJIE_TARGET_SYSROOT}")
    elseif(NOT CMAKE_OSX_SYSROOT)
        set(CMAKE_OSX_SYSROOT "$ENV{SDKROOT}")
    endif()
    if(NOT IS_DIRECTORY "${CMAKE_OSX_SYSROOT}")
        message(FATAL_ERROR "Building for ${triple} on Linux requires an Apple SDK directory: "
            "set CANGJIE_TARGET_SYSROOT (--target-sysroot), CMAKE_OSX_SYSROOT or SDKROOT "
            "(current value: '${CMAKE_OSX_SYSROOT}')")
    endif()
    # Take programs from the host, but libraries, headers and packages only from the SDK.
    set(CMAKE_FIND_ROOT_PATH "${CMAKE_OSX_SYSROOT}")
    set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
    set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
    set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
    set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
endmacro()
