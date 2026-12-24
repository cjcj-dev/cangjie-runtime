package sleep_test

import std.time.*

main(): Int64 {
    let wait = Duration.millisecond * 30
    let start = MonoTime.now()
    sleep(wait)
    let fails = if (MonoTime.now() - start >= wait) { 0 } else { 1 }
    println("SLEEP_FAILS=${fails}")
    fails
}
