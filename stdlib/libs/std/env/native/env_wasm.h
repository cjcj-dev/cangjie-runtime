/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

#ifndef CJ_ENV_WASM_H
#define CJ_ENV_WASM_H

#include <stdint.h>

/* Callers hold the std.env mutex and copy borrowed results before releasing it.
 * A missing entry returns success with a null value. Other failures return nonzero.
 * Enumeration returns a null-terminated table, including for an empty environment.
 */
int32_t CJ_ENV_GetEnv(const char* name, const char** value);
int32_t CJ_ENV_SetEnv(const char* name, const char* value, int32_t overwrite);
int32_t CJ_ENV_RemoveEnv(const char* name);
int32_t CJ_ENV_GetAllEnv(const char* const** values);
#if defined(__wasi__)
char* CJ_ENV_GetCwd(void);
#endif
_Noreturn void CJ_ENV_Exit(int32_t status);

#endif
