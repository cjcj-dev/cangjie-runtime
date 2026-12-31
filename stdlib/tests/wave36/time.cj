/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2027. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

package std.time

// OverflowException also extends ArithmeticException. Require the calendar range error.
private func yearOutOfRange(action: () -> DateTime): Bool {
    try {
        action()
    } catch (e: ArithmeticException) {
        return e.message == YEAR_OUT_OF_RANGE
    }
    false
}

main(): Int64 {
    let east = TimeZone("East", Duration.second * MAX_OFFSET)
    let west = TimeZone("West", Duration.second * MIN_OFFSET)
    let first = DateTime.of(year: MIN_YEAR, month: 1, dayOfMonth: 1, timeZone: east)
    let firstNs = DateTime.of(year: MIN_YEAR, month: 1, dayOfMonth: 1, nanosecond: 1, timeZone: east)
    let last = DateTime.of(year: MAX_YEAR, month: 12, dayOfMonth: 31, hour: 23, minute: 59, second: 59,
        nanosecond: 999999999, timeZone: west)
    let minusNs = Duration.Zero - Duration.nanosecond
    runCase("carry reaches the first supported instant") { firstNs + minusNs == first }
    runCase("one nanosecond outside the calendar") {
        yearOutOfRange { first + minusNs } && yearOutOfRange { last + Duration.nanosecond }
    }
    runCase("extreme durations with and without carry") {
        yearOutOfRange { firstNs + Duration.Max } && yearOutOfRange { last + Duration.Min }
    }
    runCase("duration subtraction borrows at the upper limit") {
        last - Duration.nanosecond + Duration.nanosecond == last &&
            last - Duration.nanosecond - minusNs == last && yearOutOfRange { first - Duration.Min }
    }
    runCase("seconds before Unix translation") {
        yearOutOfRange { DateTime(0, 0, TimeZone.UTC).addSeconds(Int64.Min) }
    }
    runCase("seconds before offset addition") {
        yearOutOfRange { DateTime(0, 0, TimeZone("Plus", Duration.second)).addSeconds(Int64.Max) }
    }
    runCase("days with cancelling offset") {
        let date = DateTime(55808, 0, TimeZone("Minus", Duration.Zero - Duration.second))
        yearOutOfRange { date.addDays(106751991167300) }
    }
    runCase("valid days and seconds at both limits") {
        first.addDays(1).addSeconds(-86400) == first && last.addDays(-1).addSeconds(86400) == last
    }
    runCase("local year still checked inside UTC limits") {
        let utc = DateTime.of(year: MIN_YEAR, month: 1, dayOfMonth: 1, timeZone: TimeZone.UTC)
        yearOutOfRange { utc.addSeconds(-1) } && yearOutOfRange { utc.addDays(-1) }
    }
    failures
}
