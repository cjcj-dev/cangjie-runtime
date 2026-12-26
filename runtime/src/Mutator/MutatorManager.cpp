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
#include "Loader/ElfUnloadQuiescence.h"
#include "StwDiagnostics.h"
#if defined(__linux__)
#include <dirent.h>
#include <dlfcn.h>
#include <sys/utsname.h>
#endif
#include "Heap/z/zAddress.inline.hpp"
#include "Heap/z/zRootsIterator.hpp"
#include "UnwindStack/StackFrameCursor.h"
#include "schedule.h"
#include <memory>
#include <vector>
#include "Loader/PackageInit.h"

namespace MapleRuntime {
#if defined(MRT_TESTABLE_INTERNALS) && defined(CJCJ_SELFHOST_ZGC_ALLOC)
static std::atomic<uint64_t> cjcjMutatorRequestAllCalls{0};
static std::atomic<uint64_t> cjcjMutatorCompactRunningCalls{0};

extern "C" MRT_EXPORT void MRT_TestResetZgcMutatorLeafCalls()
{
    cjcjMutatorRequestAllCalls.store(0, std::memory_order_relaxed);
    cjcjMutatorCompactRunningCalls.store(0, std::memory_order_relaxed);
}

extern "C" MRT_EXPORT uint64_t MRT_TestZgcMutatorRequestAllCalls()
{
    return cjcjMutatorRequestAllCalls.load(std::memory_order_relaxed);
}

extern "C" MRT_EXPORT uint64_t MRT_TestZgcMutatorCompactRunningCalls()
{
    return cjcjMutatorCompactRunningCalls.load(std::memory_order_relaxed);
}
#endif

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
    // Suspension can resume this mutator on a different carrier.
    UpdatePollValues(ThreadLocal::GetThreadLocalData());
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
    tlData->ClearReturnPoll();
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
    PackageInitTable::OwnerExit();
    // OwnerExit may enter a saferegion. Sample the binding afterwards.
    auto* tls = ThreadLocal::GetThreadLocalData();
    Mutator* mutator = tls->mutator;
    if (UNLIKELY(mutator == nullptr)) { mutator = ConcurrencyModel::GetMutator(); }
    CHECK_DETAIL(mutator != nullptr, "Mutator has not initialized or has been fini: %p", mutator);
    // threads.cpp:1089-1104 (Threads::remove): final publication and removal
    // must both complete before the exiting thread becomes safepoint-safe.
    const bool park = mutator->reusableCarrier;
    const bool republished = DetachMutator(*mutator, park, tls);
    (void)mutator->EnterSaferegion(false, &mutator->GetHandshakeState());
    mutator->ResetMutator();
#ifdef INTERPRETER_ENABLED
    if (park) { mutator->DestroyInterpreterPart(); }
#endif
    UnbindMutator(*mutator);
    if (mutator->GetCjthreadPtr() != nullptr) {
        if (park) {
            CacheCarrierMutator(mutator, republished);
        } else {
            ConcurrencyModel::SetMutator(nullptr);
            ThreadsSMRSupport::smr_delete(mutator);
        }
    }
}

