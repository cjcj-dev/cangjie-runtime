// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include <cstdio>
#include <sched.h>
#include <unistd.h>
#include <ctime>
#include "schedule_impl.h"
#include "securec.h"
#include "schdpoll.h"
#include "basetime.h"
#include "log.h"
#include "Mutator/ThreadLocal.h"
#if defined(CANGJIE_SANITIZER_SUPPORT)
#include "Sanitizer/SanitizerInterface.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* ProcessorThreadExit sleep_time */
const int PROCESSOR_RELEASE_SLEEP_TIME = 10;
/* undefault schedule processor_cjthread_get round number */
const int PROCESSOR_CJTHREAD_GET_ROUND_NUM = 20;

unsigned int g_randSeed = 0;

int ProcessorGlobalWrite(struct CJThread *cjthreadList[], unsigned int num)
{
    struct Dulink tempDulink;
    struct Schedule *sch;
    unsigned long length;
    unsigned long i;
    void *buf[PROCESSOR_QUEUE_CAPACITY];
    struct Processor *processor;

    processor = ProcessorGet();
    sch = static_cast<struct Schedule *>(processor->schedule);
    DulinkInit(&tempDulink);

    // Get 1/4 from the local queue and put it into the global queue.
    length = QueueLength(&processor->runq) / GLOBAL_ADD_RATIO;
    if (length != 0) {
        length = QueuePopHeadBatch(&processor->runq, buf, length);
    }

    // To reduce the occupation time of schdCJThread.mutex, use tempDulink to temporarily
    // store the file, and then move the file to runq.
    for (i = 0; i < length; i++) {
        DulinkPushtail(&tempDulink, buf[i]);
    }

    for (i = 0; i < num; i++) {
        DulinkPushtail(&tempDulink, cjthreadList[i]);
    }

    // Add to the global queue of the schedule.
    pthread_mutex_lock(&sch->schdCJThread.mutex);
    DulinkMove(&sch->schdCJThread.runq, &tempDulink, 0);
    sch->schdCJThread.num += (length + num);
    pthread_mutex_unlock(&sch->schdCJThread.mutex);

    return 0;
}

/* Add the cjthread to the processor's run queue. */
int ProcessorLocalWriteBatch(struct CJThread **cjthread, unsigned int num)
{
    int ret;
    struct Queue *runq;
    unsigned int pushNum;
    struct Processor *processor;

    processor = ProcessorGet();
    runq = &processor->runq;
    pushNum = QueuePushTailBatch(runq, reinterpret_cast<void **>(cjthread), num);
    if (pushNum == num) {
        return 0;
    }

    // If add to local queue fail, add to global queue
    ret = ProcessorGlobalWrite(cjthread + pushNum, num - pushNum);
    if (ret) {
        LOG_ERROR(ret, "write global queue failed!");
        return ret;
    }

    return 0;
}

/* Bulk fetching schedulable cjthreads from the global queue */
struct CJThread *ProcessorGlobalRead(void *schedule, bool batch)
{
    struct ScheduleCJThread *schdCJThread;
    struct Dulink *runDulink;
    struct Dulink tempDulink;
    struct CJThread *cjthreadTemp;
    struct CJThread *cjthreadNext = nullptr;
    void *buf[PROCESSOR_QUEUE_CAPACITY];
    unsigned int i;
    unsigned int readNum = 1;
    struct Processor *processor;
    unsigned int processorNum = ((struct Schedule *)schedule)->schdProcessor.processorNum;

    schdCJThread = &((struct Schedule *)schedule)->schdCJThread;
    runDulink = &schdCJThread->runq;
    if (schdCJThread->num.load(std::memory_order_acquire) == 0) {
        return nullptr;
    }
    pthread_mutex_lock(&(schdCJThread->mutex));

    const auto queued = schdCJThread->num.load(std::memory_order_relaxed);
    if (queued == 0) {
        pthread_mutex_unlock(&(schdCJThread->mutex));
        return nullptr;
    }

    if (batch) {
        // The quantity is the number of processes in the global queue divided by the number
        // of processors. The value must be at least 1.
        readNum = (queued + processorNum - 1) / processorNum;
        if (readNum > PROCESSOR_QUEUE_CAPACITY) {
            readNum = PROCESSOR_QUEUE_CAPACITY;
        }
    }
    schdCJThread->num.store(queued - readNum, std::memory_order_relaxed);

    // Get one first
    cjthreadNext = DULINK_ENTRY(runDulink->next, struct CJThread, schdDulink);
    DulinkRemove(&(cjthreadNext->schdDulink));

    if (readNum == 1) {
        pthread_mutex_unlock(&(schdCJThread->mutex));
        return cjthreadNext;
    }
    --readNum;
    DulinkInit(&tempDulink);
    DulinkMove(&tempDulink, runDulink, readNum);
    pthread_mutex_unlock(&(schdCJThread->mutex));

    // The rest of the cjthreads are placed in the local queue. If batch is false or only
    // one cjthread is obtained, the loop will not be entered.
    processor = ProcessorGet();
    for (i = 0; i < readNum; i++) {
        cjthreadTemp = DULINK_ENTRY(tempDulink.next, struct CJThread, schdDulink);
        DulinkRemove(&(cjthreadTemp->schdDulink));
        buf[i] = (void *)cjthreadTemp;
    }

    QueuePushTailBatch(&processor->runq, buf, readNum);

    return cjthreadNext;
}

/* Add a single cjthread to the local queue */
int ProcessorLocalWrite(struct CJThread *cjthread, bool isReschd)
{
    return ProcessorEnqueue(ProcessorGet(), cjthread, isReschd);
}

int ProcessorEnqueue(Processor* processor, CJThread* cjthread, bool isReschd)
{
    if (!isReschd) {
        cjthread = processor->cjthreadNext.exchange(cjthread);
        if (cjthread == nullptr) {
            return 0;
        }
    }
    if (QueuePushTail(&processor->runq, cjthread) == 0) {
        return 0;
    }
    int error = ProcessorGlobalWrite(&cjthread, 1);
    if (error) {
        LOG_ERROR(error, "write global queue failed!");
    }
    return error;
}

MRT_STATIC_INLINE unsigned long ProcessorQueueSteal(struct Processor *processor,
                                                    void *buf[], unsigned long bufLen)
{
    struct Queue *stealRunq;
    unsigned long length;

    stealRunq = &processor->runq;
    length = (QueueLength(stealRunq) + PROCESSOR_STEAL_RATIO - 1) / PROCESSOR_STEAL_RATIO;
    if (length == 0) {
        return 0;
    }
    if (length > bufLen) {
        length = bufLen;
    }

    return QueuePopHeadBatch(stealRunq, buf, length);
}

