# Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
# This source file is part of the Cangjie project, licensed under Apache-2.0
# with Runtime Library Exception.
#
# See https://cangjie-lang.cn/pages/LICENSE for license information.

set(SRC_LIST
    "StackInfo.cpp"
    "EhStackInfo.cpp"
    "GcStackInfo.cpp"
    "StackFrameCursor.cpp"
    "../Heap/z/zStackWatermark.cpp"
    "StackGrowStackInfo.cpp"
    "PrintStackInfo.cpp"
    "PrintSignalStackInfo.cpp"
    "UnwindCApi.cpp"
    "FrameInfo.cpp"
    "MangleNameHelper.cpp"
)
if (NOT (CJCJ_SELFHOST_RUNTIME AND CJCJ_SELFHOST_EH))
    list(APPEND SRC_LIST "StackMetadataHelper.cpp")
endif()
if (CJCJ_SELFHOST_RUNTIME AND CJCJ_SELFHOST_EH_FRAME)
    list(APPEND SRC_LIST "EhFrameTable.cpp")
else()
    list(APPEND SRC_LIST "MachineFrame.cpp" "UnwindContext.cpp")
endif()
if (NOT (CJCJ_SELFHOST_RUNTIME AND CJCJ_SELFHOST_EH))
    list(APPEND SRC_LIST
        "${CMAKE_CURRENT_SOURCE_DIR}/../Demangler/Demangler.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../Demangler/DeCompression.cpp")
endif()

include_directories(${CMAKE_CURRENT_SOURCE_DIR}/../Heap)
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/../Demangler)
add_library(UnwindStack STATIC ${SRC_LIST})
