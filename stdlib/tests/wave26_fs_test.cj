// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

package std.fs.wave26

import std.fs.*

private func check(ok: Bool, message: String) {
    if (!ok) { throw Exception(message) }
}

@When[os != "Windows"]
private func checkRootSuffixes() {
    for (root in ["/.", "/./", "/././", "//./."]) {
        try {
            copy(root, to: "/")
            throw Exception("accepted a copy onto the root itself")
        } catch (e: FSException) {
            check(e.message.contains("same path"), "root spelling ${root}: ${e.message}")
        }
    }
}

@When[os == "Windows"]
private func checkRootSuffixes() {}

main() {
    checkRootSuffixes()

    // Exercise the canonical-path guard without ever starting a recursive copy of the root.
    let root = if (Path.Separator == "/") { "/" } else { "C:\\" }
    let dir = root + "dir"
    check(Directory.isSubdirectory(root, dir), "root child")
    check(!Directory.isSubdirectory(root, root), "root itself")
    check(Directory.isSubdirectory(dir, dir + Path.Separator + "child"), "nested directory")
    check(!Directory.isSubdirectory(dir, dir + "2"), "sibling with a common prefix")
}
