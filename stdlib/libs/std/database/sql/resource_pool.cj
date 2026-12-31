/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

package std.database.sql

import std.collection.ArrayList
import std.collection.concurrent.LinkedBlockingQueue
import std.time.DateTime
import std.sync.{Timer, CatchupStyle, AtomicBool, Mutex}

class ResourcePool<T> <: Pool<T> & Equatable<ResourcePool<T>> {
    let mux = Mutex()
    let liveEntries = ArrayList<Entry<T>>()
    let idleEntry: LinkedBlockingQueue<Entry<T>>
    var options: Options<T>
    var ticker: Timer
    var entryCount: Int32
    var isclosed = AtomicBool(false)

    init(options: Options<T>) {
        this.options = options
        idleEntry = LinkedBlockingQueue<Entry<T>>()
        entryCount = 0
        ticker = Timer.once(Duration.hour) {=> ()}
        this.keepaliveTime = options.keepaliveTime
    }

    /**
     * Maximum number of connections in the connection pool. If the value is less than or equal to 0, the value is Int32.Max.
     * If the configured value is smaller than the current value, the setting takes effect only after idle connections are reclaimed.
     */
    public mut prop maxSize: Int32 {
        get() {
            synchronized(mux) {
                options.maxSize
            }
        }
        set(value) {
            let toDiscard = ArrayList<Entry<T>>()
            synchronized(mux) {
                let newValue = if (value <= 0) {
                    Int32.Max
                } else {
                    value
                }
                options.maxSize = newValue
                var excess = entryCount - newValue
                while (excess > 0) {
                    match (idleEntry.tryRemove()) {
                        case Some(e) =>
                            e.isIdle = false
                            toDiscard.add(e)
                            excess--
                        case None => break
                    }
                }
            }
            for (e in toDiscard) {
                this.discard(e)
            }
        }
    }
    /**
     * Maximum number of idle connections. If the number of idle connections exceeds this value, the excess connections are disconnected.
     * If the value is less than or equal to 0, Int32.Max is used.
     */
    public mut prop maxIdleSize: Int32 {
        get() {
            synchronized(mux) {
                options.maxIdleSize
            }
        }
        set(value) {
            synchronized(mux) {
                options.maxIdleSize = if (value <= 0) { Int32.Max } else { value }
            }
        }
    }

    mut prop keepaliveTime: Duration {
        get() {
            synchronized(mux) {
                options.keepaliveTime
            }
        }
        set(value) {
            synchronized(mux) {
                if (isclosed.load()) { return }
                // Validate the interval before cancelling the current timer.
                let next = Timer.repeat(Duration.second, value, checkLife, style: Delay)
                ticker.cancel()
                ticker = next
                options.keepaliveTime = value
            }
        }
    }

    func checkLife(): Unit {
        if (isclosed.load()) {
            return
        }
        checkMaxLifeTime()
        checkIdleTimeout()
    }

    func checkMaxLifeTime() {
        let count: Int64
        synchronized(mux) {
            count = idleEntry.size
        }
        let survivors = ArrayList<Entry<T>>()
        for (_ in 0..count) {
            let item = idleEntry.tryRemove()
            match (item) {
                case Some(v) =>
                    synchronized(mux) {
                        v.isIdle = false
                    }
                    if (!v.isValid || isclosed.load() ||
                        DateTime.now().toUnixTimeStamp() - v.creationTime > options.maxLifeTime) {
                        v.isValid = false
                        this.discard(v)
                    } else {
                        survivors.add(v)
                    }
                case _ => break
            }
        }
        for (entry in survivors) {
            this.release(entry)
        }
    }

    func checkIdleTimeout() {
        let idleCount: Int64
        synchronized(mux) {
            idleCount = idleEntry.size
        }
        let list = ArrayList<Entry<T>>()

        for (_ in 0..idleCount) {
            let item = idleEntry.tryRemove()
            match (item) {
                case Some(v) =>
                    synchronized(mux) {
                        v.isIdle = false
                    }
                    if (v.isValid && !isclosed.load()) {
                        appendLegalIdleEntry(v, list)
                    } else {
                        v.isValid = false
                        this.discard(v)
                    }
                case _ => break
            }
        }
        for (entry in list) {
            this.release(entry)
        }
    }

    func getIdleEntry(timeout: Duration): Option<Entry<T>> {
        if (let Some(v) <- idleEntry.remove(timeout)) {
            let (closed, valid) = synchronized(mux) {
                v.isIdle = false
                (isclosed.load(), v.isValid && !v.discarded)
            }
            if (closed) {
                this.discard(v)
                return None
            }
            if (valid) {
                return v
            }
            this.discard(v)
        } else {
            if (isclosed.load()) {
                return None
            }
            throw SqlException("Acquired entries exceed maxSize '${maxSize}'.")
        }

        let canCreate = synchronized(mux) {
            if (isclosed.load()) {
                return None
            }
            if (entryCount >= options.maxSize) {
                false
            } else {
                entryCount++
                true
            }
        }

        if (!canCreate) {
            throw SqlException("Acquired entries exceed maxSize '${maxSize}'.")
        }

        try {
            return createEntry()
        } catch (e: Exception) {
            synchronized(mux) {
                if (entryCount > 0) {
                    entryCount--
                }
            }
            throw e
        }
    }

