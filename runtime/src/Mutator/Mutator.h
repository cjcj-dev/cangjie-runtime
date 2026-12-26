// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#ifndef MRT_MUTATOR_H
#define MRT_MUTATOR_H

#include <atomic>
#include <mutex>
#include <new>

#include <deque>
#include <climits>
#include <cstdio>
#include "Common/OopStorage.h"
#include <tuple>
#include <vector>

#include "Exception/Exception.h"
#include "Heap/z/zThreadLocalAllocBuffer.hpp"
#include "Heap/z/zRememberedSet.hpp"
#include "LoaderManager.h"
#include "Mutator/ThreadLocal.h"
#include "Mutator/CarrierLock.h"
#include "CjcjSelfhost/MutatorSigBridge.h"
#include "Mutator/Handshake.h"
#include "schedule.h"
#ifdef _WIN64
#include "UnwindWin.h"
#endif
#include "Interpreter/Options.h"
#include "Interpreter/RTInterface.h"
#include "ObjectModel/RefField.h"
#include "Heap/z/zStackWatermark.hpp"
#include "Heap/z/zBarrierSet.hpp"
#include <set>


namespace MapleRuntime {
extern "C" MRT_EXPORT bool MRT_EnterSaferegion(bool updateUnwindContext);
extern "C" MRT_EXPORT bool MRT_LeaveSaferegion();
extern "C" MRT_EXPORT bool MRT_LeaveNative();
extern "C" MRT_EXPORT bool MRT_CheckRuntimeFinished();

#if defined(CJCJ_SELFHOST_ZGC_ALLOC)
// rt_zgc_cycle/src/z_mutator.cj. `mutators` is an array of Mutator*.
extern "C" void CJCJ_ZMutatorSetSuspension(void* flagAddr, uint64_t flag);
extern "C" void CJCJ_ZMutatorClearSuspension(void* flagAddr, uint64_t flag);
extern "C" void CJCJ_ZMutatorRequestAll(void* mutators, size_t count, size_t flagOffset, uint64_t flag);
extern "C" size_t CJCJ_ZMutatorCompactRunning(void* mutators, size_t count, size_t stateOffset, uint64_t running);
#endif

class BaseObject;
class Mutator {
    friend class StackWatermark;
    friend class ZStackWatermark;
    friend class StackWatermarkSet;
public:
    // flag which indicates the reason why mutator should suspend. flag is set by some external thread.
    enum SuspensionType : uint32_t {
        SUSPENSION_FOR_SYNC = 2,
        SUSPENSION_FOR_EXIT = 4,
    };

    // Indicate whether mutator is in saferegion
    enum SaferegionState : uint32_t {
        SAFE_REGION_TRUE = 0x17161514,
        SAFE_REGION_FALSE = 0x03020100,
    };

    // Called when a mutator starts and finishes, respectively.
    void Init();
    // Called with the mutator-management lock held, immediately before SMR publication.
    void AttachToGC();
    Mutator();

    ~Mutator();

    static Mutator* NewMutator()
    {
        Mutator* mutator = new (std::nothrow) Mutator();
        CHECK_DETAIL(mutator != nullptr, "new Mutator failed");
        mutator->Init();
        return mutator;
    }

    ThreadGCData& GetGCData() { return gcData; }
    const ThreadGCData& GetGCData() const { return gcData; }
    // threads.cpp:1108 set_terminated(_thread_gc_barrier_detached): set once
    // the final GC publication and list removal have both completed inside the
    // safepoint-exclusive critical section.
    bool IsGCDetached() const { return gcDetached.load(std::memory_order_acquire); }
    void SetGCDetached() { gcDetached.store(true, std::memory_order_release); }
    void ResetMutator();
    void ReattachToGC();
    uint64_t Incarnation() const { return incarnation.load(std::memory_order_acquire); }
    // SMR protects the allocation. This lock also protects the execution
    // state against detach and re-attach while a concurrent visitor uses it.
    std::unique_lock<CarrierLock> LockLifecycle() { return std::unique_lock(lifecycleLock); }


    static Mutator* GetMutator() noexcept;
    HandshakeState& GetHandshakeState() { return handshakeState; }
    void StackGuardExpand() const;
    void StackGuardRecover() const;

