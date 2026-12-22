# Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
#
# This source file is part of the Cangjie project, licensed under Apache-2.0
# with Runtime Library Exception.
#
# See https://cangjie-lang.cn/pages/LICENSE for license information.

function(query_macos_sdk option output)
    execute_process(
        COMMAND xcrun --sdk macosx "${option}"
        RESULT_VARIABLE rc
        OUTPUT_VARIABLE value
        ERROR_VARIABLE error
        OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT rc STREQUAL "0" OR value STREQUAL "")
        message(FATAL_ERROR "xcrun --sdk macosx ${option} failed (rc=${rc}, output='${value}'): ${error}")
    endif()
    set(${output} "${value}" PARENT_SCOPE)
endfunction()

# On macOS, CMAKE_OSX_SYSROOT and SDKROOT can also name an SDK (such as "macosx"), which only xcrun resolves.
set(sdk_supplied TRUE)
if(CANGJIE_TARGET_SYSROOT)
    set(CANGJIE_MACOSX_SDK_PATH "${CANGJIE_TARGET_SYSROOT}")
elseif(CMAKE_SYSROOT)
    set(CANGJIE_MACOSX_SDK_PATH "${CMAKE_SYSROOT}")
elseif(IS_DIRECTORY "${CMAKE_OSX_SYSROOT}")
    set(CANGJIE_MACOSX_SDK_PATH "${CMAKE_OSX_SYSROOT}")
elseif(IS_DIRECTORY "$ENV{SDKROOT}")
    set(CANGJIE_MACOSX_SDK_PATH "$ENV{SDKROOT}")
elseif(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "Building for macOS on Linux requires a macOS SDK directory: set CANGJIE_TARGET_SYSROOT "
        "(--target-sysroot), CMAKE_OSX_SYSROOT or SDKROOT")
else()
    set(sdk_supplied FALSE)
    query_macos_sdk(--show-sdk-path CANGJIE_MACOSX_SDK_PATH)
endif()
if(NOT IS_DIRECTORY "${CANGJIE_MACOSX_SDK_PATH}")
    message(FATAL_ERROR "macOS SDK directory does not exist: ${CANGJIE_MACOSX_SDK_PATH}")
endif()

# A supplied SDK can differ from the one selected by xcrun, so read its own version first.
set(CANGJIE_MACOSX_SDK_VERSION "")
set(sdk_settings "${CANGJIE_MACOSX_SDK_PATH}/SDKSettings")
set(sdk_version_pattern "^[0-9]+([.][0-9]+)?([.][0-9]+)?$")
if(sdk_supplied AND EXISTS "${sdk_settings}.json" AND NOT CMAKE_VERSION VERSION_LESS 3.19) # string(JSON)
    file(READ "${sdk_settings}.json" settings)
    string(JSON version ERROR_VARIABLE json_error GET "${settings}" Version)
    if(NOT json_error AND version MATCHES "${sdk_version_pattern}")
        set(CANGJIE_MACOSX_SDK_VERSION "${version}")
    endif()
endif()
if(sdk_supplied AND CANGJIE_MACOSX_SDK_VERSION STREQUAL "" AND EXISTS "${sdk_settings}.plist")
    file(READ "${sdk_settings}.plist" settings)
    if(settings MATCHES "<key>Version</key>[ \t\r\n]*<string>([0-9]+([.][0-9]+)?([.][0-9]+)?)</string>")
        set(CANGJIE_MACOSX_SDK_VERSION "${CMAKE_MATCH_1}")
    endif()
endif()
if(CANGJIE_MACOSX_SDK_VERSION STREQUAL "" AND CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
    # Without xcrun, the directory name is the last source. MacOSX.sdk is usually a link to the versioned directory.
    get_filename_component(sdk_real_path "${CANGJIE_MACOSX_SDK_PATH}" REALPATH)
    foreach(path "${sdk_real_path}" "${CANGJIE_MACOSX_SDK_PATH}")
        if(CANGJIE_MACOSX_SDK_VERSION STREQUAL "" AND
           path MATCHES "/MacOSX([0-9]+([.][0-9]+)?([.][0-9]+)?)[.]sdk/?$")
            set(CANGJIE_MACOSX_SDK_VERSION "${CMAKE_MATCH_1}")
        endif()
    endforeach()
    if(CANGJIE_MACOSX_SDK_VERSION STREQUAL "")
        message(FATAL_ERROR "Cannot determine the macOS SDK version of ${CANGJIE_MACOSX_SDK_PATH}: SDKSettings.json "
            "and SDKSettings.plist provide no Version, and the directory is not named MacOSX<version>.sdk")
    endif()
elseif(CANGJIE_MACOSX_SDK_VERSION STREQUAL "")
    query_macos_sdk(--show-sdk-version CANGJIE_MACOSX_SDK_VERSION)
    if(NOT CANGJIE_MACOSX_SDK_VERSION MATCHES "${sdk_version_pattern}")
        message(FATAL_ERROR "Invalid macOS SDK version from xcrun: '${CANGJIE_MACOSX_SDK_VERSION}'")
    endif()
endif()
message(STATUS "CANGJIE_MACOSX_SDK_PATH: ${CANGJIE_MACOSX_SDK_PATH}")
message(STATUS "CANGJIE_MACOSX_SDK_VERSION: ${CANGJIE_MACOSX_SDK_VERSION}")
