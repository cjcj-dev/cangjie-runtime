// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include "Heap/z/zAccess.hpp"
#include "Sync.h"
#include "CangjieRuntimeLayout.h"
#include "Common/WeakHandle.inline.h"
#include "Heap/z/zAddress.inline.hpp"
#include "Heap/z/zBarrier.hpp"
#include "Heap/z/zRootsIterator.hpp"
#include "Common/SuspendibleThreadSet.h"
#include "Mutator/Mutator.h"
#include "Mutator/ThreadLocal.h"
#include <atomic>
#include <mutex>
#include <unordered_set>
#include <vector>

#include "Base/ImmortalWrapper.h"
#include "Base/TimeUtils.h"
#include "schedule.h"
#include "Concurrency/ConcurrencyModel.h"
#if defined(CANGJIE_TSAN_SUPPORT)
#include "Sanitizer/SanitizerInterface.h"
#endif
#ifdef _WIN64
#include <windows.h>
#endif

namespace MapleRuntime {
// Compiler mutex fast paths consume these fields (HotSpot offsets are VM-owned:
// macroAssembler_x86.cpp:2594). Generate compiler constants from these assertions.
static_assert(offsetof(CJMutex, ownerThreadId) == 8, "compiler layout MutexOwnerOffset");
static_assert(offsetof(CJMutex, ownCount) == 16, "compiler layout MutexCountOffset");
static_assert(offsetof(CJMutex, state) == 24, "compiler layout MutexStateOffset");
static_assert(sizeof(std::atomic<NativeMutexWait*>) == sizeof(NativeMutexWait*));
static_assert(alignof(std::atomic<NativeMutexWait*>) == alignof(NativeMutexWait*));
static_assert(sizeof(std::atomic<NativeWaitSet*>) == sizeof(NativeWaitSet*));
static_assert(alignof(std::atomic<NativeWaitSet*>) == alignof(NativeWaitSet*));
#if defined(CJCJ_SELFHOST_SCHED)
static_assert(offsetof(NativeWaitSet, wq) == 0, "rt_sync direct rt_sched calls assume wq at offset 0");
static_assert(offsetof(NativeMutexWait, sema) == 0, "rt_sync direct rt_sched calls assume sema at offset 0");
static_assert(offsetof(NativeMutexWait, busy) == 96, "rt_sync direct rt_sched calls assume busy at offset 96");
#endif

template<typename T>
static T CastToT(const void* ptr)
{
    return reinterpret_cast<T>(const_cast<void*>(ptr));
}

static ImmortalWrapper<OopStorage> g_syncWeakStorage;
static std::mutex g_syncNativeListMutex;
static NativeWaitSet* g_waitSets = nullptr;
static NativeMutexWait* g_mutexWaits = nullptr;

OopStorage& SyncWeakOopStorage()
{
    // oopStorage.hpp:179: register the owner before GC creates its ParState.
    static const bool registered = [] {
        g_syncWeakStorage->register_num_dead_callback([](size_t numDead) {
            if (numDead != 0) {
                SyncRetireDead();
            }
        });
        return true;
    }();
    (void)registered;
    return *g_syncWeakStorage;
}

static void LinkWaitSet(NativeWaitSet* n)
{
    std::lock_guard<std::mutex> lg(g_syncNativeListMutex);
    n->next = g_waitSets;
    g_waitSets = n;
}

static void LinkMutexWait(NativeMutexWait* n)
{
    std::lock_guard<std::mutex> lg(g_syncNativeListMutex);
    n->next = g_mutexWaits;
    g_mutexWaits = n;
}

template<typename WaitSet>
static void DestroyWaitSet(WaitSet* n)
{
#if defined(CJCJ_SELFHOST_SCHED)
    WaitqueueDelete(&n->wq);
#else
    pthread_mutex_destroy(&n->wq.mutex);
#endif
    n->object.release(&*g_syncWeakStorage);
    delete n;
}

static void DestroyMutexWait(NativeMutexWait* n)
{
#if defined(CJCJ_SELFHOST_SCHED)
    SemaDelete(&n->sema);
#else
    pthread_mutex_destroy(&n->sema.queue.mutex);
#endif
    n->object.release(&*g_syncWeakStorage);
    delete n;
}

#if defined(MRT_TESTABLE_INTERNALS)
static std::atomic<void (*)()> g_syncRetirePeekObserver{ nullptr };
void SyncSetRetirePeekObserverForTest(void (*observer)())
{
    g_syncRetirePeekObserver.store(observer, std::memory_order_release);
}
#endif

// A dead handle is any handle whose referent is gone. peek() runs the phantom
// no-keep-alive barrier: while resurrection is blocked it is
// ZBarrier::blocking_load_barrier_on_phantom_oop_field_preloaded, which may
// mark a young referent (keep_alive_young) and heal the slot with the
// mark-good colour. The check and the colour must therefore sit inside one
// interval that no GC pause can split.
static bool SyncHandleIsDead(const WeakHandle& handle)
{
#if defined(MRT_TESTABLE_INTERNALS)
    if (auto observer = g_syncRetirePeekObserver.load(std::memory_order_acquire)) {
        observer();
    }
#endif
    return handle.is_null() || handle.peek() == nullptr;
}

// Unlink idle nodes whose handle was classified dead. Called with
// g_syncNativeListMutex held and outside the suspendible thread set.
template <typename Node>
static void SyncUnlinkDead(Node** head, const std::unordered_set<Node*>& dead, std::vector<Node*>& retired)
{
    Node** pp = head;
    while (*pp != nullptr) {
        Node* n = *pp;
        if (dead.count(n) != 0 && n->busy.load() == 0) {
            *pp = n->next;
            retired.push_back(n);
        } else {
            pp = &n->next;
        }
    }
}

// ZGC zWeakRootsProcessor.cpp:60-65 reports dead counts from the driver thread
// after the STS-joined workers finish, and the num-dead callbacks
// (stringTable.cpp:617, resolvedMethodTable.cpp) only record the count; any
// oop access happens later on a thread that blocks safepoints
// (zVerify.cpp:63-110). The previous retire ran peek() on ZDriverMajor outside
// the STS, so it could run inside a young mark start pause: after
// flip_young_mark_start() had published the new mark-good mask but before
// set_phase(Mark). keep_alive_young then saw IsPhaseMark() false and did not
// mark the young referent, yet the slot was healed with the new mark-good
// colour, so later loads skipped the mark barrier for an unmarked object.
//
// Lock protocol: g_syncNativeListMutex is never held across STS membership.
// Mutators take it in LinkWaitSet/LinkMutexWait while possibly outside a safe
// region, so holding it across join()/yield() could stall a pause behind a
// mutator that is itself waiting for the lock. Phases 1 and 3 take the list
// mutex without STS; phase 2 runs the barriers in the STS without the mutex.
// g_syncRetireMutex serialises retire passes, so nodes snapshotted in phase 1
// are only destroyed by this pass. It is never taken by a mutator or a pause.
void SyncRetireDead()
{
    static std::mutex g_syncRetireMutex;
    std::lock_guard<std::mutex> retireGuard(g_syncRetireMutex);

    // Phase 1: snapshot idle nodes.
    std::vector<NativeWaitSet*> waitCandidates;
    std::vector<NativeMutexWait*> mutexCandidates;
    {
        std::lock_guard<std::mutex> lg(g_syncNativeListMutex);
        for (NativeWaitSet* n = g_waitSets; n != nullptr; n = n->next) {
            if (n->busy.load() == 0) {
                waitCandidates.push_back(n);
            }
        }
        for (NativeMutexWait* n = g_mutexWaits; n != nullptr; n = n->next) {
            if (n->busy.load() == 0) {
                mutexCandidates.push_back(n);
            }
        }
    }
    if (waitCandidates.empty() && mutexCandidates.empty()) {
        return;
    }

    // Phase 2: classify. A mutator outside a safe region already blocks
    // pauses; any other thread joins the STS for the barrier window and
    // publishes its mark stacks before leaving it, so young mark end cannot
    // miss a keep-alive push (zMark.cpp:830-835).
    std::unordered_set<NativeWaitSet*> deadWaits;
    std::unordered_set<NativeMutexWait*> deadMutexes;
    {
        Mutator* mutator = ThreadLocal::GetMutator();
        const bool joinSts = mutator == nullptr || mutator->InSaferegion();
        SuspendibleThreadSetJoiner stsJoiner(joinSts);
        for (NativeWaitSet* n : waitCandidates) {
            if (SyncHandleIsDead(n->object)) {
                deadWaits.insert(n);
            }
        }
        for (NativeMutexWait* n : mutexCandidates) {
            if (SyncHandleIsDead(n->object)) {
                deadMutexes.insert(n);
            }
        }
        if (joinSts) {
            ThreadLocal::FlushCurrentThreadMarkStacks();
        }
    }
    if (deadWaits.empty() && deadMutexes.empty()) {
        return;
    }

    // Phase 3: unlink nodes that are still idle.
    std::vector<NativeWaitSet*> retiredWaits;
    std::vector<NativeMutexWait*> retiredMutexes;
    {
        std::lock_guard<std::mutex> lg(g_syncNativeListMutex);
        SyncUnlinkDead(&g_waitSets, deadWaits, retiredWaits);
        SyncUnlinkDead(&g_mutexWaits, deadMutexes, retiredMutexes);
    }

    // Phase 4: destroy outside g_syncNativeListMutex and the STS, while
    // g_syncRetireMutex still serializes retirement.
    for (NativeWaitSet* n : retiredWaits) {
        DestroyWaitSet(n);
    }
    for (NativeMutexWait* n : retiredMutexes) {
        DestroyMutexWait(n);
    }
}

static NativeWaitSet* AllocWaitSet(BaseObject* obj)
{
    NativeWaitSet* n = new NativeWaitSet();
    if (MRT_NewWaitQueue(&n->wq) != 0) {
        delete n;
        return nullptr;
    }
    n->object = WeakHandle(&*g_syncWeakStorage, obj);
    LinkWaitSet(n);
    return n;
}

// Waiters and a notifying thread borrow a queue until their native call
// returns. The weak slot follows a moved owner. An idle pool entry owns a
// cleared slot and an initialized queue, and is outside the GC retirement list.
struct WaitSetPool {
    std::mutex mutex;
    NativeWaitSet* idle = nullptr;
    unsigned count = 0;
};
// A parked waiter may resume on a different physical carrier. Always return
// its queue to the shard that supplied it, so migration cannot strand capacity.
struct PooledWaitSet : NativeWaitSet {
    explicit PooledWaitSet(WaitSetPool& home) : home(home) {}
    WaitSetPool& home;
};

static WaitSetPool& CurrentWaitSetPool()
{
    static WaitSetPool pools[32];
    static std::atomic<unsigned> next{0};
    static thread_local const unsigned index = next.fetch_add(1, std::memory_order_relaxed) % 32;
    return pools[index];
}

static NativeWaitSet* BorrowWaitSet(BaseObject* owner)
{
    auto& pool = CurrentWaitSetPool();
    NativeWaitSet* node;
    {
        std::lock_guard<std::mutex> lock(pool.mutex);
        node = pool.idle;
        if (node) {
            pool.idle = node->next;
            --pool.count;
        }
    }
    if (node) {
        node->next = nullptr;
        node->object.replace(owner);
    } else {
        auto* pooled = new PooledWaitSet(pool);
        if (MRT_NewWaitQueue(&pooled->wq) != 0) {
            delete pooled;
            return nullptr;
        }
        node = pooled;
        node->object = WeakHandle(&SyncWeakOopStorage(), owner);
    }
    return node;
}

static void ReturnWaitSet(NativeWaitSet* node)
{
    node->object.replace(nullptr);
    auto* pooled = static_cast<PooledWaitSet*>(node);
    auto& pool = pooled->home;
    // A burst of concurrent waits must not pin its peak number of weak
    // slots for the lifetime of the runtime.
    constexpr unsigned maxIdle = 32;
    {
        std::lock_guard<std::mutex> lock(pool.mutex);
        if (pool.count < maxIdle) {
            node->next = pool.idle;
            pool.idle = node;
            ++pool.count;
            return;
        }
    }
    DestroyWaitSet(pooled);
}

#if !defined(CJCJ_SELFHOST_SYNC) // cjcj-runtime rt_sync/sync_live.cj provides these
static void LockFutureQueue(CJFuture* future)
{
    int state = future->isWaitQueueInit.load(std::memory_order_relaxed);
    for (;;) {
        if (state != -1 && future->isWaitQueueInit.compare_exchange_weak(state, -1, std::memory_order_seq_cst,
                                                                          std::memory_order_relaxed)) {
            return;
        }
#if defined(__x86_64__)
        __builtin_ia32_pause();
#elif defined(__aarch64__)
        __asm__ volatile("yield");
#endif
        state = future->isWaitQueueInit.load(std::memory_order_relaxed);
    }
}

static void ReleaseFutureQueue(NativeWaitSet* node)
{
    auto* future = reinterpret_cast<CJFuture*>(node->object.resolve());
    if (future) { LockFutureQueue(future); }
    const bool last = node->busy.fetch_sub(1) == 1;
    if (future) {
        if (last) { future->waitNative = nullptr; }
        future->isWaitQueueInit.store(last ? 0 : 1, std::memory_order_release);
    }
    if (last) { ReturnWaitSet(node); }
}
#endif // !CJCJ_SELFHOST_SYNC

static NativeMutexWait* GetMutexWait(CJMutex* mutex)
{
    NativeMutexWait* current = mutex->waitNative.load(std::memory_order_acquire);
    if (current != nullptr) {
        return current;
    }
    NativeMutexWait* n = new NativeMutexWait();
    CHECK_DETAIL(MRT_NewSem(&n->sema) == 0, "Failed to initialize mutex wait semaphore");
    n->object = WeakHandle(&SyncWeakOopStorage(), from_native_ref(mutex));
    if (!mutex->waitNative.compare_exchange_strong(current, n, std::memory_order_acq_rel)) {
        DestroyMutexWait(n);
        return current;
    }
    LinkMutexWait(n);
    return n;
}

#ifdef __cplusplus
extern "C" {
#endif

static constexpr int64_t INVALID_THREAD_ID = -1LL;

static inline int64_t CurrentMutexThreadId()
{
#if defined(__linux__) && defined(__x86_64__)
    // Match the compiler's lock fast path. A newly attached native
    // thread may still need CJThreadId to allocate its first ID.
    auto* thread = ThreadLocal::GetThreadLocalData()->cjthread;
    if (LIKELY(thread != nullptr)) {
        int64_t id;
        __builtin_memcpy(&id, thread + CangjieRuntimeLayout::ThreadIdX86Offset, sizeof(id));
        if (LIKELY(id != INVALID_THREAD_ID)) { return id; }
    }
#endif
    return MRT_GetCurrentThreadID();
}

#if !defined(CJCJ_SELFHOST_SYNC) // cjcj-runtime rt_sync/sync_live.cj provides these
void MCC_FutureInit(void* ptr)
{
    CJFuture* future = reinterpret_cast<CJFuture*>(ptr);
    future->completeFlag = false;
    future->isWaitQueueInit = 0;
    future->waitNative = nullptr;
}

bool MCC_FutureIsComplete(void* ptr)
{
    CJFuture* future = CastToT<CJFuture*>(ptr);
#if defined(CANGJIE_TSAN_SUPPORT)
    bool res = future->completeFlag.load();
    if (res) {
        Sanitizer::TsanAcquire(future);
    }
    return res;
#else
    return future->completeFlag.load();
#endif
}

// WeakHandle::resolve() in this file only runs on the owning mutator outside a
// safe region, so no pause can complete inside its barrier:
// - NativeFutureIsComplete is the WaitqueuePush check (waitqueue.cpp:296,328),
//   called from CJ_MCC_FutureWait before CJThreadPark; the timer path
//   (WaitqueueCallback) never calls it.
// - MRT_FutureWait, MCC_MutexLockSlowPathImpl and MonitorWait resolve after
//   MRT_SuspendWithTimeout/MRT_SemAcquire return; a parked cjthread resumes
//   through Mutator::PreparedToRun -> DoLeaveSaferegion (processor.cpp,
//   CJThreadParkInForeignThread), which waits for any pause in progress.
static bool NativeFutureIsComplete(void* nativePtr)
{
    NativeWaitSet* n = reinterpret_cast<NativeWaitSet*>(nativePtr);
    BaseObject* obj = n->object.resolve();
    if (obj == nullptr) {
        return true;
    }
    return MCC_FutureIsComplete(obj);
}

void MRT_FutureWait(const void* ptr, int64_t timeout)
{
    CJFuture* future = CastToT<CJFuture*>(ptr);
    constexpr unsigned maxRetries = 32;
    NativeWaitSet* node = nullptr;
    for (unsigned attempt = 0; attempt <= maxRetries; ++attempt) {
        if (MCC_FutureIsComplete(future)) { return; }
        LockFutureQueue(future);
        node = future->waitNative;
        if (!node && !future->completeFlag.load()) {
            node = BorrowWaitSet(from_native_ref(future));
            future->waitNative = node;
        }
        if (node) { node->busy.fetch_add(1); }
        future->isWaitQueueInit.store(node ? 1 : 0, std::memory_order_seq_cst);
        if (node) { break; }
    }
    if (!node) {
        LOG(RTLOG_ERROR, "FutureWait queue initialization failed");
        return;
    }
    MRT_SuspendWithTimeout(&node->wq, NativeFutureIsComplete, node, timeout);
#if defined(CANGJIE_TSAN_SUPPORT)
    Sanitizer::TsanAcquire(node->object.resolve());
#endif
    ReleaseFutureQueue(node);
}

void MCC_FutureNotifyAll(const void* ptr)
{
    CJFuture* future = CastToT<CJFuture*>(ptr);
#if defined(CANGJIE_TSAN_SUPPORT)
    Sanitizer::TsanRelease(future, Sanitizer::ReleaseType::K_RELEASE_MERGE);
#endif
    future->completeFlag.store(true);
    if (future->isWaitQueueInit.load() == 0) { return; }
    LockFutureQueue(future);
    auto* node = future->waitNative;
    if (node) { node->busy.fetch_add(1); }
    future->isWaitQueueInit.store(node ? 1 : 0, std::memory_order_release);
    if (node) {
        MRT_ResumeAll(&node->wq, nullptr, node);
        ReleaseFutureQueue(node);
    }
}

int MCC_MutexInit(void* ptr)
{
    CJMutex* mutex = reinterpret_cast<CJMutex*>(ptr);
    mutex->waitNative.store(nullptr, std::memory_order_relaxed);
    mutex->isSemaInit = true;
    mutex->ownerThreadId.store(INVALID_THREAD_ID, std::memory_order_relaxed);
    mutex->ownCount = 0;
    return 0;
}

// LOCKED is used in llvm for mutex opt. Don't just modify it here.
const int64_t SPINNING = 0x1;
const int64_t STARVING = 0x2;
const int64_t LOCKED  = 0x4;
static_assert(LOCKED == 4, "compiler layout MutexLocked");
const int64_t WAITER_UNIT_SHIFT = 3;
const int64_t WAITER_UNIT = 1 << WAITER_UNIT_SHIFT;
const uint64_t STARVING_THRESHOLD = 1000; // 1000us
const int64_t SPIN_THRESHOLD = 4;

static bool IsSpinning(int64_t state) { return state & SPINNING; }
static bool IsStarving(int64_t state) { return state & STARVING; }
static bool IsLocked(int64_t state) { return state & LOCKED; }
static int64_t GetWaiters(int64_t state) { return state >> WAITER_UNIT_SHIFT; }
static void SetLocked(int64_t& state) { state |= LOCKED; }
static void SetStarving(int64_t& state) { state |= STARVING; }
static void UnsetSpinning(int64_t& state) { state &= ~SPINNING; }
static void IncWaiters(int64_t& state) { state += WAITER_UNIT; }

#if defined(__linux__) || defined(hongmeng) || defined(__APPLE__)
#if defined(__aarch64__) || defined (__arm__)
#define YIELD_PROCESSOR __asm__ __volatile__("yield")
#elif defined(__x86_64__)
#define YIELD_PROCESSOR __asm__ __volatile__("pause")
#endif // endif of Arch
#else // _WIN64
#define YIELD_PROCESSOR YieldProcessor()
#endif // end of OS

#ifndef YIELD_PROCESSOR
#warning "Processor yield not supported on this architecture."
#define YIELD_PROCESSOR ((void)0)
#endif

static void DoSpin()
{
    static const int spinNum = 30;
    for (int i = 0; i < spinNum; ++i) {
        YIELD_PROCESSOR;
    }
}

static bool MCC_MutexLockSlowPathImpl(CJMutex* mutex, uint64_t count)
{
    int64_t currThreadId = CurrentMutexThreadId();
    if (mutex->ownerThreadId.load(std::memory_order_acquire) == currThreadId) {
#if defined(CANGJIE_TSAN_SUPPORT)
        Sanitizer::TsanAcquire(reinterpret_cast<void*>(mutex));
#endif
        mutex->ownCount += count;
        return true;
    }
    bool hasSetSpinFlag = false;
    bool isStarved = false;
    uint64_t firstWaitTime = 0;
    int trySpinCount = 0;
    for (;;) { // The main loop to acquire the mutex
        int64_t currState = mutex->state.load();
        // ========== Do spinning ============
        if (!IsStarving(currState) &&
            IsLocked(currState) &&
            trySpinCount < SPIN_THRESHOLD &&
            ProcessorCanSpin()) {
            // There are four types of threads:
            //   - Owner thread (at most one)
            //   - Newcoming thread
            //   - Spinning thread (at most one)
            //   - Waiter thread (including starved threads)
            // The first newcoming thread may be the spinning thread,
            // or a waked waiter thread will always be the spinning thread.
            if (!hasSetSpinFlag && // If the thread is newcoming (not set the spinning flag),
                !IsSpinning(currState) && // and there are no spinning threads,
                GetWaiters(currState) > 0 && // and there are waiter threads,
                // try to make the current thread as the spinning thread;
                mutex->state.compare_exchange_strong(currState, currState | SPINNING)) {
                // if succeeded, `unlock` will not wake up waiter threads.
                hasSetSpinFlag = true;
            }
            DoSpin();
            trySpinCount += 1;
            continue; // After spinning; restart
        }

        // ========== Prepare new state ==============
        int64_t newState = currState; // Copy the state first
        // If mutex is NOT starving, try to acquire the mutex;
        // so, set LOCKED.
        if (!IsStarving(currState)) {
            SetLocked(newState);
        }
        // If mutex is STARVING or LOCKED, we cannot acquire the mutex;
        // so, increase #waiters.
        if (IsStarving(currState) || IsLocked(currState)) {
            IncWaiters(newState);
        }
        // IF the current thread is starved and mutex is LOCKED,
        // set mutex as STARVING.
        if (isStarved && IsLocked(currState)) {
            SetStarving(newState);
        }
        // Since we have ended up spinning, clear the flag if necessary
        if (hasSetSpinFlag) {
            UnsetSpinning(newState);
        }

        // An unlock can hand off as soon as the waiter count is visible.
        NativeMutexWait* waitNative = nullptr;
        if (IsLocked(currState) || IsStarving(currState)) {
            waitNative = GetMutexWait(mutex);
        }

        // ========== Set new state ==============
        if (!mutex->state.compare_exchange_strong(currState, newState)) {
            continue; // Fail to set the new state; restart
        }

        // ========== Hold the mutex ==============
        // If the previous state is not LOCKED && STARVING,
        // CAS succeeded in acquiring the mutex.
        if (!IsLocked(currState) && !IsStarving(currState)) {
            mutex->ownCount = count;
            mutex->ownerThreadId.store(currThreadId, std::memory_order_release);
#if defined(CANGJIE_TSAN_SUPPORT)
            Sanitizer::TsanAcquire(reinterpret_cast<void*>(mutex));
#endif
            return true;
        }

        // ========== Put into wait queue ==============
        // If the current thread has already waited,
        // it will be pushed at the front of the queue.
        bool isPushToHead = firstWaitTime != 0;
        if (firstWaitTime == 0) {
            firstWaitTime = TimeUtil::MicroSeconds();
        }
        waitNative->busy.fetch_add(1);
        MRT_SemAcquire(&waitNative->sema, isPushToHead);
        mutex = reinterpret_cast<CJMutex*>(waitNative->object.resolve());
        waitNative->busy.fetch_sub(1);

        // ========== After wake up ==============
        // If waiting too long, the current thread becomes starved
        isStarved = isStarved || (TimeUtil::MicroSeconds() - firstWaitTime) > STARVING_THRESHOLD;
        // Read the new state
        currState = mutex->state.load();
        if (!IsStarving(currState)) {
            // Retry to acquire the mutex; also, spinning restarts
            trySpinCount = 0;
            // Since The spinning flag is always set by `unlock`,
            // we should set the variable as well.
            hasSetSpinFlag = true;
            continue; // Waked up; restart
        }
        // Mutex is in starvation mode.
        // When the current thread was woken up, ownership was handed off to it directly.
        // There are some invariants:
        //  - only ONE thread can be woken up and reach here,
        //  - mutex cannot be spinning,
        //  - `LOCKED` is not set, and
        //  - #waiters must be positive because `unlock` will not change it under starvation.
        bool valid = !IsLocked(currState) && !IsSpinning(currState) && GetWaiters(currState) > 0;
        MRT_ASSERT(valid, "Sync error: inconsistent mutex state!\n");
        if (!valid) {
            LOG(RTLOG_ERROR, "Sync error: inconsistent mutex state!\n");
            return false;
        }
        // So, the inconsistent state should be fixed here.
        // A trick to use a single statement to fix all states.
        // Fix as: state + LOCKED - WAITER_UNIT
        int64_t delta = LOCKED - WAITER_UNIT;
        // Exit starvation if a non-starved thread is wakeup, or there are no waiters.
        if (!isStarved || GetWaiters(currState) == 1) {
            // Fix as: state + LOCKED - WAITER_UNIT - STARVING
            delta -= STARVING;
        }
        mutex->state.fetch_add(delta);
        MRT_ASSERT(mutex->ownerThreadId.load(std::memory_order_acquire) == INVALID_THREAD_ID,
                   "Sync error: invalid mutex owner\n");
        MRT_ASSERT(mutex->ownCount == 0, "Sync error: invalid mutex owning count\n");
        mutex->ownCount = count;
        mutex->ownerThreadId.store(currThreadId, std::memory_order_release);
#if defined(CANGJIE_TSAN_SUPPORT)
            Sanitizer::TsanAcquire(reinterpret_cast<void*>(mutex));
#endif
        return true;
    }
    return false; // Unreachable
}

/**
 * @brief Acquire the mutex.
 * @param ptr: raw pointer of a `CJMutex`.
 * @param count: recursion depth to acquire.
 * @param owner: logical thread ID saved by a monitor before releasing the mutex.
 * @return true if succeed in holding the mutex.
 * @return false if fail to acquire the mutex.
 */
static bool MCC_MutexLockImpl(const void* ptr, uint64_t count, int64_t owner = INVALID_THREAD_ID)
{
    CJMutex* mutex = CastToT<CJMutex*>(ptr);
    int64_t expected = 0;
    // Fast path: try to acquire the mutex
    if (mutex->state.compare_exchange_strong(expected, LOCKED)) {
        if (owner == INVALID_THREAD_ID) { owner = CurrentMutexThreadId(); }
        mutex->ownCount += count;
        mutex->ownerThreadId.store(owner, std::memory_order_release);
#if defined(CANGJIE_TSAN_SUPPORT)
        Sanitizer::TsanAcquire(ptr);
#endif
        return true;
    }
    bool res = MCC_MutexLockSlowPathImpl(mutex, count);
    return res;
}

/**
 * @brief Acquire the mutex.
 * @param ptr: raw pointer of a `CJMutex`.
 * Current thread may be blocked until hold the mutex
 */
void MCC_MutexLock(void* ptr) { MCC_MutexLockImpl(ptr, 1); }

void MCC_MutexLockSlowPath(void* ptr)
{
    MCC_MutexLockSlowPathImpl(CastToT<CJMutex*>(ptr), 1);
}

/**
 * @brief Returns false when fail to hold the mutex.
 * @param ptr: raw pointer of a `CJMutex`.
 * Current thread will never be blocked.
 */
bool MCC_MutexTryLock(void* ptr)
{
    CJMutex* mutex = CastToT<CJMutex*>(ptr);
    int64_t currThreadId = CurrentMutexThreadId();
    int64_t currOwner = mutex->ownerThreadId.load(std::memory_order_acquire);
    // Fast path: try to acquire the mutex
    if (currOwner == currThreadId) {
        mutex->ownCount += 1;
#if defined(CANGJIE_TSAN_SUPPORT)
        Sanitizer::TsanAcquire(ptr);
#endif
        return true;
    } else if (currOwner != INVALID_THREAD_ID) {
        return false;
    }

    int64_t currState = mutex->state.load();
    if (IsLocked(currState) || IsStarving(currState)) {
        return false;
    }
    // There may be some spinning threads or waited threads,
    // but the current thread can still acquire the mutex.
    if (mutex->state.compare_exchange_strong(currState, currState | LOCKED)) {
        mutex->ownCount += 1;
        mutex->ownerThreadId.store(currThreadId, std::memory_order_release);
#if defined(CANGJIE_TSAN_SUPPORT)
        Sanitizer::TsanAcquire(ptr);
#endif
        return true;
    }
    return false;
}

/**
 * @brief Whether current thread held the mutex.
 * @param ptr: raw pointer of a `CJMutex`.
 */
bool MCC_MutexCheckStatus(const void* ptr)
{
    CJMutex* mutex = CastToT<CJMutex*>(ptr);
    const auto id = CurrentMutexThreadId();
    return mutex->ownerThreadId.load(std::memory_order_acquire) == id;
}

/**
 * @brief If mutex is locked recursively, this method should be invoked N times to fully unlock mutex.
 * In Cangjie program, `checkStatus` must be called before this function.
 * @param ptr: raw pointer of a `CJMutex`.
 * @param count: number of acquision to release the mutex.
 */
static void MRT_MutexUnlockImpl(const void* ptr, uint64_t count)
{
    CJMutex* mutex = CastToT<CJMutex*>(ptr);
    MRT_ASSERT(IsLocked(mutex->state.load()), "Sync error: unlock an unlocked mutex");
    // Invariant: ownCount >= count
    uint64_t oldOwnCount = mutex->ownCount;
    mutex->ownCount -= count;
    if (UNLIKELY(oldOwnCount > count)) {
        // Still hold the mutex
        return;
    }
    MRT_ASSERT(oldOwnCount == count, "Incorrect mutex state");
    // Release the mutex
#if defined(CANGJIE_TSAN_SUPPORT)
    Sanitizer::TsanRelease(ptr, Sanitizer::ReleaseType::K_RELEASE_MERGE);
#endif
    mutex->ownerThreadId.store(INVALID_THREAD_ID, std::memory_order_release);
    int64_t currState = mutex->state.fetch_sub(LOCKED);
    MRT_ASSERT(IsLocked(currState), "Sync error: unlock an unlocked mutex");
    currState -= LOCKED; // Clear the locked bit
    if (LIKELY(currState == 0)) {
        return;
    }
    if (IsStarving(currState)) {
        // Starving mode: handoff mutex ownership to the next waiter.
        // Note 1: LOCKED is not set, the waiter will set it after wakeup.
        // However, mutex is still considered locked because STARVING is set,
        // so, new coming threads will not acquire it.
        // Note 2: #waiters is not decreased.
        MRT_SemRelease(&mutex->waitNative.load(std::memory_order_acquire)->sema);
        return;
    }
    for (;;) {
        // If there are no waiters, or a thread has already been woken or held the lock,
        // there is no need to wake anyone.
        if (GetWaiters(currState) == 0 || IsLocked(currState) ||
            IsSpinning(currState) || IsStarving(currState)) {
            return;
        }
        // Wake up a thread and make it as the spinning thread.
        int64_t newState = (currState - WAITER_UNIT) | SPINNING;
        if (mutex->state.compare_exchange_strong(currState, newState)) {
            // After designating the spinning thread,
            //  - newcoming threads may hold the mutex and do `unlock`,
            //  - however, ONLY one waited thread will be waked up by the current thread,
            // because no threads except the waked one can reset the spinning state.
            // Thus, mutex will not be starved until the following `release` is done.
            MRT_SemRelease(&mutex->waitNative.load(std::memory_order_acquire)->sema);
            return;
        }
        currState = mutex->state.load();
    }
}

void MCC_MutexUnlock(const void* ptr) { MRT_MutexUnlockImpl(ptr, 1); }

// =====================================================
// Following functions are used to implement monitors.
// =====================================================
/**
 * @brief Fully unlock a mutex.
 * @return false. This function return a `false` value
 * Because it is used as an argument (callback function) of `CJ_MRT_SuspendWithTimeout`.
 * If the callback function returns `false`, the caller thread will be suspended.
 */
static bool MRT_MutexFullyUnlock(void* ptr)
{
    CJMutex* mutex = CastToT<CJMutex*>(ptr);
    MRT_MutexUnlockImpl(ptr, mutex->ownCount);
    return false;
}

/**
 * @brief A warpper of concurrency library APIs.
 */
int MCC_WaitQueueForMonitorInit(void* ptr)
{
    CJMonitor* monitor = reinterpret_cast<CJMonitor*>(ptr);
    monitor->waitNative.store(nullptr, std::memory_order_relaxed);
    monitor->useDedicatedQueue = false;
    return 0;
}

int MCC_WaitQueueInit(void* ptr)
{
    CJWaitQueue* queue = reinterpret_cast<CJWaitQueue*>(ptr);
    NativeWaitSet* n = AllocWaitSet(from_native_ref(queue));
    if (n == nullptr) {
        queue->isWaitQueueInit = false;
        queue->waitNative = nullptr;
        return -1;
    }
    queue->waitNative = n;
    queue->isWaitQueueInit = true;
    return 0;
}

bool MonitorWait(CJMutex* mutex, NativeWaitSet* waitNative, int64_t timeout)
{
    if (timeout <= 0) {
        return false;
    }
    auto* mutexNative = mutex->waitNative.load(std::memory_order_acquire);
    Mutator* mutator = nullptr;
    ObjectRef* owner = nullptr;
    if (mutexNative != nullptr) {
        mutexNative->busy.fetch_add(1);
    } else {
        // Keep the mutex rooted across the park even if it has never needed a semaphore.
        mutator = Mutator::GetMutator();
        owner = mutator->AddNativeFrameRoot(from_native_ref(mutex));
    }
    // The caller holds the mutex. Its logical CJThread ID and depth both
    // survive a park, including a resume on another physical thread.
    const int64_t ownerId = mutex->ownerThreadId.load(std::memory_order_acquire);
    const uint64_t ownCount = mutex->ownCount;
    waitNative->busy.fetch_add(1);
    const bool notified = MRT_SuspendWithTimeout(&waitNative->wq, MRT_MutexFullyUnlock, mutex, timeout);
    BaseObject* updated = mutexNative != nullptr ? mutexNative->object.resolve() : to_object(safe(owner->LoadPlain()));
    MCC_MutexLockImpl(updated, ownCount, ownerId);
    waitNative->busy.fetch_sub(1);
    if (mutexNative != nullptr) {
        mutexNative->busy.fetch_sub(1);
    } else {
        mutator->PopNativeFrameRoot(owner);
    }
    return notified;
}

/**
 * @brief Implemented `Monitor` in C. A monitor is just a wrapper of a mutex and a wait queue.
 * In Cangjie program, `checkStatus` must be called before this function.
 * @param ptr: the "CJMonitor".
 * @param wq: the wait queue.
 * @param timeout: wake up the caller thread after `timeout` nanoseconds if no other threads notify it.
 * @return true if notified by other threads.
 * @return false if timeout.
 */
bool MCC_MonitorWait(const void* ptr, int64_t timeout)
{
    CJMonitor* monitor = CastToT<CJMonitor*>(ptr);
    if (timeout <= 0) {
        return false;
    }
    // The caller holds this monitor's mutex during both wait and notify.
    // Borrow for the first group of waiters. Keep a dedicated queue on
    // repeated use so ping-pong waits do not contend on the pool.
    const bool borrowed = !monitor->useDedicatedQueue;
    NativeWaitSet* waitNative = monitor->waitNative.load(std::memory_order_acquire);
    if (waitNative == nullptr) {
        auto* owner = from_native_ref(monitor);
        waitNative = borrowed ? BorrowWaitSet(owner) : AllocWaitSet(owner);
        CHECK_DETAIL(waitNative != nullptr, "Failed to initialize monitor wait queue");
        monitor->waitNative.store(waitNative, std::memory_order_release);
    }
    // True read barrier (not uncolor_bits): pin must land on load-good / to-copy.
    BaseObject* mutexObj =
        HeapAccess<>::oop_load(&(monitor->mutexPtr));
    CJMutex* mutex = reinterpret_cast<CJMutex*>(mutexObj);
    const bool notified = MonitorWait(mutex, waitNative, timeout);
    // MonitorWait drops its busy reference only after reacquiring the
    // recursive mutex. That mutex also excludes new waiters and notifiers.
    // Count waiters still reacquiring it, even if notifyAll emptied the queue.
    if (borrowed && waitNative->busy.load(std::memory_order_relaxed) == 0) {
        auto* owner = reinterpret_cast<CJMonitor*>(waitNative->object.resolve());
        if (owner != nullptr) {
            owner->useDedicatedQueue = true;
            owner->waitNative.store(nullptr, std::memory_order_release);
        }
        ReturnWaitSet(waitNative);
    }
    return notified;
}

/**
 * @brief Notify one thread (randomly picked) blocked on the wait queue.
 * In Cangjie program, `checkStatus` must be called before this function.
 */
void MCC_MonitorNotify(const void* ptr)
{
    auto* waitNative = CastToT<CJMonitor*>(ptr)->waitNative.load(std::memory_order_acquire);
    // The caller holds the monitor mutex. WaitqueuePush increments the
    // count before MRT_MutexFullyUnlock releases that mutex.
    if (waitNative != nullptr && WaitqueueGetWaitNum(&waitNative->wq) != 0) {
        MRT_ResumeOne(&waitNative->wq, nullptr, nullptr);
    }
}

/**
 * @brief Notify all thread blocked on the wait queue.
 * In Cangjie program, `checkStatus` must be called before this function.
 */
void MCC_MonitorNotifyAll(const void* ptr)
{
    auto* waitNative = CastToT<CJMonitor*>(ptr)->waitNative.load(std::memory_order_acquire);
    if (waitNative != nullptr && WaitqueueGetWaitNum(&waitNative->wq) != 0) {
        MRT_ResumeAll(&waitNative->wq, nullptr, nullptr);
    }
}

bool MCC_MultiConditionMonitorWait(const void* ptr, void* waitQueuePtr, int64_t timeout)
{
    CJMultiConditionMonitor* monitor = CastToT<CJMultiConditionMonitor*>(ptr);
    // Same as MCC_MonitorWait: HeapSlot load must go through the real barrier.
    BaseObject* mutexObj =
        HeapAccess<>::oop_load(&(monitor->mutexPtr));
    CJMutex* mutex = reinterpret_cast<CJMutex*>(mutexObj);
    bool ret = MonitorWait(mutex, CastToT<CJWaitQueue*>(waitQueuePtr)->waitNative, timeout);
    return ret;
}

/**
 * @brief Notify one thread (randomly picked) blocked on the wait queue.
 * In Cangjie program, `checkStatus` must be called before this function.
 */
void MCC_MultiConditionMonitorNotify(const void* ptr __attribute__((unused)), const void* waitQueuePtr)
{
    MRT_ResumeOne(&CastToT<CJWaitQueue*>(waitQueuePtr)->waitNative->wq, nullptr, nullptr);
}

/**
 * @brief Notify all thread blocked on the wait queue.
 * In Cangjie program, `checkStatus` must be called before this function.
 */
void MCC_MultiConditionMonitorNotifyAll(const void* ptr __attribute__((unused)), const void* waitQueuePtr)
{
    MRT_ResumeAll(&CastToT<CJWaitQueue*>(waitQueuePtr)->waitNative->wq, nullptr, nullptr);
}
#else  // CJCJ_SELFHOST_SYNC
#if defined(CANGJIE_TSAN_SUPPORT)
#error "rt_sync has no TSan annotations; build with CJCJ_SELFHOST_RUNTIME=OFF"
#endif

// The lock, wait and notify algorithms live in cjcj-runtime
// packages/rt_sync/src/sync_live.cj. This file keeps only the scheduler and GC
// services they call, plus native node storage. A park goes through
// Mutator::PreparedToPark/PreparedToRun, so a parked cjthread never delays a
// GC pause. Hooks that park return the re-resolved address.
bool CJCJ_SyncFutureNodeIsComplete(void* node);
bool CJCJ_SyncMutexFullyUnlock(void* mutex);
void cj_sync_set_hooks(const void* table);
#if !defined(CJCJ_SELFHOST_SCHED)
uint64_t CJCJ_SyncHookSleep(uint64_t ns, uint64_t, uint64_t);
uint64_t CJCJ_SyncHookResched(uint64_t, uint64_t, uint64_t);
#endif
bool MRT_EnterSaferegion(bool updateUnwindContext);
bool MRT_LeaveSaferegion();
using SyncPairHook = uint64_t (*)(uint64_t, uint64_t);
bool CJCJ_SyncSetSaferegionHooks(SyncPairHook enter, SyncPairHook leave, uint64_t ctx);
bool CJCJ_SyncSetRefResolveHook(SyncPairHook resolve, uint64_t ctx);

using SyncHook = uint64_t (*)(uint64_t, uint64_t, uint64_t);

static NativeWaitSet* HookWaitSet(uint64_t node) { return reinterpret_cast<NativeWaitSet*>(node); }
static NativeMutexWait* HookMutexWait(uint64_t node) { return reinterpret_cast<NativeMutexWait*>(node); }
static uint64_t HookValue(const void* ptr) { return reinterpret_cast<uint64_t>(ptr); }

static uint64_t HookThreadId(uint64_t, uint64_t, uint64_t) { return static_cast<uint64_t>(CurrentMutexThreadId()); }
static uint64_t HookCanSpin(uint64_t, uint64_t, uint64_t) { return ProcessorCanSpin() ? 1 : 0; }
static uint64_t HookGetMutexWait(uint64_t mutex, uint64_t, uint64_t)
{
    return HookValue(GetMutexWait(reinterpret_cast<CJMutex*>(mutex)));
}
static uint64_t HookSemAcquire(uint64_t node, uint64_t pushToHead, uint64_t)
{
    NativeMutexWait* wait = HookMutexWait(node);
    wait->busy.fetch_add(1);
    MRT_SemAcquire(&wait->sema, pushToHead != 0);
    BaseObject* mutex = wait->object.resolve();
    wait->busy.fetch_sub(1);
    return HookValue(mutex);
}
static uint64_t HookSemRelease(uint64_t node, uint64_t, uint64_t)
{
    MRT_SemRelease(&HookMutexWait(node)->sema);
    return 0;
}
static uint64_t HookWaitSetOwner(uint64_t node, uint64_t, uint64_t)
{
    return HookValue(HookWaitSet(node)->object.resolve());
}
static uint64_t HookMicros(uint64_t, uint64_t, uint64_t) { return TimeUtil::MicroSeconds(); }
static uint64_t HookWaitSetBusyAdd(uint64_t node, uint64_t delta, uint64_t)
{
    return static_cast<uint64_t>(HookWaitSet(node)->busy.fetch_add(static_cast<int>(delta)));
}
static uint64_t HookBorrowWaitSet(uint64_t owner, uint64_t, uint64_t)
{
    return HookValue(BorrowWaitSet(from_native_ref(reinterpret_cast<void*>(owner))));
}
static uint64_t HookAllocWaitSet(uint64_t owner, uint64_t, uint64_t)
{
    return HookValue(AllocWaitSet(from_native_ref(reinterpret_cast<void*>(owner))));
}
static uint64_t HookReturnWaitSet(uint64_t node, uint64_t, uint64_t)
{
    ReturnWaitSet(HookWaitSet(node));
    return 0;
}
static uint64_t HookFuturePark(uint64_t node, uint64_t timeout, uint64_t)
{
    NativeWaitSet* wait = HookWaitSet(node);
    return MRT_SuspendWithTimeout(&wait->wq, CJCJ_SyncFutureNodeIsComplete, wait, static_cast<int64_t>(timeout));
}
static uint64_t HookMonitorPark(uint64_t node, uint64_t timeout, uint64_t mutex)
{
    return MRT_SuspendWithTimeout(&HookWaitSet(node)->wq, CJCJ_SyncMutexFullyUnlock, reinterpret_cast<void*>(mutex),
                                  static_cast<int64_t>(timeout));
}
static uint64_t HookWakeOne(uint64_t node, uint64_t, uint64_t)
{
    MRT_ResumeOne(&HookWaitSet(node)->wq, nullptr, nullptr);
    return 0;
}
static uint64_t HookWakeAll(uint64_t node, uint64_t callbackObj, uint64_t)
{
    MRT_ResumeAll(&HookWaitSet(node)->wq, nullptr, reinterpret_cast<void*>(callbackObj));
    return 0;
}
static uint64_t HookWaiters(uint64_t node, uint64_t, uint64_t) { return WaitqueueGetWaitNum(&HookWaitSet(node)->wq); }
static uint64_t HookLoadRef(uint64_t slot, uint64_t, uint64_t)
{
    using Field = decltype(CJMonitor::mutexPtr);
    BaseObject* obj = HeapAccess<>::oop_load(reinterpret_cast<Field*>(slot));
    return HookValue(obj);
}

// Keeps a mutex reachable and findable across a park. The token is its wait
// node, or a native frame root (low bit set) when it never had a waiter.
static constexpr uint64_t PIN_FRAME_ROOT = 1;
static uint64_t HookPinMutex(uint64_t ptr, uint64_t, uint64_t)
{
    auto* mutex = reinterpret_cast<CJMutex*>(ptr);
    NativeMutexWait* wait = mutex->waitNative.load(std::memory_order_acquire);
    if (wait != nullptr) {
        wait->busy.fetch_add(1);
        return HookValue(wait);
    }
    return HookValue(Mutator::GetMutator()->AddNativeFrameRoot(from_native_ref(mutex))) | PIN_FRAME_ROOT;
}
static uint64_t HookPinnedMutex(uint64_t pin, uint64_t, uint64_t)
{
    if ((pin & PIN_FRAME_ROOT) == 0) {
        return HookValue(HookMutexWait(pin)->object.resolve());
    }
    BaseObject* obj = to_object(safe(reinterpret_cast<ObjectRef*>(pin & ~PIN_FRAME_ROOT)->LoadPlain()));
    return HookValue(obj);
}
static uint64_t HookUnpinMutex(uint64_t pin, uint64_t, uint64_t)
{
    if ((pin & PIN_FRAME_ROOT) == 0) {
        HookMutexWait(pin)->busy.fetch_sub(1);
    } else {
        Mutator::GetMutator()->PopNativeFrameRoot(reinterpret_cast<ObjectRef*>(pin & ~PIN_FRAME_ROOT));
    }
    return 0;
}
static uint64_t HookReport(uint64_t what, uint64_t, uint64_t)
{
    CHECK_DETAIL(what != 2, "Failed to initialize monitor wait queue");
    LOG(RTLOG_ERROR, what == 0 ? "Sync error: inconsistent mutex state!\n" : "FutureWait queue initialization failed");
    return 0;
}

// Same order as the HOOK_* constants in sync_live.cj.
// Under CJCJ_SELFHOST_SCHED=1, rt_sync calls pure-Cangjie rt_sched directly
// for all 12 scheduler/timer/sema/waitqueue operations; those hook slots are
// null to fail closed if any path attempted a C++ scheduler callback.
static const SyncHook g_syncHooks[] = {
#if defined(CJCJ_SELFHOST_SCHED)
    nullptr,            nullptr,           HookGetMutexWait,  nullptr,             nullptr,         HookWaitSetOwner,
    nullptr,            HookWaitSetBusyAdd, HookBorrowWaitSet, HookAllocWaitSet,   HookReturnWaitSet, nullptr,
    nullptr,            nullptr,           nullptr,           nullptr,             HookLoadRef,     HookPinMutex,
    HookPinnedMutex,    HookUnpinMutex,    nullptr,           nullptr,             HookReport,
#else
    HookThreadId,       HookCanSpin,       HookGetMutexWait,  HookSemAcquire,      HookSemRelease,  HookWaitSetOwner,
    HookMicros,         HookWaitSetBusyAdd, HookBorrowWaitSet, HookAllocWaitSet,   HookReturnWaitSet, HookFuturePark,
    HookMonitorPark,    HookWakeOne,       HookWakeAll,       HookWaiters,         HookLoadRef,     HookPinMutex,
    HookPinnedMutex,    HookUnpinMutex,    CJCJ_SyncHookSleep, CJCJ_SyncHookResched, HookReport,
#endif
};
static_assert(sizeof(g_syncHooks) / sizeof(g_syncHooks[0]) == 23, "keep in step with sync_live.cj");

// Hooks for the OS-thread futex primitives in sync_primitives.cj.
static uint64_t HookEnterSaferegion(uint64_t, uint64_t) { return MRT_EnterSaferegion(true) ? 1 : 0; }
static uint64_t HookLeaveSaferegion(uint64_t entered, uint64_t)
{
    return entered != 0 && MRT_LeaveSaferegion() ? 1 : 0;
}
static uint64_t HookResolveRefField(uint64_t slot, uint64_t) { return HookLoadRef(slot, 0, 0); }

// Runs while the library loads, before any managed thread exists.
__attribute__((constructor)) static void InstallSyncHooks()
{
    cj_sync_set_hooks(g_syncHooks);
    CHECK(CJCJ_SyncSetSaferegionHooks(HookEnterSaferegion, HookLeaveSaferegion, 0));
    CHECK(CJCJ_SyncSetRefResolveHook(HookResolveRefField, 0));
}
#endif // CJCJ_SELFHOST_SYNC

bool MCC_IsThreadObjectInited()
{
    return MRT_GetCurrentCJThreadObject() != nullptr;
}

void* MRT_GetCurrentCJThreadObject()
{
    void* argStart = CJThreadGetArg();
    if (argStart == nullptr) {
        return nullptr;
    }
    RootSlot& root = RootSlotAt(&reinterpret_cast<LWTData*>(argStart)->threadObject);
#if defined(CANGJIE_TSAN_SUPPORT)
    Sanitizer::TsanAcquire();
#endif
    // zBarrierSetNMethod.cpp:45-91: heal the root group from its saved
    // guard before a mutator consumes any member. The visitor shares the
    // guard predicate and group lock with StoreCJThreadObject.
    CJThreadRootEntryBarrier();
    auto res = to_object(safe(root.LoadPlain()));
#if defined(CANGJIE_TSAN_SUPPORT)
    Sanitizer::TsanRelease(Sanitizer::ReleaseType::K_RELEASE_MERGE);
#endif
    return res;
}

void MCC_SetCurrentCJThreadObject(void* ptr)
{
    LWTData* data = reinterpret_cast<LWTData*>(CJThreadGetArg());
    if (data == nullptr) {
        LOG(RTLOG_FATAL, "CJThread or arg of CJThread is nullptr.");
    }
#if defined(CANGJIE_TSAN_SUPPORT)
    Sanitizer::TsanAcquire();
#endif
    StoreCJThreadObject(ptr);
#if defined(CANGJIE_TSAN_SUPPORT)
    Sanitizer::TsanRelease(Sanitizer::ReleaseType::K_RELEASE_MERGE);
#endif
}

void MRT_SetCJThreadName(void* handle, uint8_t* name, size_t len)
{
    CJThreadSetName(handle, reinterpret_cast<const char*>(name), len);
}

int64_t MRT_GetCJThreadId(void* handle)
{
    unsigned long long ret = CJThreadGetId(handle);
    // It's safe to cast the return value as int64
    return static_cast<int64_t>(ret);
}

int64_t MRT_GetCJThreadState(void* handle)
{
    int state = CJThreadGetState(handle);
    if (state == 0) {  // 0: IDLE
        return -1;
    }
    // 4: syscall which we treat as 2: running
    state = state == 4 ? 2 : state;
    return static_cast<int64_t>(state);
}

void* MRT_GetCurrentCJThread()
{
    return CJThreadGetHandle();
}

void MRT_ThreadResumeAndWait(void* handle)
{
    CJThreadResumeAndWait(handle);
}

void MRT_ThreadReady(void* handle)
{
    CJThreadReady(handle);
}

void MRT_ThreadWait()
{
    CJThreadWait();
}
#ifdef __APPLE__
#include "MacAlias.h"
#else
#include "CommonAlias.h"
#endif
#ifdef __cplusplus
};
#endif
} // namespace MapleRuntime
