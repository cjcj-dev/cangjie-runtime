// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include "UnwindWin.h"
#include "Loader/ElfUnloadQuiescence.h"

#include "Base/Log.h"
#include "Common/Runtime.h"
#include "Common/StackType.h"
#include "Mutator/Mutator.h"

extern uintptr_t CJ_MCC_C2NStub;
extern uintptr_t CJ_MCC_N2CStub;

extern uintptr_t unwindPCForN2CStub;

namespace MapleRuntime {
static uint32_t GetStackOffset(const WinModule& module, const RuntimeFunction& runtimeFunc)
{
    const Uptr imageBase = module.GetImageBaseStart();
    uint32_t stackOffset = 0;
    if (!DecodeStackOffset(*reinterpret_cast<const UnwindInfo*>(imageBase + runtimeFunc.unwindInfoOffset), imageBase,
                           stackOffset)) {
        LOG(RTLOG_FATAL, "Unwind info is invalid");
    }
    return stackOffset;
}

FrameInfo GetCurFrameInfo(WinModuleManager& winModuleManager, Uptr pc, Uptr sp)
{
    ElfUnloadQuiescence::ReadScope metadataReader;
    WinModule* module = winModuleManager.GetWinModuleByPc(pc);
    if (module == nullptr) {
        winModuleManager.ReadWinModuleAtRunning();
        module = winModuleManager.GetWinModuleByPc(pc);
    }
    CHECK(module != nullptr);
    RuntimeFunction* runtimeFunc = module->GetRuntimeFunction(pc);
    CHECK(runtimeFunc != nullptr);

    Uptr startProc = module->GetImageBaseStart() + runtimeFunc->startAddress;
    // calculate stackOffset = calleesaved size + allocstack size
    uint32_t stackOffset = GetStackOffset(*module, *runtimeFunc);

    FrameInfo frameInfo(reinterpret_cast<uint32_t*>(startProc));
    frameInfo.mFrame.SetIP(reinterpret_cast<uint32_t*>(pc));

    if (!ElfUnloadQuiescence::IsManagedAddress(pc)) {
        // 8: the first slot is pushed rbp
        frameInfo.mFrame.SetFA(reinterpret_cast<FrameAddress*>(sp + stackOffset - 8));
    } else {
        FuncDescRef funcDesc = MFuncDesc::GetFuncDesc(startProc);
        CHECK_DETAIL(funcDesc != nullptr, "managed frame missing funcdesc startPC=%p ip=%p",
                     reinterpret_cast<const void*>(startProc), reinterpret_cast<const void*>(pc));
        CHECK_DETAIL(funcDesc->GetStackMap() != nullptr, "managed frame missing stackmap startPC=%p ip=%p",
                     reinterpret_cast<const void*>(startProc), reinterpret_cast<const void*>(pc));
        stackOffset = FramePrologue(funcDesc->GetStackMap()).GetFrameSize();
        Uptr* calleeFA = reinterpret_cast<Uptr*>(sp - 0x10);
        Uptr winRbp = reinterpret_cast<Uptr>(*calleeFA);
        frameInfo.mFrame.SetFA(reinterpret_cast<FrameAddress*>(Win64ManagedFrameAddress(winRbp, stackOffset)));
    }

    return frameInfo;
}

// Import UnwindContextStatus of Unwinding, it is different from status in the uwContext.
// unContext.status : Current state during operation, to determine the initial state when the stack unwind.
// stackInfo.status(of Unwinding) : status of a frame when unwinding, to determine whether the stack is a runtime stack.
FrameInfo GetCallerFrameInfo(WinModuleManager& winModuleManager, const MachineFrame& curFrame,
                             UnwindContextStatus& status)
{
    ElfUnloadQuiescence::ReadScope metadataReader;
    Uptr callerPC = reinterpret_cast<Uptr>(curFrame.GetFA()->returnAddress);

    // Use the calling instruction for .pdata too, but keep the unmodified
    // return address for stub recognition, stack maps and resumption.
    const Uptr lookupPC = callerPC == 0 ? 0 : callerPC - 1;
    WinModule* module = winModuleManager.GetWinModuleByPc(lookupPC);
    if (module == nullptr) {
        winModuleManager.ReadWinModuleAtRunning();
        module = winModuleManager.GetWinModuleByPc(lookupPC);
    }
    CHECK(module != nullptr);
    RuntimeFunction* runtimeFunc = module->GetRuntimeFunction(lookupPC);
    CHECK(runtimeFunc != nullptr);

    Uptr startProc = module->GetImageBaseStart() + runtimeFunc->startAddress;
    FrameInfo frameInfo(reinterpret_cast<uint32_t*>(startProc));
    frameInfo.mFrame.SetIP(reinterpret_cast<uint32_t*>(callerPC));

    // Every classified native boundary keeps its real managed-frame anchor
    // in RBP. Use the saved RBP, including fixed-save and dynamic-stack stubs;
    // the caller SP alone cannot reconstruct a dynamic native frame.
    if (frameInfo.mFrame.IsC2NStubFrame() || frameInfo.mFrame.IsC2RStubFrame() ||
        frameInfo.mFrame.IsStackGrowStubFrame() || frameInfo.mFrame.IsSafepointHandlerStubFrame() ||
        frameInfo.mFrame.IsReturnSafepointHandlerStubFrame() || frameInfo.mFrame.IsExclusiveStubFrame() ||
        startProc == reinterpret_cast<uintptr_t>(&CJ_MCC_N2CStub) ||
        startProc == reinterpret_cast<uintptr_t>(&ExecuteCangjieStub) ||
        startProc == reinterpret_cast<uintptr_t>(&ApplyCangjieMethodStub)) {
        if (startProc == reinterpret_cast<uintptr_t>(&CJ_MCC_C2NStub)) {
            status = UnwindContextStatus::RELIABLE;
        }
        if (startProc == reinterpret_cast<uintptr_t>(&CJ_MCC_N2CStub)) {
            status = UnwindContextStatus::RISKY;
        }
        frameInfo.mFrame.SetFA(curFrame.GetFA()->callerFrameAddress);
    } else if (curFrame.IsStackGrowStubFrame()) {
        Mutator* mutator = Mutator::GetMutator();
        if (mutator == nullptr) {
            LOG(RTLOG_FATAL, "Mutator is invalid");
        }
        frameInfo.mFrame.SetFA(reinterpret_cast<FrameAddress*>(Win64StackGrowCallerFrameAddress(
            reinterpret_cast<Uptr>(curFrame.GetFA()), mutator->GetStackGrowFrameSize())));
    } else {
        if (status != UnwindContextStatus::RISKY && ElfUnloadQuiescence::IsManagedAddress(lookupPC)) {
            FuncDescRef funcDesc = MFuncDesc::GetFuncDesc(startProc);
            CHECK_DETAIL(funcDesc != nullptr, "managed frame missing funcdesc startPC=%p ip=%p",
                         reinterpret_cast<const void*>(startProc), reinterpret_cast<const void*>(callerPC));
            CHECK_DETAIL(funcDesc->GetStackMap() != nullptr, "managed frame missing stackmap startPC=%p ip=%p",
                         reinterpret_cast<const void*>(startProc), reinterpret_cast<const void*>(callerPC));
            uint32_t stackOffset = FramePrologue(funcDesc->GetStackMap()).GetFrameSize();
            Uptr callerRbp = reinterpret_cast<Uptr>(curFrame.GetFA()->callerFrameAddress);
            frameInfo.mFrame.SetFA(reinterpret_cast<FrameAddress*>(Win64ManagedFrameAddress(callerRbp, stackOffset)));
        } else {
            // calculate stackOffset = calleesaved size + allocstack size
            uint32_t stackOffset = GetStackOffset(*module, *runtimeFunc);

            // |  callee-addr      |-> XXXStub need
            // |  param-stack-size |-> XXXStub need
            // |  return addr      |
            // |  pushed rbp       |
            uint32_t spOffset = 16; // 16: 8 for pushed rbp, 8 for pushed pc
            if (reinterpret_cast<uintptr_t>(curFrame.GetIP()) == reinterpret_cast<uintptr_t>(&unwindPCForN2CStub) ||
                curFrame.IsC2NStubFrame()) {
                spOffset += 16; // 16: 8 for param-stack-size, 8 for callee-addrnb
            }
            Uptr callerSP = reinterpret_cast<Uptr>(curFrame.GetFA()) + spOffset;
            frameInfo.mFrame.SetFA(reinterpret_cast<FrameAddress*>(callerSP + stackOffset - 8)); // 8: offset of rbp
        }
    }
    frameInfo.mFrame.SetIP(reinterpret_cast<uint32_t*>(callerPC));

    return frameInfo;
}

uintptr_t GetStackGrowCallerLowSP(WinModuleManager& winModuleManager, uintptr_t stubFrameAddress,
                                  uint32_t allocatedSize)
{
    ElfUnloadQuiescence::ReadScope metadataReader;
    const Uptr returnPC = reinterpret_cast<Uptr>(reinterpret_cast<FrameAddress*>(stubFrameAddress)->returnAddress);
    const Uptr lookupPC = returnPC - 1;
    WinModule* module = winModuleManager.GetWinModuleByPc(lookupPC);
    if (module == nullptr) {
        winModuleManager.ReadWinModuleAtRunning();
        module = winModuleManager.GetWinModuleByPc(lookupPC);
    }
    CHECK(module != nullptr);
    const RuntimeFunction* runtimeFunc = module->GetRuntimeFunction(lookupPC);
    CHECK(runtimeFunc != nullptr);
    return Win64FrameLowSP(Win64StackGrowCallerFrameAddress(stubFrameAddress, allocatedSize),
                           GetStackOffset(*module, *runtimeFunc));
}

// LocalRegionStub calls this with its own frame. Local regions are keyed by the
// frame address that exception unwinding reports, so resolve it the same way.
extern "C" FrameAddress* MRT_GetStubCallerFrameAddress(FrameAddress* stubFrame)
{
    UnwindContextStatus status = UnwindContextStatus::RELIABLE;
    return GetCallerFrameInfo(Runtime::Current().GetWinModuleManager(), MachineFrame(stubFrame, nullptr), status)
        .mFrame.GetFA();
}

uintptr_t GetCallerRsp(WinModuleManager&, const MachineFrame& curFrame)
{
    // This describes the current native frame's return convention, not the
    // identity of its caller. C2N's private arguments are consumed by RET 16
    // on both normal and exceptional exits. Keep the real PC unchanged.
    uintptr_t sp = reinterpret_cast<uintptr_t>(curFrame.GetFA()) + sizeof(FrameAddress);
    if (curFrame.IsC2NStubFrame() ||
        reinterpret_cast<uintptr_t>(curFrame.GetIP()) == reinterpret_cast<uintptr_t>(&unwindPCForN2CStub)) {
        sp += 16;
    }
    return sp;
}
} // namespace MapleRuntime
