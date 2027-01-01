/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

/*
 * Build script of the standard library.
 *
 *   pre-build   compiles the C shims, pcre2 and flatbuffers, and prepares generated sources and SDK interfaces
 *   post-build  links the shared libraries and stages the SDK layout
 *
 * Inputs (environment): TARGET, OPT_LEVEL, OUT_DIR, CJPM_CJC and CJPM_SDK_ROOT as cjpm provides them, and
 *   CANGJIE_HOME                  SDK of the compiler when cjpm does not provide CJPM_SDK_ROOT
 *   CANGJIE_PCRE2_SOURCE_DIR      pcre2 checkout (default third_party/pcre2/pcre2)
 *   CANGJIE_PCRE2_JIT             on | off; defaults to on where the target allows it
 *   CANGJIE_LOCAL_MODE_API        on | off; cjpm.toml passes it on as the `local_mode_api` condition
 *   CANGJIE_ARKTS_INTEROP         on | off; likewise for `arkts_interop`
 *   CANGJIE_TARGET_TOOLCHAIN      directory holding clang, clang++ and llvm-ar for the target
 *   CANGJIE_TARGET_SYSROOT        sysroot for the target
 *   CANGJIE_STDLIB_TARGET_DIR     cjpm's --target-dir when it is not ./target
 *   CANGJIE_STDLIB_OUTPUT         staging directory (default <target-dir>/sdk)
 */
import std.collection.ArrayList
import std.env.{getVariable, getWorkingDirectory}
import std.fs.*
import std.process.{launch, ProcessRedirect, SubProcess}

class BuildError <: Exception {
    init(message: String) {
        super(message)
    }
}

enum Os <: Equatable<Os> {
    | Linux | Ohos | Android | MacOS | Ios | Windows | Wasi | WasiP2 | WasiP3 | WasmJs

    public operator func ==(that: Os): Bool {
        match ((this, that)) {
            case (Linux, Linux) | (Ohos, Ohos) | (Android, Android) | (MacOS, MacOS) | (Ios, Ios) => true
            case (Windows, Windows) | (Wasi, Wasi) | (WasiP2, WasiP2) | (WasiP3, WasiP3) | (WasmJs, WasmJs) => true
            case _ => false
        }
    }
}

struct Target {
    let triple: String
    let os: Os
    let arch: String
    let isCross: Bool

    init(triple: String, host: String) {
        this.triple = triple
        this.isCross = triple != host
        this.arch = triple.split("-")[0]
        this.os = if (triple.startsWith("wasm32")) {
            if (triple.endsWith("wasip3")) {
                WasiP3
            } else if (triple.endsWith("wasip2")) {
                WasiP2
            } else if (triple.contains("wasi")) {
                Wasi
            } else {
                WasmJs
            }
        } else if (triple.contains("ohos")) {
            Ohos
        } else if (triple.contains("android")) {
            Android
        } else if (triple.contains("linux")) {
            Linux
        } else if (triple.contains("ios")) {
            Ios
        } else if (triple.contains("apple")) {
            MacOS
        } else if (triple.contains("windows")) {
            Windows
        } else {
            throw BuildError("unsupported target ${triple}")
        }
    }

    prop isWasm: Bool {
        get() {
            arch == "wasm32"
        }
    }

    prop isApple: Bool {
        get() {
            os == MacOS || os == Ios
        }
    }

    /** Name of the target's directory in the SDK, e.g. `linux_x86_64_cjnative`. */
    prop sdkName: String {
        get() {
            let platform = match (os) {
                case Linux => "linux_${arch}"
                case Ohos => "linux_ohos_${arch}"
                case Android => androidName()
                case MacOS => "darwin_${arch}"
                case Ios => if (triple.endsWith("simulator")) { "ios_simulator_${arch}" } else { "ios_${arch}" }
                case Windows => "windows_${arch}"
                case Wasi => "wasm32_wasi"
                case WasiP2 => "wasm32_wasip2"
                case WasiP3 => "wasm32_wasip3"
                case WasmJs => "wasm32_js"
            }
            "${platform}_cjnative"
        }
    }

