package unittest_report

import std.unittest.*
import std.unittest.testmacro.*

main(): Int64 {
    let result = TestSuite.builder("InProcess")
        .add(UnitTestCase.create("pass") { => @Expect(2 + 2, 4) })
        .add(UnitTestCase.create("fail") { => @Assert(2 + 2, 5) })
        .build()
        .runTests()
    result.reportTo(ConsoleReporter(colored: false))
    if (result.caseCount == 2 && result.passedCount == 1 && result.failedCount == 1 && result.errorCount == 0) {
        return 0
    }
    1
}
