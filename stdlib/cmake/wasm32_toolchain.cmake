# Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
# This source file is part of the Cangjie project, licensed under Apache-2.0
# with Runtime Library Exception.
#
# See https://cangjie-lang.cn/pages/LICENSE for license information.

set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR wasm32)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES TRIPLE CANGJIE_TARGET_TOOLCHAIN CANGJIE_TARGET_SYSROOT)

if(NOT TRIPLE MATCHES "^wasm32-(wasi|wasip2|wasip3|js)$")
    message(FATAL_ERROR "Set TRIPLE to wasm32-wasi, wasm32-wasip2, wasm32-wasip3 or wasm32-js")
endif()

if(NOT CANGJIE_TARGET_SYSROOT)
    set(CANGJIE_TARGET_SYSROOT "$ENV{CJCJ_WASI_SYSROOT}")
endif()
if(NOT CANGJIE_TARGET_SYSROOT)
    set(CANGJIE_TARGET_SYSROOT "$ENV{CANGJIE_HOME}/third_party/wasi-sysroot")
endif()
# JS uses the Preview 1 libc and its flat include layout.
set(wasm_target wasm32-wasi)
set(wasm_include "${CANGJIE_TARGET_SYSROOT}/include")
if(TRIPLE MATCHES "^wasm32-wasip[23]$")
    set(wasm_target ${TRIPLE})
    string(APPEND wasm_include "/${wasm_target}")
endif()
# Until the sysroot has its own wasip3 directories, wasip3 uses the wasip2 libc.
if(TRIPLE STREQUAL "wasm32-wasip3" AND NOT EXISTS "${wasm_include}")
    set(wasm_include "${CANGJIE_TARGET_SYSROOT}/include/wasm32-wasip2")
    include_directories(SYSTEM "${wasm_include}")
endif()
if(TRIPLE STREQUAL "wasm32-wasip3" AND NOT EXISTS "${CANGJIE_TARGET_SYSROOT}/lib/wasm32-wasip3")
    add_link_options("-L${CANGJIE_TARGET_SYSROOT}/lib/wasm32-wasip2")
endif()
if(NOT EXISTS "${wasm_include}/wasi/api.h")
    message(FATAL_ERROR "Set CANGJIE_TARGET_SYSROOT to the pinned WASI sysroot")
endif()
set(CMAKE_SYSROOT "${CANGJIE_TARGET_SYSROOT}")

if(CANGJIE_TARGET_TOOLCHAIN)
    set(CMAKE_C_COMPILER "${CANGJIE_TARGET_TOOLCHAIN}/clang")
    set(CMAKE_CXX_COMPILER "${CANGJIE_TARGET_TOOLCHAIN}/clang++")
    set(CMAKE_AR "${CANGJIE_TARGET_TOOLCHAIN}/llvm-ar")
    set(CMAKE_RANLIB "${CANGJIE_TARGET_TOOLCHAIN}/llvm-ranlib")
else()
    find_program(CMAKE_C_COMPILER NAMES clang HINTS "$ENV{CANGJIE_HOME}/third_party/llvm/bin")
    find_program(CMAKE_CXX_COMPILER NAMES clang++ HINTS "$ENV{CANGJIE_HOME}/third_party/llvm/bin")
    find_program(CMAKE_AR NAMES llvm-ar HINTS "$ENV{CANGJIE_HOME}/third_party/llvm/bin")
    find_program(CMAKE_RANLIB NAMES llvm-ranlib HINTS "$ENV{CANGJIE_HOME}/third_party/llvm/bin")
endif()

set(CMAKE_C_COMPILER_TARGET ${wasm_target})
set(CMAKE_CXX_COMPILER_TARGET ${wasm_target})
