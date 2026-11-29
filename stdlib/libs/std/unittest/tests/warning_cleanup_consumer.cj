// Compile as a standalone consumer against the built stdlib.
package warning_cleanup_consumer

import std.unittest.*
import std.unittest.common.PrettyText

private struct Reading <: NearEquatable<Reading, Int64> {
    Reading(let value: Int64) {}

    public func isNear(other: Reading, delta!: Int64): Bool {
        other.value - delta <= value && value <= other.value + delta
    }
}

main(): Int64 {
    let trace = StringBuilder()
    let suite = TestSuite.builder("warning cleanup")
        .beforeEach({ => trace.append("<"); () })
        .afterEach({ => trace.append(">"); () })
        .add(UnitTestCase.create("pass", body: { => trace.append("p"); () }))
        .add(UnitTestCase.create("error", body: { =>
            trace.append("e")
            throw Exception("expected test error")
        })).build()
    let report = suite.runTests()
    if (trace.toString() != "<p><e>" || report.caseCount != 2 || report.passedCount != 1 || report.errorCount != 1) {
        eprintln("trace=${trace.toString()} cases=${report.caseCount} passed=${report.passedCount} errors=${report.errorCount}")
        return 1
    }

    let text = PrettyText()
    text.fillLimitedSpace(1) { text.append("full width") }
    if (text.toString() != "full width") { return 2 }

    let a = Reading(1)
    let b = Reading(3)
    if (!isNearExpansion(a, b, delta: 2, cmpType: "EQ", overloadHack: false) ||
        isNearExpansion(a, b, delta: 1, cmpType: "EQ")) { return 3 }
    println("suite and lifecycle, default pretty printer, named and default near-comparison overload: pass")
    0
}
