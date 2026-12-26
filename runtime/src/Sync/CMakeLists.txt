# Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
# This source file is part of the Cangjie project, licensed under Apache-2.0
# with Runtime Library Exception.
#
# See https://cangjie-lang.cn/pages/LICENSE for license information.

if (CJCJ_SELFHOST_SCHED)
    # cjcj-runtime rt_sync replaces Sync.cpp; only GC reference access stays in C++.
    set(SRC_LIST "SyncGcGlue.cpp")
else()
    set(SRC_LIST "Sync.cpp")
endif()
add_library(Sync STATIC ${SRC_LIST})
