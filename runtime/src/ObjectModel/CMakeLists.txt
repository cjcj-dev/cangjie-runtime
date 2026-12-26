# Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
# This source file is part of the Cangjie project, licensed under Apache-2.0
# with Runtime Library Exception.
#
# See https://cangjie-lang.cn/pages/LICENSE for license information.

set(SRC_LIST
    "MObject.cpp"
    "MClass.cpp"
    "MFunc.cpp"
    "PackageInfo.cpp"
    "FieldInfo.cpp"
    "MethodInfo.cpp"
)
if (CJCJ_SELFHOST_RUNTIME)
    # `rt_loader/src/func_desc.cj`; `MFuncDesc::GetStringFromDict` is inline.
    list(REMOVE_ITEM SRC_LIST "MFunc.cpp")
    if (CJCJ_SELFHOST_LOADER)
        # `rt_loader/src/object_model.cj`
        list(REMOVE_ITEM SRC_LIST "PackageInfo.cpp")
    endif()
endif()
add_library(ObjectModel STATIC ${SRC_LIST})