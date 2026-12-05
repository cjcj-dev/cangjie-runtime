# Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
# This source file is part of the Cangjie project, licensed under Apache-2.0
# with Runtime Library Exception.
#
# See https://cangjie-lang.cn/pages/LICENSE for license information.

set(time_ffi_src time.c)
if(NOT TRIPLE STREQUAL "wasm32-js")
    list(APPEND time_ffi_src time_common.c timezone.c)
endif()

set(libname cangjie-std-timeFFI)

add_library(${libname}-objs OBJECT ${time_ffi_src})
if(TRIPLE STREQUAL "wasm32-js")
    target_compile_definitions(${libname}-objs PRIVATE CJ_TIME_WASM_JS)
endif()
target_compile_options(${libname}-objs PRIVATE ${CMAKE_C_COVERAGE_FLAGS})
add_library(${libname} STATIC $<TARGET_OBJECTS:${libname}-objs>)
install_cangjie_library_ffi(${libname})