struct CJThread *ProcessorCJThreadSteal(struct Processor *localProcessor, struct Processor *stealProcessor)
{
    unsigned long stealNum;
    unsigned long pushNum;
    void *buf[PROCESSOR_QUEUE_CAPACITY];
    struct Queue *localRunq;

    // Stealing cjthreads from other processor queues.
    stealNum = ProcessorQueueSteal(stealProcessor, buf, PROCESSOR_QUEUE_CAPACITY);
    if (stealNum == 0) {
        return nullptr;
    }

    // Put the stolen cjthread into the local queue.
    localRunq = &localProcessor->runq;
    pushNum = QueuePushTailBatch(localRunq, buf + 1, stealNum - 1);
    if (pushNum != stealNum - 1) {
        LOG_ERROR(ERRNO_SCHD_LOCAL_QUEUE_PUSH_FAILED,
                  "push local queue failed! steal_num: %u, push_num: %u",
                  stealNum, pushNum);
        return nullptr;
    }

    // Return the local cjthread to be run.
    return (struct CJThread *)buf[0];
}

static bool ScheduleIsExiting(ScheduleState state)
{
    return state == SCHEDULE_EXITING || state == SCHEDULE_EXITED;
}

static bool ScheduleCanWake(const Schedule* schedule)
{
    const auto state = schedule->state.load();
    return state != SCHEDULE_INIT && !ScheduleIsExiting(state);
}

/* Releases processor resources. In the exit process of the scheduling framework, this
 * function may be invoked twice in the same processor. Therefore, the system checks whether
 * the current processor is NULL first. */
int ProcessorRelease(void)
{
    struct Processor *curProcessor;
    struct Thread *curThread;
    struct Schedule *schedule;

    curProcessor = ProcessorGet();
    if (curProcessor == nullptr) {
        return ERRNO_SCHD_PROCESSOR_STATE_INVALID;
    }

    schedule = static_cast<struct Schedule *>(curProcessor->schedule);

    if (g_scheduleManager.trace.openType && (g_scheduleManager.trace.openType & TRACE_EV_PROC_STOP)) {
        ScheduleTraceEventOrigin(TRACE_EV_PROC_STOP, -1, nullptr, 0);
    }
    // Unbind the processor from the thread.
    curThread = curProcessor->thread;

    curProcessor->thread = nullptr;
    curThread->processor = nullptr;

    // Set the status of the processor and increases the number of idle processors.
    if (ScheduleIsExiting(schedule->state.load())) {
        atomic_store(&curProcessor->state, PROCESSOR_EXITING);
        ScheduleNotifyExit();
    } else {
        atomic_store(&curProcessor->state, PROCESSOR_IDLE);
        atomic_fetch_add(&schedule->schdProcessor.freeNum, 1u);
    }
    return 0;
}

static bool TryReserveSearcher(Schedule* schedule)
{
    auto& searching = schedule->schdThread.searchingNum;
    unsigned expected = 0;
    return searching.load() == 0 && searching.compare_exchange_strong(expected, 1u);
}

/* check again before stop the processor */
int ProcessorStopWithLastCheck(void)
{
    int ret;
    struct Processor *oldProcessor = ProcessorGet();
    struct Processor *newProcessor;
    struct Schedule *schedule = static_cast<struct Schedule *>(oldProcessor->schedule);

    // release current processor
    ret = ProcessorRelease();
    if (ret != 0) {
        LOG_ERROR(ret, "process release failed!");
        return ret;
    }
    // Publish the idle processor before checking for work. A producer that
    // saw no idle processor or relied on the departing last searcher has
    // already enqueued its work. Later producers can reserve the same slot.
    auto& searching = schedule->schdThread.searchingNum;
    while (ScheduleCanWake(schedule) && ScheduleNeedsSearcher(schedule) && TryReserveSearcher(schedule)) {
        newProcessor = static_cast<Processor*>(ThreadBindProcessor(oldProcessor));
        if (newProcessor != nullptr) {
            newProcessor->thread->isSearching = true;
            if (g_scheduleManager.trace.openType && (g_scheduleManager.trace.openType & TRACE_EV_PROC_WAKE)) {
                ScheduleTraceEventOrigin(TRACE_EV_PROC_WAKE, -1, nullptr, 1,
                                         static_cast<unsigned long long>(ThreadGet()->tid));
            }
            return 0;
        }
        // A concurrent release may have relied on our reservation.
        searching.fetch_sub(1u);
    }

    // Release thread-related resources again. The thread has been unbound from the processor.
    // ScheduleGet cannot obtain the current schedule. Parameters need to be transferred.
    ret = ThreadStop(schedule);
    if (ret != 0) {
        LOG_ERROR(ret, "thread stop failed!");
        return ret;
    }

    return 0;
}

void RandSeedInit(void)
{
    g_randSeed = CurrentNanotimeGet();
}

MRT_STATIC_INLINE unsigned int RandomPseudo(unsigned int range)
{
    if (range == 0) {
        return 0;
    }
#ifdef MRT_WINDOWS
    errno_t ret;
    unsigned int number;
    ret = rand_s(&number);
    if (ret != 0) {
        return 0;
    }
    return number % range;
#else
    return static_cast<unsigned int>(rand_r(&g_randSeed)) % range;
#endif
}

/* steal timer */
MRT_STATIC_INLINE struct CJThread *ProcessorTimerSteal(struct Processor *stealProcessor,
                                                       unsigned long long now)
{
    bool run = false;
    struct CJThread *stealCJThread;
    ProcessorCheckFunc checkFunc;
    Processor *curProcessor;

    checkFunc = g_scheduleManager.check[PROCESSOR_TIMER_HOOK];
    if (checkFunc == nullptr) {
        return nullptr;
    }
    checkFunc(stealProcessor, &now, &run);

    if (run) {
        curProcessor = ProcessorGet();
        stealCJThread = ProcessorCJhreadNextRead(curProcessor);
        if (stealCJThread != nullptr) {
            return stealCJThread;
        }
        // check_func is timer_trigger. Here may generate new cjthread
        stealCJThread = ProcessorLocalRead(curProcessor);
        if (stealCJThread != nullptr) {
            return stealCJThread;
        }
    }

    return nullptr;
}

// A short chain can recycle the same two CJThread addresses many times
// during a backoff. Observe the owner's dispatches, not pointer equality.
// Only one peer gets this preference, and only for a pure 1-to-1 handoff
// in cjthreadNext (empty runq); any FIFO backlog is stolen immediately.
struct HandoffProbe {
    Processor* owner = nullptr;
    unsigned handoffs = 0;

    void Observe(Processor* processor)
    {
        if (processor->state.load(std::memory_order_relaxed) == PROCESSOR_RUNNING) {
            owner = processor;
            handoffs = processor->localHandoffs.load(std::memory_order_relaxed);
        }
    }

