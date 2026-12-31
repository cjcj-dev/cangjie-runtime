/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2027. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

package std.collection

private func rejectsReserve(deque: ArrayDeque<Int64>): Bool {
    let contents = deque.toArray()
    let capacity = deque.capacity
    let iter = deque.iterator()
    try {
        deque.reserve(Int64.Max - deque.size)
    } catch (e: OverflowException) {
        return e.message == "The required capacity exceeds the maximum allowed Int64.Max." &&
            deque.capacity == capacity && deque.toArray() == contents && iter.next() == deque.first
    }
    false
}

// The test runner gives this copy of ArrayDeque a capacity limit of 11.
private func rejectsInsertion(front: Bool): Bool {
    let deque = LimitedDeque<Int64>(11)
    deque.addFirst(-1)
    for (i in 0..9) { deque.addLast(i) }
    let storage = deque._data.clone()
    let head = deque._head
    let tail = deque._tail
    let iter = deque.iterator()
    try {
        if (front) {
            deque.addFirst(99)
        } else {
            deque.addLast(99)
        }
    } catch (_: OverflowException) {
        return deque._head == head && deque._tail == tail && deque._data == storage && iter.next() == Some(-1)
    }
    false
}

main(): Int64 {
    runCase("reserve leaves space for the sentinel") { rejectsReserve(ArrayDeque<Int64>()) }
    runCase("failed reserve preserves wrapped contents and iterator") {
        let deque = ArrayDeque<Int64>()
        deque.addFirst(1)
        deque.addLast(2)
        rejectsReserve(deque)
    }
    runCase("growth at both ends") {
        let front = ArrayDeque<Int64>(8)
        let back = ArrayDeque<Int64>(8)
        for (i in 0..8) {
            front.addFirst(7 - i)
            back.addLast(i)
        }
        front.capacity == 12 && back.capacity == 12 && front.toArray() == [0, 1, 2, 3, 4, 5, 6, 7] &&
            back.toArray() == front.toArray()
    }
    runCase("growth saturates at the capacity limit") {
        let deque = LimitedDeque<Int64>(8)
        for (i in 0..8) { deque.addLast(i) }
        deque.capacity == 11 && deque.size == 8
    }
    runCase("full addFirst preserves storage and iterator") { rejectsInsertion(true) }
    runCase("full addLast preserves storage and iterator") { rejectsInsertion(false) }
    runCase("collection heap leaf needs no array access") {
        // A leaf of a logical heap needs no storage, even when doubling its index would wrap.
        let leaf = 1i64 << 62
        let data = [0]
        data.heapify(0, leaf, leaf, {a, b => a.compare(b)})
        data[0] == 0
    }
    runCase("collection heap with a single left child") {
        let data = [99, 1, 4, 3, 2, 98]
        data.heapSort(1, 4, {a, b => a.compare(b)})
        data == [99, 1, 2, 3, 4, 98]
    }
    failures
}
