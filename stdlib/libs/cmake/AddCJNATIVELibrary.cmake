# Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
#
# This source file is part of the Cangjie project, licensed under Apache-2.0
# with Runtime Library Exception.
#
# See https://cangjie-lang.cn/pages/LICENSE for license information.

include(AddAndCombineStaticLib)

set(BACKEND_TYPE CJNATIVE)

##  make shared/static library
# if we support cross-compiling, we need to change here for target type
string(TOLOWER ${TARGET_TRIPLE_DIRECTORY_PREFIX}_${BACKEND_TYPE} output_cj_object_dir)
string(TOLOWER ${TARGET_TRIPLE_DIRECTORY_PREFIX} output_triple_name)
set(CJNATIVE_BACKEND "cjnative")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib/${output_triple_name}_${CJNATIVE_BACKEND}${SANITIZER_SUBPATH})
set(output_cj_object_dir ${CMAKE_BINARY_DIR}/modules/${output_cj_object_dir})
# file(MAKE_DIRECTORY ${output_cj_object_dir}/std)


if(NOT CANGJIE_WASM)
# envFFI embeds processFFI, and console also links envFFI. Keep each shared
# library's native implementation local; public Cangjie entry points remain
# exported. Static libraries retain their native symbols for static linking.
set(EXCLUDE_ENV_PROCESS_FFI_OPTIONS)
if(NOT DARWIN AND NOT MINGW)
    list(APPEND EXCLUDE_ENV_PROCESS_FFI_OPTIONS
        ${LINKER_OPTION_PREFIX}--exclude-libs=libcangjie-std-envFFI.a
        ${LINKER_OPTION_PREFIX}--exclude-libs=libcangjie-std-processFFI.a)
endif()
set(ENV_FFI_LINK_OPTION -lcangjie-std-envFFI)
set(PROCESS_FFI_LINK_OPTION -lcangjie-std-processFFI)
set(ENV_FFI_FORCE_ARCHIVES cangjie-std-envFFI)
if(DARWIN)
    # ld64 consumes literal paths with -load_hidden, not -l search names.
    # The combined env archive is a custom target, not a CMake library.
    get_target_property(env_ffi_archive cangjie-std-envFFI COMBINED_STATIC_LIB_LOC)
    if(NOT env_ffi_archive)
        message(FATAL_ERROR "cangjie-std-envFFI has no combined archive")
    endif()
    set(ENV_FFI_LINK_OPTION -load_hidden "${env_ffi_archive}")
    set(PROCESS_FFI_LINK_OPTION -load_hidden $<TARGET_FILE:cangjie-std-processFFI>)
    # -load_hidden extracts referenced members; it does not force-load the
    # archive. Do not precede it with -force_load, which would load the same
    # archive before its hidden visibility is applied.
    set(ENV_FFI_FORCE_ARCHIVES)
endif()
# llvm-mingw's linker does not implement --exclude-libs; keep its exports.

# Copy a single-archive Cangjie package output into the static library output directory
# without unpacking and re-archiving it.
function(add_cangjie_static_archive target_name archive_file)
    set(options NO_INSTALL)
    set(multiValueArgs DEPENDS)
    cmake_parse_arguments(CJ_STATIC "${options}" "" "${multiValueArgs}" ${ARGN})

    set(output_name "lib${target_name}.a")
    set(output_file "${CMAKE_ARCHIVE_OUTPUT_DIRECTORY}/${output_name}")
    add_custom_command(
        OUTPUT "${output_file}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_ARCHIVE_OUTPUT_DIRECTORY}"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${archive_file}" "${output_file}"
        DEPENDS ${CJ_STATIC_DEPENDS} "${archive_file}"
        COMMENT "Generating ${output_name}")
    add_custom_target(
        ${target_name} ALL
        DEPENDS "${output_file}")
    set_target_properties(${target_name} PROPERTIES
        COMBINED_STATIC_LIB_LOC "${output_file}")
    if(NOT CJ_STATIC_NO_INSTALL)
        install(FILES "${output_file}"
                DESTINATION lib/${output_triple_name}_${CJNATIVE_BACKEND}${SANITIZER_SUBPATH})
    endif()
endfunction()

make_cangjie_lib(
    std-core IS_SHARED
    DEPENDS cangjie${BACKEND_TYPE}Core cangjie-std-coreFFI
    FORCE_LINK_ARCHIVES
        ${output_cj_object_dir}/std/std.core.a
        cangjie-std-coreFFI
    FLAGS
        ${MAKE_SO_STACK_PROTECTOR_OPTION})

add_and_combine_static_lib(
    OUTPUT_NAME libcangjie-std-core.a
    TARGET cangjie-std-core
    LIBRARIES
        ${CORE_FFI_OBJECTS_LIST}
        ${output_cj_object_dir}/std/std.core.a
    DEPENDS
        cangjie${BACKEND_TYPE}Core)
install(FILES ${CMAKE_ARCHIVE_OUTPUT_DIRECTORY}/libcangjie-std-core.a
        DESTINATION lib/${output_triple_name}_${CJNATIVE_BACKEND}${SANITIZER_SUBPATH})

make_cangjie_lib(
    std IS_SHARED
    DEPENDS cangjie${BACKEND_TYPE}Std
    CANGJIE_STD_LIB_DEPENDS std-core
    FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std.a)

add_cangjie_static_archive(cangjie-std ${output_cj_object_dir}/std.a
    DEPENDS cangjie${BACKEND_TYPE}Std)

make_cangjie_lib(
    std-binary IS_SHARED
    DEPENDS cangjie${BACKEND_TYPE}Binary
    CANGJIE_STD_LIB_DEPENDS std-core
    FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.binary.a)

add_cangjie_static_archive(cangjie-std-binary ${output_cj_object_dir}/std/std.binary.a
    DEPENDS cangjie${BACKEND_TYPE}Binary)

make_cangjie_lib(
    std-sync IS_SHARED
    DEPENDS cangjie${BACKEND_TYPE}Sync
    CANGJIE_STD_LIB_DEPENDS std-core std-time
    FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.sync.a)

add_cangjie_static_archive(cangjie-std-sync ${output_cj_object_dir}/std/std.sync.a
    DEPENDS cangjie${BACKEND_TYPE}Sync)

make_cangjie_lib(
    std-overflow IS_SHARED
    DEPENDS cangjie${BACKEND_TYPE}Overflow
    CANGJIE_STD_LIB_DEPENDS std-core
    FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.overflow.a)

add_cangjie_static_archive(cangjie-std-overflow ${output_cj_object_dir}/std/std.overflow.a
    DEPENDS cangjie${BACKEND_TYPE}Overflow)

make_cangjie_lib(
    std-math IS_SHARED
    DEPENDS cangjie${BACKEND_TYPE}Math cangjie-std-mathFFI
    CANGJIE_STD_LIB_DEPENDS std-core
    FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.math.a
    FLAGS -lcangjie-std-mathFFI)

add_and_combine_static_lib(
    OUTPUT_NAME libcangjie-std-math.a
    TARGET cangjie-std-math
    LIBRARIES
        $<TARGET_OBJECTS:cangjie-std-mathFFI-objs>
        ${output_cj_object_dir}/std/std.math.a
    DEPENDS
        cangjie${BACKEND_TYPE}Math
        cangjie-std-mathFFI-objs)
install(FILES ${CMAKE_ARCHIVE_OUTPUT_DIRECTORY}/libcangjie-std-math.a
        DESTINATION lib/${output_triple_name}_${CJNATIVE_BACKEND}${SANITIZER_SUBPATH})

make_cangjie_lib(
    std-math.numeric IS_SHARED
    DEPENDS cangjie${BACKEND_TYPE}MathNumeric
    CANGJIE_STD_LIB_DEPENDS
        std-core
        std-math
        std-random
        std-convert
    FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.math.numeric.a)

add_cangjie_static_archive(cangjie-std-math.numeric ${output_cj_object_dir}/std/std.math.numeric.a
    DEPENDS cangjie${BACKEND_TYPE}MathNumeric)

make_cangjie_lib(
    std-collection IS_SHARED
    DEPENDS cangjie${BACKEND_TYPE}Collection
    CANGJIE_STD_LIB_DEPENDS
        std-core
        std-math
    FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.collection.a)

add_cangjie_static_archive(cangjie-std-collection ${output_cj_object_dir}/std/std.collection.a
    DEPENDS cangjie${BACKEND_TYPE}Collection)

