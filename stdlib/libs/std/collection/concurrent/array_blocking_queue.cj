/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

package std.collection.concurrent

import std.sync.*
import std.time.*

const STATE_BITS: UInt8 = 3
const ROUND_BIT: UInt8 = 2

/**
 * Each index of the array in ArrayBlockingQueue has three types of states:
 * - WRITEABLE: such place can be operated by 'enqueue';
 * - READABLE: such place can be operated by 'dequeue';
 * - LOCK: such place cannot be operated by 'enqueue' and 'dequeue'.
 */
const WRITEABLE: UInt8 = 0
const READABLE: UInt8 = 1
const LOCK: UInt8 = 2
const WRITEABLE_EVEN: UInt8 = WRITEABLE
const WRITEABLE_ODD: UInt8 = (1 << ROUND_BIT) | WRITEABLE
const READABLE_EVEN: UInt8 = READABLE
const READABLE_ODD: UInt8 = (1 << ROUND_BIT) | READABLE
const LOCK_EVEN: UInt8 = LOCK
const LOCK_ODD: UInt8 = (1 << ROUND_BIT) | LOCK

/**
 * ArrayBlockingQueue is a concurrent queue with a blocking mechanism and supports a user-specified upper bound of capacity.
 * It is backed by an array.
 */
public class ArrayBlockingQueue<E> {
    public let capacity: Int64 // the capacity of the queue
    let buffer: Array<E> // buffer to store the elements in the queue
    // Packs eight 8-bit slot states per 64-bit atomic word, eliminating off-heap
    // allocation, C-FFI calls, and ~init() finalizer registration.
    let state: Array<AtomicUInt64>

    let allocated: AtomicUInt64 = AtomicUInt64(0) // index in buffer for the next producer
    let reserved: AtomicUInt64 = AtomicUInt64(0) // index in buffer for the next consumer
    let sendQSize = AtomicUInt64(0) // Number of elements that are enqueuing
    let receiveQSize = AtomicUInt64(0) // Number of elements that are being dequeued
    let sendMonitor = Monitor() // Monitor for blocking the fail receivers
    let receiveMonitor = Monitor() // Monitor for blocking the fail senders

    let unsignedCapacity: UInt64 // the unsigned version of the capacity

    // Restart at slot zero in an even round, including for non-power-of-two capacities.
    private let ticketPeriod: UInt64

    public init(capacity: Int64) {
        if (capacity <= 0) {
            throw IllegalArgumentException("Invalid capacity '${capacity}': expected a positive value.")
        }

        this.capacity = capacity
        buffer = Array(capacity, repeat: unsafe { zeroValue<E>() })
        let wordCount = ((capacity - 1) >> 3) + 1
        state = Array<AtomicUInt64>(wordCount, {_ => AtomicUInt64(0)})

        unsignedCapacity = UInt64(capacity)
        ticketPeriod = UInt64.Max - UInt64.Max % (2 * unsignedCapacity)
    }

    @Deprecated[message: "Use the other version of `init` instead."]
    public init(capacity: Int64, elements: Collection<E>) {
        if (capacity < elements.size) {
            throw IllegalArgumentException("Invalid capacity '${capacity}': expected at least '${elements.size}'.")
        }

        if (capacity <= 0) {
            throw IllegalArgumentException("Invalid capacity '${capacity}': expected a positive value.")
        }

        this.capacity = capacity
        buffer = Array(capacity, repeat: unsafe { zeroValue<E>() })
        let wordCount = ((capacity - 1) >> 3) + 1
        state = Array<AtomicUInt64>(wordCount, {_ => AtomicUInt64(0)})

        unsignedCapacity = UInt64(capacity)
        ticketPeriod = UInt64.Max - UInt64.Max % (2 * unsignedCapacity)

        for (e in elements) {
            tryEnqueue(e)
        }
    }

    /**
     * Returns the number of elements in the BlockingQueue.
     *
     * Accurate in sequential use. During concurrent operations the estimate
     * stays between zero and capacity, but may already be stale when returned.
     */
    @Frozen
    public prop size: Int64 {
        get() {
            // A removal and replacement between the two reads could otherwise
            // count both the removed element and its replacement.
            var front: UInt64
            var rear: UInt64
            do {
                front = reserved.load()
                rear = allocated.load()
            } while (front != reserved.load())
            return Int64(distance(front, rear))
        }
    }

