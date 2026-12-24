/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */
package std.unittest

@When[wasm]
import std.collection.*
@When[wasm]
import std.env.*

// WebAssembly has neither processes nor sockets for std.process and std.net to wrap. These declarations take their place:
// the runner's own arguments and environment come from std.env, and the worker side always throws.
@When[wasm]
class ProcessException <: Exception {
    init(message: String) {
        super(message)
    }
}

@When[wasm]
class SocketTimeoutException <: Exception {}

@When[wasm]
private func noProcess(): Nothing {
    throw ProcessException("Processes are not supported on WebAssembly.")
}

@When[wasm]
private func registerAtExit(callback: () -> Unit): Unit {
    atExit(callback)
}

@When[wasm]
enum ProcessRedirect {
    | Discard
}

// The benchmark report treats these as gnuplot and cjc not being installed.
@When[wasm]
func execute(_: String, _: Array<String>, stdOut!: ProcessRedirect, stdErr!: ProcessRedirect): Int64 {
    let _ = stdOut
    let _ = stdErr
    noProcess()
}

@When[wasm]
func executeWithOutput(_: String, _: Array<String>): (Int64, Array<Byte>, Array<Byte>) {
    (1, [], [])
}

@When[wasm]
class Process {
    static prop runtimeArgs: Array<String> {
        get() { currentArgs }
    }

    static prop currentArgs: Array<String> {
        get() {
            let cmdl = getCommandLine()
            if (cmdl.isEmpty()) { cmdl } else { cmdl[1..] }
        }
    }

    prop command: String {
        get() { getCommand() }
    }

    prop environment: HashMap<String, String> {
        get() { HashMap<String, String>(getVariables()) }
    }

    func atExit(callback: () -> Unit): Unit {
        registerAtExit(callback)
    }

    static func start(_: MainExecutionCtx): WrappedProcess {
        noProcess()
    }
}

@When[wasm]
func runnerProcessSnapshot(): Process {
    Process()
}

@When[wasm]
struct WrappedProcess {
    func wait(): Int64 {
        noProcess()
    }

    func terminate(): Unit {}

    func stdout(): Array<Byte> {
        []
    }

    func stderr(): Array<Byte> {
        []
    }
}

@When[wasm]
class IPSocketAddress {
    let port: UInt16 = 0
}

@When[wasm]
class TcpSocket {
    TcpSocket(_: String, _: UInt16) {}

    mut prop writeTimeout: ?Duration {
        get() { None }
        set(_) {}
    }

    func connect(timeout!: ?Duration): Unit {
        let _ = timeout
        noProcess()
    }

    func read(_: Array<Byte>): Int64 {
        noProcess()
    }

    func write(_: Array<Byte>): Unit {
        noProcess()
    }

    func flush(): Unit {}

    func close(): Unit {}

    func isClosed(): Bool {
        true
    }
}

@When[wasm]
class TcpServerSocket {
    TcpServerSocket(bindAt!: UInt16) {
        let _ = bindAt
    }

    prop localAddress: Any {
        get() { IPSocketAddress() }
    }

    func bind(): Unit {
        noProcess()
    }

    func accept(timeout!: ?Duration): TcpSocket {
        let _ = timeout
        noProcess()
    }

    func close(): Unit {}

    func isClosed(): Bool {
        true
    }
}