make_cangjie_lib(
    std-objectpool IS_SHARED ${SANITIZER_COMPILE_OPTION}
    DEPENDS cangjie${BACKEND_TYPE}ObjectPool cangjie-std-objectpoolFFI
    CANGJIE_STD_LIB_DEPENDS
        std-core
        std-collection.concurrent
    FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.objectpool.a
    FLAGS -lcangjie-std-objectpoolFFI)

add_and_combine_static_lib(
    OUTPUT_NAME libcangjie-std-objectpool.a
    TARGET cangjie-std-objectpool
    LIBRARIES
        $<TARGET_OBJECTS:cangjie-std-objectpoolFFI-objs>
        ${output_cj_object_dir}/std/std.objectpool.a
    DEPENDS
        cangjie${BACKEND_TYPE}ObjectPool
        cangjie-std-objectpoolFFI-objs)
install(FILES ${CMAKE_ARCHIVE_OUTPUT_DIRECTORY}/libcangjie-std-objectpool.a
        DESTINATION lib/${output_triple_name}_${CJNATIVE_BACKEND}${SANITIZER_SUBPATH})

make_cangjie_lib(
    std-collection.concurrent IS_SHARED
    DEPENDS cangjie${BACKEND_TYPE}ConcurrentCollection cangjie-std-collection.concurrentFFI
    CANGJIE_STD_LIB_DEPENDS
        std-core
        std-sync
        std-collection
        std-time
    CANGJIE_STD_LIB_INDIRECT_DEPENDS
        std-math
    FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.collection.concurrent.a
    FLAGS -lcangjie-std-collection.concurrentFFI)

add_and_combine_static_lib(
    OUTPUT_NAME libcangjie-std-collection.concurrent.a
    TARGET cangjie-std-collection.concurrent
    LIBRARIES
        $<TARGET_OBJECTS:cangjie-std-collection.concurrentFFI-objs>
        ${output_cj_object_dir}/std/std.collection.concurrent.a
    DEPENDS
        cangjie${BACKEND_TYPE}ConcurrentCollection
        cangjie-std-collection.concurrentFFI-objs)
install(FILES ${CMAKE_ARCHIVE_OUTPUT_DIRECTORY}/libcangjie-std-collection.concurrent.a
        DESTINATION lib/${output_triple_name}_${CJNATIVE_BACKEND}${SANITIZER_SUBPATH})

if(NOT OHOS)
    make_cangjie_lib(
        std-concurrent IS_SHARED
        DEPENDS cangjie${BACKEND_TYPE}Concurrent
        CANGJIE_STD_LIB_DEPENDS
            std-core
            std-collection
            std-collection.concurrent
            std-sync
        FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.concurrent.a)

    add_cangjie_static_archive(cangjie-std-concurrent ${output_cj_object_dir}/std/std.concurrent.a
        DEPENDS cangjie${BACKEND_TYPE}Concurrent)
endif()

if(NOT DARWIN)
    make_cangjie_lib(
        std-reflect IS_SHARED
        DEPENDS cangjie${BACKEND_TYPE}Reflect
        CANGJIE_STD_LIB_DEPENDS
            std-core
            std-collection
            std-sync
            std-fs
        CANGJIE_STD_LIB_INDIRECT_DEPENDS
            std-math
            std-unicode
        FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.reflect.a)

    add_cangjie_static_archive(cangjie-std-reflect ${output_cj_object_dir}/std/std.reflect.a
        DEPENDS cangjie${BACKEND_TYPE}Reflect)
endif()

make_cangjie_lib(
    std-interop IS_SHARED
    DEPENDS cangjie${BACKEND_TYPE}Interop
    CANGJIE_STD_LIB_DEPENDS
        std-core
    FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.interop.a)

add_cangjie_static_archive(cangjie-std-interop ${output_cj_object_dir}/std/std.interop.a
    DEPENDS cangjie${BACKEND_TYPE}Interop)

# std.interop.arkts is experimental in this version: the package defines only the
# ArkTSType root interface, so it imports no external package and needs no shared library.
# Like the local-mode APIs it is isolated in two layers: (1) the package target below joins
# the ALL build only when CANGJIE_ENABLE_ARKTS_INTEROP is ON, and only that gated path
# compiles it with --experimental; (2) the declaration is guarded by
# @When[arkts_interop == "on"], and CANGJIE_ENABLE_ARKTS_INTEROP also selects the --cfg
# value. When it is OFF neither the target nor the declaration exists, so no .cjo or
# archive is produced or installed.
#
# Only the static archive is delivered. The package still produces a CJO with the
# interface declaration, which the compiler requests as libcangjie-std-interop.arkts.a for
# non-LTO static linking. Both the archive and the package target exist only in the gated
# ON path, so the default build is unchanged.
if(CANGJIE_ENABLE_ARKTS_INTEROP)
    add_cangjie_static_archive(cangjie-std-interop.arkts ${output_cj_object_dir}/std/std.interop.arkts.a
        DEPENDS cangjie${BACKEND_TYPE}InteropArkts)
endif()

make_cangjie_lib(
    std-ref IS_SHARED
    DEPENDS cangjie${BACKEND_TYPE}Ref
    CANGJIE_STD_LIB_DEPENDS
        std-core
    FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.ref.a)

add_cangjie_static_archive(cangjie-std-ref ${output_cj_object_dir}/std/std.ref.a
    DEPENDS cangjie${BACKEND_TYPE}Ref)

make_cangjie_lib(
    std-sort IS_SHARED
    DEPENDS cangjie${BACKEND_TYPE}Sort
    CANGJIE_STD_LIB_DEPENDS std-core std-math std-collection
    FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.sort.a)

add_cangjie_static_archive(cangjie-std-sort ${output_cj_object_dir}/std/std.sort.a
    DEPENDS cangjie${BACKEND_TYPE}Sort)

make_cangjie_lib(
    std-io IS_SHARED
    DEPENDS
        cangjie${BACKEND_TYPE}Io
        std-core
    CANGJIE_STD_LIB_DEPENDS std-core
    FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.io.a)

add_cangjie_static_archive(cangjie-std-io ${output_cj_object_dir}/std/std.io.a
    DEPENDS cangjie${BACKEND_TYPE}Io)

make_cangjie_lib(
    std-convert IS_SHARED
    DEPENDS cangjie${BACKEND_TYPE}Convert cangjie-std-convertFFI
    CANGJIE_STD_LIB_DEPENDS std-core
    CANGJIE_STD_LIB_INDIRECT_DEPENDS std-math
    FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.convert.a
    FLAGS -lcangjie-std-convertFFI)

add_and_combine_static_lib(
    OUTPUT_NAME libcangjie-std-convert.a
    TARGET cangjie-std-convert
    LIBRARIES
        $<TARGET_OBJECTS:cangjie-std-convertFFI-objs>
        ${output_cj_object_dir}/std/std.convert.a
    DEPENDS
        cangjie${BACKEND_TYPE}Convert
        cangjie-std-convertFFI-objs)
install(FILES ${CMAKE_ARCHIVE_OUTPUT_DIRECTORY}/libcangjie-std-convert.a
        DESTINATION lib/${output_triple_name}_${CJNATIVE_BACKEND}${SANITIZER_SUBPATH})

make_cangjie_lib(
    std-time IS_SHARED
    DEPENDS cangjie${BACKEND_TYPE}Time cangjie-std-timeFFI
    CANGJIE_STD_LIB_DEPENDS
        std-core
        std-convert
        std-collection
        std-io
        std-binary
    CANGJIE_STD_LIB_INDIRECT_DEPENDS
        std-sort
    FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.time.a
    FLAGS -lcangjie-std-timeFFI)

add_and_combine_static_lib(
    OUTPUT_NAME libcangjie-std-time.a
    TARGET cangjie-std-time
    LIBRARIES
        $<TARGET_OBJECTS:cangjie-std-timeFFI-objs>
        ${output_cj_object_dir}/std/std.time.a
    DEPENDS
        cangjie${BACKEND_TYPE}Time
        cangjie-std-timeFFI-objs)
install(FILES ${CMAKE_ARCHIVE_OUTPUT_DIRECTORY}/libcangjie-std-time.a
        DESTINATION lib/${output_triple_name}_${CJNATIVE_BACKEND}${SANITIZER_SUBPATH})

