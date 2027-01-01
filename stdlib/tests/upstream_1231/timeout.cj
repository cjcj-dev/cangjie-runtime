// Copyright (c) Huawei Technologies Co., Ltd. 2027. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

import std.unittest.*
import std.unittest.common.Configuration

main(): Int64 {
    let config = Configuration()
    config.warmup(0)
    config.batchSize(1)
    config.minBatches(1)
    config.minDuration(Duration.millisecond)
    let slow = config.clone()
    slow.set(KeyTimeout.timeout, Duration.millisecond * 10)
    let suite = TestSuite.builder("Timeout")
    suite.add(Benchmark.create("slow", configuration: slow, body: { => sleep(Duration.millisecond * 80) }))
    suite.add(Benchmark.create("next", configuration: config, body: { => () }))
    let report = suite.build().runBenchmarks()
    println("passed=${report.passedCount} failed=${report.failedCount} errors=${report.errorCount}")
    return if (report.failedCount == 1 && report.passedCount == 1 && report.errorCount == 0) { 0 } else { 1 }
}
