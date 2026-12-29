// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

import std.fs.*

private func check(got: String, expected: String) {
    if (got != expected) { throw Exception("Expected '${expected}', got '${got}'") }
}

private func invalid(action: () -> Unit) {
    try {
        action()
    } catch (_: IllegalArgumentException) { return }
    throw Exception("Invalid path was accepted")
}

@When[os == "Windows"]
private func platformPaths() {
    check(Path("C:/a//b/../c").normalize().toString(), "C:\\a\\c")
    check(Path("C:foo/../bar").normalize().toString(), "C:bar")
    check(Path("C:\\..\\x").normalize().toString(), "C:\\x")
    check(Path("C:/a/b/").parent.toString(), "C:/a")
    check(Path("C:/").fileName, "")
    check(Path("C:/a").join("b").toString(), "C:/a\\b")
    check(Path("a/../D:foo").normalize().toString(), ".\\D:foo")
    check(Path(#"\\server\share\..\x"#).normalize().toString(), #"\\server\share\x"#)
    check(Path(#"\\?\UNC\server\share\..\x"#).normalize().toString(), #"\\?\UNC\server\share\x"#)
    invalid { Path("/??/C:").join(""); () }
    invalid { Path("/??").join(""); () }
    invalid { Path("a/??/b").normalize(); () }
}

@When[os != "Windows"]
private func platformPaths() {
    check(Path("//a//b/../../..").normalize().toString(), "/")
    check(Path("a/../../b/./c/").normalize().toString(), "../b/c")
    check(Path("/a/../..").normalize().toString(), "/")
    check(Path("/a//b///").parent.toString(), "/a")
    check(Path("/").parent.toString(), "/")
    check(Path("/").fileName, "")
    check(Path("a\\b").fileName, "a\\b")
    check(Path("/tmp").join("").toString(), "/tmp/")
    check(Path("/tmp/").join("é").toString(), "/tmp/é")
}

main() {
    platformPaths()
    check(Path("").normalize().toString(), ".")
    check(Path("a/..").normalize().toString(), ".")
    check(Path("目录///./名/../🌲").normalize().toString(), "目录" + Path.Separator + "🌲")
    check(Path("foo").parent.toString(), "")
    check(Path("a.b/目录.tar.gz/").fileName, "目录.tar.gz")
    check(Path("a.b/目录.tar.gz/").fileNameWithoutExtension, "目录.tar")
    check(Path("a.b/目录.tar.gz/").extensionName, "gz")
    check(Path("a.b/foo").extensionName, "")
    check(Path(".config").extensionName, "config")
    check(Path("foo.").extensionName, "")
    invalid { Path("").parent; () }
    invalid { Path("a\0b").extensionName; () }
    invalid { Path("a").join("b\0"); () }
    try {
        Path("base").join("/absolute")
        throw Exception("Absolute child accepted")
    } catch (_: FSException) {}
    println("PASS paths")
}
