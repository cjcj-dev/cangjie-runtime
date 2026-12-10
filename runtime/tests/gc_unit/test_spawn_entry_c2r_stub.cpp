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

#ifdef __APPLE__
#include <TargetConditionals.h>
#endif
#ifdef _WIN64
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#include <cstdint>

#include "gc_unittest.hpp"
#include "Common/StackType.h"
#include "runtime_stub_symbols.hpp"
#include "Common/ScopedObjectAccess.h"
#include "Common/Runtime.h"
#include "Concurrency/ConcurrencyModel.h"
#include "Heap/z/zAddress.hpp"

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

#if defined(__linux__) && (defined(__x86_64__) || defined(__aarch64__) || defined(__arm__))
using Classifier = bool (MachineFrame::*)() const;
bool Classifies(uintptr_t pc, Classifier classifier)
{
    return (MachineFrame(nullptr, reinterpret_cast<const uint32_t*>(pc)).*classifier)();
}

void CheckBody(const char* start, const char* end, Classifier classifier)
{
    const uintptr_t begin = RuntimeStubSymbol(start);
    const uintptr_t limit = RuntimeStubSymbol(end);
    GC_EXPECT_TRUE(limit > begin + 4);
    GC_EXPECT_FALSE(Classifies(begin - 1, classifier));
    GC_EXPECT_FALSE(Classifies(begin, classifier));
    GC_EXPECT_TRUE(Classifies(begin + 4, classifier));
    GC_EXPECT_TRUE(Classifies(begin + (limit - begin) / 2, classifier));
    // The final CALL can return exactly to the first restore instruction.
    GC_EXPECT_TRUE(Classifies(limit, classifier));
    GC_EXPECT_FALSE(Classifies(limit + 1, classifier));
    GC_EXPECT_FALSE(Classifies(limit + 4, classifier));
}
#endif
} // namespace

GC_TEST(SpawnEntryC2RStub, newly_wrapped_entries_record_callee_saved)
{
#if defined(_WIN64) || ((defined(__linux__) || defined(__APPLE__)) && (defined(__x86_64__) || defined(__aarch64__) || defined(__arm__)))
    const char* entries[] = {"CJ_MCC_ThrowException", "CJ_MCC_LoadPackage", "CJ_MCC_GetSubPackages",
        "CJ_MCC_StartCpuProfiling", "CJ_MCC_StopCpuProfiling", "CJ_MCC_SetReferenceMethods",
        "CJ_MRT_PreInitializePackage"};
#ifdef __linux__
    const uintptr_t begin = RuntimeStubSymbol("unwindPCForC2RStubStart");
    const uintptr_t end = RuntimeStubSymbol("unwindPCForC2RStubEnd");
#endif
    for (const char* entry : entries) {
        const uintptr_t address = RuntimeEntry(entry);
        std::fprintf(stderr, "C2R_ENTRY %s pc=%p\n", entry, reinterpret_cast<void*>(address));
        GC_EXPECT_TRUE(address != 0);
#ifdef __linux__
        GC_EXPECT_TRUE(address > begin && address < end);
#endif
        GC_EXPECT_TRUE(ReturnsThroughC2RStub(entry));
    }
    const uintptr_t overflow = RuntimeEntry("CJ_MCC_ThrowStackOverflowError");
    GC_EXPECT_TRUE(overflow != 0);
#ifdef __linux__
    GC_EXPECT_TRUE(overflow > begin && overflow < end);
    GC_EXPECT_TRUE(ReturnsThroughC2RStub("CJ_MCC_ThrowStackOverflowError"));
#endif
#endif
}

GC_TEST(SpawnEntryC2RStub, post_save_body_bounds)
{
#if defined(__linux__) && (defined(__x86_64__) || defined(__aarch64__) || defined(__arm__))
    CheckBody("unwindPCForC2NStubStart", "unwindPCForC2NStubEnd", &MachineFrame::IsC2NStubFrame);
    CheckBody("unwindPCForC2NFailureStart", "unwindPCForC2NFailureEnd", &MachineFrame::IsC2NStubFrame);
    CheckBody("unwindPCForStackGrowStubStart", "unwindPCForStackGrowStubEnd", &MachineFrame::IsStackGrowStubFrame);
    CheckBody("unwindPCForSafepointHandlerStubStart", "unwindPCForSafepointHandlerStubEnd", &MachineFrame::IsSafepointHandlerStubFrame);
#if defined(__x86_64__) || defined(__aarch64__)
    CheckBody("unwindPCForReturnSafepointHandlerStubStart", "unwindPCForReturnSafepointHandlerStubEnd", &MachineFrame::IsReturnSafepointHandlerStubFrame);
#endif
    CheckBody("unwindPCForExclusiveStubStart", "unwindPCForExclusiveStubEnd", &MachineFrame::IsExclusiveStubFrame);
#endif
}

