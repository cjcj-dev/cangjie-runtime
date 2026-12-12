# Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
# This source file is part of the Cangjie project, licensed under Apache-2.0
# with Runtime Library Exception.
#
# See https://cangjie-lang.cn/pages/LICENSE for license information.

message(STATUS "Configuring pcre2 library...")

set(PCRE2_BUILD_DIR ${CMAKE_BINARY_DIR}/third_party/pcre2-build)
set(PCRE2_INSTALL_DIR ${CMAKE_BINARY_DIR}/third_party/pcre2)
file(MAKE_DIRECTORY ${PCRE2_BUILD_DIR})

set(BUILD_TYPE ${CMAKE_BUILD_TYPE})

if(CANGJIE_HWASAN_SUPPORT OR CANGJIE_ENABLE_HWASAN)
    set(CUSTOM_WARNING_SETTINGS "${CUSTOM_WARNING_SETTINGS} -fsanitize=hwaddress -fno-omit-frame-pointer -fno-emulated-tls")
endif()

if(BUILD_TYPE STREQUAL "Debug")
    unset(BUILD_TYPE)
endif()

set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -std=gnu11")

set(pcre2_source ${CANGJIE_PCRE2_SOURCE_DIR}/pcre2)
option(CANGJIE_PCRE2_JIT "Enable the PCRE2 JIT where supported" ON)
set(pcre2_jit ${CANGJIE_PCRE2_JIT})
if(IOS OR CANGJIE_WASM OR OHOS OR CANGJIE_HWASAN_SUPPORT OR CANGJIE_ENABLE_HWASAN)
    set(pcre2_jit OFF)
elseif(pcre2_jit AND NOT EXISTS "${pcre2_source}/deps/sljit/sljit_src/sljitLir.c")
    set(pcre2_jit OFF)
    if(CANGJIE_DOWNLOAD_DEPS)
        # The OpenHarmony copy of PCRE2 10.46 omits its SLJIT submodule. Use the
        # revision recorded by upstream 10.46 and leave the source checkout intact.
        set(sljit_revision e51eabbfb8eabc6526f56e4e88b29fb10d1ee048)
        set(sljit_sha256 5caf31959f4c2dfa9fdbaf290b0e16538527d929d5c1c5bd1a3e6df01436c1cf)
        set(sljit_dir "${PCRE2_BUILD_DIR}/sljit")
        set(sljit_archive "${sljit_dir}/${sljit_revision}.tar.gz")
        set(sljit_source "${sljit_dir}/sljit-${sljit_revision}")
        if(NOT EXISTS "${sljit_source}/sljit_src/sljitLir.c")
            file(MAKE_DIRECTORY "${sljit_dir}")
            if(NOT EXISTS "${sljit_archive}")
                file(DOWNLOAD "https://codeload.github.com/zherczeg/sljit/tar.gz/${sljit_revision}"
                    "${sljit_archive}" STATUS dl_status TLS_VERIFY ON TIMEOUT 30 INACTIVITY_TIMEOUT 10)
                list(GET dl_status 0 dl_code)
                if(NOT dl_code EQUAL 0)
                    list(GET dl_status 1 dl_message)
                    message(STATUS "SLJIT download failed: ${dl_message}")
                    file(REMOVE "${sljit_archive}")
                endif()
            endif()
            if(EXISTS "${sljit_archive}")
                file(SHA256 "${sljit_archive}" sljit_actual_sha256)
                if(sljit_actual_sha256 STREQUAL sljit_sha256)
                    if(CMAKE_VERSION VERSION_LESS 3.18)
                        execute_process(COMMAND ${CMAKE_COMMAND} -E tar xf "${sljit_archive}"
                            WORKING_DIRECTORY "${sljit_dir}" RESULT_VARIABLE sljit_extract_result)
                        if(NOT sljit_extract_result STREQUAL "0")
                            file(REMOVE_RECURSE "${sljit_source}")
                        endif()
                    else()
                        file(ARCHIVE_EXTRACT INPUT "${sljit_archive}" DESTINATION "${sljit_dir}")
                    endif()
                else()
                    message(STATUS "SLJIT archive has an unexpected SHA256")
                    file(REMOVE "${sljit_archive}")
                endif()
            endif()
        endif()
        if(EXISTS "${sljit_source}/sljit_src/sljitLir.c")
            set(pcre2_jit_source "${PCRE2_BUILD_DIR}/source")
            file(COPY "${pcre2_source}/" DESTINATION "${pcre2_jit_source}" PATTERN ".git" EXCLUDE)
            file(COPY "${sljit_source}/" DESTINATION "${pcre2_jit_source}/deps/sljit")
            set(pcre2_source "${pcre2_jit_source}")
            set(pcre2_jit ON)
        endif()
    endif()
    if(NOT pcre2_jit)
        message(STATUS "PCRE2 JIT disabled because SLJIT sources are unavailable")
    endif()
