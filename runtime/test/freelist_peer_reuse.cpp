// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

// Standalone Linux test. Link against the global-export runtime with the
// CJThread schedule target's include paths and definitions, and -lpthread -ldl.
#ifdef NDEBUG
#error "This test requires assertions"
#endif
#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <set>
#include <thread>
#include <unistd.h>
#include <vector>
#include "schedule_impl.h"

namespace {

void InitTestSchedule(Schedule& schedule, Processor* procs, unsigned int n)
{
    std::memset(&schedule, 0, sizeof(schedule));
    schedule.state.store(SCHEDULE_RUNNING, std::memory_order_relaxed);
    schedule.scheduleType = SCHEDULE_DEFAULT;
    schedule.schdProcessor.processorGroup = procs;
    schedule.schdProcessor.processorNum = n;
    assert(pthread_mutex_init(&schedule.schdCJThread.gfreelist.gfreeLock, nullptr) == 0);
    DulinkInit(&schedule.schdCJThread.gfreelist.gfreeList);
    schedule.schdCJThread.gfreelist.freeCJThreadNum.store(0, std::memory_order_relaxed);
    for (unsigned int i = 0; i < n; ++i) {
        assert(ProcessorInit(&schedule, &procs[i], i + 1) == 0);
        procs[i].state.store(PROCESSOR_IDLE, std::memory_order_relaxed);
    }
    procs[0].state.store(PROCESSOR_RUNNING, std::memory_order_relaxed);
}

void DestroyTestSchedule(Schedule& schedule, Processor* procs, unsigned int n)
{
    for (unsigned int i = 0; i < n; ++i) {
        QueueDestroy(&procs[i].runq);
        assert(PthreadSpinDestroy(&procs[i].lock) == 0);
    }
    pthread_mutex_destroy(&schedule.schdCJThread.gfreelist.gfreeLock);
}

// Idle peer transfers its full list (up to half-capacity) in one batch;
// running peer splits half to keep local headroom.
void CheckPeerBatchStealIdleAndRunning()
{
    Schedule schedule{};
    Processor procs[4]{};
    InitTestSchedule(schedule, procs, 4);
    procs[0].freelist.stealCursor.store(1, std::memory_order_relaxed);

    CJThread idleCarriers[10]{};
    for (auto& c : idleCarriers) {
        c.schedule = &schedule;
        ProcessorFreelistPut(&procs[1], &c);
    }
    procs[1].state.store(PROCESSOR_IDLE, std::memory_order_relaxed);

    CJThread runCarriers[8]{};
    for (auto& c : runCarriers) {
        c.schedule = &schedule;
        ProcessorFreelistPut(&procs[2], &c);
    }
    procs[2].state.store(PROCESSOR_RUNNING, std::memory_order_relaxed);

    std::set<CJThread*> seen;
    CJThread* first = ProcessorFreelistGet(&procs[0]);
    assert(first != nullptr);
    assert(seen.insert(first).second);
    // Idle P1 donated all 10 carriers (1 returned + 9 moved into P0).
    assert(procs[1].freelist.cjthreadNum.load() == 0);
    assert(procs[0].freelist.cjthreadNum.load() == 9);

    for (int i = 0; i < 9; ++i) {
        CJThread* c = ProcessorFreelistGet(&procs[0]);
        assert(c != nullptr);
        assert(seen.insert(c).second);
    }
    assert(procs[0].freelist.cjthreadNum.load() == 0);

    // Next miss steals half (4) from running P2 (1 returned + 3 moved into P0).
    CJThread* fromRun = ProcessorFreelistGet(&procs[0]);
    assert(fromRun != nullptr);
    assert(seen.insert(fromRun).second);
    assert(procs[2].freelist.cjthreadNum.load() == 4);
    assert(procs[0].freelist.cjthreadNum.load() == 3);

    // Draining the rest reclaims every remaining carrier exactly once.
    while (CJThread* c = ProcessorFreelistGet(&procs[0])) {
        assert(seen.insert(c).second);
    }
    assert(seen.size() == 18);
    assert(procs[2].freelist.cjthreadNum.load() == 0);
    assert(ProcessorFreelistGet(&procs[0]) == nullptr);

    DestroyTestSchedule(schedule, procs, 4);
}

// Coldest spare slots are stolen before a peer's hottest recent slot.
void CheckPeerSpareAndRecentPriority()
{
    Schedule schedule{};
    Processor procs[3]{};
    InitTestSchedule(schedule, procs, 3);
    procs[0].freelist.stealCursor.store(1, std::memory_order_relaxed);

    CJThread r{}, s0{}, s1{}, s2{};
    procs[1].freelist.recent.store(&r, std::memory_order_relaxed);
    procs[1].freelist.spare[0].store(&s0, std::memory_order_relaxed);
    procs[1].freelist.spare[1].store(&s1, std::memory_order_relaxed);
    procs[1].freelist.spare[2].store(&s2, std::memory_order_relaxed);

    assert(ProcessorFreelistGet(&procs[0]) == &s2);
    assert(ProcessorFreelistGet(&procs[0]) == &s1);
    assert(ProcessorFreelistGet(&procs[0]) == &s0);
    assert(ProcessorFreelistGet(&procs[0]) == &r);
    assert(ProcessorFreelistGet(&procs[0]) == nullptr);

    DestroyTestSchedule(schedule, procs, 3);
}

// During SCHEDULE_SUSPENDING, ProcessorFreelistGet drains only the target
// processor and never steals from peers.
void CheckSuspendDisablesPeerSteal()
{
    Schedule schedule{};
    Processor procs[3]{};
    InitTestSchedule(schedule, procs, 3);

    CJThread inList{}, inSpare{}, inRecent{};
    inList.schedule = &schedule;
    ProcessorFreelistPut(&procs[1], &inList);
    procs[1].freelist.spare[0].store(&inSpare, std::memory_order_relaxed);
    procs[1].freelist.recent.store(&inRecent, std::memory_order_relaxed);

    schedule.state.store(SCHEDULE_SUSPENDING, std::memory_order_release);
    assert(ProcessorFreelistGet(&procs[0]) == nullptr);

    // P1 itself still drains every slot cleanly.
    std::set<CJThread*> drained;
    while (CJThread* c = ProcessorFreelistGet(&procs[1])) {
        assert(drained.insert(c).second);
    }
    assert(drained.size() == 3);
    assert(drained.count(&inList) == 1);
    assert(drained.count(&inSpare) == 1);
    assert(drained.count(&inRecent) == 1);

    DestroyTestSchedule(schedule, procs, 3);
}

// Concurrent cross-processor retirement + producer stealing + lock-order stress
// (acquiring processor locks in ascending index order like ScheduleLockAll).
void CheckConcurrentStealAndLockOrderStress()
{
    constexpr unsigned int kProcs = 6;
    constexpr unsigned int kCarriers = 192;
    constexpr unsigned int kRounds = 40;

    Schedule schedule{};
    Processor procs[kProcs]{};
    InitTestSchedule(schedule, procs, kProcs);

    std::vector<CJThread> pool(kCarriers);
    for (auto& c : pool) {
        c.schedule = &schedule;
    }

    // Seed carriers across worker processors P1..P5 to mimic barrier retirement.
    for (unsigned int i = 0; i < kCarriers; ++i) {
        Processor& peer = procs[1 + (i % (kProcs - 1))];
        if (peer.freelist.recent.load(std::memory_order_relaxed) == nullptr) {
            peer.freelist.recent.store(&pool[i], std::memory_order_relaxed);
        } else {
            ProcessorFreelistPut(&peer, &pool[i]);
        }
    }

    std::atomic<bool> stopLocker{false};
    std::thread lockOrderChecker([&] {
        while (!stopLocker.load(std::memory_order_relaxed)) {
            // Same ascending index lock order as ScheduleLockAll.
            for (unsigned int i = 0; i < kProcs; ++i) {
                PthreadSpinLock(&procs[i].lock);
            }
            for (unsigned int i = 0; i < kProcs; ++i) {
                PthreadSpinUnlock(&procs[i].lock);
            }
            sched_yield();
        }
    });

    // Producer on P0 repeatedly claims all kCarriers and fans them out to P1..P5
    // to retire concurrently — zero carriers may be lost or duplicated.
    for (unsigned int round = 0; round < kRounds; ++round) {
        std::vector<CJThread*> claimed;
        claimed.reserve(kCarriers);
        std::set<CJThread*> unique;
        while (claimed.size() < kCarriers) {
            if (CJThread* c = ProcessorFreelistGet(&procs[0])) {
                assert(unique.insert(c).second);
                claimed.push_back(c);
            } else {
                sched_yield();
            }
        }
        assert(unique.size() == kCarriers);

        // Retire claimed carriers concurrently on worker threads P1..P5.
        std::vector<std::thread> workers;
        workers.reserve(kProcs - 1);
        for (unsigned int w = 1; w < kProcs; ++w) {
            workers.emplace_back([&, w] {
                procs[w].state.store(PROCESSOR_RUNNING, std::memory_order_relaxed);
                for (unsigned int i = w - 1; i < kCarriers; i += (kProcs - 1)) {
                    CJThread* c = claimed[i];
                    CJThread* displaced = procs[w].freelist.recent.exchange(c);
                    if (displaced != nullptr) {
                        for (auto& slot : procs[w].freelist.spare) {
                            CJThread* empty = nullptr;
                            if (slot.compare_exchange_strong(empty, displaced)) {
                                displaced = nullptr;
                                break;
                            }
                        }
                    }
                    if (displaced != nullptr) {
                        ProcessorFreelistPut(&procs[w], displaced);
                    }
                }
                procs[w].state.store(PROCESSOR_IDLE, std::memory_order_relaxed);
            });
        }
        for (auto& t : workers) {
            t.join();
        }
    }

    stopLocker.store(true, std::memory_order_relaxed);
    lockOrderChecker.join();

    // Final drain must recover all kCarriers exactly once.
    std::set<CJThread*> finalSet;
    while (CJThread* c = ProcessorFreelistGet(&procs[0])) {
        assert(finalSet.insert(c).second);
    }
    assert(finalSet.size() == kCarriers);

    DestroyTestSchedule(schedule, procs, kProcs);
}

// Verify stack guard birth invariant & StableStackReset survive cross-processor
// carrier reuse with stackProtect enabled.
void CheckStackGuardPreservedAcrossPeerReuse()
{
    Schedule schedule{};
    Processor procs[2]{};
    InitTestSchedule(schedule, procs, 2);
    schedule.schdCJThread.stackSize = 128 * 1024;
    schedule.schdCJThread.stackProtect = true;
    schedule.schdCJThread.stackGrow = true;

    StackAttr stackAttr{};
    stackAttr.stackSizeAlign = schedule.schdCJThread.stackSize;
    stackAttr.stackGrow = true;
    ArgAttr argAttr{};

    // Allocate a real carrier with stackProtect=true on P0, then retire it on P1.
    CJThread* orig = CJThreadAlloc(&schedule, &argAttr, &stackAttr, NO_BUF);
    assert(orig != nullptr);
    orig->schedule = &schedule;
    char* const origTop = orig->stack.stackTopAddr;
    char* const origGuard = orig->stack.stackGuard;
    char* const origProtect = orig->stack.protectAddr;
    assert(origTop != nullptr);
    assert(origProtect == origTop - SchedulePageSize());
    assert(origGuard > origTop);

    // Park on peer P1, then allocate via P0 (must steal orig from P1 and keep guard).
    ProcessorFreelistPut(&procs[1], orig);
    CJThread* reused = ProcessorFreelistGet(&procs[0]);
    assert(reused == orig);
    assert(reused->stack.stackTopAddr == origTop);
    assert(reused->stack.stackGuard == origGuard);
    assert(reused->stack.protectAddr == origProtect);
    assert(reused->stack.stackGuardExpanded == false);
    assert(reused->stack.stackSize == schedule.schdCJThread.stackSize);

    CJThreadMemFree(reused);
    DestroyTestSchedule(schedule, procs, 2);
}

} // namespace

int main()
{
    CheckPeerBatchStealIdleAndRunning();
    CheckPeerSpareAndRecentPriority();
    CheckSuspendDisablesPeerSteal();
    CheckConcurrentStealAndLockOrderStress();
    CheckStackGuardPreservedAcrossPeerReuse();
    std::puts("freelist_peer_reuse passed");
    return 0;
}
