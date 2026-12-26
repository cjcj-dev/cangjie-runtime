// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

// Binds `rt_eh/src/frame_unwind.cj` to the runtime: the stub ranges it classifies
// frames with, the C++ services it calls, and the object layouts it reads and writes.

#include <cstddef>
#include <cstdint>

#include "Base/Log.h"
#include "Common/StackType.h"
#include "Exception/Exception.h"
#include "Interpreter/InterpreterSpecific.h"
#include "Loader/ElfUnloadQuiescence.h"
#include "Mutator/Mutator.h"
#include "StackManager.h"
#include "UnwindStack/StackInfo.h"

#ifndef INTERPRETER_ENABLED
#error "rt_eh frame classification expects the interpreter address range"
#endif

extern uintptr_t unwindPCForN2CStub;
extern uintptr_t unwindPCForExclusiveStubFull;
extern uintptr_t unwindPCForExclusiveStubStart;
extern uintptr_t unwindPCForExclusiveStubEnd;
extern uintptr_t unwindPCForC2NStubStart;
extern uintptr_t unwindPCForC2NStubEnd;
extern uintptr_t unwindPCForC2NFailureStart;
extern uintptr_t unwindPCForC2NFailureEnd;
extern uintptr_t unwindPCForStackGrowStubStart;
extern uintptr_t unwindPCForStackGrowStubEnd;
extern uintptr_t unwindPCForC2RStubStart;
extern uintptr_t unwindPCForC2RStubEnd;
extern uintptr_t unwindPCForSafepointHandlerStubStart;
extern uintptr_t unwindPCForSafepointHandlerStubEnd;
extern uintptr_t unwindPCForReturnSafepointHandlerStubStart;
extern uintptr_t unwindPCForReturnSafepointHandlerStubEnd;

extern "C" void _CN5rt_eh16ehBindFrameTableHm(uint64_t table);

