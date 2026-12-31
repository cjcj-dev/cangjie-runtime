// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

import std.deriving.*

@Derive[ToString]
@DeriveOrder[q, p]
enum Item {
    Found
    @DeriveInclude
    prop p: Int64 { get() { 1 } }
    @DeriveInclude
    prop q: Int64 { get() { 2 } }
}

@Derive[ToString]
struct Record {
    @DeriveExclude
    let hidden = 1
    @DeriveInclude
    prop shown: Int64 { get() { hidden + 1 } }
}

main() {
    if (Item.Found.toString() != "Item.Found(q: 2, p: 1)") {
        throw Exception("Enum property order was ignored")
    }
    if (Record().toString() != "Record(shown: 2)") {
        throw Exception("Include and exclude messages must use distinct keys")
    }
}
