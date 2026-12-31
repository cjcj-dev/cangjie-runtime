/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

package std.env

@When[wasm32_wasi]
import std.fs.Path

@When[arch != "x86_64" && arch != "aarch64" && arch != "arm"]
foreign {
    func CJ_MRT_GetCommandLineArgs(): CPointer<CString>
    func CJ_ENV_GetEnv(name: CString, value: CPointer<CPointer<UInt8>>): Int32
    func CJ_ENV_SetEnv(name: CString, value: CString, overwrite: Int32): Int32
    func CJ_ENV_RemoveEnv(name: CString): Int32
    func CJ_ENV_GetAllEnv(values: CPointer<CPointer<CString>>): Int32
    func CJ_ENV_Exit(status: Int32): Unit
}

@When[wasm32_wasi]
foreign func CJ_ENV_GetCwd(): CString

@When[arch != "x86_64" && arch != "aarch64" && arch != "arm"]
public func getCommand(): String {
    let argv = unsafe { CJ_MRT_GetCommandLineArgs() }
    if (!argv.isNull()) {
        if (let Some(command) <- cStringToOption(unsafe { argv.read() })) {
            return command
        }
    }
    throw EnvException("Failed to get process command.")
}

@When[arch != "x86_64" && arch != "aarch64" && arch != "arm"]
public func getCommandLine(): Array<String> {
    cpointerToArray(unsafe { CJ_MRT_GetCommandLineArgs() }) ?? Array<String>()
}

@When[arch != "x86_64" && arch != "aarch64" && arch != "arm"]
public func getVariables(): Array<(String, String)> {
    synchronized(mtx) {
        var entries = CPointer<CString>()
        if (unsafe { CJ_ENV_GetAllEnv(inout entries) } != 0) {
            throw EnvException("Failed to get process environment.")
        }
        return getEnvirments(entries).getOrThrow()
    }
}

@When[arch != "x86_64" && arch != "aarch64" && arch != "arm"]
func nativeGetEnv(name: CString): ?String {
    var value = CPointer<UInt8>()
    if (unsafe { CJ_ENV_GetEnv(name, inout value) } != 0) {
        throw EnvException("Failed to get process environment.")
    }
    cStringToOption(CString(value))
}

@When[arch != "x86_64" && arch != "aarch64" && arch != "arm"]
func nativeSetEnv(name: CString, value: CString, overwrite: Int32): Int32 {
    unsafe { CJ_ENV_SetEnv(name, value, overwrite) }
}

@When[arch != "x86_64" && arch != "aarch64" && arch != "arm"]
func nativeRemoveEnv(name: CString): Int32 {
    unsafe { CJ_ENV_RemoveEnv(name) }
}

@When[wasm32_wasi]
public func getWorkingDirectory(): Path {
    let cwd = unsafe { CJ_ENV_GetCwd() }
    if (cwd.isNull()) {
        throw EnvException("Failed to get process working directory.")
    }
    try {
        return Path(cwd.toString())
    } finally {
        unsafe { LibC.free(cwd) }
    }
}

@When[wasm32_wasi]
public func getHomeDirectory(): Path {
    match (getVariable("HOME")) {
        case Some(home) => Path(home)
        case None => Path("")
    }
}

@When[wasm32_wasi]
public func getTempDirectory(): Path {
    let tmpDirs: Array<?String> = [getVariable("TMPDIR"), getVariable("TMP"), getVariable("TEMP"),
        getVariable("TEMPDIR")]
    for (dir in tmpDirs) {
        if (let Some(path) <- dir) {
            return Path(path)
        }
    }
    Path("/tmp")
}

@When[arch != "x86_64" && arch != "aarch64" && arch != "arm"]
func processExit(exitCode: Int32): Nothing {
    unsafe { CJ_ENV_Exit(exitCode) }
    throw EnvException("Process is already closed.")
}
