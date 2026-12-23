// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#ifndef MRT_UNWIND_WIN_H
#define MRT_UNWIND_WIN_H

#include "Base/CString.h"
#include "Base/Types.h"
#include "Common/StackType.h"
#include "Win64UnwindInfo.h"
#include "WinModuleManager.h"

namespace MapleRuntime {

__attribute__((__noinline__)) extern "C" void GetContextWin64(uint64_t* rip, uint64_t* rsp);
FrameInfo GetCurFrameInfo(WinModuleManager& winModuleManager, Uptr pc, Uptr sp);
FrameInfo GetCallerFrameInfo(WinModuleManager& winModuleManager, const MachineFrame& curFrame,
                             UnwindContextStatus& status);
// Lowest SP of the managed frame whose prologue called StackGrowStub.
uintptr_t GetStackGrowCallerLowSP(WinModuleManager& winModuleManager, uintptr_t stubFrameAddress,
                                  uint32_t allocatedSize);
uintptr_t GetCallerRsp(WinModuleManager& winModuleManager, const MachineFrame& curFrame);

} // namespace MapleRuntime
#endif