make_cangjie_lib(
    std-fs IS_SHARED
    DEPENDS cangjie${BACKEND_TYPE}Fs cangjie-std-fsFFI
    CANGJIE_STD_LIB_DEPENDS
        std-core
        std-io
        std-time
        std-collection
    CANGJIE_STD_LIB_INDIRECT_DEPENDS
        std-math
        std-sort
    FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.fs.a
    FLAGS -lcangjie-std-fsFFI)

add_and_combine_static_lib(
    OUTPUT_NAME libcangjie-std-fs.a
    TARGET cangjie-std-fs
    LIBRARIES
        $<TARGET_OBJECTS:cangjie-std-fsFFI-objs>
        ${output_cj_object_dir}/std/std.fs.a
    DEPENDS
        cangjie${BACKEND_TYPE}Fs
        cangjie-std-fsFFI-objs)
install(FILES ${CMAKE_ARCHIVE_OUTPUT_DIRECTORY}/libcangjie-std-fs.a
        DESTINATION lib/${output_triple_name}_${CJNATIVE_BACKEND}${SANITIZER_SUBPATH})

make_cangjie_lib(
    std-console IS_SHARED
    DEPENDS cangjie${BACKEND_TYPE}Console cangjie-std-envFFI
    CANGJIE_STD_LIB_DEPENDS
        std-core
        std-io
        std-sync
    FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.console.a
    FLAGS ${ENV_FFI_LINK_OPTION} ${EXCLUDE_ENV_PROCESS_FFI_OPTIONS})

add_and_combine_static_lib(
    OUTPUT_NAME libcangjie-std-console.a
    TARGET cangjie-std-console
    LIBRARIES
        $<TARGET_OBJECTS:cangjie-std-envFFI-objs>
        ${output_cj_object_dir}/std/std.console.a
    DEPENDS
        cangjie${BACKEND_TYPE}Console
        cangjie-std-envFFI-objs)
install(FILES ${CMAKE_ARCHIVE_OUTPUT_DIRECTORY}/libcangjie-std-console.a
        DESTINATION lib/${output_triple_name}_${CJNATIVE_BACKEND}${SANITIZER_SUBPATH})

make_cangjie_lib(
    std-posix IS_SHARED
    DEPENDS cangjie${BACKEND_TYPE}POSIX cangjie-std-posixFFI
    CANGJIE_STD_LIB_DEPENDS std-core
    FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.posix.a
    FLAGS
        -lcangjie-std-posixFFI)

add_and_combine_static_lib(
    OUTPUT_NAME libcangjie-std-posix.a
    TARGET cangjie-std-posix
    LIBRARIES
        $<TARGET_OBJECTS:cangjie-std-posixFFI-objs>
        ${output_cj_object_dir}/std/std.posix.a
    DEPENDS
        cangjie${BACKEND_TYPE}POSIX
        cangjie-std-posixFFI-objs)
install(FILES ${CMAKE_ARCHIVE_OUTPUT_DIRECTORY}/libcangjie-std-posix.a
        DESTINATION lib/${output_triple_name}_${CJNATIVE_BACKEND}${SANITIZER_SUBPATH})

make_cangjie_lib(
    std-process IS_SHARED
    DEPENDS cangjie${BACKEND_TYPE}PROCESS cangjie-std-processFFI
    CANGJIE_STD_LIB_DEPENDS
        std-core
        std-collection
        std-fs
        std-io
        std-time
        std-sync
    CANGJIE_STD_LIB_INDIRECT_DEPENDS std-math
    FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.process.a
    FLAGS
        ${PROCESS_FFI_LINK_OPTION} ${EXCLUDE_ENV_PROCESS_FFI_OPTIONS})

add_and_combine_static_lib(
    OUTPUT_NAME libcangjie-std-process.a
    TARGET cangjie-std-process
    LIBRARIES
        $<TARGET_OBJECTS:cangjie-std-processFFI-objs>
        ${output_cj_object_dir}/std/std.process.a
    DEPENDS
        cangjie${BACKEND_TYPE}PROCESS
        cangjie-std-processFFI-objs)
install(FILES ${CMAKE_ARCHIVE_OUTPUT_DIRECTORY}/libcangjie-std-process.a
        DESTINATION lib/${output_triple_name}_${CJNATIVE_BACKEND}${SANITIZER_SUBPATH})

make_cangjie_lib(
    std-env IS_SHARED
    DEPENDS cangjie${BACKEND_TYPE}ENV cangjie-std-envFFI cangjie-std-processFFI
    CANGJIE_STD_LIB_DEPENDS
        std-core
        std-collection
        std-fs
        std-io
        std-sync
    CANGJIE_STD_LIB_INDIRECT_DEPENDS std-math
    FORCE_LINK_ARCHIVES
        ${output_cj_object_dir}/std/std.env.a
        ${ENV_FFI_FORCE_ARCHIVES}
    FLAGS ${ENV_FFI_LINK_OPTION} ${PROCESS_FFI_LINK_OPTION} ${EXCLUDE_ENV_PROCESS_FFI_OPTIONS})

    add_and_combine_static_lib(
        OUTPUT_NAME libcangjie-std-env.a
        TARGET cangjie-std-env
        LIBRARIES
            $<TARGET_OBJECTS:cangjie-std-envFFI-objs>
            ${output_cj_object_dir}/std/std.env.a
            $<TARGET_OBJECTS:cangjie-std-processFFI-objs>
        DEPENDS
            cangjie${BACKEND_TYPE}ENV
            cangjie-std-envFFI
            cangjie-std-processFFI)
    install(FILES ${CMAKE_ARCHIVE_OUTPUT_DIRECTORY}/libcangjie-std-env.a
            DESTINATION lib/${output_triple_name}_${CJNATIVE_BACKEND}${SANITIZER_SUBPATH})

make_cangjie_lib(
    std-runtime IS_SHARED
    DEPENDS cangjie${BACKEND_TYPE}Runtime cangjie-std-runtimeFFI
    CANGJIE_STD_LIB_DEPENDS std-core std-io std-sync std-fs std-process std-env std-collection
    FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.runtime.a
    FLAGS -lcangjie-std-runtimeFFI)

set(pcre2_lib "pcre2-8")
if(OHOS)
    # OHOS ROM ships pcre2 as libpcre2.z.so. Link against the locally
    # re-linked libpcre2.z.so (built by Pcre2.cmake) so that DT_NEEDED
    # records libpcre2.z.so and resolves against the ROM library at runtime.
    set(pcre2_lib -L${CMAKE_BINARY_DIR}/third_party/pcre2/lib -l:libpcre2.z.so -lpthread)
elseif(DARWIN)
    set(pcre2_lib -L${CMAKE_BINARY_DIR}/third_party/pcre2/lib -l${pcre2_lib})
elseif(MINGW)
    set(pcre2_lib -L${CMAKE_BINARY_DIR}/third_party/pcre2/lib -l:lib${pcre2_lib}${CMAKE_SHARED_LIBRARY_SUFFIX}.a)
else()
    set(pcre2_lib -L${CMAKE_BINARY_DIR}/third_party/pcre2/lib -l:lib${pcre2_lib}${CMAKE_SHARED_LIBRARY_SUFFIX})
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT OHOS)
    list(APPEND pcre2_lib -pthread)
endif()
make_cangjie_lib(
    std-regex IS_SHARED
    DEPENDS cangjie${BACKEND_TYPE}Regex cangjie-std-regexFFIwithoutPCRE2
    CANGJIE_STD_LIB_DEPENDS std-core std-collection std-runtime
    CANGJIE_STD_LIB_INDIRECT_DEPENDS std-math
    OBJECTS $<TARGET_OBJECTS:cangjie-std-regexFFIwithoutPCRE2-objs>
    FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.regex.a
    FLAGS ${pcre2_lib})

add_and_combine_static_lib(
    OUTPUT_NAME libcangjie-std-regex.a
    TARGET cangjie-std-regex
    LIBRARIES
        $<TARGET_FILE:cangjie-std-regexFFI>
        ${output_cj_object_dir}/std/std.regex.a
    DEPENDS
        cangjie${BACKEND_TYPE}Regex
        cangjie-std-regexFFI)
install(FILES ${CMAKE_ARCHIVE_OUTPUT_DIRECTORY}/libcangjie-std-regex.a
        DESTINATION lib/${output_triple_name}_${CJNATIVE_BACKEND}${SANITIZER_SUBPATH})

make_cangjie_lib(
    std-random IS_SHARED
    DEPENDS cangjie${BACKEND_TYPE}Random cangjie-std-randomFFI
    CANGJIE_STD_LIB_DEPENDS std-core
    CANGJIE_STD_LIB_INDIRECT_DEPENDS std-math
    FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.random.a
    FLAGS -lcangjie-std-randomFFI)

