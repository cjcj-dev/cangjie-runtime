/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 */
// Build separately with -O2 --static-std against each set of modules and archives.
// Output columns are workload, process CPU microseconds, iterations and checksum.
import std.collection.*
// POSIX clock() reports process CPU time in microseconds on Linux.
foreign func clock(): Int64

func measure(name: String, n: Int64, body: (Int64) -> Int64) {
    let warm = body(n / 10)
    let start = unsafe { clock() }
    let total = body(n)
    let micros = unsafe { clock() } - start
    println("${name} ${micros} ${n} ${total + warm}")
}

main() {
    let set = HashSet<Int64>(8192, { i => i })
    measure("contains", 2000000) { n =>
        var hits = 0
        for (i in 0..n where set.contains(i & 16383)) { hits++ }
        hits
    }
    measure("churn", 500000) { n =>
        var total = 0
        for (i in 0..n) {
            if (set.remove(i & 8191) && set.add(i & 8191)) { total++ }
        }
        total
    }
    measure("iterate", 500) { n =>
        var total = 0
        for (_ in 0..n) { for (k in set) { total += k } }
        total
    }
    let rows = Array<String>(32, { i => "a" * (64 + i) + "xyzzy" })
    measure("byte", 2000000) { n =>
        var total = 0
        for (i in 0..n) { total += rows[i & 31].indexOf(b'z') ?? -1 }
        total
    }
    measure("substring", 1000000) { n =>
        var total = 0
        for (i in 0..n) { total += rows[i & 31].indexOf("xyzzy") ?? -1 }
        total
    }
    let fields = Array<String>(32, { i => "a,b,c," * 12 + rows[i & 7][0..i] })
    measure("split", 80000) { n =>
        var total = 0
        for (i in 0..n) { total += fields[i & 31].split(",").size }
        total
    }
    let mixed = Array<Array<Byte>>(32, { i => (("中" + rows[i]) * 8).toArray() })
    measure("utf8", 200000) { n =>
        var valid = 0
        for (i in 0..n where String.checkUtf8Encoding(mixed[i & 31])) { valid++ }
        valid
    }
    measure("smallToString", 300000) { n =>
        var total = 0
        for (i in 0..n) {
            let x = i & 255
            total += Int64((-x) % 100).toString().size + UInt64(x).toString().size
            total += Int32(x).toString().size + UInt32(x).toString().size
        }
        total
    }
    measure("append", 3000) { n =>
        var total = 0
        for (i in 0..n) {
            let sb = StringBuilder(4096)
            for (j in 0..256) {
                let x = (j + i) & 255
                sb.append(x)
                sb.append(Int32(x))
                sb.append(UInt64(x))
                sb.append(UInt32(x))
            }
            total += sb.toString().size
        }
        total
    }
}