    bool Draining(Processor* processor) const
    {
        return owner == processor &&
            owner->localHandoffs.load(std::memory_order_relaxed) != handoffs &&
            QueueLength(&owner->runq) == 0;
    }
};

static CJThread* TrySteal(unsigned long long now, bool& retry)
{
    auto* local = ProcessorGet();
    auto* schedule = static_cast<Schedule*>(local->schedule);
    auto& processors = schedule->schdProcessor;
    const auto count = processors.processorNum;
    const auto start = RandomPseudo(count);
    HandoffProbe probe;
    bool deferred = false;
    for (unsigned round = 0; round < PROCESSOR_STEAL_ROUNDS; ++round) {
        const bool finalPass = round == PROCESSOR_STEAL_ROUNDS - 1;
        for (unsigned offset = 0; offset < count; ++offset) {
            auto* peer = &processors.processorGroup[(start + offset) % count];
            if (peer == local) {
                continue;
            }
            if (!finalPass) {
                if (QueueLength(&peer->runq) == 0) {
                    if (peer->cjthreadNext.load(std::memory_order_relaxed) != nullptr) {
                        probe.Observe(peer);
                        deferred = true;
                    }
                    continue;
                }
            } else if (probe.Draining(peer)) {
                // Dispatch polls the owner's timers before each handoff.
                // A stalled owner is eligible again on the next scan.
                retry = true;
                continue;
            }
            if (auto* task = ProcessorCJThreadSteal(local, peer)) {
                return task;
            }
            if (finalPass) {
                if (auto* task = ProcessorTimerSteal(peer, now)) {
                    return task;
                }
                // A handoff arriving after an empty first pass has had no
                // grace interval. If it persists, the next scan probes it.
                if (!deferred && peer->state.load(std::memory_order_relaxed) == PROCESSOR_RUNNING) {
                    retry |= peer->cjthreadNext.load(std::memory_order_relaxed) != nullptr;
                    continue;
                }
                if (auto* task = ProcessorCJhreadNextRead(peer)) {
                    return task;
                }
            }
        }
        if (!finalPass && (deferred ||
            schedule->schdThread.searchingNum.load(std::memory_order_relaxed) > PROCESSOR_STEAL_SLEEP_THRESHOLD)) {
            for (unsigned spin = 0; spin < 32; ++spin) {
                QueueCpuPause();
            }
            (void)sched_yield();
        }
    }
    return nullptr;
}

struct CJThread *ProcessorSteal(unsigned long long now)
{
    bool retry = false;
    return TrySteal(now, retry);
}

static void ProcessorWakeAfterSearch(Schedule* schedule)
{
    // A producer could have relied on this searcher before it dropped the
    // count. Check for that work before waking a replacement.
    if (schedule->scheduleType != SCHEDULE_DEFAULT || ScheduleNeedsSearcher(schedule)) {
        ProcessorWake(schedule, nullptr);
    }
}

/* Stealing schedulable cjthreads from other processors */
struct CJThread *ProcessorSearchingSteal(unsigned long long now)
{
    struct CJThread *stealCJThread;
    struct Schedule *schedule = ScheduleGet();
    struct Thread *thread = ThreadGet();
    struct ScheduleProcessor *schdProcessor = &schedule->schdProcessor;
    unsigned long processorNum;

    // The total number of search threads is less than or equal to half of the number of
    // running processors. However, if the current thread is assigned the search state,
    // the system directly enters the search process regardless of the number of threads.
    processorNum = schdProcessor->processorNum;
    if (thread->isSearching == false &&
        RUNNING_PROCESSOR_SEARCHING_NUM_MULTIPLE * schedule->schdThread.searchingNum
        > processorNum - schdProcessor->freeNum) {
        return nullptr;
    }

    // enter searching
    if (!thread->isSearching) {
        thread->isSearching = true;
        atomic_fetch_add(&schedule->schdThread.searchingNum, 1u);
    }

    bool retry = false;
    stealCJThread = TrySteal(now, retry);
    // Keep just the last thief registered across handoffs. Concurrent
    // retirees must never both observe two searchers and drop to zero.
    if (stealCJThread == nullptr && retry && !ScheduleIsExiting(schedule->state.load())) {
        auto& searching = schedule->schdThread.searchingNum;
        unsigned count = searching.load();
        while (count > 1) {
            if (searching.compare_exchange_weak(count, count - 1)) {
                thread->isSearching = false;
                break;
            }
        }
        return nullptr;
    }

    thread->isSearching = false;
    atomic_fetch_sub(&schedule->schdThread.searchingNum, 1u);
    if (stealCJThread != nullptr) {
        ProcessorWakeAfterSearch(schedule);
    }

    return stealCJThread;
}

/* By default, the scheduler searches for other processors and steals cjthread tasks.
 * Because other schedulers have only one processor, they can only obtain tasks from the
 * global queue. */
struct CJThread *ProcessorSearchingGlobal(void)
{
    struct CJThread *stealCJThread;
    struct Schedule *schedule = ScheduleGet();
    struct Thread *thread = ThreadGet();

    if (!thread->isSearching) {
        thread->isSearching = true;
        atomic_fetch_add(&schedule->schdThread.searchingNum, 1u);
    }
    for (int i = 0; i < PROCESSOR_CJTHREAD_GET_ROUND_NUM; ++i) {
        stealCJThread = ProcessorGlobalRead(schedule, true);
        if (stealCJThread != nullptr) {
            break;
        }
    }
    thread->isSearching = false;
    atomic_fetch_sub(&schedule->schdThread.searchingNum, 1u);

    return stealCJThread;
}

MRT_STATIC_INLINE unsigned long long ProcessorTimerCheck(Processor* processor)
{
    ProcessorCheckFunc checkFunc;
    unsigned long long now = 0;

    checkFunc = g_scheduleManager.check[PROCESSOR_TIMER_HOOK];
    if (checkFunc != nullptr) {
        checkFunc(processor, &now, nullptr);
    }

    return now;
}

/* Leave the search state after dispatching work from the local or global queues. */
MRT_INLINE static void ProcessorSearchingMore(Processor* processor)
{
    auto* thread = processor->thread;
    if (thread->isSearching) {
        thread->isSearching = false;
        auto* schedule = static_cast<Schedule*>(processor->schedule);
        atomic_fetch_sub(&schedule->schdThread.searchingNum, 1u);
        ProcessorWakeAfterSearch(schedule);
    }
}