    bool IsStackAddr(uintptr_t addr);
    void RecordStackPtrs(std::set<RootSlot*>& rootSlots,
                         std::vector<std::tuple<DerivedSlot*, BasePtrType, size_t>>& derivedSlots,
                         uintptr_t movedLow);
    void RecordStackDerived(std::vector<std::tuple<DerivedSlot*, BasePtrType, size_t>>& derivedSlots,
                            BasePtrType basePtr, DerivedSlot& derivedPtr, uintptr_t movedLow);
    intptr_t FixExtendedStack(intptr_t frameBase = 0, uint32_t adjustedSize = 0, void* ip = nullptr);
    // Reflection entry growth, driven by the CJ_MCC_ApplyCJ* stub (CalleeSavedStub.S).
    void ArmEntryStackGrow()
    {
        entryGrowArmed = true;
        entryGrowRequiredLow = 0;
        entryGrowReceiver = nullptr;
    }
    bool TakeEntryStackGrowArm()
    {
        const bool armed = entryGrowArmed;
        entryGrowArmed = false;
        return armed;
    }
    void RequestEntryStackGrow(uintptr_t requiredLow, BaseObject* receiver)
    {
        entryGrowRequiredLow = requiredLow;
        entryGrowReceiver = receiver;
    }
    uintptr_t TakeEntryStackGrowRequest()
    {
        const uintptr_t requiredLow = entryGrowRequiredLow;
        entryGrowRequiredLow = 0;
        entryGrowArmed = false;
        return requiredLow;
    }
    intptr_t GrowStackForEntry(uintptr_t frameBase, uintptr_t requiredLow, uintptr_t* argSlots, bool hasReceiver);

    void InitTid()
    {
        tid = ThreadLocal::GetThreadLocalData()->tid;
        if (tid == 0) {
            tid = static_cast<uint32_t>(MapleRuntime::GetTid());
            ThreadLocal::GetThreadLocalData()->tid = tid;
        }
    }
    void SetCjthreadPtr(void* cjthreadPtr) { this->cjthread = cjthreadPtr;}
    uint32_t GetTid() const { return tid; }
    void* GetCjthreadPtr() const {return cjthread;}
    void InitProtectStackAddr();

    // Sets saferegion state of this mutator.
    __attribute__((always_inline)) inline void SetInSaferegion(SaferegionState state)
    {
        // assure sequential execution of setting insaferegion state and checking suspended state.
#ifdef CJCJ_SELFHOST_MUTATOR_SIG
        _CN6rt_api18rtMutSetSaferegionHmj(CjFieldAddr(&inSaferegion), state);
#else
        inSaferegion.store(state, std::memory_order_seq_cst);
#endif
    }

    // Returns true if this mutator is in saferegion, otherwise false.
    __attribute__((always_inline)) inline bool InSaferegion() const
    {
#ifdef CJCJ_SELFHOST_MUTATOR_SIG
        return _CN6rt_api17rtMutInSaferegionHm(CjFieldAddr(&inSaferegion));
#else
        return inSaferegion.load(std::memory_order_seq_cst) != SAFE_REGION_FALSE;
#endif
    }

    inline void IncObserver() { observerCnt.fetch_add(1); }

    inline void DecObserver() { observerCnt.fetch_sub(1); }

    // Return true indicate there are some observer is visitting this mutator
    inline bool HasObserver() { return observerCnt.load() != 0; }

    inline size_t GetObserverCount() const { return observerCnt.load(); }

    // This interface can only be invoked in current thread environment.
#ifdef _WIN64
    __attribute__((always_inline)) void UpdateUnwindContext()
    {
        Runtime& runtime = Runtime::Current();
        WinModuleManager& winModuleManager = runtime.GetWinModuleManager();
        Uptr rip = 0;
        Uptr rsp = 0;
        GetContextWin64(&rip, &rsp);
        FrameInfo curFrame = GetCurFrameInfo(winModuleManager, rip, rsp);
        UnwindContextStatus ucs = uwContext.GetUnwindContextStatus();
        uwContext.frameInfo = GetCallerFrameInfo(winModuleManager, curFrame.mFrame, ucs);
    }
#else
    __attribute__((always_inline)) void UpdateUnwindContext()
    {
        void* ip = __builtin_return_address(0);
        void* fa = __builtin_frame_address(0);
        uwContext.frameInfo.mFrame.SetIP(static_cast<uint32_t*>(ip));
        uwContext.frameInfo.mFrame.SetFA(static_cast<FrameAddress*>(fa)->callerFrameAddress);
    }
#endif

