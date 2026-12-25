# CjWasmJspiAsm.s in the standard exception encoding (try_table), which CJW_WASIP3 requires.
# Only Wasm locals survive a switch. No C prologue, spill or cleanup may
# execute between changing __stack_pointer and entering the destination.
    .globaltype __stack_pointer, i32
    .functype cjw_fiber_create (i32) -> (i32)
    .functype cjw_fiber_destroy (i32, i32) -> ()
    .functype cjw_fiber_suspend (i32, i32) -> (i32)
    .functype cjw_fiber_resume (i32, i32) -> ()

# cjw_jspi_entry(body, arg). The control block is just above the slab.
    .section .text.cjw_jspi_entry,"",@
    .hidden cjw_jspi_entry
    .globl cjw_jspi_entry
    .type cjw_jspi_entry,@function
cjw_jspi_entry:
    .functype cjw_jspi_entry (i32, i32) -> ()
    .local i32, exnref
    global.get __stack_pointer
    call cjw_fiber_create
    local.tee 2
    global.set __stack_pointer
    block () -> (exnref)
    try_table (catch_all_ref 0)
    local.get 2  # private owner argument to body, never recovered from TLS by the caller
    local.get 1
    local.get 0
    call_indirect (i32, i32) -> ()
    end_try_table
    local.get 2
    global.get __stack_pointer
    local.get 2
    i32.load 0
    global.set __stack_pointer
    call cjw_fiber_destroy
    return
    end_block
    local.set 3
    local.get 2
    global.get __stack_pointer
    local.get 2
    i32.load 0
    global.set __stack_pointer
    call cjw_fiber_destroy
    local.get 3
    throw_ref
    end_function

# cjw_fiber_import(fiber, frameless_import, arg). On JSPI resume the
# ambient host SP may differ from the one at entry (synchronous re-entry).
    .section .text.cjw_fiber_import,"",@
    .hidden cjw_fiber_import
    .globl cjw_fiber_import
    .type cjw_fiber_import,@function
cjw_fiber_import:
    .functype cjw_fiber_import (i32, i32, i32) -> ()
    .local i32, exnref
    local.get 0
    global.get __stack_pointer
    local.tee 3
    call cjw_fiber_suspend
    global.set __stack_pointer
    block () -> (exnref)
    try_table (catch_all_ref 0)
    local.get 2
    local.get 1
    call_indirect (i32) -> ()
    end_try_table
    local.get 0
    global.get __stack_pointer
    local.get 3
    global.set __stack_pointer
    call cjw_fiber_resume
    return
    end_block
    local.set 4
    local.get 0
    global.get __stack_pointer
    local.get 3
    global.set __stack_pointer
    call cjw_fiber_resume
    local.get 4
    throw_ref
    end_function