/* Find the next cjthread to be scheduled. */
static CJThread* NextRunnable(Processor* curProcessor)
{
    int ret;
    int num;
    struct CJThread *nextCJThread = nullptr;
    struct Schedule *schedule;
    void *buf[SCHDPOLL_ACQUIRE_MAX_NUM];
    unsigned long long now;
    struct CJThread *expected;

    // Reuse the dispatcher's binding on entry. A retry after a stop or
    // failed steal can be on a different processor.
    for (;; curProcessor = ProcessorGet()) {
        schedule = static_cast<struct Schedule *>(curProcessor->schedule);
        if (schedule->scheduleType != SCHEDULE_DEFAULT &&
            (atomic_load_explicit(&schedule->state, std::memory_order_relaxed) == SCHEDULE_EXITING ||
             atomic_load_explicit(&schedule->state, std::memory_order_relaxed) == SCHEDULE_EXITED)) {
            if (g_scheduleManager.trace.openType && (g_scheduleManager.trace.openType & TRACE_EV_PROC_STOP)) {
                ScheduleTraceEventOrigin(TRACE_EV_PROC_STOP, -1, nullptr, 0);
            }
            auto *thread = ThreadGet();
#ifdef CANGJIE_ASAN_SUPPORT
            // return to ThreadEntry, switch to original thread
            MapleRuntime::Sanitizer::AsanExitCJThread(thread);
#endif
            CJThreadContextSet(&thread->context);
        }
        if (schedule->noWaitAttr.nowait && schedule->noWaitAttr.timeout != 0 &&
            (CurrentNanotimeGet() - schedule->noWaitAttr.startTime >= schedule->noWaitAttr.timeout)) {
            auto *thread = ThreadGet();
#ifdef CANGJIE_ASAN_SUPPORT
            // return to ThreadEntry, switch to original thread
            MapleRuntime::Sanitizer::AsanExitCJThread(thread);
#endif
            CJThreadContextSet(&thread->context);
        }

        // check timer first
        now = ProcessorTimerCheck(curProcessor);

        if (g_scheduleManager.trace.openType || g_scheduleManager.trace.shutdown) {
            nextCJThread = ScheduleGetTraceReader();
            if (nextCJThread != nullptr) {
                ScheduleTraceEventOrigin(TRACE_EV_CJTHREAD_UNBLOCK, -1, nullptr, TraceArgNum::TRACE_ARGS_2,
                                         CJThreadGetId(static_cast<CJThreadHandle>(nextCJThread)),
                                         SpecialStackId::UNKNOWN);
                break;
            }
        }

        // Obtain cjthread to be scheduled from the global queue or local queue every 32 times.
        if ((curProcessor->schedCnt & (GLOBAL_SCH_NUM - 1)) == GLOBAL_SCH_NUM - 1) {
            nextCJThread = ProcessorGlobalRead(schedule, false);
            if (nextCJThread != nullptr) {
                break;
            }
            // Obtain the cjthread to be scheduled from the local queue to prevent tasks in
            // the local queue from being executed due to continuous next invoking.
            nextCJThread = reinterpret_cast<struct CJThread *>(QueuePopHead(&curProcessor->runq));
            if (nextCJThread != nullptr) {
                break;
            }
        }

        // Local handoffs inherit the current time slice.
        nextCJThread = ProcessorCJhreadNextRead(curProcessor);
        if (nextCJThread != nullptr) {
            if (nextCJThread->pollOwner) {
                // Poll streams must still reach the periodic fairness check.
                ++curProcessor->schedCnt;
            }
            const auto handoffs = curProcessor->localHandoffs.load(std::memory_order_relaxed);
            curProcessor->localHandoffs.store(handoffs + 1, std::memory_order_relaxed);
            ProcessorSearchingMore(curProcessor);
            return nextCJThread;
        }

        // Attempt to get schedulable cjthread from local queue.
        nextCJThread = ProcessorLocalRead(curProcessor);
        if (nextCJThread != nullptr) {
            break;
        }

        // Attempt to get the last cjthread from the scheduler.
        expected = atomic_load_explicit(&schedule->lastCJThread, std::memory_order_relaxed);
        if (expected && atomic_compare_exchange_strong(&schedule->lastCJThread,
                                                       &expected, static_cast<struct CJThread *>(nullptr))) {
            nextCJThread = expected;
            break;
        }

        // Attempt to get schedulable cjthread from global queue.
        nextCJThread = ProcessorGlobalRead(schedule, true);
        if (nextCJThread != nullptr) {
            break;
        }

        // Attempt to get ready events from netpoll. This interface may return a failure less
        // than zero. For example, fd is disabled when the scheduling framework exits.
        if (schedule->netpoll.npfd != nullptr) {
            num = SchdpollAcquire(schedule, buf, SCHDPOLL_ACQUIRE_MAX_NUM, 0);
            if (num > 0) {
                // This processor is already looking for work. Dispatch
                // one completion directly and distribute the remainder.
                nextCJThread = static_cast<CJThread*>(buf[0]);
                CJThreadAddBatch(buf + 1, num - 1);
                break;
            }
        }

        if (schedule->scheduleType == SCHEDULE_DEFAULT) {
            // Attempt to steal cjthreads from other processors
            nextCJThread = ProcessorSearchingSteal(now);
            if (nextCJThread != nullptr) {
                break;
            }
            if (ThreadGet()->isSearching) {
                continue;
            }
            // If all previous attempts fail, only the current processor can be hibernated.
            // The last check is performed before hibernation.
            ret = ProcessorStopWithLastCheck();
            if (ret) {
                LOG_ERROR(-1, "ProcessorStopWithLastCheck failed");
            }
        } else {
            // Attempt to steal cjthreads from global
            nextCJThread = ProcessorSearchingGlobal();
            if (nextCJThread != nullptr) {
                break;
            }
            ret = ThreadWaitWithLastCheck();
            if (ret) {
                LOG_ERROR(-1, "ThreadWaitWithLastCheck failed");
            }
        }
    }

    ProcessorSearchingMore(curProcessor);

    // Update the number of processor switchover times.
    curProcessor->schedCnt++;

    // nextCJThread cannont be null.
    return nextCJThread;
}

struct CJThread *ProcessorCJThreadGet(void)
{
    return NextRunnable(ProcessorGet());
}

/* Switch out the bound thread and replace it with a common thread. */
void ProcessorStopBoundCJThread(void)
{
    int error;
    struct Thread *thread;
    struct Processor *processor;
    struct Processor *nextProcessor;

    thread = ThreadGet();
    processor = static_cast<struct Processor *>(thread->processor);
    if (g_scheduleManager.trace.openType && (g_scheduleManager.trace.openType & TRACE_EV_PROC_STOP)) {
        ScheduleTraceEventOrigin(TRACE_EV_PROC_STOP, -1, nullptr, 0);
    }
    // The processor and thread are unbound from each other.
    processor->thread = nullptr;
    thread->processor = nullptr;

    // Bind a new thread for processor and start it.
    ThreadAllocBindProcessor(processor, false);

    // Sleep current thread
    error = ThreadSleep(thread);
    if (error != 0) {
        LOG_ERROR(error, "ThreadSleep failed");
        return;
    }
    // After the current thread wakes up, bind the processor.
    nextProcessor = static_cast<struct Processor *>(thread->nextProcessor);
    thread->processor = nextProcessor;
    nextProcessor->thread = thread;
    thread->nextProcessor = nullptr;
}