    /**
     * Blocking method to send the element @p element into the tail of the queue.
     * If there is no free space in the queue, the thread calling such method will be blocked,
     * and waiting for another thread calling 'dequeue' method to await.
     *
     * @param element: the element to send into the queue.
     *
     * A successful 'enqueue' will await the threads blocked by calling 'dequeue'.
     */
    @Deprecated[message: "Use member function `public func add(element: E): Unit` instead."]
    public func enqueue(element: E): Unit {
        add(element)
    }

    public func add(element: E): Unit {
        while (!tryAdd(element)) {
            waitForWritableSlot()
        }
    }

    private func waitForWritableSlot(): Unit {
        receiveMonitor.lock()
        sendQSize.fetchAdd(1)
        if (isFull()) {
            receiveMonitor.wait()
        }
        sendQSize.fetchSub(1)
        receiveMonitor.unlock()
    }

    // Mirrors the non-timeout variant: after registering in 'sendQSize',
    // recheck the condition before the (timed) wait. Notifiers read the
    // waiter counters without holding the monitor, so a waiter that skips
    // this recheck can enter 'wait' after a notifier observed an empty
    // waiter set: no notify is issued and the caller sleeps the whole
    // timeout even though a slot is already writable (lost wakeup).
    //
    // Each round waits only for the REMAINING time until the caller's
    // deadline, and exits once it is reached: otherwise a condition that
    // never becomes true (eternally full queue) would re-enter
    // 'wait(timeout:)' with the full timeout forever and 'add(element,
    // timeout:)' would never return false at its deadline. Note
    // 'Monitor.wait(timeout:)' requires a positive duration, so the
    // deadline check must precede the call.
    private func waitForWritableSlot(timeout: Duration): Duration {
        receiveMonitor.lock()
        let startTime = MonoTime.now()
        sendQSize.fetchAdd(1)
        while (isFull()) {
            let elapsed = MonoTime.now() - startTime
            if (elapsed >= timeout) {
                break
            }
            receiveMonitor.wait(timeout: timeout - elapsed)
        }
        sendQSize.fetchSub(1)
        let endTime = MonoTime.now()
        receiveMonitor.unlock()
        timeout - (endTime - startTime)
    }

    public func add(element: E, timeout: Duration): Bool {
        var total = timeout
        while (true) {
            if (tryAdd(element)) {
                return true
            }
            if (total <= Duration.Zero) {
                break
            }
            total = waitForWritableSlot(total)
        }
        return false
    }

    @Deprecated[message: "Use member function `public func add(element: E, timeout: Duration): Bool` instead."]
    public func enqueue(element: E, timeout: Duration): Bool {
        add(element, timeout)
    }

    /**
     * Blocking method to get and remove the element at the head of the queue.
     * If the queue is empty, the thread calling such method will be blocked,
     * and waiting for another thread calling 'enqueue' method to await.
     *
     * A successful 'dequeue' will await blocked threads calling 'enqueue'.
     */
    @Deprecated[message: "Use member function `public func remove(): E` instead."]
    public func dequeue(): E {
        remove()
    }

    public func remove(): E {
        while (true) {
            let (found, index, lockedState) = tryClaimRemove() // cjlint-ignore !G.VAR.02 used by remove()
            if (found) {
                let e = buffer[index]
                buffer[index] = unsafe { zeroValue<E>() }
                releaseRemovedSlot(index, lockedState)
                return e
            }

            waitForReadableSlot()
        }
        throw Exception("Unreachable code.")
    }

    private func waitForReadableSlot(): Unit {

        sendMonitor.lock()
        receiveQSize.fetchAdd(1)
        if (size == 0) {
            sendMonitor.wait()
        }
        receiveQSize.fetchSub(1)
        sendMonitor.unlock()
    }

    // Mirrors the non-timeout variant: after registering in 'receiveQSize',
    // recheck the condition before the (timed) wait. Notifiers read the
    // waiter counters without holding the monitor, so a waiter that skips
    // this recheck can enter 'wait' after a notifier observed an empty
    // waiter set: no notify is issued and the caller sleeps the whole
    // timeout even though an element is already readable (lost wakeup).
    //
    // Each round waits only for the REMAINING time until the caller's
    // deadline, and exits once it is reached: otherwise a condition that
    // never becomes true (eternally empty queue) would re-enter
    // 'wait(timeout:)' with the full timeout forever and 'remove(timeout:)'
    // would never return None at its deadline. Note
    // 'Monitor.wait(timeout:)' requires a positive duration, so the
    // deadline check must precede the call.
    private func waitForReadableSlot(timeout: Duration): Duration {
        sendMonitor.lock()
        let startTime = MonoTime.now()
        receiveQSize.fetchAdd(1)
        while (size == 0) {
            let elapsed = MonoTime.now() - startTime
            if (elapsed >= timeout) {
                break
            }
            sendMonitor.wait(timeout: timeout - elapsed)
        }
        receiveQSize.fetchSub(1)
        let endTime = MonoTime.now()
        sendMonitor.unlock()
        timeout - (endTime - startTime)
    }

