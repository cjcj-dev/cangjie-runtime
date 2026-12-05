// Run with the test-only package hooks in migration.patch.
import std.collection.concurrent.*
import std.sync.*

struct Key <: Hashable & Equatable<Key> {
    Key(let id: Int64) {}
    public func hashCode(): Int64 { 0 }
    public operator func ==(other: Key): Bool { id == other.id }
    public operator func !=(other: Key): Bool { id != other.id }
}

main(): Int64 {
    let map = ConcurrentHashMap<Key, Int64>(16, concurrencyLevel: 1)
    let writer = spawn {
        for (i in 0..64) {
            try {
                map.add(Key(i), i)
            } catch (e: IllegalStateException) {
                if (e.message == "migration interrupted") { return i }
                throw e
            }
        }
        return -1
    }
    migrationStarted.waitUntilZero(timeout: Duration.second * 5)
    let publisher = spawn { map.add(Key(64), 64) }
    let inserted = writer.get(Duration.second * 5)
    if (inserted <= 0 || publisher.get(Duration.second * 5).isSome()) { return 1 }
    if (map.size != inserted + 1 || map.get(Key(64)) != Some(64)) { return 2 }
    for (i in 0..inserted) {
        if (map.get(Key(i)) != Some(i)) { return 3 }
    }
    return 0
}