/* Switch to the thread bound to cjthread and execute the binding cjthread. */
void ProcessorStartBoundCJThread(struct CJThread *cjthread)
{
    int error;
    struct Thread *thread;
    struct Thread *curThread = ThreadGet();
    struct Processor *processor = nullptr;
    struct Processor *curProcessor = ProcessorGet();
    struct Schedule *schedule = ScheduleGet();

    // When there is a free processor, it is used to execute the binding cjthread.
    if (schedule->schdProcessor.freeNum != 0) {
        processor = ProcessorAlloc(schedule, nullptr);
    }
    // When there is no free processor, free the current processor to execute the
    // binding cjthread.
    if (processor == nullptr) {
        processor = curProcessor;
        curThread->processor = nullptr;
        curThread->cjthread = nullptr;
    }

    thread = cjthread->boundThread;
    thread->nextProcessor = processor;
    // Wakes up the thread and executes the bound cjthread.
    error = SemaphorePost(&(thread->sem));
    if (error != 0) {
        LOG_ERROR(error, "sem post failed");
    }
    // If the current processor is released, the current thread needs to be stopped and the
    // thread is put in the free list.
    if (processor == curProcessor) {
        error = ThreadStop(schedule);
        if (error != 0) {
            LOG_ERROR(error, "thread stop failed!");
        }
    }
}

// Exchange with the suspension/shutdown drain, which can concurrently
// take this carrier via ProcessorFreelistGet. Never access it after publication.
static MRT_INLINE void CacheRetiredThread(Processor* owner, CJThread* retired)
{
    auto* schedule = retired->schedule;
    if (UNLIKELY(owner->schedule != schedule || schedule->state != SCHEDULE_RUNNING)) {
        CJThreadFree(retired, true);
        return;
    }
    auto* displaced = owner->freelist.recent.exchange(retired);
    if (UNLIKELY(displaced != nullptr)) {
        for (auto& slot : owner->freelist.spare) {
            CJThread* empty = nullptr;
            if (slot.compare_exchange_strong(empty, displaced)) {
                displaced = nullptr;
                break;
            }
        }
    }
    // A suspend can have completed its drain after our initial state check.
    if (UNLIKELY(schedule->state != SCHEDULE_RUNNING)) {
        while (auto* cached = owner->freelist.TakeRecent()) {
            CJThreadFree(cached, false);
        }
    }
    if (UNLIKELY(displaced != nullptr)) {
        ProcessorFreelistPut(owner, displaced);
    }
}

void ProcessorSchedule(void)
{
    ProcessorScheduleAfterExit(nullptr);
}

void ProcessorScheduleAfterExit(CJThread* retired)
{
    struct CJThread *nextCJThread;
    struct Schedule *schedule;
    struct Processor *processor;
    struct Thread *thread;
    auto* tlData = MapleRuntime::ThreadLocal::GetThreadLocalData();
    if (retired != nullptr) {
        auto* thread0 = reinterpret_cast<CJThread*>(tlData->cjthread);
        CacheRetiredThread(static_cast<Processor*>(thread0->thread->processor), retired);
    }
    if (UNLIKELY(!tlData->markFlushRegistered || !tlData->cleanerRegistered)) {
        MapleRuntime::RegisterCurrentMarkFlushThread();
    }
    do {
#ifdef TLS_COMMON_DYNAMIC
        processor = static_cast<Processor*>(reinterpret_cast<CJThread*>(tlData->cjthread)->thread->processor);
#else
        processor = ProcessorGet();
#endif
        schedule = static_cast<struct Schedule *>(processor->schedule);
        thread = processor->thread;
        if (schedule->scheduleType == SCHEDULE_DEFAULT &&
            atomic_load_explicit(&schedule->state, std::memory_order_relaxed) == SCHEDULE_EXITING) {
            ProcessorThreadExit();
        }
        // Check whether the current thread has a bound cjthread. If yes, it indicates that
        // the cjthread has been suspended and the current thread needs to be suspended.
        nextCJThread = thread->boundCJThread;
        if (nextCJThread != nullptr) {
            ProcessorStopBoundCJThread();
            // Because the binding thread is switched, preemption flag needs to be reset.
            ProtectAddrSet((uintptr_t)nextCJThread->stack.stackGuard);
            MapleRuntime::Mutator* mutator = nextCJThread->mutator;
            tlData->SetMutatorForDispatch(mutator);
            mutator->PreparedToRun(tlData);
            if (g_scheduleManager.trace.openType && (g_scheduleManager.trace.openType & TRACE_EV_CJTHREAD_START)) {
                ScheduleTraceEventOrigin(TRACE_EV_CJTHREAD_START, -1, nullptr, 1,
                                         CJThreadGetId(static_cast<CJThreadHandle>(nextCJThread)));
            }
#ifdef CANGJIE_ASAN_SUPPORT
            // target to next cj thread, just switch
            MapleRuntime::Sanitizer::AsanStartSwitchThreadContext(CJThreadGet(), nextCJThread);
            MapleRuntime::Sanitizer::AsanEndSwitchThreadContext(nextCJThread);
#endif
#ifdef __OHOS__
            TRACE_START_ASYNC(TRACE_CJTHREAD_EXEC, nextCJThread->id);
#elif defined (__ANDROID__)
            MapleRuntime::CString traceInfo = MapleRuntime::TraceInfoFormat(TRACE_CJTHREAD_EXEC, nextCJThread->id);
            TRACE_START(traceInfo.Str());
#endif
#ifdef __OHOS__
            if (nextCJThread->schedule->scheduleType == SCHEDULE_UI_THREAD) {
                SingleCJThreadStoreSP();
            }
#endif
            CJThreadExecute(nextCJThread, (void**)&tlData->cjthread);
            continue;
        }
        // Finds a dispatchable cjthread and switches its state to RUNNING.
        nextCJThread = NextRunnable(processor);
        nextCJThread->awaitingFirstDispatch = false;
        atomic_store_explicit(&nextCJThread->state, CJTHREAD_RUNNING, std::memory_order_relaxed);
#ifdef TLS_COMMON_DYNAMIC
        tlData->protectAddr = reinterpret_cast<uint8_t*>(nextCJThread->stack.stackGuard);
#else
        ProtectAddrSet((uintptr_t)nextCJThread->stack.stackGuard);
#endif
        if (nextCJThread->boundThread != nullptr) {
            ProcessorStartBoundCJThread(nextCJThread);
        } else {
            MapleRuntime::Mutator* mutator = nextCJThread->mutator;
            tlData->SetMutatorForDispatch(mutator);
            mutator->PreparedToRun(tlData);
            if (g_scheduleManager.trace.openType && (g_scheduleManager.trace.openType & TRACE_EV_CJTHREAD_START)) {
                ScheduleTraceEventOrigin(TRACE_EV_CJTHREAD_START, -1, nullptr, 1,
                                         CJThreadGetId(static_cast<CJThreadHandle>(nextCJThread)));
            }
#ifdef CANGJIE_ASAN_SUPPORT
            // target to next cj thread, just switch
            MapleRuntime::Sanitizer::AsanStartSwitchThreadContext(CJThreadGet(), nextCJThread);
            MapleRuntime::Sanitizer::AsanEndSwitchThreadContext(nextCJThread);
#endif
#ifdef __OHOS__
            TRACE_START_ASYNC(TRACE_CJTHREAD_EXEC, nextCJThread->id);
#elif defined (__ANDROID__)
            MapleRuntime::CString traceInfo = MapleRuntime::TraceInfoFormat(TRACE_CJTHREAD_EXEC, nextCJThread->id);
            TRACE_START(traceInfo.Str());
#endif
#ifdef __OHOS__
            if (nextCJThread->schedule->scheduleType == SCHEDULE_UI_THREAD) {
                SingleCJThreadStoreSP();
            }
#endif
            // The execution context of ProcessorWake must be in cjthread0. Do not need to
            // change the status of the current cjthread and directly switch to nextCJThread.
            CJThreadExecute(nextCJThread, (void**)&tlData->cjthread);
            return;
        }
    } while (true);
}