    /** The API level is spelled out unless it is the baseline of the architecture. */
    private func androidName(): String {
        let api = triple.split("android")[1]
        let baseline = match (arch) {
            case "aarch64" => "23"
            case "x86_64" => "26"
            case _ => ""
        }
        if (api.isEmpty() || api == baseline) { "linux_android_${arch}" } else { "linux_android${api}_${arch}" }
    }
}

/** The C sources behind one package; they end up in `libcangjie-std-<package>FFI.a`. */
struct Shims {
    let pkg: String
    let sources: Array<String>

    init(pkg: String, sources: Array<String>) {
        this.pkg = pkg
        this.sources = sources
    }
}

class Builder {
    let root = moduleRoot()
    let sdk = variable("CJPM_SDK_ROOT") ?? variable("CANGJIE_HOME") ?? throw BuildError("CANGJIE_HOME is not set")
    let host = variable("HOST") ?? hostTriple()
    let target = Target(variable("TARGET") ?? host, host)
    let debug = variable("OPT_LEVEL") == Some("0")
    let targetDir = absolute(variable("CANGJIE_STDLIB_TARGET_DIR") ?? "target")
    let out = absolute(variable("OUT_DIR") ?? "${targetDir}/native/${target.triple}")
    let stage = absolute(variable("CANGJIE_STDLIB_OUTPUT") ?? "${targetDir}/sdk")
    let cjc = variable("CJPM_CJC") ?? "cjc"
    let jobs = variable("NUM_JOBS") ?? "16"

    prop libDir: String {
        get() {
            "${out}/lib"
        }
    }

    prop sdkLib: String {
        get() {
            "${sdk}/lib/${target.sdkName}"
        }
    }

    /** Where cjpm puts the compiled packages. */
    prop built: String {
        get() {
            let profile = if (debug) { "debug" } else { "release" }
            if (target.isCross) { "${targetDir}/${target.triple}/${profile}" } else { "${targetDir}/${profile}" }
        }
    }

    // ------------------------------------------------------------------ pre-build

    func preBuild(): Unit {
        if (condition("CANGJIE_LOCAL_MODE_API") == "on" && target.os == Ohos) {
            throw BuildError("local_mode_api is not available on OHOS")
        }
        condition("CANGJIE_ARKTS_INTEROP")
        for (name in ["CANGJIE_HOME", "CANGJIE_LOCAL_MODE_API", "CANGJIE_ARKTS_INTEROP", "CANGJIE_PCRE2_SOURCE_DIR",
            "CANGJIE_PCRE2_JIT", "CANGJIE_TARGET_TOOLCHAIN", "CANGJIE_TARGET_SYSROOT"]) {
            directive("rerun-if-env-changed", name)
        }
        directive("rerun-if-changed", "build.cj")

        ensureDirectory(libDir)
        directive("link-search", "native=${libDir}")
        if (!target.isWasm) {
            stageFlatbuffers()
        }
        stageInterfaces()
        compileShims(shims())
        buildRegex()
        if (!target.isWasm) {
            buildAst()
        }
    }

