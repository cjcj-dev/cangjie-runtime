# Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
# This source file is part of the Cangjie project, licensed under Apache-2.0
# with Runtime Library Exception.
#
# See https://cangjie-lang.cn/pages/LICENSE for license information.

cmake_minimum_required(VERSION 3.14.1)

set(Python_ADDITIONAL_VERSIONS 3.7)
find_package (Python3 COMPONENTS Interpreter REQUIRED)
if(NOT Python3_FOUND)
    message(FATAL_ERROR
        "Unable to find Python interpreter, required for builds and testing.
        Please install Python or specify the Python3_EXECUTABLE CMake variable.")
endif()
if(${Python3_VERSION} VERSION_LESS 3.7 )
    message(FATAL_ERROR "Python 3.7 or newer is required. Current python version is " ${Python3_VERSION})
endif()

enable_language(ASM)

include_directories(${PROJECT_SOURCE_DIR}/../../include)

if (CMAKE_SYSTEM_NAME MATCHES "Linux")
    set(OS_PREFIX "linux")
elseif (CMAKE_SYSTEM_NAME MATCHES "Windows")
    set(OS_PREFIX "windows")
elseif (CMAKE_SYSTEM_NAME MATCHES "Darwin" OR CMAKE_SYSTEM_NAME MATCHES "iOS")
    set(OS_PREFIX "macos")
endif ()

IF(CMAKE_HOST_UNIX)
    set(CMAKE_C_COMPILE_OBJECT "<CMAKE_C_COMPILER> <DEFINES> -DVOSFILENAME='\"$(notdir \$(patsubst \"%\",%, $(abspath <SOURCE>)))\"' <INCLUDES> <FLAGS> -o <OBJECT> -c <SOURCE>")
    set(CMAKE_CXX_COMPILE_OBJECT "<CMAKE_CXX_COMPILER> <DEFINES> -DVOSFILENAME='\"$(notdir \$(patsubst \"%\",%, $(abspath <SOURCE>)))\"' <INCLUDES> <FLAGS> -o <OBJECT> -c <SOURCE>")
ELSE()
    set(CMAKE_C_COMPILE_OBJECT "<CMAKE_C_COMPILER> <DEFINES> <INCLUDES> <FLAGS> -o <OBJECT> -c <SOURCE>")
    set(CMAKE_CXX_COMPILE_OBJECT "<CMAKE_CXX_COMPILER> <DEFINES> <INCLUDES> <FLAGS> -o <OBJECT> -c <SOURCE>")
ENDIF()

add_subdirectory(base)
add_subdirectory(runtime)
add_subdirectory(sync)
add_subdirectory(syscall)
add_subdirectory(aio)
add_subdirectory(trace)

set(LIBRARY_OUTPUT_PATH ${RUNTIME_OUTPUT_ROOT}/lib)

# Resolve the prefix at install time, including staged DESTDIR installations.
function(install_cjthread_postprocess program)
    set(arguments "")
    foreach(argument IN LISTS ARGN)
        string(APPEND arguments " \"${argument}\"")
    endforeach()
    install(CODE "
        execute_process(COMMAND \"${program}\"${arguments}
            \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/lib/${TARGET_ARCH}${SANITIZER_SUBPATH}/libcangjie-thread.a\"
            RESULT_VARIABLE postprocess_result)
        if(NOT \"\${postprocess_result}\" STREQUAL \"0\")
            message(FATAL_ERROR \"${program}: libcangjie-thread.a: \${postprocess_result}\")
        endif()"
        COMPONENT cangjie-thread)
endfunction()

add_library(cangjie-thread ${LIBTYPE}
$<TARGET_OBJECTS:schedule>
$<TARGET_OBJECTS:log>
$<TARGET_OBJECTS:netpoll>
$<TARGET_OBJECTS:basetime>
$<TARGET_OBJECTS:timer>
$<TARGET_OBJECTS:syscall>
$<TARGET_OBJECTS:waitqueue>
$<TARGET_OBJECTS:sema>
$<TARGET_OBJECTS:external>
)

if ((${PLATFORM_NAME} STREQUAL "ios_cangjie" OR ${PLATFORM_NAME} STREQUAL "ios_simulator_aarch64_cangjie" OR
     ${PLATFORM_NAME} STREQUAL "mac_x86_64_cangjie" OR ${PLATFORM_NAME} STREQUAL "mac_aarch64_cangjie" OR
     ${PLATFORM_NAME} STREQUAL "ios_cangjie_x86_64" OR ${PLATFORM_NAME} STREQUAL "ios_simulator_x86_64_cangjie") AND
    ("${APPLE_STATIC_BUILD}" STREQUAL "true"))
    set(_CJTHREAD_MACHO_RENAME_ARGS
        "${CMAKE_SOURCE_DIR}/../../build/rename_section.py" macho
        --compiler "${CMAKE_C_COMPILER}")
    if (${PLATFORM_NAME} STREQUAL "ios_simulator_aarch64_cangjie")
        list(APPEND _CJTHREAD_MACHO_RENAME_ARGS --target "arm64-apple-ios11-simulator")
    elseif (${PLATFORM_NAME} STREQUAL "ios_simulator_x86_64_cangjie")
        list(APPEND _CJTHREAD_MACHO_RENAME_ARGS --target "x86_64-apple-ios11-simulator")
    elseif (${PLATFORM_NAME} STREQUAL "ios_cangjie" OR ${PLATFORM_NAME} STREQUAL "ios_cangjie_x86_64")
        list(APPEND _CJTHREAD_MACHO_RENAME_ARGS --target "arm64-apple-ios11")
    elseif (${PLATFORM_NAME} STREQUAL "mac_x86_64_cangjie")
        list(APPEND _CJTHREAD_MACHO_RENAME_ARGS --target "x86_64-apple-darwin")
        if (CMAKE_OSX_DEPLOYMENT_TARGET)
            list(APPEND _CJTHREAD_MACHO_RENAME_ARGS "--min-version-flag=-mmacosx-version-min=${CMAKE_OSX_DEPLOYMENT_TARGET}")
        endif()
    elseif (${PLATFORM_NAME} STREQUAL "mac_aarch64_cangjie")
        list(APPEND _CJTHREAD_MACHO_RENAME_ARGS --target "arm64-apple-darwin")
        if (CMAKE_OSX_DEPLOYMENT_TARGET)
            list(APPEND _CJTHREAD_MACHO_RENAME_ARGS "--min-version-flag=-mmacosx-version-min=${CMAKE_OSX_DEPLOYMENT_TARGET}")
        endif()
    elseif (CMAKE_OSX_DEPLOYMENT_TARGET)
        list(APPEND _CJTHREAD_MACHO_RENAME_ARGS "--min-version-flag=-mmacosx-version-min=${CMAKE_OSX_DEPLOYMENT_TARGET}")
    endif()
    if (CMAKE_IOS_SDK_ROOT)
        list(APPEND _CJTHREAD_MACHO_RENAME_ARGS --sysroot "${CMAKE_IOS_SDK_ROOT}")
    elseif (CMAKE_OSX_SYSROOT)
        list(APPEND _CJTHREAD_MACHO_RENAME_ARGS --sysroot "${CMAKE_OSX_SYSROOT}")
    endif()
    add_custom_command(TARGET cangjie-thread PRE_BUILD
        COMMAND "${Python3_EXECUTABLE}" ${_CJTHREAD_MACHO_RENAME_ARGS}
            "$<TARGET_OBJECTS:schedule>"
            "$<TARGET_OBJECTS:log>"
            "$<TARGET_OBJECTS:netpoll>"
            "$<TARGET_OBJECTS:basetime>"
            "$<TARGET_OBJECTS:timer>"
            "$<TARGET_OBJECTS:syscall>"
            "$<TARGET_OBJECTS:waitqueue>"
            "$<TARGET_OBJECTS:sema>"
            "$<TARGET_OBJECTS:external>"
        VERBATIM
    )
endif()

if (TARGET_ARCH)
install(TARGETS cangjie-thread ARCHIVE DESTINATION lib/${TARGET_ARCH}${SANITIZER_SUBPATH})
set(STRIP_PROGRAM strip)

if (NOT (CMAKE_SYSTEM_NAME STREQUAL "Darwin" OR CMAKE_SYSTEM_NAME STREQUAL "iOS"))
    get_filename_component(_CJ_THREAD_TOOLCHAIN_BIN_DIR "${CMAKE_C_COMPILER}" DIRECTORY)
    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        # llvm-objcopy does not support --rename-section on COFF; prefer GNU objcopy.
        find_program(CJTHREAD_OBJCOPY
            NAMES objcopy x86_64-w64-mingw32-objcopy llvm-objcopy
            HINTS "${_CJ_THREAD_TOOLCHAIN_BIN_DIR}"
            REQUIRED)
        install_cjthread_postprocess(${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/../../build/rename_section.py coff --objcopy ${CJTHREAD_OBJCOPY} --prefix .text_th$m)
    else()
        if (CMAKE_OBJCOPY AND EXISTS "${CMAKE_OBJCOPY}")
            set(CJTHREAD_OBJCOPY "${CMAKE_OBJCOPY}")
        else()
            find_program(CJTHREAD_OBJCOPY
                NAMES llvm-objcopy objcopy
                HINTS "${_CJ_THREAD_TOOLCHAIN_BIN_DIR}"
                REQUIRED)
        endif()
        install_cjthread_postprocess(${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/../../build/rename_section.py elf --objcopy ${CJTHREAD_OBJCOPY} --target-section cjthread_text)
    endif()
endif()
if(CMAKE_BUILD_TYPE MATCHES "Release" OR CMAKE_BUILD_TYPE MATCHES "MinSizeRel")
    if (CMAKE_SYSTEM_NAME STREQUAL "Darwin" OR CMAKE_SYSTEM_NAME STREQUAL "iOS")
    install_cjthread_postprocess(${STRIP_PROGRAM} -x)
    else()
    install_cjthread_postprocess(${STRIP_PROGRAM} --strip-unneeded)
    endif()
endif()
endif()

if(${OS} STREQUAL "linux")
add_library(cangjie-aio ${LIBTYPE}
$<TARGET_OBJECTS:schdfd>
$<TARGET_OBJECTS:sock>
$<TARGET_OBJECTS:tcpsock>
$<TARGET_OBJECTS:domainsock>
$<TARGET_OBJECTS:udpsock>
$<TARGET_OBJECTS:rawsock>
)
elseif(${OS} STREQUAL "windows")
add_library(cangjie-aio ${LIBTYPE}
$<TARGET_OBJECTS:schdfd>
$<TARGET_OBJECTS:sock>
$<TARGET_OBJECTS:tcpsock>
$<TARGET_OBJECTS:udpsock>
$<TARGET_OBJECTS:rawsock>
)
elseif(${OS} STREQUAL "macos")
add_library(cangjie-aio ${LIBTYPE}
$<TARGET_OBJECTS:schdfd>
$<TARGET_OBJECTS:sock>
$<TARGET_OBJECTS:tcpsock>
$<TARGET_OBJECTS:domainsock>
$<TARGET_OBJECTS:udpsock>
$<TARGET_OBJECTS:rawsock>
)
elseif(${OS} STREQUAL "ios")
add_library(cangjie-aio ${LIBTYPE}
$<TARGET_OBJECTS:schdfd>
$<TARGET_OBJECTS:sock>
$<TARGET_OBJECTS:tcpsock>
$<TARGET_OBJECTS:domainsock>
$<TARGET_OBJECTS:udpsock>
$<TARGET_OBJECTS:rawsock>
)
endif()

add_library(cjthread-trace ${LIBTYPE}
$<TARGET_OBJECTS:trace>
)
if (TARGET cangjie-aio AND TARGET_ARCH)
    install(TARGETS cangjie-aio ARCHIVE DESTINATION lib/${TARGET_ARCH}${SANITIZER_SUBPATH})
endif()
