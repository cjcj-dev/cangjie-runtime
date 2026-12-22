// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include "UnwindWin.h"
#include "Loader/ElfUnloadQuiescence.h"

#include "Base/Log.h"
#include "Common/StackType.h"
#include "Mutator/Mutator.h"

extern uintptr_t CJ_MCC_C2NStub;
extern uintptr_t CJ_MCC_N2CStub;

extern uintptr_t unwindPCForN2CStub;

namespace MapleRuntime {
static uint32_t GetSlotsNum(const UnwindCode& unwindCode)
{
    switch (unwindCode.GetUnwindOp()) {
        case PUSH_NON_VOL:
        case ALLOC_SMALL:
        case SET_FP_REG:
        case PUSH_MACH_FRAME:
            return 1;
        case SAVE_NON_VOL:
        case SAVE_XMM128:
            return 2; // 2: unwindCode sizes
        case SAVE_NON_VOL_FAR:
        case SAVE_XMM128_FAR:
            return 3; // 3: unwindCode sizes
        case ALLOC_LARGE:
            return (unwindCode.GetOpInfo() == 0) ? 2 : 3; // 2: 3: unwindCode sizes
        default:
            LOG(RTLOG_FATAL, "UnwindCode is invalid");
            return -1;
    }
}

uint32_t GetStackOffset(UnwindInfo& unwindInfo)
{
    uint32_t pushRegOffset = 0;
    uint32_t allocSize = 0;
    constexpr uint32_t slotSize = 8;

    for (int i = 0; i < unwindInfo.codesCount; i += GetSlotsNum(unwindInfo.unwindCodes[i])) {
        switch (unwindInfo.unwindCodes[i].GetUnwindOp()) {
            case PUSH_NON_VOL:
                pushRegOffset += slotSize;
                break;
            case ALLOC_SMALL:
                allocSize = (unwindInfo.unwindCodes[i].GetOpInfo() + 1) * slotSize;
                break;
            case ALLOC_LARGE:
                if (unwindInfo.unwindCodes[i].GetOpInfo() == 0) {
                    allocSize = unwindInfo.unwindCodes[i + 1].frameOffset * slotSize;
                } else {
                    allocSize = unwindInfo.unwindCodes[i + 1].frameOffset;
                    allocSize +=
                        (static_cast<uint32_t>(unwindInfo.unwindCodes[i + 2].frameOffset) << 16); // 2: idx, 16: high 16
                }
                break;
            default:
                break;
        }
    }
    return allocSize + pushRegOffset;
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
    UnwindInfo* unwindInfo = reinterpret_cast<UnwindInfo*>(module->GetImageBaseStart() + runtimeFunc->unwindInfoOffset);

    Uptr startProc = module->GetImageBaseStart() + runtimeFunc->startAddress;
    // calculate stackOffset = calleesaved size + allocstack size
    uint32_t stackOffset = GetStackOffset(*unwindInfo);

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
        frameInfo.mFrame.SetFA(reinterpret_cast<FrameAddress*>(winRbp + stackOffset));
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
        frameInfo.mFrame.SetFA(reinterpret_cast<FrameAddress*>(
            reinterpret_cast<Uptr>(curFrame.GetFA()) + mutator->GetStackGrowFrameSize()));
    } else {
        if (status != UnwindContextStatus::RISKY && ElfUnloadQuiescence::IsManagedAddress(lookupPC)) {
            FuncDescRef funcDesc = MFuncDesc::GetFuncDesc(startProc);
            CHECK_DETAIL(funcDesc != nullptr, "managed frame missing funcdesc startPC=%p ip=%p",
                         reinterpret_cast<const void*>(startProc), reinterpret_cast<const void*>(callerPC));
            CHECK_DETAIL(funcDesc->GetStackMap() != nullptr, "managed frame missing stackmap startPC=%p ip=%p",
                         reinterpret_cast<const void*>(startProc), reinterpret_cast<const void*>(callerPC));
            uint32_t stackOffset = FramePrologue(funcDesc->GetStackMap()).GetFrameSize();
            Uptr callerRbp = reinterpret_cast<Uptr>(curFrame.GetFA()->callerFrameAddress);
            frameInfo.mFrame.SetFA(reinterpret_cast<FrameAddress*>(callerRbp + stackOffset));
        } else {
            UnwindInfo* unwindInfo =
                reinterpret_cast<UnwindInfo*>(module->GetImageBaseStart() + runtimeFunc->unwindInfoOffset);
            // calculate stackOffset = calleesaved size + allocstack size
            uint32_t stackOffset = GetStackOffset(*unwindInfo);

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