/* Init a processor */
int ProcessorInit(void *schedule, struct Processor *processor, unsigned int processorId)
{
    memset_s(processor, sizeof(struct Processor),
             0, sizeof(struct Processor));
    processor->processorId = processorId;
    processor->state = PROCESSOR_IDLE;
    processor->schedule = schedule;
    std::atomic_store_explicit(&processor->cjthreadNext, (CJThread *)nullptr, std::memory_order_relaxed);

    // Init processor running queue
    int error = QueueInit(&processor->runq, PROCESSOR_QUEUE_CAPACITY);
    if (error != 0) {
        return error;
    }

    // Init local cjthread free list
    processor->freelist.cjthreadNum.store(0, std::memory_order_relaxed);
    processor->freelist.recent.store(nullptr, std::memory_order_relaxed);
    for (auto& slot : processor->freelist.spare) {
        slot.store(nullptr, std::memory_order_relaxed);
    }
    processor->freelist.stealCursor.store(processorId + 1, std::memory_order_relaxed);
    DulinkInit(&processor->freelist.freeList);
    error = PthreadSpinInit(&processor->lock);
    if (error != 0) {
        QueueDestroy(&processor->runq);
        return error;
    }

#if defined(CANGJIE_TSAN_SUPPORT)
    MapleRuntime::Sanitizer::TsanNewRaceProc(processor);
#endif

    return 0;
}

/* Free a processor */
void ProcessorFree(struct Schedule *schedule, struct Processor *processor)
{
    struct ScheduleProcessor *schdProcessor;

    schdProcessor = &(schedule->schdProcessor);

    atomic_store(&processor->state, PROCESSOR_IDLE);
    atomic_fetch_add(&schdProcessor->freeNum, 1u);
}

void ProcessorNonDefaultScheduleWake(struct Schedule *schedule)
{
    ThreadState expectedThreadState = THREAD_SLEEP;

    while (atomic_load(&schedule->thread0->state) == THREAD_PRE_SLEEP) {}
    if (atomic_load(&schedule->thread0->state) == THREAD_SLEEP) {
        if (atomic_compare_exchange_strong(&schedule->thread0->state, &expectedThreadState, THREAD_RUNNING)) {
            int error = SemaphorePost(&(schedule->thread0->sem));
            if (error != 0) {
                LOG_ERROR(error, "sem post failed");
            }
        }
    }
}

/* Wakes up a processor or randomly selects a free processor for startup. */
void ProcessorWake(struct Schedule *schedule, void *specPro)
{
    // Shutdown can claim idle processors without decrementing freeNum.
    while (ScheduleCanWake(schedule)) {
        if (schedule->scheduleType != SCHEDULE_DEFAULT) {
            ProcessorNonDefaultScheduleWake(schedule);
            return;
        }
        if (schedule->schdProcessor.freeNum == 0 || !TryReserveSearcher(schedule)) {
            return;
        }
        auto* processor = ProcessorAlloc(schedule, static_cast<Processor*>(specPro));
        if (processor == nullptr) {
            // A concurrent release may have relied on our reservation.
            schedule->schdThread.searchingNum.fetch_sub(1u);
            continue;
        }
        if (processor->thread != nullptr) {
            LOG_ERROR(ERRNO_SCHD_PROCESSOR_INVALID, "Processor's thread is not null");
            schedule->schdThread.searchingNum.fetch_sub(1u);
            continue;
        }
        if (ThreadAllocBindProcessor(processor, true)) {
            return;
        }
        // ThreadAlloc failed after checking the pool. Drop the reservation
        // before sampling the pool again, paired with ThreadStop's recheck.
        schedule->schdThread.searchingNum.fetch_sub(1u);
        if (schedule->schdThread.freeNum == 0) {
            return;
        }
    }
}

/* Randomly allocate an idle processor. or assign a processor. */
struct Processor *ProcessorAlloc(struct Schedule *schedule, struct Processor *specPro)
{
    unsigned long idx;
    struct Processor *newProcessor;
    struct ScheduleProcessor *schdProcessor;
    ProcessorState pidle = PROCESSOR_IDLE;

    schdProcessor = &(schedule->schdProcessor);
    if (schdProcessor->freeNum == 0) {
        return nullptr;
    }

    if (specPro != nullptr && atomic_compare_exchange_strong(&specPro->state, &pidle, PROCESSOR_RUNNING)) {
        // Specify to retrieve a certain processor
        atomic_fetch_sub(&schdProcessor->freeNum, 1u);
        return specPro;
    }

    // Randomly allocate an idle processor
    for (idx = 0; idx < schdProcessor->processorNum; ++idx) {
        newProcessor = &(schdProcessor->processorGroup[idx]);
        pidle = PROCESSOR_IDLE;
        if (atomic_compare_exchange_strong(&newProcessor->state, &pidle, PROCESSOR_RUNNING)) {
            atomic_fetch_sub(&schdProcessor->freeNum, 1u);
            return newProcessor;
        }
    }
    return nullptr;
}

/* Unbind processor and thread and exit */
void ProcessorThreadExit(void)
{
    struct Thread *thread;
    const int sleepTime = PROCESSOR_RELEASE_SLEEP_TIME;

    thread = ThreadGet();

    // Return to the context of the thread_dentry thread and exit safely
    if (ScheduleGet()->schdThread.threadExit) {
#ifdef CANGJIE_ASAN_SUPPORT
        // return to ThreadEntry, switch to original thread
        MapleRuntime::Sanitizer::AsanExitCJThread(thread);
#endif
        CJThreadContextSet(&thread->context);
    } else {
        // Suspend only, do not exit, exit automatically with the process.
        ProcessorRelease();
        while (1) {
            sleep(sleepTime);
        }
    }
}