    /** The groups made only of C sources. `regex` and `ast` also need third-party code. */
    func shims(): ArrayList<Shims> {
        let windows = target.os == Windows
        let simd = if (target.arch == "x86_64" && !windows && target.os != Ohos) {
            "string_simd_x86.c"
        } else {
            "SIMD_support.c"
        }
        let groups = ArrayList<Shims>([
            Shims("core", ["atexit.c", "endian.c", "wyhash.c", "string_utf8.c", "console_read.c", "math.c", "print.c",
                "string.c", "string_SIMD.c", "string_strstr.c", "typetemplate.c", simd]),
            Shims("convert", ["floatparse.c", "string.c"]),
            Shims("math", ["math.c"]),
            Shims("random", ["random.c"]),
            Shims("runtime", ["runtime_ffi.c"]),
            Shims("objectpool", ["objectpool_ffi.c"]),
            Shims("collection.concurrent", ["array_blocking_queue_ffi.c"]),
            Shims("unittest", ["coverage_impl.c", "cpu_counters.c", "terminal_ansi.c", "terminal_size.c"]),
            Shims("time", if (target.os == WasmJs) {
                ["time.c"]
            } else {
                ["time.c", "time_common.c", "timezone.c"]
            })
        ])
        if (target.os != WasmJs) {
            groups.add(Shims("fs", [if (windows) { "file_system_win.c" } else { "file_system_unix.c" }]))
        }
        if (target.isWasm) {
            groups.add(Shims("env", ["env_wasm.c", "console_write.c"]))
            match (target.os) {
                case WasiP2 => groups.add(Shims("net", ["socket_buffer.c", "net_wasip2.c"]))
                case WasiP3 => groups.add(Shims("net", ["socket_buffer.c", "net_wasip3.c"]))
                case _ => ()
            }
            return groups
        }
        groups.add(Shims("posix", ["file_dirc.c", "native.c", "sys.c"]))
        groups.add(Shims("process", if (windows) {
            ["process_ffi_win.c"]
        } else if (target.os == MacOS) {
            ["process_ffi_unix.c", "process_impl_macos.c"]
        } else {
            ["process_ffi_unix.c", "process_impl_linux.c"]
        }))
        groups.add(Shims("env", ["console_write.c"]))
        groups.add(Shims("net", ["utils.c"]))
        groups
    }

    func compileShims(groups: ArrayList<Shims>): Unit {
        let commands = ArrayList<Array<String>>()
        for (group in groups) {
            for (source in group.sources) {
                commands.add(compileC(group.pkg, source))
            }
        }
        invokeAll(commands)
        for (group in groups) {
            let members = ArrayList<String>()
            for (source in group.sources) {
                members.add(objectOf(group.pkg, source))
            }
            // std.env starts processes, and std.net waits on the runtime's asynchronous I/O.
            if (group.pkg == "env" && !target.isWasm) {
                for (process in groups where process.pkg == "process") {
                    for (source in process.sources) {
                        members.add(objectOf("process", source))
                    }
                }
            }
            let nested: Array<String> = if (group.pkg == "net" && !target.isWasm) {
                ["${sdkLib}/libcangjie-aio.a"]
            } else {
                []
            }
            archive(shimArchive(group.pkg), members.toArray(), nested)
            directive("link-lib", "static=cangjie-std-${group.pkg}FFI")
        }
    }

    func compileC(pkg: String, source: String): Array<String> {
        let path = "${nativeDir(pkg)}/${source}"
        directive("rerun-if-changed", path)
        let command = ArrayList<String>([tool("clang"), "-std=gnu11"])
        command.add(all: commonFlags())
        command.add(all: sourceFlags(pkg, source))
        command.add(all: ["-c", path, "-o", objectOf(pkg, source)])
        command.toArray()
    }

    func commonFlags(): ArrayList<String> {
        let flags = ArrayList<String>(["-DCANGJIE_CODEGEN_CJNATIVE_BACKEND", "-I${sdk}/include", "-Wsign-compare",
            "-Wdate-time", "-fsigned-char", "-fno-omit-frame-pointer", "-fno-common", "-fno-strict-aliasing"])
        if (debug) {
            flags.add(all: ["-O0", "-g"])
        } else {
            flags.add(all: ["-DNDEBUG", "-DRELEASE", "-O2"])
        }
        if (target.isCross || target.isWasm) {
            flags.add("--target=${clangTriple()}")
        }
        if (let Some(sysroot) <- sysroot()) {
            flags.add("--sysroot=${sysroot}")
        }
        if (!target.isWasm) {
            flags.add("-fstack-protector-all")
            if (target.os != Windows) {
                flags.add("-fPIC")
            }
            if (!debug) {
                flags.add("-D_FORTIFY_SOURCE=2")
            }
        }
        match (target.os) {
            case Linux | Ohos | Android => flags.add("-D__linux__")
            case WasmJs => flags.add("-ffreestanding")
            case _ => ()
        }
        flags
    }

