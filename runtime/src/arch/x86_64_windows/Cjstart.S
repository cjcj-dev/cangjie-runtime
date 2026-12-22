// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

    .text
    .p2align  4, 0x90
__CJ_Init_Start:                        # @__CJ_Init_Start
.seh_proc __CJ_Init_Start
# %bb.0:
    subq  $40, %rsp
    .seh_stackalloc 40
    .seh_endprologue
    leaq  .L_CJMetadataHeader(%rip), %rcx
    movl  $1, %edx
    leaq __CJ_NativeRegistrationV1(%rip), %r8
    callq MRT_LibraryOnLoadPendingV1
    addq  $40, %rsp
    retq
    .seh_endproc
                                            # -- End function
    .section  .ctors,"dw"
    .p2align  3
    .quad __CJ_Init_Start

    .text
    .p2align  4, 0x90
__CJ_Fini_End:                        # @__CJ_Fini_End
.seh_proc __CJ_Fini_End
# %bb.0:
    subq  $40, %rsp
    .seh_stackalloc 40
    .seh_endprologue
    movq __CJ_NativeRegistrationV1(%rip), %rcx
    callq MRT_LibraryNativeDetachV1
    addq  $40, %rsp
    retq
    .seh_endproc
                                            # -- End function
    .section  .dtors,"dw"
    .p2align  3
    .quad __CJ_Fini_End

.macro CJMETA_COFF_BOUNDS sec, flags, name
    .section \sec\()$a,"\flags"
    .p2align 4
.Lstart_\name:
    .section \sec\()$z,"\flags"
.Lstop_\name:
.endm

    CJMETA_COFF_BOUNDS .cjsdkv, dw, sdk_version
    CJMETA_COFF_BOUNDS .cjmthd, dr, methodinfo
    CJMETA_COFF_BOUNDS .cjinitF, dw, globalinitfunc
    CJMETA_COFF_BOUNDS .cjspdct, dr, stringpooldict
    CJMETA_COFF_BOUNDS .cjsp, dr, stringpool
    CJMETA_COFF_BOUNDS .cjsm, dr, stackmap
    CJMETA_COFF_BOUNDS .cjgctib, dr, gctib
    CJMETA_COFF_BOUNDS .cjgcrts, dw, gcroots
    CJMETA_COFF_BOUNDS .cjtt, dw, typetemplate
    CJMETA_COFF_BOUNDS .cjti, dw, typeinfo
    CJMETA_COFF_BOUNDS .cjfield, dw, type_fields
    CJMETA_COFF_BOUNDS .cjmtbl, dw, mtable
    CJMETA_COFF_BOUNDS .cjinty, dw, innerty_eds
    CJMETA_COFF_BOUNDS .cjouty, dr, outerty_eds
    CJMETA_COFF_BOUNDS .cjsgt, dr, static_generic_ti
    CJMETA_COFF_BOUNDS .cjgcflg, dr, gcflags
    CJMETA_COFF_BOUNDS .cjrflp, dw, reflect_pkginfo
    CJMETA_COFF_BOUNDS .cjrflv, dw, reflect_gv
    CJMETA_COFF_BOUNDS .cjrflg, dw, reflect_generic_ti
    CJMETA_COFF_BOUNDS .cjtpe, dw, type_ext
    // lld-link discards zero-size output sections. Keep both optional
    // maps linkable when empty, with the byte outside the reported range.
    CJMETA_COFF_BOUNDS .cjfuncmap, dw, managed_code_map
    .byte 0

    .section .cjfuncmap3$a,"dr"
    .p2align 3
.Lstart_compact_func_map:
    .section .cjfuncmap3$z,"dr"
    .p2align 3
.Lstop_compact_func_map:
    .byte 0

    .section  .header,"dw"
    .p2align  4
.L_CJMetadataHeader:
    .long 0x12345678
    .long 0x80000001
    .quad 3 // flags: CJ_HEADER_FLAG_MANAGED_CODE_MAP | CJ_HEADER_FLAG_COMPACT_FUNC_MAP
    .quad .Lstart_sdk_version
    .quad .Lstop_sdk_version
    .quad .Lstart_methodinfo
    .quad .Lstop_methodinfo
    .quad .Lstart_globalinitfunc
    .quad .Lstop_globalinitfunc
    .quad .Lstart_stringpooldict
    .quad .Lstop_stringpooldict
    .quad .Lstart_stringpool
    .quad .Lstop_stringpool
    .quad .Lstart_stackmap
    .quad .Lstop_stackmap
    .quad .Lstart_gctib
    .quad .Lstop_gctib
    .quad .Lstart_gcroots
    .quad .Lstop_gcroots
    .quad .Lstart_typetemplate
    .quad .Lstop_typetemplate
    .quad .Lstart_typeinfo
    .quad .Lstop_typeinfo
    .quad .Lstart_type_fields
    .quad .Lstop_type_fields
    .quad .Lstart_mtable
    .quad .Lstop_mtable
    .quad .Lstart_innerty_eds
    .quad .Lstop_innerty_eds
    .quad .Lstart_outerty_eds
    .quad .Lstop_outerty_eds
    .quad .Lstart_static_generic_ti
    .quad .Lstop_static_generic_ti
    .quad .Lstart_gcflags
    .quad .Lstop_gcflags
    .quad .Lstart_reflect_pkginfo
    .quad .Lstop_reflect_pkginfo
    .quad .Lstart_reflect_gv
    .quad .Lstop_reflect_gv
    .quad .Lstart_reflect_generic_ti
    .quad .Lstop_reflect_generic_ti
    .quad .Lstart_type_ext
    .quad .Lstop_type_ext
    .quad .Lstart_managed_code_map
    .quad .Lstop_managed_code_map
    .quad .Lstart_compact_func_map
    .quad .Lstop_compact_func_map

    // Pointer to the image's .header metadata table, dereferenced by
    // X86AsmPrinter::emitMetadataAddress() in _CGP* package pre-init hooks.
    .section .rdata,"dr"
    .p2align 3
    .globl __CJMetadataStart
__CJMetadataStart:
    .quad .L_CJMetadataHeader

    // Each mapped construction gets a new runtime-owned cookie. This slot is
    // validated only after exact native retention, never on the query path.
    .bss
    .p2align 3
    .globl __CJ_NativeRegistrationV1
__CJ_NativeRegistrationV1:
    .quad 0
