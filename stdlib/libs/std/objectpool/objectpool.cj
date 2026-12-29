/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

package std.objectpool

import std.collection.concurrent.*
import std.sync.*

const POOL_COUNT: Int64 = 64
const MIN_SIZE: Int64 = 1 << 10
const MAX_SIZE: Int64 = 1 << 31

const SLOT_EMPTY: Int64 = 0
const SLOT_WRITING: Int64 = 1
const SLOT_FULL: Int64 = 2
const SLOT_READING: Int64 = 3

// Lock-free 2-slot fast path per shard backed by a lazily allocated
// ConcurrentLinkedQueue overflow. Each fast slot uses an inline primitive
// AtomicInt64 4-state handoff (EMPTY -> WRITING -> FULL -> READING -> EMPTY)
// so hot get()/put() paths avoid both mutexes and runtime atomic-ref calls.
// User callbacks always run outside shard operations.
@When[backend == "cjnative"]
class PoolShard<T> where T <: Object {
    // Leading cache-line padding keeps each shard's hot fields and its
    // immediately following slotState allocation isolated from adjacent shards.
    private let pad0: Int64 = 0
    private let pad1: Int64 = 0
    private let pad2: Int64 = 0
    private let pad3: Int64 = 0
    private let pad4: Int64 = 0
    private let pad5: Int64 = 0
    private let pad6: Int64 = 0
    private let pad7: Int64 = 0
    let slotState = AtomicInt64(SLOT_EMPTY)
    var slotItem: ?T = None
    private let secondState = AtomicInt64(SLOT_EMPTY)
    private var secondItem: ?T = None
    private let overflow = AtomicOptionReference<ConcurrentLinkedQueue<T>>(None)

    func takeSlow(): ?T {
        let state = secondState
        if (state.load() == SLOT_FULL && state.compareAndSwap(SLOT_FULL, SLOT_READING)) {
            let item = secondItem
            secondItem = None
            state.store(SLOT_EMPTY)
            return item
        }
        if (let Some(queue) <- overflow.load()) {
            return queue.remove()
        }
        return None
    }

    func putSlow(item: T): Unit {
        let state = secondState
        if (state.load() == SLOT_EMPTY && state.compareAndSwap(SLOT_EMPTY, SLOT_WRITING)) {
            secondItem = Some(item)
            state.store(SLOT_FULL)
            return
        }
        let queue = match (overflow.load()) {
            case Some(q) => q
            case None =>
                let created = ConcurrentLinkedQueue<T>()
                if (overflow.compareAndSwap(None, Some(created))) {
                    created
                } else {
                    overflow.load().getOrThrow()
                }
        }
        queue.add(item)
    }
}

@Deprecated
@When[backend == "cjnative"]
public class ObjectPool<T> where T <: Object {
    let pool: Array<PoolShard<T>>
    let newFunc: () -> T
    let resetFunc: Option<(T) -> T>

    public init(newFunc: () -> T, resetFunc!: Option<(T) -> T> = None) {
        pool = Array(POOL_COUNT, {_ => PoolShard<T>()})
        this.newFunc = newFunc
        this.resetFunc = resetFunc
    }

    @Frozen
    private static func shardIndex(): Int64 {
        // POOL_COUNT - 1 (63): literal keeps immediate bitmask folding in @Frozen.
        return Thread.currentThread.id & 63
    }

    private func getSlow(shard: PoolShard<T>): T {
        let object = match (shard.takeSlow()) {
            case Some(cached) => cached
            case None => newFunc()
        }
        if (let Some(resetFn) <- resetFunc) {
            return resetFn(object)
        }
        return object
    }

    @Frozen
    public func get(): T {
        let shard = pool[shardIndex()]
        let state = shard.slotState
        if (state.compareAndSwap(2, 3)) {
            let item = shard.slotItem
            shard.slotItem = None
            state.store(0)
            if (let Some(object) <- item) {
                if (let Some(resetFn) <- resetFunc) {
                    return resetFn(object)
                }
                return object
            }
        }
        return getSlow(shard)
    }

    @Frozen
    public func put(item: T): Unit {
        let shard = pool[shardIndex()]
        let state = shard.slotState
        if (state.compareAndSwap(0, 1)) {
            shard.slotItem = Some(item)
            state.store(2)
            return
        }
        shard.putSlow(item)
    }
}
