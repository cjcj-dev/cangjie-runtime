// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

// Standalone Linux test. Link against the global-export runtime with the
// CJThread schedule target's include paths and definitions, and -ldl. Run under timeout.
#ifdef NDEBUG
#error "This test requires assertions"
#endif
#include <cassert>
#include <cerrno>
#include <climits>
#include <cstdio>
#include <dlfcn.h>
#include <thread>
#include <unistd.h>
#include "schedule_impl.h"

extern "C" CJThread* ProcessorSearchingSteal(unsigned long long now);

namespace {
Schedule schedule{};
Processor processors[3]{};
Thread carriers[3]{};
CJThread tasks[3]{};
CJThread child{};
CJThread backlog[16]{};
unsigned sleeps = 0;
bool progressing = true;
bool pushOnSleep = false;
std::atomic<bool> creating{false};
std::atomic<bool> sleeping{false};
bool parkFirst = false;
bool interruptEntry = false;

void Select(unsigned index)
{
    ScheduleSet(&schedule);
    CJThreadSet(&tasks[index]);
}

void WaitForPark()
{
    while (!sleeping.load()) {
        std::this_thread::yield();
    }
    assert(schedule.schdThread.freeNum == 1);
}

void CheckConcurrentPark(ScheduleState state, bool publishFirst)
{
    auto& pool = schedule.schdThread;
    schedule.state = state;
    schedule.schdCJThread.stackSize = 1024 * 1024;
    pool.stackSize = THSTACK_SIZE_DEFAULT;
    schedule.lastCJThread = &child;
    carriers[2].state = THREAD_RUNNING;
    creating = false;
    parkFirst = publishFirst;
    if (!parkFirst) {
        // Hold the carrier between its last check and pool publication.
        pthread_mutex_lock(&pool.mutex);
    }
    std::thread last([] {
        Select(2);
        while (!creating.load()) {
            std::this_thread::yield();
        }
        assert(ProcessorStopWithLastCheck() == 0);
    });
    ProcessorWake(&schedule, &processors[1]);
    if (!parkFirst) {
        assert(pool.searchingNum == 0 && pool.freeNum == 0);
        pthread_mutex_unlock(&pool.mutex);
    }
    last.join();
    Select(2);
    assert(pool.freeNum == 0 && pool.searchingNum == 1 && carriers[2].isSearching);
    assert(schedule.schdProcessor.freeNum == 1 && ProcessorGet()->thread == &carriers[2]);
    assert(ProcessorCJThreadGet() == &child && pool.searchingNum == 0);
    assert(ProcessorRelease() == 0);
    assert(ThreadBindProcessor(&processors[2]) == &processors[2]);
    schedule.state = SCHEDULE_RUNNING;
}

void CheckBrokenSlot()
{
    auto& pool = schedule.schdThread;
    std::thread last([] {
        Select(2);
        assert(ProcessorStopWithLastCheck() == 0);
    });
    WaitForPark();
    processors[1].thread = &carriers[1];
    ProcessorWake(&schedule, &processors[1]);
    last.join();
    assert(processors[1].thread == &carriers[1] && processors[1].state == PROCESSOR_RUNNING);
    assert(processors[2].thread == &carriers[2] && schedule.schdProcessor.freeNum == 0);
    assert(pool.searchingNum == 1 && carriers[2].isSearching);
    Select(2);
    assert(ProcessorSearchingSteal(0) == nullptr && pool.searchingNum == 0);
    processors[1].thread = nullptr;
    ProcessorFree(&schedule, &processors[1]);
}

void CheckFailedWake()
{
    auto& pool = schedule.schdThread;
    auto& idle = processors[1];
    auto& carrier = carriers[1];
    assert(idle.state == PROCESSOR_IDLE && pool.freeNum == 0);

    // An inconsistent binding must not consume the search reservation.
    idle.thread = &carrier;
    ProcessorWake(&schedule, &idle);
    assert(pool.searchingNum == 0 && idle.thread == &carrier);
    idle.thread = nullptr;
    ProcessorFree(&schedule, &idle);

    // Force ThreadAlloc to fail mapping the new carrier's CJThread0 stack.
    schedule.schdCJThread.stackSize = SIZE_MAX;
    ProcessorWake(&schedule, &idle);
    assert(pool.searchingNum == 0 && idle.state == PROCESSOR_IDLE);
    assert(schedule.schdProcessor.freeNum == 1 && idle.thread == nullptr);
    schedule.schdCJThread.stackSize = 0;

    for (auto state : {SCHEDULE_RUNNING, SCHEDULE_SUSPENDING}) {
        CheckConcurrentPark(state, true);
        CheckConcurrentPark(state, false);
    }
    CheckBrokenSlot();

    // EOVERFLOW leaves the binding and reservation with the published carrier.
    assert(SemaphoreInit(&carrier.sem, 0, SEM_VALUE_MAX) == 0);
    DulinkAdd(&carrier.link2schd, &pool.threadHead);
    ++pool.freeNum;
    ProcessorWake(&schedule, &idle);
    assert(pool.searchingNum == 1 && carrier.isSearching);
    assert(idle.thread == &carrier && carrier.processor == &idle);
    assert(idle.state == PROCESSOR_RUNNING && pool.freeNum == 0);
    Select(1);
    assert(ProcessorSearchingSteal(0) == nullptr && pool.searchingNum == 0);
    assert(ProcessorRelease() == 0);

    // A non-searching bind owns no reservation, even on the same failure.
    DulinkAdd(&carrier.link2schd, &pool.threadHead);
    ++pool.freeNum;
    pool.searchingNum = 1;
    assert(ProcessorAlloc(&schedule, &idle) == &idle);
    assert(ThreadAllocBindProcessor(&idle, false));
    assert(pool.searchingNum == 1 && pool.freeNum == 0 && !carrier.isSearching);
    assert(idle.thread == &carrier && carrier.processor == &idle);
    pool.searchingNum = 0;
    assert(SemaphoreDestroy(&carrier.sem) == 0);
}

void CheckEntryShutdown(ScheduleState state)
{
    auto& carrier = carriers[1];
    auto& processor = processors[1];
    schedule.state = state;
    tasks[1].schedule = &schedule;
    carrier.cjthread0 = &tasks[1];
    carrier.isSearching = true;
    schedule.schdThread.searchingNum = 1;
    interruptEntry = true;
    assert(SemaphoreInit(&carrier.sem, 0, 1) == 0);
    std::thread worker(ThreadEntry, &carrier);
    worker.join();
    assert(!interruptEntry && sem_trywait(&carrier.sem.sem) == -1 && errno == EAGAIN);
    assert(!carrier.isSearching && schedule.schdThread.searchingNum == 0);
    assert(processor.state == PROCESSOR_EXITING && processor.thread == nullptr && carrier.processor == nullptr);
    assert(SemaphoreDestroy(&carrier.sem) == 0);
    processor.state = PROCESSOR_RUNNING;
    processor.thread = &carrier;
    carrier.processor = &processor;
}

void CheckRunqStealImmediate()
{
    auto& searching = schedule.schdThread.searchingNum;
    progressing = true;

    // A parallel fan-out in runq (15 tasks <= old maxBacklog 32) must steal
    // half immediately on Round 0 with zero usleep backoff.
    for (unsigned i = 0; i < 15; ++i) {
        assert(QueuePushTail(&processors[0].runq, &backlog[i]) == 0);
    }
    processors[0].cjthreadNext = &child;
    Select(1);
    sleeps = 0;
    assert(ProcessorSearchingSteal(0) == &backlog[0]);
    assert(sleeps == 0 && searching == 0 && !carriers[1].isSearching);
    assert(QueueLength(&processors[0].runq) == 7);
    assert(QueueLength(&processors[1].runq) == 7);
    while (QueuePopHead(&processors[0].runq) != nullptr) {}
    while (QueuePopHead(&processors[1].runq) != nullptr) {}

    // A single-task FIFO item (final steal-tree wave) must also steal
    // immediately on Round 0 with zero usleep backoff.
    assert(QueuePushTail(&processors[0].runq, &backlog[0]) == 0);
    sleeps = 0;
    assert(ProcessorSearchingSteal(0) == &backlog[0]);
    assert(sleeps == 0 && searching == 0 && !carriers[1].isSearching);
    assert(QueueLength(&processors[0].runq) == 0);
    assert(processors[0].cjthreadNext.exchange(nullptr) == &child);

    // A FIFO burst arriving after an empty Round 0 (deferred == false) must
    // be stolen on Round 1 instead of being deferred for another scan.
    searching = PROCESSOR_STEAL_SLEEP_THRESHOLD + 1;
    carriers[1].isSearching = true;
    pushOnSleep = true;
    sleeps = 0;
    assert(ProcessorSearchingSteal(0) == &backlog[0]);
    assert(sleeps == 1 && !pushOnSleep);
    assert(searching == PROCESSOR_STEAL_SLEEP_THRESHOLD && !carriers[1].isSearching);
    assert(QueueLength(&processors[0].runq) == 1);
    while (QueuePopHead(&processors[0].runq) != nullptr) {}
    searching = 0;
}

void CheckShutdown(ScheduleState state)
{
    auto& searching = schedule.schdThread.searchingNum;
    Select(2);
    schedule.state = state;
    processors[0].cjthreadNext = &child;
    assert(ProcessorSearchingSteal(0) == nullptr);
    assert(searching == 0 && !carriers[2].isSearching);

    // Shutdown claims idle processors without updating freeNum. Pending
    // work must not keep the last carrier from reaching ThreadStop.
    processors[0].state = processors[1].state = PROCESSOR_EXITING;
    schedule.schdProcessor.freeNum = 2;
    std::thread last([] {
        Select(2);
        assert(ProcessorStopWithLastCheck() == 0);
    });
    WaitForPark();
    assert(processors[2].state == PROCESSOR_EXITING && searching == 0);
    ProcessorWake(&schedule, nullptr);
    assert(searching == 0);

    // Also cross the state transition after the wake's entry check.
    schedule.state = SCHEDULE_RUNNING;
    std::thread producer([] { ProcessorWake(&schedule, nullptr); });
    while (searching.load() == 0) {
        std::this_thread::yield();
    }
    schedule.state = state;
    producer.join();
    assert(searching == 0);

    // Resume the parked test carrier without entering the OS exit trampoline.
    schedule.state = SCHEDULE_RUNNING;
    processors[0].state = processors[1].state = processors[2].state = PROCESSOR_RUNNING;
    schedule.schdProcessor.freeNum = 0;
    ThreadAllocBindProcessor(&processors[2], false);
    last.join();
    assert(searching == 0);
}
} // namespace

