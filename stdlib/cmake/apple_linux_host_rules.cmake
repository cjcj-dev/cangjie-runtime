# Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
#
# This source file is part of the Cangjie project, licensed under Apache-2.0
# with Runtime Library Exception.
#

# CMake's Platform/Darwin.cmake enables -rpath from the version reported by sw_vers. That is empty on
# Linux, which leaves @rpath install names unsupported and lists dependent dylibs on the link line.
set(CMAKE_SHARED_LIBRARY_RUNTIME_C_FLAG "-Wl,-rpath,")
set(CMAKE_SHARED_LIBRARY_RUNTIME_CXX_FLAG "-Wl,-rpath,")
unset(CMAKE_LINK_DEPENDENT_LIBRARY_FILES)
