// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <dlfcn.h>
#include <future>
#include <thread>

#include "Cangjie.h"
#include "Sync/Sync.h"

using namespace MapleRuntime;

namespace {
struct MutexProbe {
    pthread_mutex_t* mutex;
    std::promise<bool> reached;
    bool attempted = false;
};

thread_local MutexProbe* activeProbe = nullptr;
} // namespace

// Observe the exact mutex requested by the runtime and then delegate to libc.
extern "C" int pthread_mutex_lock(pthread_mutex_t* mutex)
{
    static const auto lock = reinterpret_cast<decltype(&pthread_mutex_lock)>(dlsym(RTLD_NEXT, "pthread_mutex_lock"));
    if (lock == nullptr) {
        std::abort();
    }
    if (activeProbe != nullptr && activeProbe->mutex == mutex) {
        if (pthread_mutex_trylock(mutex) != EBUSY) {
            std::abort();
        }
        activeProbe->attempted = true;
        activeProbe->reached.set_value(true);
    }
    return lock(mutex);
}

namespace {
template<class Wake>
bool CheckEmptyQueue(const char* name, Waitqueue& queue, bool expectLock, Wake wake)
{
    if (WaitqueueGetWaitNum(&queue) != 0) {
        return false;
    }
    MutexProbe probe{&queue.mutex, {}, false};
    auto reached = probe.reached.get_future();
    std::promise<void> locked;
    std::promise<void> returned;
    auto hasLock = locked.get_future();
    auto hasReturned = returned.get_future();
    bool attempted = false;
    bool blocked = false;
    std::thread holder([&] {
        if (pthread_mutex_lock(probe.mutex) != 0) {
            std::abort();
        }
        locked.set_value();
        attempted = reached.get();
        if (attempted) {
            blocked = hasReturned.wait_for(std::chrono::milliseconds(20)) == std::future_status::timeout;
        }
        if (pthread_mutex_unlock(probe.mutex) != 0) {
            std::abort();
        }
    });
    hasLock.get();
    activeProbe = &probe;
    const bool expectedResult = wake();
    activeProbe = nullptr;
    if (!probe.attempted) {
        probe.reached.set_value(false);
    }
    returned.set_value();
    holder.join();
    const bool passed = expectedResult && attempted == expectLock && blocked == expectLock;
    std::printf("%s %s (lock_attempt=%d, blocked=%d)\n", passed ? "PASS" : "FAIL", name, attempted, blocked);
    return passed;
}

void* CheckMonitor(void* result)
{
    CJMutex mutex{};
    CJMonitor monitor{nullptr,
#ifdef __arm__
                      0,
#endif
                      HeapSlot<>(zpointer::null), false, {}};
    NativeWaitSet waitSet{};
    if (MCC_MutexInit(&mutex) != 0 || MCC_WaitQueueForMonitorInit(&monitor) != 0 ||
        WaitqueueNew(&waitSet.wq) != 0) {
        return nullptr;
    }
    // Model an initialized monitor whose queue has already been drained.
    monitor.waitNative.store(&waitSet, std::memory_order_relaxed);
    MCC_MutexLock(&mutex);
    const bool one = CheckEmptyQueue("MCC_MonitorNotify", waitSet.wq, false, [&] {
        MCC_MonitorNotify(&monitor);
        return true;
    });
    const bool all = CheckEmptyQueue("MCC_MonitorNotifyAll", waitSet.wq, false, [&] {
        MCC_MonitorNotifyAll(&monitor);
        return true;
    });
    MCC_MutexUnlock(&mutex);
    *static_cast<bool*>(result) = WaitqueueDelete(&waitSet.wq) == 0 && one && all;
    return nullptr;
}
} // namespace

int main()
{
    Waitqueue queue{};
    if (WaitqueueNew(&queue) != 0) {
        return 2;
    }
    const bool one = CheckEmptyQueue("WaitqueueWakeOne", queue, true, [&] {
        return WaitqueueWakeOne(&queue, nullptr, nullptr) == ERRNO_QUEUE_IS_EMPTY;
    });
    const bool all = CheckEmptyQueue("WaitqueueWakeAll", queue, true, [&] {
        return WaitqueueWakeAll(&queue, nullptr, nullptr) == ERRNO_QUEUE_IS_EMPTY;
    });
    if (WaitqueueDelete(&queue) != 0) {
        return 2;
    }

    RuntimeParam params{};
    params.heapParam.heapSize = 64 * 1024;
    params.coParam.processorNum = 4;
    if (InitCJRuntime(&params) != E_OK) {
        return 2;
    }
    bool monitorPassed = false;
    auto task = RunCJTask(CheckMonitor, &monitorPassed);
    void* result = nullptr;
    const bool completed = task != nullptr && GetTaskRet(task, &result) == E_OK;
    if (task != nullptr) {
        ReleaseHandle(task);
    }
    const bool stopped = FiniCJRuntime() == E_OK;
    return completed && stopped && one && all && monitorPassed ? 0 : 1;
}
