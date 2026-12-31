// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

package std.reflect

public class Wave32Box<T> {
    public init() {}
}

public class Wave32Pair<A, B> {
    public init() {}
}

main(): Int64 {
    var failures = 0
    let expected = ClassTypeInfo.of(Wave32Pair<Wave32Box<Int64>, Int64>())
    for (name in ["std.reflect.Wave32Pair<std.reflect.Wave32Box<Int64>,Int64>",
        "std.reflect.Wave32Pair<std.reflect.Wave32Box<Int64>, Int64>"]) {
        if (TypeInfo.get(name) != expected) {
            println("FAIL nested generic lookup: ${name}")
            failures++
        }
    }

    // The runtime tolerates a stray prefix, so check the normalized names directly.
    for ((name, normalized) in [
        ("demo.Pair<demo.Box<Int64>,Int64>", "demo.Pair<demo.Box<Int64>,Int64>"),
        ("demo.Pair<Array<Int64>, String>", "demo.Pair<std.core.Array<Int64>,std.core.String>"),
        ("demo.Pair<String,demo.Box<Int64>>", "demo.Pair<std.core.String,demo.Box<Int64>>")
    ]) {
        let actual = TypeInfo.parseGeneric(name)
        if (actual != normalized) {
            println("FAIL normalized ${name}: ${actual}")
            failures++
        }
    }
    failures
}
