// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

package std.time.wave26

import std.env.setVariable
import std.sync.SyncCounter
import std.time.*

@When[os == "Linux"]
foreign func tzset(): Unit

@When[os != "Linux"]
private func checkFallbackZone() {}

@When[os == "Linux"]
private func checkFallbackZone() {
    // POSIX TZ signs are west of UTC. Exercise the fallback independently of /etc/localtime.
    for ((tz, name, minutes) in [("TST0:30", "UTC-00:30", -30), ("TST-0:30", "UTC+00:30", 30),
        ("TST3:30", "UTC-03:30", -210), ("TST-5:45", "UTC+05:45", 345), ("TST0", "UTC", 0)]) {
        setVariable("TZ", tz)
        unsafe { tzset() }
        let zone = initLocalDefault()
        if (zone.id != name || DateTime.now(timeZone: zone).zoneOffset != Duration.minute * minutes) {
            throw Exception("wrong fallback for ${tz}: ${zone.id}")
        }
    }
}

private func checkTimeout() {
    let gate = SyncCounter(1)
    let future = spawn {
        gate.waitUntilZero()
        42
    }
    try {
        if (future.tryGet().isSome()) { throw Exception("unfinished future returned a value") }
        let _ = future.get(Duration.nanosecond)
        throw Exception("expected a timeout")
    } catch (_: TimeoutException) {
    } finally {
        gate.dec()
    }
    if (future.get(Duration.Zero) != 42 || future.get(Duration.nanosecond) != 42) {
        throw Exception("timeout lost the result")
    }
}

main() {
    let (seconds, nanos) = systemNow()
    if (DateTime.ofEpoch(second: seconds, nanosecond: nanos).nanosecond != nanos) {
        throw Exception("invalid real-time clock reading")
    }
    checkFallbackZone()
    checkTimeout()
}
