/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

#include <wchar.h>
#include <wctype.h>

// wasi-libc spells WEOF as an unsigned literal even when Clang's wint_t is signed.
// Keep its value and compare it in the same type that fgetwc returns.
#undef WEOF
#define WEOF ((wint_t)-1)