    public func acquire(timeout: Duration): Option<Entry<T>> {
        let shouldCreate: Bool
        synchronized(mux) {
            if (isclosed.load()) {
                return None
            }
            shouldCreate = idleEntry.size == 0 && entryCount < options.maxSize
            if (shouldCreate) {
                entryCount++
            }
        }
        if (shouldCreate) {
            try {
                return createEntry()
            } catch (e: Exception) {
                synchronized(mux) {
                    if (entryCount > 0) {
                        entryCount--
                    }
                }
                throw e
            }
        }
        return getIdleEntry(timeout)
    }

    func createEntry(): Option<Entry<T>> {
        var value = options.constructor()
        match (value) {
            case Some(v) =>
                let entry = Entry<T>(this, v)
                let closed = synchronized(mux) {
                    if (isclosed.load()) {
                        entry.discarded = true
                        entry.isValid = false
                        true
                    } else {
                        liveEntries.add(entry)
                        false
                    }
                }
                if (closed) {
                    try {
                        options.destructor(entry.value)
                    } finally {
                        synchronized(mux) {
                            if (entryCount > 0) {
                                entryCount--
                            }
                        }
                    }
                    return None
                }
                return entry
            case None => throw Exception("Internal error: failed to create entry from constructor.")
        }
    }

    private func removeLiveEntryLocked(entry: Entry<T>): Unit {
        for (i in 0..liveEntries.size) {
            if (refEq(liveEntries[i], entry)) {
                liveEntries.remove(at: i)
                return
            }
        }
    }

    public func release(entry: Entry<T>): Option<Unit> {
        match (entry.pool as ResourcePool<T>) {
            case Some(p) =>
                if (p != this) {
                    throw SqlException("The entry is owned by another pool.")
                }
            case None => throw SqlException("The entry is not owned by any pool.")
        }

        if (isclosed.load() || !entry.isValid ||
            DateTime.now().toUnixTimeStamp() - entry.creationTime > options.maxLifeTime) {
            entry.isValid = false
            this.discard(entry)
            return
        }

        let requeued = synchronized(mux) {
            if (isclosed.load() || !entry.isValid || entry.discarded) {
                false
            } else if (entry.isIdle) {
                true
            } else if (entryCount > options.maxSize || idleEntry.size >= Int64(options.maxSize)) {
                false
            } else if (idleEntry.tryAdd(entry)) {
                entry.isIdle = true
                true
            } else {
                false
            }
        }
        if (!requeued) {
            entry.isValid = false
            this.discard(entry)
        }
        return
    }

    public func discard(entry: Entry<T>): Option<Unit> {
        match (entry.pool as ResourcePool<T>) {
            case Some(p) =>
                if (p != this) {
                    throw SqlException("The entry is owned by another pool.")
                }
            case None => throw SqlException("The entry is not owned by any pool.")
        }
        let shouldDestroy = synchronized(mux) {
            if (entry.discarded) {
                false
            } else {
                entry.discarded = true
                entry.isValid = false
                entry.isIdle = false
                removeLiveEntryLocked(entry)
                true
            }
        }
        if (shouldDestroy) {
            try {
                options.destructor(entry.value)
            } finally {
                synchronized(mux) {
                    if (entryCount > 0) {
                        entryCount--
                    }
                }
            }
        }
        return
    }

    public func isClosed() {
        return isclosed.load()
    }

    public func close() {
        if (!isclosed.compareAndSwap(false, true)) { // compareAndSwap return true if the value equal first parameter.
            return
        }
        let toClose = ArrayList<Entry<T>>()
        synchronized(mux) {
            ticker.cancel()
            while (let Some(v) <- idleEntry.tryRemove()) {
                v.isIdle = false
                toClose.add(v)
            }
        }
        for (v in toClose) {
            this.discard(v)
        }
    }

    public operator func !=(other: ResourcePool<T>): Bool {
        return !(this == other)
    }

    public operator func ==(other: ResourcePool<T>): Bool {
        return refEq(this, other)
    }

    func appendLegalIdleEntry(v: Entry<T>, list: ArrayList<Entry<T>>): Unit {
        var idle = v.idleDuration()
        let maxIdleLimit = synchronized(mux) {
            if (options.maxIdleSize < options.maxSize) { options.maxIdleSize } else { options.maxSize }
        }
        if (idle > options.idleTimeout || Int32(list.size) >= maxIdleLimit ||
            DateTime.now().toUnixTimeStamp() - v.creationTime > options.maxLifeTime) {
            try {
                v.isValid = false
                this.discard(v)
            } catch (e: Exception) {
                eprintln("exception ${e.message}")
            }
        } else {
            list.add(v)
        }
    }
}
