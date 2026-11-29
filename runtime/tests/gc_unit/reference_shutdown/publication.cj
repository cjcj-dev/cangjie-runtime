// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
import std.runtime.*
import std.sync.*

foreign func acquirePublicationCycle(): Unit
foreign func holdPublicationUntilStop(stopping: Bool): Unit

let finalized = AtomicInt64(0)
class LateReference {
    ~init() {
        // This request must also return when the drivers have already joined.
        gc(heavy: true)
        println("FINALIZED LATE")
        finalized.fetchAdd(1)
    }
}

func leaveUnreachable(): Unit { let _ = LateReference() }

main(args: Array<String>): Int64 {
    let stopping = args[0] == "shutdown"
    unsafe { acquirePublicationCycle() }
    leaveUnreachable()
    unsafe { holdPublicationUntilStop(stopping) }
    if (!stopping) {
        while (finalized.load() == 0) { sleep(Duration.millisecond) }
    }
    return 0
}
