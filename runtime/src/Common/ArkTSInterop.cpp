// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#include "Common/ArkTSInterop.h"

#if defined(__OHOS__)
#include <dlfcn.h>

#include "Base/Log.h"
#include "Base/SpinLock.h"

namespace MapleRuntime {
namespace {
SpinLock g_arkTSInteropLock;
ArkTSInteropCallbacks g_arkTSCallbacks {};
bool g_arkTSCallbacksReady = false;

bool ResolveArkTSCallbacksLocked()
{
    if (g_arkTSCallbacksReady) {
        return true;
    }
    void* handler = dlopen("libark_interop.z.so", RTLD_NOW | RTLD_GLOBAL);
    if (handler == nullptr) {
        return false;
    }
    auto createEngine = reinterpret_cast<void* (*)()>(dlsym(handler, "ARKTS_CreateEngine"));
    auto updateStackInfo = reinterpret_cast<UpdateStackInfoFunc>(dlsym(handler, "ARKTS_UpdateStackInfo"));
    auto getContext = reinterpret_cast<unsigned long long (*)(void*)>(dlsym(handler, "ARKTS_GetContext"));
    if (createEngine == nullptr || updateStackInfo == nullptr || getContext == nullptr) {
        dlclose(handler);
        return false;
    }
    g_arkTSCallbacks.createEngine = createEngine;
    g_arkTSCallbacks.updateStackInfo = updateStackInfo;
    g_arkTSCallbacks.getContext = getContext;
    g_arkTSCallbacksReady = true;
    return true;
}

bool GetArkTSCallbacks(ArkTSInteropCallbacks& out)
{
    ScopedEnterSpinLock lock(g_arkTSInteropLock);
    if (!ResolveArkTSCallbacksLocked()) {
        return false;
    }
    out = g_arkTSCallbacks;
    return true;
}
} // namespace

extern "C" MRT_EXPORT void RegisterArkTSInteropCallbacks(const ArkTSInteropCallbacks* callbacks)
{
    if (callbacks == nullptr || callbacks->createEngine == nullptr ||
        callbacks->updateStackInfo == nullptr || callbacks->getContext == nullptr) {
        return;
    }
    ScopedEnterSpinLock lock(g_arkTSInteropLock);
    g_arkTSCallbacks = *callbacks;
    g_arkTSCallbacksReady = true;
}

extern "C" void* CJ_MRT_ARKTS_CreateEngine()
{
    ArkTSInteropCallbacks callbacks {};
    if (!GetArkTSCallbacks(callbacks)) {
        LOG(RTLOG_ERROR, "Failed to find arkts functions.");
        return nullptr;
    }
    void* res = callbacks.createEngine();
    if (res == nullptr) {
        LOG(RTLOG_ERROR, "Failed to create arkts engine.");
        return res;
    }
    unsigned long long arkVm = callbacks.getContext(res);
    if (arkVm == 0) {
        LOG(RTLOG_ERROR, "Failed to get arkvm.");
        return res;
    }
    RegisterArkVMInRuntime(arkVm);
    RegisterStackInfoCallbacks(callbacks.updateStackInfo);
    return res;
}
} // namespace MapleRuntime
#endif