    // Force current mutator enter saferegion, internal use only.
    __attribute__((always_inline)) inline void DoEnterSaferegion(HandshakeState* boundHandshake = nullptr);

    // The carrier's return poll can belong to a different logical stack.
    bool WatermarkNeedsSafepoint(const ThreadLocalData* tls) const
    {
        const auto& watermark = GetStackWatermark();
#ifdef CJCJ_SELFHOST_MUTATOR_SIG
        const bool started = watermark.processing_started();
        const uint64_t boundary = started && tls != nullptr ? watermark.watermark() : 0;
        const uint64_t poll = tls != nullptr ? tls->GetPollWord() : 0;
        return _CN6rt_api23rtMutWatermarkNeedsPollHbmmm(started, boundary, poll, ThreadLocalData::PollBit);
#else
        if (!watermark.processing_started()) { return true; }
        const uintptr_t boundary = watermark.watermark();
        if (boundary == 0 || tls == nullptr) { return false; }
        const uintptr_t poll = tls->GetPollWord();
        return (poll & ThreadLocalData::PollBit) == 0 && poll > boundary;
#endif
    }

    // Force current mutator leave saferegion, internal use only.
    // interfaceSupport.inline.hpp:213-220: publish the active state with a
    // fence, then release any in-flight lock before processing requests.
    // The in-flight form mirrors ThreadBlockInVMPreprocess: the lock is released
    // under the same predicate that admits request processing, and nothing is
    // processed while it is still held. GlobalPoll() (syncTriggered) is published
    // by StopTheWorld before it owns the mutator management lock, so a thread that
    // still holds that lock would otherwise spin in HandleSuspensionRequest while
    // the requester waits for the lock.
    template<class Preprocess>
    __attribute__((always_inline)) inline void DoLeaveSaferegion(Preprocess& preprocess)
    {
        PublishLeaveSaferegion();
        ThreadLocalData* tls = ThreadLocal::GetThreadLocalData();
        if (UNLIKELY(HasAnySuspensionRequest() || MarkFlushPendingForCurrentThread() ||
                     HasPendingSafepoint(tls) || WatermarkNeedsSafepoint(tls) ||
                     (tls != nullptr && tls->IsPollArmed()))) {
            preprocess();
            ArmThreadPoll(tls);
            ProcessSafepointIfRequested(tls);
        }
    }

    __attribute__((always_inline)) inline void DoLeaveSaferegion(HandshakeState* boundHandshake = nullptr)
    {
        PublishLeaveSaferegion(boundHandshake);
        ThreadLocalData* tls = ThreadLocal::GetThreadLocalData();
        if (UNLIKELY(GlobalPoll() || HasAnySuspensionRequest() || WatermarkNeedsSafepoint(tls) ||
                     (boundHandshake != nullptr ? boundHandshake->has_operation() : MarkFlushPendingForCurrentThread()) ||
                     (tls != nullptr && tls->IsPollArmed()))) {
            ArmThreadPoll(tls);
            ProcessSafepointIfRequested(tls);
        }
    }