void MutatorManager::DestroyMutator(Mutator* mutator)
{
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
// thread list, and the GC-detached transition form one removal transaction.
// The shared side excludes GC phase changes for the whole transaction.
// ThreadsSMRSupport serializes list publication independently, and each
// Mutator has one exit owner, so distinct identities can flush in parallel.
void MutatorManager::RemoveMutator(Mutator& mutator)
{
    DetachMutator(mutator, false, ThreadLocal::GetThreadLocalData());
}

bool MutatorManager::DetachMutator(Mutator& mutator, bool park, ThreadLocalData* tls)
{
    bool republished = false;
    Mutator* current = park ? &mutator : Mutator::GetMutator();
    tls = AcquireReader(tls, current);
    auto lifecycle = mutator.LockLifecycle();
    if (!mutator.IsGCDetached()) {
        // OpenJDK handshake.cpp:323-328 and zBarrierSet.cpp:270-272.
        // Lock acquisition can span a phase change on the final transition.
        if (current == &mutator) {
            StackWatermarkSet::on_safepoint(mutator);
            if (park && mutator.tlab()->TLABFree() != 0) {
                republished = PassAllocationTail(mutator);
            }
        } else {
            StackWatermarkSet::start_processing(mutator);
        }
        // javaThread.cpp:831: retire the TLAB while the collector can still
        // see its owner. The same phase lock covers local-region removal.
        mutator.RetireAllocationState();
        ZBarrierSet::barrier_set()->on_thread_detach(mutator.GetGCData());
        CHECK(mutator.GetGCData().storeBarrierBuffer->IsEmpty());
        if (park) {
            // Raw-data holds belong to the exiting logical task. Retire them
            // before the parked identity can be observed or reused.
            if (mutator.hasRawDataHolds) {
                for (auto& slot : mutator.rawDataSlots) { slot.store(0, std::memory_order_release); }
                mutator.rawDataOverflow.store(0, std::memory_order_release);
                mutator.hasRawDataHolds = false;
            }
        } else {
            ThreadsSMRSupport::remove_thread(&mutator);
        }
        mutator.SetGCDetached();
        if (park) { mutator.listActivity->fetch_and(~mutator.ListActivityBit(), std::memory_order_release); }
        mutator.parkedListed = park;
        if (park && mainThreadHandle.load(std::memory_order_relaxed) == mutator.GetCjthreadPtr()) {
            CJThreadHandle expected = mutator.GetCjthreadPtr();
            mainThreadHandle.compare_exchange_strong(expected, nullptr);
        }
    } else if (mutator.parkedListed) {
        // A parked logical thread was detached without removing its carrier.
        ThreadsSMRSupport::remove_thread(&mutator);
        mutator.parkedListed = false;
    }
    ReleaseReader(tls);
    return republished;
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
    ThreadsSMRSupport::add_thread(mutator, mutator->listActivity);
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

#ifndef CJCJ_SELFHOST_MUTATOR_SIG // inline over cjcj-runtime rt_api in MutatorManager.h
MutatorManager::ReaderSlot& MutatorManager::CarrierReaderSlot(ThreadLocalData* tls)
{
    // Mix the address bits above page alignment so similarly placed TLS blocks
    // on different pthread stacks usually acquire independent reader slots.
    const auto address = reinterpret_cast<uintptr_t>(tls);
    return readerSlots[((address >> 6) ^ (address >> 12) ^ (address >> 22)) % ReaderSlots];
}

bool MutatorManager::ManagementReadersActive() const
{
    if (overflowReaders.load() != 0) { return true; }
    for (const ReaderSlot& slot : readerSlots) {
        if (slot.owner.load() != nullptr) { return true; }
    }
    return false;
}
#endif // !CJCJ_SELFHOST_MUTATOR_SIG

bool MutatorManager::TryAcquireMutatorManagementWLock()
{
    std::unique_lock<std::mutex> lock(managementMutex, std::try_to_lock);
    if (!lock || managementWriter) { return false; }
    managementWriterGate.store(true);
    if (ManagementReadersActive()) {
        if (mgmtWritersWaiting == 0) {
            managementWriterGate.store(false);
            managementChanged.notify_all();
        }
        return false;
    }
    managementWriter = true;
    return true;
}

ThreadLocalData* MutatorManager::AcquireReader(ThreadLocalData* tls, Mutator* current)
{
    if (LIKELY(TryAcquireReader(tls))) { return tls; }
    if (current != nullptr) {
        AcquireMutatorManagementRLockForMutator(*current);
    } else {
        MutatorManagementRLock();
    }
    // The cooperative slow path can process requests and change carriers.
    return ThreadLocal::GetThreadLocalData();
}

bool MutatorManager::TryAcquireMutatorManagementRLock()
{
    return TryAcquireReader(ThreadLocal::GetThreadLocalData());
}

bool MutatorManager::TryAcquireReader(ThreadLocalData* tls)
{
    if (tls->managementReadDepth != 0) {
        CHECK(tls->managementReadDepth != UINT16_MAX);
        ++tls->managementReadDepth;
        return true;
    }
    if (managementWriterGate.load(std::memory_order_acquire)) { return false; }
    return TryPublishReader(CarrierReaderSlot(tls), tls);
}

bool MutatorManager::TryPublishReader(ReaderSlot& slot, ThreadLocalData* tls)
{
    ThreadLocalData* empty = nullptr;
    const bool claimedSlot = slot.owner.compare_exchange_strong(empty, tls);
    if (!claimedSlot) { overflowReaders.fetch_add(1); }
    // The writer publishes its gate before scanning the reader publications.
    if (!managementWriterGate.load()) {
        tls->managementReadDepth = 1;
        return true;
    }
    ReleaseReaderPublication(slot, claimedSlot);
    return false;
}

void MutatorManager::MutatorManagementRLock()
{
    if (TryAcquireMutatorManagementRLock()) { return; }
    std::unique_lock<std::mutex> lock(managementMutex);
    managementChanged.wait(lock, [&] { return !managementWriterGate.load(); });
    // Gate transitions take managementMutex.
    CHECK(TryAcquireMutatorManagementRLock());
}

void MutatorManager::MutatorManagementRUnlock()
{
    ReleaseReader(ThreadLocal::GetThreadLocalData());
}

void MutatorManager::ReleaseReader(ThreadLocalData* tls)
{
    auto& slot = CarrierReaderSlot(tls);
    CHECK(tls->managementReadDepth != 0);
    if (--tls->managementReadDepth == 0) {
        ReleaseReaderPublication(slot, slot.owner.load(std::memory_order_relaxed) == tls);
    }
}

void MutatorManager::ReleaseReaderPublication(ReaderSlot& slot, bool claimedSlot)
{
    if (claimedSlot) {
        slot.owner.store(nullptr);
    } else {
        const size_t previous = overflowReaders.fetch_sub(1);
        CHECK(previous != 0);
    }
    if (managementWriterGate.load()) {
        std::lock_guard<std::mutex> lock(managementMutex);
        managementChanged.notify_all();
    }
}

void MutatorManager::MutatorManagementWUnlock()
{
    std::lock_guard<std::mutex> lock(managementMutex);
    CHECK(managementWriter);
    managementWriter = false;
    if (mgmtWritersWaiting == 0) { managementWriterGate.store(false); }
    managementChanged.notify_all();
}

void MutatorManager::AnnounceMgmtWriterPending()
{
    std::lock_guard<std::mutex> lock(managementMutex);
    ++mgmtWritersWaiting;
    managementWriterGate.store(true);
}

void MutatorManager::WithdrawMgmtWriterPending()
{
    std::lock_guard<std::mutex> lock(managementMutex);
    if (--mgmtWritersWaiting == 0 && !managementWriter) {
        managementWriterGate.store(false);
        managementChanged.notify_all();
    }
}

void MutatorManager::WaitForManagementWriter(bool watchdog)
{
    std::unique_lock<std::mutex> lock(managementMutex);
    ++mgmtWritersWaiting;
    managementWriterGate.store(true);
    auto available = [&] {
        return !managementWriter && !ManagementReadersActive();
    };
    if (!available()) {
        if (watchdog) {
            using Clock = std::chrono::steady_clock;
            const auto now = Clock::now();
            const auto limit = std::chrono::duration_cast<std::chrono::seconds>(Clock::time_point::max() - now);
            const auto seconds = std::min<uint64_t>(GetWaitLockTimeoutSec(), limit.count());
            if (!managementChanged.wait_until(lock, now + std::chrono::seconds(seconds), available)) {
                LOG(RTLOG_FATAL, "Wait mutator list lock timeout");
            }
        } else {
            managementChanged.wait(lock, available);
        }
    }
    --mgmtWritersWaiting;
    managementWriter = true;
}

void MutatorManager::MutatorManagementWLock()
{
    WaitForManagementWriter(false);
}

void MutatorManager::AcquireMutatorManagementWLock()
{
    WaitForManagementWriter(true);
}

// ThreadsListHandle protects every callback without holding registration locks.
void MutatorManager::VisitAllMutators(MutatorVisitor func)
{
    ThreadsListHandle threads;
    threads.list()->visit_active([&](Mutator& thread) {
        auto lock = thread.LockLifecycle();
        if (!thread.IsGCDetached()) { func(thread); }
    });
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

void MutatorManager::VisitStoreBarrierBuffers(const std::function<void(volatile zpointer*)>& visitor)
{
    DCHECK(WorldStopped());
    ThreadGCData::VisitOwners([&](ThreadGCData& data, Mutator*, ThreadLocalData*) {
        StoreBarrierBuffer* buf = data.storeBarrierBuffer;
        for (size_t i = buf->Current(); i < kStoreBarrierBufferLength; ++i) {
            visitor(buf->buffer[i].p);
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
    // StopTheWorld publishes syncTriggered before taking this mutex in
    // ArmAllThreadPolls. A carrier that missed the sweep sees the request here.
    if (GlobalPoll()) { ArmThreadPoll(tls); }
}

void MutatorManager::UnregisterMarkFlushThread(ThreadLocalData* tls)
{
    if (tls == nullptr) { return; }
    std::lock_guard<std::mutex> lock(markFlushThreadMutex);
    markFlushThreads.erase(tls);
    tls->markFlushRegistered = false;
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

    (void)SuspendAndWaitForMutators();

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

    (void)SuspendAndWaitForMutators();
    worldStoppedOwner.store(ThreadLocal::GetThreadLocalData(), std::memory_order_relaxed);
    worldStopped.store(true, std::memory_order_release);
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

bool MutatorManager::SuspendAndWaitForMutators()
{
    // HotSpot safepoint.cpp:202-275,346-376: under the exclusive thread-list
    // lock, walk the ThreadsList once, arm every active mutator, and compact
    // running mutators in place without heap-allocating std::list nodes.
    constexpr size_t kInlineMutators = 64;
    Mutator* inlineBuf[kInlineMutators];
    std::vector<Mutator*> overflowBuf;
    size_t count = 0;

    ThreadsListHandle threads;
    threads.list()->visit_active([&](Mutator& thread) {
        auto lock = thread.LockLifecycle();
        if (thread.IsGCDetached()) { return; }
        if (LIKELY(count < kInlineMutators)) {
            inlineBuf[count++] = &thread;
        } else {
            if (overflowBuf.empty()) {
                overflowBuf.reserve(kInlineMutators * 2);
                overflowBuf.insert(overflowBuf.end(), inlineBuf, inlineBuf + kInlineMutators);
            }
            overflowBuf.push_back(&thread);
            ++count;
        }
    });

    if (UNLIKELY(count == 0)) {
        return false;
    }

    Mutator** active = overflowBuf.empty() ? inlineBuf : overflowBuf.data();
    SetSuspensionMutatorCount(static_cast<uint32_t>(count));
#if defined(CJCJ_SELFHOST_ZGC_ALLOC)
    #if defined(MRT_TESTABLE_INTERNALS)
    cjcjMutatorRequestAllCalls.fetch_add(1, std::memory_order_relaxed);
    #endif
    CJCJ_ZMutatorRequestAll(active, count, Mutator::SuspensionFlagOffset(),
                            Mutator::SuspensionType::SUSPENSION_FOR_SYNC);
#else
    for (size_t i = 0; i < count; ++i) {
        active[i]->SetSuspensionFlag(Mutator::SuspensionType::SUSPENSION_FOR_SYNC);
    }
#endif
    ArmAllThreadPolls();

#if defined(CJCJ_SELFHOST_ZGC_ALLOC)
    #if defined(MRT_TESTABLE_INTERNALS)
    cjcjMutatorCompactRunningCalls.fetch_add(1, std::memory_order_relaxed);
    #endif
    const size_t remaining = CJCJ_ZMutatorCompactRunning(active, count, Mutator::SaferegionStateOffset(),
                                                         Mutator::SaferegionState::SAFE_REGION_FALSE);
#else
    size_t remaining = 0;
    for (size_t i = 0; i < count; ++i) {
        if (!active[i]->InSaferegion()) {
            active[remaining++] = active[i];
        }
    }
#endif
    if (remaining != 0) {
        WaitUntilMutatorsStopped(active, remaining);
    }
    return true;
}

void MutatorManager::WaitUntilMutatorsStopped(Mutator** unstopped, size_t remaining)
{
    // HotSpot safepoint.cpp:181-189,230-275 & handshake.cpp:109-187:
    // compact remaining running mutators in place, spin briefly on multi-core
    // hosts so active mutators hit polls without paying a syscall per check,
    // then sleep 10us (first 1ms) / 1ms to avoid starving targets.
    const size_t initialRemaining = remaining;
    const uint64_t timeoutMs =
        (((initialRemaining / STW_TIMEOUTS_THREADS_BASE_COUNT) * STW_TIMEOUTS_BASE_MS) + STW_TIMEOUTS_BASE_MS);
    static const uint64_t spinLimitNs =
        static_cast<uint64_t>(std::min(100U, 5U * (std::max(1U, std::thread::hardware_concurrency()) - 1U))) * 1000ULL;
    constexpr uint64_t kShortBackoffLimitNs = 1000000ULL;

    const uint64_t startNs = TimeUtil::NanoSeconds();
    uint64_t lastProgressNs = startNs;
    uint64_t timeoutStartMs = startNs / 1000000ULL;
    int timeoutTimes = 0;
    uint32_t spinChecks = 0;
    bool inBackoff = (spinLimitNs == 0);

    while (true) {
#if defined(CJCJ_SELFHOST_ZGC_ALLOC)
        #if defined(MRT_TESTABLE_INTERNALS)
        cjcjMutatorCompactRunningCalls.fetch_add(1, std::memory_order_relaxed);
        #endif
        const size_t nextRemaining = CJCJ_ZMutatorCompactRunning(unstopped, remaining, Mutator::SaferegionStateOffset(),
                                                                 Mutator::SaferegionState::SAFE_REGION_FALSE);
#else
        size_t nextRemaining = 0;
        for (size_t i = 0; i < remaining; ++i) {
            Mutator* mutator = unstopped[i];
            if (!mutator->InSaferegion()) {
                unstopped[nextRemaining++] = mutator;
            }
        }
#endif
        if (nextRemaining == 0) {
            return;
        }
        if (nextRemaining != remaining) {
            remaining = nextRemaining;
            lastProgressNs = TimeUtil::NanoSeconds();
            spinChecks = 0;
            inBackoff = (spinLimitNs == 0);
            continue;
        }
        if (!inBackoff) {
            if ((++spinChecks & 63U) != 0) {
#if defined(__x86_64__) || defined(__i386__)
                __builtin_ia32_pause();
#elif defined(__aarch64__)
                __asm__ volatile("yield" ::: "memory");
#endif
                continue;
            }
            const uint64_t nowNs = TimeUtil::NanoSeconds();
            if (nowNs - lastProgressNs < spinLimitNs) {
#if defined(__x86_64__) || defined(__i386__)
                __builtin_ia32_pause();
#elif defined(__aarch64__)
                __asm__ volatile("yield" ::: "memory");
#endif
                continue;
            }
            inBackoff = true;
        }
        const uint64_t nowNs = TimeUtil::NanoSeconds();
        const uint64_t nowMs = nowNs / 1000000ULL;
        if (UNLIKELY(nowMs - timeoutStartMs > timeoutMs)) {
            timeoutTimes++;
            timeoutStartMs = nowMs;
            DumpMutators(timeoutTimes);
        }
        if (nowNs - startNs < kShortBackoffLimitNs) {
            std::this_thread::sleep_for(std::chrono::microseconds(10));
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
}

void MutatorManager::WaitUntilAllMutatorStopped()
{
    constexpr size_t kInlineMutators = 64;
    Mutator* inlineBuf[kInlineMutators];
    std::vector<Mutator*> overflowBuf;
    size_t remaining = 0;
    VisitAllMutators([&](Mutator& mutator) {
        if (mutator.InSaferegion()) { return; }
        if (LIKELY(remaining < kInlineMutators)) {
            inlineBuf[remaining++] = &mutator;
        } else {
            if (overflowBuf.empty()) {
                overflowBuf.reserve(kInlineMutators * 2);
                overflowBuf.insert(overflowBuf.end(), inlineBuf, inlineBuf + kInlineMutators);
            }
            overflowBuf.push_back(&mutator);
            ++remaining;
        }
    });
    if (remaining == 0) {
        return;
    }
    Mutator** unstopped = overflowBuf.empty() ? inlineBuf : overflowBuf.data();
    WaitUntilMutatorsStopped(unstopped, remaining);
}



void MutatorManager::SampleMainThread()
{
    class SampleStack final : public HandshakeClosure {
    public:
        explicit SampleStack(uint64_t incarnation) : HandshakeClosure("CPU profile"), incarnation(incarnation) {}
        void do_thread(Mutator* thread) override
        {
            if (thread->Incarnation() == incarnation) { thread->SampleStackForCpuProfile(); }
        }
    private:
        const uint64_t incarnation;
    };

    const CJThreadHandle main = GetMainThreadHandle();
    if (main == nullptr) { return; }
    Mutator* finalizer = Heap::GetHeap().GetFinalizerProcessor().GetMutator();
    ThreadsListHandle threads;
    for (size_t i = 0; i < threads.length(); ++i) {
        Mutator* thread = threads.thread_at(i);
        const uint64_t generation = thread->Incarnation();
        if (thread != finalizer && !thread->IsGCDetached() && thread->GetCjthreadPtr() == main &&
            GetMainThreadHandle() == main) {
            SampleStack sample(generation);
            Handshake::execute(&sample, thread);
            return;
        }
    }
}

#if defined(__linux__)
namespace {
// "pc=0x...(cjc+0x1234 symbol managed)": module-relative offsets let the CI
// artifact be symbolized offline, including stripped and managed code.
void DescribeCodeAddress(const char* label, uintptr_t pc, char* out, size_t len)
{
    const bool managed = pc != 0 && ElfUnloadQuiescence::IsManagedAddress(pc);
    Dl_info info;
    if (pc != 0 && dladdr(reinterpret_cast<void*>(pc), &info) != 0 && info.dli_fname != nullptr) {
        const char* base = strrchr(info.dli_fname, '/');
        base = base == nullptr ? info.dli_fname : base + 1;
        (void)snprintf(out, len, "%s=%#lx(%s+%#lx%s%s%s)", label, static_cast<unsigned long>(pc), base,
                       static_cast<unsigned long>(pc - reinterpret_cast<uintptr_t>(info.dli_fbase)),
                       info.dli_sname != nullptr ? " " : "", info.dli_sname != nullptr ? info.dli_sname : "",
                       managed ? " managed" : "");
    } else {
        (void)snprintf(out, len, "%s=%#lx(?%s)", label, static_cast<unsigned long>(pc), managed ? " managed" : "");
    }
}

void LogTaskTelemetry(uint32_t timeoutTimes, long tid, const char* role)
{
    char line[1536];
    (void)StwDiag::FormatTaskLine(tid, line, sizeof(line));
    LOG(RTLOG_ERROR, "STW diag[%u] %s %s", timeoutTimes, role, line);
    StwDiag::PcSample sample = StwDiag::SamplePc(static_cast<pid_t>(tid));
    if (!sample.valid) {
        LOG(RTLOG_ERROR, "STW diag[%u] %s tid %ld: no register sample (signal masked or uninterruptible wait)",
            timeoutTimes, role, tid);
        return;
    }
    char pc[256];
    char lr[256];
    DescribeCodeAddress("pc", sample.pc, pc, sizeof(pc));
    DescribeCodeAddress("lr", sample.lr, lr, sizeof(lr));
    LOG(RTLOG_ERROR, "STW diag[%u] %s tid %ld: %s %s sp=%#lx fp=%#lx", timeoutTimes, role, tid, pc, lr,
        static_cast<unsigned long>(sample.sp), static_cast<unsigned long>(sample.fp));
    for (int i = 0; i < sample.frameCount; ++i) {
        char frame[256];
        DescribeCodeAddress("ret", sample.frames[i], frame, sizeof(frame));
        LOG(RTLOG_ERROR, "STW diag[%u] %s tid %ld: #%d %s", timeoutTimes, role, tid, i, frame);
    }
}

// One-time environment facts that decide heap backing and scheduling.
void LogStwEnvironment()
{
    struct utsname uts;
    if (uname(&uts) != 0) {
        (void)memset(&uts, 0, sizeof(uts));
    }
    char thp[128] = "?";
    char shmemThp[128] = "?";
    auto readSmall = [](const char* path, char* buf, size_t len) {
        FILE* file = fopen(path, "re");
        if (file == nullptr) { return; }
        size_t got = fread(buf, 1, len - 1, file);
        buf[got] = '\0';
        if (got > 0 && buf[got - 1] == '\n') { buf[got - 1] = '\0'; }
        (void)fclose(file);
    };
    readSmall("/sys/kernel/mm/transparent_hugepage/enabled", thp, sizeof(thp));
    readSmall("/sys/kernel/mm/transparent_hugepage/shmem_enabled", shmemThp, sizeof(shmemThp));
    // memfd heap backing shows up as a memfd mapping; anon backing does not.
    size_t memfdMaps = 0;
    FILE* maps = fopen("/proc/self/maps", "re");
    if (maps != nullptr) {
        char mapLine[512];
        while (fgets(mapLine, sizeof(mapLine), maps) != nullptr) {
            if (strstr(mapLine, "/memfd:") != nullptr) { ++memfdMaps; }
        }
        (void)fclose(maps);
    }
    const char* backing = GetRuntimeConfigValue("cjHeapBacking");
    LOG(RTLOG_ERROR,
        "STW diag env: kernel %s %s cpus %ld page %ld thp [%s] shmem_thp [%s] cjHeapBacking %s memfd_maps %zu",
        uts.release, uts.machine, sysconf(_SC_NPROCESSORS_ONLN), sysconf(_SC_PAGESIZE), thp, shmemThp,
        backing == nullptr ? "(unset)" : backing, memfdMaps);
}
} // namespace
#endif

// Called only after WaitUntilAllMutatorStopped timed out. Every lock here is
// try-locked: if the dump itself blocked, the fatal check would never fire.
void MutatorManager::DumpStwThreadDiagnostics(uint32_t timeoutTimes, const Mutator* const* unstopped, size_t count)
{
#if defined(__linux__)
    static bool environmentLogged = false;
    if (!environmentLogged) {
        environmentLogged = true;
        LogStwEnvironment();
    }
    const long waiterTid = static_cast<long>(syscall(SYS_gettid));
    LOG(RTLOG_ERROR, "STW diag[%u] waiter tid %ld globalPoll %d", timeoutTimes,
        waiterTid, static_cast<int>(GlobalPoll()));
    for (size_t i = 0; i < count; ++i) {
        const Mutator* mutator = unstopped[i];
        char state[512];
        (void)mutator->FormatStwState(state, sizeof(state));
        LOG(RTLOG_ERROR, "STW diag[%u] unstopped %s", timeoutTimes, state);

        // Which carrier currently runs this mutator, and is its poll armed?
        long carrierTid = 0;
        bool locked = markFlushThreadMutex.try_lock();
        if (!locked) {
            LOG(RTLOG_ERROR, "STW diag[%u] mutator %p: markFlushThreadMutex busy, carrier unknown", timeoutTimes,
                mutator);
        } else {
            bool found = false;
            for (ThreadLocalData* tls : markFlushThreads) {
                if (tls == nullptr || tls->mutator != mutator) { continue; }
                found = true;
                carrierTid = static_cast<long>(tls->tid);
                const uintptr_t poll = tls->GetPollWord();
                LOG(RTLOG_ERROR,
                    "STW diag[%u] mutator %p: carrier tls %p tid %ld pollWord %#lx armed %d threadType %d",
                    timeoutTimes, mutator, tls, carrierTid, static_cast<unsigned long>(poll),
                    static_cast<int>((poll & ThreadLocalData::PollBit) != 0), static_cast<int>(tls->threadType));
            }
            markFlushThreadMutex.unlock();
            if (!found) {
                LOG(RTLOG_ERROR,
                    "STW diag[%u] mutator %p: no poll-registered carrier runs it (its poll word cannot be armed)",
                    timeoutTimes, mutator);
            }
        }
        const long mutatorTid = static_cast<long>(mutator->GetTid());
        LogTaskTelemetry(timeoutTimes, mutatorTid, "mutator-tid");
        if (carrierTid != 0 && carrierTid != mutatorTid) {
            LogTaskTelemetry(timeoutTimes, carrierTid, "carrier-tid");
        }
    }
    // Every thread of the process, so a lock holder outside the mutator list
    // (LLVM worker, GC worker, cjthread processor) is visible too.
    DIR* dir = opendir("/proc/self/task");
    if (dir != nullptr) {
        constexpr int maxTasks = 128;
        constexpr int maxRunningSamples = 4;
        int listed = 0;
        int runningSampled = 0;
        for (struct dirent* entry = readdir(dir); entry != nullptr && listed < maxTasks; entry = readdir(dir)) {
            if (entry->d_name[0] < '0' || entry->d_name[0] > '9') { continue; }
            const long tid = strtol(entry->d_name, nullptr, 10);
            char comm[64];
            if (StwDiag::ReadTaskFile(tid, "comm", comm, sizeof(comm)) < 0) { (void)strcpy(comm, "?"); }
            char line[1536];
            (void)StwDiag::FormatTaskLine(tid, line, sizeof(line));
            LOG(RTLOG_ERROR, "STW diag[%u] task comm=%s %s", timeoutTimes, comm, line);
            if (tid != waiterTid && runningSampled < maxRunningSamples && strstr(line, "state=R ") != nullptr) {
                LogTaskTelemetry(timeoutTimes, tid, "running-task");
                ++runningSampled;
            }
            ++listed;
        }
        (void)closedir(dir);
    }
#else
    (void)timeoutTimes;
    for (size_t i = 0; i < count; ++i) {
        char state[512];
        (void)unstopped[i]->FormatStwState(state, sizeof(state));
        LOG(RTLOG_ERROR, "STW diag[%u] unstopped %s", timeoutTimes, state);
    }
#endif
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
    constexpr size_t maxDiagnosed = 8;
    const Mutator* unstopped[maxDiagnosed] = {};
    size_t unstoppedCount = 0;
    VisitAllMutators([&](const Mutator& mut) {
        mutatorCount++;
#if defined(MRT_DEBUG) && (MRT_DEBUG == 1)
        mut.DumpMutator();
#endif
        if (!mut.InSaferegion()) {
            if (unstoppedCount < maxDiagnosed) { unstopped[unstoppedCount++] = &mut; }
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
    DumpStwThreadDiagnostics(timeoutTimes, unstopped, unstoppedCount);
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
    auto* tls = ThreadLocal::GetThreadLocalData();
    if (tls->tid == 0) {
        tls->tid = static_cast<uint32_t>(GetTid());
    }
    if (!tls->markFlushRegistered || !tls->cleanerRegistered) {
        MutatorManager::Instance().RegisterMarkFlushThread(tls);
    }
}

#ifdef __APPLE__
extern "C" MRT_EXPORT void CJ_MRT_FlushGCInfo();
__asm__(".global _CJ_MRT_FlushGCInfo\n\t.set _CJ_MRT_FlushGCInfo, _MRT_FlushGCInfo");
#else
extern "C" MRT_EXPORT void CJ_MRT_FlushGCInfo() __attribute__((alias("MRT_FlushGCInfo")));
#endif
} // namespace MapleRuntime