/* Retrieve the address of the register array in the current processor */
void *ProcessorGetspecific(const struct Processor *processor, int key)
{
    return processor->pArray[key];
}

void ProcessorSetspecific(struct Processor *processor, int key, void *value)
{
    processor->pArray[key] = value;
}

int ProcessorGetInfoAll(struct ProcessorInfo *processorBuf, unsigned int num)
{
    struct ScheduleProcessor *schdProcessor;
    struct ProcessorInfo *info;
    struct Processor *processor;
    unsigned int index = 0;
    unsigned int count = 0;
    struct Schedule *schedule = ScheduleGet();

    if (schedule == nullptr || processorBuf == nullptr) {
        return 0;
    }
    schdProcessor = &(schedule->schdProcessor);

    while (count < num && index < schdProcessor->processorNum) {
        processor = &(schdProcessor->processorGroup[index]);
        index++;
        if (processor->state == PROCESSOR_IDLE) {
            continue;
        }
        info = &processorBuf[count];
        info->processorId = processor->processorId;
        info->schedCnt = processor->schedCnt;
        if (processor->thread != nullptr) {
#ifdef MRT_MACOS
            info->threadId = 0;
#else
            info->threadId = static_cast<unsigned long>(processor->thread->osThread);
#endif
        } else {
            info->threadId = 0;
        }
        info->state = processor->state;
        info->runqCnt = static_cast<int>(QueueLength(&processor->runq));
        count++;
    }

    return count;
}

MRT_STATIC_INLINE void ProcessorFreelistPush(struct ProcessorFreelist *pfreelist,
                                             struct CJThread *cjthread)
{
    DulinkAdd(&cjthread->schdDulink, &pfreelist->freeList);
    pfreelist->cjthreadNum.fetch_add(1u, std::memory_order_relaxed);
}

/* The caller needs to ensure that the pfreelist is not empty */
MRT_STATIC_INLINE struct CJThread *ProcessorFreelistPop(struct ProcessorFreelist *pfreelist)
{
    struct CJThread *cjthread;
    cjthread = DULINK_ENTRY(pfreelist->freeList.next, struct CJThread, schdDulink);
    DulinkRemove(&(cjthread->schdDulink));
    pfreelist->cjthreadNum.fetch_sub(1u, std::memory_order_relaxed);
    return cjthread;
}

void ProcessorFreelistPut(struct Processor *processor, struct CJThread *freeCJThread)
{
    struct Schedule *schedule = static_cast<struct Schedule *>(processor->schedule);
    struct ScheduleGfreeList *gfreelist;
    struct ProcessorFreelist *pfreelist = &processor->freelist;

    PthreadSpinLock(&processor->lock);
    // ScheduleSuspend takes this lock when closing the list to new entries.
    const auto state = schedule->state.load();
    if (state == SCHEDULE_WAITING || state == SCHEDULE_SUSPENDING) {
        PthreadSpinUnlock(&processor->lock);
        CJThreadFree(freeCJThread, false);
        return;
    }

    ProcessorFreelistPush(pfreelist, freeCJThread);

    if (pfreelist->cjthreadNum.load(std::memory_order_relaxed) >= PROCESSOR_FREE_LIST_CAPACITY) {
        gfreelist = &schedule->schdCJThread.gfreelist;
        pthread_mutex_lock(&gfreelist->gfreeLock);
        unsigned int count = PROCESSOR_FREE_LIST_HALF_CAPACITY;

        DulinkMove(&gfreelist->gfreeList, &pfreelist->freeList, static_cast<int>(count));

        gfreelist->freeCJThreadNum.fetch_add(count, std::memory_order_relaxed);
        pfreelist->cjthreadNum.fetch_sub(count, std::memory_order_relaxed);

        pthread_mutex_unlock(&gfreelist->gfreeLock);
    }

    PthreadSpinUnlock(&processor->lock);
}

// Reclaim retired default-stack carriers from peer processors when both the
// local freelist and the global freelist are empty. Acquire at most one
// processor spinlock at a time to preserve ScheduleLockAll's index lock order.
static struct CJThread *StealFromPeerFreelist(struct Schedule *schedule, struct Processor *local)
{
    auto& processors = schedule->schdProcessor;
    const unsigned int count = processors.processorNum;
    if (count <= 1 || processors.processorGroup == nullptr ||
        schedule->state.load(std::memory_order_acquire) != SCHEDULE_RUNNING) {
        return nullptr;
    }
    const unsigned int start = local->freelist.stealCursor.load(std::memory_order_relaxed) % count;

    // Pass 1: batch-steal from a peer's overflow freelist (coldest carriers first)
    // so subsequent spawns in a burst hit local->freelist without cross-core locks.
    for (unsigned int offset = 0; offset < count; ++offset) {
        const unsigned int idx = (start + offset) % count;
        struct Processor *peer = &processors.processorGroup[idx];
        if (peer == local) {
            continue;
        }
        if (peer->freelist.cjthreadNum.load(std::memory_order_relaxed) == 0) {
            continue;
        }
        PthreadSpinLock(&peer->lock);
        const unsigned int avail = peer->freelist.cjthreadNum.load(std::memory_order_relaxed);
        if (avail == 0) {
            PthreadSpinUnlock(&peer->lock);
            continue;
        }
        const bool peerIdle = peer->state.load(std::memory_order_relaxed) == PROCESSOR_IDLE;
        unsigned int take = peerIdle ? avail : (avail + 1) / 2;
        if (take > PROCESSOR_FREE_LIST_HALF_CAPACITY) {
            take = PROCESSOR_FREE_LIST_HALF_CAPACITY;
        }
        struct CJThread *stolen = ProcessorFreelistPop(&peer->freelist);
        const unsigned int extra = take - 1;
        const unsigned int remaining = avail - 1;
        struct Dulink batch;
        DulinkInit(&batch);
        if (extra > 0) {
            const unsigned int keep = remaining - extra;
            if (extra < keep) {
                DulinkMove(&batch, &peer->freelist.freeList, static_cast<int>(extra));
            } else {
                DulinkMove(&batch, &peer->freelist.freeList, -static_cast<int>(keep));
            }
            peer->freelist.cjthreadNum.fetch_sub(extra, std::memory_order_relaxed);
        }
        PthreadSpinUnlock(&peer->lock);
        local->freelist.stealCursor.store((idx + 1) % count, std::memory_order_relaxed);

        if (extra > 0) {
            PthreadSpinLock(&local->lock);
            // Pair with ScheduleSuspend, which locks every processor before
            // moving state out of SCHEDULE_RUNNING.
            if (schedule->state.load(std::memory_order_acquire) == SCHEDULE_RUNNING) {
                DulinkMove(&local->freelist.freeList, &batch, 0);
                local->freelist.cjthreadNum.fetch_add(extra, std::memory_order_relaxed);
                PthreadSpinUnlock(&local->lock);
            } else {
                PthreadSpinUnlock(&local->lock);
                while (!DulinkIsEmpty(&batch)) {
                    struct CJThread *leftover = DULINK_ENTRY(batch.next, struct CJThread, schdDulink);
                    DulinkRemove(&leftover->schdDulink);
                    CJThreadFree(leftover, false);
                }
            }
        }
        return stolen;
    }