    func sourceFlags(pkg: String, source: String): Array<String> {
        let x86 = target.arch == "x86_64"
        match ((pkg, source)) {
            case ("core", "string_SIMD.c") where x86 => ["-mfma", "-mavx2"]
            case ("core", "string_SIMD.c") | ("core", "SIMD_support.c") where target.isWasm => ["-msimd128"]
            case ("core", "string_strstr.c") where x86 && target.os != Android =>
                ["-mavx2", "-mllvm", "-force-vector-interleave=32"]
            case ("time", _) where target.os == WasmJs => ["-DCJ_TIME_WASM_JS"]
            case ("regex", _) => ["-I${out}/pcre2/include"]
            case _ => []
        }
    }

    /** pcre2 is linked into `regexFFI` for static users and shipped as a shared library for the others. */
    func buildRegex(): Unit {
        let source = absolute(variable("CANGJIE_PCRE2_SOURCE_DIR") ?? "third_party/pcre2/pcre2")
        if (!exists("${source}/CMakeLists.txt")) {
            throw BuildError("pcre2 sources not found in ${source}; set CANGJIE_PCRE2_SOURCE_DIR")
        }
        let jit = match (variable("CANGJIE_PCRE2_JIT")) {
            case Some(value) => value == "on"
            case None => !target.isWasm && target.os != Ios && target.os != Ohos
        }
        if (jit && !exists("${source}/deps/sljit/sljit_src/sljitLir.c")) {
            throw BuildError("${source} lacks deps/sljit, which the pcre2 JIT needs; check out the submodule or set " +
                "CANGJIE_PCRE2_JIT=off")
        }
        let flags = commonFlags()
        flags.add(all: ["-std=gnu11", "-g"])
        let configure = ArrayList<String>(["cmake", "-S", source, "-B", "${out}/pcre2-build",
            "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_C_COMPILER=${tool("clang")}",
            "-DCMAKE_C_FLAGS=${String.join(flags.toArray(), delimiter: " ")}", "-DPCRE2_STATIC_PIC=ON",
            "-DPCRE2_SUPPORT_JIT=${onOff(jit)}", "-DBUILD_SHARED_LIBS=${onOff(!target.isWasm)}",
            "-DPCRE2_BUILD_PCRE2GREP=OFF", "-DPCRE2_BUILD_TESTS=OFF", "-DCMAKE_INSTALL_LIBDIR=lib",
            "-DCMAKE_INSTALL_PREFIX=${out}/pcre2"])
        if (let Some(toolchain) <- variable("CANGJIE_TARGET_TOOLCHAIN")) {
            configure.add("-DCMAKE_AR=${toolchain}/llvm-ar")
        }
        if (target.isCross || target.isWasm) {
            configure.add("-DCMAKE_SYSTEM_NAME=${cmakeSystem()}")
            configure.add("-DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY")
        }
        invoke(configure.toArray())
        invoke(["cmake", "--build", "${out}/pcre2-build", "--parallel", jobs])
        invoke(["cmake", "--install", "${out}/pcre2-build"])

        invoke(compileC("regex", "regex_match.c"))
        archive(shimArchive("regex"), [objectOf("regex", "regex_match.c")],
            ["${out}/pcre2/lib/libpcre2-8.a"])
        directive("link-lib", "static=cangjie-std-regexFFI")
        directive("rerun-if-changed", "${source}/CMakeLists.txt")
    }

