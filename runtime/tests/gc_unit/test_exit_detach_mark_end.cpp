// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.

// Exit-detach versus the young mark-end pause flush (issue #1137).
//
// Exiting side (product): MutatorManager::DestroyRuntimeMutator ->
//   TransitMutatorToExit -> ZBarrierSet::on_thread_detach -> Heap::mark_flush
//   -> ZMark::Flush(ThreadGCData&) -> StoreBarrierBuffer::Flush ->
//   ZBarrier::mark_and_remember -> ZMark::MarkObject ->
//   MarkThreadLocalStacks::Push (Create() ... breakpoint ... Push(entry)).
// Pause side (product): ScopedStopTheWorld + ZGenerationYoung::mark_end ->
//   ZMark::End -> ZMark::TryEnd -> HandshakeFlush (world-stopped
//   branch) -> MarkStripe::PublishStack (CHECK never publish an empty mark
//   stripe stack).
//
// ZGC form: Threads::remove runs on_thread_detach while the exiting thread is
// not safepoint-safe (threads.cpp:1089-1104), and try_end flushes only
// non-Java threads (zMark.cpp:954-970), so a pause never observes the
// Create()/Push() window of an exiting owner's local stack.
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <algorithm>
#include <vector>
#include "Heap/z/zHeap.hpp"
#include "Heap/z/zBarrier.inline.hpp"
#include "gc_heap_fixture.hpp"
#include "gc_unittest.hpp"
#include "b09_runtime_fixture.hpp"
#include "Heap/z/zStoreBarrierBuffer.hpp"
#include "Heap/z/zGeneration.hpp"
#include "Heap/z/zMark.hpp"
#include "Heap/z/zMarkStack.hpp"
#include "Mutator/Mutator.h"
#include "Mutator/Mutator.inline.h"
#include "Mutator/MutatorManager.h"
#include "Mutator/ThreadLocal.h"
#include "mark_publication_fixture.hpp"

using namespace MapleRuntime;
using namespace MapleRuntime::GcUnit;

namespace {
template<class Pred> bool WaitFor(Pred pred, int ms)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (!pred()) {
        if (std::chrono::steady_clock::now() >= deadline) { return false; }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}
} // namespace

