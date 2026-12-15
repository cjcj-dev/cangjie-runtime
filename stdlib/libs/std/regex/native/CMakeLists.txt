# Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
# This source file is part of the Cangjie project, licensed under Apache-2.0
# with Runtime Library Exception.
#
# See https://cangjie-lang.cn/pages/LICENSE for license information.

include(AddAndCombineStaticLib)

include_directories(${CMAKE_BINARY_DIR}/include/pcre2/include)

set(libname cangjie-std-regexFFI)
add_library(${libname}-objs OBJECT ./regex_match.c)
target_compile_options(${libname}-objs PRIVATE ${CMAKE_C_COVERAGE_FLAGS})

set(_libname cangjie-std-regexFFIwithoutPCRE2)
add_library(${_libname}-objs OBJECT ./regex_match.c)
target_compile_options(${_libname}-objs PRIVATE ${CMAKE_C_COVERAGE_FLAGS})
add_library(${_libname} STATIC $<TARGET_OBJECTS:${libname}-objs>)
target_link_directories(${_libname} PRIVATE ${CMAKE_BINARY_DIR}/third_party/pcre2/lib)

add_and_combine_static_lib(
    TARGET ${libname}-archive
    OUTPUT_NAME lib${libname}.a
    LIBRARIES
        $<TARGET_OBJECTS:${libname}-objs>
        ${CMAKE_BINARY_DIR}/third_party/pcre2/lib/libpcre2-8.a
    DEPENDS ${libname}-objs)
get_target_property(_regex_ffi_archive ${libname}-archive COMBINED_STATIC_LIB_LOC)
add_library(${libname} STATIC IMPORTED GLOBAL)
set_target_properties(${libname} PROPERTIES IMPORTED_LOCATION "${_regex_ffi_archive}")
add_dependencies(${libname} ${libname}-archive)
string(TOLOWER ${TARGET_TRIPLE_DIRECTORY_PREFIX} output_lib_dir)
if(CANGJIE_CODEGEN_CJNATIVE_BACKEND)
    install(FILES "${_regex_ffi_archive}" DESTINATION lib/${output_lib_dir}_${CJNATIVE_BACKEND}${SANITIZER_SUBPATH})
endif()