    /** std.ast reads the syntax trees that the compiler's support library serializes. */
    func buildAst(): Unit {
        let header = "${out}/include/flatbuffers"
        ensureDirectory(header)
        invoke([flatc(), "--no-warnings", "-c", "-o", header, schema()])
        let source = "${nativeDir("ast")}/ast_api.cpp"
        let command = ArrayList<String>([tool("clang++"), "-std=c++17"])
        command.add(all: commonFlags())
        command.add(all: ["-I${out}/include", "-I${sdk}/third_party/flatbuffers/include", "-c", source, "-o",
            objectOf("ast", "ast_api.cpp")])
        invoke(command.toArray())
        archive(shimArchive("ast"), [objectOf("ast", "ast_api.cpp")],
            ["${sdkLib}/libcangjie-ast-support.a"])
        directive("link-lib", "static=cangjie-std-astFFI")
        directive("rerun-if-changed", source)
        directive("rerun-if-changed", schema())
    }

    /** Generates the Cangjie side of the syntax tree format, which is a source file of std.ast. */
    func stageFlatbuffers(): Unit {
        let generated = "${out}/generated"
        ensureDirectory(generated)
        invoke([flatc(), "--no-warnings", "--cangjie", "-o", generated, schema()])
        copyIfChanged("${generated}/StdAstFormat_generated.cj", "${root}/libs/std/ast/StdAstFormat_generated.cj")
    }

    /** cjpm resolves a binary dependency from `<package>/<package>.cjo` next to `lib<package>.a`. */
    func stageInterfaces(): Unit {
        let modules = "${root}/target/sdk-modules/${target.triple}"
        let runtime = "${sdk}/modules/${target.sdkName}"
        for ((name, interfaceDir) in [("rt_api", runtime), ("rt_net", runtime),
            ("flatbuffers", "${sdk}/third_party/flatbuffers/modules")]) {
            let directory = "${modules}/${name}"
            ensureDirectory(directory)
            copyIfChanged("${interfaceDir}/${name}.cjo", "${directory}/${name}.cjo")
            // The symbols come from the runtime, or from the flatbuffers object that post-build adds to std.ast.
            let library = "${directory}/lib${name}.a"
            if (!exists(library)) {
                File.writeTo(library, "!<arch>\n".toArray())
            }
        }
    }

    // ------------------------------------------------------------------ post-build

    /** Dependencies first, so that each shared library links against the ones before it. */
    static let PACKAGES = ["core", "", "binary", "collection", "convert", "crypto", "crypto.cipher", "database",
        "interop", "io", "math", "overflow", "posix", "ref", "sort", "unicode", "argopt", "crypto.digest", "random",
        "regex", "time", "sync", "ast", "unittest.mock.internal", "fs", "math.numeric", "collection.concurrent", "env",
        "console", "process", "net", "reflect", "runtime", "concurrent", "database.sql", "objectpool", "deriving.api",
        "deriving.resolve", "unittest.common", "unittest.diff", "unittest.mock", "unittest.prop_test", "unittest",
        "deriving.builtins", "deriving.impl"]
    static let MACRO_PACKAGES = ["unittest.mock.mockmacro", "unittest.testmacro", "deriving"]

    func postBuild(): Unit {
        let modules = "${stage}/modules/${target.sdkName}"
        let archives = "${stage}/lib/${target.sdkName}"
        ensureDirectory("${modules}/std")
        ensureDirectory(archives)
        ensureDirectory("${out}/macros")
        if (!target.isWasm) {
            compileFlatbuffers()
        }
        // cjpm links macro packages for the host only; the SDK also carries them as libraries.
        let macros: Array<String> = if (target.isCross && !target.isApple && target.os != Ohos) {
            []
        } else {
            MACRO_PACKAGES
        }
        invokeAll(ArrayList<Array<String>>(macros.map {pkg => compileMacroPackage(pkg)}))

        let staged = ArrayList<String>()
        for (pkg in PACKAGES) {
            if (exists("${built}/std/lib${dotted(pkg)}.a")) {
                stagePackage(pkg, "${built}/std", modules, archives)
                staged.add(pkg)
            } else if (!target.isWasm) {
                throw BuildError("cjpm did not produce ${dotted(pkg)} in ${built}/std")
            }
        }
        for (pkg in macros) {
            stagePackage(pkg, "${out}/macros", modules, archives)
            staged.add(pkg)
        }
        for (info in Directory.readFrom(libDir)) {
            copy(info.path.toString(), to: "${archives}/${info.name}", overwrite: true)
        }
        if (target.os == Linux) {
            linkSharedLibraries(staged)
        } else if (!target.isWasm) {
            directive("warning", "shared libraries are only linked for Linux; ${target.triple} gets static ones")
        }
        println("staged ${staged.size} packages in ${stage}")
    }

