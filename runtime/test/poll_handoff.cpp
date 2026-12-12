// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

// Standalone Linux test with the schedule target's includes and definitions.
#ifdef NDEBUG
#error "This test requires assertions"
#endif
#include <cassert>
#include <cstdio>
#include "schedule_impl.h"
#include "schdpoll.h"

int main()
{
    assert(ScheduleGetTlsHookRegister([] {
        static thread_local uintptr_t slots[PREEMPT_REQUEST_OFFSET + 1]{};
        return slots;
    }) == 0);
    Schedule schedule{};
    schedule.state = SCHEDULE_RUNNING;
    schedule.scheduleType = SCHEDULE_DEFAULT;
    ScheduleSet(&schedule);
    Processor owner{};
    owner.state = PROCESSOR_RUNNING;
    owner.schedule = &schedule;
    schedule.schdProcessor.processorGroup = &owner;
    schedule.schdProcessor.processorNum = 1;
    pthread_mutex_init(&schedule.schdCJThread.mutex, nullptr);
    DulinkInit(&schedule.schdCJThread.runq);

    CJThread first{}, second{};
    first.schedule = second.schedule = &schedule;
    first.pollOwner = second.pollOwner = &owner;
    CJThreadHandle batch[] = {&first, &second};
    // A monitor with no current CJThread publishes two completions.
    assert(CJThreadAddBatch(batch, 2) == 0);
    assert(ProcessorCJhreadNextRead(&owner) == &first);
    assert(ProcessorGlobalRead(&schedule, false) == &second);
    assert(!ScheduleAnyCJThread(&schedule));

    owner.state = PROCESSOR_IDLE;
    batch[0] = &first;
    assert(CJThreadAddBatch(batch, 1) == 0);
    assert(ProcessorGlobalRead(&schedule, false) == &first);
    assert(!ScheduleAnyCJThread(&schedule));

    SchdpollDesc pd{};
    pd.cjthread.readWaiter = PD_READY;
    assert(SchdpollWait(&pd, SHCDPOLL_READ));
    assert(pd.cjthread.readWaiter == PD_NOWAIT);
    assert(SchdpollReady(&pd, SHCDPOLL_READ, false) == nullptr);
    assert(!SchdpollWait(&pd, SHCDPOLL_READ));
    assert(SchdpollReady(&pd, SHCDPOLL_READ, true) == nullptr);
    assert(pd.cjthread.readWaiter == PD_CLOSING);
    pthread_mutex_destroy(&schedule.schdCJThread.mutex);
    std::puts("poll handoff passed");
}
