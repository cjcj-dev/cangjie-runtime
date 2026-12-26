// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#ifndef MRT_PROCESSOR_H
#define MRT_PROCESSOR_H

#include <pthread.h>
#include <atomic>
#include <cstddef>
#include "queue.h"
#include "list.h"
#include "cjthread.h"
#include "trace_impl.h"

#ifdef __cplusplus
#if __cplusplus
extern "C" {
#endif
#endif

/* Attempts to access the global queue every 32 times. */
#define GLOBAL_SCH_NUM (1 << 5)

/* Length of the running queue in the processor */
#define PROCESSOR_QUEUE_CAPACITY 128

/* Steal ratio of the running queue in the processor */
#define PROCESSOR_STEAL_RATIO 2

/* Ratio for addring the local queue to the global queue when local is full */
#define GLOBAL_ADD_RATIO 4

/* Number of reserved positions for the p_array register of the processor */
#define PROCESSOR_PARRAY_NUM 4

/* Number of processor_steal loops */
#define PROCESSOR_STEAL_ROUNDS 2

/* Relationship between the number of processors in the running state and the multiple
 * of the search thread */
#define RUNNING_PROCESSOR_SEARCHING_NUM_MULTIPLE 2

/* The index of the local variable of the TimerHeap in the Processor. */
#define KEY_TIMER (0)

#define PROCESSOR_STEAL_SLEEP_THRESHOLD 2

#define PROCESSOR_SCHED_COUNT_THRESHOLD 100

/**
 * @brief processor state
 */
enum ProcessorState {
    PROCESSOR_IDLE,
    PROCESSOR_RUNNING,
    PROCESSOR_EXITING,
    PROCESSOR_SYSCALL,
};

/**
 * @brief processor free list
 */
struct ProcessorFreelist {
    struct Dulink freeList;
    std::atomic<unsigned int> cjthreadNum;
    std::atomic<unsigned int> stealCursor;
    std::atomic<struct CJThread*> recent;
    // A short burst can reuse normally retired stacks without taking the
    // freelist lock. Cancellation still goes through the regular freelist.
    std::atomic<struct CJThread*> spare[3];

    CJThread* TakeRecent()
    {
        if (auto* task = recent.exchange(nullptr)) { return task; }
        for (auto& slot : spare) {
            if (slot.load(std::memory_order_relaxed) != nullptr) {
                if (auto* task = slot.exchange(nullptr)) { return task; }
            }
        }
        return nullptr;
    }

    CJThread* TakeSpare()
    {
        // Prefer the coldest spare slot so the owner keeps its hottest entries.
        for (int i = 2; i >= 0; --i) {
            if (spare[i].load(std::memory_order_relaxed) != nullptr) {
                if (auto* task = spare[i].exchange(nullptr)) { return task; }
            }
        }
        return nullptr;
    }

    CJThread* TakeRecentOnly()
    {
        if (recent.load(std::memory_order_relaxed) != nullptr) {
            return recent.exchange(nullptr);
        }
        return nullptr;
    }
};

/**
 * @brief Status record structure, which records the latest status of the processor observed
 * by the monitor thread.
 */
struct ProcessorObservedRecord {
    unsigned long lastSchedCnt;
    unsigned long long lastTime;
};

/**
 * @brief processor structure
 */
struct Processor {
    unsigned int processorId;                    /* processor id */
    std::atomic<unsigned int> localHandoffs;      /* Single-writer progress hint for thieves */
    std::atomic<struct CJThread *> cjthreadNext; /* Next-priority scheduling cjthread */
    void *schedule;                              /* scheduler */
    unsigned long schedCnt;                      /* schedule count */
    struct ProcessorObservedRecord obRecord;     /* latest state */
    struct Queue runq;                           /* lockless queue to run cjthread */
    struct CJthreadSpinLock lock;                /* lock of local cjthread free list */
    struct ProcessorFreelist freelist;           /* local cjthread free list */
    struct Thread *thread;                       /* bound thread */
    std::atomic<ProcessorState> state;           /* processor state */
    void *pArray[PROCESSOR_PARRAY_NUM];          /* processor reserved position. Index 0 is
                                                  *used to store the timer heap structure */
    unsigned long long nextThreadId;
    unsigned long long endThreadId;
    struct TraceBuf *traceBuf;                   /* processor local trace buffer */
};

// Keep the mixed-runtime ABI honest on every C++ build.  In particular,
// cjthreadNext follows the 4-byte localHandoffs field; it is not at +0x10.
static_assert(offsetof(Processor, processorId) == 0, "Processor.processorId ABI");
static_assert(offsetof(Processor, localHandoffs) == 4, "Processor.localHandoffs ABI");
static_assert(offsetof(Processor, cjthreadNext) == 8, "Processor.cjthreadNext ABI");
static_assert(offsetof(Processor, schedule) == 16, "Processor.schedule ABI");

/**
 * @brief processor info structure
 */
struct ProcessorInfo {
    unsigned int processorId;                    /* processor id */
    int state;                                   /* processor state, 1 is running */
    int runqCnt;                                 /* cjthread number of running queue */
    unsigned long schedCnt;                      /* schedule count */
    unsigned long threadId;                      /* thread id */
};

/**
 * @brief Add the specified cjthread to the running queue under the processor.
 * @par Description: Adds a specified cjthread to the running queue under the current processor.
 * @attention If the local queue fails to be added, the system joins the global running queue.
 * @param cjthread    [IN] Array of cjthreads to be added to the running queue
 * @param num    [IN] Number of cjthreads
 * @retval 0 or error code
 */
int ProcessorLocalWriteBatch(struct CJThread *cjthread[], unsigned int num);

/**
 * @brief Put the specified cjthread and some cjthreads in the local queue of Processor into
 * the global queue.
 * @par Description: Place 1/4 of the local queue of a specified processor into the global
 * queue and add the specified cjthread to the global queue.
 * @attention
 * @param cjthread    [IN] The cjthread to be added to the running queue.
 * @param num    [IN] Number of cjthreads
 * @retval 0 or error code
 */
int ProcessorGlobalWrite(struct CJThread *cjthreadList[], unsigned int num);

/**
 * @brief Find the next cjthread to be scheduled.
 * @par Description: Enable the processor to obtain the to-be-scheduled cjthread from the
 * global queue and local queue. If the cjthread is not stolen from the queues of other
 * processors, the processor will not sleep.
 * @retval Pointer to the cjthread to be scheduled.
 */
struct CJThread *ProcessorCJThreadGet(void);

/**
* @brief Initialize a processor.
* @par Description: Initializes the scheduler, queue, and others of the specified processor.
* @param schedule     [IN] Initializes the scheduler of the processor.
* @param processor     [IN] Processor to be initialized
* @param processorId     [IN] Initialize the processor ID.
* @retval 0 or error code
 */
int ProcessorInit(void *schedule, struct Processor *processor, unsigned int processorId);

/**
 * @brief The context switches to a new schedulable cjthread.
 * @par Description: Finds a schedulable cjthread and switches context to this cjthread.
 * If the current thread is bound to a cjthread, the thread is switched out. If the
 * to-be-scheduled
 * If a cjthread is bound to a thread, the cjthread is switched to the corresponding thread
 * for execution.
 */
void ProcessorSchedule(void);
void ProcessorScheduleAfterExit(CJThread* retired);

/**
 * @brief Stop the current processor. When a new cjthread is available, the processor is
 * scheduled again. A check is performed before the processor is stopped.
 * @retval 0 or error code
 */
int ProcessorStopWithLastCheck(void);

/**
 * @brief Unbind the processor from the thread and exit.
 */
void ProcessorThreadExit(void);

/**
 * @brief Initialize the random seed.
 */
void RandSeedInit(void);

/**
 * @brief Read the global queue.
 * @attention Reads to the local queue in batches (batch is true) can be invoked only in the
 * cjthread framework and only when the local queue is empty.
 * @param schedule    [IN] The scheduler used to initialize the processor.
 * @param batch    [IN] Indicates whether to read global queues in batches.
 * @retval cjthread
 */
struct CJThread *ProcessorGlobalRead(void *schedule, bool batch);

/**
 * @brief Get CJthreadNext of the processor
 * @param  processor        [IN]  processor
 * @retval cjthread
 */
MRT_INLINE static struct CJThread *ProcessorCJhreadNextRead(struct Processor *processor)
{
    if (processor->cjthreadNext.load(std::memory_order_relaxed) == nullptr) {
        return nullptr;
    }
    return processor->cjthreadNext.exchange(nullptr);
}

/**
 * @brief Get the first cjthread to run from the local queue
 * @param  processor        [IN]  processor
 * @retval cjthread
 */
MRT_INLINE static struct CJThread *ProcessorLocalRead(struct Processor *processor)
{
    return (struct CJThread *)QueuePopHead(&processor->runq);
}
/**
 * @brief Add a single cjthread to the local queue.
 * @par Description: If the local queue is full, add the local queue to the global queue.
 * @param cjthread [IN] Pointer to the cjthread to be added
 * @retval 0 or error code
 */
int ProcessorLocalWrite(struct CJThread *cjthread, bool isReschd = false);
int ProcessorEnqueue(struct Processor* processor, struct CJThread* cjthread, bool isReschd = false);

/**
 * @brief Unbind processor and thread
 * @retval 0 or error code
 */
int ProcessorRelease(void);

/**
 * @brief Add the reusable cjthread to the local free list or global free list of the processor,
 * and determine whether the global free list needs to be dynamically scaled in.
 * @par Description: Insert the cjthread into the local free linked list of the processor.
 * When the number of nodes in the local free linked list is greater than or equal to
 * #PROCESSOR_FREE_LIST_CAPACITY, continuously fetching elements to the global linked list
 * until the number of remaining elements in the local free linked list is
 * #PROCESSOR_FREE_LIST_HALF_CAPACITY.
 * @param processor    [IN] Processor bound to the current cjthread running
 * @param freeCJThread    [IN] cjthread to be reused
 */
void ProcessorFreelistPut(struct Processor *processor, struct CJThread *freeCJThread);

/**
 * @brief Obtain the cjthread control block from the local linked list.
 * @par Description: If the local free list is not empty, the elements are extracted from the
 * local free list. If the local free list is empty but the global free list is not empty,
 * #PROCESSOR_FREE_LIST_HALF_CAPACITY (if global free links are obtained from the global free
 * link list). If the number of tables is less than #PROCESSOR_FREE_LIST_HALF_CAPACITY fetch
 * all) to the local free linked list, and then fetch from the local free linked list
 * @param processor    [IN] Processor bound to the current cjthread running
 * @retval cjthread
 */
struct CJThread *ProcessorFreelistGet(struct Processor *processor);

/**
 * @brief Obtain the information about all running processors.
 * @attention Only information about running processors is obtained.
 * @param processorBuf    [OUT] Cache for loading processor information.
 * @param num    [IN] A maximum of num processors can be obtained.
 * @retval Return the number of obtained Processor information.
 */
int ProcessorGetInfoAll(struct ProcessorInfo processorBuf[], unsigned int num);

/**
 * @brief Get processor new id
 */
unsigned int ProcessorNewId(void);

#ifdef __cplusplus
#if __cplusplus
}
#endif
#endif
#endif /* MRT_PROCESSOR_H */
