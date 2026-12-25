// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.
//
// Minimal freestanding package lifecycle return stubs (`1-byte retq` on x86_64,
// `4-byte ret` on AArch64) for all 11 `--freestanding` cjcj-runtime packages
// linked into libcangjie-runtime.{so,a}, plus internal hardware acquire/release
// atomic helpers and unused non-generic struct `TypeInfo` ABI placeholders
// (all localized by `objcopy --keep-global-symbols` so zero `__atomic_*` or
// `*.ti` symbols are exported).
//
// Hosted Cangjie callers (stdlib or user code) that `import rt_*.*` emit calls
// to `_CGP<len><pkg>{ii,il,if}Hv` in their package init/literal/fini hooks.
// Because `--freestanding` prunes package init hooks (freestanding runtime
// packages use compile-time constants / zero-initialized BSS globals), these
// return stubs allow any hosted Cangjie package to import all 11 runtime `.cjo`
// modules and link directly against `-l:libcangjie-runtime.so` with zero
// `foreign func`, zero `@C`, and zero extra `.a` archives on both Linux x86_64
// and Linux AArch64.

#if !defined(__x86_64__) && !defined(__aarch64__)
#error "cjcj_abi_bridge.S supports only x86_64 and aarch64 ELF targets"
#endif

    .macro FreestandingPkgInitStub, symName
    .section .text.\symName,"ax",%progbits
#if defined(__x86_64__)
    .p2align 4
#elif defined(__aarch64__)
    .p2align 2
#endif
    .global \symName
    .type \symName, %function
\symName:
    .cfi_startproc
#if defined(__x86_64__)
    retq
#elif defined(__aarch64__)
    ret
#endif
    .cfi_endproc
    .size \symName, .-\symName
    .endm

    .macro FreestandingPkgInitStubs, pkgLen, pkgName
    FreestandingPkgInitStub _CGP\pkgLen\pkgName\()iiHv
    FreestandingPkgInitStub _CGP\pkgLen\pkgName\()ilHv
    FreestandingPkgInitStub _CGP\pkgLen\pkgName\()ifHv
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

// Internal-only hardware acquire/release atomic helpers matching the
// `rt_obj/object_header.cj:35-56` `@FastNative foreign` atomic surface.
// Each helper resides in its own `.text.__atomic_*` section so `ld -r --gc-sections`
// discards unreferenced helpers and `objcopy --keep-global-symbols` localizes
// any referenced helper (`0` `__atomic_*` symbols exported from libcangjie-runtime).

#if defined(__x86_64__)

    .section .text.__atomic_load_2,"ax",%progbits
    .p2align 4
    .global __atomic_load_2
    .type __atomic_load_2, %function
__atomic_load_2:
    .cfi_startproc
    movzwl  (%rdi), %eax
    retq
    .cfi_endproc
    .size __atomic_load_2, .-__atomic_load_2

    .section .text.__atomic_load_4,"ax",%progbits
    .p2align 4
    .global __atomic_load_4
    .type __atomic_load_4, %function
__atomic_load_4:
    .cfi_startproc
    movl    (%rdi), %eax
    retq
    .cfi_endproc
    .size __atomic_load_4, .-__atomic_load_4

    .section .text.__atomic_load_8,"ax",%progbits
    .p2align 4
    .global __atomic_load_8
    .type __atomic_load_8, %function
__atomic_load_8:
    .cfi_startproc
    movq    (%rdi), %rax
    retq
    .cfi_endproc
    .size __atomic_load_8, .-__atomic_load_8

    .section .text.__atomic_store_2,"ax",%progbits
    .p2align 4
    .global __atomic_store_2
    .type __atomic_store_2, %function
__atomic_store_2:
    .cfi_startproc
    xchgw   %si, (%rdi)
    retq
    .cfi_endproc
    .size __atomic_store_2, .-__atomic_store_2

    .section .text.__atomic_store_4,"ax",%progbits
    .p2align 4
    .global __atomic_store_4
    .type __atomic_store_4, %function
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

    .section .text.__atomic_store_8,"ax",%progbits
    .p2align 4
    .global __atomic_store_8
    .type __atomic_store_8, %function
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

    .section .text.__atomic_fetch_or_2,"ax",%progbits
    .p2align 4
    .global __atomic_fetch_or_2
    .type __atomic_fetch_or_2, %function
__atomic_fetch_or_2:
    .cfi_startproc
    movzwl  (%rdi), %eax