    public func remove(timeout: Duration): Option<E> {
        var total = timeout
        while (true) {
            if (let Some(e) <- tryRemove()) {
                return Some(e)
            }
            if (total <= Duration.Zero) {
                break
            }
            total = waitForReadableSlot(total)
        }
        return None<E>
    }

    @Deprecated[message: "Use member function `public func remove(timeout: Duration): Option<E>` instead."]
    public func dequeue(timeout: Duration): Option<E> {
        remove(timeout)
    }

    /**
     * Gets the head of the queue, but does not remove it.
     * Such method is non-blocking.
     *
     * @return:
     * - Some(v): if we successfully gets the element at the head of the queue.
     * - None: if the queue is empty, and we fails to get the head of the queue.
     */
    @Deprecated[message: "Use member function `public func peek(): Option<E>` instead."]
    public func head(): Option<E> {
        peek()
    }

    @Frozen
    public func peek(): Option<E> {
        while (true) {
            let roundIndex = reserved.load() // LP: if returns 'None<E>'
            let round = getRound(roundIndex)
            let index = getIndex(roundIndex)
            let roundState = stateLoad(index)
            let roundBit = roundState >> ROUND_BIT

            if (matchState(round, roundBit, roundState & STATE_BITS, READABLE)) {
                // This state claim excludes removers until the payload copy finishes.
                if (stateCas(index, roundState, lockState(roundBit))) {
                    if (reserved.load() == roundIndex) { // LP: if returns 'Some(e)'
                        let e = buffer[index]
                        stateStore(index, roundState)
                        return Some(e)
                    } else {
                        stateStore(index, roundState)
                    }
                }
            } else if (roundIndex == allocated.load()) {
                return None<E>
            }
        }
        return None<E>
    }

    /**
     * Non-blocking method to send the element @p element to the tail of the queue.
     * A successful 'tryEnqueue' will await blocked threads calling 'dequeue'.
     *
     * @param element: the element to send into the queue.
     *
     * @return:
     * - true: if @p element is successfully pushed at the tail of the queue.
     * - false: if the queue is full.
     */
    @Deprecated[message: "Use member function `public func tryAdd(element: E): Bool` instead."]
    public func tryEnqueue(element: E): Bool {
        tryAdd(element)
    }

    @Frozen
    @OverflowWrapping
    public func tryAdd(element: E): Bool {
        while (true) {
            let roundIndex = allocated.load() // LP: if returns 'false'
            let round = getRound(roundIndex)
            let index = getIndex(roundIndex)
            let roundState = stateLoad(index)
            let roundBit = roundState >> ROUND_BIT

            if (matchState(round, roundBit, roundState & STATE_BITS, WRITEABLE)) {
                if (!allocated.compareAndSwap(roundIndex, nextTicket(roundIndex))) { // LP: if returns true
                    continue
                }

                buffer[index] = element
                stateStore(index, readableState(roundBit))

                if (receiveQSize.load() != 0) {
                    sendMonitor.lock()
                    sendMonitor.notify()
                    sendMonitor.unlock()
                }
                return true
            } else if (distance(reserved.load(), roundIndex) == unsignedCapacity) {
                return false // buffer full
            }
        }
        return false
    }

    /**
     * Non-blocking method to get and remove the head of the queue.
     * A successful 'tryDequeue' will await blocked threads calling 'enqueue'.
     *
     * @return:
     * - Some(v): if gets and removes the element at the head of the queue successfully.
     * - None: if the queue is empty.
     */
    @Deprecated[message: "Use member function `public func tryRemove(): Option<E>` instead."]
    public func tryDequeue(): Option<E> {
        tryRemove()
    }

    @Frozen
    @OverflowWrapping
    public func tryRemove(): Option<E> {
        let (found, index, lockedState) = tryClaimRemove()
        if (!found) {
            return None<E>
        }
        let e = buffer[index]
        buffer[index] = unsafe { zeroValue<E>() }
        releaseRemovedSlot(index, lockedState)
        return Some(e)
    }