endif()

# The JIT build can use a staged source tree instead of the vendor checkout.
set(pcre2_cache "${PCRE2_BUILD_DIR}/CMakeCache.txt")
if(EXISTS "${pcre2_cache}")
    file(STRINGS "${pcre2_cache}" pcre2_cached_source REGEX "^CMAKE_HOME_DIRECTORY:INTERNAL=")
    if(NOT pcre2_cached_source STREQUAL "CMAKE_HOME_DIRECTORY:INTERNAL=${pcre2_source}")
        file(REMOVE "${pcre2_cache}")
        file(REMOVE_RECURSE "${PCRE2_BUILD_DIR}/CMakeFiles")
    endif()
endif()

set(pcre2_android_args)
if(ANDROID)
    list(APPEND pcre2_android_args
        "-DCMAKE_ANDROID_NDK=${CMAKE_ANDROID_NDK}"
        "-DCMAKE_ANDROID_API=${CMAKE_ANDROID_API}")
endif()

set(pcre2_toolchain_file "${CMAKE_TOOLCHAIN_FILE}")
if(pcre2_toolchain_file AND NOT IS_ABSOLUTE "${pcre2_toolchain_file}"
   AND EXISTS "${CMAKE_BINARY_DIR}/${pcre2_toolchain_file}")
    get_filename_component(pcre2_toolchain_file "${pcre2_toolchain_file}" ABSOLUTE BASE_DIR "${CMAKE_BINARY_DIR}")
endif()

execute_process(
    COMMAND
        ${CMAKE_COMMAND}
        -G Ninja
        ${pcre2_android_args}
        -DCANGJIE_TARGET_TOOLCHAIN=${CANGJIE_TARGET_TOOLCHAIN}
        "-DCMAKE_TOOLCHAIN_FILE=${pcre2_toolchain_file}"
        -DCMAKE_SYSROOT=${CANGJIE_TARGET_SYSROOT}
        -DCMAKE_OSX_SYSROOT=${CMAKE_OSX_SYSROOT}
        -DCMAKE_BUILD_WITH_INSTALL_RPATH=ON
        -DCMAKE_INSTALL_LIBDIR=lib
        -DCMAKE_OSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}
        -DCMAKE_BUILD_TYPE=${BUILD_TYPE}
        -DCMAKE_SHARED_LINKER_FLAGS=${CMAKE_SHARED_LINKER_FLAGS}
        -DCMAKE_C_FLAGS=${CMAKE_C_FLAGS}
        -DCUSTOM_WARNING_SETTINGS=${CUSTOM_WARNING_SETTINGS}
        # pcre2 ships with the standard library and keeps DWARF like the std's own native code. The
        # toolchain file overrides CMAKE_C_FLAGS/CMAKE_SHARED_LINKER_FLAGS inside pcre2's project, so
        # the debug policy is applied right after its project() call.
        -DCMAKE_PROJECT_INCLUDE=${CMAKE_CURRENT_LIST_DIR}/Pcre2KeepDebug.cmake
        -DPCRE2_STATIC_PIC=ON
        -DPCRE2_SUPPORT_JIT=${pcre2_jit}
        -DBUILD_SHARED_LIBS=ON
        -DPCRE2_BUILD_PCRE2GREP=OFF
        -DPCRE2_BUILD_TESTS=OFF
        -DCMAKE_INSTALL_PREFIX=${PCRE2_INSTALL_DIR}
        "${pcre2_source}"
    WORKING_DIRECTORY ${PCRE2_BUILD_DIR}
    RESULT_VARIABLE config_result
    OUTPUT_VARIABLE config_stdout
    ERROR_VARIABLE config_stderr)
if(NOT ${config_result} STREQUAL "0")
    message(STATUS "${config_stdout}")
    message(STATUS "${config_stderr}")
    message(FATAL_ERROR "Configuring pcre2 Failed!")
endif()
 
message(STATUS "Building pcre2 libraries...")
execute_process(
    COMMAND ${CMAKE_COMMAND} --build .
    WORKING_DIRECTORY ${PCRE2_BUILD_DIR}
    RESULT_VARIABLE build_result
    OUTPUT_VARIABLE build_stdout
    ERROR_VARIABLE build_stderr)
if(NOT ${build_result} STREQUAL "0")
    message(STATUS "${config_stdout}")
    message(STATUS "${config_stderr}")
    message(STATUS "${build_stdout}")
    message(STATUS "${build_stderr}")
    message(FATAL_ERROR "Building pcre2 Failed!")
