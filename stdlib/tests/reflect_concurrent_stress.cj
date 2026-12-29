// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

package reflectstress

import std.collection.concurrent.*
import std.objectpool.*
import std.reflect.*
import std.runtime.gc
import std.sync.*

func check(ok: Bool, message: String): Unit {
    if (!ok) { throw IllegalStateException(message) }
}

func parallel(count: Int64, work: (Int64) -> Unit): Unit {
    let gate = Barrier(count)
    let jobs = Array(count) { i =>
        spawn {
            gate.wait()
            work(i)
        }
    }
    for (job in jobs) { job.get(Duration.second * 60) }
}

@Annotation
public class Tag {
    public const init() {}
}

@Annotation
public class Other {
    public const init() {}
}

@Tag
@Other
public class Route {
    public var key = "index"
    public var count = 0
    public init() {}
    public func run(id: Int64): Int64 { id }
    public func run(key: String): String { key }
    public prop length: Int64 {
        get() { key.size }
    }
}

@Tag
public class Item {
    let busy = AtomicBool(false)
    var uses = 0
}

func reflectTest(): Unit {
    let route = Route()
    let arg = [TypeInfo.of<Int64>()]
    let published = AtomicOptionReference<InstanceFunctionInfo>(None)
    parallel(128) { i =>
        let info = ClassTypeInfo.of(route)
        check(info.name == "Route" && info.qualifiedName == "reflectstress.Route", "type names")
        if (i % 2 == 0) { check(info.constructors.size == 1, "constructor") }
        for (_ in 0..500) {
            check(refEq(info, TypeInfo.of<Route>()), "type identity")
            let fn = info.getInstanceFunction("run", arg)
            published.compareAndSwap(None, fn)
            check(refEq(fn, published.load().getOrThrow()), "function identity")
            check(info.getInstanceVariable("count").name == "count", "variable")
            check(info.instanceVariables.size == 2 && info.instanceProperties.size == 1, "members")
            check(info.findAnnotation<Tag>().isSome() && info.findAnnotation<Object>().isNone(), "annotations")
            check(TypeInfo.of<Item>().findAnnotation<Tag>().isSome(), "single annotation")
        }
    }
    let t = ClassTypeInfo.of<Route>()
    check(t.getInstanceFunctions("run").size == 2, "overloads")
    check(t.getInstanceFunction("run", [TypeInfo.of<String>()]).parameters[0].typeInfo == TypeInfo.of<String>(),
        "overload signature")
    try {
        t.getInstanceFunction("run", Array<TypeInfo>())
        throw Exception("accepted wrong arity")
    } catch (e: InfoNotFoundException) {
        check(e.message == "Instance func 'run' not found.", "function exception")
    }
    try {
        t.getInstanceVariable("absent")
        throw Exception("accepted unknown field")
    } catch (e: InfoNotFoundException) {
        check(e.message.contains("absent") && e.message.contains(t.qualifiedName), "field exception")
    }
    // Downcasts expose mutable arrays. A name/annotation result cannot outlive an edit.
    let items = (t.instanceVariables as Array<InstanceVariableInfo>).getOrThrow()
    items[0] = items[1]
    check(refEq(t.getInstanceVariable(items[1].name), items[1]), "mutated variables")
    let annotations = (TypeInfo.of<Item>().annotations as Array<Annotation>).getOrThrow()
    annotations[0] = Other()
    check(TypeInfo.of<Item>().findAnnotation<Tag>().isNone(), "mutated annotations")
    println("PASS reflection")
}

func poolTest(): Unit {
    let calls = AtomicInt64(0)
    let pool = ObjectPool<Item>({=> Item()}, resetFunc: { item =>
        check(item.busy.compareAndSwap(false, true), "duplicate pool checkout")
        item.uses++
        calls.fetchAdd(1)
        item
    })
    let a = pool.get()
    let b = pool.get()
    a.busy.store(false)
    b.busy.store(false)
    pool.put(a)
    pool.put(b)
    gc(heavy: true)
    check(refEq(a, pool.get()) && refEq(b, pool.get()), "pool order")
    check(a.uses == 2 && b.uses == 2, "reset on new and reused")
    parallel(128) { _ =>
        for (_ in 0..1000) {
            let x = pool.get()
            let y = pool.get()
            check(x.busy.swap(false) && y.busy.swap(false), "pool lease")
            pool.put(x)
            pool.put(y)
        }
    }
    check(calls.load() == 256004, "reset count")
    println("PASS object pool")
}