    // Returns (found, index, lockedState). A successful state CAS owns the
    // slot until the caller reads and clears its payload.
    @Frozen
    @OverflowWrapping
    private func tryClaimRemove(): (Bool, Int64, UInt8) {
        while (true) {
            let roundIndex = reserved.load() // LP: if the queue is reported empty
            let round = getRound(roundIndex)
            let index = getIndex(roundIndex)
            let roundState = stateLoad(index)
            let roundBit = roundState >> ROUND_BIT

            if (matchState(round, roundBit, roundState & STATE_BITS, READABLE)) {
                // Claim the same slot state as peek before advancing reserved.
                // A prior READABLE observation alone would let a remover clear
                // the slot after peek's reservation check but during its copy.
                let lockedState = lockState(roundBit)
                if (!stateCas(index, roundState, lockedState)) {
                    continue
                }

                if (reserved.compareAndSwap(roundIndex, nextTicket(roundIndex))) { // LP: a slot is claimed
                    return (true, index, lockedState)
                }
                stateStore(index, roundState)
            } else if (roundIndex == allocated.load()) {
                return (false, 0, 0) // buffer empty
            }
        }
        return (false, 0, 0)
    }

    @Frozen
    private func releaseRemovedSlot(index: Int64, lockedState: UInt8): Unit {
        let roundBit = lockedState >> ROUND_BIT // cjlint-ignore !G.VAR.02 reused for store and wakeup
        // The caller owns LOCK through payload clearing; release it for reuse.
        stateStore(index, writeableState(roundBit))

        if (sendQSize.load() != 0) {
            receiveMonitor.lock()
            receiveMonitor.notify()
            receiveMonitor.unlock()
        }
    }

    @Frozen
    @OverflowWrapping
    private func stateLoad(index: Int64): UInt8 {
        let shift = UInt64((index & 7) << 3)
        return UInt8((state[index >> 3].load() >> shift) & 0xFFu64)
    }

    @Frozen
    @OverflowWrapping
    private func stateStore(index: Int64, newState: UInt8): Unit {
        let atom = state[index >> 3]
        let shift = UInt64((index & 7) << 3)
        let clearMask = !(0xFFu64 << shift)
        let setBits = UInt64(newState) << shift
        var cur = atom.load()
        while (true) {
            let next = (cur & clearMask) | setBits
            if (atom.compareAndSwap(cur, next)) {
                return
            }
            cur = atom.load()
        }
    }

    @Frozen
    @OverflowWrapping
    private func stateCas(index: Int64, expectedState: UInt8, desiredState: UInt8): Bool {
        let atom = state[index >> 3]
        let shift = UInt64((index & 7) << 3)
        let clearMask = !(0xFFu64 << shift)
        let setBits = UInt64(desiredState) << shift
        var cur = atom.load()
        while (true) {
            if (UInt8((cur >> shift) & 0xFFu64) != expectedState) {
                return false
            }
            let next = (cur & clearMask) | setBits
            if (atom.compareAndSwap(cur, next)) {
                return true
            }
            cur = atom.load()
        }
        return false
    }

    @Frozen
    private func nextTicket(ticket: UInt64): UInt64 {
        let next = ticket + 1
        return if (next == ticketPeriod) { 0 } else { next }
    }

    @Frozen
    private func distance(front: UInt64, rear: UInt64): UInt64 {
        return if (rear >= front) { rear - front } else { ticketPeriod - front + rear }
    }

    @Frozen
    private func isFull(): Bool {
        return distance(reserved.load(), allocated.load()) == unsignedCapacity
    }

    @Frozen
    private func getRound(roundIndex: UInt64): UInt64 {
        return roundIndex / unsignedCapacity
    }

    @Frozen
    private func getIndex(roundIndex: UInt64): Int64 {
        return Int64(roundIndex % unsignedCapacity)
    }
}

@Frozen
func readableState(roundBit: UInt8): UInt8 {
    return if (roundBit == 1) {
        READABLE_ODD
    } else {
        READABLE_EVEN
    }
}

@Frozen
func writeableState(roundBit: UInt8): UInt8 {
    return if (roundBit == 1) {
        WRITEABLE_EVEN
    } else {
        WRITEABLE_ODD
    }
}

@Frozen
func lockState(roundBit: UInt8): UInt8 {
    return if (roundBit == 1) {
        LOCK_ODD
    } else {
        LOCK_EVEN
    }
}

/**
 * Justify whether the round and the state are matching the expectations.
 */
@Frozen
func matchState(round: UInt64, roundBit: UInt8, state: UInt8, expectState: UInt8) {
    if (UInt8(round & 1) == roundBit && state == expectState) {
        return true
    }
    return false
}
