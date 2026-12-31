// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

// Linux: count the parent's descriptors via procfs and bound stdin reads with bash.
import std.fs.*
import std.process.*

func checkTimeout(name: String, run: () -> Int64): Bool {
    let before = Directory.readFrom("/proc/self/fd").size
    try {
        run()
        println("${name} did not time out")
        return false
    } catch (_: TimeoutException) {
    }
    let after = Directory.readFrom("/proc/self/fd").size
    if (after != before) {
        println("${name} changed the open descriptor count from ${before} to ${after}")
        return false
    }
    return true
}

func checkCapture(name: String, result: (Int64, Array<Byte>, Array<Byte>)): Bool {
    let (code, output, error) = result
    if (code != 0 || String.fromUtf8(output) != "out" || String.fromUtf8(error) != "err") {
        println("${name} failed to deliver stdin EOF and capture output (exit ${code})")
        return false
    }
    return true
}

main(): Int64 {
    // A caller-owned child must still accept input after a timed wait. This
    // first launch also initializes the cached /dev/null descriptor.
    let child = launch("/bin/bash", ["-c", "read -t 5 line && echo \"$line\""], stdIn: Pipe, stdOut: Pipe)
    try {
        child.wait(timeout: Duration.millisecond * 10)
        return 1
    } catch (_: TimeoutException) {
    }
    child.stdInPipe.write("hello\n".toArray())
    let (status, response, _) = child.waitOutput()
    if (status != 0 || String.fromUtf8(response) != "hello\n") {
        return 2
    }

    let runOk = checkTimeout("Process.run") { =>
        Process.run("/bin/sleep", ["5"], stdOut: Pipe, timeout: Duration.millisecond * 10)
    }
    let executeOk = checkTimeout("execute") { =>
        execute("/bin/sleep", ["5"], stdIn: Pipe, stdOut: Pipe, stdErr: Pipe,
            timeout: Duration.millisecond * 10)
    }

    // Bash read returns 1 on EOF and >128 on timeout. A leaked writer must
    // fail the test instead of leaving the parent blocked in waitOutput().
    let args = ["-c", "read -t 2 line; test $? -eq 1 || exit 3; printf out; printf err >&2"]
    let captureOk = checkCapture("executeWithOutput",
        executeWithOutput("/bin/bash", args, stdIn: Pipe, stdOut: Pipe, stdErr: Pipe))
    let runOutputOk = checkCapture("Process.runOutput", Process.runOutput("/bin/bash", args, stdIn: Pipe))
    if (!runOk || !executeOk || !captureOk || !runOutputOk) {
        return 3
    }
    return 0
}
