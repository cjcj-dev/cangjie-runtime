/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */
package std.unittest

@When[!wasm32_wasi]
import std.process.Process

// Keep the process snapshot and its ProcessException behavior for the runner.
@When[!wasm32_wasi]
func runnerProcessSnapshot() { Process.current }

// The runner's own options use the runtime argument vector, which can differ
// from the OS command line used to relaunch a worker.
@When[!wasm32_wasi]
extend Process {
    static prop runtimeArgs: Array<String> {
        get() { runnerProcessSnapshot().arguments }
    }
}

@When[os == "Windows"]
extend Process {
    static prop currentArgs: Array<String> {
        get() { Process.runtimeArgs }
    }
}

@When[os != "Windows" && !wasm32_wasi]
extend Process {
    static prop currentArgs: Array<String> {
        get() {
            var cmdl = runnerProcessSnapshot().commandLine
            cmdl[1..cmdl.size]
        }
    }
}