#if defined(__linux__) && defined(__x86_64__)
namespace {
// Locate actual rel32 CALLs in the linked stub, accepting a direct destination
// or the ordinary x86 ELF PLT jump. No instruction offsets copied from source.
uintptr_t CallReturnTo(uintptr_t begin, uintptr_t end, uintptr_t target)
{
    for (uintptr_t pc = begin; pc + 5 <= end; ++pc) {
        if (*reinterpret_cast<const uint8_t*>(pc) != 0xe8) { continue; }
        int32_t displacement;
        std::memcpy(&displacement, reinterpret_cast<void*>(pc + 1), sizeof(displacement));
        uintptr_t destination = pc + 5 + displacement;
        if (destination == target) { return pc + 5; }
        // Only inspect destinations inside this stub's loaded image.
        Dl_info source {}, callee {};
        if (!dladdr(reinterpret_cast<void*>(begin), &source) ||
            !dladdr(reinterpret_cast<void*>(destination), &callee) || source.dli_fbase != callee.dli_fbase) { continue; }
        const auto* jump = reinterpret_cast<const uint8_t*>(destination);
        if (jump[0] == 0xff && jump[1] == 0x25) {
            std::memcpy(&displacement, jump + 2, sizeof(displacement));
            uintptr_t resolved;
            std::memcpy(&resolved, reinterpret_cast<void*>(destination + 6 + displacement), sizeof(resolved));
            if (resolved == target) { return pc + 5; }
        }
    }
    return 0;
}
}
GC_TEST(SpawnEntryC2RStub, c2n_leave_and_failure_real_return_pcs)
{
    const uintptr_t leave = RuntimeEntry("MRT_C2N_Leave");
    const uintptr_t throwing = RuntimeEntry("MCC_ThrowStackOverflowError");
    GC_EXPECT_TRUE(leave != 0 && throwing != 0);
    const uintptr_t leaveReturn = CallReturnTo(RuntimeStubSymbol("unwindPCForC2NStubStart"),
        RuntimeStubSymbol("unwindPCForC2NStubEnd"), leave);
    const uintptr_t failureReturn = CallReturnTo(RuntimeStubSymbol("unwindPCForC2NFailureStart"),
        RuntimeStubSymbol("unwindPCForC2NFailureEnd"), throwing);
    GC_EXPECT_TRUE(leaveReturn != 0 && failureReturn != 0);
    GC_EXPECT_TRUE(Classifies(leaveReturn, &MachineFrame::IsC2NStubFrame));
    GC_EXPECT_TRUE(Classifies(failureReturn, &MachineFrame::IsC2NStubFrame));
    GC_EXPECT_FALSE(Classifies(RuntimeEntry("CJ_MCC_C2NStub"), &MachineFrame::IsC2NStubFrame));
}
#endif

#ifndef _WIN64
namespace {
class TransitionModel final : public ConcurrencyModel {
public:
    void VisitGCRoots(RootVisitor*) override {}
    size_t GetReservedStackSize() const override { return 0; }
    bool GetStackGuardCheckFlag() const override { return false; }
};
class TransitionRuntime final : public Runtime {
public:
    TransitionRuntime() : previous(runtime) { runtime = this; mutatorManager = &manager; concurrencyModel = &model; }
    ~TransitionRuntime() override { runtime = previous; }
    RuntimeParam GetRuntimeParam() const override { return RuntimeParam {}; }
    void SetGCThreshold(uint64_t) override {}
private:
    Runtime* previous;
    MutatorManager manager;
    TransitionModel model;
};
struct TransitionOwner {
    TransitionRuntime runtime;
    Mutator owner;
    ThreadLocalData* tls = ThreadLocal::GetThreadLocalData();
    Mutator* savedMutator = tls->mutator;
    ThreadType savedType = tls->threadType;
    uintptr_t savedPoll = tls->GetPollWord();
    bool savedRegistration = tls->markFlushRegistered;
    FrameAddress frame {};
    uint32_t instruction = 0;
    TransitionOwner()
    {
        tls->SetMutator(&owner);
        tls->threadType = ThreadType::CJ_PROCESSOR;
        owner.SetManagedContext(true);
        owner.SetInSaferegion(Mutator::SAFE_REGION_FALSE);
        auto& context = owner.GetUnwindContext();
        context.frameInfo.mFrame.SetFA(&frame);
        context.frameInfo.mFrame.SetIP(&instruction);
        context.frameInfo.mFrame.SetSP(reinterpret_cast<uintptr_t>(&frame));
        context.frameInfo.SetFrameType(FrameType::NATIVE);
        context.anchorFA = reinterpret_cast<uint32_t*>(&frame);
        context.SetUnwindContextStatus(UnwindContextStatus::RELIABLE);
        tls->SetPollWord(ThreadLocalData::DisarmedPollWord);
    }
    ~TransitionOwner()
    {
        if (!savedRegistration && tls->markFlushRegistered) {
            MutatorManager::Instance().UnregisterMarkFlushThread(tls);
        }
        tls->SetMutator(savedMutator);
        tls->threadType = savedType;
        tls->SetPollWord(savedPoll);
    }
    void CheckTop()
    {
        const auto& context = owner.GetUnwindContext();
        GC_EXPECT_TRUE(context.frameInfo.mFrame.GetFA() == &frame);
        GC_EXPECT_TRUE(context.frameInfo.mFrame.GetIP() == &instruction);
        GC_EXPECT_EQ(context.frameInfo.mFrame.GetSP(), reinterpret_cast<uintptr_t>(&frame));
        GC_EXPECT_EQ(context.frameInfo.GetFrameType(), FrameType::NATIVE);
        GC_EXPECT_TRUE(context.anchorFA == reinterpret_cast<uint32_t*>(&frame));
    }
};
}

