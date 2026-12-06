/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

package std.sync

import std.core.{monitorNotify, monitorNotifyAll, monitorWait, mutexCheckStatus, mutexInit, mutexLock, mutexTryLock, mutexUnlock}
import std.time.MonoTime

func newMutexCarrier(): ReferenceMutex {
    let carrier = ReferenceMutex()
    if (mutexInit(carrier)) {
        throw IllegalSynchronizationStateException("Failed to initialize mutex.")
    }
    return carrier
}

func checkMutexOwned(carrier: ReferenceMutex): Unit {
    if (!mutexCheckStatus(carrier)) {
        throwMutexNotOwned()
    }
}

private func throwMutexNotOwned(): Nothing {
    throw IllegalSynchronizationStateException("Cannot unlock mutex: not locked by current thread.")
}

/**
 * @brief Base class for built-in reentrant mutual exclusion concurrency primitives.
 * Instance of the Lock interface can be passed as arguments to `synchronized` expression,
 * which is equivalent to the following transformation
 *        source code      |        semantics
 * ------------------------------------------------------
 *   synchronized(m) {     |  try { m.lock()
 *     foo()               |    foo()
 *   }                     |  } finally { m.unlock() }
 */
public class Mutex <: UniqueLock {
    private let carrier = newMutexCarrier()
    /*
     * @throws IllegalSynchronizationStateException if `ptr` is null
     */
    public init() {}

    /**
     * @brief Acquire the ownership of the lock, blocks if the lock is not available.
     * Support reentrant.
     */
    public func lock(): Unit {
        mutexLock(carrier)
    }

    /**
     * @brief Try to lock the mutex.
     * @return false if the lock is not available;
     * @return returns true, otherwise.
     */
    public func tryLock(): Bool {
        return mutexTryLock(carrier)
    }

    /**
     * @brief Unlock the mutex.
     * If there are other threads blocking on this lock, then wake up one of them.
     * @throws IllegalSynchronizationStateException if the current thread does not hold the lock.
     */
    public func unlock(): Unit {
        let mutex = carrier
        checkMutexOwned(mutex)
        mutexUnlock(mutex)
    }

    /**
     * @brief Generate a Condition instance for the mutex.
     * @throws IllegalSynchronizationStateException if the current thread does not hold the lock.
     */
    public func condition(): Condition {
        let mutex = carrier
        checkMutexOwned(mutex)
        return MutexCondition(mutex)
    }
}

/**
 * Class that encapsulates single reentrant mutex and single condition instance (a.k.a. wait queue) associated with this mutex.
 */
class MutexCondition <: Condition {
    private let mutex: ReferenceMutex
    private let carrier: ReferenceMonitor

    init(mutex: ReferenceMutex) {
        this.mutex = mutex
        carrier = newMonitorCarrier(mutex)
    }

    /**
     * @brief Block until paired `notify` is invoked.
     * @throws IllegalSynchronizationStateException if current thread does not hold this mutex
     */
    public func wait(): Unit {
        checkMutexOwned(mutex)
        monitorWait(carrier, MAX_TIMEOUT_NS)
    }

    /**
     * @brief Block until paired `notify` is invoked or `timeout` passed.
     * @return `true` if event was signalled by other thread;
     * @return `false` on timeout, otherwise.
     * @throws IllegalSynchronizationStateException if current thread does not hold this mutex
     * @throws IllegalArgumentException if `timeout <= Duration.Zero`
     */
    public func wait(timeout!: Duration): Bool {
        let timeoutNanos = getTimeoutNanos(timeout)
        checkMutexOwned(mutex)
        return monitorWait(carrier, timeoutNanos)
    }

    /**
     * @brief Block until paired `notify` is invoked and the `predicate` return true, or the `predicate` always return ture.
     * @throws IllegalSynchronizationStateException if current thread does not hold this mutex
     */
    public func waitUntil(predicate: () -> Bool): Unit {
        checkMutexOwned(mutex)
        let monitor = carrier
        while (!predicate()) {
            monitorWait(monitor, MAX_TIMEOUT_NS)
        }
    }

    /**
     * @brief Block until paired `notify` is invoked and the `predicate` return true, or the `predicate` always return ture, or `timeout` passed.
     * @throws IllegalSynchronizationStateException if current thread does not hold this mutex
     */
    public func waitUntil(predicate: () -> Bool, timeout!: Duration): Bool {
        let timeoutNanos = getTimeoutNanos(timeout)
        checkMutexOwned(mutex)

        let monitor = carrier
        let startTime = MonoTime.now()
        var spentTime = 0
        while (!predicate()) {
            if (spentTime >= timeoutNanos) { // timeout
                return false
            }

            let success = monitorWait(monitor, timeoutNanos - spentTime)
            if (!success) { // timeout
                return false
            }
            spentTime = (MonoTime.now() - startTime).toNanoseconds()
        }
        return true
    }

    /**
     * @brief Wake up a single thread waiting on this mutex (no particular admission policy implied).
     * @throws IllegalSynchronizationStateException if current thread does not hold this mutex
     */
    public func notify(): Unit {
        checkMutexOwned(mutex)
        monitorNotify(carrier)
    }

    /**
     * @brief Wake up all threads waiting on this mutex (no particular admission policy implied).
     * @throws IllegalSynchronizationStateException if current thread does not hold this mutex
     */
    public func notifyAll(): Unit {
        checkMutexOwned(mutex)
        monitorNotifyAll(carrier)
    }

    func getTimeoutNanos(timeout: Duration): Int64 {
        if (timeout <= Duration.Zero) {
            throwInvalidSyncTimeout(timeout)
        }
        return match (timeout > MAX_TIMEOUT_DURATION) {
            case true => MAX_TIMEOUT_NS
            case false => timeout.toNanoseconds()
        }
    }
}

func throwInvalidSyncTimeout(timeout: Duration): Nothing {
    throw IllegalArgumentException("Invalid argument 'timeout': must be positive, got '${timeout}'.")
}
