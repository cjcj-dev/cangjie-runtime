package unittest_pass

import std.unittest.*
import std.unittest.mock.*
import std.unittest.mock.mockmacro.*
import std.unittest.testmacro.*

@Test
class Arithmetic {
    private var base = 0

    @BeforeAll
    func start(): Unit { base = 39 }

    @BeforeEach
    func prepare(): Unit { base++ }

    @AfterEach
    func reset(): Unit { base-- }

    @AfterAll
    func finish(): Unit { @Assert(base, 39) }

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
    @Types[T in <Int64, String>]
    func typed<T>(): Unit {
        let items = Array<T>()
        @PowerAssert(items.size + base == 40)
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

interface Calculator {
    func double(x: Int64): Int64
}

@Test
func mockCall(): Unit {
    let calculator = mock<Calculator>()
    @On(calculator.double(21)).returns(42)
    @Assert(calculator.double(21), 42)
}

@Test
class Benchmarks {
    private var count = 0

    @Bench
    @Configure[warmup: 1, minDuration: Duration.nanosecond, minBatches: 10, batchSize: 4]
    func increment(): Unit { count++ }
}
