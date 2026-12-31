// Copyright (c) Huawei Technologies Co., Ltd. 2027. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

package std.sync

// Compile with the sync sources and wave34/check.cj in this package.
// In a temporary copy of timer.cj, expose the counter and intercept publication:
// sed -e 's/private let cancelCount =/let cancelCount =/' \
//     -e 's/cancelAccounted.compareAndSwap(false, true)/publishCancellation(this)/'
private var removeFirst = false
private var countAfterRemoval: Int64 = 0

func publishCancellation(timer: Timer): Bool {
    let scheduler = TimerScheduler.getScheduler(timer.hashCode())
    if (removeFirst) {
        timer.inScheduler.store(false)
    }
    let published = timer.cancelAccounted.compareAndSwap(false, true)
    if (!removeFirst) {
        // Simulate schedule() removing the timer immediately after publication.
        timer.inScheduler.store(false)
        if (timer.cancelAccounted.compareAndSwap(true, false)) {
            scheduler.subCancelCount()
        }
    }
    countAfterRemoval = scheduler.cancelCount.load()
    published
}

main(): Int64 {
    for (before in [false, true]) {
        runCase("scheduler removal before publication = ${before}") {
            removeFirst = before
            countAfterRemoval = -1
            // Immediate timers bypass the heap, so only this test controls membership.
            let timer = Timer.once(Duration.Zero) { => () }
            timer.inScheduler.store(true)
            timer.cancel()
            timer.cancel()
            // Before publication, cancellation still owns the reservation.
            let expected = if (before) { 1 } else { 0 }
            countAfterRemoval == expected && !timer.cancelAccounted.load() &&
                TimerScheduler.getScheduler(timer.hashCode()).cancelCount.load() == 0
        }
    }
    failures
}