    // Same Dekker pair as HandshakeState::leave_safe: publish the unsafe state,
    // then look for an announced observer, both in the single total order.
    // Every thread that inspects this mutator under mutatorLock announces
    // itself (IncObserver) before it reads inSaferegion or the saved frames and
    // withdraws before unlocking. A zero count means no observer is inside that
    // section and every later one reads SAFE_REGION_FALSE; otherwise wait for
    // the current holder by taking the lock, as the unconditional lock did.
    __attribute__((always_inline)) inline void PublishLeaveSaferegion(HandshakeState* boundHandshake = nullptr)
    {
        auto& handshake = boundHandshake != nullptr ? *boundHandshake : Handshake::Current();
#ifdef CJCJ_SELFHOST_MUTATOR_SIG
        _CN6rt_api17rtMutPublishLeaveHmm(handshake.InSafeAddr(), CjFieldAddr(&inSaferegion));
#else
        handshake.publish_unsafe();
        inSaferegion.store(SAFE_REGION_FALSE, std::memory_order_release);
        // Both state stores precede the SC fence. The paired SC queue/observer
        // checks exclude remote execution under either state indicator.
        std::atomic_thread_fence(std::memory_order_seq_cst);
#endif
        handshake.wait_for_handshaker();
        if (UNLIKELY(HasObserver())) {
            MutatorLock();
            MutatorUnlock();
        }
    }

    __attribute__((always_inline)) inline void RejectInconsistentUnwindTop();

    // If current mutator is not in saferegion, enter and return true
    // If current mutator has been in saferegion, return false
    __attribute__((always_inline)) inline bool EnterSaferegion(bool updateUnwindContext,
        HandshakeState* boundHandshake = nullptr) noexcept;
    // If current mutator is in saferegion, leave and return true
    // If current mutator has left saferegion, return false
    __attribute__((always_inline)) inline bool LeaveSaferegion(HandshakeState* boundHandshake = nullptr) noexcept;
    // C2N already resolved its logical owner; keep the same transition and
    // return gate without querying the carrier binding a second time. The optional
    // handshake is only supplied by C2N from that current binding, and is used
    // only before request processing can resume or migrate the logical thread.
    // Unbound entry points retain Handshake::Current(), including its native fallback.
    __attribute__((always_inline)) inline bool LeaveNative(HandshakeState* boundHandshake = nullptr);

    // Called if current mutator should do corresponding task by suspensionFlag value
    void HandleSuspensionRequest();
    // Called if current mutator should handle stw request
    void SuspendForSync();
    void SuspendForPreempt()
    {
        uwContext.SetUnwindContextStatus(UnwindContextStatus::RELIABLE);
        CJThreadPreemptResched();
    }

    bool IsVaildCJThread()
    {
        if (cjthread == nullptr) {
            return false;
        }
        return true;
    }
    unsigned long long int GetCJThreadId()
    {
        unsigned long long int id = CJThreadGetId(cjthread);
        return id;
    }

    char* GetCJThreadName()
    {
        char* name = CJThreadGetName(cjthread);
        if (name == nullptr || name[0] == '\0') {
            return nullptr;
        }
        return name;
    }

    int GetCJThreadState()
    {
        return CJThreadGetState(cjthread);
    }

    __attribute__((always_inline)) inline void SetSuspensionFlag(SuspensionType flag)
    {
#if defined(CJCJ_SELFHOST_ZGC_ALLOC)
        CJCJ_ZMutatorSetSuspension(&suspensionFlag, flag);
#elif defined(CJCJ_SELFHOST_MUTATOR_SIG)
        _CN6rt_api15rtMutSuspendSetHmj(CjFieldAddr(&suspensionFlag), flag);
#else
        suspensionFlag.fetch_or(flag, std::memory_order_seq_cst);
#endif
    }

    __attribute__((always_inline)) inline void ClearSuspensionFlag(SuspensionType flag)
    {
#if defined(CJCJ_SELFHOST_ZGC_ALLOC)
        CJCJ_ZMutatorClearSuspension(&suspensionFlag, flag);
#elif defined(CJCJ_SELFHOST_MUTATOR_SIG)
        _CN6rt_api17rtMutSuspendClearHmj(CjFieldAddr(&suspensionFlag), flag);
#else
        suspensionFlag.fetch_and(~flag, std::memory_order_seq_cst);
#endif
    }

#if defined(CJCJ_SELFHOST_ZGC_ALLOC)
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
#endif
    // rt_zgc_cycle takes these offsets as arguments: std::mutex, and so this
    // layout, differs between targets. The atomics must be plain 32-bit words.
    static size_t SuspensionFlagOffset()
    {
        static_assert(sizeof(suspensionFlag) == 4 && decltype(suspensionFlag)::is_always_lock_free);
        static_assert(offsetof(Mutator, suspensionFlag) % 4 == 0);
        return offsetof(Mutator, suspensionFlag);
    }
    static size_t SaferegionStateOffset()
    {
        static_assert(sizeof(inSaferegion) == 4 && decltype(inSaferegion)::is_always_lock_free);
        static_assert(offsetof(Mutator, inSaferegion) % 4 == 0);
        return offsetof(Mutator, inSaferegion);
    }
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
#endif

