// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

// Standalone Linux test. Link against the global-export runtime with the
// CJThread schedule target's include paths and definitions. Run under timeout.
#ifdef NDEBUG
#error "This test requires assertions"
#endif
#include <cassert>
#include <cstdio>
#include <thread>
#include "schedule_impl.h"

extern "C" CJThread* ProcessorSearchingSteal(unsigned long long now);

namespace {
Schedule schedule{};
Processor processors[3]{};
Thread carriers[3]{};
CJThread tasks[3]{};
CJThread child{};
unsigned sleeps = 0;
bool progressing = true;

void Select(unsigned index)
{
    ScheduleSet(&schedule);
    CJThreadSet(&tasks[index]);
}
} // namespace

// Advance exactly one local dispatch between the two steal passes.
extern "C" int usleep(useconds_t delay)
{
    assert(delay == 1);
    ++sleeps;
    if (progressing) {
        ++processors[0].localHandoffs;
    }
    return 0;
}

int main()
{
    int rc = ScheduleGetTlsHookRegister([] {
        static thread_local uintptr_t slots[PREEMPT_REQUEST_OFFSET + 1]{};
        return slots;
    });
    assert(rc == 0);
    schedule.state = SCHEDULE_RUNNING;
    schedule.scheduleType = SCHEDULE_DEFAULT;
    schedule.schdProcessor.processorGroup = processors;
    schedule.schdProcessor.processorNum = 3;
    auto& pool = schedule.schdThread;
    pthread_mutex_init(&pool.mutex, nullptr);
    DulinkInit(&pool.threadHead);
    for (unsigned i = 0; i < 3; ++i) {
        processors[i].state = PROCESSOR_RUNNING;
        processors[i].schedule = &schedule;
        processors[i].thread = &carriers[i];
        carriers[i].processor = &processors[i];
        tasks[i].thread = &carriers[i];
    }
    SemaphoreInit(&carriers[2].sem, 0, 0);

    // A parallel burst ends with two registered thieves and one busy owner.
    auto& searching = pool.searchingNum;
    searching = 2;
    carriers[1].isSearching = carriers[2].isSearching = true;
    processors[0].cjthreadNext = &child;
    Select(2);
    assert(ProcessorSearchingSteal(0) == nullptr);
    assert(!carriers[2].isSearching && searching == 1);
    std::thread excess([] {
        Select(2);
        assert(ProcessorStopWithLastCheck() == 0);
    });
    for (;;) {
        pthread_mutex_lock(&pool.mutex);
        bool parked = pool.freeNum == 1;
        pthread_mutex_unlock(&pool.mutex);
        if (parked) {
            break;
        }
        std::this_thread::yield();
    }
    Select(1);
    assert(ProcessorSearchingSteal(0) == nullptr);
    assert(carriers[1].isSearching && searching == 1 && sleeps == 2);
    progressing = false;
    assert(ProcessorSearchingSteal(0) == &child && searching == 0);

    // Publication after the last decrement wakes the parked carrier.
    processors[0].cjthreadNext = &child;
    ProcessorWake(&schedule, nullptr);
    excess.join();
    Select(2);
    assert(searching == 1 && carriers[2].isSearching);
    assert(ProcessorSearchingSteal(0) == &child && searching == 0);

    // A late handoff gets one probe before it is stolen from a stalled owner.
    g_scheduleManager.check[PROCESSOR_TIMER_HOOK] = [](Processor* peer, unsigned long long*, bool*) {
        if (peer == &processors[0]) {
            peer->cjthreadNext = &child;
        }
        return 0;
    };
    sleeps = 0;
    assert(ProcessorSearchingSteal(0) == nullptr && sleeps == 0 && searching == 1);
    g_scheduleManager.check[PROCESSOR_TIMER_HOOK] = nullptr;
    assert(ProcessorSearchingSteal(0) == &child && sleeps == 1 && searching == 0);

    // Publish to an already scanned slot during the final timer pass.
    // The producer relies on the searcher that is about to drop 1 -> 0.
    Select(1);
    assert(ProcessorRelease() == 0);
    Select(2);
    g_scheduleManager.check[PROCESSOR_TIMER_HOOK] = [](Processor* peer, unsigned long long*, bool*) {
        if (peer == &processors[0]) {
            schedule.lastCJThread = &child;
            ProcessorWake(&schedule, nullptr);
        }
        return 0;
    };
    sleeps = 0;
    assert(ProcessorSearchingSteal(0) == nullptr && sleeps == 0 && searching == 0);
    g_scheduleManager.check[PROCESSOR_TIMER_HOOK] = nullptr;
    assert(ProcessorStopWithLastCheck() == 0);
    assert(searching == 1 && carriers[2].isSearching);
    assert(ProcessorCJThreadGet() == &child && searching == 0);
    SemaphoreDestroy(&carriers[2].sem);
    pthread_mutex_destroy(&pool.mutex);
    std::puts("scheduler searchers passed");
}
