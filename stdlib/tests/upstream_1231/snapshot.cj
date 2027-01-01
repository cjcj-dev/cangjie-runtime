// Licensed under Apache-2.0 with Runtime Library Exception.

main(): Int64 {
    let current = ThreadSnapshot.dumpCurrentThread()
    for (record in ThreadSnapshot.dumpAllThreads()) {
        if (record.id == current.id && !record.stackTrace.isEmpty()) {
            println("current thread and stack frames found")
            return 0
        }
    }
    return 1
}
