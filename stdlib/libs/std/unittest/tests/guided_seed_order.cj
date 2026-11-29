// Standalone native consumer: construct two new coverage edges in a fixed seed run.
package guided_seed_order

import std.collection.ArrayList
import std.unittest.*
import std.unittest.prop_test.{Generator, Generators, RandomSource}

foreign func __cj_sancov_pc_guard_ctor(count: UInt64): CPointer<UInt32>
foreign func __sanitizer_cov_trace_pc_guard(guard: CPointer<UInt32>): Unit

private struct SeedMark <: Arbitrary<SeedMark> {
    SeedMark(let value: UInt64) {}

    public static func arbitrary(source: RandomSource): Generator<SeedMark> {
        // Uniform draws replay the selected seed's history even at nonzero temperature.
        Generators.single(SeedMark(source.nextUInt64()))
    }
}

main(): Int64 {
    let config = Configuration()
    config.set(KeyRandomSeed.randomSeed, 42)
    config.set(KeyCoverageGuided.coverageGuided, true)
    config.set(KeyCoverageGuidedInitialSeeds.coverageGuidedInitialSeeds, 4)
    config.set(KeyGenerationSteps.generationSteps, 6)
    let seen = ArrayList<UInt64>()
    let guards = unsafe { __cj_sancov_pc_guard_ctor(2) }
    if (guards.isNull()) { throw Exception("could not allocate coverage guards") }
    let test = UnitTestCase.createParameterized<SeedMark>("seed order", random<SeedMark>(), configuration: config) {
        mark =>
        seen.add(mark.value)
        // Distinct edges make only the first two seeds score high.
        if (seen.size <= 2) {
            unsafe { __sanitizer_cov_trace_pc_guard(guards + (seen.size - 1)) }
        }
    }
    let report = try { test.run() } finally { unsafe { LibC.free(guards) } }
    if (report.passedCount != 1 || seen.size != 6) { return 1 }

    // The provider for the next body is prepared at the end of each iteration.
    // Bodies 2 and 3 receive A and B; body 6 receives the first dequeued history.
    let a = seen[1]
    let b = seen[2]
    println("A=${a} B=${b} first dequeued=${seen[5]}")
    if (a == b || b == seen[3] || b == seen[4]) { return 2 }
    if (seen[5] != b) { return 3 }
    0
}
