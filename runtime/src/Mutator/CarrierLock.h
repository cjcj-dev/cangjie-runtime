// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
#pragma once
#include <atomic>
#include <mutex>
#include "Base/SysCall.h"
#include <pthread.h>

namespace MapleRuntime {
// zLock.inline.hpp:45-74. The carrier owns the recursion depth. The Linux
// contention word parks and wakes waiters only on the contended path.
class CarrierLock {
public:
    void lock()
    {
#if defined(__linux__)
        const pthread_t self = pthread_self();
        if (owner.load(std::memory_order_relaxed) != self) {
            int empty = 0;
            if (!__atomic_compare_exchange_n(&state, &empty, 1, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
                while (__atomic_exchange_n(&state, 2, __ATOMIC_ACQUIRE) != 0) {
                    Futex(&state, FUTEX_WAIT_PRIVATE, 2);
                }
            }
            owner.store(self, std::memory_order_relaxed);
        }
        ++depth;
#else
        mutex.lock();
#endif
    }
    void unlock()
    {
#if defined(__linux__)
        if (--depth == 0) {
            owner.store(0, std::memory_order_relaxed);
            if (__atomic_exchange_n(&state, 0, __ATOMIC_RELEASE) == 2) { Futex(&state, FUTEX_WAKE_PRIVATE, 1); }
        }
#else
        mutex.unlock();
#endif
    }
private:
#if defined(__linux__)
    std::atomic<pthread_t> owner{0};
    unsigned depth = 0;
    int state = 0;
#else
    std::recursive_mutex mutex;
#endif
};
}