add_and_combine_static_lib(
    OUTPUT_NAME libcangjie-std-random.a
    TARGET cangjie-std-random
    LIBRARIES
        $<TARGET_OBJECTS:cangjie-std-randomFFI-objs>
        ${output_cj_object_dir}/std/std.random.a
    DEPENDS
        cangjie${BACKEND_TYPE}Random
        cangjie-std-randomFFI-objs)
install(FILES ${CMAKE_ARCHIVE_OUTPUT_DIRECTORY}/libcangjie-std-random.a
        DESTINATION lib/${output_triple_name}_${CJNATIVE_BACKEND}${SANITIZER_SUBPATH})

make_cangjie_lib(
    std-argopt IS_SHARED
    DEPENDS cangjie${BACKEND_TYPE}Argopt
    CANGJIE_STD_LIB_DEPENDS
        std-core
        std-collection
    CANGJIE_STD_LIB_INDIRECT_DEPENDS
        std-sort
        std-math
    FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.argopt.a)

add_cangjie_static_archive(cangjie-std-argopt ${output_cj_object_dir}/std/std.argopt.a
    DEPENDS cangjie${BACKEND_TYPE}Argopt)


make_cangjie_lib(
    std-unicode IS_SHARED
    DEPENDS cangjie${BACKEND_TYPE}Unicode
    CANGJIE_STD_LIB_DEPENDS std-core std-collection
    FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.unicode.a)

add_cangjie_static_archive(cangjie-std-unicode ${output_cj_object_dir}/std/std.unicode.a
    DEPENDS cangjie${BACKEND_TYPE}Unicode)

make_cangjie_lib(
    std-net IS_SHARED
    DEPENDS cangjie${BACKEND_TYPE}Net cangjie-std-netFFI
    CANGJIE_STD_LIB_DEPENDS
    std-core
    std-convert
    std-binary
    std-overflow
    std-collection
    std-sort
    std-io
    std-sync
    FORCE_LINK_ARCHIVES
        ${output_cj_object_dir}/std/std.net.a
        cangjie-std-netFFI
    FLAGS
        $<$<BOOL:${MINGW}>:-lws2_32>)

string(TOLOWER ${TARGET_TRIPLE_DIRECTORY_PREFIX}_${CJNATIVE_BACKEND} output_cj_lib_dir)

add_and_combine_static_lib(
    TARGET cangjie-std-net
    OUTPUT_NAME libcangjie-std-net.a
    LIBRARIES
        $<TARGET_OBJECTS:cangjie-std-netFFI-objs>
        ${output_cj_object_dir}/std/std.net.a
        ${RUNTIME_COMMON_LIB_DIR}/libcangjie-aio.a
    DEPENDS
        cangjie${BACKEND_TYPE}Net
        cangjie-std-netFFI)
install(FILES ${CMAKE_ARCHIVE_OUTPUT_DIRECTORY}/libcangjie-std-net.a
        DESTINATION lib/${output_triple_name}_${CJNATIVE_BACKEND}${SANITIZER_SUBPATH})


make_cangjie_lib(
    std-crypto IS_SHARED
    DEPENDS cangjie${BACKEND_TYPE}StdCrypto
    CANGJIE_STD_LIB_DEPENDS std-core
    FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.crypto.a)

add_cangjie_static_archive(cangjie-std-crypto ${output_cj_object_dir}/std/std.crypto.a
    DEPENDS cangjie${BACKEND_TYPE}StdCrypto)

make_cangjie_lib(
    std-crypto.digest IS_SHARED
    DEPENDS cangjie${BACKEND_TYPE}Digest
    CANGJIE_STD_LIB_DEPENDS std-core std-io
    FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.crypto.digest.a)

add_cangjie_static_archive(cangjie-std-crypto.digest ${output_cj_object_dir}/std/std.crypto.digest.a
    DEPENDS cangjie${BACKEND_TYPE}Digest)

make_cangjie_lib(
    std-crypto.cipher IS_SHARED
    DEPENDS cangjie${BACKEND_TYPE}Cipher
    CANGJIE_STD_LIB_DEPENDS std-core
    FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.crypto.cipher.a)

add_cangjie_static_archive(cangjie-std-crypto.cipher ${output_cj_object_dir}/std/std.crypto.cipher.a
    DEPENDS cangjie${BACKEND_TYPE}Cipher)

make_cangjie_lib(
    std-database IS_SHARED
    DEPENDS cangjie${BACKEND_TYPE}Database
    CANGJIE_STD_LIB_DEPENDS std-core
    FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.database.a)
add_cangjie_static_archive(cangjie-std-database ${output_cj_object_dir}/std/std.database.a
    DEPENDS cangjie${BACKEND_TYPE}Database)


make_cangjie_lib(
    std-database.sql IS_SHARED
    DEPENDS cangjie${BACKEND_TYPE}Sql
    CANGJIE_STD_LIB_DEPENDS
        std-core
        std-time
        std-io
        std-collection
        std-collection.concurrent
        std-sort
        std-sync
        std-random
        std-math.numeric
    FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.database.sql.a)
add_cangjie_static_archive(cangjie-std-database.sql ${output_cj_object_dir}/std/std.database.sql.a
    DEPENDS cangjie${BACKEND_TYPE}Sql)

add_and_combine_static_lib(
    OUTPUT_NAME libcangjie-std-runtime.a
    TARGET cangjie-std-runtime
    LIBRARIES
        $<TARGET_OBJECTS:cangjie-std-runtimeFFI-objs>
        ${output_cj_object_dir}/std/std.runtime.a
    DEPENDS
        cangjie${BACKEND_TYPE}Runtime
        cangjie-std-runtimeFFI-objs)
set(CJNATIVE_BACKEND "cjnative")
install(FILES ${CMAKE_ARCHIVE_OUTPUT_DIRECTORY}/libcangjie-std-runtime.a
        DESTINATION lib/${output_triple_name}_${CJNATIVE_BACKEND}${SANITIZER_SUBPATH})

if(CANGJIE_ENABLE_COMPILER_TSAN)
    set(STD_AST_ALLOW_UNDEFINED ALLOW_UNDEFINED)
endif()
if (NOT OHOS AND NOT MINGW AND NOT DARWIN AND NOT ANDROID)
    set(GCC_S_FLAG -lgcc_s)
endif()
set(EXCLUDE_STD_AST_FFI_OPTION)
set(EXCLUDE_FLATBUFFERS_OPTION)
if(NOT DARWIN AND NOT MINGW)
    set(EXCLUDE_STD_AST_FFI_OPTION ${LINKER_OPTION_PREFIX}--exclude-libs=libcangjie-std-astFFI.a)
    # Hide Cangjie package `flatbuffers` symbols force-linked into libcangjie-std-ast.so.
    # stdx.syntax / stdx.chir also compile the same package from CANGJIE_HOME and
    # statically embed it. If these mangled names stay DEFAULT-visible, a process
    # that loads both DSOs (stdx.syntax already DT_NEEDED's std-ast) is subject to
    # ELF interposition. The package currently has no process-global mutable state,
    # but hidden visibility keeps the copies isolated if that ever changes.
    # Darwin uses two-level namespace so it does not interpose; MinGW exports all
    # symbols. Same skip as EXCLUDE_STD_AST_FFI_OPTION.
    set(EXCLUDE_FLATBUFFERS_OPTION ${LINKER_OPTION_PREFIX}--exclude-libs=libcangjie-flatbuffers.a)
endif()
set(STDCPP_FLAG -lstdc++)
if(DARWIN)
    set(STDCPP_FLAG -lc++)