endif()

file(MAKE_DIRECTORY ${PCRE2_BUILD_DIR}/CMakeFiles/CMakeRelink.dir)
file(GLOB PCRE_POSIX_FILES ${PCRE2_BUILD_DIR}/libpcre2-posix.so*)
foreach(file ${PCRE_POSIX_FILES})
  file(COPY ${file} DESTINATION ${PCRE2_BUILD_DIR}/CMakeFiles/CMakeRelink.dir)
endforeach()
 
message(STATUS "Installing pcre2 headers and libraries to Cangjie library source...")
execute_process(
    COMMAND ${CMAKE_COMMAND} --install .
    WORKING_DIRECTORY ${PCRE2_BUILD_DIR}
    RESULT_VARIABLE install_result
    OUTPUT_VARIABLE install_stdout
    ERROR_VARIABLE install_stderr)
if(NOT ${install_result} STREQUAL "0")
    message(STATUS "${config_stdout}")
    message(STATUS "${config_stderr}")
    message(STATUS "${build_stdout}")
    message(STATUS "${build_stderr}")
    message(STATUS "${install_stdout}")
    message(STATUS "${install_stderr}")
    message(FATAL_ERROR "Installing pcre2 Failed!")
endif()

file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/include/pcre2/include)
file(COPY ${CMAKE_BINARY_DIR}/third_party/pcre2/include/pcre2.h DESTINATION ${CMAKE_BINARY_DIR}/include/pcre2/include)

# OHOS ROM ships pcre2 as libpcre2.z.so. Re-link libpcre2-8.a's PIC objects
# into libpcre2.z.so (matching SONAME) so libcangjie-std-regex.so records
# libpcre2.z.so in DT_NEEDED and resolves against the ROM library at runtime.
#
# Use -lpthread (not find_library): on multilib x86_64 hosts the absolute
# /usr/lib*/libpthread.so is a linker script emitting OUTPUT_FORMAT(elf32-i386),
# which forces ld.lld into x86-32 mode and breaks ARM cross-linking.
# -lpthread is sysroot-aware and matches how pcre2's own CMake links
# Threads::Threads. --as-needed keeps DT_NEEDED consistent with libpcre2-8.so.
if(OHOS)
    set(PCRE2_Z_LIB ${PCRE2_INSTALL_DIR}/lib/libpcre2.z.so)
    message(STATUS "Re-linking pcre2 as libpcre2.z.so for OHOS...")

    set(RELINK_EXTRA_LIBS "-Wl,--as-needed" "-lpthread")

    # Build the target triple from CMAKE_SYSTEM_PROCESSOR; TRIPLE is set in
    # the toolchain file as a normal variable and may not propagate here.
    # arm32 also needs -march=armv7-a, otherwise clang falls back to the
    # host target (elf32-i386) and linking fails.
    set(RELINK_TARGET ${CMAKE_SYSTEM_PROCESSOR}-linux-ohos)
    set(RELINK_FLAGS --target=${RELINK_TARGET})
    if(CMAKE_SYSTEM_PROCESSOR STREQUAL "arm")
        list(APPEND RELINK_FLAGS -march=armv7-a)
    endif()
    if(CANGJIE_TARGET_SYSROOT)
        list(APPEND RELINK_FLAGS --sysroot=${CANGJIE_TARGET_SYSROOT})
    endif()
    separate_arguments(RELINK_LINKER_FLAGS NATIVE_COMMAND "${CMAKE_SHARED_LINKER_FLAGS}")
    # The ROM-compatible libpcre2.z.so keeps DWARF like libpcre2-8.so (see Pcre2KeepDebug.cmake).
    if(STRIP_FLAG)
        list(REMOVE_ITEM RELINK_LINKER_FLAGS "${STRIP_FLAG}")
    endif()
    execute_process(
        COMMAND ${CMAKE_C_COMPILER}
            ${RELINK_FLAGS}
            ${RELINK_LINKER_FLAGS}
            -shared
            -Wl,-soname,libpcre2.z.so
            -Wl,--whole-archive ${PCRE2_INSTALL_DIR}/lib/libpcre2-8.a
            -Wl,--no-whole-archive
            ${RELINK_EXTRA_LIBS}
            -o ${PCRE2_Z_LIB}
        RESULT_VARIABLE relink_result
        OUTPUT_VARIABLE relink_stdout
        ERROR_VARIABLE relink_stderr)
    if(NOT ${relink_result} STREQUAL "0")
        message(STATUS "${relink_stdout}")
        message(STATUS "${relink_stderr}")
        message(FATAL_ERROR "Re-linking pcre2 as libpcre2.z.so Failed!")
    endif()
endif()
