// Copyright (c) Huawei Technologies Co., Ltd. 2027. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

// Compile with the package sources and tests/wave34/check.cj under the same package declaration.
package std.collection.concurrent

main(): Int64 {
    runCase("capacity three crosses the last complete pair of rounds") {
        let q = ArrayBlockingQueue<Int64>(3)
        let period = UInt64.Max - UInt64.Max % 6
        // Start at slot zero of the last odd round, with all three slots empty.
        q.allocated.store(period - 3)
        q.reserved.store(period - 3)
        q.state[0].store(0x040404)
        q.tryAdd(1) && q.tryAdd(2) && q.tryAdd(3) && q.allocated.load() == 0 &&
            q.size == 3 && !q.tryAdd(4) && q.peek() == Some(1) &&
            q.tryRemove() == Some(1) && q.size == 2 && q.tryAdd(4) &&
            q.tryRemove() == Some(2) && q.tryRemove() == Some(3) &&
            q.reserved.load() == 0 && q.size == 1 && q.peek() == Some(4) &&
            q.tryRemove() == Some(4) && q.size == 0 && q.tryRemove().isNone()
    }
    runCase("size stays within capacity during replacement") {
        let q = ArrayBlockingQueue<Int64>(1)
        q.add(0)
        let writer = spawn {
            for (i in 1..10001) {
                q.remove()
                q.add(i)
            }
        }
        var bounded = true
        for (_ in 0..100000) {
            let n = q.size
            bounded = bounded && n >= 0 && n <= 1
        }
        writer.get(Duration.second * 10)
        bounded && q.remove() == 10000
    }
    failures
}