// Wait for the parking carrier to finish its post-publication check before
// failing creation. Also interrupt the first wait of a newly started carrier.
extern "C" int sem_wait(sem_t* sem)
{
    static auto wait = reinterpret_cast<decltype(&sem_wait)>(dlsym(RTLD_NEXT, "sem_wait"));
    if (sem == &carriers[2].sem.sem) {
        sleeping = true;
        int result = wait(sem);
        sleeping = false;
        return result;
    }
    if (sem == &carriers[1].sem.sem && interruptEntry) {
        interruptEntry = false;
        errno = EINTR;
        return -1;
    }
    return wait(sem);
}

// Fail only the runtime's carrier creation, after its empty-pool lookup.
extern "C" int pthread_create(pthread_t* id, const pthread_attr_t* attr, void* (*start)(void*), void* arg) noexcept
{
    if (start != ThreadEntry) {
        static auto create = reinterpret_cast<decltype(&pthread_create)>(dlsym(RTLD_NEXT, "pthread_create"));
        return create(id, attr, start, arg);
    }
    assert(schedule.schdThread.searchingNum == 1 && !creating.exchange(true));
    if (parkFirst) {
        WaitForPark();
    } else {
        while (carriers[2].state != THREAD_INIT) {
            std::this_thread::yield();
        }
    }
    return EAGAIN;
}

// Advance exactly one local dispatch between the two steal passes.
extern "C" int usleep(useconds_t delay)
{
    assert(delay == 1);
    ++sleeps;
    if (progressing) {
        ++processors[0].localHandoffs;
    }
    if (pushOnSleep) {
        pushOnSleep = false;
        assert(QueuePushTail(&processors[0].runq, &backlog[0]) == 0);
        assert(QueuePushTail(&processors[0].runq, &backlog[1]) == 0);
    }
    return 0;
}

int main()
{
    alarm(5);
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
        assert(QueueInit(&processors[i].runq, PROCESSOR_QUEUE_CAPACITY) == 0);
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
    WaitForPark();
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
    CheckFailedWake();
    CheckRunqStealImmediate();
    progressing = true;
    CheckEntryShutdown(SCHEDULE_EXITING);
    CheckEntryShutdown(SCHEDULE_EXITED);
    CheckShutdown(SCHEDULE_EXITING);
    CheckShutdown(SCHEDULE_EXITED);
    for (unsigned i = 0; i < 3; ++i) {
        QueueDestroy(&processors[i].runq);
    }
    SemaphoreDestroy(&carriers[2].sem);
    pthread_mutex_destroy(&pool.mutex);
    std::puts("scheduler searchers passed");
}
