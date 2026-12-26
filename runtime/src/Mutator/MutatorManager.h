// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#ifndef MRT_MUTATOR_MANAGER_H
#define MRT_MUTATOR_MANAGER_H

#include <bitset>
#include <condition_variable>
#include <list>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "Base/AtomicSpinLock.h"
#include "Base/GcLog.h"
#include "Heap/z/zStat.hpp"
#include "Base/Globals.h"
#include "Base/Panic.h"
#include "Base/RwLock.h"
#include "Common/PageAllocator.h"
#include "Heap/z/zAddress.hpp"
#include "Mutator.h"
#include "VMOperation.h"
#include "ThreadLocal.h"
#include "schedule.h"

namespace MapleRuntime {
const uint64_t WAIT_LOCK_TIMEOUT = 240;   // seconds (default; was 30). Aligned with the
                                          // stop-the-world base timeout (STW_TIMEOUTS_BASE_MS)
                                          // so the mutator-list write lock is not more aggressive
                                          // than STW under heavy CPU contention. Override via env
                                          // cjMutatorLockTimeout (seconds).
const uint32_t MAX_TIMEOUT_TIMES = 1;
const int STW_TIMEOUTS_THREADS_BASE_COUNT = 100;
// STW wait base timeout in milliseconds, for every 100 threads, the time is increased by 240000ms.
const int STW_TIMEOUTS_BASE_MS = 240000;
const uint32_t LOCK_OWNER_NONE = 0;
const uint32_t LOCK_OWNER_GC = LOCK_OWNER_NONE + 1;
const uint32_t LOCK_OWNER_MUTATOR = LOCK_OWNER_GC + 1;

bool IsRuntimeThread();
bool IsGcThread();
extern "C" void HandleSafepoint(ThreadLocalData* tlData);
#if defined (__arm__)
extern "C" void HandleSafepointForArm(ThreadLocalData* tlData);
#endif

using MutatorVisitor = std::function<void(Mutator&)>;

class MutatorManager {
    friend class MutatorManagerTest;
    friend class ZMark;
public:
    MutatorManager() = default;
    MutatorManager(const MutatorManager&) = delete;
    MutatorManager(MutatorManager&&) = delete;
    MutatorManager& operator=(const MutatorManager&) = delete;
    MutatorManager& operator=(MutatorManager&&) = delete;

    static MutatorManager& Instance() noexcept;
    // Scheduler-owned construction; an empty carrier gets a new logical
    // identity before first execution or foreign re-entry after logical exit.
    static void ConstructMutator(void* carrier);

    void Fini() {}

    // Get the mutator list instance
    size_t GetMutatorCount()
    {
        size_t count = 0;
        auto func = [&count](Mutator&) { count++; };
        VisitAllMutators(func);
        return count;
    }

    void GetAllMutators(std::vector<Mutator*>& mutators)
    {
        auto func = [&mutators](Mutator& mutator) { mutators.emplace_back(&mutator); };
        VisitAllMutators(func);
    }

    bool TryAcquireMutatorManagementWLock();
    bool TryAcquireMutatorManagementRLock();
    void AnnounceMgmtWriterPending();
    void WithdrawMgmtWriterPending();
    void AcquireMutatorManagementWLock();
    // mutex.cpp:87-113 for the read side: a registered mutator that is not
    // safepoint-safe waits for the management lock inside its saferegion,
    // since StopTheWorld holds the write side for the whole pause.
    void AcquireMutatorManagementRLockForMutator(Mutator& mutator);
    // threads.cpp:1089-1114: single removal transaction (detach publication,
    // list removal, GC-detached transition) in the pause-exclusive section.
    void RemoveMutator(Mutator& mutator);


    static void VisitMuatorHelper(void* argPtr, void* handle)
    {
        Mutator* mutator = reinterpret_cast<Mutator*>(argPtr);
        if (mutator != nullptr) {
            (*reinterpret_cast<MutatorVisitor*>(handle))(*mutator);
        }
    }

    // Visit all mutators, hold mutatorListLock firstly
    void VisitAllMutators(MutatorVisitor func);
    void VisitAllMutatorsExceptFinalizer(MutatorVisitor func);
    // Waiting driver/finalizer threads service the same M4 operation queue.
    bool MarkFlushHandshakeActive() const { return Handshake::Current().has_operation(); }
    bool AcknowledgeMarkFlushForCurrentThread();
    void VisitMarkingThreads(const std::function<void(const ThreadGCData*)>& visitor);
    void VisitStoreBarrierBuffers(const std::function<void(volatile zpointer*)>& visitor);
    void RegisterMarkFlushThread(ThreadLocalData* tls);
    void UnregisterMarkFlushThread(ThreadLocalData* tls);

    // Some functions about stw
    void StopTheWorld();
    void StartTheWorld() noexcept;
    void StartLightSync();
    void StopLightSync() noexcept;
    void WaitUntilAllMutatorStopped();
    void DumpMutators(uint32_t timeoutTimes);
    void DumpStwThreadDiagnostics(uint32_t timeoutTimes, const Mutator* const* unstopped, size_t count);
    void DemandSuspensionForSync();