GC_TEST(UnwindTopLifetime, ReliableExceptionCaptureRestoresCompleteTop)
{
    TransitionOwner fixture;
    struct EpochScope {
        uint32_t saved = *ZPointerStoreGoodMaskLowOrderBitsAddr;
        ~EpochScope() { *ZPointerStoreGoodMaskLowOrderBitsAddr = saved; }
    } epoch;
    // Delimit the native capture at this live frame. The anchored EH tests in
    // test_return_safepoint_regmap.cpp separately exercise register metadata;
    // this scene isolates RELIABLE publication/restoration without pretending
    // that a C++ test function is a managed frame.
    fixture.owner.GetUnwindContext().anchorFA = reinterpret_cast<uint32_t*>(__builtin_frame_address(0));
    *ZPointerStoreGoodMaskLowOrderBitsAddr = epoch.saved ^ ZPointerRememberedMask;
    GC_EXPECT_FALSE(fixture.owner.GetStackWatermark().processing_started());
    ProcessExceptionStackWatermark(fixture.owner);
    GC_EXPECT_TRUE(fixture.owner.GetStackWatermark().processing_started());
    GC_EXPECT_TRUE(fixture.owner.GetStackWatermark().IsDone());
    auto& context = fixture.owner.GetUnwindContext();
    GC_EXPECT_TRUE(context.frameInfo.mFrame.GetFA() == &fixture.frame);
    GC_EXPECT_TRUE(context.frameInfo.mFrame.GetIP() == &fixture.instruction);
    GC_EXPECT_EQ(context.frameInfo.mFrame.GetSP(), reinterpret_cast<uintptr_t>(&fixture.frame));
    GC_EXPECT_EQ(context.frameInfo.GetFrameType(), FrameType::NATIVE);
    GC_EXPECT_EQ(context.GetUnwindContextStatus(), UnwindContextStatus::RELIABLE);
    GC_EXPECT_TRUE(context.anchorFA == reinterpret_cast<uint32_t*>(__builtin_frame_address(0)));
    GC_EXPECT_EQ(fixture.tls->GetPollWord(), ThreadLocalData::DisarmedPollWord);
    // The defensive RestoreContext check must remain idempotent for this epoch.
    ProcessExceptionStackWatermark(fixture.owner);
    GC_EXPECT_TRUE(context.frameInfo.mFrame.GetFA() == &fixture.frame);
}

GC_COMPONENT_TEST(UnwindTopLifetime, ScopedRestoreAndNestedOuterSafe)
{
    TransitionOwner fixture;
    for (bool onlyMutator : {false, true}) {
        {
            ScopedEnterSaferegion safe(onlyMutator);
            GC_EXPECT_TRUE(fixture.owner.InSaferegion());
            GC_EXPECT_TRUE(fixture.owner.GetUnwindContext().frameInfo.mFrame.GetFA() != &fixture.frame);
            const FrameInfo published = fixture.owner.GetUnwindContext().frameInfo;
            { ScopedEnterSaferegion nested(onlyMutator); }
            GC_EXPECT_TRUE(fixture.owner.InSaferegion());
            GC_EXPECT_TRUE(fixture.owner.GetUnwindContext().frameInfo.mFrame.GetFA() == published.mFrame.GetFA());
        }
        GC_EXPECT_FALSE(fixture.owner.InSaferegion());
        fixture.CheckTop();
        GC_EXPECT_EQ(fixture.owner.GetUnwindContext().GetUnwindContextStatus(), UnwindContextStatus::RELIABLE);
    }
}