#if defined(MRT_TESTABLE_INTERNALS)
namespace {
std::atomic<Mutator*> g_armedOwner{nullptr};
std::atomic<bool> g_parked{false};
std::atomic<bool> g_release{false};
std::atomic<int> g_parkedInSaferegion{-1};

void ParkExitingPush()
{
    Mutator* const armed = g_armedOwner.load(std::memory_order_acquire);
    if (armed == nullptr || Mutator::GetMutator() != armed) {
        return;
    }
    // Fire once: the first stack created by this owner after arming.
    g_armedOwner.store(nullptr, std::memory_order_release);
    g_parkedInSaferegion.store(armed->InSaferegion() ? 1 : 0, std::memory_order_release);
    std::fprintf(stderr, "EXIT_DETACH_PARKED between=Create/Push in_saferegion=%d\n",
                 g_parkedInSaferegion.load());
    g_parked.store(true, std::memory_order_release);
    while (!g_release.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    std::fprintf(stderr, "EXIT_DETACH_RESUMED\n");
}


enum class Arm { RaceInWindow, HookDisarmed, FlushAfterDetach };

void RunArm(Arm arm)
{
    B09RuntimeFixture runtime;
    GcHeapFixture heap;
    heap.region0()->reset(PageAge::eden);
    heap.region1()->reset(PageAge::old);
    MarkPublicationFixture marking;
    const bool hookArmed = arm != Arm::HookDisarmed;
    MarkThreadLocalStacks::SetPushCreatedBreakpoint(hookArmed ? &ParkExitingPush : nullptr);
    std::atomic<bool> bufferReady{false};
    size_t pendingBefore = 0;
    size_t localYoungBefore = 0;
    std::thread exiting([&] {
        auto& manager = MutatorManager::Instance();
        Mutator* owner = manager.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
        StackWatermarkSet::on_safepoint(*owner);
        // One buffered store whose previous value is an unmarked young object.
        // The slot is in the young page, so remember() is a no-op.
        auto* buffer = owner->GetGCData().storeBarrierBuffer;
        buffer->add(reinterpret_cast<volatile zpointer*>(heap.heapStart + 16), StoreGoodPointer(heap.obj0));
        pendingBefore = buffer->Pending();
        localYoungBefore = owner->GetGCData().markStacks[0].Population();
        if (hookArmed) { g_armedOwner.store(owner, std::memory_order_release); }
        bufferReady.store(true, std::memory_order_release);
        manager.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    });
    GC_EXPECT_TRUE(WaitFor([&] { return bufferReady.load(std::memory_order_acquire); }, 10000));
    bool parked = false;
    if (hookArmed) {
        parked = WaitFor([] { return g_parked.load(std::memory_order_acquire); }, 10000);
        std::fprintf(stderr, "EXIT_DETACH_STATE parked=%d in_saferegion=%d pending_before=%zu local_young_before=%zu\n",
                     parked, g_parkedInSaferegion.load(), pendingBefore, localYoungBefore);
    }
    bool managementLockHeld = false;
    if (parked) {
        auto& manager = MutatorManager::Instance();
        const bool acquired = manager.TryAcquireMutatorManagementWLock();
        managementLockHeld = !acquired;
        if (acquired) { manager.MutatorManagementWUnlock(); }
    }
    if (arm == Arm::FlushAfterDetach) {
        // Swap order: let detach finish completely before the pause flush.
        g_release.store(true, std::memory_order_release);
    }
    if (arm != Arm::RaceInWindow) {
        exiting.join();
        std::fprintf(stderr, "EXIT_DETACH_JOINED before_pause=1\n");
    }
    std::atomic<bool> worldStopped{false};
    std::atomic<bool> pauseDone{false};
    std::thread pause([&] {
        // Product pauses run on the ZDriver ConcurrentGCThread
        // (concurrentGCThread.cpp:78); SetThreadType attaches native GC TLS
        // data through ThreadLocal::InitializeCleaner (ThreadLocal.h:111).
        ThreadLocal::SetThreadType(ThreadType::GC_THREAD);
        ScopedStopTheWorld stw("EXIT_DETACH young mark-end", false);
        worldStopped.store(true, std::memory_order_release);
        std::fprintf(stderr, "EXIT_DETACH_FLUSH_BEGIN world_stopped=%d\n",
                     MutatorManager::Instance().WorldStopped());
        const bool ended = Heap::GetHeap().young().mark_end();
        std::fprintf(stderr, "EXIT_DETACH_FLUSH_END mark_end=%d\n", ended);
        pauseDone.store(true, std::memory_order_release);
    });
    const bool stoppedWhileParked = WaitFor([&] { return worldStopped.load(std::memory_order_acquire); }, 3000);
    if (arm == Arm::RaceInWindow) {
        std::fprintf(stderr, "EXIT_DETACH_PAUSE_WHILE_EXIT_PARKED world_stopped=%d\n", stoppedWhileParked);
        if (stoppedWhileParked) {
            (void)WaitFor([&] { return pauseDone.load(std::memory_order_acquire); }, 10000);
        }
        g_release.store(true, std::memory_order_release);
        exiting.join();
    }
    pause.join();
    MarkThreadLocalStacks::SetPushCreatedBreakpoint(nullptr);
    auto& young = Heap::GetHeap().young().Mark();
    young.MarkFollow();
    const bool marked = heap.region0()->is_object_marked(from_object(heap.obj0), false);
    std::fprintf(stderr, "EXIT_DETACH_TARGET executed=1 arm=%d hook=%d parked=%d marked_young=%d\n",
                 static_cast<int>(arm), hookArmed, parked, marked);
    // Check only after joining, so a failing assertion cannot strand a thread.
    // The window assertions belong to the race arm alone; the controls assert
    // their own ordering invariants below.
    if (arm == Arm::RaceInWindow && hookArmed) {
        std::fprintf(stderr, "EXIT_DETACH_WINDOW_ASSERT parked=%d safe=%d lock_held=%d\n",
                     parked, g_parkedInSaferegion.load(), managementLockHeld);
        GC_EXPECT_TRUE(parked);
        GC_EXPECT_EQ(g_parkedInSaferegion.load(), 0);
        GC_EXPECT_TRUE(managementLockHeld);
    }
    if (arm == Arm::RaceInWindow) {
        std::fprintf(stderr, "EXIT_DETACH_EXCLUSION_ASSERT stopped_while_parked=%d\n", stoppedWhileParked);
        GC_EXPECT_FALSE(stoppedWhileParked);
    }
    GC_EXPECT_TRUE(worldStopped.load());
    GC_EXPECT_TRUE(pauseDone.load());
    GC_EXPECT_TRUE(marked);
}
} // namespace

// Target arm: the pause meets the exiting owner inside its Create()/Push()
// window. Before the fix the pause completes while the owner is parked
// (in_saferegion=1) and the world-stopped flush publishes the empty stack,
// hitting "never publish an empty mark stripe stack". After the fix the owner
// is parked outside the saferegion (in_saferegion=0), the pause cannot
// complete while it is parked, and after release detach publishes the entry.
GC_OTHER_VM_TEST(ExitDetachMarkEnd, PauseCannotOverlapExitDetachWindow)
{
    RunArm(Arm::RaceInWindow);
}

#endif // MRT_TESTABLE_INTERNALS

// A request queued during contended exit-lock acquisition must complete on
// the active owner, with the in-flight management lock released for its closure.
// Start active so the observed safe state identifies the blocking acquisition
// (HotSpot mutex.cpp:99-110), rather than the initial native state.
GC_OTHER_VM_TEST(ExitDetachMarkEnd, RequestAtActiveTransitionReleasesLock)
{
    B09RuntimeFixture runtime;
    GcHeapFixture heap;
    class ObserveLock final : public HandshakeClosure {
    public:
        ObserveLock() : HandshakeClosure("exit in-flight lock") {}
        bool executed = false;
        bool lockAvailable = false;
        bool active = false;
        bool onOwner = false;
        void do_thread(Mutator* target) override
        {
            executed = true;
            active = !target->InSaferegion();
            onOwner = Mutator::GetMutator() == target;
            auto& manager = MutatorManager::Instance();
            lockAvailable = manager.TryAcquireMutatorManagementWLock();
            if (lockAvailable) { manager.MutatorManagementWUnlock(); }
            std::fprintf(stderr, "EXIT_REQUEST_RESULT executed=1 active=%d owner=%d lock_available=%d\n",
                         active, onOwner, lockAvailable);
        }
    } closure;
    std::atomic<Mutator*> owner{nullptr};
    std::atomic<bool> exitNow{false};
    std::thread exiting([&] {
        auto& manager = MutatorManager::Instance();
        Mutator* current = manager.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
        // Creation starts safe; publish only after becoming active so the
        // next safe state belongs to AcquireMutatorManagementWLockForExit.
        (void)current->LeaveSaferegion();
        StackWatermarkSet::on_safepoint(*current);
        owner.store(current, std::memory_order_release);
        while (!exitNow.load(std::memory_order_acquire)) { std::this_thread::yield(); }
        manager.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    });
    const bool created = WaitFor([&] { return owner.load() != nullptr; }, 10000);
    if (!created) { std::abort(); }
    Mutator* target = owner.load();
    HandshakeOperation request(&closure, target);
    auto& manager = MutatorManager::Instance();
    manager.MutatorManagementWLock();
    exitNow.store(true, std::memory_order_release);
    // The exit path is now blocked acquiring the management lock inside the
    // saferegion (mutex.cpp:99-110 blocking acquisition). Queue a real
    // operation before releasing it, so the request is pending when the owner
    // acquires the lock and restores its active state.
    const bool blocked = WaitFor([&] {
        return target->InSaferegion() && target->GetHandshakeState().observed_safe();
    }, 10000);
    target->GetHandshakeState().add_operation(&request);
    manager.MutatorManagementWUnlock();
    exiting.join();
    std::fprintf(stderr, "EXIT_REQUEST_TARGET executed=1 blocked=%d completed=%d lock_available=%d\n",
                 blocked, request.is_completed(), closure.lockAvailable);
    GC_EXPECT_TRUE(blocked);
    GC_EXPECT_TRUE(request.is_completed());
    GC_EXPECT_TRUE(closure.executed && closure.active && closure.onOwner);
    GC_EXPECT_TRUE(closure.lockAvailable);
}

#if defined(MRT_TESTABLE_INTERNALS)
// Regression for #1224: queue only after the old pre-transition decision
// point has passed. The same ELF must reject that old product ordering.
GC_OTHER_VM_TEST(ExitDetachMarkEnd, LateRequestAtActiveTransitionReleasesLock)
{
    B09RuntimeFixture runtime;
    GcHeapFixture heap;
    class ObserveLock final : public HandshakeClosure {
    public:
        ObserveLock() : HandshakeClosure("exit in-flight lock") {}
        bool executed = false;
        bool lockAvailable = false;
        bool active = false;
        bool onOwner = false;
        void do_thread(Mutator* target) override
        {
            executed = true;
            active = !target->InSaferegion();
            onOwner = Mutator::GetMutator() == target;
            auto& manager = MutatorManager::Instance();
            lockAvailable = manager.TryAcquireMutatorManagementWLock();
            if (lockAvailable) { manager.MutatorManagementWUnlock(); }
            std::fprintf(stderr, "EXIT_LATE_REQUEST_RESULT executed=1 active=%d owner=%d lock_available=%d\n",
                         active, onOwner, lockAvailable);
        }
    } closure;
    std::atomic<Mutator*> owner{nullptr};
    std::atomic<bool> exitNow{false};
    std::thread exiting([&] {
        auto& manager = MutatorManager::Instance();
        Mutator* current = manager.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
        // Publish an active owner: observed_safe=true below must come from
        // exit's contended management-lock acquisition, not initial creation.
        (void)current->LeaveSaferegion();
        StackWatermarkSet::on_safepoint(*current);
        owner.store(current, std::memory_order_release);
        while (!exitNow.load(std::memory_order_acquire)) { std::this_thread::yield(); }
        manager.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    });
    const bool created = WaitFor([&] { return owner.load() != nullptr; }, 10000);
    if (!created) { std::abort(); }
    Mutator* target = owner.load();
    HandshakeOperation request(&closure, target);
    auto& manager = MutatorManager::Instance();
    manager.MutatorManagementWLock();
    exitNow.store(true, std::memory_order_release);
    const bool blocked = WaitFor([&] {
        return target->InSaferegion() && target->GetHandshakeState().observed_safe();
    }, 10000);
    if (!blocked) { std::abort(); }
    // Hold the existing state-transition mutex before allowing acquisition.
    // PublishLeaveSaferegion takes it only for an announced observer, so
    // announce first (Mutator.h:229-248). leave_safe() and the unsafe state
    // are both published before that mutex is taken. In the old shape the
    // request decision precedes leave_safe(); in the ZGC shape
    // (interfaceSupport.inline.hpp:213-220) it follows state restore.
    target->IncObserver();
    target->MutatorLock();
    manager.MutatorManagementWUnlock();
    const bool restoring = WaitFor([&] {
        return !target->GetHandshakeState().observed_safe() && !target->InSaferegion();
    }, 10000);
    if (!restoring) { std::abort(); }
    const bool stillSafe = target->InSaferegion();
    const bool acquired = manager.TryAcquireMutatorManagementWLock();
    if (acquired) { manager.MutatorManagementWUnlock(); }
    target->GetHandshakeState().add_operation(&request);
    std::fprintf(stderr, "EXIT_LATE_REQUEST_WINDOW restoring=%d safe=%d lock_held=%d pending=%d\n",
                 restoring, stillSafe, !acquired, target->GetHandshakeState().operation_pending(&request));
    target->DecObserver();
    target->MutatorUnlock();
    exiting.join();
    std::fprintf(stderr, "EXIT_LATE_REQUEST_TARGET executed=1 blocked=%d completed=%d lock_available=%d\n",
                 blocked, request.is_completed(), closure.lockAvailable);
    GC_EXPECT_TRUE(blocked && restoring && !stillSafe && !acquired);
    GC_EXPECT_TRUE(request.is_completed());
    GC_EXPECT_TRUE(closure.executed && closure.active && closure.onOwner);
    GC_EXPECT_TRUE(closure.lockAvailable);
}

// Control 1: no breakpoint; the exit completes before the pause.
GC_OTHER_VM_TEST(ExitDetachMarkEnd, ControlHookDisarmed)
{
    RunArm(Arm::HookDisarmed);
}

// Control 2: breakpoint reached, released, detach completes, then the pause.
GC_OTHER_VM_TEST(ExitDetachMarkEnd, ControlFlushAfterDetach)
{
    RunArm(Arm::FlushAfterDetach);
}
// zMark.cpp:961-962: a mark-end pause flushes non-Java threads only.
// A still-attached saferegion owner retains its pending store until its own
// handshake/exit, even when mark_end is called by the real pause path.
GC_OTHER_VM_TEST(ExitDetachMarkEnd, PauseDoesNotFlushAttachedMutator)
{
    B09RuntimeFixture runtime;
    GcHeapFixture heap;
    heap.region0()->reset(PageAge::eden);
    heap.region1()->reset(PageAge::old);
    MarkPublicationFixture marking;
    std::atomic<bool> ready{false};
    std::atomic<bool> release{false};
    StoreBarrierBuffer* buffer = nullptr;
    std::thread owner([&] {
        auto& manager = MutatorManager::Instance();
        Mutator* mutator = manager.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
        buffer = mutator->GetGCData().storeBarrierBuffer;
        buffer->add(reinterpret_cast<volatile zpointer*>(heap.heapStart + 16), StoreGoodPointer(heap.obj0));
        ready.store(true, std::memory_order_release);
        while (!release.load(std::memory_order_acquire)) { std::this_thread::yield(); }
        manager.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    });
    const bool reached = WaitFor([&] { return ready.load(std::memory_order_acquire); }, 10000);
    size_t before = 0;
    size_t after = 0;
    bool markedDuringPause = false;
    if (reached) {
        before = buffer->Pending();
        ThreadLocal::SetThreadType(ThreadType::GC_THREAD);
        {
            ScopedStopTheWorld stw("EXIT_DETACH attached owner scope", false);
            (void)Heap::GetHeap().young().mark_end();
            after = buffer->Pending();
            markedDuringPause = heap.region0()->is_object_marked(from_object(heap.obj0), false);
        }
    }
    // The pause advanced the young phase past marking; restore it so the
    // owner's exit flush publishes its buffered entry instead of dropping it.
    (*ZGeneration::young()).set_phase(ZGenerationPhase::Mark);
    release.store(true, std::memory_order_release);
    owner.join();
    std::fprintf(stderr, "EXIT_DETACH_SCOPE_ASSERT reached=%d before=%zu after=%zu marked_in_pause=%d\n",
                 reached, before, after, markedDuringPause);
    GC_EXPECT_TRUE(reached);
    GC_EXPECT_EQ(before, 1U);
    GC_EXPECT_EQ(after, before);
    GC_EXPECT_FALSE(markedDuringPause);
    // The owner's store must survive the pause and become visible to the
    // marking machinery through its own exit flush: after detach, the entry
    // is drainable from the published young stripe stacks.
    std::vector<BaseObject*> drained;
    DrainPublishedMarkObjects(drained);
    const bool published = std::find(drained.begin(), drained.end(), heap.obj0) != drained.end();
    std::fprintf(stderr, "EXIT_DETACH_PUBLISHED_ASSERT drained=%zu contains_obj0=%d\n",
                 drained.size(), published);
    GC_EXPECT_TRUE(published);
}
#endif

#if defined(MRT_TESTABLE_INTERNALS)
// Exit-path in-flight lock versus a pause that has published its request but
// does not own the management lock yet (frontend "Wait mutator list lock
// timeout"). StopTheWorld sets syncTriggered before AcquireMutatorManagementWLock,
// and GlobalPoll() reports it, so the exiting owner that won the lock inside its
// saferegion must release it before processing (interfaceSupport.inline.hpp:215-220
// processes only under the predicate that released the in-flight lock).
GC_OTHER_VM_TEST(ExitDetachMarkEnd, PublishedPauseAtActiveTransitionReleasesLock)
{
    B09RuntimeFixture runtime;
    GcHeapFixture heap;
    std::atomic<Mutator*> owner{nullptr};
    std::atomic<ThreadLocalData*> ownerTls{nullptr};
    std::atomic<bool> exitNow{false};
    std::thread exiting([&] {
        auto& manager = MutatorManager::Instance();
        Mutator* current = manager.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
        (void)current->LeaveSaferegion();
        StackWatermarkSet::on_safepoint(*current);
        ownerTls.store(ThreadLocal::GetThreadLocalData(), std::memory_order_release);
        owner.store(current, std::memory_order_release);
        while (!exitNow.load(std::memory_order_acquire)) { std::this_thread::yield(); }
        manager.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    });
    const bool created = WaitFor([&] { return owner.load() != nullptr; }, 10000);
    if (!created) { std::abort(); }
    Mutator* target = owner.load();
    auto& manager = MutatorManager::Instance();
    manager.MutatorManagementWLock();
    exitNow.store(true, std::memory_order_release);
    // The exit path blocks acquiring the management lock inside its saferegion.
    const bool blocked = WaitFor([&] {
        return target->InSaferegion() && target->GetHandshakeState().observed_safe();
    }, 10000);
    if (!blocked) { std::abort(); }
    // Pin the owner right after it wins the lock: PublishLeaveSaferegion
    // publishes leave_safe() and then takes this mutex, before deciding on
    // requests, only for an announced observer (Mutator.h:229-248).
    target->IncObserver();
    target->MutatorLock();
    manager.MutatorManagementWUnlock();
    const bool restoring = WaitFor([&] {
        return !target->GetHandshakeState().observed_safe() && !target->InSaferegion();
    }, 10000);
    if (!restoring) { std::abort(); }
    const bool acquired = manager.TryAcquireMutatorManagementWLock();
    if (acquired) { manager.MutatorManagementWUnlock(); }
    // A pause requester that is not a mutator: it publishes syncTriggered and
    // then waits for the lock that the exiting owner now holds.
    std::atomic<bool> paused{false};
    std::thread requester([&] {
        ThreadLocal::SetThreadType(ThreadType::GC_THREAD);
        ScopedStopTheWorld stw("EXIT_PUBLISHED_PAUSE requester", false);
        paused.store(true, std::memory_order_release);
    });
    const bool triggered = WaitFor([&] { return manager.SyncTriggered(); }, 10000);
    // The owner's poll is armed, as left by an earlier pause it slept through
    // while blocked; no suspension flag or handshake is queued for it.
    ArmThreadPoll(ownerTls.load(std::memory_order_acquire));
    const bool flagged = target->HasAnySuspensionRequest() || target->GetHandshakeState().has_operation();
    std::fprintf(stderr, "EXIT_PUBLISHED_PAUSE_WINDOW restoring=%d lock_held=%d triggered=%d flagged=%d\n",
                 restoring, !acquired, triggered, flagged);
    target->DecObserver();
    target->MutatorUnlock();
    const bool completed = WaitFor([&] { return paused.load(std::memory_order_acquire); }, 20000);
    std::fprintf(stderr, "EXIT_PUBLISHED_PAUSE_RESULT pause_completed=%d\n", completed);
    if (!completed) { std::abort(); }
    requester.join();
    exiting.join();
    GC_EXPECT_TRUE(restoring && !acquired && triggered && !flagged);
    GC_EXPECT_TRUE(completed);
    GC_EXPECT_FALSE(manager.SyncTriggered());
}
#endif
