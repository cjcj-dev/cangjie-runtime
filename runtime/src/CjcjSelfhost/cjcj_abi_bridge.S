// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.
//
// Minimal 1-byte `ret` package lifecycle stubs for all 11 `--freestanding`
// cjcj-runtime packages linked into libcangjie-runtime.{so,a}, plus internal
// x86_64 TSO atomic helpers and unused non-generic struct `TypeInfo` ABI
// placeholders (all localized by objcopy --keep-global-symbols so zero
// `__atomic_*` or `*.ti` symbols are exported).
//
// Hosted Cangjie callers (stdlib or user code) that `import rt_*.*` emit calls
// to `_CGP<len><pkg>{ii,il,if}Hv` in their package init/literal/fini hooks.
// Because `--freestanding` prunes package init hooks (freestanding runtime
// packages use compile-time constants / zero-initialized BSS globals), these
// 1-byte `ret` stubs allow any hosted Cangjie package to import all 11 runtime
// `.cjo` modules and link directly against `-l:libcangjie-runtime.so` with zero
// `foreign func`, zero `@C`, and zero extra `.a` archives.

    .macro FreestandingPkgInitStubs, pkgLen, pkgName
    .section .text._CGP\pkgLen\pkgName\()iiHv,"ax",@progbits
    .p2align 4
    .global _CGP\pkgLen\pkgName\()iiHv
    .type _CGP\pkgLen\pkgName\()iiHv, @function
_CGP\pkgLen\pkgName\()iiHv:
    .cfi_startproc
    retq
    .cfi_endproc
    .size _CGP\pkgLen\pkgName\()iiHv, .-_CGP\pkgLen\pkgName\()iiHv

    .section .text._CGP\pkgLen\pkgName\()ilHv,"ax",@progbits
    .p2align 4
    .global _CGP\pkgLen\pkgName\()ilHv
    .type _CGP\pkgLen\pkgName\()ilHv, @function
_CGP\pkgLen\pkgName\()ilHv:
    .cfi_startproc
    retq
    .cfi_endproc
    .size _CGP\pkgLen\pkgName\()ilHv, .-_CGP\pkgLen\pkgName\()ilHv

    .section .text._CGP\pkgLen\pkgName\()ifHv,"ax",@progbits
    .p2align 4
    .global _CGP\pkgLen\pkgName\()ifHv
    .type _CGP\pkgLen\pkgName\()ifHv, @function
_CGP\pkgLen\pkgName\()ifHv:
    .cfi_startproc
    retq
    .cfi_endproc
    .size _CGP\pkgLen\pkgName\()ifHv, .-_CGP\pkgLen\pkgName\()ifHv
    .endm

    FreestandingPkgInitStubs 6, rt_obj
    FreestandingPkgInitStubs 6, rt_asm
    FreestandingPkgInitStubs 6, rt_sys
    FreestandingPkgInitStubs 6, rt_mem
    FreestandingPkgInitStubs 9, rt_loader
    FreestandingPkgInitStubs 6, rt_zgc
    FreestandingPkgInitStubs 8, rt_sched
    FreestandingPkgInitStubs 12, rt_zgc_cycle
    FreestandingPkgInitStubs 7, rt_sync
    FreestandingPkgInitStubs 5, rt_eh
    FreestandingPkgInitStubs 6, rt_api

// Internal-only x86_64 TSO atomic helpers for rt_obj / rt_zgc_cycle / rt_api
// (localized by `objcopy --keep-global-symbols` so zero `__atomic_*` symbols
// are exported from libcangjie-runtime.{so,a}).
    .section .text.__atomic_load_2,"ax",@progbits
    .p2align 4
    .global __atomic_load_2
    .type __atomic_load_2, @function
__atomic_load_2:
    .cfi_startproc
    movzwl  (%rdi), %eax
    retq
    .cfi_endproc
    .size __atomic_load_2, .-__atomic_load_2

    .section .text.__atomic_load_4,"ax",@progbits
    .p2align 4
    .global __atomic_load_4
    .type __atomic_load_4, @function
