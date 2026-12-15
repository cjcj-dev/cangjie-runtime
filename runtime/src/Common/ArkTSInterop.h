// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#ifndef MRT_ARKTS_INTEROP_H
#define MRT_ARKTS_INTEROP_H

#include "RuntimeConfig.h"

#ifdef __cplusplus
extern "C" {
#endif

struct ArkTSInteropCallbacks {
    void* (*createEngine)();
    UpdateStackInfoFunc updateStackInfo;
    unsigned long long (*getContext)(void*);
};

#if defined(__OHOS__)
MRT_EXPORT void RegisterArkTSInteropCallbacks(const struct ArkTSInteropCallbacks* callbacks);
void* CJ_MRT_ARKTS_CreateEngine();
#endif

#ifdef __cplusplus
}
#endif

#endif // MRT_ARKTS_INTEROP_H
