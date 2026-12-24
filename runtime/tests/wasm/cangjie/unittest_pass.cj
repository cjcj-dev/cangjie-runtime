package unittest_pass

import std.unittest.*
import std.unittest.testmacro.*

@Test
class Arithmetic {
    private var base = 0

    @BeforeEach
    func prepare(): Unit { base = 40 }

    @TestCase
    func adds(): Unit {
        @Assert(base + 2, 42)
        @Expect(base != 2)
    }

    @TestCase[x in [1, 2, 3]]
    func parameterized(x: Int64): Unit {
        @Expect(x * x >= x)
    }

    @TestCase
    func throws(): Unit {
        @AssertThrows[IllegalArgumentException](throw IllegalArgumentException("expected"))
    }
}

@Test
func standalone(): Unit {
    @Expect("wasm".size, 4)
}
