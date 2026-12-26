# Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
# This source file is part of the Cangjie project, licensed under Apache-2.0
# with Runtime Library Exception.
#
# See https://cangjie-lang.cn/pages/LICENSE for license information.

if (CJCJ_SELFHOST_DIAG)
set(SRC_LIST "${CMAKE_SOURCE_DIR}/src/CjcjSelfhost/DiagPlaceholder.cpp")
else()
set(SRC_LIST
    "CpuProfiler.cpp"
    "SamplesRecord.cpp"
)
endif()
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/../)
add_library(CpuProfiler STATIC ${SRC_LIST})
