// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

    .text
    .p2align        2               // -- Begin function __CJ_Init_Start
__CJ_Init_Start:                        // @__CJ_Init_Start
    .cfi_startproc
// %bb.0:
    str     x30, [sp, #-16]!        // 8-byte Folded Spill
    .cfi_def_cfa_offset 16
    .cfi_offset w30, -16
    adrp    x0, L_CJMetadataHeader@PAGE
    add     x0, x0, L_CJMetadataHeader@PAGEOFF
    mov     w1, #1
    // GOT-indirect call, as in aarch64_ios: bl cannot reach the runtime under code-model=large,
    // and x16 (IP0) is free here.
    adrp    x16, _MRT_LibraryOnLoad@GOTPAGE
    ldr     x16, [x16, _MRT_LibraryOnLoad@GOTPAGEOFF]
    blr     x16
    ldr     x30, [sp], #16          // 8-byte Folded Reload
    ret
Lfunc_end12:
    .cfi_endproc

    .text
    .p2align        2               // -- Begin function __CJ_Fini_End
__CJ_Fini_End:                        // @__CJ_Fini_End
    .cfi_startproc
// %bb.0:
    str     x30, [sp, #-16]!        // 8-byte Folded Spill
    .cfi_def_cfa_offset 16
    .cfi_offset w30, -16
    adrp    x0, L_CJMetadataHeader@PAGE
    add     x0, x0, L_CJMetadataHeader@PAGEOFF
    adrp    x16, _MRT_LibraryUnLoad@GOTPAGE
    ldr     x16, [x16, _MRT_LibraryUnLoad@GOTPAGEOFF]
    blr     x16
    ldr     x30, [sp], #16          // 8-byte Folded Reload
    ret
Lfunc_end:
    .cfi_endproc

    .section  __DATA_CONST,__cjmetaheader
    .p2align  4
L_CJMetadataHeader:
    .long 0x12345678
    .long 0x80000001
    .quad 3 // flags: CJ_HEADER_FLAG_MANAGED_CODE_MAP | CJ_HEADER_FLAG_COMPACT_FUNC_MAP
    .quad section$start$__DATA_CONST$__cjsdkversion
    .quad section$end$__DATA_CONST$__cjsdkversion
    .quad section$start$__DATA_CONST$__cjmethodinfo
    .quad section$end$__DATA_CONST$__cjmethodinfo
    .quad section$start$__DATA_CONST$__cjglobalFunc
    .quad section$end$__DATA_CONST$__cjglobalFunc
    .quad section$start$__DATA_CONST$__cjstrpooldict
    .quad section$end$__DATA_CONST$__cjstrpooldict
    .quad section$start$__DATA_CONST$__cjstrpool
    .quad section$end$__DATA_CONST$__cjstrpool
    .quad section$start$__DATA_CONST$__cjstackmap
    .quad section$end$__DATA_CONST$__cjstackmap
    .quad section$start$__DATA_CONST$__cjgctib
    .quad section$end$__DATA_CONST$__cjgctib
    .quad section$start$__DATA_CONST$__cjgcroots
    .quad section$end$__DATA_CONST$__cjgcroots
    .quad section$start$__CJ_METADATA$__cjtemplate
    .quad section$end$__CJ_METADATA$__cjtemplate
    .quad section$start$__CJ_METADATA$__cjtypeinfo
    .quad section$end$__CJ_METADATA$__cjtypeinfo
    .quad section$start$__DATA_CONST$__cj_fields
    .quad section$end$__DATA_CONST$__cj_fields
    .quad section$start$__CJ_METADATA$__cjmtable
    .quad section$end$__CJ_METADATA$__cjmtable
    .quad section$start$__DATA_CONST$__cjinnerty_eds
    .quad section$end$__DATA_CONST$__cjinnerty_eds
    .quad section$start$__DATA_CONST$__cjouterty_eds
    .quad section$end$__DATA_CONST$__cjouterty_eds
    .quad section$start$__DATA_CONST$__cjstatic_gi
    .quad section$end$__DATA_CONST$__cjstatic_gi
    .quad section$start$__DATA_CONST$__cjgcflags
    .quad section$end$__DATA_CONST$__cjgcflags
    .quad section$start$__DATA_CONST$__cjref_pkginfo
    .quad section$end$__DATA_CONST$__cjref_pkginfo
    .quad section$start$__CJ_METADATA$__cjref_gv
    .quad section$end$__CJ_METADATA$__cjref_gv
    .quad section$start$__DATA_CONST$__cjref_gi
    .quad section$end$__DATA_CONST$__cjref_gi
    .quad section$start$__DATA_CONST$__cjtype_ext
    .quad section$end$__DATA_CONST$__cjtype_ext
    .quad section$start$__CJ_METADATA$__cjfuncmap
    .quad section$end$__CJ_METADATA$__cjfuncmap
    .quad section$start$__DATA_CONST$__cjfuncmap3
    .quad section$end$__DATA_CONST$__cjfuncmap3

    // Public exact-image witness used by ElfUnloadQuiescence Mach-O retention.
    .section __DATA_CONST,__const
    .p2align 3
    .globl __CJMetadataStart
__CJMetadataStart:
    .quad L_CJMetadataHeader

    .section __DATA,__mod_init_func,mod_init_funcs
    .p2align 3
    .xword __CJ_Init_Start

    .section __DATA,__mod_term_func,mod_term_funcs
    .p2align 3
    .xword __CJ_Fini_End
