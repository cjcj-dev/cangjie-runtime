// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

// Exercises the real Win64 UnwindContext::UnwindToCallerContext(caller, uwCtxStatus)
// implementation in runtime/src/UnwindStack/UnwindContext.cpp.
#include "Common/StackType.h"

#include <cstdio>

namespace MapleRuntime {
// Provide key virtual method so standalone host compilation needs no FrameInfo.cpp.
void FrameInfo::PrintFrameInfo(uint32_t) const {}

// Stub for the non-jump RELIABLE branch: verifies uwCtxStatus stays RISKY
// when unwinding through reliable native frames above N2C_STUB.
static bool gReliableMachineUnwindCalled = false;
static FrameAddress gNativeCallerFA{};
static uint32_t gNativeCallerPC = 0;

bool MachineFrame::UnwindToCallerMachineFrame(FrameInfo& caller, UnwindContextStatus& status) const
{
    gReliableMachineUnwindCalled = true;
    (void)status;
    caller.mFrame.SetFA(&gNativeCallerFA);
    caller.mFrame.SetIP(&gNativeCallerPC);
    return true;
}
} // namespace MapleRuntime

using namespace MapleRuntime;

namespace {
int failures = 0;

void Check(bool ok, const char* name)
{
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", name);
    failures += !ok;
}

void CheckN2CJump(const char* name, UnwindContextStatus slotStatus)
{
    struct {
        N2CSlotData slot;
        FrameAddress fa;
    } n2cFrame{};
    FrameAddress savedC2NFA{};
    uint32_t savedC2NPC = 0;
    n2cFrame.slot.fa = &savedC2NFA;
    n2cFrame.slot.pc = &savedC2NPC;
    n2cFrame.slot.status = slotStatus;

    UnwindContext n2cCtx;
    n2cCtx.frameInfo.SetFrameType(FrameType::N2C_STUB);
    n2cCtx.frameInfo.mFrame.SetFA(&n2cFrame.fa);

    UnwindContext caller;
    // UnwindWin.cpp:108 sets status = RISKY when stepping into CJ_MCC_N2CStub.
    UnwindContextStatus uwCtxStatus = UnwindContextStatus::RISKY;
    const bool ok = n2cCtx.UnwindToCallerContext(caller, uwCtxStatus);
    Check(ok &&
          caller.frameInfo.mFrame.GetFA() == &savedC2NFA &&
          caller.frameInfo.mFrame.GetIP() == &savedC2NPC &&
          caller.GetUnwindContextStatus() == UnwindContextStatus::RELIABLE &&
          uwCtxStatus == UnwindContextStatus::RELIABLE,
          name);
}

void CheckN2CReliablePreservesRiskyWalk()
{
    struct {
        N2CSlotData slot;
        FrameAddress fa;
    } n2cFrame{};
    n2cFrame.slot.status = UnwindContextStatus::RELIABLE;

    UnwindContext n2cCtx;
    n2cCtx.frameInfo.SetFrameType(FrameType::N2C_STUB);
    n2cCtx.frameInfo.mFrame.SetFA(&n2cFrame.fa);

    UnwindContext caller;
    gReliableMachineUnwindCalled = false;
    UnwindContextStatus uwCtxStatus = UnwindContextStatus::RISKY;
    const bool ok = n2cCtx.UnwindToCallerContext(caller, uwCtxStatus);
    Check(ok &&
          gReliableMachineUnwindCalled &&
          caller.frameInfo.mFrame.GetFA() == &gNativeCallerFA &&
          caller.frameInfo.mFrame.GetIP() == &gNativeCallerPC &&
          caller.GetUnwindContextStatus() == UnwindContextStatus::RELIABLE &&
          uwCtxStatus == UnwindContextStatus::RISKY,
          "N2C_STUB RELIABLE machine walk preserves uwCtxStatus until C2N_STUB");
}
} // namespace

int main()
{
    CheckN2CJump("N2C_STUB jump (RISKY) resets uwCtxStatus to RELIABLE", UnwindContextStatus::RISKY);
    CheckN2CJump("N2C_STUB jump (SIGNAL_STATUS) resets uwCtxStatus to RELIABLE", UnwindContextStatus::SIGNAL_STATUS);
    CheckN2CJump("N2C_STUB jump (UNKNOWN) resets uwCtxStatus to RELIABLE", UnwindContextStatus::UNKNOWN);
    CheckN2CReliablePreservesRiskyWalk();
    return failures == 0 ? 0 : 1;
}