1:
    movl    %eax, %ecx
    orl     %esi, %ecx
    lock cmpxchgw %cx, (%rdi)
    jne     1b
    movzwl  %ax, %eax
    retq
    .cfi_endproc
    .size __atomic_fetch_or_2, .-__atomic_fetch_or_2

    .section .text.__atomic_fetch_and_2,"ax",%progbits
    .p2align 4
    .global __atomic_fetch_and_2
    .type __atomic_fetch_and_2, %function
__atomic_fetch_and_2:
    .cfi_startproc
    movzwl  (%rdi), %eax
1:
    movl    %eax, %ecx
    andl    %esi, %ecx
    lock cmpxchgw %cx, (%rdi)
    jne     1b
    movzwl  %ax, %eax
    retq
    .cfi_endproc
    .size __atomic_fetch_and_2, .-__atomic_fetch_and_2

#elif defined(__aarch64__)

    .section .text.__atomic_load_2,"ax",%progbits
    .p2align 2
    .global __atomic_load_2
    .type __atomic_load_2, %function
__atomic_load_2:
    .cfi_startproc
    ldarh   w0, [x0]
    ret
    .cfi_endproc
    .size __atomic_load_2, .-__atomic_load_2

    .section .text.__atomic_load_4,"ax",%progbits
    .p2align 2
    .global __atomic_load_4
    .type __atomic_load_4, %function
__atomic_load_4:
    .cfi_startproc
    ldar    w0, [x0]
    ret
    .cfi_endproc
    .size __atomic_load_4, .-__atomic_load_4

    .section .text.__atomic_load_8,"ax",%progbits
    .p2align 2
    .global __atomic_load_8
    .type __atomic_load_8, %function
__atomic_load_8:
    .cfi_startproc
    ldar    x0, [x0]
    ret
    .cfi_endproc
    .size __atomic_load_8, .-__atomic_load_8

    .section .text.__atomic_store_2,"ax",%progbits
    .p2align 2
    .global __atomic_store_2
    .type __atomic_store_2, %function
__atomic_store_2:
    .cfi_startproc
    stlrh   w1, [x0]
    ret
    .cfi_endproc
    .size __atomic_store_2, .-__atomic_store_2

    .section .text.__atomic_store_4,"ax",%progbits
    .p2align 2
    .global __atomic_store_4
    .type __atomic_store_4, %function
__atomic_store_4:
    .cfi_startproc
    stlr    w1, [x0]
    ret
    .cfi_endproc
    .size __atomic_store_4, .-__atomic_store_4

    .section .text.__atomic_store_8,"ax",%progbits
    .p2align 2
    .global __atomic_store_8
    .type __atomic_store_8, %function
__atomic_store_8:
    .cfi_startproc
    stlr    x1, [x0]
    ret
    .cfi_endproc
    .size __atomic_store_8, .-__atomic_store_8

    .section .text.__atomic_fetch_or_2,"ax",%progbits
    .p2align 2
    .global __atomic_fetch_or_2
    .type __atomic_fetch_or_2, %function
__atomic_fetch_or_2:
    .cfi_startproc
1:
    ldaxrh  w2, [x0]
    orr     w3, w2, w1
    stlxrh  w4, w3, [x0]
    cbnz    w4, 1b
    mov     w0, w2
    ret
    .cfi_endproc
    .size __atomic_fetch_or_2, .-__atomic_fetch_or_2

    .section .text.__atomic_fetch_and_2,"ax",%progbits
    .p2align 2
    .global __atomic_fetch_and_2
    .type __atomic_fetch_and_2, %function
__atomic_fetch_and_2:
    .cfi_startproc
1:
    ldaxrh  w2, [x0]
    and     w3, w2, w1
    stlxrh  w4, w3, [x0]
    cbnz    w4, 1b
    mov     w0, w2
    ret
    .cfi_endproc
    .size __atomic_fetch_and_2, .-__atomic_fetch_and_2

#endif

// Internal-only 96-byte zeroed TypeInfo ABI placeholders for cross-package
// non-generic freestanding value-struct method calls (`thisTypeInfo` trailing
// ABI parameter is never read by non-generic struct methods; localized by
// `objcopy --keep-global-symbols` so zero `*.ti` symbols are exported).
    .macro FreestandingStructTiStub, symName
    .section .rodata.cjcj_ti_stub,"a",%progbits
    .p2align 3
    .global "\symName"
    .type "\symName", %object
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

    .section .note.GNU-stack,"",%progbits
