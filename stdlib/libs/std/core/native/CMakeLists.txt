# Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
# This source file is part of the Cangjie project, licensed under Apache-2.0
# with Runtime Library Exception.
#
# See https://cangjie-lang.cn/pages/LICENSE for license information.

set(CANGJIE_CORE_SIMD_FFI_SRC string_SIMD.h string_SIMD.c)

set(libsimd coreSIMDFFI)
# The fuzzing engine depends on std/core.
# std/core compiled with -fsanitize-coverage may cause incorrectly coverage feedback.
string(REGEX REPLACE "-fsanitize-coverage=[^ ]+" "" CMAKE_C_FLAGS_NO_COVERAGE "${CMAKE_C_FLAGS}" )
string(REGEX REPLACE "-fsanitize-coverage=[^ ]+" "" CMAKE_CXX_FLAGS_NO_COVERAGE "${CMAKE_CXX_FLAGS}" )
set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS_NO_COVERAGE}")
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS_NO_COVERAGE}")

add_library(${libsimd}-objs OBJECT ${CANGJIE_CORE_SIMD_FFI_SRC})
if(${CMAKE_SYSTEM_PROCESSOR} MATCHES "x86_64")
    target_compile_options(${libsimd}-objs PRIVATE -mfma -mavx2)
elseif(CANGJIE_WASM)
    target_compile_options(${libsimd}-objs PRIVATE -msimd128)
endif()
target_compile_options(${libsimd}-objs PRIVATE ${CMAKE_C_COVERAGE_FLAGS})

set(CANGJIE_CORE_STRSTR_FFI_SRC core.h string_strstr.c)
set(libstrstr coreSTRSTRFFI)
add_library(${libstrstr}-objs OBJECT ${CANGJIE_CORE_STRSTR_FFI_SRC})
if(${CMAKE_SYSTEM_PROCESSOR} MATCHES "x86_64" AND NOT ANDROID)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(${libstrstr}-objs PRIVATE -mavx2 -mllvm -force-vector-interleave=32)
    endif()
endif()
target_compile_options(${libstrstr}-objs PRIVATE ${CMAKE_C_COVERAGE_FLAGS})

set(libmath coreMathFFI)
set(libprint corePrintFFI)
set(libstring coreStringFFI)
# compile math.c alone to control compiling option range
add_library(${libmath}-objs OBJECT math.c)
add_library(${libprint}-objs OBJECT print.c)
add_library(${libstring}-objs OBJECT string.c)
if(${CMAKE_SYSTEM_PROCESSOR} MATCHES "aarch64" AND (NOT NDEBUG))
    # link libgcc for function `isfinte()` to link symbols `__unordtf2` on
    # O0(debug) mode and for aarch64
    target_compile_options(${libmath}-objs PRIVATE -O1)
    target_compile_options(${libprint}-objs PRIVATE -O1)
    target_compile_options(${libstring}-objs PRIVATE -O1)
endif()

set(string_simd_support SIMD_support.c)
if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64" AND
   (APPLE OR CMAKE_SYSTEM_NAME STREQUAL "Linux" OR CMAKE_SYSTEM_NAME STREQUAL "Android"))
    set(string_simd_support string_simd_x86.c)
elseif(CANGJIE_WASM)
    set_source_files_properties(SIMD_support.c PROPERTIES COMPILE_OPTIONS -msimd128)
endif()
set(CANGJIE_CORE_OTHER_FFI_SRC
    core.h
    string_SIMD.h
    ${string_simd_support}
    atexit.c
    endian.c
    wyhash.c
    string_utf8.c
    console_read.c)
set(libcore-other coreOtherFFI)
add_library(${libcore-other}-objs OBJECT ${CANGJIE_CORE_OTHER_FFI_SRC})
target_compile_options(${libcore-other}-objs PRIVATE ${CMAKE_C_COVERAGE_FLAGS})

# we are not expect typetemplate.c to be instrumented by asan or hwasan.
file(TO_CMAKE_PATH "$ENV{CANGJIE_HOME}" _cangjie_home_cmake)
set(TYPETEMPLATE_SRC "${_cangjie_home_cmake}/include/cangjie/Basic/UGTypeKind.h" typetemplate.c)
add_library(template-objs OBJECT ${TYPETEMPLATE_SRC})
target_compile_options(template-objs PRIVATE ${CMAKE_C_COVERAGE_FLAGS})

set(CORE_FFI_OBJECTS_LIST
    $<TARGET_OBJECTS:${libcore-other}-objs>
    $<TARGET_OBJECTS:${libmath}-objs>
    $<TARGET_OBJECTS:${libprint}-objs>
    $<TARGET_OBJECTS:${libstring}-objs>
    $<TARGET_OBJECTS:${libsimd}-objs>
    $<TARGET_OBJECTS:${libstrstr}-objs>
    $<TARGET_OBJECTS:template-objs>
    CACHE INTERNAL "")
set(libname cangjie-std-coreFFI)
add_library(${libname} STATIC ${CORE_FFI_OBJECTS_LIST})
target_compile_options(${libname} PRIVATE -fno-builtin-bcmp)
install_cangjie_library_ffi(${libname})
