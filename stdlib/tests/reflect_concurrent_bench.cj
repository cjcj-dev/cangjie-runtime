// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

// Compile with -O2 --static-std against each build. Times are elapsed ns for n operations per worker.
package reflectbench

import std.collection.concurrent.*
import std.objectpool.*
import std.reflect.*
import std.sync.*
import std.time.MonoTime

@Annotation
public class Marker {
    public const init() {}
}

@Marker
public class Handler {
    public var value = 0
    public var name = "route"
    public func index(): Unit {}
    public func show(): Unit {}
    public func dispatch(id: Int64): Int64 { id }
    public func dispatch(id: String): String { id }
}

func measure(label: String, workers: Int64, n: Int64, body: (Int64, Int64) -> Int64): Unit {
    let ready = SyncCounter(workers)
    let start = SyncCounter(1)
    let jobs = Array(workers) { w =>
        spawn {
            let warm = body(w, n / 10)
            ready.dec()
            start.waitUntilZero()
            warm + body(w, n)
        }
    }
    ready.waitUntilZero()
    let clock = MonoTime.now()
    start.dec()
    var sum = 0
    for (job in jobs) { sum += job.get() }
    let elapsed = (MonoTime.now() - clock).toNanoseconds()
    println("${label} ${workers} ${n * workers} ${elapsed} ${sum}")
}

func reflection(): Unit {
    let obj = Handler()
    let info = ClassTypeInfo.of(obj)
    let args = [TypeInfo.of<Int64>()]
    let fn = info.getInstanceFunction("dispatch", args)
    let field = info.getInstanceVariable("name")
    let ann = info.findAnnotation<Marker>().getOrThrow()
    measure("type", 1, 2000000) { _, n =>
        var sum = 0
        for (_ in 0..n) { if (refEq(info, TypeInfo.of<Handler>())) { sum++ } }
        sum
    }
    measure("class", 1, 2000000) { _, n =>
        var sum = 0
        for (_ in 0..n) { if (refEq(info, ClassTypeInfo.of(obj))) { sum++ } }
        sum
    }
    measure("function", 1, 350000) { _, n =>
        var sum = 0
        for (_ in 0..n) { if (refEq(fn, info.getInstanceFunction("dispatch", args))) { sum++ } }
        sum
    }
    measure("variable", 1, 500000) { _, n =>
        var sum = 0
        for (_ in 0..n) { if (refEq(field, info.getInstanceVariable("name"))) { sum++ } }
        sum
    }
    measure("annotation", 1, 1500000) { _, n =>
        var sum = 0
        for (_ in 0..n) { if (refEq(ann, info.findAnnotation<Marker>().getOrThrow())) { sum++ } }
        sum
    }
    measure("type", 16, 40000) { _, n =>
        var sum = 0
        for (_ in 0..n) { if (refEq(info, TypeInfo.of<Handler>())) { sum++ } }
        sum
    }
}

func registry(workers: Int64): Unit {
    let keys = Array(4096) { i => "/api/route/${i}" }
    let map = ConcurrentHashMap<String, Int64>(8192)
    for (i in 0..keys.size) { map.add(keys[i], i) }
    let scale = if (workers == 1) { 4 } else { 1 }
    measure("read", workers, 600000 * scale) { w, n =>
        var sum = 0
        for (i in 0..n) {
            let k = (i * 151 + w * 491) & 4095
            sum += map.get(keys[k]).getOrThrow()
        }
        sum
    }
    measure("readHeavy", workers, 400000 * scale) { w, n =>
        var sum = 0
        for (i in 0..n) {
            let k = (i * 151 + w * 491) & 4095
            if (i % 20 == 0) {
                sum += map.add(keys[k], k).getOrThrow()
            } else {
                sum += map.get(keys[k]).getOrThrow()
            }
        }
        sum
    }
    measure("mixed", workers, 250000 * scale) { w, n =>
        var sum = 0
        for (i in 0..n) {
            let k = (i * 151 + w * 491) & 4095
            let key = keys[k]
            match (i % 10) {
                case 0 => sum += map.add(key, k).getOrThrow()
                case 1 => sum += map.replace(key, k).getOrThrow()
                case _ => sum += map.get(key).getOrThrow()
            }
        }
        sum
    }
}

func poolReuse(workers: Int64): Unit {
    let pool = ObjectPool<Handler>({=> Handler()})
    let scale = if (workers == 1) { 4 } else { 1 }
    measure("pool", workers, 400000 * scale) { _, n =>
        var sum = 0
        for (_ in 0..n) {
            let obj = pool.get()
            sum += obj.value
            obj.value = 1
            pool.put(obj)
        }
        sum
    }
}

func locks(workers: Int64): Unit {
    let m = ReentrantMutex()
    let rw = ReadWriteLock()
    let read = rw.readLock
    let write = rw.writeLock
    let count = if (workers == 1) { 1000000 } else { 20000 }
    measure("mutex", workers, count) { _, n =>
        for (_ in 0..n) { m.lock(); m.unlock() }
        n
    }
    measure("reader", workers, count) { _, n =>
        for (_ in 0..n) { read.lock(); read.unlock() }
        n
    }
    measure("writer", workers, count) { _, n =>
        for (_ in 0..n) { write.lock(); write.unlock() }
        n
    }
}

func queues(): Unit {
    let sem = Semaphore(1)
    measure("semaphore", 1, 1000000) { _, n =>
        for (_ in 0..n) { sem.acquire(); sem.release() }
        n
    }
    let q = LinkedBlockingQueue<Int64>(32)
    measure("linked", 1, 500000) { _, n =>
        var sum = 0
        for (i in 0..n) { q.add(i); sum += q.remove() }
        sum
    }
}

main(args: Array<String>): Unit {
    let group = if (args.isEmpty()) { "all" } else { args[0] }
    if (group == "reflect" || group == "all") { reflection() }
    for (workers in [1, 16]) {
        if (group == "map${workers}" || group == "all") { registry(workers) }
        if (group == "pool" || group == "all") { poolReuse(workers) }
        if (group == "locks" || group == "all") { locks(workers) }
    }
    if (group == "queue" || group == "all") { queues() }
}