    // Pass 2: lock-free steal from a peer's spare slots before touching its hottest recent slot.
    for (unsigned int offset = 0; offset < count; ++offset) {
        const unsigned int idx = (start + offset) % count;
        struct Processor *peer = &processors.processorGroup[idx];
        if (peer == local) {
            continue;
        }
        if (struct CJThread *stolen = peer->freelist.TakeSpare()) {
            local->freelist.stealCursor.store((idx + 1) % count, std::memory_order_relaxed);
            return stolen;
        }
    }

    // Pass 3: lock-free steal from a peer's recent slot (covers low-concurrency barriers
    // where each worker retires only 1 task per phase).
    for (unsigned int offset = 0; offset < count; ++offset) {
        const unsigned int idx = (start + offset) % count;
        struct Processor *peer = &processors.processorGroup[idx];
        if (peer == local) {
            continue;
        }
        if (struct CJThread *stolen = peer->freelist.TakeRecentOnly()) {
            local->freelist.stealCursor.store((idx + 1) % count, std::memory_order_relaxed);
            return stolen;
        }
    }
    return nullptr;
}

struct CJThread *ProcessorFreelistGet(struct Processor *processor)
{
    struct CJThread *cjthread = nullptr;
    struct Schedule *schedule = static_cast<struct Schedule *>(processor->schedule);
    struct ScheduleGfreeList *gfreelist = &schedule->schdCJThread.gfreelist;
    struct ProcessorFreelist *pfreelist = &processor->freelist;
    unsigned int count;
    unsigned int rest = 0;

    if (auto* recent = pfreelist->TakeRecent()) {
        return recent;
    }
    if (pfreelist->cjthreadNum.load(std::memory_order_relaxed) != 0 ||
        gfreelist->freeCJThreadNum.load(std::memory_order_relaxed) != 0) {
        PthreadSpinLock(&processor->lock);

        if (pfreelist->cjthreadNum.load(std::memory_order_relaxed) == 0 &&
            gfreelist->freeCJThreadNum.load(std::memory_order_relaxed) != 0) {
            pthread_mutex_lock(&gfreelist->gfreeLock);
            count = gfreelist->freeCJThreadNum.load(std::memory_order_relaxed);
            if (count != 0) {
                if (count > PROCESSOR_FREE_LIST_HALF_CAPACITY) {
                    count = PROCESSOR_FREE_LIST_HALF_CAPACITY;
                    rest = gfreelist->freeCJThreadNum.load(std::memory_order_relaxed) - count;
                }
                if (count < rest) {
                    DulinkMove(&pfreelist->freeList, &gfreelist->gfreeList, static_cast<int>(count));
                } else {
                    DulinkMove(&pfreelist->freeList, &gfreelist->gfreeList, -static_cast<int>(rest));
                }
                gfreelist->freeCJThreadNum.fetch_sub(count, std::memory_order_relaxed);
                pfreelist->cjthreadNum.fetch_add(count, std::memory_order_relaxed);
            }
            pthread_mutex_unlock(&gfreelist->gfreeLock);
        }
        if (pfreelist->cjthreadNum.load(std::memory_order_relaxed) != 0) {
            cjthread = ProcessorFreelistPop(pfreelist);
        }
        PthreadSpinUnlock(&processor->lock);
        if (cjthread != nullptr) {
            return cjthread;
        }
    }
    return StealFromPeerFreelist(schedule, processor);
}

/* Atomic method to obtain the ID of the processor, using a unified global variable to obtain
 * the processorId under multiple schedulers. */
unsigned int ProcessorNewId(void)
{
    return atomic_fetch_add(&g_scheduleManager.processorIdGen, 1u);
}

unsigned int ProcessorId(void)
{
    struct CJThread *cjthread = CJThreadGet();
    struct Thread *thread;
    struct Processor *processor;
    if (cjthread == nullptr) {
        LOG_ERROR(ERRNO_SCHD_PROCESSOR_GET_FAILED, "cjthread is nullptr");
        return 0;
    }
    thread = cjthread->thread;
    if (thread == nullptr) {
        LOG_ERROR(ERRNO_SCHD_PROCESSOR_GET_FAILED, "thread is nullptr");
        return 0;
    }
    processor = static_cast<struct Processor *>(thread->processor);
    if (processor == nullptr) {
        LOG_ERROR(ERRNO_SCHD_PROCESSOR_GET_FAILED, "processor is nullptr");
        return 0;
    }
    return processor->processorId;
}

#if defined(CANGJIE_TSAN_SUPPORT)

void* ProcessorGetHandle(void)
{
    return ProcessorGetWithCheck();
}

#endif

bool ProcessorCanSpin(void)
{
    struct CJThread *cjthread = CJThreadGet();
    struct Schedule *schedule;
    struct Thread *thread;
    struct Processor *processor;

    if (cjthread == nullptr) {
        LOG_ERROR(ERRNO_SCHD_PROCESSOR_GET_FAILED, "cjthread is nullptr");
        return false;
    }
    schedule = cjthread->schedule;
    unsigned int totalProcessorNum = schedule->schdProcessor.processorNum;
    unsigned int freeProcessorNum =
        atomic_load(&schedule->schdProcessor.freeNum) + atomic_load(&schedule->schdThread.searchingNum);
    if (totalProcessorNum <= 1 || // Single processor shuold not spin
        totalProcessorNum - 1 <= freeProcessorNum) { // No other running processors
        return false;
    }

    thread = cjthread->thread;
    if (thread == nullptr) {
        LOG_ERROR(ERRNO_SCHD_PROCESSOR_GET_FAILED, "thread is nullptr");
        return false;
    }
    processor = static_cast<struct Processor *>(thread->processor);
    if (processor == nullptr) {
        LOG_ERROR(ERRNO_SCHD_PROCESSOR_GET_FAILED, "processor is nullptr");
        return false;
    }
    // If the current processor has other cjthreads to run,
    // there is no need to spin.
    if (QueueLength(&processor->runq) != 0) {
        return false;
    }
    return true;
}

#ifdef __cplusplus
}
#endif
