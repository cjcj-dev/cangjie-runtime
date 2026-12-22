# Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
# This source file is part of the Cangjie project, licensed under Apache-2.0
# with Runtime Library Exception.
#
# See https://cangjie-lang.cn/pages/LICENSE for license information.

get_filename_component(CMAKE_DIR "${CMAKE_CURRENT_LIST_FILE}" PATH)
include("${CMAKE_DIR}/darwin_toolchain.cmake")
 
set(CMAKE_SYSTEM_NAME "ios")
set(CMAKE_SYSTEM_PROCESSOR "x86_64")
set(TRIPLE x86_64-apple-ios-simulator)
if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
    # Clang infers a missing version from the SDK name; an unpacked iPhoneSimulator.sdk yields iOS 5.
    set(TRIPLE x86_64-apple-ios11-simulator)
endif()
set(CXX_COMPATIBLE_TRIPLE x86_64-apple-ios12-simulator)
set(TARGET_TRIPLE_DIRECTORY_PREFIX ios_simulator_x86_64)
 
add_compile_options(--target=${TRIPLE})
add_link_options(--target=${TRIPLE})
 
set(IOS ON)
set(IOS_PLATFORM SIMULATOR)
set(IOS_PLATFORM_LOCATION "iPhoneSimulator.platform")
set(IOS_SDK_NAME iphonesimulator)
include("${CMAKE_CURRENT_LIST_DIR}/ios_sdk.cmake")
