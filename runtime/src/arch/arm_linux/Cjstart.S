// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

    .text
    .p2align        2               // -- Begin function __CJ_Init_Start
    .type   __CJ_Init_Start,%function
__CJ_Init_Start:                        // @__CJ_Init_Start
    .cfi_startproc

// %bb.0:
    push    {r4, lr}
    .cfi_def_cfa_offset 8
    .cfi_offset lr, -4
    .cfi_offset r4, -8

    ldr     r0, .LCJMetadataStart_0
.LPC_0:
    ldr     r0, [pc, r0]
    mov     r1, #1
    bl      MRT_LibraryOnLoad

    pop     {r4, lr}
    bx      lr

.LCJMetadataStart_0:
    .word  __CJMetadataStart(GOT_PREL)-((.LPC_0+8)-.LCJMetadataStart_0)
.Lfunc_end12:
    .size   __CJ_Init_Start, .Lfunc_end12-__CJ_Init_Start
    .cfi_endproc

    .section        .init_array.0,"aw",%init_array
    .p2align        2
    .word  __CJ_Init_Start

    .text
    .p2align        2               // -- Begin function __CJ_Fini_End
    .type   __CJ_Fini_End,%function
__CJ_Fini_End:                        // @__CJ_Fini_End
    .cfi_startproc
// %bb.0:
    push {r4, lr}
    .cfi_def_cfa_offset 8
    .cfi_offset lr, -4
    .cfi_offset r4, -8

    ldr     r0, .LCJMetadataStart_1
.LPC_1:
    ldr     r0, [pc, r0]
    bl      MRT_LibraryUnLoad
    pop     {r4, lr}
    bx      lr

.LCJMetadataStart_1:
    .word  __CJMetadataStart(GOT_PREL)-((.LPC_1+8)-.LCJMetadataStart_1)
.Lfunc_end:
    .size   __CJ_Fini_End, .Lfunc_end-__CJ_Fini_End
    .cfi_endproc

    .section        .fini_array.0,"aw",%fini_array
    .p2align        2
    .word  __CJ_Fini_End

.macro CJMETA_RANGE sec, flags
    .pushsection \sec,"\flags",%progbits
    .popsection
    .weak   __start_\sec
    .hidden __start_\sec
    .weak   __stop_\sec
    .hidden __stop_\sec
    .word   __start_\sec
    .word   __stop_\sec
.endm

    .section  cjmeta_header,"awR",%progbits
    .p2align  4
    .globl __CJMetadataStart
    .hidden __CJMetadataStart
    .globl _CJMetadataStart
    .protected _CJMetadataStart
_CJMetadataStart:
__CJMetadataStart:
    .long 0x12345678
    .long 0x80000001
    .long 3 // flags (low word): CJ_HEADER_FLAG_MANAGED_CODE_MAP | CJ_HEADER_FLAG_COMPACT_FUNC_MAP
    .long 0 // flags (high word)
    CJMETA_RANGE cjmeta_sdk_version, awR
    CJMETA_RANGE cjmeta_methodinfo, aR
    CJMETA_RANGE cjmeta_globalinitfunc, awR
    CJMETA_RANGE cjmeta_stringpooldict, aR
    CJMETA_RANGE cjmeta_stringpool, aR
    CJMETA_RANGE cjmeta_stackmap, aR
    CJMETA_RANGE cjmeta_gctib, aR
    CJMETA_RANGE cjmeta_gcroots, awR
    CJMETA_RANGE cjmeta_typetemplate, awR
    CJMETA_RANGE cjmeta_typeinfo, awR
    CJMETA_RANGE cjmeta_type_fields, awR
    CJMETA_RANGE cjmeta_mtable, awR
    CJMETA_RANGE cjmeta_innerty_eds, awR
    CJMETA_RANGE cjmeta_outerty_eds, aR
    CJMETA_RANGE cjmeta_static_generic_ti, aR
    CJMETA_RANGE cjmeta_gcflags, aR
    CJMETA_RANGE cjmeta_reflect_pkginfo, awR
    CJMETA_RANGE cjmeta_reflect_gv, awR
    CJMETA_RANGE cjmeta_reflect_generic_ti, awR
    CJMETA_RANGE cjmeta_type_ext, awR
    CJMETA_RANGE cjmeta_funcmap, awR
    CJMETA_RANGE cjmeta_funcmap3, aR
