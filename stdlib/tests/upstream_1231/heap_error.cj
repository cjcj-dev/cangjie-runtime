// Copyright (c) Huawei Technologies Co., Ltd. 2027. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
// Run with heap_error.c interposed on the runtime's signed heap-size query.
import std.runtime.getUsedHeapSize

main(): Int64 {
    try {
        let _ = getUsedHeapSize()
        return 1
    } catch (e: Exception) {
        println(e.message)
        return if (e.message == "Failed to open smaps file.") { 0 } else { 2 }
    }
}
