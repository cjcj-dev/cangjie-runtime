// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

    .text
    .p2align  4, 0x90
__CJ_Init_Start:                        # @__CJ_Init_Start
    .cfi_startproc
# %bb.0:
    pushq %rax
    .cfi_def_cfa_offset 16
    leaq  __CJMetadataStart(%rip), %rdi
    movl  $1, %esi
#if defined(__ANDROID__) || defined(__OHOS__)
    leaq  __CJ_ImageRetainV1(%rip), %rdx
    callq MRT_LibraryOnLoadRetainedV1@PLT
#else
    callq MRT_LibraryOnLoad@PLT
#endif
    popq  %rax
    .cfi_def_cfa_offset 8
    retq
.Lfunc_end:
    .size __CJ_Init_Start, .Lfunc_end-__CJ_Init_Start
    .cfi_endproc
#if defined(__ANDROID__) || defined(__OHOS__)
    .globl __CJ_ImageRetainV1
    .protected __CJ_ImageRetainV1
    .type __CJ_ImageRetainV1,@function
__CJ_ImageRetainV1:
    .cfi_startproc
    pushq %rcx
    .cfi_def_cfa_offset 16
    callq dlopen@PLT
    popq %rcx
    .cfi_def_cfa_offset 8
    retq
    .size __CJ_ImageRetainV1, .-__CJ_ImageRetainV1
    .cfi_endproc
#endif
                                            # -- End function
    .section  .init_array.0,"aw",@init_array
    .p2align  3
    .quad __CJ_Init_Start

    .text
    .p2align  4, 0x90
__CJ_Fini_End:                        # @__CJ_Fini_End
     .cfi_startproc
# %bb.0:
    pushq %rax
    .cfi_def_cfa_offset 16
    leaq  __CJMetadataStart(%rip), %rdi
    callq MRT_LibraryUnLoad@PLT
    popq  %rax
    .cfi_def_cfa_offset 8
    retq
.Lfunc_fini_end:
    .size __CJ_Fini_End, .Lfunc_fini_end-__CJ_Fini_End
    .cfi_endproc
                                            # -- End function
    .section  .fini_array.0,"aw",@fini_array
    .p2align  3
    .quad __CJ_Fini_End

.macro CJMETA_RANGE sec
    .weak   __start_\sec
    .hidden __start_\sec
    .weak   __stop_\sec
    .hidden __stop_\sec
    .quad   __start_\sec
    .quad   __stop_\sec
.endm

    .section  cjmeta_header,"awR",@progbits
    .p2align  4
    .globl __CJMetadataStart
    .hidden __CJMetadataStart
    .globl _CJMetadataStart
    .protected _CJMetadataStart
_CJMetadataStart:
__CJMetadataStart:
    .long 0x12345678
    .long 0x80000001
    .quad 0
    CJMETA_RANGE cjmeta_sdk_version
    CJMETA_RANGE cjmeta_methodinfo
    CJMETA_RANGE cjmeta_globalinitfunc
    CJMETA_RANGE cjmeta_stringpooldict
    CJMETA_RANGE cjmeta_stringpool
    CJMETA_RANGE cjmeta_stackmap
    CJMETA_RANGE cjmeta_gctib
    CJMETA_RANGE cjmeta_gcroots
    CJMETA_RANGE cjmeta_typetemplate
    CJMETA_RANGE cjmeta_typeinfo
    CJMETA_RANGE cjmeta_type_fields
    CJMETA_RANGE cjmeta_mtable
    CJMETA_RANGE cjmeta_innerty_eds
    CJMETA_RANGE cjmeta_outerty_eds
    CJMETA_RANGE cjmeta_static_generic_ti
    CJMETA_RANGE cjmeta_gcflags
    CJMETA_RANGE cjmeta_reflect_pkginfo
    CJMETA_RANGE cjmeta_reflect_gv
    CJMETA_RANGE cjmeta_reflect_generic_ti
    CJMETA_RANGE cjmeta_type_ext
