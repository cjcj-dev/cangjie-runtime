// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include "Common/BaseObject.inline.h"
#include "Base/Types.h"
#include "Common/TypeDef.h"
#include <cstring>
#include <map>
#if defined(_WIN64)
#define NOGDI
#include <windows.h>
#endif
#include "Heap/z/zMark.hpp"
#include "Common/ScopedObjectAccess.h"
#include "Concurrency/ConcurrencyModel.h"
#include "Heap/z/zReferenceProcessor.hpp"
#include "Heap/z/zMark.hpp"
#include "Heap/z/zUncoloredRoot.inline.hpp"
#include "Heap/z/zStackWatermark.hpp"
#include "Heap/Allocator/LocalObjectAllocator.h"
#include "ObjectModel/RefField.inline.h"
#include "MutatorManager.h"
#include "StackManager.h"
#include "UnwindStack/StackFrameCursor.h"
#include "ExceptionManager.h"
#include "schedule.h"
#ifdef _WIN64
#include "WinModuleManager.h"
#endif
#include "CpuProfiler/CpuProfiler.h"
#include "Base/LogFile.h"
#include "Interpreter/InterpreterSpecific.h"
#include "Loader/ElfUnloadQuiescence.h"
#include "Heap/z/zRootsIterator.hpp"
#include "Common/Handle.h"
#include "TypeInfoManager.h"

