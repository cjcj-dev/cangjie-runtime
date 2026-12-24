package unittest_fail

import std.unittest.*
import std.unittest.testmacro.*

@Test
class Failing {
    @TestCase
    func passes(): Unit { @Expect(1 + 1, 2) }

    @TestCase
    func failsAssert(): Unit { @Assert(1 + 1, 3) }

    @TestCase
    func failsExpect(): Unit { @Expect("left", "right") }

    @TestCase
    func throws(): Unit { throw Exception("unexpected") }
}
