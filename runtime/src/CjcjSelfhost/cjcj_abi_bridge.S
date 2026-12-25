// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.
//
// Minimal 1-byte `ret` package lifecycle stubs for `--freestanding` cjcj-runtime
// packages linked into libcangjie-runtime.{so,a}.
//
// Hosted Cangjie callers (stdlib or user code) that `import rt_obj.*` emit
// calls to `_CGP<len><pkg>{ii,il,if}Hv` in their package init/literal/fini
// hooks. Because `--freestanding` prunes package init hooks (freestanding
// runtime packages have zero managed globals), these 1-byte `ret` stubs allow
// any hosted Cangjie package to import `rt_obj.cjo` and link directly against
// `-l:libcangjie-runtime.so` with zero `foreign func`, zero `@C`, and zero
// extra `.a` archives.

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

    .section .note.GNU-stack,"",@progbits
