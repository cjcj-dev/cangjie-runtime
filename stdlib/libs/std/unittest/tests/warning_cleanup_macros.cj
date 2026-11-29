// Compile with --test to exercise the public macro expansions.
package warning_cleanup_macros

import std.unittest.*
import std.unittest.testmacro.*

@Test
class WarningCleanupMacros {
    private var before = 0

    @BeforeEach
    func setUp() { before++ }

    @TestCase
    func expansion() {
        @Assert(before == 1)
        @Assert(before, 1)
        @Assert(1.5, 1.51, delta: 0.1)
    }

    @TestCase
    @Skip[true]
    func skipped() { throw Exception("skipped case executed") }
}