    func stagePackage(pkg: String, from: String, modules: String, archives: String): Unit {
        let name = dotted(pkg)
        let file = "${name}.cjo"
        copy("${from}/${file}", to: if (pkg.isEmpty()) {
            "${modules}/${file}"
        } else {
            "${modules}/std/${file}"
        }, overwrite: true)
        // The shims go into the package's own library, so that users link a single file.
        let parts = ArrayList<String>(["${from}/lib${name}.a"])
        if (pkg == "ast") {
            parts.add("${out}/macros/libflatbuffers.a")
        } else if (exists(shimArchive(pkg))) {
            parts.add(shimArchive(pkg))
        }
        let objects: Array<String> = if (pkg == "console" && !target.isWasm) {
            [objectOf("env", "console_write.c")]
        } else {
            []
        }
        archive("${archives}/${library(pkg)}.a", objects, parts.toArray())
    }

    func compileMacroPackage(pkg: String): Array<String> {
        let command = ArrayList<String>([cjc, "-p", "${root}/libs/std/${pkg.replace(".", "/")}", "--no-sub-pkg",
            "--import-path=${built}", "--experimental", "--enable-local-mode", "--cfg",
            "local_mode_api=${condition("CANGJIE_LOCAL_MODE_API")}", "--cfg",
            "arkts_interop=${condition("CANGJIE_ARKTS_INTEROP")}",
            "--trimpath", "${root}/libs/", "--output-type=staticlib", "--output-dir=${out}/macros",
            "-o=lib${dotted(pkg)}.a"])
        command.add(all: cjcFlags())
        command.toArray()
    }

    func compileFlatbuffers(): Unit {
        ensureDirectory("${out}/macros")
        let command = ArrayList<String>([cjc, "-p", "${sdk}/third_party/flatbuffers/cangjie", "--no-sub-pkg",
            "--import-path=${built}", "--trimpath", "${sdk}/third_party/", "--output-type=staticlib",
            "--output-dir=${out}/macros", "-o=libflatbuffers.a"])
        command.add(all: cjcFlags())
        invoke(command.toArray())
    }

    func cjcFlags(): ArrayList<String> {
        let flags = ArrayList<String>(["-j1", if (debug) { "-g" } else { "-O2" }])
        if (target.isCross) {
            flags.add("--target=${target.triple}")
        }
        flags
    }

    func linkSharedLibraries(packages: ArrayList<String>): Unit {
        let runtime = "${sdk}/runtime/lib/${target.sdkName}"
        let libraries = "${stage}/runtime/lib/${target.sdkName}"
        ensureDirectory("${libraries}/pcre2")
        for (info in Directory.readFrom("${out}/pcre2/lib") where info.name.startsWith("libpcre2-8.so")) {
            copy(info.path.toString(), to: "${libraries}/pcre2/${info.name}", overwrite: true)
        }
        let previous = ArrayList<String>()
        for (pkg in packages) {
            let name = library(pkg)
            let command = ArrayList<String>([tool("clang"), "--target=${clangTriple()}", "-shared", "-s",
                "-fuse-ld=lld", "-Wl,-soname=${name}.so", "-o", "${libraries}/${name}.so", "${sdkLib}/cjstart.o"])
            command.add(all: packageInputs(pkg))
            command.add(all: ["-L${libraries}", "-L${runtime}", "-L${sdkLib}", "-Wl,--as-needed"])
            command.add(all: previous)
            command.add(all: ["-Wl,--no-as-needed", "-l:libcangjie-runtime.so", "-lclang_rt-builtins", "-lm",
                "-Wl,-z,relro,-z,now,-z,noexecstack", "-Wl,--hash-style=both", "-Wl,--no-undefined",
                "-Wl,-rpath-link=${runtime}", "-Wl,-rpath-link=${libraries}", "-Wl,-rpath-link=${libraries}/pcre2",
                "-Wl,--disable-new-dtags", "-Wl,-rpath=$ORIGIN"])
            invoke(command.toArray())
            previous.add("-l:${name}.so")
        }
    }

