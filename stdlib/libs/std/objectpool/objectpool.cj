/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

package std.objectpool

import std.collection.concurrent.*

const POOL_COUNT: UInt64 = 50 // count of LocalPool in each ObjectPool
const MIN_SIZE: Int64 = 1 << 10
const MAX_SIZE: Int64 = 1 << 31

// Keep the oldest item directly in the shard. Only bursts need a queue.
// The same shard can serve multiple threads, so move the head and its
// overflow together. User callbacks always run outside this lock.
@When[backend == "cjnative"]
class PoolShard<T> where T <: Object {
    private let lock = ReferenceMutex()
    private var first: ?T = None
    private let overflow = ConcurrentLinkedQueue<T>()
    private var hasOverflow = false

    init() {
        if (!lock.initialize()) {
            throw IllegalStateException("Object pool mutex initialization failed")
        }
    }

    func take(): ?T {
        lock.lock()
        try {
            let item = first
            if (hasOverflow) {
                first = overflow.remove()
                hasOverflow = first.isSome()
            } else {
                first = None
            }
            return item
        } finally {
            lock.unlock()
        }
    }

    func put(item: T): Unit {
        lock.lock()
        try {
            if (first.isNone()) {
                first = item
            } else {
                overflow.add(item)
                hasOverflow = true
            }
        } finally {
            lock.unlock()
        }
    }
}

@Deprecated
@When[backend == "cjnative"]
public class ObjectPool<T> where T <: Object {
    let pool: Array<PoolShard<T>>
    let newFunc: () -> T
    let resetFunc: Option<(T) -> T>

    public init(newFunc: () -> T, resetFunc!: Option<(T) -> T> = None) {
        pool = Array(Int64(POOL_COUNT), {_ => PoolShard<T>()})
        this.newFunc = newFunc
        this.resetFunc = resetFunc
    }

    @Frozen
    @OverflowWrapping
    private static func shardIndex(): Int64 {
        return Int64(UInt64(Thread.currentThread.id) % POOL_COUNT)
    }

    @Frozen
    public func get(): T {
        if (let Some(object) <- pool[shardIndex()].take()) {
            if (let Some(resetFn) <- resetFunc) {
                return resetFn(object)
            }
            return object
        }

        if (let Some(resetFn) <- resetFunc) {
            return resetFn(newFunc())
        }
        return newFunc()
    }

    @Frozen
    public func put(item: T): Unit {
        pool[shardIndex()].put(item)
    }
}
