# Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
# This source file is part of the Cangjie project, licensed under Apache-2.0
# with Runtime Library Exception.
#
# See https://cangjie-lang.cn/pages/LICENSE for license information.


add_subdirectory(native)

set(CONVERT_SRCS
    base.cj
    float_pow5_table.cj
    parsable.cj
    formattable.cj
    CACHE INTERNAL "")
