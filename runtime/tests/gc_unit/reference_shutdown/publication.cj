// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
import std.runtime.*
import std.sync.*

foreign func acquirePublicationCycle(): Unit
foreign func awaitQueuedMajor(): Unit
foreign func shutdownStarted(): Bool
foreign func holdPublicationUntilStop(stopping: Bool): Unit

let finalized = AtomicInt64(0)
let combined = AtomicBool(false)
let requesterReturned = AtomicBool(false)

class LateReference {
    ~init() {
        if (combined.load()) {
            if (!unsafe { shutdownStarted() }) { throw Exception("finalizer ran before shutdown") }
            println("DRAIN GC ENTER")
        }
        gc(heavy: true)
        println("FINALIZED LATE")
        if (combined.load()) {
            // Keep the process alive until the requesting coroutine has observed its return.
            while (!requesterReturned.load()) { sleep(Duration.millisecond) }
        }
        finalized.fetchAdd(1)
    }
}

func leaveUnreachable(): Unit { let _ = LateReference() }

main(args: Array<String>): Int64 {
    combined.store(args[0] == "queued-shutdown")
    let stopping = args[0] == "shutdown" || combined.load()
    unsafe { acquirePublicationCycle() }
    leaveUnreachable()
    if (combined.load()) {
        spawn {
            gc(heavy: true)
            if (!unsafe { shutdownStarted() }) { throw Exception("request returned before shutdown") }
            println("SYNC MAJOR RETURNED")
            requesterReturned.store(true)
        }
        unsafe { awaitQueuedMajor() }
    }
    unsafe { holdPublicationUntilStop(stopping) }
    if (!stopping) {
        while (finalized.load() == 0) { sleep(Duration.millisecond) }
    }
    return 0
}
