# Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
# This source file is part of the Cangjie project, licensed under Apache-2.0
# with Runtime Library Exception.
#
# See https://cangjie-lang.cn/pages/LICENSE for license information.

set(libname cangjie-std-envFFI)
include(AddAndCombineStaticLib)

if(CANGJIE_WASM)
    add_library(console-wasmFFI-objs OBJECT console_write.c)
    add_library(${libname}-objs OBJECT env_wasm.c)
    if(TRIPLE STREQUAL "wasm32-js")
        target_compile_options(${libname}-objs PRIVATE --target=wasm32-unknown-unknown -ffreestanding)
    endif()
    add_library(${libname} STATIC
        $<TARGET_OBJECTS:${libname}-objs>
        $<TARGET_OBJECTS:console-wasmFFI-objs>)
    install_cangjie_library_ffi(${libname})
else()
    add_library(${libname}-objs OBJECT console_write.c)
endif()
target_compile_options(${libname}-objs PRIVATE ${CMAKE_C_COVERAGE_FLAGS})
if(CANGJIE_CODEGEN_CJNATIVE_BACKEND AND NOT CANGJIE_WASM)
    add_and_combine_static_lib(
        TARGET ${libname}
        OUTPUT_NAME lib${libname}.a
        LIBRARIES
            $<TARGET_OBJECTS:${libname}-objs>
            $<TARGET_OBJECTS:cangjie-std-processFFI-objs>
        DEPENDS ${libname}-objs cangjie-std-processFFI )
        
    string(TOLOWER ${TARGET_TRIPLE_DIRECTORY_PREFIX} output_lib_dir)
    set(CJNATIVE_BACKEND "cjnative")
    install(FILES ${CMAKE_BINARY_DIR}/lib/lib${libname}.a DESTINATION lib/${output_lib_dir}_${CJNATIVE_BACKEND}${SANITIZER_SUBPATH})
endif()