    /** The package itself and its native code. */
    func packageInputs(pkg: String): ArrayList<String> {
        let from = if (MACRO_PACKAGES.contains(pkg)) { "${out}/macros" } else { "${built}/std" }
        let inputs = ArrayList<String>(["-Wl,--whole-archive", "${from}/lib${dotted(pkg)}.a"])
        match (pkg) {
            case "ast" => inputs.add(all: ["${out}/macros/libflatbuffers.a", "-Wl,--no-whole-archive",
                objectOf("ast", "ast_api.cpp"), "${sdkLib}/libcangjie-ast-support.a", "-lstdc++", "-lgcc_s",
                "-lpthread", "-ldl", "-Wl,--exclude-libs=libflatbuffers.a"])
            case "regex" => inputs.add(all: ["-Wl,--no-whole-archive", objectOf("regex", "regex_match.c"),
                "-L${out}/pcre2/lib", "-l:libpcre2-8.so", "-pthread", "-Wl,-rpath=$ORIGIN/pcre2"])
            // These three carry copies of the same shims, which must not preempt each other.
            case "console" | "env" | "process" => inputs.add(all: ["-Wl,--no-whole-archive",
                shimArchive(if (pkg == "console") { "env" } else { pkg }),
                "-Wl,--exclude-libs=libcangjie-std-envFFI.a", "-Wl,--exclude-libs=libcangjie-std-processFFI.a"])
            case _ =>
                if (exists(shimArchive(pkg))) {
                    inputs.add(shimArchive(pkg))
                }
                inputs.add("-Wl,--no-whole-archive")
        }
        inputs
    }

    // ------------------------------------------------------------------ helpers

    func library(pkg: String): String {
        if (pkg.isEmpty()) { "libcangjie-std" } else { "libcangjie-std-${pkg}" }
    }

    func dotted(pkg: String): String {
        if (pkg.isEmpty()) { "std" } else { "std.${pkg}" }
    }

    func shimArchive(pkg: String): String {
        "${libDir}/libcangjie-std-${pkg}FFI.a"
    }

    func nativeDir(pkg: String): String {
        "${root}/libs/std/${pkg.replace(".", "/")}/native"
    }

    func objectOf(pkg: String, source: String): String {
        "${out}/obj/${pkg}/${source}.o"
    }

    func flatc(): String {
        "${sdk}/third_party/flatbuffers/bin/flatc"
    }

    func schema(): String {
        "${sdk}/schema/StdAstFormat.fbs"
    }

    func clangTriple(): String {
        match (target.os) {
            case WasmJs => "wasm32-unknown-unknown"
            case Wasi => "wasm32-wasi"
            case _ => target.triple
        }
    }

    func cmakeSystem(): String {
        match (target.os) {
            case Linux | Ohos | Android => "Linux"
            case MacOS | Ios => "Darwin"
            case Windows => "Windows"
            case _ => "Generic"
        }
    }

    func sysroot(): ?String {
        match (variable("CANGJIE_TARGET_SYSROOT")) {
            case Some(path) => path
            case None where target.isWasm && target.os != WasmJs => "${sdk}/third_party/wasi-sysroot"
            case None => None
        }
    }

    func tool(name: String): String {
        match (variable("CANGJIE_TARGET_TOOLCHAIN")) {
            case Some(directory) => "${directory}/${name}"
            case None => name
        }
    }