    // Pair the request and safe-state observations in one SC order: a requester
    // that observed the old safe state cannot also be missed after safe=false.
    __attribute__((always_inline)) inline uint32_t GetSuspensionFlag() const
    {
#ifdef CJCJ_SELFHOST_MUTATOR_SIG
        return _CN6rt_api16rtMutSuspendLoadHm(CjFieldAddr(&suspensionFlag));
#else
        return suspensionFlag.load(std::memory_order_seq_cst);
#endif
    }

    __attribute__((always_inline)) inline bool HasSuspensionRequest(SuspensionType flag) const
    {
        return (GetSuspensionFlag() & flag) != 0;
    }

    // should be merged to SuspensionType.
    __attribute__((always_inline)) inline bool HasPreemptRequest() const
    {
        if (uwContext.GetUnwindContextStatus() == UnwindContextStatus::SIGNAL_STATUS) {
            return reinterpret_cast<uintptr_t>(ThreadLocal::GetPreemptFlag()) == PREEMPT_DO_FLAG;
        }
        return false;
    }

    // Check whether current mutator needs to be suspended for GC or other request
    __attribute__((always_inline)) inline bool HasAnySuspensionRequest() const
    {
        return (GetSuspensionFlag() != 0) || HasPreemptRequest();
    }

    void SetSafepointActive(bool value)
    {
        if (value) {
            ArmAllThreadPolls();
        } else {
            ThreadLocalData* tls = ThreadLocal::GetThreadLocalData();
            UpdatePollValues(tls);
        }
    }

    void SetEnumYoung(bool young)
    {
#ifdef CJCJ_SELFHOST_MUTATOR_SIG
        _CN6rt_api17rtMutEnumYoungSetHmb(CjFieldAddr(&enumYoung), young);
#else
        enumYoung.store(young ? 1 : 0, std::memory_order_release);
#endif
    }

    bool EnumYoung() const
    {
#ifdef CJCJ_SELFHOST_MUTATOR_SIG
        return _CN6rt_api17rtMutEnumYoungGetHm(CjFieldAddr(&enumYoung));
#else
        return enumYoung.load(std::memory_order_acquire) != 0;
#endif
    }

    AllocBuffer* tlab() { return &allocBuffer; }
    static DerivedPtrVisitor MakeDerivedRootVisitor(const RootVisitor& visitor);

    void SampleStackForCpuProfile();
    void VisitProcessedRoots(const RootVisitor& visitor);
    void VisitLocalRegionRoots(const RootVisitor& visitor);
    bool IsLocalRegionAddress(MAddress address) const;
    void* GetLocalObjectAllocatorData() const
    {
        return localObjectAllocatorData.load(std::memory_order_acquire);
    }
    void SetLocalObjectAllocatorData(void* data)
    {
        localObjectAllocatorData.store(data, std::memory_order_release);
    }
    std::mutex& GetLocalObjectAllocatorMutex() const
    {
        return localObjectAllocatorMutex;
    }
    void VisitHeapRootSlots(ObjectRef& root, const RootVisitor& visitor);

    void VisitMutatorRoots(const RootVisitor& visitor)
    {
        VisitExceptionRoots(visitor);
        VisitNativeFrameRoots(visitor);
        VisitLocalRegionRoots(visitor);
        VisitStackRoots(visitor);
    }

    ObjectRef* AddNativeFrameRoot(BaseObject* obj);
    // A caller with exactly one handle can pop its slot directly without
    // taking a separate lock to snapshot the depth before pushing it.
    void PopNativeFrameRoot(ObjectRef* slot)
    {
        std::lock_guard<std::mutex> guard(nativeFrameRootsLock);
        CHECK(!nativeFrameRoots.empty() && &nativeFrameRoots.back() == slot);
        nativeFrameRoots.pop_back();
    }

