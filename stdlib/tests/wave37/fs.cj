// Copyright (c) Huawei Technologies Co., Ltd. 2027. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

// Compile with the package sources and tests/wave34/check.cj under the same package declaration.
package std.fs

main(): Int64 {
    runCase("empty root") { getRootLen("") == 0 }
    runCase("root separator") { getRootLen("/") == 1 }
    runCase("relative path") { getRootLen("relative") == 0 }
    failures
}
