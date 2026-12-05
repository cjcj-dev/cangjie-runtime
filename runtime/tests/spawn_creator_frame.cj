// Build with -g -O2 to exercise both the future and no-return spawn entries.
import std.sync.*

func hasMainCreator(): Bool {
    try {
        throw IllegalStateException("child trace")
    } catch (e: Exception) {
        let trace = e.getStackTrace()
        if (trace.isEmpty()) { return false }
        let last = trace[trace.size - 1]
        println(last)
        return last.methodName == "main()" && last.fileName.endsWith("spawn_creator_frame.cj")
    }
}

main(): Int64 {
    let result = spawn { hasMainCreator() }
    if (!result.get(Duration.second * 5)) { return 1 }
    let completed = SyncCounter(1)
    let correct = AtomicBool(false)
    spawn {
        correct.store(hasMainCreator())
        completed.dec()
    }
    completed.waitUntilZero(timeout: Duration.second * 5)
    return if (correct.load()) { 0 } else { 2 }
}