namespace MapleRuntime {
extern "C" uintptr_t MRT_GetThreadLocalData()
{
    uintptr_t tlDataAddr = reinterpret_cast<uintptr_t>(ThreadLocal::GetThreadLocalData());
    return tlDataAddr;
}

extern "C" bool MRT_EnterSaferegion(bool updateUnwindContext)
{
    Mutator* mutator = Mutator::GetMutator();
    if (mutator == nullptr) {
        return false;
    }
    return mutator->EnterSaferegion(updateUnwindContext);
}

extern "C" bool MRT_LeaveSaferegion()
{
    Mutator* mutator = Mutator::GetMutator();
    if (mutator == nullptr) {
        return false;
    }
    return mutator->LeaveSaferegion();
}

extern "C" bool MRT_LeaveNative()
{
    Mutator* mutator = Mutator::GetMutator();
    if (mutator == nullptr) {
        return false;
    }
    // A return-poll stub has already exposed the caller. Preserve the
    // after_unwind precondition before a native transition can start an epoch.
    if (UNLIKELY(mutator->GetUnwindContext().frameInfo.mFrame.IsReturnSafepointHandlerStubFrame())) {
        CHECK_DETAIL(mutator->GetStackWatermark().processing_started(), "Processing should already have started");
    }
    return mutator->LeaveNative();
}

extern "C" void MRT_SetGrowFlag(bool flag)
{
    if (!CJThreadSetStackGrow(flag)) {
        return;
    }
    LOG(RTLOG_ERROR, "Set flag of GROWStack faild.");
}

// N2C protects native address stability, not the user's capacity policy or
// the exception raiser's recursion guard. Stable stacks need no relocation pin.
extern "C" void MRT_SetNativeStackPin(bool enableStackGrow)
{
    if (!CJThreadHasStableStack()) { MRT_SetStackGrow(enableStackGrow); }
}

extern "C" intptr_t MRT_StackGrow(intptr_t frameBase, uint32_t adjustedSize, void* ip)
{
    // arm32 only do stack check and try to throw StackOverFlow Expection.
#ifdef __arm__
    uintptr_t threadData = MRT_GetThreadLocalData();
    uint32_t protectAddr = reinterpret_cast<uint32_t>(reinterpret_cast<ThreadLocalData*>(threadData)->protectAddr);
    // adjustedSize carries the caller's pending local frame size not yet
    // subtracted from SP, so we check before touching memory below stackTop.
    constexpr uint32_t PRESERVE_SIZE = 256;
    uint32_t sp = static_cast<uint32_t>(frameBase);
    uint64_t needed = static_cast<uint64_t>(adjustedSize) + PRESERVE_SIZE;
    if (sp <= needed || protectAddr >= static_cast<uint32_t>(sp - needed)) {
        void* fa = __builtin_frame_address(0);
        static_cast<FrameAddress*>(fa)->returnAddress = static_cast<uint32_t*>(ip);
        ExceptionManager::StackOverflow(adjustedSize > 0 ? adjustedSize : 1, ip);
        return 0;
    }
    return 0;
#else
    Mutator* mutator = Mutator::GetMutator();
    if (mutator == nullptr) {
        return false;
    }
    // StatepointLowering.cpp:666 emits zero heap roots for CJ_MCC_StackCheck;
    // soundness on the managed prologue grow path (frameBase != 0) relies on
    // MRT_StackGrow never entering a saferegion where a STW color flip could
    // invalidate incoming argument registers. frameBase == 0 is the FFI grow
    // path where no StackCheck prologue frame exists.
    if (frameBase != 0) {
        CHECK_DETAIL(!mutator->InSaferegion(), "MRT_StackGrow entered while mutator is in saferegion");
    }
    intptr_t offset = mutator->FixExtendedStack(frameBase, adjustedSize, ip);
    if (frameBase != 0) {
        CHECK_DETAIL(!mutator->InSaferegion(), "MRT_StackGrow left mutator in saferegion");
    }
    return offset;
#endif
}

extern "C" void MRT_FreeOldStack(intptr_t offset)
{
    if (offset == 0) { return; }
    Mutator* mutator = Mutator::GetMutator();
    if (mutator == nullptr) {
        return;
    }
    CJThreadOldStackFree(reinterpret_cast<void*>(mutator->GetStackTopAddr()), mutator->GetStackSize());
    mutator->SetStackTopAddr(reinterpret_cast<uintptr_t>(CJThreadStackAddrGet()));
    mutator->SetStackSize(CJThreadStackSizeGet());
    mutator->SetStackBaseAddr(reinterpret_cast<uintptr_t>(CJThreadStackBaseAddrGet()));
}

// CJ_MCC_ApplyCJ* (CalleeSavedStub.S) arms one entry attempt; ApplyCJMethod may then ask
// for growth instead of raising StackOverflowError at its value-record guard.
extern "C" void MRT_ArmEntryStackGrow()
{
    Mutator* mutator = Mutator::GetMutator();
    if (mutator != nullptr) {
        mutator->ArmEntryStackGrow();
    }
}

extern "C" uintptr_t MRT_TakeEntryStackGrowRequest()
{
    Mutator* mutator = Mutator::GetMutator();
    return mutator == nullptr ? 0 : mutator->TakeEntryStackGrowRequest();
}

extern "C" intptr_t MRT_EntryStackGrow(uintptr_t frameBase, uintptr_t requiredLow, uintptr_t* argSlots,
                                       uintptr_t hasReceiver)
{
    Mutator* mutator = Mutator::GetMutator();
    if (mutator == nullptr) {
        return 0;
    }
    return mutator->GrowStackForEntry(frameBase, requiredLow, argSlots, hasReceiver != 0);
}

extern "C" void MRT_SetStackGrow(bool enableStackScale)
{
    if (ThreadLocal::GetThreadType() == ThreadType::FP_THREAD) {
        return;
    }
    if (!CJThreadSetStackGrow(enableStackScale)) {
        return;
    } else {
#if not defined (__OHOS__) && not defined (_WIN64)
        LOG(RTLOG_ERROR, "CJThread Set StackScale failed");
#endif
    }
}

#ifdef INTERPRETER_ENABLED
void Mutator::InitInterpreterPart()
{
    if (isRuntimeMutator) {
        return;
    }

    DLOG(INTERPRETER, "[Mutator] init interpreter part for cjThread %p\n", this);
    InterpreterCJThreadStart(&(this->interpreterCJThreadData));
    interpreterStarted = true;
}

void Mutator::DestroyInterpreterPart()
{
    if (!interpreterStarted) {
        return;
    }

    DLOG(INTERPRETER, "[Mutator] destruct interpreter part for cjThread %p\n", this);
    InterpreterCJThreadDestroy(&(this->interpreterCJThreadData));
    interpreterStarted = false;
}
#endif

void Mutator::InitProtectStackAddr()
{
#if defined(_WIN64)
    _TEB* teb = NtCurrentTeb();
    stackBoundAddr = reinterpret_cast<void*>(reinterpret_cast<NT_TIB64*>(teb)->StackLimit);
#elif defined(__APPLE__)
    stackBoundAddr = pthread_get_stackaddr_np(pthread_self());
#else
    pthread_attr_t attr;
    pthread_t thread = pthread_self();
    CHECK_PTHREAD_CALL(pthread_getattr_np, (thread, &attr), "get thread attr failed");
    uintptr_t sSize = 0;
    CHECK_PTHREAD_CALL(pthread_attr_getstack, (&attr, &stackBoundAddr, &sSize), "get thread stack attr failed");
    CHECK_PTHREAD_CALL(pthread_attr_destroy, (&attr), "destroy pthread attr");
#endif
    size_t reversedSize = Runtime::Current().GetConcurrencyModel().GetReservedStackSize();
    ThreadLocal::SetProtectAddr(reinterpret_cast<uint8_t*>(reinterpret_cast<uintptr_t>(stackBoundAddr) + reversedSize));
}

void Mutator::Init()
{
    allocBuffer.Init();
    observerCnt.store(0, std::memory_order_relaxed);
    inManagedContext.store(true, std::memory_order_release);
#ifdef INTERPRETER_ENABLED
    InitInterpreterPart();
#endif
}

void Mutator::ReattachToGC()
{
    CHECK(parkedListed && IsGCDetached() && InSaferegion());
    parkedListed = false;
    CHECK(gcData.invisible_root() == nullptr && nativeFrameRoots.empty());
    tid = 0;
    stackBoundAddr = nullptr;
    stackBaseAddr = stackTopAddr = stackSize = 0;
    entryGrowArmed = false;
    entryGrowRequiredLow = nativeGrowRequiredLow = 0;
    entryGrowReceiver = nullptr;
    enumYoung.store(0, std::memory_order_relaxed);
    suspensionFlag.store(0, std::memory_order_relaxed);
#ifdef _WIN64
    stackGrowFrameSize = 0;
#endif
    Init();
    AttachToGC();
    incarnation.store(Incarnation() + 1, std::memory_order_release);
    listActivity->fetch_or(ListActivityBit(), std::memory_order_release);
    gcDetached.store(false, std::memory_order_release);
}

void Mutator::AttachToGC()
{
    // ZGC threads.cpp:1048-1064 and zBarrierSet.cpp:256-267: masks,
    // watermark epoch and store buffer are initialized inside Threads::add.
    ZBarrierSet::barrier_set()->on_thread_attach(gcData, this, nullptr);
}

Mutator::Mutator() : cjthread(nullptr)
{
    if (ZBarrierSet* barrier_set = ZBarrierSet::barrier_set()) {
        barrier_set->on_thread_create(gcData);
    }
}

Mutator::~Mutator()
{
    RetireAllocationState();
    tid = 0;
    stackBoundAddr = nullptr;
#ifdef INTERPRETER_ENABLED
    DestroyInterpreterPart();
#endif
    if (ZBarrierSet* barrier_set = ZBarrierSet::barrier_set()) {
        if (gcData.storeBarrierBuffer != nullptr) {
            barrier_set->on_thread_destroy(gcData);
        }
    }
}

void Mutator::PreparedToRun(ThreadLocalData* tls)
{
    if (tls == nullptr) { tls = ThreadLocal::GetThreadLocalData(); }
    if (UNLIKELY(!tls->markFlushRegistered || !tls->cleanerRegistered)) { RegisterCurrentMarkFlushThread(); }
    const ParkPreparation preparation = parkPreparation;
    parkPreparation = ParkPreparation::NONE;
    if (preparation == ParkPreparation::OUTER_SAFE) {
        // The outer saferegion owns its exit. Retire any poll bound inherited from the previous owner.
        if (tls->GetPollWord() != ThreadLocalData::DisarmedPollWord || GlobalPoll() ||
            HasAnySuspensionRequest() || handshakeState.has_operation() ||
            !GetStackWatermark().IsDone(StackWatermark::epoch_id())) {
            ArmThreadPoll(tls);
        }
        return;
    }
    if (preparation == ParkPreparation::PUBLISHED_TOP) {
        ResumeWithSavedTop(tls);
        return;
    }
    ResumeFromSaferegion(tls);
}

// Keep the frame copy and its stack storage off the first dispatch path.
// Request processing can itself park and reuse the saved frame slot.
ATTR_NO_INLINE void Mutator::ResumeWithSavedTop(ThreadLocalData* tls)
{
    const FrameInfo savedTop = parkedSavedTop;
    parkedSavedTop.Reset();
    ResumeFromSaferegion(tls);
    GetStackWatermark().restore_saved_top(savedTop);
}

void Mutator::ResumeFromSaferegion(ThreadLocalData* tls)
{
    PublishLeaveSaferegion(&handshakeState);
    if (UNLIKELY(tls->GetPollWord() != ThreadLocalData::DisarmedPollWord || GlobalPoll() ||
                 HasAnySuspensionRequest() || handshakeState.has_operation() ||
                 !GetStackWatermark().IsDone(StackWatermark::epoch_id()))) {
        ArmThreadPoll(tls);
        ProcessSafepointIfRequested(tls);
    }
}

void Mutator::PreparedToPark(void* pc, void* fa)
{
    if (parkPreparation != ParkPreparation::NONE) {
        return;
    }
#ifdef CJCJ_SELFHOST_MUTATOR_SIG
    parkPreparation = static_cast<ParkPreparation>(
        _CN6rt_api13rtMutParkNextHbb(InSaferegion(), uwContext.HasStubAnchor()));
    if (parkPreparation == ParkPreparation::PUBLISHED_TOP) {
#else
    if (InSaferegion()) {
        parkPreparation = ParkPreparation::OUTER_SAFE;
    } else if (uwContext.HasStubAnchor()) {
        parkPreparation = ParkPreparation::ENTERED_SAFE;
    } else {
#endif
        parkedSavedTop = uwContext.frameInfo;
#ifdef _WIN64
        WinModuleManager& modules = Runtime::Current().GetWinModuleManager();
        const FrameInfo current = GetCurFrameInfo(modules, reinterpret_cast<Uptr>(pc), reinterpret_cast<Uptr>(fa));
        auto status = uwContext.GetUnwindContextStatus();
        uwContext.frameInfo = GetCallerFrameInfo(modules, current.mFrame, status);
#else
        uwContext.frameInfo.mFrame.SetIP(static_cast<const uint32_t*>(pc));
        uwContext.frameInfo.mFrame.SetFA(static_cast<FrameAddress*>(fa));
#endif
        parkPreparation = ParkPreparation::PUBLISHED_TOP;
    }
    SetInSaferegion(SAFE_REGION_TRUE);
    handshakeState.enter_safe();
}

void Mutator::ResetMutator()
{
    CHECK_DETAIL(nativeFrameRoots.empty(), "native frame roots are not released");
    SetManagedContext(false);
    uwContext.Reset();
    parkPreparation = ParkPreparation::NONE;
    parkedSavedTop.Reset();
    // ClearInfo below clears the throwing-SOF marker; pair the stack-guard Recover that
    // BeginCatch would have performed, or the guard stays expanded with nothing left to
    // say so. All three callers run on the mutator's own thread, so recovering here
    // targets the right stack. What it buys differs by caller: for a reusable scheduler
    // cjthread (TransitMutatorToExit) it keeps an expanded guard out of the freelist,
    // and for the runtime mutator it restores the current thread's protect boundary.
    // (The finalizer mutator's setup path never arms that boundary — StackGuardRecover
    // sees the null and leaves the threshold alone — and a finalizer whose exception
    // was fatal aborts before reaching this Reset at all.)
    if (exceptionWrapper.IsThrowingSOFE()) {
        StackGuardRecover();
    }
    exceptionWrapper.ClearInfo();
    // The detached identity's watermark/statistics belong to outstanding
    // ThreadsListHandles until smr_delete; only construction initializes them.
    // ZGC threads.cpp:1099-1104: the final GC-state flush runs in
    // Threads::remove before the thread is safepoint-safe, not here; see
    // MutatorManager::TransitMutatorToExit. List-reader waiting belongs
    // to ThreadsSMRSupport::smr_delete.
}

void Mutator::SetManagedContext(bool isManagedContext)
{
    inManagedContext.store(isManagedContext, std::memory_order_release);
}

void Mutator::HandleSuspensionRequest()
{
    for (;;) {
        SetInSaferegion(SAFE_REGION_TRUE);
        MarkFlushOnEnterSaferegion();
#ifdef CJCJ_SELFHOST_MUTATOR_SIG
        // RT_MUT_ACT_*: 1 sync, 2 preempt, 3 exit.
        const int32_t action = _CN6rt_api18rtMutSuspendActionHjb(GetSuspensionFlag(), HasPreemptRequest());
        if (action == 1) {
            SuspendForSync();
        } else if (action == 2) {
            SuspendForPreempt();
        } else if (action == 3) {
#else
        if (HasSuspensionRequest(SUSPENSION_FOR_SYNC)) {
            SuspendForSync();
        } else if (HasPreemptRequest()) {
            SuspendForPreempt();
        } else if (HasSuspensionRequest(SUSPENSION_FOR_EXIT)) {
#endif
            while (true) {
                sleep(INT_MAX);
            }
        }
        MarkFlushBeginLeaveSaferegion();
        SetInSaferegion(SAFE_REGION_FALSE);
        MarkFlushEndLeaveSaferegion();
        if (MutatorManager::Instance().SyncTriggered()) {
            // entering this branch means a second request has been broadcasted, we need to reset this flag to avoid
            // missing the request. And this must be after the behaviour that set saferegion state to false, because
            // we need to make sure that the mutator can always perceive the gc request when the mutator is not in
            // safe region.
            SetSuspensionFlag(SUSPENSION_FOR_SYNC);
        }
        // Leave saferegion if current mutator has no suspend request, otherwise try again
#ifdef CJCJ_SELFHOST_MUTATOR_SIG
        if (LIKELY(_CN6rt_api18rtMutSuspendActionHjb(GetSuspensionFlag(), HasPreemptRequest()) == 0 && !HasObserver())) {
#else
        if (LIKELY(!HasSuspensionRequest(SUSPENSION_FOR_SYNC) &&
                   !HasSuspensionRequest(SUSPENSION_FOR_EXIT) && !HasPreemptRequest() && !HasObserver())) {
#endif
            return;
        }
    }
}

void Mutator::SuspendForSync()
{
    ClearSuspensionFlag(SUSPENSION_FOR_SYNC);
    // wait until StartTheWorld
    int curCount = static_cast<int>(MutatorManager::Instance().GetSyncFutexWordValue());
    // Avoid losing wake-ups
    if (curCount > 0) {
#if defined(_WIN64) || defined(__APPLE__)
        MutatorManager::Instance().MutatorWait();
#else
        int* countAddr = MutatorManager::Instance().GetSyncFutexWord();
        // FUTEX_WAIT may fail when gc thread wakes up all threads before the current thread reaches this position.
        // But it is not important because there won't be data race between the current thread and the gc thread,
        // and it also won't be frozen since gc thread also modifies the value at countAddr before its waking option.
        (void)Futex(countAddr, FUTEX_WAIT, curCount);
#endif
    }
}


// zVerify.cpp:329-340: a previous epoch's done bit is not a current address.
// Only roots whose watermark processing has started for this epoch are readable,
// and frames wait until that processing has completed.
void Mutator::VisitProcessedRoots(const RootVisitor& visitor)
{
    const uint32_t epoch = StackWatermark::epoch_id();
    if (GetStackWatermark().GetEpoch() != epoch) { return; }
    VisitExceptionRoots(visitor);
    VisitNativeFrameRoots(visitor);
    VisitLocalRegionRoots(visitor);
    if (GetStackWatermark().IsDone(epoch)) { VisitStackRoots(visitor); }
}

void Mutator::VisitLocalRegionRoots(const RootVisitor& visitor)
{
    if (GetLocalObjectAllocatorData() != nullptr) {
        LocalObjectAllocator::Instance().VisitLocalObjectRefFields(*this, visitor);
    }
}

bool Mutator::IsLocalRegionAddress(MAddress address) const
{
    return GetLocalObjectAllocatorData() != nullptr && LocalObjectAllocator::Instance().Contains(*this, address);
}

void Mutator::VisitStackRoots(const RootVisitor& func)
{
    MutatorLock();
    if (!IsManagedContext()) {
        MutatorUnlock();
        return;
    }
    IncObserver();
    StackManager::VisitStackRoots(uwContext, func, *this);
    DecObserver();
    MutatorUnlock();
}

void Mutator::VisitExceptionRoots(const RootVisitor& func)
{
    // ExceptionRef is a legacy ABI word owned by ExceptionWrapper; metadata classifies it as a root.
    RootSlot& root = RootSlotAt(&exceptionWrapper.GetExceptionRef());

    func(root);
}

void Mutator::VisitNativeFrameRoots(const RootVisitor& func)
{
    std::lock_guard<std::mutex> guard(nativeFrameRootsLock);
    for (ObjectRef& root : nativeFrameRoots) {
        func(root);
    }
}

ObjectRef* Mutator::AddNativeFrameRoot(BaseObject* obj)
{
    std::lock_guard<std::mutex> guard(nativeFrameRootsLock);
    nativeFrameRoots.emplace_back();
    StorePlain(nativeFrameRoots.back(), from_object(obj));
    return &nativeFrameRoots.back();
}

void Mutator::PopNativeFrameRootsTo(size_t mark)
{
    std::lock_guard<std::mutex> guard(nativeFrameRootsLock);
    if (mark < nativeFrameRoots.size()) {
        nativeFrameRoots.resize(mark);
    }
}

void Mutator::VisitHeapReferencesOnStack(const RootVisitor& rootVisitor, const DerivedPtrVisitor& derivedPtrVisitor,
                                         bool young)
{
    VisitHeapReferencesOnStack(rootVisitor, rootVisitor, derivedPtrVisitor, young);
}

void Mutator::VisitHeapReferencesOnStack(const RootVisitor& regRootVisitor, const RootVisitor& slotRootVisitor,
                                         const DerivedPtrVisitor& derivedPtrVisitor,
                                         bool young)
{
    MutatorLock();
    // Native frames have no managed stack map to visit.
    if (!IsManagedContext()) {
        MutatorUnlock();
        return;
    }
    IncObserver();
    StackManager::VisitHeapReferencesOnStack(
        uwContext, regRootVisitor, slotRootVisitor, derivedPtrVisitor, *this, young);
    DecObserver();
    MutatorUnlock();
}

void Mutator::VisitHeapReferences(const RootVisitor& rootVisitor, const DerivedPtrVisitor& derivedPtrVisitor,
                                  bool young)
{
    VisitHeapReferencesOnStack(rootVisitor, derivedPtrVisitor, young);
    VisitExceptionRoots(rootVisitor);
    VisitNativeFrameRoots(rootVisitor);
}

void Mutator::VisitHeapReferences(const RootVisitor& regRootVisitor, const RootVisitor& slotRootVisitor,
                                  const DerivedPtrVisitor& derivedPtrVisitor,
                                  const RootVisitor& exceptionRootVisitor,
                                  bool young)
{
    VisitHeapReferencesOnStack(regRootVisitor, slotRootVisitor, derivedPtrVisitor, young);
    VisitExceptionRoots(exceptionRootVisitor);
    VisitNativeFrameRoots(exceptionRootVisitor);
}

Mutator* Mutator::GetMutator() noexcept
{
    Mutator* mutator = ThreadLocal::GetMutator();
    if (mutator == nullptr) {
        mutator = ConcurrencyModel::GetMutator();
    }
    return mutator;
}

void Mutator::StackGuardExpand() const
{
    // Expand stack boundary when StackOverflowError occurs
    if (!IsRuntimeThread()) {
        CJThreadStackGuardExpand();
    } else {
        ThreadLocal::SetProtectAddr(static_cast<uint8_t*>(stackBoundAddr));
    }
}

void Mutator::StackGuardRecover() const
{
    // Recover stack boundary when StackOverflowError has been caught
    if (!IsRuntimeThread()) {
        CJThreadStackGuardRecover();
    } else {
        // A runtime-thread mutator whose protect boundary was never armed (the
        // finalizer mutator's setup path skips InitProtectStackAddr) has nothing to
        // restore; null + reserved would install a bogus non-null threshold.
        if (stackBoundAddr == nullptr) {
            return;
        }
        size_t reversedSize = Runtime::Current().GetConcurrencyModel().GetReservedStackSize();
        ThreadLocal::SetProtectAddr(
            reinterpret_cast<uint8_t*>(reinterpret_cast<uintptr_t>(stackBoundAddr) + reversedSize));
    }
}

void Mutator::InitStackInfo(ThreadLocalData* threadData)
{
    CJThread* cjthread = reinterpret_cast<CJThread*>(threadData->cjthread);
    SetStackTopAddr(reinterpret_cast<uintptr_t>(CJThreadStackAddrGetByCJThrd(cjthread)));
    SetStackSize(CJThreadStackSizeGetByCJThrd(cjthread));
    SetStackBaseAddr(reinterpret_cast<uintptr_t>(CJThreadStackBaseAddrGetByCJThrd(cjthread)));
}

bool Mutator::IsStackAddr(uintptr_t addr)
{
    if (addr > GetStackTopAddr() && addr < GetStackTopAddr() + GetStackSize()) {
        return true;
    } else {
        return false;
    }
}

// One stack-map derived pair seen before FixExtendedStack rewrites the copy.
void Mutator::RecordStackDerived(std::vector<std::tuple<DerivedSlot*, BasePtrType, size_t>>& derivedSlots,
                                 BasePtrType basePtr, DerivedSlot& derivedPtr, uintptr_t movedLow)
{
    const zaddress_unsafe derivedValue = derivedPtr.LoadDerived();
    if (!IsStackAddr(raw(derivedValue))) {
        return;
    }
    // A stack-local record receiver is passed with $BP = null (codegen
    // GetUntrackedFuncArgBasePtr; ApplyCJMethod's "add bp"), so its derived word
    // is the raw record address, not an interior pointer of a GC base. HotSpot
    // never hands a null-base pair to a GC closure (oopMap.inline.hpp:82, which
    // zStackWatermark.cpp:214 iterates) and copies it bitwise with the frame
    // (stackChunkOop.cpp:179,194). CJThreadStackAdjust instead memmoves
    // [sp, old base) to another address, so a raw address into the moved part
    // follows the copy like a stack-pointer root: recorded as its own base at
    // offset 0, the rebase below stores derived + stackOffset and never writes
    // the caller's null $BP. Any other stack derived pointer keeps its base CHECK.
    if (is_null(basePtr) && raw(derivedValue) >= movedLow && raw(derivedValue) < GetStackBaseAddr()) {
        derivedSlots.emplace_back(&derivedPtr, derivedValue, 0);
        return;
    }
    CHECK_DETAIL(!is_null(basePtr) && raw(derivedValue) >= raw(basePtr),
                 "stack derived pointer must have a non-null base at or below it");
    derivedSlots.emplace_back(&derivedPtr, basePtr, raw(derivedValue) - raw(basePtr));
}

void Mutator::RecordStackPtrs(std::set<RootSlot*>& rootSlots,
                              std::vector<std::tuple<DerivedSlot*, BasePtrType, size_t>>& derivedSlots,
                              uintptr_t movedLow)
{
    // The pointer on the stack to be fixed has two sources:
    //     1. the non-escaped heap pointer (from heap stackmap), these pointer are assigned to the stack.
    //     2. the stack pointer (from stack stackmap).
    // The stack pointer and the pointer on the heap obtained after ref trace are placed in the <resSet> for fix.

    // The non-escaped heap pointer points to an object,
    //     so they need to be traced to ensure that all pointers are fixed.
    // These pointers will be collected in the <rootList>.
    std::stack<RootSlot*, std::deque<RootSlot*, StdContainerAllocator<RootSlot*, STACK_PTR>>> rootList;
    StackPtrVisitor traceAndFixPtrVisitor = [&rootList, this](ObjectRef& oldStackAddr) {
        if (IsStackAddr(raw(oldStackAddr.LoadPlain()))) {
            rootList.push(&oldStackAddr);
        }
    };
    // The stack pointer does not require ref trace.
    StackPtrVisitor fixPtrVisitor = [&rootSlots, this](ObjectRef& oldStackAddr) {
        if (IsStackAddr(raw(oldStackAddr.LoadPlain()))) {
            rootSlots.insert(&oldStackAddr);
        }
    };
    // Preserve the pair before stack movement; the only later write is RebaseDerived(newBase, offset).
    DerivedPtrVisitor derivedPtrVisitor =
        [&derivedSlots, movedLow, this](BasePtrType basePtr, DerivedSlot& derivedPtr) {
        RecordStackDerived(derivedSlots, basePtr, derivedPtr, movedLow);
    };
    StackManager::VisitStackPtrMap(uwContext, traceAndFixPtrVisitor, fixPtrVisitor, derivedPtrVisitor, *this);

    // Ref trace on non-escaped heap pointers.
    auto refVisitor = [&rootList, this](HeapSlot<>& oldRefFieldAddr) {
        // A reference field in a stack-allocated object is a root slot, not a heap slot.
        RootSlot& oldRootField = RootSlotAt(
            static_cast<void*>(&oldRefFieldAddr)); // Stack-object field storage is root storage.
        // Check whether the address is on the stack.
        if (IsStackAddr(raw(oldRootField.LoadPlain()))) {
            rootList.push(&oldRootField);
        }
    };
    for (;;) {
        if (rootList.empty()) {
            break;
        }
        // get next object from work stack.
        RootSlot* objSlot = rootList.top();
        rootList.pop();
        rootSlots.insert(objSlot);
        // StackPtrMap only records live stack addresses while the old stack is still mapped.
        BaseObject* obj = to_object(safe(objSlot->LoadPlain()));
        if (!obj->IsValidObject()) {
            continue;
        }

        TypeInfo* tip = obj->GetTypeInfo();
        uintptr_t tipAddr = reinterpret_cast<uintptr_t>(tip);
        CHECK_DETAIL((tipAddr & StateWord::ADDRESS_ALIGN_MASK) == 0,
                     "RecordStackPtrs: TypeInfo %p on stack object %p (slot %p) is not 8-byte aligned "
                     "(stateWord non-zero is not a managed-object proof)",
                     tip, obj, objSlot);
        CHECK_DETAIL(tip->IsVaildType(),
                     "RecordStackPtrs: TypeInfo %p on stack object %p (slot %p) has invalid type kind",
                     tip, obj, objSlot);
        if (!obj->HasRefField()) {
            continue;
        }
        obj->ForEachRefField(refVisitor);
    }
}

intptr_t Mutator::FixExtendedStack(intptr_t frameBase, uint32_t adjustedSize, void* ip)
{
    if (!IsRuntimeThread()) {
#if defined(_WIN64)
        stackGrowFrameSize = adjustedSize;
#endif
        // A no-stack cjthread (foreign/exclusive) copies a null base but a nonzero
        // configured size into this mutator, so the doubling loops below would iterate
        // on wrap-around arithmetic before the guarded allocator ever answered zero.
        // No own stack means no growth to size — but only the arithmetic is skipped,
        // not the branch semantics: the FFI entry (frameBase == 0) answered a plain
        // zero, while both stack-check entries raised StackOverflow when growth
        // failed, and a caller that asked for a stack check must still get its
        // exception.
        if (stackBaseAddr == 0) {
            // The reflection entry (GrowStackForEntry) raises at its own guard on a zero answer.
            if (frameBase != 0 && nativeGrowRequiredLow == 0) {
#ifdef INTERPRETER_ENABLED
                // The interpreter branch below logs its own failure; keep that visible
                // here too, without the frame dereference and doubling loop that only
                // make sense for a stack that exists.
                if (StackManager::IsInterpreterCodeAddr(reinterpret_cast<uintptr_t>(ip))) {
                    DLOG(INTERPRETER, "       stack overflow at %p on a cjthread with no own stack", ip);
                }
#endif
                ExceptionManager::StackOverflow(adjustedSize, ip);
            }
            return 0;
        }
        // continuationFreezeThaw.cpp:748 unwind_frames() before :787 copy_to_chunk.
        // The lock stays held through the copy, the historical-colour shift and
        // the poll publication (stackWatermark.cpp:184-196).
        struct StackGrowRootFlush {
            explicit StackGrowRootFlush(StackWatermark& owner) : owner(owner) { owner.BeginGrowFlush(); }
            ~StackGrowRootFlush() { End(); }
            void Shift(intptr_t offset) { owner.ShiftForGrow(offset); }
            void End()
            {
                if (!ended) {
                    owner.EndGrowFlush();
                    ended = true;
                }
            }
            StackWatermark& owner;
            bool ended = false;
        } flush(stackWatermark);
        intptr_t stackOffset = 0;
        const auto grow = [&](size_t size) { return CJThreadTryStackGrow(size, &stackOffset) == 1; };
        // When frameBase is 0, it is actively invoked in the FFI. In this case, the stack is expanded to the maximum.
        // When frameBase != 0, the stack check is invoked. In this case, the stack is expanded by two times by default.
        // Check whether the stack expansion meets the requirements.
        // Otherwise, the stack expansion continues to reach the limit.
#ifdef INTERPRETER_ENABLED
        uintptr_t currentIp = reinterpret_cast<uintptr_t>(ip);
        bool isInInterpreter = StackManager::IsInterpreterCodeAddr(currentIp);
#endif
        if (frameBase == 0) {
            if (!grow(CJTHREAD_MAX_STACK_SIZE)) {
                return 0;
            }
#ifdef INTERPRETER_ENABLED
        } else if (isInInterpreter) {
            // The interpreter stack-grow path passes the full size that must fit below the caller
            // frame base after StackGrowStub passes execution into the prologue of interpreted method.
            DLOG(INTERPRETER, "Stack overflow happened in interpreter, stack size: %zu", stackSize);
            const uintptr_t* stubFrameBase = reinterpret_cast<const uintptr_t*>(frameBase);
            uintptr_t interpFrameBase = *stubFrameBase;

            const size_t interpFrameSize = GetFrameSize(interpFrameBase);
            const uintptr_t requiredSp = interpFrameSize < interpFrameBase ? interpFrameBase - interpFrameSize : 0;
            size_t newSize = 0;
            const bool valid = CJThreadStackSizeForLow(stackSize, stackBaseAddr, requiredSp,
                                                      CJThreadStackReversedGet(), &newSize);
            DLOG(INTERPRETER, "   try to grow stack size: %zu -> %zu", stackSize, newSize);
            if (!valid || !grow(newSize)) {
                DLOG(INTERPRETER, "       stack overflow at %p", ip);
                // The managed raiser may process a new watermark epoch on this stack.
                flush.End();
                ExceptionManager::StackOverflow(adjustedSize, ip);
                return 0;
            }
#endif // INTERPRETER_ENABLED
        } else if (nativeGrowRequiredLow != 0) {
            // Reflection entry (GrowStackForEntry): the published context is the C2R stub frame
            // at frameBase, below it only this call. requiredLow is the lowest address the value
            // records need above the guard, measured by ApplyCJMethod at its guard. The new guard
            // is top + reserved (CJThreadStackAttrInit), so size like the managed branch:
            // base - requiredLow + reserved <= newSize. A zero answer makes the retried entry
            // raise StackOverflowError at that same guard.
            size_t newSize = 0;
            if (!CJThreadStackSizeForLow(stackSize, stackBaseAddr, nativeGrowRequiredLow,
                                         CJThreadStackReversedGet(), &newSize) || !grow(newSize)) {
                flush.End();
                return 0;
            }
        } else {
            UnwindContext& stackGrowContext = Mutator::GetMutator()->GetUnwindContext();
            UnwindContext caller;
#ifdef _WIN64
            UnwindContextStatus ucs = stackGrowContext.GetUnwindContextStatus();
            stackGrowContext.frameInfo.mFrame.UnwindToCallerMachineFrame(caller.frameInfo, ucs);
#else
            stackGrowContext.frameInfo.mFrame.UnwindToCallerMachineFrame(caller.frameInfo.mFrame);
#endif
            ElfUnloadQuiescence::ReadScope metadataReader;
            caller.frameInfo.ResolveProcInfo();
            FuncDescRef funcDesc = caller.frameInfo.GetFuncDesc();
            CHECK_DETAIL(funcDesc != nullptr, "managed frame missing funcdesc startPC=%p ip=%p",
                         reinterpret_cast<const void*>(caller.frameInfo.GetFuncStartPC()), reinterpret_cast<const void*>(caller.frameInfo.mFrame.GetIP()));
            CHECK_DETAIL(funcDesc->GetStackMap() != nullptr, "managed frame missing stackmap startPC=%p ip=%p",
                         reinterpret_cast<const void*>(caller.frameInfo.GetFuncStartPC()), reinterpret_cast<const void*>(caller.frameInfo.mFrame.GetIP()));
#if defined(_WIN64)
            uint64_t callerSp = GetStackGrowCallerLowSP(Runtime::Current().GetWinModuleManager(),
                                                        static_cast<uintptr_t>(frameBase), adjustedSize);
#else
            const uint32_t frameSize = FramePrologue(funcDesc->GetStackMap()).GetFrameSize();
#endif
#if defined(__x86_64__) && !defined(_WIN64)
            // 8 is the slot length of returnaddr.
            uint64_t callerSp = *reinterpret_cast<intptr_t*>(frameBase) - frameSize + 8;
#elif defined(__aarch64__)
            uint64_t callerSp = *reinterpret_cast<intptr_t*>(frameBase) - frameSize;
#elif defined(__arm__)
            uint64_t callerSp = *reinterpret_cast<intptr_t*>(frameBase) - frameSize;
#endif
            size_t newSize = 0;
            if (!CJThreadStackSizeForLow(stackSize, stackBaseAddr, callerSp, CJThreadStackReversedGet(), &newSize) ||
                !grow(newSize)) {
                // No stack switch follows failure; release before entering managed code.
                flush.End();
                ExceptionManager::StackOverflow(adjustedSize, ip);
                return 0;
            }
        }

        if (stackOffset == 0) {
            // BeginGrowFlush above still processed the roots/colour transition.
            // No byte or frame moved, but retain the pending-field completion
            // check and watermark state maintenance even for zero displacement.
            flush.Shift(0);
            UpdatePollValues(ThreadLocal::GetThreadLocalData());
            flush.End();
            MutatorLock();
            SetStackTopAddr(reinterpret_cast<uintptr_t>(CJThreadStackAddrGet()));
            SetStackSize(CJThreadStackSizeGet());
            SetStackBaseAddr(reinterpret_cast<uintptr_t>(CJThreadStackBaseAddrGet()));
            MutatorUnlock();
            return 0;
        }

        // Visits the stackmap and records all pointers to be fixed to the resSet.
        std::set<RootSlot*> rootSlots;
        std::vector<std::tuple<DerivedSlot*, BasePtrType, size_t>> derivedSlots;
        // CJThreadStackAdjust copied [its sp, old base); this frame is above that sp.
        const uintptr_t movedLow = reinterpret_cast<uintptr_t>(__builtin_frame_address(0));
        RecordStackPtrs(rootSlots, derivedSlots, movedLow);

        // Publish the shifted watermark before dropping its lock. VisitStackRoots
        // takes MutatorLock and then the watermark lock, so this lock cannot be
        // held across MutatorLock.
        flush.Shift(stackOffset);
        if (GetLocalObjectAllocatorData() != nullptr) {
            LocalObjectAllocator::Instance().RebaseFrames(*this, stackOffset);
        }
        UpdatePollValues(ThreadLocal::GetThreadLocalData());
        flush.End();

        // Serialize against VisitStackRoots / concurrent GC stack fill (stackwm #7 Q4):
        // absolute-FA caches must not be built against a half-moved stack.
        MutatorLock();
        // Fix All pointers recorded in resSet.
        for (RootSlot* oldSlot : rootSlots) {
            RootSlot& newSlot = RootSlotAt(reinterpret_cast<MAddress>(oldSlot) + stackOffset);
            // The copied value is a stack address; adding stackOffset yields a committed new-stack address.
            StorePlain(newSlot, to_zaddress(raw(newSlot.LoadPlain()) + stackOffset));
        }
        for (auto& [oldDerivedSlot, oldBase, offset] : derivedSlots) {
            DerivedSlot& newDerivedSlot =
                DerivedSlotAt(reinterpret_cast<MAddress>(oldDerivedSlot) + stackOffset);
            RootSlot newBase;
            // Both the base and derived location moved by the same stack offset
            // (a null-$BP record is its own base at offset 0).
            StorePlain(newBase, to_zaddress(raw(oldBase) + stackOffset));
            RebaseDerived(newDerivedSlot, newBase, offset);
        }
        // HotSpot handles hold oops (handles.inline.hpp:38-56), but a Cangjie native
        // frame also roots the fields of a value record it owns on this stack
        // (ScopedAllocBuffer::HoldValueRecord). The copy moved those fields, so each
        // such root follows them like the stack-map slots above; IsStackAddr still
        // describes the old stack until MRT_FreeOldStack.
        {
            std::lock_guard<std::mutex> nativeGuard(nativeFrameRootsLock);
            for (ObjectRef& root : nativeFrameRoots) {
                const uintptr_t value = raw(root.LoadPlain());
                if (IsStackAddr(value)) {
                    StorePlain(root, to_zaddress(value + stackOffset));
                }
            }
        }

        // continuationFreezeThaw.cpp:323-350 republishes the complete frame
        // anchor when stack ownership changes. CJThread copies a native stack
        // rather than a stackChunk, so its published FA/SP must follow the copy
        // before StackGrowStub releases the old mapping. Preserve absent fields.
        MachineFrame& published = uwContext.frameInfo.mFrame;
        if (published.GetFA() != nullptr) {
            published.SetFA(reinterpret_cast<FrameAddress*>(
                reinterpret_cast<uintptr_t>(published.GetFA()) + stackOffset));
        }
        if (published.GetSP() != 0) {
            published.SetSP(published.GetSP() + stackOffset);
        }
#if defined(ENABLE_BACKWARD_PTRAUTH_CFI)
        if (published.GetPtrAuthRAMod() != nullptr) {
            published.SetPtrAuthRAMod(reinterpret_cast<const uint64_t*>(
                reinterpret_cast<uintptr_t>(published.GetPtrAuthRAMod()) + stackOffset));
        }
#endif
        if (uwContext.anchorFA != nullptr) {
            uwContext.anchorFA = reinterpret_cast<uint32_t*>(
                reinterpret_cast<uintptr_t>(uwContext.anchorFA) + stackOffset);
        }
#ifdef _WIN64
        // A pending exception returns through a live native boundary. Its
        // anchor and collected managed frames share the copied stack's lifetime
        // (continuationFreezeThaw.cpp:323-350), just like the published context.
        exceptionWrapper.ShiftWindowsExceptionFrames(stackOffset);
#endif
        MutatorUnlock();

        return stackOffset;
    }
    return 0;
}

// The CJ_MCC_ApplyCJ* stub calls this after its C++ entry returned with a growth request,
// only the current entry has returned; outer native frames can still be live.
// Linux stable capacity growth never moves these frames. Other platforms retain
// their existing entry policy and relocation contract. The stub's four saved argument registers are
// the only other native-held words: pointer arguments into the old stack follow the copy,
// and the receiver comes from a Handle, valid across any safepoint the move passes.
intptr_t Mutator::GrowStackForEntry(uintptr_t frameBase, uintptr_t requiredLow, uintptr_t* argSlots, bool hasReceiver)
{
    constexpr size_t argSlotCount = 4;  // rdi, rsi, rdx, rcx of the C++ entry
    constexpr size_t receiverSlot = 1;  // ObjRef obj of the instance entries
    HandleMark handleMark(*this);
    Handle receiver;
    if (hasReceiver) {
        receiver = Handle(this, entryGrowReceiver);
    }
    entryGrowReceiver = nullptr;
    nativeGrowRequiredLow = requiredLow;
    const intptr_t stackOffset = FixExtendedStack(static_cast<intptr_t>(frameBase), 0, nullptr);
    nativeGrowRequiredLow = 0;
    // Zero is a valid successful displacement. Even on failure, the root flush
    // may have healed the receiver: reload it before the guarded reentry.
    // IsStackAddr still describes the old stack until MRT_FreeOldStack.
    uintptr_t* moved = reinterpret_cast<uintptr_t*>(reinterpret_cast<uintptr_t>(argSlots) + stackOffset);
    for (size_t i = 0; i < argSlotCount; ++i) {
        if (stackOffset != 0 && IsStackAddr(moved[i])) {
            moved[i] += stackOffset;
        }
    }
    if (hasReceiver) {
        moved[receiverSlot] = reinterpret_cast<uintptr_t>(receiver());
    }
    return stackOffset;
}

// Headered Cangjie stack object (TypeInfo in the first word) vs headerless
// by-value ABI record (String = {i8*, i32, i32}). struct-live slots hold the
// latter as a pointer-to-record; HotSpot oop maps name the *location of an
// oop* (zMark.cpp:691 ZUncoloredRoot::mark reads the slot).
static bool IsHeaderedStackObject(BaseObject* obj)
{
    if (obj == nullptr || !obj->IsValidObject()) {
        return false;
    }
    TypeInfo* tip = obj->GetTypeInfo();
    uintptr_t tipAddr = reinterpret_cast<uintptr_t>(tip);
    // zVerify.cpp:169 / zHeapIterator.cpp:145 consume oop slots. The Cangjie
    // ABI also supplies headerless records whose first word is a heap oop or
    // non-heap pointer (e.g. String { .rodata_ptr, start, len }), never a
    // TypeInfo. Verify wait-free TypeInfo residency before dereferencing tip.
    if (tip == nullptr || tipAddr < 4096 || (tipAddr & StateWord::ADDRESS_ALIGN_MASK) != 0 ||
        Heap::IsHeapAddress(tipAddr)) {
        return false;
    }
    if (!TypeInfoManager::GetTypeInfoManager().IsResidentTypeInfoAddress(tipAddr)) {
        return false;
    }
    return tip->IsVaildType();
}

// zVerify.cpp:333 / zHeapIterator.cpp:145 consume heap-oop slots. Cangjie
// stack maps can instead name a stack object or a headerless ABI record.
// Expand those containers without healing roots or publishing marking work.
void Mutator::VisitHeapRootSlots(ObjectRef& root, const RootVisitor& visitor)
{
    uintptr_t address = raw(root.LoadPlain(std::memory_order_acquire));
    if (IsLocalRegionAddress(address)) { return; }
    if (!IsStackAddr(address)) {
        visitor(root);
        return;
    }

    constexpr size_t capacity = 16;
    BaseObject* seen[capacity];
    size_t seenCount = 0;
    std::set<BaseObject*> overflow;
    InlineBuffer<ObjectRef*, capacity> pending;
    for (;;) {
        auto* object = reinterpret_cast<BaseObject*>(address);
        if (std::find(seen, seen + seenCount, object) == seen + seenCount &&
            (seenCount < capacity || overflow.insert(object).second)) {
            if (seenCount < capacity) { seen[seenCount++] = object; }
            if (IsHeaderedStackObject(object)) {
                object->ForEachRefField([&](RefField<>& field) {
                    pending.push_back(&RootSlotAt(static_cast<void*>(&field)));
                });
            } else {
                // struct-live argument form: the reference is the first record word.
                pending.push_back(&RootSlotAt(static_cast<void*>(object)));
            }
        }
        for (;;) {
            if (pending.empty()) { return; }
            ObjectRef& slot = *pending.pop_back();
            address = raw(slot.LoadPlain(std::memory_order_acquire));
            if (IsLocalRegionAddress(address)) { continue; }
            if (IsStackAddr(address)) { break; }
            visitor(slot);
        }
    }
}

DerivedPtrVisitor Mutator::MakeDerivedRootVisitor(const RootVisitor& visitor)
{
    // oopMap.cpp:400-421, ProcessDerivedOop: retain the old offset and apply
    // the same ordinary-root closure to a copy of the base in the derived slot.
    return [visitor](BasePtrType base, DerivedSlot& derived) {
        if (is_null(base) || is_null(derived.LoadDerived())) {
            return;
        }
        const uintptr_t offset = raw(derived.LoadDerived()) - raw(base);
        RootSlot baseValue;
        StorePlain(baseValue, safe(base));
        RebaseDerived(derived, baseValue, 0);
        // ProcessDerivedOop temporarily treats this very derived word as an oop.
        // Preserve its slot identity for closures that deduplicate physical roots.
        RootSlot& currentBase = RootSlotAt(static_cast<void*>(&derived));
        visitor(currentBase);
        RebaseDerived(derived, currentBase, offset);
    };
}

void Mutator::SampleStackForCpuProfile()
{
    MutatorLock();
    // the stack doesn't include managed frame, skip it.
    if (!IsManagedContext()) {
        MutatorUnlock();
        return;
    }
    IncObserver();
    StackManager::PrintStackTraceForCpuProfile(&(GetUnwindContext()), GetCJThreadId(), this);
    DecObserver();
    MutatorUnlock();
}

void Mutator::RetireAllocationState()
{
    if (GetLocalObjectAllocatorData() != nullptr) { LocalObjectAllocator::Instance().OnMutatorExit(*this); }
    ReleaseAllocBuffer();
}

void Mutator::ReleaseAllocBuffer()
{
    AllocBuffer* buffer = tlab();
    buffer->Fini();
    // We can remove foreign thread c-heap resource here.
}
} // namespace MapleRuntime
