// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

// Regression for "register r14/x20 is not recorded" / "wrong stack pointer
// register info" (zStackWatermark.cpp process_frame). Managed callers keep live
// stack pointers in callee-saved registers across safepoint-capable runtime
// entries:
//   - CJ_MCC_NewCJThread / CJ_MCC_NewCJThreadNoReturn (ConstructMutator exits
//     its saferegion through ProcessSafepointIfRequested),
//   - CJ_MCC_OnFinalizerCreated / CJ_MCC_ReferenceInvokeFinalize (run managed
//     finalizer registration/callbacks that can park or safepoint),
//   - CJ_MCC_ReferenceWaitPending (Monitor::wait enters a saferegion via
//     MutatorBlockInVMPreprocess and polls safepoints on exit).
// The stack watermark walk only knows where callee-saved registers were saved
// when the frame returning into the caller is a CalleeSavedRegistersStub
// (FrameType::C2R_STUB, StackInfo.cpp UpdateRegisterMap); a plain alias or C++
// entry is a RUNTIME frame that drops the register map.

#ifdef _WIN64
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#include <cstdint>

#include "gc_unittest.hpp"
#include "Common/StackType.h"

using namespace MapleRuntime;
using namespace MapleRuntime::GcUnit;

namespace {
bool ReturnsThroughC2RStub(const char* entry)
{
#ifdef _WIN64
    HMODULE mod = GetModuleHandleA("libcangjie-runtime.dll");
    if (mod == nullptr) { mod = GetModuleHandleA(nullptr); }
    void* address = reinterpret_cast<void*>(GetProcAddress(mod, entry));
#else
    void* address = dlsym(RTLD_DEFAULT, entry);
#endif
    if (address == nullptr) { return false; }
    // A return address strictly inside the entry body, as left by `call funcName`.
    MachineFrame frame(nullptr, reinterpret_cast<const uint32_t*>(reinterpret_cast<uintptr_t>(address) + 4));
    return frame.IsC2RStubFrame();
}
} // namespace

GC_TEST(SpawnEntryC2RStub, existing_safepoint_entry_is_c2r_stub)
{
#if defined(_WIN64) || ((defined(__linux__) || defined(__APPLE__)) && (defined(__x86_64__) || defined(__aarch64__) || defined(__arm__)))
    GC_EXPECT_TRUE(ReturnsThroughC2RStub("CJ_MCC_MutexLock"));
    GC_EXPECT_TRUE(ReturnsThroughC2RStub("CJ_MCC_FutureWait"));
#endif
}

GC_TEST(SpawnEntryC2RStub, new_cjthread_entries_record_callee_saved)
{
#if defined(_WIN64) || ((defined(__linux__) || defined(__APPLE__)) && (defined(__x86_64__) || defined(__aarch64__) || defined(__arm__)))
    GC_EXPECT_TRUE(ReturnsThroughC2RStub("CJ_MCC_NewCJThread"));
    GC_EXPECT_TRUE(ReturnsThroughC2RStub("CJ_MCC_NewCJThreadNoReturn"));
#endif
}

GC_TEST(SpawnEntryC2RStub, finalizer_and_reference_entries_record_callee_saved)
{
#if defined(_WIN64) || ((defined(__linux__) || defined(__APPLE__)) && (defined(__x86_64__) || defined(__aarch64__) || defined(__arm__)))
    GC_EXPECT_TRUE(ReturnsThroughC2RStub("CJ_MCC_OnFinalizerCreated"));
    GC_EXPECT_TRUE(ReturnsThroughC2RStub("CJ_MCC_ReferenceInvokeFinalize"));
    GC_EXPECT_TRUE(ReturnsThroughC2RStub("CJ_MCC_ReferenceWaitPending"));
#endif
}

// Regression for "register r12 is not recorded" / "wrong stack pointer register info"
// (zStackWatermark.cpp:140) when ZGC Mark walks a thread inside CJ_MCC_ExclusiveScope ->
// MCC_NewExclusiveCJThread -> MutatorManager::ConstructMutator (ScopedEnterSaferegion),
// before MRT_SaveC2NContext publishes unwindPCForExclusiveStub. IsExclusiveStubFrame()
// must recognize the entire post-save stub body, not only the single unwindPCForExclusiveStub PC.
GC_TEST(SpawnEntryC2RStub, exclusive_scope_body_records_callee_saved)
{
#if defined(_WIN64) || (defined(__linux__) && (defined(__x86_64__) || defined(__aarch64__) || defined(__arm__))) || \
    (defined(__APPLE__) && defined(__aarch64__))
#ifdef _WIN64
    HMODULE mod = GetModuleHandleA("libcangjie-runtime.dll");
    if (mod == nullptr) { mod = GetModuleHandleA(nullptr); }
    void* address = reinterpret_cast<void*>(GetProcAddress(mod, "CJ_MCC_ExclusiveScope"));
#else
    void* address = dlsym(RTLD_DEFAULT, "CJ_MCC_ExclusiveScope");
#endif
    GC_EXPECT_TRUE(address != nullptr);
    const auto base = reinterpret_cast<uintptr_t>(address);
    // Prologue entry before callee-saved register stores must NOT match.
    GC_EXPECT_FALSE(MachineFrame(nullptr, reinterpret_cast<const uint32_t*>(base)).IsExclusiveStubFrame());
    // Scan the stub body; an exact-PC check matches at most 1 address, whereas
    // body-range classification covers MCC_NewExclusiveCJThread and all other calls.
    size_t matched = 0;
#if defined(__aarch64__) || defined(__arm__)
    constexpr size_t step = 4;
#else
    constexpr size_t step = 1;
#endif
    for (size_t off = step; off < 320; off += step) {
        if (MachineFrame(nullptr, reinterpret_cast<const uint32_t*>(base + off)).IsExclusiveStubFrame()) {
            ++matched;
        }
    }
    GC_EXPECT_TRUE(matched > 16);
#endif
}
