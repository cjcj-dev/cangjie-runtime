// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include <cerrno>
#include "cjthread.h"
#include "thread.h"
#include "processor.h"
#include "schedule_impl.h"
#if defined(CANGJIE_ASAN_SUPPORT)
#include "Sanitizer/SanitizerInterface.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

void SyscallEnter(void)
{
    struct CJThread *cjthread;
    struct Processor *processor;
    struct Thread *thread;
    cjthread = CJThreadGet();
    if (cjthread == nullptr) {
        return;
    }
    ScheduleTraceEvent(TRACE_EV_CJTHREAD_SYSCALL, TRACE_STACK_10, nullptr, 0);
    thread = static_cast<struct Thread *>(cjthread->thread);
    processor = static_cast<struct Processor *>(thread->processor);
    atomic_store(&cjthread->state, CJTHREAD_SYSCALL);
    atomic_store(&processor->state, PROCESSOR_SYSCALL);
    processor->thread = nullptr;
    thread->oldProcessor = processor;
    thread->processor = nullptr;
}

bool SyscallFastExit(struct Processor *oldProcessor)
{
    struct CJThread *cjthread;
    struct Thread *thread;
    ProcessorState expected = PROCESSOR_SYSCALL;
    cjthread = CJThreadGet();
    thread = static_cast<struct Thread *>(cjthread->thread);
    // If the status of the processor remains unchanged, rebind it.
    if (oldProcessor != nullptr && oldProcessor->state == PROCESSOR_SYSCALL &&
        atomic_compare_exchange_strong(&oldProcessor->state, &expected, PROCESSOR_RUNNING)) {
        thread->processor = reinterpret_cast<void *>(oldProcessor);
        oldProcessor->thread = thread;
        ScheduleTraceEvent(TRACE_EV_CJTHREAD_SYSEXIT, -1, nullptr, 1,
                           CJThreadGetId(static_cast<CJThreadHandle>(cjthread)));
        ScheduleTraceEvent(TRACE_EV_CJTHREAD_START, -1, nullptr, 1,
                           CJThreadGetId(static_cast<CJThreadHandle>(cjthread)));
        return true;
    }
    return false;
}

void *SyscallExit0(struct CJThread *cjthread)
{
    struct Thread *thread;
    struct Processor *processor;
    thread = static_cast<struct Thread *>(CJThreadGet()->thread);
#ifdef CANGJIE_ASAN_SUPPORT
    MapleRuntime::Sanitizer::AsanEndSwitchThreadContext(CJThreadGet());
#endif
    auto& context = cjthread->context;
    cjthread->mutator->PreparedToPark(reinterpret_cast<void*>(context.GetPC()),
                                     reinterpret_cast<void*>(context.GetFrameAddress()));
    atomic_store(&cjthread->state, CJTHREAD_READY);
    processor = ProcessorAlloc(cjthread->schedule, nullptr);
    // If there are no idle processors, join the global running queue.
    if (processor == nullptr) {
        ScheduleTraceEvent(TRACE_EV_CJTHREAD_SYSEXIT, -1, nullptr, 1,
                           CJThreadGetId(static_cast<CJThreadHandle>(cjthread)));
        thread->cjthread = nullptr;
        cjthread->thread = nullptr;
        struct Schedule *schedule = cjthread->schedule;
        ScheduleGlobalWrite(&cjthread, 1);
        ProcessorWake(schedule, nullptr);
        ThreadStop(schedule);
    } else {
        thread->processor = static_cast<void *>(processor);
        processor->thread = thread;
        ProcessorLocalWrite(cjthread);
        ScheduleTraceEvent(TRACE_EV_CJTHREAD_SYSEXIT, -1, nullptr, 1,
                           CJThreadGetId(static_cast<CJThreadHandle>(cjthread)));
        ScheduleTraceEvent(TRACE_EV_CJTHREAD_START, -1, nullptr, 1,
                           CJThreadGetId(static_cast<CJThreadHandle>(cjthread)));
    }
    ProcessorSchedule();
    return nullptr;
}

void CJ_WakeIdleProcessorBeforeBlock(void)
{
    struct CJThread *cjthread = CJThreadGet();
    if (cjthread == nullptr || cjthread->schedule == nullptr || cjthread->thread == nullptr) {
        return;
    }
    struct Schedule *schedule = cjthread->schedule;
    // processor.cpp:901. An idle processor exists only when freeNum > 0.
    // freeNum == 0 stays PROCESSOR_SYSCALL. SchmonPreemptSyscall retakes it
    // (schmon.cpp:39-52). Do not dequeue here: a timer-parked task is not on
    // the FIFO, and another head can be a GC carrier.
    if (schedule->schdProcessor.freeNum.load(std::memory_order_relaxed) > 0) {
        ProcessorWake(schedule, nullptr);
    }
}

// Isolate errno TLS address lookup from the caller frame so -O2 does not hoist
// __attribute__((const)) __errno_location() across a CJThread OS-thread migration
// in CJThreadMcall(SyscallExit0, ...).
__attribute__((noinline)) static int ReadThreadErrno(void)
{
    __asm__ volatile("" ::: "memory");
    return errno;
}

__attribute__((noinline)) static void WriteThreadErrno(int err)
{
    __asm__ volatile("" ::: "memory");
    errno = err;
    __asm__ volatile("" ::: "memory");
}

void SyscallExit(void)
{
    struct CJThread *cjthread;
    struct Processor *oldProcessor;
    struct Thread *thread;
    int savedErrno;
    cjthread = CJThreadGet();
    if (cjthread == nullptr) {
        return;
    }
    // SyscallExit0 / ProcessorSchedule can overwrite errno before the
    // C wrappers return. Keep the libc result across the reschedule.
    savedErrno = ReadThreadErrno();
    thread = static_cast<struct Thread *>(cjthread->thread);
    oldProcessor = static_cast<struct Processor *>(thread->oldProcessor);
    // Quick route: The previously bound processor is still in syscall state.
    if (SyscallFastExit(oldProcessor)) {
        atomic_store(&cjthread->state, CJTHREAD_RUNNING);
        WriteThreadErrno(savedErrno);
        return;
    }
#ifdef CANGJIE_ASAN_SUPPORT
    MapleRuntime::Sanitizer::AsanStartSwitchThreadContext(cjthread, ThreadGet()->cjthread0);
#endif
    CJThreadMcall(reinterpret_cast<void *>(SyscallExit0), CJThreadAddr());
    WriteThreadErrno(savedErrno);
}

// Internal native-future wait entry. The caller must be GC-safe and pair a
// true result with SyscallExit after releasing the future mutex.
__attribute__((visibility("hidden"))) bool EnterTaskResultWait(void)
{
    struct CJThread *cjthread = CJThreadGet();
    // External native threads have no cjthread. An already-entered syscall
    // belongs to its outer caller: entering twice would dereference a null
    // processor and exiting twice would steal the outer transition.
    if (cjthread == nullptr || cjthread->state != CJTHREAD_RUNNING || cjthread->thread == nullptr ||
        cjthread->thread->processor == nullptr) {
        return false;
    }
    CJ_WakeIdleProcessorBeforeBlock();
    SyscallEnter();
    return true;
}

__attribute__((visibility("hidden"))) void ExitTaskResultWait(void)
{
    struct CJThread *cjthread = CJThreadGet();
    if (cjthread == nullptr || cjthread->state != CJTHREAD_SYSCALL) {
        return;
    }
    SyscallExit();
}

#ifdef __cplusplus
}
#endif
