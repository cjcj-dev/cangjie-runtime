import std.runtime.*

private func check(ok: Bool, message: String) {
    if (!ok) { throw IllegalStateException(message) }
}

main() {
    // Allocate consecutively, but install only A and B. Their Fibonacci hashes
    // differ by a multiple of 16, even when earlier keys exist in the process.
    let keys = Array<ThreadLocal<Int64>>(256, { _ => ThreadLocal<Int64>() })
    let a = keys[80]
    let b = keys[96]
    a.set(1)
    b.set(2)
    a.set(None)
    b.set(3)
    check(b.get() == Some(3), "replacement lost")
    b.set(None)
    check(b.get().isNone(), "deleted value resurfaced behind a tombstone")

    // Grow the direct prefix in a fresh map. Then churn distinct hash
    // slots so compaction must preserve both direct and hashed values.
    let growth = spawn {
        for (i in [0, 16, 32, 64]) { keys[i].set(i) }
        for (i in 65..keys.size) {
            keys[i].set(i)
            keys[i].set(None)
        }
        for (i in [0, 16, 32, 64]) { check(keys[i].get() == Some(i), "growth or compaction") }
        for (i in 65..keys.size) { check(keys[i].get().isNone(), "compaction resurrected a key") }
    }
    growth.get()

    for (i in 0..keys.size) { keys[i].set(i) }
    for (i in 0..keys.size : 2) { keys[i].set(None) }
    gc(heavy: true)
    for (i in 0..keys.size) {
        check(keys[i].get() == (if (i % 2 == 0) { None<Int64> } else { Some(i) }), "resize or deletion")
    }
    let nested = ThreadLocal<Option<Int64>>()
    nested.set(Some(None<Int64>))
    check(nested.get().getOrThrow().isNone(), "nested option")
    nested.set(None)
    check(nested.get().isNone(), "nested cleanup")

    let low = keys[1]
    let high = keys[255]
    for (_ in 0..8) {
        let jobs = Array<Future<Unit>>(128, { i => spawn {
            check(low.get().isNone() && high.get().isNone(), "inherited context")
            try {
                low.set(i)
                high.set(-i)
                sleep(Duration.millisecond)
                check(low.get() == Some(i) && high.get() == Some(-i), "context changed across suspension")
                throw IllegalArgumentException("exit")
            } catch (_: IllegalArgumentException) {
            } finally {
                low.set(None)
                high.set(None)
            }
            check(low.get().isNone() && high.get().isNone(), "exception cleanup")
        } })
        for (job in jobs) { job.get() }
        gc(heavy: true)
    }
    check(low.get() == Some(1) && high.get() == Some(255), "parent context")
    println("PASS ThreadLocal collision, resize, isolation and cleanup")
}