namespace MapleRuntime {
namespace {
using EhHook = uint64_t (*)(uint64_t, uint64_t);

struct CodeRange {
    const void* start;
    const void* end;
};

struct EhFrameTable {
    const void* n2cStub;
    const void* exclusiveFull;
    CodeRange exclusive;
    CodeRange c2n;
    CodeRange c2nFailure;
    CodeRange stackGrow;
    CodeRange c2r;
    CodeRange safepoint;
    CodeRange returnSafepoint;
    int64_t n2cSlotOffset;
    const uint64_t* interpreterStart;
    const uint64_t* interpreterEnd;
    EhHook isManaged;
    EhHook isC2I;
    EhHook isI2I;
    EhHook isI2N;
    EhHook resolveProcInfo;
    EhHook badN2COrder;
    EhHook exceptionWrapper;
    EhHook stackGuardRecover;
};

uint64_t IsManagedHook(uint64_t pc, uint64_t) { return ElfUnloadQuiescence::IsManagedAddress(pc) ? 1 : 0; }
uint64_t IsC2IHook(uint64_t pc, uint64_t) { return IsC2IStubAddr(pc) ? 1 : 0; }
uint64_t IsI2IHook(uint64_t pc, uint64_t) { return IsI2IAdapterStartAddr(pc) ? 1 : 0; }
uint64_t IsI2NHook(uint64_t pc, uint64_t) { return IsI2NStubAddr(pc) ? 1 : 0; }

uint64_t ResolveProcInfoHook(uint64_t frameInfo, uint64_t)
{
    reinterpret_cast<FrameInfo*>(frameInfo)->ResolveProcInfo();
    return 0;
}

uint64_t BadN2COrderHook(uint64_t lastFrameType, uint64_t)
{
    LOG(RTLOG_FATAL, "N2C stub frame follows a frame of type %llu", static_cast<unsigned long long>(lastFrameType));
    return 0;
}

uint64_t ExceptionWrapperHook(uint64_t, uint64_t)
{
    return reinterpret_cast<uint64_t>(&Mutator::GetMutator()->GetExceptionWrapper());
}

uint64_t StackGuardRecoverHook(uint64_t, uint64_t)
{
    Mutator::GetMutator()->StackGuardRecover();
    return 0;
}
} // namespace

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Winvalid-offsetof"
// The `FT_*`, `MF_*`, `FI_*`, `UC_*`, `FA_*`, `N2C_*`, `SS_*` and `EW_*` constants in `frame_unwind.cj`.
struct EhLayoutCheck {
    struct Machine : MachineFrame {
        static void Check()
        {
            static_assert(sizeof(MachineFrame) == 32);
            static_assert(offsetof(Machine, sp) == 8);
            static_assert(offsetof(Machine, fa) == 16);
            static_assert(offsetof(Machine, ip) == 24);
        }
    };
    struct Info : FrameInfo {
        static void Check()
        {
            static_assert(sizeof(FrameInfo) == 72);
            static_assert(offsetof(Info, mFrame) == 8);
            static_assert(offsetof(Info, startProc) == 40);
            static_assert(offsetof(Info, lsdaStart) == 48);
            static_assert(offsetof(Info, fType) == 56 && sizeof(FrameType) == 4);
            static_assert(offsetof(Info, funcDesc) == 64);
        }
    };
    struct Context : UnwindContext {
        static void Check()
        {
            static_assert(sizeof(UnwindContext) == 96);
            static_assert(offsetof(Context, frameInfo) == 8);
            static_assert(offsetof(Context, anchorFA) == 80);
            static_assert(offsetof(Context, status) == 88 && sizeof(UnwindContextStatus) == 4);
        }
    };
    static_assert(sizeof(FrameAddress) == 16);
    static_assert(offsetof(FrameAddress, callerFrameAddress) == 0);
    static_assert(offsetof(FrameAddress, returnAddress) == 8);
    static_assert(sizeof(N2CSlotData) == 24);
    static_assert(offsetof(N2CSlotData, pc) == 0);
    static_assert(offsetof(N2CSlotData, fa) == 8);
    static_assert(offsetof(N2CSlotData, status) == 16);
    static void Check()
    {
        static_assert(offsetof(StackFrameStream, n2cCount) == 0);
        static_assert(offsetof(StackFrameStream, lastFrameType) == 16);
        static_assert(offsetof(StackFrameStream, isReliableN2CStub) == 32 && sizeof(bool) == 1);

        static_assert(sizeof(ExceptionWrapper) == 136);
        static_assert(offsetof(ExceptionWrapper, exceptionRef) == 0);
        static_assert(offsetof(ExceptionWrapper, throwingSOFFramePc) == 32);
        static_assert(offsetof(ExceptionWrapper, adjustedSize) == 40);
        static_assert(offsetof(ExceptionWrapper, fatalException) == 44);
        static_assert(offsetof(ExceptionWrapper, exceptionType) == 48);
        static_assert(sizeof(ExceptionWrapper::ExceptionType) == 4);
        static_assert(offsetof(ExceptionWrapper, topManagedPC) == 120);
    }
    static_assert(sizeof(EhFrameTable) == 216);
    static_assert(offsetof(EhFrameTable, exclusiveFull) == 8);
    static_assert(offsetof(EhFrameTable, exclusive) == 16);
    static_assert(offsetof(EhFrameTable, c2n) == 32);
    static_assert(offsetof(EhFrameTable, c2nFailure) == 48);
    static_assert(offsetof(EhFrameTable, stackGrow) == 64);
    static_assert(offsetof(EhFrameTable, c2r) == 80);
    static_assert(offsetof(EhFrameTable, safepoint) == 96);
    static_assert(offsetof(EhFrameTable, returnSafepoint) == 112);
    static_assert(offsetof(EhFrameTable, n2cSlotOffset) == 128);
    static_assert(offsetof(EhFrameTable, interpreterStart) == 136);
    static_assert(offsetof(EhFrameTable, interpreterEnd) == 144);
    static_assert(offsetof(EhFrameTable, isManaged) == 152);
    static_assert(offsetof(EhFrameTable, isC2I) == 160);
    static_assert(offsetof(EhFrameTable, isI2I) == 168);
    static_assert(offsetof(EhFrameTable, isI2N) == 176);
    static_assert(offsetof(EhFrameTable, resolveProcInfo) == 184);
    static_assert(offsetof(EhFrameTable, badN2COrder) == 192);
    static_assert(offsetof(EhFrameTable, exceptionWrapper) == 200);
    static_assert(offsetof(EhFrameTable, stackGuardRecover) == 208);
};
#pragma clang diagnostic pop

static_assert(static_cast<int>(FrameType::UNKNOWN) == 0 && static_cast<int>(FrameType::MANAGED) == 1 &&
              static_cast<int>(FrameType::N2C_STUB) == 2 && static_cast<int>(FrameType::C2N_STUB) == 3 &&
              static_cast<int>(FrameType::RUNTIME) == 4 && static_cast<int>(FrameType::SAFEPOINT) == 5 &&
              static_cast<int>(FrameType::C2R_STUB) == 6 && static_cast<int>(FrameType::NATIVE) == 7 &&
              static_cast<int>(FrameType::STACKGROW) == 8 && static_cast<int>(FrameType::EXSLUSIVE) == 9);
static_assert(static_cast<int>(FrameType::INTERPRETER) == 10 && static_cast<int>(FrameType::INTERPRETER_C2I) == 11 &&
              static_cast<int>(FrameType::INTERPRETER_I2I) == 12 &&
              static_cast<int>(FrameType::INTERPRETER_I2N) == 13 &&
              static_cast<int>(FrameType::RETURN_SAFEPOINT) == 14);
static_assert(static_cast<int>(UnwindContextStatus::RELIABLE) == 1 &&
              static_cast<int>(UnwindContextStatus::RISKY) == 2);
static_assert(static_cast<int>(ExceptionWrapper::ExceptionType::UNKNOWN) == 0);

void BindEhFrameTable()
{
    // The slot sits at a fixed distance from any frame address; measure it on a dummy one.
    alignas(16) static char frame[2 * sizeof(N2CSlotData) + sizeof(FrameAddress)];
    auto* fa = reinterpret_cast<FrameAddress*>(frame + 2 * sizeof(FrameAddress));
    static EhFrameTable table;
    table = {
        &unwindPCForN2CStub,
        &unwindPCForExclusiveStubFull,
        { &unwindPCForExclusiveStubStart, &unwindPCForExclusiveStubEnd },
        { &unwindPCForC2NStubStart, &unwindPCForC2NStubEnd },
        { &unwindPCForC2NFailureStart, &unwindPCForC2NFailureEnd },
        { &unwindPCForStackGrowStubStart, &unwindPCForStackGrowStubEnd },
        { &unwindPCForC2RStubStart, &unwindPCForC2RStubEnd },
        { &unwindPCForSafepointHandlerStubStart, &unwindPCForSafepointHandlerStubEnd },
        { &unwindPCForReturnSafepointHandlerStubStart, &unwindPCForReturnSafepointHandlerStubEnd },
        reinterpret_cast<char*>(N2CFrame::GetSlotData(fa)) - reinterpret_cast<char*>(fa),
        &StackManager::interpreterSoStartAddr,
        &StackManager::interpreterSoEndAddr,
        IsManagedHook,
        IsC2IHook,
        IsI2IHook,
        IsI2NHook,
        ResolveProcInfoHook,
        BadN2COrderHook,
        ExceptionWrapperHook,
        StackGuardRecoverHook,
    };
    _CN5rt_eh16ehBindFrameTableHm(reinterpret_cast<uint64_t>(&table));
}
} // namespace MapleRuntime