    void CancelSuspensionAfterSync()
    {
        VisitAllMutators([](Mutator& mutator) {
            mutator.ClearSuspensionFlag(Mutator::SuspensionType::SUSPENSION_FOR_SYNC);
        });
    }

    void TriggerMutatorSuspension(Mutator& mutator) const
    {
        mutator.SetSafepointActive(true);
    }

    void RemoveMutatorSuspensionTrigger(Mutator& mutator) const
    {
        mutator.ClearSuspensionFlag(Mutator::SuspensionType::SUSPENSION_FOR_SYNC);
    }

    void BindMutator(Mutator& mutator) const;
    void UnbindMutator(Mutator& mutator) const;

    // Create and initialize the local mutator, then register to mutatorlist.
    Mutator* CreateMutator();

    // Delete the thread-local mutator and unregister from mutatorlist before a mutator exit
    void TransitMutatorToExit();

    void DestroyMutator(Mutator* mutator);

    Mutator* CreateRuntimeMutator(ThreadType threadType) __attribute__((noinline));
    void DestroyRuntimeMutator(ThreadType threadType);

    bool WorldStopped() const { return worldStopped.load(std::memory_order_acquire); }
    bool WorldStoppedByCurrentThread() const;

    bool SyncTriggered() const { return syncTriggered.load(); }

    void SyncMutexLock() { syncMutex.lock(); }

    void SyncMutexUnlock() noexcept { syncMutex.unlock(); }

    static bool ConcurrentStackScanEnabled();

    void SampleMainThread();


    __attribute__((always_inline)) inline int* GetSyncFutexWord()
    {
        return reinterpret_cast<int*>(&suspensionMutatorCount);
    }

    __attribute__((always_inline)) inline int GetSyncFutexWordValue() const
    {
        return GetSuspensionMutatorCount();
    }

    __attribute__((always_inline)) inline uint32_t GetSuspensionMutatorCount() const
    {
        return suspensionMutatorCount.load(std::memory_order_acquire);
    }

    __attribute__((always_inline)) inline void SetSuspensionMutatorCount(uint32_t total)
    {
        suspensionMutatorCount.store(total, std::memory_order_release);
    }

#if defined(_WIN64) || defined (__APPLE__)
    __attribute__((always_inline)) inline void MutatorWait()
    {
        std::unique_lock<std::mutex> mutatorsToStopLck(mutatorSuspensionMtx);
        mutatorSuspensionCV.wait(mutatorsToStopLck, [this]() {
            return GetSuspensionMutatorCount() == 0;
        });
    }

    __attribute__((always_inline)) inline void WakeAllMutators()
    {
        std::unique_lock<std::mutex> mutatorsToStopLck(mutatorSuspensionMtx);
        mutatorSuspensionCV.notify_all();
    }
#endif


    void MutatorManagementRLock();
    void MutatorManagementRUnlock();
    void MutatorManagementWLock();
    void MutatorManagementWUnlock();

    bool HasNativeMutator();

    void SetMainThreadHandle(CJThreadHandle handle) { mainThreadHandle = handle; }

    CJThreadHandle GetMainThreadHandle() { return mainThreadHandle; }

    template<typename Fn>
    void ForEachMarkFlushTls(Fn&& fn)
    {
        std::lock_guard<std::mutex> lock(markFlushThreadMutex);
        for (auto* tls : markFlushThreads) {
            if (tls != nullptr) {
                fn(tls);
            }
        }
    }

    private:

    static void CacheCarrierMutator(Mutator* mutator, bool republished = false);
    static bool PassAllocationTail(Mutator& donor);
    bool SuspendAndWaitForMutators();
    void WaitUntilMutatorsStopped(Mutator** unstopped, size_t remaining);
    bool DetachMutator(Mutator& mutator, bool park, ThreadLocalData* tls);
    bool TryAcquireReader(ThreadLocalData* tls);
    ThreadLocalData* AcquireReader(ThreadLocalData* tls, Mutator* current);
    void ReleaseReader(ThreadLocalData* tls);
    void WaitForManagementWriter(bool watchdog);
    std::mutex managementMutex;
    std::condition_variable managementChanged;
    // Each active carrier claims a private cache line. Collisions share the overflow count.
    // Nested admissions reuse the outer publication.
    struct alignas(64) ReaderSlot { std::atomic<ThreadLocalData*> owner{nullptr}; };
    static constexpr size_t ReaderSlots = 128;
    ReaderSlot readerSlots[ReaderSlots];
    std::atomic<size_t> overflowReaders{0};
    alignas(64) std::atomic<bool> managementWriterGate{false};
#ifdef CJCJ_SELFHOST_MUTATOR_SIG
    static_assert((ReaderSlots & (ReaderSlots - 1)) == 0, "the slot index is masked");
    __attribute__((always_inline)) ReaderSlot& CarrierReaderSlot(ThreadLocalData* tls)
    {
        return readerSlots[_CN6rt_api15rtMgrReaderSlotHmm(CjFieldAddr(tls), ReaderSlots - 1)];
    }
#else
    ReaderSlot& CarrierReaderSlot(ThreadLocalData* tls);
#endif
    bool TryPublishReader(ReaderSlot& slot, ThreadLocalData* tls);
    void ReleaseReaderPublication(ReaderSlot& slot, bool claimedSlot);
#ifdef CJCJ_SELFHOST_MUTATOR_SIG
    __attribute__((always_inline)) bool ManagementReadersActive() const
    {
        static_assert(sizeof(ReaderSlot::owner) == 8 && sizeof(overflowReaders) == 8, "64-bit reader words");
        return _CN6rt_api18rtMgrReadersActiveHmmmm(CjFieldAddr(&overflowReaders), CjFieldAddr(&readerSlots[0].owner),
            ReaderSlots, sizeof(ReaderSlot));
    }
#else
    bool ManagementReadersActive() const;
#endif
    size_t mgmtWritersWaiting = 0;
    bool managementWriter = false;

