# Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
# This source file is part of the Cangjie project, licensed under Apache-2.0
# with Runtime Library Exception.
#
# See https://cangjie-lang.cn/pages/LICENSE for license information.

set(SRC_LIST
    "CjFile.cpp"
)

include_directories(${CMAKE_CURRENT_SOURCE_DIR})
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/../)
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/../../)
add_library(CjFile STATIC ${SRC_LIST})
if (CJCJ_SELFHOST_RUNTIME AND CJCJ_SELFHOST_LOADER_ELF)
    set_source_files_properties("CjFile.cpp" PROPERTIES COMPILE_DEFINITIONS "CJCJ_SELFHOST_LOADER_ELF=1")
endif()
