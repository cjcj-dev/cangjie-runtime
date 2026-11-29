// Standalone Linux consumer. Temporarily deny new opens in this process only.
package ansi_snapshot_linux

import std.process.ProcessException
import std.unittest.*

@C
struct FileLimit {
    FileLimit(let soft: UInt64, let hard: UInt64) {}
}

foreign func getrlimit(resource: Int32, limit: CPointer<FileLimit>): Int32
foreign func setrlimit(resource: Int32, limit: CPointer<FileLimit>): Int32

private func withoutNewFiles(body: () -> Unit) {
    let nofile: Int32 = 7 // RLIMIT_NOFILE on Linux x86-64
    var saved = FileLimit(0, 0)
    unsafe {
        if (getrlimit(nofile, inout saved) != 0) { throw Exception("getrlimit") }
        var limited = FileLimit(0, saved.hard)
        if (setrlimit(nofile, inout limited) != 0) { throw Exception("setrlimit") }
        try { body() } finally {
            if (setrlimit(nofile, inout saved) != 0) { throw Exception("restore file limit") }
        }
    }
}

main(): Int64 {
    let _ = defaultConfiguration()
    let report = UnitTestCase.create("ansi", body: { => () }).run()
    let printReport = { => report.reportTo(ConsoleReporter(colored: false)) }
    for (attempt in 1..=2) {
        try {
            withoutNewFiles(printReport)
            eprintln("missing ProcessException on attempt ${attempt}")
            return 1
        } catch (e: ProcessException) {
            if (e.message != "Failed to initialize current process.") { throw e }
            println("attempt ${attempt}: ${e.message}")
        }
    }
    printReport()
    withoutNewFiles(printReport) // After success, initialization uses the cached result.
    println("ANSI retry and cached initialization: pass")
    0
}