    size_t NativeFrameRootCount()
    {
        std::lock_guard<std::mutex> guard(nativeFrameRootsLock);
        return nativeFrameRoots.size();
    }
    void PopNativeFrameRootsTo(size_t mark);

    void VisitHeapReferences(const RootVisitor& rootVisitor, const DerivedPtrVisitor& derivedPtrVisitor,
                             bool young = false);
    void VisitHeapReferences(const RootVisitor& regRootVisitor, const RootVisitor& slotRootVisitor,
                             const DerivedPtrVisitor& derivedPtrVisitor, const RootVisitor& exceptionRootVisitor,
                             bool young = false);

    void DumpMutator() const
    {
        LOG(RTLOG_ERROR, "mutator %p: inSaferegion %x, tid %u, observerCnt %zu, suspension request %u",
            this, inSaferegion.load(std::memory_order_relaxed), tid, observerCnt.load(),
            suspensionFlag.load());
    }

    // Timeout-only snapshot for MutatorManager::DumpMutators(). Reads are
    // unsynchronized and the unwind context is only the one this mutator last
    // published: it is stale while the mutator runs outside SafeRegion.
    int FormatStwState(char* buf, size_t len) const
    {
        const MachineFrame lastFrame = uwContext.frameInfo.GetMachineFrame();
        return snprintf(buf, len,
            "mutator %p tid %u inSaferegion %u suspension 0x%x observerCnt %zu managedCtx %d gcDetached %d "
            "incarnation %llu cjthread %p park %d lastUwStatus %d lastUwPc %p lastUwFa %p lastAnchorFa %p",
            static_cast<const void*>(this), tid, inSaferegion.load(std::memory_order_relaxed),
            suspensionFlag.load(std::memory_order_relaxed), observerCnt.load(std::memory_order_relaxed),
            static_cast<int>(inManagedContext.load(std::memory_order_relaxed)),
            static_cast<int>(gcDetached.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(incarnation.load(std::memory_order_relaxed)), cjthread,
            static_cast<int>(parkPreparation), static_cast<int>(uwContext.GetUnwindContextStatus()),
            static_cast<const void*>(lastFrame.GetIP()), static_cast<const void*>(lastFrame.GetFA()),
            static_cast<const void*>(uwContext.anchorFA));
    }

    // Init after fork.
    void InitAfterFork()
    {
        // tid changed after fork, so we re-initialize it.
        InitTid();
    }

    const void* GetSafepointPage() const
    {
        ThreadLocalData* tls = ThreadLocal::GetThreadLocalData();
        if (tls != nullptr && tls->mutator == this) {
            return &tls->pollingWord;
        }
        return nullptr;
    }

    UnwindContext& GetUnwindContext() { return uwContext; }

    ExceptionWrapper& GetExceptionWrapper() { return exceptionWrapper; }


    bool IsManagedContext() const { return inManagedContext.load(std::memory_order_acquire); }

    void SetManagedContext(bool isManagedContext);

    // An already painted allocation still owes a field-follow entry.
    inline uintptr_t GetStackTopAddr() { return stackTopAddr; }
    inline void SetStackTopAddr(uintptr_t sta) { stackTopAddr = sta; }
    inline uintptr_t GetStackSize() { return stackSize; }
    inline void SetStackSize(uintptr_t ss) { stackSize = ss; }
    inline uintptr_t GetStackBaseAddr() { return stackBaseAddr; }
    inline void SetStackBaseAddr(uintptr_t sba) { stackBaseAddr = sba; }
    void InitStackInfo(ThreadLocalData* threadData);
#ifdef _WIN64
    uint32_t GetStackGrowFrameSize() { return stackGrowFrameSize; }
    void SetStackGrowFrameSize(uint32_t sgfs) { stackGrowFrameSize = sgfs; }
#endif

    void MutatorLock() { mutatorLock.lock(); }

    void MutatorUnlock() { mutatorLock.unlock(); }

    void PreparedToRun(ThreadLocalData*);
    void PreparedToPark(void* pc, void* fa);

    // This interface is used for initiating the mutator who is created by foreign thread.
    // This interface must be called by the foreign thread after the tl data is initialized.
    void InitForeignCJThread()
    {
        InitTid();
        foreignThreadInfo.isForeignThread = true;
        foreignThreadInfo.isExit = false;
        foreignThreadInfo.schedule = ThreadLocal::GetThreadLocalData()->schedule;
        RegisterCurrentMarkFlushThread();
    }


    bool IsForeignThreadExit() const
    {
        return foreignThreadInfo.isForeignThread && foreignThreadInfo.isExit;
    }

    bool IsForeignThread() const
    {
        return foreignThreadInfo.isForeignThread;
    }

    void SetForeignCJThreadExit()
    {
        foreignThreadInfo.isExit = true;
    }

    void ReleaseAllocBuffer();

    // Observe-only: in-flight SATB node (not yet FlushQueue'd).
    // ZMark::flush publishes this thread's single store buffer.
    void FlushStoreBarrierBuffer(bool flushStoreBarrier = true)
    {
        std::lock_guard<std::mutex> lg(mutatorLock);
        IncObserver();
        if (flushStoreBarrier) {
            gcData.storeBarrierBuffer->Flush();
        }
        DecObserver();
    }

protected:
    // for managed stack
    void VisitStackRoots(const RootVisitor& func);
    void VisitHeapReferencesOnStack(const RootVisitor& rootVisitor, const DerivedPtrVisitor& derivedPtrVisitor,
                                    bool young = false);
    void VisitHeapReferencesOnStack(const RootVisitor& regRootVisitor, const RootVisitor& slotRootVisitor,
                                    const DerivedPtrVisitor& derivedPtrVisitor,
                                    bool young = false);
    // for exception ref
    void VisitExceptionRoots(const RootVisitor& func);
    void VisitNativeFrameRoots(const RootVisitor& func);
    void CreateCurrentGCInfo();

private:
    void ResumeWithSavedTop(ThreadLocalData* tls);
    void ResumeFromSaferegion(ThreadLocalData* tls);
    std::atomic<void*> localObjectAllocatorData { nullptr };
    mutable std::mutex localObjectAllocatorMutex;
    // thread id
    uint32_t tid = 0;
    // cjthread ptr
    void* cjthread;
    // in saferegion, it will not access any managed objects and can be visitted by observer
    std::atomic<uint32_t> inSaferegion = { SAFE_REGION_TRUE };
    // Protect observerCnt
    std::mutex observeCntMutex;
    // Increase when this mutator is observed by some observer. Observers announce
    // under mutatorLock before reading inSaferegion; PublishLeaveSaferegion and
    // HandleSuspensionRequest read it after publishing SAFE_REGION_FALSE.
    std::atomic<size_t> observerCnt = { 0 };
    // context for unwinding stack
    UnwindContext uwContext;
    enum class ParkPreparation { NONE, OUTER_SAFE, ENTERED_SAFE, PUBLISHED_TOP };
    ParkPreparation parkPreparation = ParkPreparation::NONE;
    FrameInfo parkedSavedTop;
    // exception object wrapper
    ExceptionWrapper exceptionWrapper;
#ifndef __WIN64
    void* unuse = nullptr; // reusable placeholder
#endif // __WIN64

    std::atomic<int> enumYoung = { 0 };
#ifdef _WIN64
    uint32_t stackGrowFrameSize = 0;
#endif

    // If set implies this mutator should process suspension requests
    std::atomic<uint32_t> suspensionFlag = { 0 };
    ThreadGCData gcData{true};
public:
    // ZJNICritical: decoded heap arrays this mutator holds through
    // MCC_AcquireRawData (nesting = several slots). Written only by the owning
    // mutator; read by the collector when it selects a relocation set.
    static constexpr int kRawDataSlots = 8;
    bool hasRawDataHolds = false; // owner writes, retired under phase admission
    std::atomic<uintptr_t> rawDataSlots[kRawDataSlots]{};
    std::atomic<uint32_t> rawDataOverflow{ 0 };
private:
    // HotSpot JNIHandleBlock is only touched by its owner or at a safepoint. Here
    // ZStackWatermark::process_head (zStackWatermark.cpp) may visit this deque from a
    // GC worker under the watermark lock while the owner pushes or pops handles in
    // HandleReturnSafepoint, so the container itself is guarded. Push/pop never
    // block on GC while holding it, and visitors do not create handles.
    std::mutex nativeFrameRootsLock;
    std::deque<ObjectRef> nativeFrameRoots;


    // this flag is used for gc unwind stack, when runtime-thread stack doesn't include managed frame,
    // we don't need to scan it.
    std::atomic<bool> inManagedContext = { true };
    std::atomic<bool> gcDetached = { false };
    void* stackBoundAddr = { nullptr };
    std::mutex mutatorLock;

    uintptr_t stackBaseAddr = 0;
    uintptr_t stackTopAddr = 0;
    // Reflection entry growth state (GrowStackForEntry). Thread-private; no safepoint
    // separates the request in ApplyCJMethod from its use in GrowStackForEntry.
    bool entryGrowArmed = false;
    uintptr_t entryGrowRequiredLow = 0;
    BaseObject* entryGrowReceiver = nullptr;
    uintptr_t nativeGrowRequiredLow = 0;
    uintptr_t stackSize = 0;

    struct ForeignThreadInfo {
        bool isForeignThread = { false };
        bool isExit = { false };
        ScheduleHandle schedule = { nullptr };
    } foreignThreadInfo;



    AllocBuffer allocBuffer; // HotSpot Thread::_tlab, thread.hpp:258.
    ZStackWatermark stackWatermark { *this };

public:
    ZStackWatermark& GetStackWatermark() { return stackWatermark; }
    const ZStackWatermark& GetStackWatermark() const { return stackWatermark; }
    friend class StackWatermarkSet;

#ifdef INTERPRETER_ENABLED
    void InitInterpreterPart();
    void DestroyInterpreterPart();

    // Pointer to data used during hotfix interpreter execution
    DYN_CJThreadSpecificData interpreterCJThreadData;
    bool interpreterStarted = false;
    bool isRuntimeMutator = false;

    void markAsRuntimeMutator()
    {
        isRuntimeMutator = true;
    }
#endif
private:
    HandshakeState handshakeState{this};
#ifdef CJCJ_SELFHOST_MUTATOR_SIG
    // Values and field sizes assumed by rt_signal_mutator.cj.
    static_assert(SAFE_REGION_TRUE == 0x17161514 && SAFE_REGION_FALSE == 0x03020100, "SaferegionState");
    static_assert(SUSPENSION_FOR_SYNC == 2 && SUSPENSION_FOR_EXIT == 4, "SuspensionType");
    static_assert(static_cast<int>(ParkPreparation::OUTER_SAFE) == 1 &&
        static_cast<int>(ParkPreparation::ENTERED_SAFE) == 2 &&
        static_cast<int>(ParkPreparation::PUBLISHED_TOP) == 3, "ParkPreparation");
    static_assert(sizeof(inSaferegion) == 4 && sizeof(suspensionFlag) == 4 && sizeof(enumYoung) == 4,
        "mutator state words are 32-bit");
#endif
    CarrierLock lifecycleLock;
    std::atomic<uint64_t> incarnation{0};
    void RetireAllocationState();
    friend class MutatorManager;
    bool reusableCarrier = false;
    bool parkedListed = false;
    std::shared_ptr<std::atomic<uint64_t>> listActivity;
    uint64_t ListActivityBit() const
    {
        return uint64_t{1} << ((reinterpret_cast<uintptr_t>(this) / alignof(void*)) % 64);
    }


};

// This function is mainly used to initialize the context of mutator.
// Ensured that updated fa is the caller layer of the managed function to be called.
extern "C" void MRT_PreRunManagedCode(Mutator* mutator, int layers,
                                      ThreadLocalData* threadData);
extern "C" void MRT_SetStackGrow(bool enableStackScale);

extern "C" int8_t MRT_StopSubScheduler(void* schedule);
} // namespace MapleRuntime

#endif // MRT_MUTATOR_H
