# Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
# This source file is part of the Cangjie project, licensed under Apache-2.0
# with Runtime Library Exception.
#
# See https://cangjie-lang.cn/pages/LICENSE for license information.

# bool cjw_call_catching(CjwCall call, void* data): false if `call` threw.
# C++ catch (...) needs __cxa_begin_catch, which reads an exception header that Cangjie exceptions lack.
    .globaltype __stack_pointer, i32
    .section .text.cjw_call_catching,"",@
    .hidden cjw_call_catching
    .globl cjw_call_catching
    .type cjw_call_catching,@function
cjw_call_catching:
    .functype cjw_call_catching (i32, i32) -> (i32)
    .local i32, i32
    global.get __stack_pointer
    local.set 2
    block
    try_table (catch_all 0)
    local.get 1
    local.get 0
    call_indirect (i32) -> ()
    i32.const 1
    return
    end_try_table
    end_block
    local.get 2
    global.set __stack_pointer
    local.get 3
    end_function