func mapTest(): Unit {
    let m = ConcurrentHashMap<Int64, String>()
    check(m.replace(1, "absent").isNone() && m.size == 0, "replace absent")
    parallel(128) { w =>
        for (i in 0..256) {
            let k = i * 128 + w
            let v = k.toString()
            check(m.add(k, v).isNone(), "insert")
            check(m.replace(k, "x") == Some(v), "replace")
            check(m.get(k) == Some("x"), "read")
            check(m.remove(k) == Some("x"), "remove")
            check(m.addIfAbsent(k, v).isNone(), "reinsert")
        }
    }
    gc(heavy: true)
    check(m.size == 32768, "size")
    for (i in 0..32768) { check(m[i] == i.toString(), "migration") }
    let nested = ConcurrentHashMap<Int64, ?String>()
    nested.add(1, None)
    check(nested.get(1).isSome() && nested.replace(1, "new").isSome(), "nested option")
    println("PASS concurrent map")
}

func queueTest(): Unit {
    let q = LinkedBlockingQueue<Int64>(3)
    check(q.remove(Duration.millisecond).isNone(), "empty timeout")
    for (i in 0..3) { check(q.tryAdd(i), "fill") }
    check(!q.add(4, Duration.millisecond), "full timeout")
    for (i in 0..3) { check(q.tryRemove() == Some(i), "drain") }
    let seen = Array(16000, {_ => AtomicBool(false)})
    parallel(64) { w =>
        for (i in 0..500) {
            if (w < 32) {
                let v = w * 500 + i
                if (i % 2 == 0) { q.add(v) } else { check(q.add(v, Duration.second * 10), "timed add") }
            } else {
                let v = if (i % 2 == 0) { q.remove() } else { q.remove(Duration.second * 10).getOrThrow() }
                check(!seen[v].swap(true), "duplicate dequeue")
            }
        }
    }
    for (flag in seen) { check(flag.load(), "missing element") }
    let ring = ArrayBlockingQueue<Int64>(64)
    let linked = ConcurrentLinkedQueue<Int64>()
    parallel(32) { w =>
        for (i in 0..500) {
            ring.add(i + w)
            linked.add(ring.remove())
            linked.remove().getOrThrow()
        }
    }
    check(q.size == 0 && ring.size == 0 && linked.size == 0, "queue size")
    println("PASS queues")
}

class Counter {
    var value = 0
}

func lockTest(): Unit {
    for (fair in [true, false]) {
        let rw = ReadWriteLock(fair: fair)
        let r = rw.readLock
        let w = rw.writeLock
        r.lock()
        check(r.tryLock() && !w.tryLock(), "recursive read")
        r.unlock()
        try {
            w.lock()
            throw Exception("accepted upgrade")
        } catch (_: IllegalSynchronizationStateException) {}
        r.unlock()
        try {
            r.unlock()
            throw Exception("extra unlock")
        } catch (_: IllegalSynchronizationStateException) {}
        w.lock()
        w.lock()
        r.lock()
        w.unlock()
        w.unlock()
        r.unlock()
        w.lock()
        let changed = w.condition()
        w.unlock()
        let ready = SyncCounter(1)
        let waiter = spawn {
            w.lock()
            w.lock()
            ready.dec()
            check(changed.wait(timeout: Duration.second * 5), "condition")
            w.unlock()
            w.unlock()
        }
        ready.waitUntilZero()
        w.lock()
        changed.notify()
        w.unlock()
        waiter.get()
        let x = Counter()
        let y = Counter()
        let mutex = ReentrantMutex()
        let sem = Semaphore(7)
        parallel(64) { id =>
            for (i in 0..300) {
                sem.acquire()
                synchronized(mutex) { y.value++ }
                sem.release()
                if ((i + id) % 4 == 0) {
                    w.lock()
                    x.value++
                    w.unlock()
                } else {
                    r.lock()
                    let old = x.value
                    r.lock()
                    check(x.value == old, "read isolation")
                    r.unlock()
                    r.unlock()
                }
            }
        }
        check(x.value == 4800 && y.value == 19200 && sem.count == 7, "lock counts")
    }
    println("PASS locks and semaphore")
}

main(): Unit {
    reflectTest()
    poolTest()
    mapTest()
    queueTest()
    lockTest()
}
