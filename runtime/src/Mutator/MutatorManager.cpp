#include <new>

#include "Common/ScopedObjectAccess.h"
// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include "RuntimeConfig.h"
#include "MutatorManager.h"
#include "ThreadSMR.h"

#include <atomic>
#include <thread>
#include <cstdlib>
#include <cstring>
#include "Base/TimeUtils.h"
#include "Common/Runtime.h"
#include "Concurrency/ConcurrencyModel.h"
#include "Heap/z/zReferenceProcessor.hpp"
#include "Heap/z/zMark.hpp"
#include "Heap/z/zHeap.hpp"
#include "Heap/z/zCollectedHeap.hpp"
#include "Heap/z/zMark.hpp"
#include "Handshake.h"
#include "Mutator.inline.h"
#include "Heap/z/zStackWatermark.hpp"
#include "Heap/z/zBarrierSet.hpp"
#include "Heap/z/zAddress.inline.hpp"
#include "Heap/z/zRootsIterator.hpp"
#include "UnwindStack/StackFrameCursor.h"
#include "schedule.h"
#include <memory>
#include <vector>
#include "Loader/PackageInit.h"
#include "CpuProfiler/CpuProfiler.h"

namespace MapleRuntime {
// Mutator-list write-lock watchdog timeout (seconds). Read once from env
// cjMutatorLockTimeout, falling back to WAIT_LOCK_TIMEOUT, so heavy CPU-oversubscribed
// builds can raise it without a rebuild. A reader holding the list lock can be starved
// off-CPU far longer than the old fixed 30s under contention; failing fast there is a
// false positive, not a real deadlock.
static uint64_t GetWaitLockTimeoutSec()
{
    static const uint64_t timeout = []() -> uint64_t {
        const char* env = GetRuntimeConfigValue("cjMutatorLockTimeout");
        if (env != nullptr) {
            char* end = nullptr;
            unsigned long long parsed = std::strtoull(env, &end, 10);
            if (end != env && parsed > 0) {
                return static_cast<uint64_t>(parsed);
            }
        }
        return WAIT_LOCK_TIMEOUT;
    }();
    return timeout;
}

extern "C" uintptr_t MRT_GetSafepointProtectedPage()
{
    return static_cast<uintptr_t>(true);
}

bool IsRuntimeThread()
{
    if (static_cast<int>(ThreadLocal::GetThreadType()) >= static_cast<int>(ThreadType::GC_THREAD)) {
        return true;
    }
    return false;
}

bool IsGcThread()
{
    if (static_cast<int>(ThreadLocal::GetThreadType()) == static_cast<int>(ThreadType::GC_THREAD)) {
        return true;
    }
    return false;
}

// HotSpot safepointMechanism.cpp:135-164. Every request-processing entrance
// uses the same block -> watermark -> handshake loop -> poll publication.
static void ProcessSafepoint(ThreadLocalData* tlData)
{
    std::atomic_thread_fence(std::memory_order_acquire);
    Mutator* mutator = tlData->mutator;
    bool recheck;
    do {
        if (mutator != nullptr) {
            if (GlobalPoll() || mutator->HasAnySuspensionRequest()) {
                mutator->HandleSuspensionRequest();
            }
            StackWatermarkSet::on_safepoint(*mutator);
        }
        HandshakeState& handshake = Handshake::Current();
        recheck = handshake.has_operation() && handshake.process_by_self();
    } while (recheck);
    // HotSpot safepointMechanism.cpp:163: sample requests follow stack and
    // handshake processing, so their frame walk observes the current epoch.
    if (mutator != nullptr && mutator->HasSuspensionRequest(Mutator::SUSPENSION_FOR_CPU_PROFILE)) {
        (void)mutator->TransitionToCpuProfile(true);
    }
    UpdatePollValues(tlData);
}

void ProcessSafepointIfRequested(ThreadLocalData* tlData)
{
    if (tlData != nullptr && tlData->IsPollArmed()) { ProcessSafepoint(tlData); }
}

extern "C" void HandleSafepoint(ThreadLocalData* tlData)
{
    ProcessSafepointIfRequested(tlData);
}

// safepoint.cpp:818-839: name the return oops, keep them live across the
// request, then write the updated values back into the saved registers.
extern "C" void HandleReturnSafepoint(ThreadLocalData* tlData)
{
    Mutator* mutator = tlData == nullptr ? nullptr : tlData->mutator;
    if (mutator == nullptr) {
        ProcessSafepointIfRequested(tlData);
        return;
    }
    HandleMark roots(*mutator);
    StackFrameCursor::ReturnRegisterRoots named;
    StackFrameCursor::CollectReturnRegisterRoots(mutator->GetUnwindContext().frameInfo, named);
    InlineBuffer<Handle, 2> handles;
    for (size_t i = 0; i < named.size(); ++i) {
        handles.push_back(Handle(mutator, named[i].object));
    }
    StackWatermarkSet::after_unwind(*mutator);
    ProcessSafepointIfRequested(tlData);
    for (size_t i = 0; i < named.size(); ++i) {
        StorePlain(*named[i].slot, from_object(handles[i]()));
    }
}

#if defined (__arm__)
extern "C" void HandleSafepointForArm(ThreadLocalData* tlData)
{
    ProcessSafepointIfRequested(tlData);
}
#endif

void MutatorManager::BindMutator(Mutator& mutator) const
{
    ThreadLocalData* tlData = ThreadLocal::GetThreadLocalData();
    tlData->SetMutator(&mutator);
    MutatorManager::Instance().RegisterMarkFlushThread(tlData);
}

void MutatorManager::UnbindMutator(Mutator& mutator) const
{
    ThreadLocalData* tlData = ThreadLocal::GetThreadLocalData();
    MRT_ASSERT(tlData->mutator == &mutator, "mutator in ThreadLocalData doesn't match in cjthread");
    tlData->SetMutator(nullptr);
    UpdatePollValues(tlData);
}

Mutator* MutatorManager::CreateMutator()
{
    // The scheduler constructs this logical thread before its first resume.
    // Binding must not reinitialize a watermark already seen by a root task.
    Mutator* mutator = ConcurrencyModel::GetMutator();
    CHECK_DETAIL(mutator != nullptr, "scheduler must construct the logical mutator");
    // First schedule: the processor bound this registered identity to the
    // carrier and PreparedToRun published it active (processor.cpp) before the
    // entry (StartMainTask, or CJThreadEntryInitMutator -> MRT_CreateMutator)
    // reaches here, so a pause may own the write side and wait for it.
    // mutex.cpp:87-113: such a thread waits for the lock in the blocked state.
    // A carrier that has not bound it has not published it active either.
    if (ThreadLocal::GetMutator() == mutator) {
        AcquireMutatorManagementRLockForMutator(*mutator);
    } else {
        MutatorManagementRLock();
    }
    mutator->InitTid();
    BindMutator(*mutator);
    MutatorManagementRUnlock();
    return mutator;
}

void MutatorManager::TransitMutatorToExit()
{
    Mutator* mutator = Mutator::GetMutator();
    CHECK_DETAIL(mutator != nullptr, "Mutator has not initialized or has been fini: %p", mutator);
    PackageInitTable::OwnerExit();
    // Complete this identity's phase processing before detaching its roots.
    // threads.cpp:1099-1114 keeps the watermark alive through the last transition.
    StackWatermarkSet::on_safepoint(*mutator);
    // threads.cpp:1089-1104 (Threads::remove): the final GC publication and
    // the list removal share the Threads_lock critical section held by the
    // entire safepoint, and the exiting thread is not yet safepoint-safe.
    RemoveMutator(*mutator);
    (void)mutator->EnterSaferegion(false);
    mutator->ResetMutator();
    UnbindMutator(*mutator);
    if (mutator->GetCjthreadPtr() != nullptr) {
        // The scheduling carrier can be recycled; its logical thread cannot.
        ConcurrencyModel::SetMutator(nullptr);
        DestroyMutator(mutator);
    }
}

void MutatorManager::DestroyMutator(Mutator* mutator)
{
    ConsumeCpuProfileRequest(mutator);
    // javaThread.cpp:878-898: a failed-attach cleanup enters the same
    // Threads::remove. An unstarted carrier freed through the CJThread
    // destructor hook never ran its exit transition, so its detach and
    // removal are completed here; for a thread that already exited this is
    // a no-op.
    RemoveMutator(*mutator);
    // threadSMR.cpp:912: waiting for readers must happen outside the lock.
    ThreadsSMRSupport::smr_delete(mutator);
}

// threads.cpp:1089-1114: the final GC publication, the removal from the
// thread list, and the GC-detached transition form one removal transaction
// inside the safepoint-exclusive critical section (safepoint.cpp:346/465
// holds Threads_lock for the whole pause).
void MutatorManager::RemoveMutator(Mutator& mutator)
{
    Mutator* current = Mutator::GetMutator();
    if (current != nullptr) {
        // mutex.cpp:87-127: safepoint-cooperative blocking acquisition.
        AcquireMutatorManagementWLockForExit(*current);
    } else {
        MutatorManagementWLock();
    }
    if (!mutator.IsGCDetached()) {
        // OpenJDK handshake.cpp:323-328 and zBarrierSet.cpp:270-272.
        // Lock acquisition can span a phase change on the final transition.
        StackWatermarkSet::start_processing(mutator);
        BarrierSet::barrier_set()->on_thread_detach(mutator.GetGCData());
        CHECK(mutator.GetGCData().storeBarrierBuffer->IsEmpty());
        ThreadsSMRSupport::remove_thread(&mutator);
        mutator.SetGCDetached();
    }
    MutatorManagementWUnlock();
}

Mutator* MutatorManager::CreateRuntimeMutator(ThreadType threadType)
{
    Mutator* mutator = new (std::nothrow) Mutator();
    CHECK_DETAIL(mutator != nullptr, "create mutator out of native memory");
    MutatorManagementRLock();
#ifdef INTERPRETER_ENABLED
    mutator->markAsRuntimeMutator();
#endif
    mutator->Init();
    mutator->InitTid();
    mutator->InitProtectStackAddr();
    mutator->SetManagedContext(false);
    mutator->AttachToGC();
    MutatorManager::Instance().BindMutator(*mutator);
    ThreadsSMRSupport::add_thread(mutator);
    ThreadLocal::SetMutator(mutator);
    ThreadLocal::SetThreadType(threadType);
    ThreadLocal::SetCJProcessorFlag(true);
    MutatorManagementRUnlock();
    if (threadType == ThreadType::UNCOMMITTER_THREAD) {
        // ZUncommitter joins the suspendible set only for allocator accounting.
        // This native participant has no CJThread or managed stack.
        return mutator; // initially in saferegion; ScopedObjectAccess joins STW
    }
    ThreadLocalData* threadData = reinterpret_cast<ThreadLocalData*>(MRT_GetThreadLocalData());
    // Managed-entry setup may block on sync/STW, so do not hold the mutator
    // management lock across it.
    MRT_PreRunManagedCode(mutator, 2, threadData); // 2 layers
    // only running mutator can enter saferegion.
    return mutator;
}

void MutatorManager::DestroyRuntimeMutator(ThreadType threadType)
{
    Mutator* mutator = ThreadLocal::GetMutator();
    CHECK_DETAIL(mutator != nullptr, "Fini UpdateThreads with null mutator");

    // HotSpot jni.cpp:4027-4042 transitions from native to VM before exit.
    // Complete the saferegion transition while roots and barrier state are
    // still attached, so exit's root processing blocks safepoints.
    (void)mutator->LeaveSaferegion();

    // A native logical thread has the same detach and SMR lifetime as a
    // scheduler-backed thread; the TLS binding is cleared before reclamation.
    TransitMutatorToExit();
    ThreadLocalData* tls = ThreadLocal::GetThreadLocalData();
    UnregisterMarkFlushThread(tls);
    ThreadLocal::SetCJProcessorFlag(false);
    (void)threadType;
    DestroyMutator(mutator);
}

void MutatorManager::Init()
{
#if defined(__linux__) || defined(hongmeng) || defined(__APPLE__)
    safepointPageManager = new (std::nothrow) SafepointPageManager();
    CHECK_DETAIL(safepointPageManager != nullptr, "new safepointPageManager failed");
    safepointPageManager->Init();
#endif
}

MutatorManager& MutatorManager::Instance() noexcept { return Runtime::Current().GetMutatorManager(); }

bool MutatorManager::ConcurrentStackScanEnabled()
{
    // Young and old marking share the required stack-watermark protocol.
    // ZGC does not retain a runtime configuration without concurrent roots.
    return true;
}


namespace {
// mutex.cpp:38-54: records whether the acquired lock was released while
// returning from the blocked state.
class InFlightMutatorManagementLockRelease {
public:
    explicit InFlightMutatorManagementLockRelease(MutatorManager& manager) : manager(manager) {}
    void operator()()
    {
        manager.MutatorManagementWUnlock();
        released = true;
    }
    bool NotReleased() const { return !released; }
private:
    MutatorManager& manager;
    bool released = false;
};

// Read-side counterpart of InFlightMutatorManagementLockRelease.
class InFlightMutatorManagementReadLockRelease {
public:
    explicit InFlightMutatorManagementReadLockRelease(MutatorManager& manager) : manager(manager) {}
    void operator()()
    {
        manager.MutatorManagementRUnlock();
        released = true;
    }
    bool NotReleased() const { return !released; }
private:
    MutatorManager& manager;
    bool released = false;
};

} // namespace

void MutatorManager::AcquireMutatorManagementWLockForExit(Mutator& mutator)
{
    // mutex.cpp:99-110: state transition, request check, in-flight release,
    // processing, and retry occur in that order.
    while (!TryAcquireMutatorManagementWLock()) {
        InFlightMutatorManagementLockRelease release(*this);
        {
            MutatorBlockInVMPreprocess<InFlightMutatorManagementLockRelease> blocked(mutator, release);
            MutatorManagementWLock();
        }
        if (release.NotReleased()) {
            return;
        }
    }
}

// mutex.cpp:87-113 (Mutex::lock_contended): an active thread that finds the
// lock contended blocks in ThreadBlockInVMPreprocess and retries after a
// request released the in-flight lock. StopTheWorld owns the write side from
// before DemandSuspensionForSync until StartTheWorld (safepoint.cpp:346/465
// hold Threads_lock the same way), so an active mutator spinning for the read
// side would be waited on by the pause it is waiting for.
void MutatorManager::AcquireMutatorManagementRLockForMutator(Mutator& mutator)
{
    while (!TryAcquireMutatorManagementRLock()) {
        InFlightMutatorManagementReadLockRelease release(*this);
        {
            MutatorBlockInVMPreprocess<InFlightMutatorManagementReadLockRelease> blocked(mutator, release);
            MutatorManagementRLock();
        }
        if (release.NotReleased()) {
            return;
        }
    }
}

bool MutatorManager::TryAcquireMutatorManagementWLock()
{
    std::unique_lock<std::mutex> lock(managementMutex, std::try_to_lock);
    if (!lock || managementWriter || managementReaders != 0) { return false; }
    managementWriter = true;
    return true;
}

bool MutatorManager::TryAcquireMutatorManagementRLock()
{
    std::unique_lock<std::mutex> lock(managementMutex, std::try_to_lock);
    if (!lock || managementWriter || mgmtWritersWaiting != 0) { return false; }
    ++managementReaders;
    return true;
}

void MutatorManager::MutatorManagementRLock()
{
    std::unique_lock<std::mutex> lock(managementMutex);
    managementChanged.wait(lock, [&] { return !managementWriter && mgmtWritersWaiting == 0; });
    ++managementReaders;
}

void MutatorManager::MutatorManagementRUnlock()
{
    std::lock_guard<std::mutex> lock(managementMutex);
    CHECK(managementReaders > 0);
    if (--managementReaders == 0 && mgmtWritersWaiting != 0) { managementChanged.notify_all(); }
}

void MutatorManager::MutatorManagementWUnlock()
{
    std::lock_guard<std::mutex> lock(managementMutex);
    CHECK(managementWriter);
    managementWriter = false;
    managementChanged.notify_all();
}

void MutatorManager::AnnounceMgmtWriterPending()
{
    std::lock_guard<std::mutex> lock(managementMutex);
    ++mgmtWritersWaiting;
}

void MutatorManager::WithdrawMgmtWriterPending()
{
    std::lock_guard<std::mutex> lock(managementMutex);
    if (--mgmtWritersWaiting == 0) { managementChanged.notify_all(); }
}

void MutatorManager::WakeCpuProfileLockWaiter()
{
    // Serialize with the predicate check before sleeping, even when the
    // sampler is canceled while another thread still owns the list lock.
    std::lock_guard<std::mutex> lock(managementMutex);
    managementChanged.notify_all();
}

bool MutatorManager::WaitForManagementWriter(bool profiling, bool watchdog)
{
    std::unique_lock<std::mutex> lock(managementMutex);
    ++mgmtWritersWaiting;
    auto available = [&] { return !managementWriter && managementReaders == 0; };
    auto ready = [&] {
        return available() || (profiling && !CpuProfiler::GetInstance().GetGenerator().GetIsStart());
    };
    if (!ready()) {
        if (watchdog) {
            using Clock = std::chrono::steady_clock;
            const auto now = Clock::now();
            const auto limit = std::chrono::duration_cast<std::chrono::seconds>(Clock::time_point::max() - now);
            const auto seconds = std::min<uint64_t>(GetWaitLockTimeoutSec(), limit.count());
            if (!managementChanged.wait_until(lock, now + std::chrono::seconds(seconds), ready)) {
                LOG(RTLOG_FATAL, "Wait mutator list lock timeout");
            }
        } else {
            managementChanged.wait(lock, ready);
        }
    }
    --mgmtWritersWaiting;
    if (!available()) {
        if (mgmtWritersWaiting == 0) { managementChanged.notify_all(); }
        return false;
    }
    managementWriter = true;
    return true;
}

void MutatorManager::MutatorManagementWLock()
{
    (void)WaitForManagementWriter(false, false);
}

void MutatorManager::AcquireMutatorManagementWLock()
{
    (void)WaitForManagementWriter(false, true);
}

bool MutatorManager::AcquireMutatorManagementWLockForCpuProfile()
{
    return WaitForManagementWriter(true, true);
}

// ThreadsListHandle protects every callback without holding registration locks.
void MutatorManager::VisitAllMutators(MutatorVisitor func)
{
    ThreadsListHandle threads;
    for (size_t i = 0; i < threads.length(); ++i) {
        func(*threads.thread_at(i));
    }
}

void MutatorManager::VisitAllMutatorsExceptFinalizer(MutatorVisitor func)
{
    Mutator* finalizer = Heap::GetHeap().GetFinalizerProcessor().GetMutator();
    VisitAllMutators([&](Mutator& mutator) {
        if (&mutator != finalizer) { func(mutator); }
    });
}

void MutatorManager::VisitMarkingThreads(const std::function<void(const ThreadGCData*)>& visitor)
{
    DCHECK(WorldStopped());
    ThreadGCData::VisitOwners([&](ThreadGCData& data, Mutator*, ThreadLocalData*) {
        visitor(&data);
    });
}

void MutatorManager::VisitStoreBarrierBuffers(const std::function<void(MAddress)>& visitor)
{
    DCHECK(WorldStopped());
    ThreadGCData::VisitOwners([&](ThreadGCData& data, Mutator*, ThreadLocalData*) {
        StoreBarrierBuffer* buf = data.storeBarrierBuffer;
        for (size_t i = buf->Current(); i < kStoreBarrierBufferLength; ++i) {
            visitor(reinterpret_cast<MAddress>(buf->buffer[i].p));
        }
    });
}

void MutatorManager::DemandSuspensionForSync()
{
    VisitAllMutators([](Mutator& mutator) {
        mutator.SetSuspensionFlag(Mutator::SuspensionType::SUSPENSION_FOR_SYNC);
    });
    ArmAllThreadPolls();
}

void MutatorManager::RegisterMarkFlushThread(ThreadLocalData* tls)
{
    if (tls == nullptr) { return; }
    // A carrier registered during bootstrap may still need its native barrier state.
    if (tls == ThreadLocal::GetThreadLocalData()) { ThreadLocal::InitializeCleaner(); }
    if (tls->markFlushRegistered || tls->threadType == ThreadType::GC_THREAD) { return; }
    std::lock_guard<std::mutex> lock(markFlushThreadMutex);
    markFlushThreads.insert(tls);
    tls->markFlushRegistered = true;
}

void MutatorManager::UnregisterMarkFlushThread(ThreadLocalData* tls)
{
    if (tls == nullptr) { return; }
    std::lock_guard<std::mutex> lock(markFlushThreadMutex);
    markFlushThreads.erase(tls);
    tls->markFlushRegistered = false;
}

bool MutatorManager::TlsHasMarkFlushPending(ThreadLocalData* tls)
{
    HandshakeState* state = tls != nullptr && tls->mutator != nullptr
        ? &tls->mutator->GetHandshakeState() : nullptr;
    return state != nullptr && state->has_operation();
}

bool MutatorManager::AcknowledgeMarkFlushForCurrentThread()
{
    const bool pending = Handshake::Current().has_operation();
    ProcessSafepointIfRequested(ThreadLocal::GetThreadLocalData());
    return pending;
}

bool MutatorManager::WorldStoppedByCurrentThread() const
{
    return WorldStopped() &&
           worldStoppedOwner.load(std::memory_order_acquire) == ThreadLocal::GetThreadLocalData();
}

void MutatorManager::StopTheWorld()
{
    syncMutex.lock();
    // ZGC safepoint.cpp:341: suspend GC workers before locking the thread
    // list, since concurrent root workers can still be visiting that list.
    if (ZCollectedHeap::heap() != nullptr) {
        ZCollectedHeap::heap()->safepoint_synchronize_begin();
    }
    syncTriggered.store(true);

    AcquireMutatorManagementWLock();

    size_t mutatorCount = GetMutatorCount();
    if (UNLIKELY(mutatorCount == 0)) {
        worldStoppedOwner.store(ThreadLocal::GetThreadLocalData(), std::memory_order_relaxed);
        worldStopped.store(true, std::memory_order_release);
        return;
    }
    SetSuspensionMutatorCount(static_cast<uint32_t>(mutatorCount));
    DemandSuspensionForSync();
    WaitUntilAllMutatorStopped();

    worldStoppedOwner.store(ThreadLocal::GetThreadLocalData(), std::memory_order_relaxed);
    worldStopped.store(true, std::memory_order_release);
}

void MutatorManager::StartTheWorld() noexcept
{
    syncTriggered.store(false);
    worldStopped.store(false, std::memory_order_release);
    worldStoppedOwner.store(nullptr, std::memory_order_release);

    CancelSuspensionAfterSync();
    SetSuspensionMutatorCount(0);

    // wakeup all mutators which blocking on countOfMutatorsToStop futex.
#if defined(_WIN64) || defined(__APPLE__)
    WakeAllMutators();
#else
    (void)MapleRuntime::Futex(GetSyncFutexWord(), FUTEX_WAKE, INT_MAX);
#endif

    MutatorManagementWUnlock();

    if (ZCollectedHeap::heap() != nullptr) {
        ZCollectedHeap::heap()->safepoint_synchronize_end();
    }
    // Release syncMutex to allow other thread call STW.
    syncMutex.unlock();
}

void MutatorManager::StartLightSync()
{
#if defined(MRT_DEBUG) && (MRT_DEBUG == 1)
    bool saferegionEntered = false;
    if (!IsGcThread()) {
        Mutator* mutator = Mutator::GetMutator();
        if (mutator != nullptr) {
            saferegionEntered = mutator->EnterSaferegion(true);
        }
    }
#endif
    syncMutex.lock();
    syncTriggered.store(true);

    AcquireMutatorManagementWLock();

#if defined(MRT_DEBUG) && (MRT_DEBUG == 1)
    saferegionStateChanged = saferegionEntered;
#endif

    size_t mutatorCount = GetMutatorCount();
    if (UNLIKELY(mutatorCount == 0)) {
        worldStoppedOwner.store(ThreadLocal::GetThreadLocalData(), std::memory_order_relaxed);
        worldStopped.store(true, std::memory_order_release);
    } else {
        SetSuspensionMutatorCount(static_cast<uint32_t>(mutatorCount));
        DemandSuspensionForSync();
        WaitUntilAllMutatorStopped();
        worldStoppedOwner.store(ThreadLocal::GetThreadLocalData(), std::memory_order_relaxed);
        worldStopped.store(true, std::memory_order_release);
    }
}

void MutatorManager::StopLightSync() noexcept
{
#if defined(MRT_DEBUG) && (MRT_DEBUG == 1)
    bool shouldLeaveSaferegion = saferegionStateChanged;
#endif

    syncTriggered.store(false);
    worldStopped.store(false, std::memory_order_release);
    worldStoppedOwner.store(nullptr, std::memory_order_release);

    CancelSuspensionAfterSync();
    SetSuspensionMutatorCount(0);

    // wakeup all mutators which blocking on countOfMutatorsToStop futex.
#if defined(_WIN64) || defined(__APPLE__)
    WakeAllMutators();
#else
    (void)MapleRuntime::Futex(GetSyncFutexWord(), FUTEX_WAKE, INT_MAX);
#endif
    MutatorManagementWUnlock();
    // Release syncMutex to allow other thread call lsync.
    syncMutex.unlock();
#if defined(MRT_DEBUG) && (MRT_DEBUG == 1)
    // Restore saferegion state if the state is changed when mutator calls StartLightSync().
    if (!IsGcThread()) {
        Mutator* mutator = Mutator::GetMutator();
        if (mutator != nullptr && shouldLeaveSaferegion) {
            (void)mutator->LeaveSaferegion();
        }
    }
#endif
}

void MutatorManager::WaitUntilAllMutatorStopped()
{
    uint64_t beginTime = TimeUtil::MilliSeconds();
    std::list<Mutator*> unstoppedMutators;
    auto func = [&unstoppedMutators](Mutator& mutator) {
        if ((!mutator.InSaferegion())) {
            unstoppedMutators.emplace_back(&mutator);
        }
    };
    VisitAllMutators(func);

    size_t remainMutatorsSize = unstoppedMutators.size();
    if (remainMutatorsSize == 0) {
        return;
    }

    // Synchronize operation to ensure that all mutators complete phase transition
    // Use unstoppedMutators to avoid traversing the entire mutatorList
    int timeoutTimes = 0;
    while (true) {
        for (auto it = unstoppedMutators.begin(); it != unstoppedMutators.end();) {
            Mutator* mutator = *it;
            if (mutator->InSaferegion()) {
                // current it(mutator) is finished by GC
                it = unstoppedMutators.erase(it);
            } else {
                ++it; // skip current round & check it next round
            }
        }

        if (unstoppedMutators.size() == 0) {
            return;
        }

        if (UNLIKELY(TimeUtil::MilliSeconds() - beginTime >
            (((remainMutatorsSize / STW_TIMEOUTS_THREADS_BASE_COUNT) * STW_TIMEOUTS_BASE_MS) + STW_TIMEOUTS_BASE_MS))) {
            timeoutTimes++;
            beginTime = TimeUtil::MilliSeconds();
            DumpMutators(timeoutTimes);
        }

        (void)sched_yield();
    }
}



void MutatorManager::TransitionAllMutatorsToCpuProfile()
{
    bool worldStopped = WorldStopped();
    if (!worldStopped) {
        if (!AcquireMutatorManagementWLockForCpuProfile()) {
            return;
        }
    }
    VisitAllMutatorsExceptFinalizer([](Mutator& mutator) {
        if (mutator.GetCjthreadPtr() == MutatorManager::Instance().GetMainThreadHandle()) {
            PublishCpuProfileRequest(&mutator);
        }
    });
    if (!worldStopped) {
        MutatorManagementWUnlock();
    }
}

void MutatorManager::DumpMutators(uint32_t timeoutTimes)
{
    constexpr size_t bufferSize = 4096;
    char buf[bufferSize];
    int index = 0;
    size_t visitedCount = 0;
    size_t visitedSaferegion = 0;
    int firstNotStoppedTid = -1;
    index += sprintf_s(buf, sizeof(buf), "not stopped: ");
    CHECK_DETAIL(index != -1, "Dump mutators state failed");
    size_t mutatorCount = 0;
    VisitAllMutators([&](const Mutator& mut) {
        mutatorCount++;
#if defined(MRT_DEBUG) && (MRT_DEBUG == 1)
        mut.DumpMutator();
#endif
        if (!mut.InSaferegion()) {
            if (firstNotStoppedTid == -1) {
                firstNotStoppedTid = static_cast<int>(mut.GetTid());
            }
            int ret = sprintf_s(buf + index, sizeof(buf) - index, "%u ", mut.GetTid());
            CHECK_DETAIL(ret != -1, "Dump mutators state failed");
            index += ret;
        } else {
            ++visitedSaferegion;
        }
        ++visitedCount;
    });
    LOG(RTLOG_ERROR, "MutatorList size : %zu", mutatorCount);

    CHECK_DETAIL(sprintf_s(buf + index, sizeof(buf) - index, ", total: %u, visited: %zu/%zu",
                           GetSuspensionMutatorCount(), visitedSaferegion, visitedCount) != -1,
                 "Dump mutators state failed");
    CHECK_DETAIL(timeoutTimes <= MAX_TIMEOUT_TIMES, "Waiting mutators entering saferegion timeout status info:%s", buf);
    LOG(RTLOG_ERROR, "STW status info:%s", buf);
}


extern "C" void MRT_FlushGCInfo()
{
}

void MarkFlushOnEnterSaferegion()
{
    Handshake::Current().enter_safe();
}

void MarkFlushBeginLeaveSaferegion()
{
    Handshake::Current().leave_safe();
}

void MarkFlushEndLeaveSaferegion()
{
}

bool MarkFlushPendingForCurrentThread()
{
    return Handshake::Current().has_operation();
}

void RegisterCurrentMarkFlushThread()
{
    MutatorManager::Instance().RegisterMarkFlushThread(ThreadLocal::GetThreadLocalData());
}

#ifdef __APPLE__
extern "C" MRT_EXPORT void CJ_MRT_FlushGCInfo();
__asm__(".global _CJ_MRT_FlushGCInfo\n\t.set _CJ_MRT_FlushGCInfo, _MRT_FlushGCInfo");
#else
extern "C" MRT_EXPORT void CJ_MRT_FlushGCInfo() __attribute__((alias("MRT_FlushGCInfo")));
#endif
} // namespace MapleRuntime
