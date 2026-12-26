// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include "Mutator/Mutator.h"
#include "Exception.h"
#include "Heap/Allocator/LocalObjectAllocator.h"

#include "Base/LogFile.h"
#include "Base/Macros.h"
#include "Base/Panic.h"
#include "StackManager.h"
#include "ExceptionCApi.h"
#include "Interpreter/InterpreterEHFrameInfo.h"
#include "Interpreter/InterpreterSpecific.h"
#include "Mutator/MutatorManager.h"
#include "UnwindStack/EhStackInfo.h"
#include "schedule.h"
#ifdef CJCJ_SELFHOST_EH
#include "ObjectModel/MObject.inline.h"
#endif

namespace MapleRuntime {
#ifdef CJCJ_SELFHOST_EH
bool ScanEHTableWithRtEh(const uint32_t* pc, const ExceptionWrapper& eWrapper,
                         const uint32_t* startIp, const uint8_t* lsda, ScanResult& result)
{
    const ExceptionRef exceptionRef = eWrapper.GetExceptionRef();
    const uint64_t thrownTiAddr = exceptionRef == nullptr
        ? 0ULL : reinterpret_cast<uint64_t>(exceptionRef->GetTypeInfo());
    return _CN5rt_eh10ehScanLsdaHPhmmmPmPm(
        lsda, reinterpret_cast<uint64_t>(startIp), reinterpret_cast<uint64_t>(pc),
        thrownTiAddr, &result.typeIndex, &result.landingPad);
}
#endif
// Use the prologue info in stackmap to restore the registers layer by layer.
// Return the capture point address.
extern "C" uintptr_t MRT_RestoreContext(CalleeSavedRegisterContext& context)
{
    ExceptionWrapper& eWrapper = Mutator::GetMutator()->GetExceptionWrapper();
    eWrapper.RestoreContext(context);
    auto tls = MRT_GetThreadLocalData();
#if defined(__x86_64__)
    if (context.r15 != tls) {
        context.r15 = tls;
    }
#elif defined(__aarch64__)
    if (context.x28 != tls) {
        context.x28 = tls;
    }
#elif defined(__arm__)
    (void)tls;
#endif
    return eWrapper.GetLandingPad();
}

#ifndef CJCJ_SELFHOST_EH_FRAME // `rt_eh/src/frame_unwind.cj`
extern "C" uintptr_t MRT_GetTopManagedPC()
{
    ExceptionWrapper& eWrapper = Mutator::GetMutator()->GetExceptionWrapper();
    return eWrapper.GetTopManagedPC();
}
#endif

void ExceptionWrapper::RestoreContext(CalleeSavedRegisterContext& context)
{
    Mutator& owner = *Mutator::GetMutator();
    StackWatermarkSet::start_processing(owner);
#ifdef GENERAL_ASAN_SUPPORT_INTERFACE
#if defined(__x86_64__)
    auto oldRsp = context.rsp;
#elif defined(__aarch64__)
    auto oldRsp = context.sp;
#elif defined(__arm__)
    auto oldRsp = context.sp;
#endif
#endif
    for (const auto& framePtr : ehFrameInfos) {
        // sharedRuntime.cpp:573-636: make the exposed frame safe before its
        // saved registers are restored and before the landing pad executes.
        FrameInfo frame(framePtr->GetMachineFrame(), FrameType::MANAGED);
        if (frame.mFrame.GetFA() != nullptr) {
            frame.ResolveProcInfo();
        }
        StackWatermarkSet::on_iteration(owner, frame);
        DLOG(EXCEPTION, "RestoreContext: fa=%p, ip=%p, funcName=%s, isCatchException=%s",
            framePtr->GetFA(), framePtr->GetIP(), framePtr->GetFunctionName().GetStr(),
            framePtr->IsCatchException() ? "true" : "false");
        if (framePtr->IsCatchException()) {
#ifdef INTERPRETER_ENABLED
            Mutator* mutator = Mutator::GetMutator();
            if (mutator != nullptr) {
                mutator->GetExceptionWrapper().SetCurrentCatchFunctionPC(
                    reinterpret_cast<uintptr_t>(framePtr->GetIP()));
            }
#endif
            break;
        }

        if (owner.GetLocalObjectAllocatorData() != nullptr) {
            LocalObjectAllocator::Instance().EndRegionsForFrame(owner, framePtr->GetFA());
        }
        if (framePtr->GetIP() == throwingSOFFramePc) {
            framePtr->RestoreToCallerContext(context, adjustedSize);
            adjustedSize = 0;
        } else {
            framePtr->RestoreToCallerContext(context);
        }
    }
#ifdef GENERAL_ASAN_SUPPORT_INTERFACE
#if defined(__x86_64__)
    Sanitizer::HandleNoReturn(oldRsp, context.rsp);
#elif defined(__aarch64__)
    Sanitizer::HandleNoReturn(oldRsp, context.sp);
#elif defined(__arm__)
    Sanitizer::HandleNoReturn(oldRsp, context.sp);
#endif
#endif
}

void ProcessExceptionStackWatermark(Mutator& owner)
{
    auto& watermark = owner.GetStackWatermark();
    if (!owner.IsManagedContext() || (watermark.processing_started() && watermark.IsDone())) {
        return;
    }

    UnwindContext& context = owner.GetUnwindContext();
    if (context.HasStubAnchor()) {
        StackWatermarkSet::finish_processing(owner);
        UpdatePollValues(ThreadLocal::GetThreadLocalData());
        return;
    }

    // The throw site still has its register saves. Drain the iterator before
    // exception transfer removes those saves or rewrites a return address.
    const FrameInfo savedTop = context.frameInfo;
    owner.UpdateUnwindContext();
    StackWatermarkSet::start_processing(owner);
    watermark.restore_saved_top(savedTop);
}

#ifndef CJCJ_SELFHOST_EH_FRAME // `rt_eh/src/exception_throw.cj`
void ExceptionHandling::BuildEHFrameInfo()
{
    Mutator* owner = Mutator::GetMutator();
    ProcessExceptionStackWatermark(*owner);
    EHStackInfo ehStackInfo;
    ehStackInfo.SetProcessingOwner(owner);
    ehStackInfo.FillInStackTrace();
    std::vector<FrameInfo>& stackInfo = ehStackInfo.GetStack();
#if defined(MRT_DEBUG) && (MRT_DEBUG == 1)
    if (UNLIKELY(ENABLE_LOG(EXCEPTION))) {
        DLOG(EXCEPTION, "build eh stack");
        DLOG(EXCEPTION, "FrameInfos\tsize : %zu", stackInfo.size());
        DLOG(EXCEPTION, "layer\tFrameType\tFA\t\tIP\t\tStartProc\tLSDAStart\t");
        for (int i = 0; i < stackInfo.size(); ++i) {
            DLOG(EXCEPTION, "#%x\t%x\t\t%x\t%x\t0x%x\t0x%x", i, stackInfo[i].GetFrameType(),
                stackInfo[i].mFrame.GetFA(), stackInfo[i].mFrame.GetIP(),
                reinterpret_cast<uintptr_t>(stackInfo[i].GetStartProc()),
                reinterpret_cast<uintptr_t>(stackInfo[i].GetLsdaProc()));
        }
    }
#endif
    std::vector<std::unique_ptr<IEHFrameInfo>>& ehFrameInfos = eWrapper->GetEHFrameInfos();
    for (const auto& frame : stackInfo) {
        if (ProcessEHFrame(frame, ehFrameInfos)) {
            break;
        }
    }

    if (UNLIKELY(ENABLE_LOG(EXCEPTION))) {
        DLOG(EXCEPTION, "parse eh stack");
        DLOG(EXCEPTION, "EHFrameInfos size : %zu", ehFrameInfos.size());
        DLOG(EXCEPTION, "Layer\tFA\t\tIP\t\tTTpyeIndex\t\tLandingPad\tCatch\t");
        for (size_t i = 0; i < ehFrameInfos.size(); ++i) {
            DLOG(EXCEPTION, "#%zx\t%x\t%x\t%x\t0x%p\t%x", i, ehFrameInfos[i]->GetFA(), ehFrameInfos[i]->GetIP(),
                ehFrameInfos[i]->GetTTypeIndex(), reinterpret_cast<void*>(ehFrameInfos[i]->GetLandingPad()),
                ehFrameInfos[i]->IsCatchException());
        }
    }
}

bool ExceptionHandling::ProcessEHFrame(const FrameInfo& frame, std::vector<std::unique_ptr<IEHFrameInfo>>& ehFrameInfos)
{
    if (frame.GetFrameType() == FrameType::MANAGED) {
        ehFrameInfos.push_back(std::make_unique<EHFrameInfo>(frame, *eWrapper));
        if (!ehFrameInfos.back()->IsCatchException()) {
            return false;
        }
        eWrapper->SetIsCaught(true);
        eWrapper->SetTypeIndex(ehFrameInfos.back()->GetTTypeIndex() & 0xFFFFFFFF);
        eWrapper->SetLandingPad(ehFrameInfos.back()->GetLandingPad());
        return true;
    }
#ifdef __arm__
    if (frame.GetFrameType() == FrameType::STACKGROW) {
        return false;
    }
#endif
#ifdef INTERPRETER_ENABLED
    auto frameType = frame.GetFrameType();
    if (frameType == FrameType::INTERPRETER) {
        ehFrameInfos.push_back(std::make_unique<InterpreterEHFrameInfo>(frame, GetCommonInterpreterLandingPad()));
        eWrapper->SetIsCaught(true);
        eWrapper->SetTypeIndex(0);
        eWrapper->SetLandingPad(ehFrameInfos.back()->GetLandingPad());
        return true;
    }
    if (UNLIKELY(frameType == FrameType::INTERPRETER_I2I || frameType == FrameType::INTERPRETER_I2N ||
        frameType == FrameType::INTERPRETER_C2I)) {
        LOG(RTLOG_FATAL, "should not reach here: did not met interpreted frame before I2I/I2N/C2I frame");
        return false;
    }
#endif
    lastRuntimeFrame = frame;
    return false;
}

void ExceptionHandling::ChangeEHStackInfoLR() const
{
    std::vector<std::unique_ptr<IEHFrameInfo>>& ehFrameInfos = eWrapper->GetEHFrameInfos();
    if (UNLIKELY(ehFrameInfos.size() == 0)) {
        LOG(RTLOG_ERROR, "There are no one managed frame in the stack block.");
        return;
    }

    DLOG(EXCEPTION, "ExceptionHandling::ChangeEHStackInfoLR");

    if (!eWrapper->IsCaught()) {
        const uint32_t* addr = ehFrameInfos.back()->GetFA()->returnAddress;
        DLOG(EXCEPTION, "  Exception is not caught, landing pad set to %p", addr);
        eWrapper->SetLandingPad(reinterpret_cast<uintptr_t>(const_cast<uint32_t*>(addr)));
    }

#ifdef _WIN64
    // The Windows return bridge runs only after native C++ frames (and their
    // RAII objects) have returned normally. Do not replace a live return PC
    // with a trampoline lacking a native call frame.
    extern bool IsWindowsExceptionReturnBoundary(const MachineFrame& frame);
    CHECK_DETAIL(IsWindowsExceptionReturnBoundary(lastRuntimeFrame.mFrame),
                 "Windows exception has no return bridge: pc=%p fa=%p",
                 lastRuntimeFrame.mFrame.GetIP(), lastRuntimeFrame.mFrame.GetFA());
    eWrapper->SetWindowsReturnFrame(lastRuntimeFrame.mFrame.GetFA());
#else
    eWrapper->SetTopManagedPC(
        reinterpret_cast<uintptr_t>(const_cast<uint32_t*>(lastRuntimeFrame.mFrame.GetFA()->returnAddress)));

    DLOG(EXCEPTION, "  Top managed PC = %p", eWrapper->GetTopManagedPC());

#if defined(ENABLE_BACKWARD_PTRAUTH_CFI)
    auto mod = reinterpret_cast<uint64_t>(lastRuntimeFrame.mFrame.GetFA()) +
        GetRuntimeFrameSize((MachineFrame&)lastRuntimeFrame.mFrame);
    auto pc = PtrauthSignWithInstAkey(reinterpret_cast<Uptr>(RestoreContextForEH), reinterpret_cast<Uptr>(mod));
    lastRuntimeFrame.mFrame.GetFA()->returnAddress = reinterpret_cast<uint32_t*>(pc);
#else
    lastRuntimeFrame.mFrame.GetFA()->returnAddress = reinterpret_cast<uint32_t*>(RestoreContextForEH);
#endif

    DLOG(EXCEPTION, "  Last runtime frame (fa=%p, ip=%p) redirected to RestoreContextForEH",
        lastRuntimeFrame.mFrame.GetFA(), lastRuntimeFrame.mFrame.GetIP());
#endif
}
#endif // !CJCJ_SELFHOST_EH_FRAME
} // namespace MapleRuntime
