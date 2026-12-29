import std.collection.concurrent.ConcurrentHashMap
import std.runtime.GC
import std.sync.Barrier

private const WORKERS: Int64 = 32
private const ROUNDS: Int64 = 1024

private func exerciseResize(): Unit {
    let map = ConcurrentHashMap<Int64, Int64>(1, concurrencyLevel: 4)
    let start = Barrier(WORKERS)
    map.put(-1, 0)
    let jobs = Array(WORKERS) { id =>
        spawn {
            start.wait()
            for (i in 0..ROUNDS) {
                // Private keys drive growth while every writer contends for the same counter.
                let key = i * WORKERS + id
                if (map.put(key, key).isSome()) { throw Exception("duplicate key ${key}") }
                map.entryView(key) { entry => entry.value = entry.value.getOrThrow() + 1 }
                if (i % 2 == 0 && map.remove(key) != Some(key + 1)) {
                    throw Exception("wrong value removed for ${key}")
                }
                map.entryView(-1) { entry => entry.value = entry.value.getOrThrow() + 1 }
                if (id == 0 && i % 128 == 0) { GC() }
            }
        }
    }
    // Bound the wait so a cycle fails the test even when all writers are parked.
    for (job in jobs) { job.get(Duration.second * 15) }
    if (map[-1] != WORKERS * ROUNDS || map.size != WORKERS * ROUNDS / 2 + 1) {
        throw Exception("counter=${map[-1]}, size=${map.size}")
    }
    for (key in 0..(WORKERS * ROUNDS)) {
        let expected = if ((key / WORKERS) % 2 == 0) { None<Int64> } else { Some(key + 1) }
        if (map.get(key) != expected) { throw Exception("wrong value after resize for ${key}") }
    }
}

main() {
    // Restart at minimum capacity to repeat the closely spaced early resizes.
    for (_ in 0..4) { exerciseResize() }
}