    // count of mutators need to be suspended for stw/lsync.
    // this field is also used as futex wait/wakeup word for stw/lsync.
    std::atomic<uint32_t> suspensionMutatorCount;

    /*
    The following variables with sync are shared by stw and light sync.
    The STW starts the world after all mutators finish GC phase transition.
    The light sync starts the world immediately after all mutators stop and
    does not need to wait for all mutators to finish GC phase transition.
    */
    std::recursive_mutex syncMutex;
    std::atomic<bool> syncTriggered = { false };
    std::atomic<bool> worldStopped = { false };
    std::atomic<ThreadLocalData*> worldStoppedOwner = { nullptr };
    std::list<Mutator*> undoneLightSyncMutators;

    // Runtime mutators are not necessarily owned by a scheduler CJThread, so
    // keep them in the same participant inventory explicitly.
    std::mutex markFlushThreadMutex;
    std::unordered_set<ThreadLocalData*> markFlushThreads;

#if defined(_WIN64) || defined (__APPLE__)
    std::condition_variable mutatorSuspensionCV;
    std::mutex mutatorSuspensionMtx;
#endif
    Mutator* nativeMutator = nullptr;
    std::atomic<CJThreadHandle> mainThreadHandle{nullptr};
#if defined(MRT_DEBUG) && (MRT_DEBUG == 1)
    bool saferegionStateChanged = false;
#endif
};

// Scoped stop the world.
class ScopedStopTheWorld {
public:
    __attribute__((always_inline)) explicit ScopedStopTheWorld(const char* gcReason, bool = false,
        int = 0) : reason(gcReason)
    {
        startTime = TimeUtil::NanoSeconds();
        MutatorManager::Instance().StopTheWorld();
        stoppedTime = TimeUtil::NanoSeconds();
    }

    __attribute__((always_inline)) ~ScopedStopTheWorld()
    {
        const uint64_t endTime = TimeUtil::NanoSeconds();
        LOG(RTLOG_REPORT, "%s stw time %zu us", reason, (endTime - startTime) / 1000); // 1000:nsec per usec
        // The line above goes to REPORT, which Release gates behind MRT_REPORT=<path> -- so the one
        // number a pause budget is made of was only visible in a mode that writes ~10MB per run and
        // perturbs the thing being measured. Emit it on the same always-on MRT_GC_LOG channel as
        // rec=cycle/rec=phase instead.
        GcLog::Stw(reason, startTime, stoppedTime - startTime, endTime - stoppedTime);
        MutatorManager::Instance().StartTheWorld();
    }

    uint64_t GetElapsedTime() const { return TimeUtil::NanoSeconds() - startTime; }


private:
    const char* reason = nullptr;
    uint64_t startTime = 0;
    uint64_t stoppedTime = 0;
};

// Scoped light sync.
class ScopedLightSync {
public:
    __attribute__((always_inline)) explicit ScopedLightSync(const char* gcReason, bool = false,
        int = 0) : reason(gcReason)
    {
        startTime = TimeUtil::NanoSeconds();
        MutatorManager::Instance().StartLightSync();
        stoppedTime = TimeUtil::NanoSeconds();
    }

    __attribute__((always_inline)) ~ScopedLightSync()
    {
        const uint64_t endTime = TimeUtil::NanoSeconds();
        LOG(RTLOG_REPORT, "%s light sync time %zu us", reason, (endTime - startTime) / 1000); // 1000:nsec per usec
        // A light sync parks every mutator just like StopTheWorld(). Keep its rendezvous and
        // held intervals in the same structured pause ledger so pause sums cannot omit it.
        GcLog::Stw(reason, startTime, stoppedTime - startTime, endTime - stoppedTime);
        MutatorManager::Instance().StopLightSync();
    }

    uint64_t GetElapsedTime() const { return TimeUtil::NanoSeconds() - startTime; }

private:
    const char* reason = nullptr;
    uint64_t startTime = 0;
    uint64_t stoppedTime = 0;
};

// Scoped lock STW, this prevent other thread STW during the current scope.
} // namespace MapleRuntime
#endif