elseif(MINGW AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    set(STDCPP_FLAG -lc++ -lunwind)
elseif(OHOS)
    set(STDCPP_FLAG -l:libc++.a)
endif()

set(arm32_ast_support)
if(TRIPLE STREQUAL "arm-linux-ohos")
    set(arm32_ast_support -L$ENV{CANGJIE_HOME}/lib/linux_ohos_arm_cjnative)
elseif(TRIPLE STREQUAL "arm-linux-android23")
    set(arm32_ast_support -L$ENV{CANGJIE_HOME}/lib/linux_android23_arm_cjnative)
endif()

# Build only the flatbuffers static library: no shared library, and do not install it.
# Users never use flatbuffers directly; it only supports serialization/deserialization for ast.
# Consumers should use the ast library instead. The flatbuffers static archive is force-linked
# into the ast shared library (see FORCE_LINK_ARCHIVES below), and flatbuffers.a is also
# merged into the ast static archive. On ELF, --exclude-libs hides those package symbols
# so they are not dynamically exported (see EXCLUDE_FLATBUFFERS_OPTION).
add_cangjie_static_archive(cangjie-flatbuffers ${output_cj_object_dir}/flatbuffers.a NO_INSTALL)

make_cangjie_lib(
    std-ast IS_SHARED ${STD_AST_ALLOW_UNDEFINED}
    IOS_DEPLOYMENT_VERSION 12.0.0
    DEPENDS cangjie${BACKEND_TYPE}AST cangjie-std-astFFI-objs cangjie-flatbuffers
    CANGJIE_STD_LIB_DEPENDS
        std-core
        std-collection
    CANGJIE_STD_LIB_INDIRECT_DEPENDS
        std-math
    FORCE_LINK_ARCHIVES
        ${output_cj_object_dir}/std/std.ast.a
        cangjie-flatbuffers
    FLAGS
        $<TARGET_OBJECTS:cangjie-std-astFFI-objs>
        ${arm32_ast_support}
        -lcangjie-ast-support
        ${STDCPP_FLAG}
        ${GCC_S_FLAG}
        $<$<NOT:$<BOOL:${ANDROID}>>:-lpthread>
        ${EXCLUDE_STD_AST_FFI_OPTION}
        ${EXCLUDE_FLATBUFFERS_OPTION}
        # if(NOT WIN32) then add -ldl, because there is no libdl on Windows.
        $<$<NOT:$<BOOL:${WIN32}>>:-ldl>)

add_and_combine_static_lib(
    OUTPUT_NAME libcangjie-std-ast.a
    TARGET cangjie-std-ast
    LIBRARIES
        ${output_cj_object_dir}/std/std.ast.a
        ${output_cj_object_dir}/flatbuffers.a
    DEPENDS
        cangjie${BACKEND_TYPE}AST
        cangjie-flatbuffers)
install(FILES ${CMAKE_ARCHIVE_OUTPUT_DIRECTORY}/libcangjie-std-ast.a
        DESTINATION lib/${output_triple_name}_${CJNATIVE_BACKEND}${SANITIZER_SUBPATH})

# Confirm the force-linked Cangjie flatbuffers package is not in the dynamic
# symbol table. Link+run coverage of "std.ast together with stdx.syntax/chir"
# lives in cangjie_test LLT/API/stdx/chir/mix_build, not in this repo.
if(NOT DARWIN AND NOT MINGW AND NOT WIN32)
    get_target_property(_std_ast_so std-ast CJ_LIB_OUTPUT_FILE)
    add_custom_command(
        TARGET std-ast POST_BUILD
        COMMAND ${CMAKE_COMMAND}
            -DLIB=${_std_ast_so}
            -DNM=${CMAKE_NM}
            -P ${CMAKE_CURRENT_LIST_DIR}/CheckFlatbuffersSymbolsHidden.cmake
        COMMENT "Checking Cangjie flatbuffers symbols are hidden in libcangjie-std-ast"
        VERBATIM)
endif()

make_cangjie_lib(
    std-unittest IS_SHARED
    DEPENDS cangjie${BACKEND_TYPE}Unittest cangjie-std-unittestFFI
    CANGJIE_STD_LIB_DEPENDS
        std-core
        std-collection
        std-collection.concurrent
        std-io
        std-runtime
        std-fs
        std-time
        std-sort
        std-sync
        std-unittest.prop_test
        std-unittest.common
        std-unittest.diff
        std-unittest.mock
        std-process
        std-env
        std-convert
        std-regex
        std-net
        std-binary
    CANGJIE_STD_LIB_INDIRECT_DEPENDS std-math std-random std-unicode std-overflow
    FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.unittest.a
    FLAGS -lcangjie-std-unittestFFI)

add_and_combine_static_lib(
    OUTPUT_NAME libcangjie-std-unittest.a
    TARGET cangjie-std-unittest
    LIBRARIES
        $<TARGET_OBJECTS:cangjie-std-unittestFFI-objs>
        ${output_cj_object_dir}/std/std.unittest.a
    DEPENDS
        cangjie${BACKEND_TYPE}Unittest
        cangjie-std-unittestFFI-objs)
install(FILES ${CMAKE_ARCHIVE_OUTPUT_DIRECTORY}/libcangjie-std-unittest.a
        DESTINATION lib/${output_triple_name}_${CJNATIVE_BACKEND}${SANITIZER_SUBPATH})

make_cangjie_lib(
    std-unittest.prop_test IS_SHARED
    DEPENDS cangjie${BACKEND_TYPE}UnittestPropTest
    CANGJIE_STD_LIB_DEPENDS
        std-core
        std-collection
        std-random
        std-unittest.common
    CANGJIE_STD_LIB_INDIRECT_DEPENDS std-math
    FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.unittest.prop_test.a)

add_cangjie_static_archive(cangjie-std-unittest.prop_test ${output_cj_object_dir}/std/std.unittest.prop_test.a
    DEPENDS cangjie${BACKEND_TYPE}UnittestPropTest)

make_cangjie_lib(
    std-unittest.common IS_SHARED
    DEPENDS cangjie${BACKEND_TYPE}UnittestCommon
    CANGJIE_STD_LIB_DEPENDS
        std-core
        std-collection
        std-convert
        std-sync
    CANGJIE_STD_LIB_INDIRECT_DEPENDS std-math
    FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.unittest.common.a)

add_cangjie_static_archive(cangjie-std-unittest.common ${output_cj_object_dir}/std/std.unittest.common.a
    DEPENDS cangjie${BACKEND_TYPE}UnittestCommon)

make_cangjie_lib(
    std-unittest.diff IS_SHARED
    DEPENDS cangjie${BACKEND_TYPE}UnittestDiff
    CANGJIE_STD_LIB_DEPENDS
        std-core
        std-collection
        std-convert
        std-math
        std-unittest.common
    CANGJIE_STD_LIB_INDIRECT_DEPENDS std-unicode std-overflow std-time
    FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.unittest.diff.a)

add_cangjie_static_archive(cangjie-std-unittest.diff ${output_cj_object_dir}/std/std.unittest.diff.a
    DEPENDS cangjie${BACKEND_TYPE}UnittestDiff)

make_cangjie_lib(
    std-unittest.mock.internal IS_SHARED
    DEPENDS cangjie${BACKEND_TYPE}UnittestMockInternal
    CANGJIE_STD_LIB_DEPENDS
        std-core
        std-collection
    CANGJIE_STD_LIB_INDIRECT_DEPENDS std-math std-time std-overflow std-unicode
    FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.unittest.mock.internal.a)

add_cangjie_static_archive(cangjie-std-unittest.mock.internal ${output_cj_object_dir}/std/std.unittest.mock.internal.a
    DEPENDS cangjie${BACKEND_TYPE}UnittestMockInternal)

make_cangjie_lib(
    std-unittest.mock IS_SHARED
    DEPENDS cangjie${BACKEND_TYPE}UnittestMock
    CANGJIE_STD_LIB_DEPENDS
        std-core
        std-collection
        std-sync
        std-fs
        std-unittest.common
        std-unittest.mock.internal
    CANGJIE_STD_LIB_INDIRECT_DEPENDS std-math std-time std-overflow std-unicode std-convert
    FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.unittest.mock.a)

add_cangjie_static_archive(cangjie-std-unittest.mock ${output_cj_object_dir}/std/std.unittest.mock.a
    DEPENDS cangjie${BACKEND_TYPE}UnittestMock)

make_cangjie_lib(
    std-deriving.api IS_SHARED
    DEPENDS cangjie${BACKEND_TYPE}DerivingApi
    CANGJIE_STD_LIB_DEPENDS
        std-core
        std-collection
        std-sync
        std-ast
        std-unicode
    FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.deriving.api.a
)
add_cangjie_static_archive(cangjie-std-deriving.api ${output_cj_object_dir}/std/std.deriving.api.a
    DEPENDS cangjie${BACKEND_TYPE}DerivingApi)

make_cangjie_lib(
    std-deriving.resolve IS_SHARED
    DEPENDS cangjie${BACKEND_TYPE}DerivingResolve
    CANGJIE_STD_LIB_DEPENDS
        std-core
        std-collection
        std-ast
        std-convert
        std-deriving.api
    FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.deriving.resolve.a
)
add_cangjie_static_archive(cangjie-std-deriving.resolve ${output_cj_object_dir}/std/std.deriving.resolve.a
    DEPENDS cangjie${BACKEND_TYPE}DerivingResolve)

make_cangjie_lib(
    std-deriving.impl IS_SHARED
    DEPENDS cangjie${BACKEND_TYPE}DerivingImpl
    CANGJIE_STD_LIB_DEPENDS
        std-core
        std-collection
        std-ast
        std-deriving.api
        std-deriving.resolve
    FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.deriving.impl.a
)
add_cangjie_static_archive(cangjie-std-deriving.impl ${output_cj_object_dir}/std/std.deriving.impl.a
    DEPENDS cangjie${BACKEND_TYPE}DerivingImpl)

make_cangjie_lib(
    std-deriving.builtins IS_SHARED
    DEPENDS cangjie${BACKEND_TYPE}DerivingBuiltins
    CANGJIE_STD_LIB_DEPENDS
        std-core
        std-collection
        std-ast
        std-deriving.api
        std-deriving.resolve
    FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.deriving.builtins.a
)
add_cangjie_static_archive(cangjie-std-deriving.builtins ${output_cj_object_dir}/std/std.deriving.builtins.a
    DEPENDS cangjie${BACKEND_TYPE}DerivingBuiltins)




if(NOT CMAKE_CROSSCOMPILING OR MACOS OR MINGW OR OHOS)
    make_cangjie_lib(
        std-unittest.testmacro IS_SHARED
        DEPENDS cangjie${BACKEND_TYPE}UnittestTestmacro
        CANGJIE_STD_LIB_DEPENDS
            std-core
            std-ast
            std-collection
            std-collection.concurrent
            std-sync
            std-unicode
            std-unittest.common
        CANGJIE_STD_LIB_INDIRECT_DEPENDS std-sort std-math std-time
        FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.unittest.testmacro.a)

    add_cangjie_static_archive(cangjie-std-unittest.testmacro ${output_cj_object_dir}/std/std.unittest.testmacro.a
        DEPENDS cangjie${BACKEND_TYPE}UnittestTestmacro)

    make_cangjie_lib(
        std-unittest.mock.mockmacro IS_SHARED
        DEPENDS cangjie${BACKEND_TYPE}UnittestMockmacro
        CANGJIE_STD_LIB_DEPENDS
            std-core
            std-ast
            std-collection
        CANGJIE_STD_LIB_INDIRECT_DEPENDS std-sort std-math
        FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.unittest.mock.mockmacro.a)

    add_cangjie_static_archive(cangjie-std-unittest.mock.mockmacro ${output_cj_object_dir}/std/std.unittest.mock.mockmacro.a
        DEPENDS cangjie${BACKEND_TYPE}UnittestMockmacro)

    make_cangjie_lib(
        std-deriving IS_SHARED
        DEPENDS cangjie${BACKEND_TYPE}Deriving
        CANGJIE_STD_LIB_DEPENDS
            std-core
            std-collection
            std-ast
            std-deriving.api
            std-deriving.impl
            std-deriving.builtins
        FORCE_LINK_ARCHIVES ${output_cj_object_dir}/std/std.deriving.a
    )
    add_cangjie_static_archive(cangjie-std-deriving ${output_cj_object_dir}/std/std.deriving.a
        DEPENDS cangjie${BACKEND_TYPE}Deriving)
endif()

endif()

include(LibraryDependencies)
if(CANGJIE_WASM)
    include(WasmStdPackages)
endif()

add_cangjie_library(
    cangjie${BACKEND_TYPE}Core
    NO_SUB_PKG
    IS_PRELUDE
    IS_STDLIB
    IS_CJNATIVE_BACKEND
    OUTPUT_NAME "cangjieCore"
    PACKAGE_NAME "core"
    MODULE_NAME "std"
    SOURCES ${CJNATIVE_CORE_SRCS}
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/core
    DEPENDS ${STD_CORE_DEPENDENCIES})

add_cangjie_library(
    cangjie${BACKEND_TYPE}Std
    NO_SUB_PKG
    IS_STDLIB
    IS_PACKAGE
    IS_CJNATIVE_BACKEND
    OUTPUT_NAME "cangjieStd"
    PACKAGE_NAME "std"
    MODULE_NAME ""
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std
    DEPENDS ${STD_DEPENDENCIES})

add_cangjie_library(
    cangjie${BACKEND_TYPE}Binary IS_STDLIB IS_CJNATIVE_BACKEND
    NO_SUB_PKG
    PACKAGE_NAME "binary"
    MODULE_NAME "std"
    SOURCES ${BINARY_SRCS}
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/binary
    DEPENDS ${BINARY_DEPENDENCIES})

add_cangjie_library(
        cangjie${BACKEND_TYPE}Net IS_STDLIB IS_CJNATIVE_BACKEND
        NO_SUB_PKG
        PACKAGE_NAME "net"
        MODULE_NAME "std"
        SOURCES ${CJNATIVE_STD_NET_SRCS}
        SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/net
        DEPENDS ${STD_NET_DEPENDENCIES})

add_cangjie_library(
    cangjie${BACKEND_TYPE}Sync IS_STDLIB IS_CJNATIVE_BACKEND
    NO_SUB_PKG
    PACKAGE_NAME "sync"
    MODULE_NAME "std"
    SOURCES ${CJNATIVE_SYNC_SRCS}
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/sync
    DEPENDS ${SYNC_DEPENDENCIES})

add_cangjie_library(
    cangjie${BACKEND_TYPE}Overflow IS_STDLIB IS_CJNATIVE_BACKEND
    NO_SUB_PKG
    PACKAGE_NAME "overflow"
    MODULE_NAME "std"
    SOURCES ${CJNATIVE_OVERFLOW_SRCS}
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/overflow
    DEPENDS ${OVERFLOW_DEPENDENCIES})

add_cangjie_library(
    cangjie${BACKEND_TYPE}Math IS_STDLIB IS_CJNATIVE_BACKEND
    PACKAGE_NAME "math"
    MODULE_NAME "std"
    SOURCES ${CJNATIVE_MATH_SRCS}
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/math
    DEPENDS ${MATH_DEPENDENCIES})

add_cangjie_library(
    cangjie${BACKEND_TYPE}Collection
    IS_STDLIB
    IS_PACKAGE
    IS_CJNATIVE_BACKEND
    PACKAGE_NAME "collection"
    MODULE_NAME "std"
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/collection
    DEPENDS ${COLLECTION_DEPENDENCIES})

add_cangjie_library(
    cangjie${BACKEND_TYPE}ConcurrentCollection
    NO_SUB_PKG
    IS_STDLIB
    IS_PACKAGE
    IS_CJNATIVE_BACKEND
    PACKAGE_NAME "collection.concurrent"
    MODULE_NAME "std"
    SOURCES ${CONCURRENT_COLLECTION_SRCS}
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/collection/concurrent
    DEPENDS ${CONCURRENT_COLLECTION_DEPENDENCIES})

if(NOT OHOS)
    add_cangjie_library(
        cangjie${BACKEND_TYPE}Concurrent
        NO_SUB_PKG
        IS_STDLIB
        IS_PACKAGE
        IS_CJNATIVE_BACKEND
        PACKAGE_NAME "concurrent"
        MODULE_NAME "std"
        SOURCES ${CONCURRENT_SRCS}
        SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/concurrent
        DEPENDS ${CONCURRENT_DEPENDENCIES})
endif()

add_cangjie_library(
    cangjie${BACKEND_TYPE}MathNumeric
    NO_SUB_PKG
    IS_STDLIB
    IS_PACKAGE
    IS_CJNATIVE_BACKEND
    PACKAGE_NAME "math.numeric"
    MODULE_NAME "std"
    SOURCES ${MATH_NUMERIC_SRCS}
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/math/numeric
    DEPENDS ${MATH_NUMERIC_DEPENDENCIES})

add_cangjie_library(
    cangjie${BACKEND_TYPE}ObjectPool IS_STDLIB IS_CJNATIVE_BACKEND
    NO_SUB_PKG
    IS_STDLIB
    IS_PACKAGE
    IS_CJNATIVE_BACKEND
    ${SANITIZER_COMPILE_OPTION}
    PACKAGE_NAME "objectpool"
    MODULE_NAME "std"
    SOURCES ${OBJECTPOOL_SRCS}
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/objectpool
    DEPENDS ${OBJECTPOOL_DEPENDENCIES})

add_cangjie_library(
    cangjie${BACKEND_TYPE}Interop
    IS_STDLIB
    IS_CJNATIVE_BACKEND
    PACKAGE_NAME "interop"
    MODULE_NAME "std"
    SOURCES ${INTEROP_SRCS}
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/interop
    DEPENDS ${INTEROP_DEPENDENCIES})

# IS_PACKAGE: AddCangjieSource compiles this target with `cjc -p ${SOURCE_DIR}`
# and discovers the sources itself through `file(GLOB ... CONFIGURE_DEPENDS)`.
# The target therefore needs no `SOURCES` argument and no per-package
# CMakeLists.txt / add_subdirectory.
# The package declares the ArkTSType root interface with the experimental @ArkTS
# interop capability, so the opt-in build passes --experimental explicitly; the
# default build does not compile the package at all. The package imports nothing,
# so it needs no external CJO directory.
if(CANGJIE_ENABLE_ARKTS_INTEROP)
    add_cangjie_library(
        cangjie${BACKEND_TYPE}InteropArkts
        NO_SUB_PKG
        IS_STDLIB
        IS_PACKAGE
        IS_CJNATIVE_BACKEND
        BACKEND_OPTS --experimental
        PACKAGE_NAME "interop.arkts"
        MODULE_NAME "std"
        SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/interop/arkts
        DEPENDS ${INTEROP_ARKTS_DEPENDENCIES})
endif()

add_cangjie_library(
    cangjie${BACKEND_TYPE}Ref
    NO_SUB_PKG
    IS_STDLIB
    IS_CJNATIVE_BACKEND
    PACKAGE_NAME "ref"
    MODULE_NAME "std"
    SOURCES ${REF_SRCS}
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/ref
    DEPENDS ${REF_DEPENDENCIES})

if(NOT DARWIN)
    add_cangjie_library(
        cangjie${BACKEND_TYPE}Reflect
        NO_SUB_PKG
        IS_STDLIB
        IS_CJNATIVE_BACKEND
        PACKAGE_NAME "reflect"
        MODULE_NAME "std"
        SOURCES ${REFLECT_SRCS}
        SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/reflect
        DEPENDS ${REFLECT_DEPENDENCIES})
endif()

add_cangjie_library(
    cangjie${BACKEND_TYPE}Sort
    NO_SUB_PKG
    IS_STDLIB
    IS_PACKAGE
    IS_CJNATIVE_BACKEND
    PACKAGE_NAME "sort"
    MODULE_NAME "std"
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/sort
    DEPENDS ${SORT_DEPENDENCIES})

add_cangjie_library(
    cangjie${BACKEND_TYPE}Io
    NO_SUB_PKG
    IS_STDLIB
    IS_PACKAGE
    IS_CJNATIVE_BACKEND
    PACKAGE_NAME "io"
    MODULE_NAME "std"
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/io
    DEPENDS ${IO_DEPENDENCIES})

add_cangjie_library(
    cangjie${BACKEND_TYPE}Convert
    NO_SUB_PKG
    IS_STDLIB
    IS_PACKAGE
    IS_CJNATIVE_BACKEND
    PACKAGE_NAME "convert"
    MODULE_NAME "std"
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/convert
    DEPENDS ${STD_CONVERT_DEPENDENCIES})

add_cangjie_library(
    cangjie${BACKEND_TYPE}Time
    NO_SUB_PKG
    IS_STDLIB
    IS_CJNATIVE_BACKEND
    PACKAGE_NAME "time"
    MODULE_NAME "std"
    SOURCES ${CJNATIVE_TIME_SRCS}
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/time
    DEPENDS ${TIME_DEPENDENCIES})

add_cangjie_library(
    cangjie${BACKEND_TYPE}Fs
    NO_SUB_PKG
    IS_STDLIB
    IS_PACKAGE
    IS_CJNATIVE_BACKEND
    PACKAGE_NAME "fs"
    MODULE_NAME "std"
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/fs
    DEPENDS ${FS_DEPENDENCIES})

add_cangjie_library(
    cangjie${BACKEND_TYPE}Console
    NO_SUB_PKG
    IS_STDLIB
    IS_PACKAGE
    IS_CJNATIVE_BACKEND
    PACKAGE_NAME "console"
    MODULE_NAME "std"
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/console
    DEPENDS ${CONSOLE_DEPENDENCIES})

add_cangjie_library(
    cangjie${BACKEND_TYPE}POSIX
    NO_SUB_PKG
    IS_STDLIB
    IS_PACKAGE
    IS_CJNATIVE_BACKEND
    OUTPUT_NAME "cangjiePOSIX"
    PACKAGE_NAME "posix"
    MODULE_NAME "std"
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/posix
    DEPENDS ${POSIX_DEPENDENCIES})

add_cangjie_library(
    cangjie${BACKEND_TYPE}PROCESS
    NO_SUB_PKG
    IS_STDLIB
    IS_PACKAGE
    IS_CJNATIVE_BACKEND
    OUTPUT_NAME "cangjiePROCESS"
    PACKAGE_NAME "process"
    MODULE_NAME "std"
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/process
    DEPENDS ${PROCESS_DEPENDENCIES})

add_cangjie_library(
    cangjie${BACKEND_TYPE}ENV
    NO_SUB_PKG
    IS_STDLIB
    IS_CJNATIVE_BACKEND
    OUTPUT_NAME "cangjieENV"
    PACKAGE_NAME "env"
    MODULE_NAME "std"
    SOURCES ${ENV_SRCS}
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/env
    DEPENDS ${ENV_DEPENDENCIES})

add_cangjie_library(
    cangjie${BACKEND_TYPE}Runtime
    NO_SUB_PKG
    IS_STDLIB
    IS_CJNATIVE_BACKEND
    PACKAGE_NAME "runtime"
    MODULE_NAME "std"
    SOURCES ${CJNATIVE_RUNTIME_SRCS}
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/runtime
    DEPENDS ${RUNTIME_DEPENDENCIES})

add_cangjie_library(
    cangjie${BACKEND_TYPE}Regex IS_STDLIB IS_CJNATIVE_BACKEND
    NO_SUB_PKG
    PACKAGE_NAME "regex"
    MODULE_NAME "std"
    SOURCES ${REGEX_SRCS}
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/regex
    DEPENDS ${REGEX_DEPENDENCIES})

add_cangjie_library(
    cangjie${BACKEND_TYPE}Random
    NO_SUB_PKG
    IS_STDLIB
    IS_PACKAGE
    IS_CJNATIVE_BACKEND
    PACKAGE_NAME "random"
    MODULE_NAME "std"
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/random
    DEPENDS ${RANDOM_DEPENDENCIES})

add_cangjie_library(
    cangjie${BACKEND_TYPE}StdCrypto
    IS_STDLIB
    IS_PACKAGE
    IS_CJNATIVE_BACKEND
    PACKAGE_NAME "crypto"
    MODULE_NAME "std"
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/crypto
    DEPENDS ${STD_DIGEST_DEPENDENCIES})

add_cangjie_library(
    cangjie${BACKEND_TYPE}Digest
    IS_STDLIB
    IS_PACKAGE
    IS_CJNATIVE_BACKEND
    PACKAGE_NAME "crypto.digest"
    MODULE_NAME "std"
    SOURCES ${DIGEST_SRCS}
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/crypto/digest
    DEPENDS ${STD_DIGEST_DEPENDENCIES})

add_cangjie_library(
    cangjie${BACKEND_TYPE}Cipher
    IS_STDLIB
    IS_PACKAGE
    IS_CJNATIVE_BACKEND
    PACKAGE_NAME "crypto.cipher"
    MODULE_NAME "std"
    SOURCES ${CIPHER_SRCS}
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/crypto/cipher
    DEPENDS ${STD_CIPHER_DEPENDENCIES})

add_cangjie_library(
    cangjie${BACKEND_TYPE}Argopt
    NO_SUB_PKG
    IS_STDLIB
    IS_PACKAGE
    IS_CJNATIVE_BACKEND
    PACKAGE_NAME "argopt"
    MODULE_NAME "std"
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/argopt
    DEPENDS ${ARGOPT_DEPENDENCIES})



add_cangjie_library(
    cangjie${BACKEND_TYPE}Unicode
    NO_SUB_PKG
    IS_STDLIB
    IS_PACKAGE
    IS_CJNATIVE_BACKEND
    PACKAGE_NAME "unicode"
    MODULE_NAME "std"
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/unicode
    DEPENDS ${UNICODE_DEPENDENCIES})



add_cangjie_library(
    cangjie${BACKEND_TYPE}Database
    IS_STDLIB
    IS_CJNATIVE_BACKEND
    IS_PACKAGE
    PACKAGE_NAME "database"
    MODULE_NAME "std"
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/database
    DEPENDS ${STD_DATABASE_DEPENDENCIES})

add_cangjie_library(
    cangjie${BACKEND_TYPE}Sql IS_STDLIB IS_CJNATIVE_BACKEND
    NO_SUB_PKG
    PACKAGE_NAME "database.sql"
    MODULE_NAME "std"
    SOURCES ${SQL_SRCS}
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/database/sql
    DEPENDS ${STD_SQL_DEPENDENCIES})

if(NOT CANGJIE_WASM)
    add_cangjie_library(
        cangjie${BACKEND_TYPE}Flatbuffers
        NO_SUB_PKG
        IS_STDLIB
        IS_PACKAGE
        IS_CJNATIVE_BACKEND
        NO_INSTALL
        PACKAGE_NAME "flatbuffers"
        SOURCE_DIR $ENV{CANGJIE_HOME}/third_party/flatbuffers/cangjie
        DEPENDS ${FLATBUFFERS_DEPENDENCIES})
    add_dependencies(cangjie-flatbuffers cangjie${BACKEND_TYPE}Flatbuffers)
endif()
# flatbuffers.cjo is a third-party module artifact; install next to the compiler SDK's
# third_party/flatbuffers/{bin,include,cangjie} layout instead of modules/<triple>/.
if(NOT CANGJIE_WASM AND NOT CANGJIE_SANITIZER_SUPPORT_ENABLED)
    install(FILES ${output_cj_object_dir}/flatbuffers.cjo
            DESTINATION third_party/flatbuffers/modules)
    # Also install into CANGJIE_HOME so the compiler SDK can resolve flatbuffers.cjo.
    # Runtime is the sole producer of this cjo; compiler and stdx only consume it.
    # Use install(CODE) so CANGJIE_HOME is read at install time, not configure time.
    install(CODE "
        if(\"\$ENV{CANGJIE_HOME}\" STREQUAL \"\")
            message(FATAL_ERROR \"CANGJIE_HOME is not set; cannot install flatbuffers.cjo\")
        endif()
        set(_flatbuffers_modules_dir \"\$ENV{CANGJIE_HOME}/third_party/flatbuffers/modules\")
        file(MAKE_DIRECTORY \"\${_flatbuffers_modules_dir}\")
        file(INSTALL \"${output_cj_object_dir}/flatbuffers.cjo\"
             DESTINATION \"\${_flatbuffers_modules_dir}\")
    ")
endif()

add_cangjie_library(
    cangjie${BACKEND_TYPE}AST
    IS_STDLIB
    IS_PACKAGE
    IS_CJNATIVE_BACKEND
    PACKAGE_NAME "ast"
    MODULE_NAME "std"
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/ast
    DEPENDS ${STD_AST_DEPENDENCIES})


add_cangjie_library(
    cangjie${BACKEND_TYPE}Unittest
    IS_STDLIB
    IS_PACKAGE
    IS_CJNATIVE_BACKEND
    PACKAGE_NAME "unittest"
    MODULE_NAME "std"
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/unittest
    DEPENDS ${UNITTEST_DEPENDENCIES})

add_cangjie_library(
    cangjie${BACKEND_TYPE}UnittestDiff
    NO_SUB_PKG
    IS_STDLIB
    IS_PACKAGE
    IS_CJNATIVE_BACKEND
    PACKAGE_NAME "unittest.diff"
    MODULE_NAME "std"
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/unittest/diff
    DEPENDS ${UNITTEST_DIFF_DEPENDENCIES})

add_cangjie_library(
    cangjie${BACKEND_TYPE}UnittestPropTest
    NO_SUB_PKG
    IS_STDLIB
    IS_PACKAGE
    IS_CJNATIVE_BACKEND
    PACKAGE_NAME "unittest.prop_test"
    MODULE_NAME "std"
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/unittest/prop_test
    DEPENDS ${UNITTEST_PROPTEST_DEPENDENCIES})

add_cangjie_library(
    cangjie${BACKEND_TYPE}UnittestCommon
    NO_SUB_PKG
    IS_STDLIB
    IS_PACKAGE
    IS_CJNATIVE_BACKEND
    PACKAGE_NAME "unittest.common"
    MODULE_NAME "std"
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/unittest/common
    DEPENDS ${UNITTEST_COMMON_DEPENDENCIES})

add_cangjie_library(
    cangjie${BACKEND_TYPE}UnittestMock
    IS_STDLIB
    IS_PACKAGE
    IS_CJNATIVE_BACKEND
    PACKAGE_NAME "unittest.mock"
    MODULE_NAME "std"
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/unittest/mock
    DEPENDS ${UNITTEST_MOCK_DEPENDENCIES})

add_cangjie_library(
    cangjie${BACKEND_TYPE}UnittestMockInternal
    NO_SUB_PKG
    IS_STDLIB
    IS_PACKAGE
    IS_CJNATIVE_BACKEND
    PACKAGE_NAME "unittest.mock.internal"
    MODULE_NAME "std"
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/unittest/mock/internal
    DEPENDS ${UNITTEST_MOCK_INTERNAL_DEPENDENCIES})

add_cangjie_library(
    cangjie${BACKEND_TYPE}DerivingApi
    IS_STDLIB
    IS_PACKAGE
    IS_CJNATIVE_BACKEND
    PACKAGE_NAME "deriving.api"
    MODULE_NAME "std"
    SOURCES ${DERIVING_API_SRCS}
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/deriving/api
    DEPENDS ${STD_DERIVING_API_DEPENDENCIES})

add_cangjie_library(
    cangjie${BACKEND_TYPE}DerivingResolve
    IS_STDLIB
    IS_PACKAGE
    IS_CJNATIVE_BACKEND
    PACKAGE_NAME "deriving.resolve"
    MODULE_NAME "std"
    SOURCES ${DERIVING_RESOLVE_SRCS}
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/deriving/resolve
    DEPENDS ${STD_DERIVING_RESOLVE_DEPENDENCIES})

add_cangjie_library(
    cangjie${BACKEND_TYPE}DerivingImpl
    IS_STDLIB
    IS_PACKAGE
    IS_CJNATIVE_BACKEND
    PACKAGE_NAME "deriving.impl"
    MODULE_NAME "std"
    SOURCES ${DERIVING_IMPL_SRCS}
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/deriving/impl
    DEPENDS ${STD_DERIVING_IMPL_DEPENDENCIES})

add_cangjie_library(
    cangjie${BACKEND_TYPE}DerivingBuiltins
    IS_STDLIB
    IS_PACKAGE
    IS_CJNATIVE_BACKEND
    PACKAGE_NAME "deriving.builtins"
    MODULE_NAME "std"
    SOURCES ${DERIVING_BUILTINS_SRCS}
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/deriving/builtins
    DEPENDS ${STD_DERIVING_BUILTINS_DEPENDENCIES})


add_cangjie_library(
    cangjie${BACKEND_TYPE}UnittestTestmacro
    NO_SUB_PKG
    IS_STDLIB
    IS_PACKAGE
    IS_CJNATIVE_BACKEND
    PACKAGE_NAME "unittest.testmacro"
    MODULE_NAME "std"
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/unittest/testmacro
    DEPENDS ${TESTMACRO_DEPENDENCIES})

add_cangjie_library(
    cangjie${BACKEND_TYPE}UnittestMockmacro
    NO_SUB_PKG
    IS_STDLIB
    IS_PACKAGE
    IS_CJNATIVE_BACKEND
    PACKAGE_NAME "unittest.mock.mockmacro"
    MODULE_NAME "std"
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/unittest/mock/mockmacro
    DEPENDS ${UNITTEST_MOCKMACRO_DEPENDENCIES})

add_cangjie_library(
    cangjie${BACKEND_TYPE}Deriving
    NO_SUB_PKG
    IS_STDLIB
    IS_PACKAGE
    IS_CJNATIVE_BACKEND
    PACKAGE_NAME "deriving"
    MODULE_NAME "std"
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/std/deriving
    DEPENDS ${STD_DERIVING_DEPENDENCIES})
