// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#include "ThreadCreatorInfo.h"

#include "Common/StackType.h"
#include "Loader/ElfUnloadQuiescence.h"
#include "Mutator/ThreadLocal.h"
#include "Mutator/Mutator.h"
#include "UnwindStack/PrintStackInfo.h"
#include "UnwindStack/StackMetadataHelper.h"
#ifdef _WIN64
#include "Common/Runtime.h"
#include "UnwindWin.h"
#endif

namespace MapleRuntime {

namespace {

// Bounded unwind: walk from the current (MCC entry) frame and stop at the first MANAGED
// frame. The loop body mirrors PrintStackInfo::FillInStackTrace (including the _WIN64
// UnwindToCallerContext variant and the classification-state updates that
// AnalyseAndSetFrameType depends on) but stops at the first managed frame; the base
// constructor's usual 32-entry reserve is the only allocation on this path.
class BoundedStackInfo : public PrintStackInfo {
public:
    BoundedStackInfo() : PrintStackInfo() {}

    void FillInStackTrace() override
    {
        constexpr uint32_t kMaxUnwindSteps = 16; // defensive bound; MCC entry is 1-2 frames away
        uint32_t steps = 0;
        UnwindContext uwContext;
        // Top unwind context can only be runtime or Cangjie context.
        CheckTopUnwindContextAndInit(uwContext);
        while (!uwContext.frameInfo.mFrame.IsAnchorFrame(anchorFA)) {
            if (steps++ >= kMaxUnwindSteps) {
                return; // give up
            }
            AnalyseAndSetFrameType(uwContext);
            FrameType currentFrameType = uwContext.frameInfo.GetFrameType();
            if (currentFrameType == FrameType::MANAGED) {
                stack.emplace_back(uwContext.frameInfo); // into the reserved base vector
                return; // stop at the first managed frame
            }
#ifdef INTERPRETER_ENABLED
            if (currentFrameType == FrameType::INTERPRETER) {
                return; // the immediate caller is interpreted: give up, do not fall through
            }
#endif
            UnwindContext caller;
            lastFrameType = uwContext.frameInfo.GetFrameType();
#ifndef _WIN64
            if (uwContext.UnwindToCallerContext(caller) == false) {
#else
            if (uwContext.UnwindToCallerContext(caller, uwCtxStatus) == false) {
#endif
                return; // give up
            }
            caller.frameInfo.mFrame.SetSP(uwContext.frameInfo.CallerSP());
            uwContext = caller;
        }
    }

    FrameInfo* FirstManagedFrame()
    {
        auto& frames = GetStack();
        return frames.empty() ? nullptr : &frames.front();
    }
};
} // namespace

CreatorFrameInfo CaptureCreator()
{
    // The parent thread's unwind context must be RELIABLE, otherwise give up (thread
    // creation itself is unchanged).
    // ReadScope alone cannot keep a descriptor live until the child runs.
    if (!ElfUnloadQuiescence::RetainsNativeImages()) {
        return {};
    }
    ElfUnloadQuiescence::ReadScope metadataReader;
    Mutator* mutator = ThreadLocal::GetMutator();
    if (mutator == nullptr ||
        mutator->GetUnwindContext().GetUnwindContextStatus() != UnwindContextStatus::RELIABLE) {
        return CreatorFrameInfo{};
    }

    BoundedStackInfo stackInfo;
    stackInfo.FillInStackTrace();
    FrameInfo* frame = stackInfo.FirstManagedFrame();
    if (frame == nullptr) {
        return CreatorFrameInfo{}; // stop rules: interpreter caller / anchor / unwind failure / bound
    }

    // Verbatim copy of the frame's identity triple (see CreatorFrameInfo).
    CreatorFrameInfo info;
    info.ip = reinterpret_cast<uintptr_t>(frame->mFrame.GetIP());
    info.funcStart = reinterpret_cast<uintptr_t>(frame->GetFuncStartPC());
    info.funcDesc = reinterpret_cast<uint64_t>(StackMetadataHelper::ResolveFuncDesc(*frame));
    if (info.funcDesc == 0) {
        return CreatorFrameInfo{}; // cannot resolve the descriptor: give up
    }
    return info;
}

#ifdef _WIN64
bool TryCaptureCreator(uintptr_t entryPC, uintptr_t entrySP, CreatorFrameInfo& result)
#else
bool TryCaptureCreator(FrameAddress* entryFA, CreatorFrameInfo& result)
#endif
{
    if (!ElfUnloadQuiescence::RetainsNativeImages()) {
        return true;
    }
    ElfUnloadQuiescence::ReadScope metadataReader;
    Mutator* mutator = ThreadLocal::GetMutator();
    if (mutator == nullptr || mutator->GetUnwindContext().GetUnwindContextStatus() != UnwindContextStatus::RELIABLE) {
        return true;
    }
#ifdef _WIN64
    const FrameInfo entry = GetCurFrameInfo(Runtime::Current().GetWinModuleManager(), entryPC, entrySP);
    const auto* entryFA = entry.mFrame.GetFA();
    if (entryFA == nullptr) {
        return true;
    }
    MachineFrame caller(entryFA->callerFrameAddress, entryFA->returnAddress);
#else
#if defined(__linux__) && defined(__x86_64__) && !defined(ENABLE_BACKWARD_PTRAUTH_CFI)
    // The MCC entry and the register-saving stub both have ordinary
    // frame links here. Match MachineFrame's anchor and null-IP stops.
    if (entryFA == nullptr) { return true; }
    auto* link = entryFA;
    const auto* anchor = reinterpret_cast<const FrameAddress*>(mutator->GetUnwindContext().anchorFA);
    if (link->callerFrameAddress != nullptr && link->callerFrameAddress != anchor &&
        MachineFrame(link->callerFrameAddress, link->returnAddress).IsC2RStubFrame()) {
        link = link->callerFrameAddress;
    }
    auto* callerFA = link->callerFrameAddress;
    auto* callerIP = link->returnAddress;
#else
    MachineFrame caller;
    if (entryFA == nullptr || !MachineFrame(entryFA, nullptr).UnwindToCallerMachineFrame(caller)) {
        return true;
    }
#if (defined(__linux__) || defined(__APPLE__)) && (defined(__x86_64__) || defined(__aarch64__)) && \
    !defined(ENABLE_BACKWARD_PTRAUTH_CFI)
    // Spawn entries on Linux and Apple save GC registers in a C2R stub. Its
    // frame link and return PC have the same layout as an ordinary machine frame.
    if (caller.IsC2RStubFrame() && caller.GetFA() != nullptr &&
        !caller.IsAnchorFrame(mutator->GetUnwindContext().anchorFA)) {
        caller.UnwindToCallerMachineFrame(caller);
    }
#endif
    auto* callerFA = caller.GetFA();
    auto* callerIP = caller.GetIP();
#endif
    if (callerFA == nullptr || callerIP == nullptr) { return true; }
    struct Entry { CreatorFrameInfo frame; U64 generation; };
    static thread_local Entry cache[4]{};
    const auto ip = reinterpret_cast<uintptr_t>(callerIP);
    const auto generation = ElfUnloadQuiescence::UnlinkGeneration();
    auto& cached = cache[(ip >> 2) % 4];
    if (cached.frame.ip == ip && cached.generation == generation &&
        callerFA != reinterpret_cast<const FrameAddress*>(mutator->GetUnwindContext().anchorFA)) {
        result = cached.frame;
        return true;
    }
#if defined(__linux__) && defined(__x86_64__) && !defined(ENABLE_BACKWARD_PTRAUTH_CFI)
    MachineFrame caller(callerFA, callerIP);
#endif
#endif
    if (caller.GetFA() == nullptr || caller.GetIP() == nullptr) { return true; }
    // Apply the same special-frame and linked-image checks as the full walk
    // before reading the managed function entry slot.
    if (caller.IsN2CStubFrame() || caller.IsReturnSafepointHandlerStubFrame() ||
        caller.IsSafepointHandlerStubFrame() || caller.IsC2RStubFrame() || caller.IsC2NStubFrame() ||
        caller.IsStackGrowStubFrame() || caller.IsExclusiveStubFrame() || caller.IsRuntimeFrame() ||
#ifdef INTERPRETER_ENABLED
        caller.IsInterpreterFrame() ||
#endif
        !ElfUnloadQuiescence::IsManagedAddress(reinterpret_cast<Uptr>(caller.GetIP()))) {
        return false;
    }
    FrameInfo frame(caller, FrameType::MANAGED);
#ifdef _WIN64
    UnwindContextStatus status = UnwindContextStatus::RELIABLE;
    if (!entry.mFrame.UnwindToCallerMachineFrame(frame, status)) {
        return true;
    }
    frame.SetFrameType(FrameType::MANAGED);
#endif
    if (!frame.mFrame.IsAnchorFrame(mutator->GetUnwindContext().anchorFA)) {
        if (auto* descriptor = StackMetadataHelper::ResolveFuncDesc(frame)) {
            result = {reinterpret_cast<uintptr_t>(frame.mFrame.GetIP()),
                      reinterpret_cast<uintptr_t>(frame.GetFuncStartPC()), reinterpret_cast<uint64_t>(descriptor)};
#ifndef _WIN64
            cached = {result, generation};
#endif
        }
    }
    return true;
}

} // namespace MapleRuntime
