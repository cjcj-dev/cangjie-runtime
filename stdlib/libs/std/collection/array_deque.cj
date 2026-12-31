/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

/**
 * @file
 *
 * This file defines ArrayDeque and related classes.
 */
package std.collection

public class ArrayDeque<T> <: Deque<T> {
    // The array used to store the elements of the queue.
    var _data: Array<T>

    // The default capacity of the array.
    private static const DEFAULT_CAPACITY: Int64 = 8

    protected var _version: Int64 = 0

    var _head: Int64 = 0
    var _tail: Int64 = 0

    public init() {
        _data = Array<T>(DEFAULT_CAPACITY, repeat: unsafe { zeroValue<T>() })
    }

    public init(capacity: Int64) {
        if (capacity < 0) {
            throw IllegalArgumentException(invalidCapacityMessage(capacity))
        }
        let cap = if (capacity < DEFAULT_CAPACITY) {
            DEFAULT_CAPACITY
        } else {
            capacity
        }
        _data = Array<T>(cap, repeat: unsafe { zeroValue<T>() })
    }

    public prop size: Int64 {
        get() {
            if (_head > _tail) {
                return _data.size - _head + _tail
            }
            return _tail - _head
        }
    }

    public prop first: ?T {
        get() {
            if (_head == _tail) {
                return None
            }
            return unsafe { _data.getUnchecked(_head) }
        }
    }

    public prop last: ?T {
        get() {
            if (_head == _tail) {
                return None
            }
            if (_tail == 0) {
                return unsafe { _data.getUnchecked(_data.size - 1) }
            }
            return unsafe { _data.getUnchecked(_tail - 1) }
        }
    }

    public prop capacity: Int64 {
        get() {
            return _data.size
        }
    }

    public func isEmpty(): Bool {
        return _head == _tail
    }

    @Frozen
    @OverflowWrapping
    public func addFirst(element: T): Unit {
        var newHead = if (_head == 0) {
            _data.size - 1
        } else {
            _head - 1
        }
        if (newHead == _tail) {
            grow()
            newHead = _data.size - 1
        }
        _data[newHead] = element
        _head = newHead
        incModCount()
    }

    @Frozen
    @OverflowWrapping
    public func addLast(element: T): Unit {
        var newTail = if (_tail == _data.size - 1) {
            0
        } else {
            _tail + 1
        }
        if (newTail == _head) {
            grow()
            newTail = _tail + 1
        }
        unsafe { _data.setUnchecked(_tail, element) }
        _tail = newTail
        _version++
    }

    @OverflowWrapping
    public func removeFirst(): ?T {
        if (_head == _tail) {
            return None
        }
        let res = unsafe { _data.getUnchecked(_head) }
        unsafe { _data.setUnchecked(_head, zeroValue<T>()) }

        _head = if (_head == _data.size - 1) {
            0
        } else {
            _head + 1
        }

        incModCount()
        return res
    }

    @OverflowWrapping
    public func removeLast(): ?T {
        if (_head == _tail) {
            return None
        }

        _tail = if (_tail == 0) {
            _data.size - 1
        } else {
            _tail - 1
        }

        let res = unsafe { _data.getUnchecked(_tail) }
        unsafe { _data.setUnchecked(_tail, zeroValue<T>()) }
        incModCount()
        return res
    }

    // Grow before consuming the spare slot. The live range becomes [0, size).
    @Frozen
    private func grow(minCapacity!: Int64 = 0): Unit {
        let oldCapacity = _data.size
        if (oldCapacity == Int64.Max) {
            throw OverflowException("The required capacity exceeds the maximum allowed Int64.Max.")
        }
        let increment = oldCapacity >> 1
        var newCapacity = if (oldCapacity > Int64.Max - increment) {
            Int64.Max
        } else {
            oldCapacity + increment
        }
        if (newCapacity < minCapacity) {
            newCapacity = minCapacity
        }
        let newArr: Array<T> = Array<T>(newCapacity, repeat: unsafe { zeroValue<T>() })
        let newSize = size

        if (_head < _tail) {
            // `copyTo(dst, srcStart, dstStart, copyLen)`: the live elements sit
            // at [_head, _tail) in the old buffer and must land at [0, ...) in
            // the new one; swapping the offsets drops or corrupts elements.
            _data.copyTo(newArr, _head, 0, _tail - _head)
        } else if (newSize != 0) {
            let count = _data.size - _head
            _data.copyTo(newArr, _head, 0, count)
            _data.copyTo(newArr, 0, count, _tail)
        }
        _head = 0
        _tail = newSize
        _data = newArr
    }

    @OverflowWrapping
    public func toArray(): Array<T> {
        if (_head <= _tail) {
            return _data[_head.._tail].clone()
        }
        let newArr = Array<T>(size, repeat: unsafe { zeroValue<T>() })
        let length = _data.size - _head
        _data.copyTo(newArr, _head, 0, length)
        _data.copyTo(newArr, 0, length, _tail)
        return newArr
    }

    @Frozen
    @OverflowWrapping
    public func clear(): Unit {
        let data = _data
        let zero = unsafe { zeroValue<T>() }
        let tail = _tail
        // Zero each contiguous span without a wrap check per element.
        var i = _head
        if (i > tail) {
            while (i < data.size) {
                unsafe { data.setUnchecked(i, zero) }
                i++
            }
            i = 0
        }
        while (i < tail) {
            unsafe { data.setUnchecked(i, zero) }
            i++
        }
        _head = 0
        _tail = 0
        incModCount()
    }

    @Frozen
    public func reserve(additional: Int64): Unit {
        // Keep one slot empty so the tail never catches the head during insertion.
        let count = size
        let free = _data.size - count - 1
        if (additional <= free) {
            return
        }
        if (additional > Int64.Max - count - 1) {
            throw OverflowException("The required capacity exceeds the maximum allowed Int64.Max.")
        }
        grow(minCapacity: count + additional + 1)
        incModCount()
    }

    @Frozen
    public func iterator(): Iterator<T> {
        return ArrayDequeIterator<T>(this)
    }

    @Frozen
    @OverflowWrapping
    private func incModCount(): Unit {
        _version++
    }
}

private class ArrayDequeIterator<T> <: Iterator<T> {
    private var myData: ArrayDeque<T>
    private var myIndex: Int64
    private let lockVersion: Int64

    @Frozen
    init(data: ArrayDeque<T>) {
        myData = data
        lockVersion = data._version
        myIndex = data._head
    }

    @Frozen
    public func next(): ?T {
        if (myData._version != lockVersion) {
            throw ConcurrentModificationException()
        }
        if (myIndex == myData._tail) {
            return None
        }
        let res = unsafe { myData._data.getUnchecked(myIndex) }
        myIndex = if (myIndex == myData._data.size - 1) {
            0
        } else {
            myIndex + 1
        }
        return res
    }
}

extend<T> ArrayDeque<T> <: ToString where T <: ToString {
    public func toString(): String {
        return collectionToString<ArrayDeque<T>, T>(this)
    }
}