GC_COMPONENT_TEST(UnwindTopLifetime, SignalAndRiskyAnchorsSurviveAllSafeEntries)
{
    TransitionOwner fixture;
    for (auto status : {UnwindContextStatus::SIGNAL_STATUS, UnwindContextStatus::RISKY}) {
        fixture.owner.GetUnwindContext().SetUnwindContextStatus(status);
        GC_EXPECT_TRUE(fixture.owner.EnterSaferegion(true));
        fixture.CheckTop();
        GC_EXPECT_TRUE(fixture.owner.LeaveSaferegion());
        { ScopedEnterSaferegion safe(false); fixture.CheckTop(); }
        fixture.CheckTop();
        auto preprocess = [] {};
        { MutatorBlockInVMPreprocess<decltype(preprocess)> safe(fixture.owner, preprocess); fixture.CheckTop(); }
        fixture.CheckTop();
        GC_EXPECT_FALSE(fixture.owner.InSaferegion());
        GC_EXPECT_EQ(fixture.owner.GetUnwindContext().GetUnwindContextStatus(), status);
    }
}

GC_COMPONENT_TEST(UnwindTopLifetime, OnlyMutatorFilterAndNullOwner)
{
    TransitionOwner fixture;
    for (auto thread : {ThreadType::FP_THREAD, ThreadType::GC_THREAD, ThreadType::VM_THREAD}) {
        fixture.tls->threadType = thread;
        { ScopedEnterSaferegion ignored(true); GC_EXPECT_FALSE(fixture.owner.InSaferegion()); fixture.CheckTop(); }
        { ScopedEnterSaferegion required(false); GC_EXPECT_TRUE(fixture.owner.InSaferegion()); }
        fixture.CheckTop();
    }
    fixture.tls->SetMutator(nullptr);
    { ScopedEnterSaferegion noOwner(false); ScopedEnterSaferegion noMutator(true); }
}

GC_COMPONENT_TEST(UnwindTopLifetime, ParkPreservesOuterSafeAndStubAnchor)
{
    TransitionOwner fixture;
    FrameAddress parked {};
    uint32_t parkedPC = 0;
    for (auto status : {UnwindContextStatus::RELIABLE, UnwindContextStatus::RISKY, UnwindContextStatus::SIGNAL_STATUS}) {
        fixture.owner.GetUnwindContext().SetUnwindContextStatus(status);
        for (bool outerSafe : {false, true}) {
            if (!outerSafe && status == UnwindContextStatus::RELIABLE) { continue; }
            fixture.owner.SetInSaferegion(outerSafe ? Mutator::SAFE_REGION_TRUE : Mutator::SAFE_REGION_FALSE);
            fixture.owner.PreparedToPark(&parkedPC, &parked);
            fixture.owner.PreparedToPark(nullptr, nullptr); // repeated preparation must not steal ownership
            GC_EXPECT_TRUE(fixture.owner.InSaferegion());
            fixture.CheckTop();
            fixture.owner.PreparedToRun(fixture.tls);
            GC_EXPECT_EQ(fixture.owner.InSaferegion(), outerSafe);
            fixture.CheckTop();
            GC_EXPECT_EQ(fixture.owner.GetUnwindContext().GetUnwindContextStatus(), status);
        }
    }
}

GC_COMPONENT_TEST(UnwindTopLifetime, ParkRestoresPublishedTopOnEveryResume)
{
    TransitionOwner fixture;
    for (unsigned iteration = 0; iteration < 2; ++iteration) {
        FrameAddress parked {};
        uint32_t parkedPC = iteration;
        fixture.owner.PreparedToPark(&parkedPC, &parked);
        GC_EXPECT_TRUE(fixture.owner.InSaferegion());
        GC_EXPECT_TRUE(fixture.owner.GetUnwindContext().frameInfo.mFrame.GetFA() == &parked);
        GC_EXPECT_TRUE(fixture.owner.GetUnwindContext().frameInfo.mFrame.GetIP() == &parkedPC);
        fixture.owner.PreparedToPark(nullptr, nullptr);
        GC_EXPECT_TRUE(fixture.owner.GetUnwindContext().frameInfo.mFrame.GetFA() == &parked);
        fixture.owner.PreparedToRun(fixture.tls);
        GC_EXPECT_FALSE(fixture.owner.InSaferegion());
        fixture.CheckTop();
    }
}
#endif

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
