// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
import std.collection.*
import std.collection.concurrent.*
import std.sort.*
import std.reflect.TypeInfo
import rt_sched.schedLiveCJThreadGetName

foreign func CJ_MRT_GetCurrentCJThread(): CPointer<Unit>

private func check(ok: Bool, message: String): Unit {
    if (!ok) { throw IllegalStateException(message) }
}

private func expectMutation(action: () -> Unit): Unit {
    try {
        action()
    } catch (_: ConcurrentModificationException) {
        return
    }
    throw IllegalStateException("missing ConcurrentModificationException")
}

private func checkSort(stable: Bool): Unit {
    for (desc in [false, true]) {
        let data = Array<Float64>(4096, {i => if (i % 4 == 0) { Float64.NaN } else { Float64(4096 - i) }})
        sort(data, stable: stable, descending: desc)
        for (i in 0..data.size) {
            let j = if (desc) { data.size - 1 - i } else { i }
            if (i >= 3072) {
                check(data[j].isNaN(), "NaN placement")
            } else {
                check(data[j] == Float64(i + 1 + i / 3), "non-NaN permutation")
            }
        }
    }
    for (variant in 0..5) {
        let list = ArrayList<Int64>([3, 1, 2])
        let mutate = { =>
            if (list.size == 3) { list.add(4) }
        }
        let compare = {a: Int64, b: Int64 => mutate(); a.compare(b)}
        expectMutation {
            match (variant) {
                case 0 => sort(list, by: compare, stable: stable)
                case 1 => sort(list, lessThan: {a, b => mutate(); a < b}, stable: stable)
                case 2 => sort(list, key: {a => mutate(); a}, stable: stable)
                case 3 => list.sortBy(stable: stable, comparator: compare)
                case _ => list.sortBy(comparator: compare)
            }
        }
        check(list.toArray() == [3, 1, 2, 4], "callback mutation overwritten")
    }
    let list = ArrayList<Int64>([4, 3, 1, 2])
    let it = list.iterator()
    try {
        sort(list, by: {a, b =>
            if (a == 1 || b == 1) { throw IllegalArgumentException("stop") }
            a.compare(b)
        }, stable: stable)
        throw IllegalStateException("callback exception lost")
    } catch (_: IllegalArgumentException) {}
    check(list.toArray() == [4, 3, 1, 2] && it.next() == Some(4), "failed sort committed")
    sort(list, stable: stable)
    check(list.toArray() == [1, 2, 3, 4], "sort writeback")
    expectMutation { it.next(); () }
    let beforeClear = list.iterator()
    list.clear()
    expectMutation { beforeClear.next(); () }
    sort(list, stable: stable)
}

private func checkThreadName(): Unit {
    let target = Thread.currentThread
    let original = target.name
    try {
        let writers = Array<Future<Unit>>(4, {i =>
            spawn {
                for (j in 0..500) { target.name = "worker-${i}-${j}" }
            }
        })
        for (w in writers) { w.get() }
        // The scheduler stores a NUL-terminated name on the live thread.
        // Read it only after joining all setters, while the target is current.
        let name = unsafe {
            let handle = CJ_MRT_GetCurrentCJThread()
            var ptr = schedLiveCJThreadGetName(UInt64(handle.toUIntNative()))
            CString(CPointer<CPointer<UInt8>>(inout ptr).read()).toString()
        }
        check(name == target.name && name.endsWith("-499"), "runtime and Thread names disagree")
    } finally {
        target.name = original
    }
}

main() {
    checkSort(false)
    checkSort(true)
    let q = ConcurrentLinkedQueue<String>()
    for (i in 0..4096) { q.add(i.toString()) }
    let it = q.iterator()
    for (i in 0..2048) { check(q.remove() == Some(i.toString()), "queue removal") }
    for (i in 2048..4096) { check(it.next() == Some(i.toString()), "consumed queue slot") }
    check(it.next().isNone(), "queue end")
    check("x字🙂y"[1..8].split("") == ["字", "🙂"], "slice split")
    check("a字🙂".split("", 2) == ["a", "字🙂"], "bounded split")
    let truncated = unsafe { String.fromUtf8Unchecked([0xe2, 0x82]) }
    check(truncated.split("")[0].size == 2, "truncated rune exceeded input")
    try {
        TypeInfo.get("Array<Int64>trailing")
        throw IllegalStateException("trailing type text accepted")
    } catch (_: IllegalArgumentException) {}
    checkThreadName()
    println("PASS stdlib backport")
}