__atomic_load_4:
    .cfi_startproc
    movl    (%rdi), %eax
    retq
    .cfi_endproc
    .size __atomic_load_4, .-__atomic_load_4

    .section .text.__atomic_load_8,"ax",@progbits
    .p2align 4
    .global __atomic_load_8
    .type __atomic_load_8, @function
__atomic_load_8:
    .cfi_startproc
    movq    (%rdi), %rax
    retq
    .cfi_endproc
    .size __atomic_load_8, .-__atomic_load_8

    .section .text.__atomic_store_4,"ax",@progbits
    .p2align 4
    .global __atomic_store_4
    .type __atomic_store_4, @function
__atomic_store_4:
    .cfi_startproc
    cmpl    $5, %edx
    je      1f
    movl    %esi, (%rdi)
    retq
1:
    xchgl   %esi, (%rdi)
    retq
    .cfi_endproc
    .size __atomic_store_4, .-__atomic_store_4

    .section .text.__atomic_store_8,"ax",@progbits
    .p2align 4
    .global __atomic_store_8
    .type __atomic_store_8, @function
__atomic_store_8:
    .cfi_startproc
    cmpl    $5, %edx
    je      1f
    movq    %rsi, (%rdi)
    retq
1:
    xchgq   %rsi, (%rdi)
    retq
    .cfi_endproc
    .size __atomic_store_8, .-__atomic_store_8

    .section .text.__atomic_fetch_or_2,"ax",@progbits
    .p2align 4
    .global __atomic_fetch_or_2
    .type __atomic_fetch_or_2, @function
__atomic_fetch_or_2:
    .cfi_startproc
    movzwl  (%rdi), %eax
1:
    movl    %eax, %ecx
    orl     %esi, %ecx
    lock cmpxchgw %cx, (%rdi)
    jne     1b
    retq
    .cfi_endproc
    .size __atomic_fetch_or_2, .-__atomic_fetch_or_2

    .section .text.__atomic_fetch_and_2,"ax",@progbits
    .p2align 4
    .global __atomic_fetch_and_2
    .type __atomic_fetch_and_2, @function
__atomic_fetch_and_2:
    .cfi_startproc
    movzwl  (%rdi), %eax
1:
    movl    %eax, %ecx
    andl    %esi, %ecx
    lock cmpxchgw %cx, (%rdi)
    jne     1b
    retq
    .cfi_endproc
    .size __atomic_fetch_and_2, .-__atomic_fetch_and_2

// Internal-only 96-byte zeroed TypeInfo ABI placeholders for cross-package
// non-generic freestanding value-struct method calls (`thisTypeInfo` trailing
// ABI parameter is never read by non-generic struct methods; localized by
// `objcopy --keep-global-symbols` so zero `*.ti` symbols are exported).
    .macro FreestandingStructTiStub, symName
    .section .rodata.cjcj_ti_stub,"a",@progbits
    .p2align 3
    .global "\symName"
    .type "\symName", @object
"\symName":
    .zero 96
    .size "\symName", 96
    .endm

    FreestandingStructTiStub rt_obj:FramePrologueView.ti
    FreestandingStructTiStub rt_obj:GCTibSlotStream.ti
    FreestandingStructTiStub rt_obj:StackMapTableView.ti
    FreestandingStructTiStub rt_sched:ProcessorRunQueue.ti
    FreestandingStructTiStub rt_zgc:ZAllocBuffer.ti
    FreestandingStructTiStub rt_zgc:ZColorState.ti
    FreestandingStructTiStub rt_zgc:ZForwarding.ti
    FreestandingStructTiStub rt_zgc:ZGranuleMap.ti
    FreestandingStructTiStub rt_zgc:ZMarkStackEntry.ti
    FreestandingStructTiStub rt_zgc:ZPage.ti

    .section .note.GNU-stack,"",@progbits