    /** Packs objects, and the members of other archives, into a fresh archive. */
    func archive(path: String, objects: Array<String>, nested: Array<String>): Unit {
        if (exists(path)) {
            remove(path)
        }
        if (!objects.isEmpty()) {
            invoke([tool("llvm-ar"), "qcsD", path].concat(objects))
        }
        if (!nested.isEmpty()) {
            invoke([tool("llvm-ar"), "qcsDL", path].concat(nested))
        }
    }
}

func variable(name: String): ?String {
    match (getVariable(name)) {
        case Some(value) where !value.isEmpty() => value
        case _ => None
    }
}

/** A source condition that the manifest reads from the environment; cjc rejects an empty value. */
func condition(name: String): String {
    match (variable(name)) {
        case Some("on") => "on"
        case Some("off") => "off"
        case _ => throw BuildError("set ${name} to on or off")
    }
}

func moduleRoot(): String {
    canonicalize(variable("CJPM_MANIFEST_DIR") ?? getWorkingDirectory().toString()).toString()
}

/** Relative paths are relative to the module. */
func absolute(path: String): String {
    if (Path(path).isAbsolute()) { path } else { Path(moduleRoot()).join(path).toString() }
}

func directive(key: String, value: String): Unit {
    println("cjpm::${key}=${value}")
}

func onOff(value: Bool): String {
    if (value) { "ON" } else { "OFF" }
}

func ensureDirectory(path: String): Unit {
    if (!exists(path)) {
        Directory.create(path, recursive: true)
    }
}

/** Keeps the timestamp of an unchanged file, so that cjpm does not rebuild what depends on it. */
func copyIfChanged(source: String, destination: String): Unit {
    // The contents are written out because cjpm resolves links, which would undo the layout.
    let contents = File.readFrom(source)
    if (!exists(destination) || File.readFrom(destination) != contents) {
        File.writeTo(destination, contents)
    }
}

func invoke(command: Array<String>): Unit {
    invokeAll(ArrayList<Array<String>>([command]))
}

/** Runs independent commands side by side, a batch at a time. */
func invokeAll(commands: ArrayList<Array<String>>): Unit {
    let batch = 16
    var next = 0
    while (next < commands.size) {
        let end = min(next + batch, commands.size)
        let running = ArrayList<SubProcess>()
        for (i in next..end) {
            let command = commands[i]
            for (k in 0..command.size - 1 where command[k] == "-o") {
                ensureDirectory(Path(command[k + 1]).parent.toString())
            }
            running.add(launch(command[0], command[1..], stdOut: ProcessRedirect.Discard))
        }
        for (i in next..end) {
            let status = running[i - next].wait()
            if (status != 0) {
                throw BuildError("exit status ${status} from: ${String.join(commands[i], delimiter: " ")}")
            }
        }
        next = end
    }
}

@When[os == "Linux" && arch == "x86_64"]
func hostTriple(): String {
    "x86_64-unknown-linux-gnu"
}

@When[os == "Linux" && arch == "aarch64"]
func hostTriple(): String {
    "aarch64-unknown-linux-gnu"
}

@When[os == "macOS" && arch == "x86_64"]
func hostTriple(): String {
    "x86_64-apple-darwin"
}

@When[os == "macOS" && arch == "aarch64"]
func hostTriple(): String {
    "aarch64-apple-darwin"
}

@When[os == "Windows"]
func hostTriple(): String {
    "x86_64-w64-mingw32"
}

main(args: Array<String>): Int64 {
    try {
        let builder = Builder()
        match (if (args.isEmpty()) { "pre-build" } else { args[0] }) {
            case "pre-build" => builder.preBuild()
            case "post-build" => builder.postBuild()
            case _ => ()
        }
        0
    } catch (e: BuildError) {
        directive("error", e.message)
        eprintln("stdlib build script: ${e.message}")
        1
    }
}
