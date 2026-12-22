#!/usr/bin/env python3
# Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
# This source file is part of the Cangjie project, licensed under Apache-2.0
# with Runtime Library Exception.
#
# See https://cangjie-lang.cn/pages/LICENSE for license information.
"""Configure, compile and link the iOS toolchain files on Linux against stub SDKs.

Needs CMake, Clang, ld64.lld and the LLVM binutils. The stub SDKs have no C or C++ headers, so the
runtime and CJThread are configured in a temporary copy but not compiled.
"""
import json
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

SOURCE = Path(__file__).resolve().parents[1]
# target: (toolchain file, SDK, architecture, TBD target, load command, platform)
# ld64.lld writes LC_VERSION_MIN_IPHONEOS for iOS 11, except for arm64 simulators, which start at 14.
TARGETS = {
    "ios-aarch64": ("ios_cangjie", "iPhoneOS", "arm64", "arm64-ios",
                    "LC_VERSION_MIN_IPHONEOS", "version 11.0"),
    "ios-simulator-aarch64": ("ios_simulator_aarch64_cangjie", "iPhoneSimulator", "arm64",
                              "arm64-ios-simulator", "LC_BUILD_VERSION", "platform (?:7|iossimulator)"),
    "ios-simulator-x86_64": ("ios_simulator_x86_64_cangjie", "iPhoneSimulator", "x86_64",
                             "x86_64-ios-simulator", "LC_VERSION_MIN_IPHONEOS", "version 11.0"),
}
TBD = """--- !tapi-tbd
tbd-version: 4
targets: [ {target} ]
install-name: '{name}'
exports:
  - targets: [ {target} ]
    symbols: [ {symbols} ]
...
"""
PROJECT = """cmake_minimum_required(VERSION 3.16)
project(probe C CXX ASM)
# As in the runtime CMakeLists.txt.
set(CMAKE_SHARED_LIBRARY_RUNTIME_C_FLAG "-Wl,-rpath,")
set(CMAKE_SHARED_LIBRARY_RUNTIME_CXX_FLAG "-Wl,-rpath,")
find_library(CORE_FOUNDATION CoreFoundation REQUIRED)
find_path(MARKER sdk_marker.h REQUIRED)
find_path(HOST_HEADER stdio.h)
find_library(HOST_LIBRARY NAMES c m)
add_library(probe SHARED probe.c probe.cpp probe.S)
target_include_directories(probe PRIVATE "${MARKER}")
target_link_libraries(probe PRIVATE "${CORE_FOUNDATION}/CoreFoundation.tbd")
target_link_options(probe PRIVATE "-Wl,-x,-S")
add_executable(tool main.c)
target_link_libraries(tool PRIVATE probe)
set_target_properties(tool PROPERTIES INSTALL_RPATH "@loader_path/../lib")
install(TARGETS probe tool LIBRARY DESTINATION lib RUNTIME DESTINATION bin BUNDLE DESTINATION bin)
"""
SOURCES = {
    "probe.c": "#include <sdk_marker.h>\nextern void CFRelease(void);\nint asm_value(void);\n"
               "static __attribute__((noinline, used)) int hidden_local(void) { return MARKER; }\n"
               "int c_value(void) { CFRelease(); return hidden_local() + asm_value(); }\n",
    "probe.cpp": 'extern "C" int cxx_value() { return 2; }\n',
    "probe.S": ".globl _asm_value\n.p2align 2\n_asm_value:\n    ret\n",
    "main.c": "int c_value(void);\nint main(void) { return c_value(); }\n",
}


@unittest.skipUnless(platform.system() == "Linux", "Linux host only")
class IosCrossTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        # build.py recreates CMakebuild beside itself, so never run it in the working tree.
        temporary = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temporary.cleanup)
        cls.runtime = Path(temporary.name).resolve() / "runtime"
        shutil.copytree(SOURCE, cls.runtime, symlinks=True, ignore=shutil.ignore_patterns(
            "CMakebuild", "output", "__pycache__"))
        # The slot type probe needs libc++ headers; keep its pass and fail arms without them.
        macros = sorted(set(re.findall(r"MRT_NEGATIVE_\w+", (cls.runtime / "CMakeLists.txt").read_text())))
        condition = " || ".join(f"defined({macro})" for macro in macros)
        (cls.runtime / "tests/slot_type_split_compile_probe.cpp").write_text(
            f"#if {condition}\n#error StorePlain CompareExchange HeapSlot StoreDerived\n#endif\n")

    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name).resolve()
        shims = self.root / "shims"
        shims.mkdir()
        self.xcrun_log = self.root / "xcrun.log"
        self.shim(shims / "xcrun", f'echo "$@" >> "{self.xcrun_log}"; exit 1')
        self.environment = {key: value for key, value in os.environ.items()
                            if not key.startswith("CMAKE_") and key not in
                            ("CC", "CXX", "SDKROOT", "IPHONEOS_SDK_ROOT", "IPHONESIMULATOR_SDK_ROOT")}
        self.environment["PATH"] = f"{shims}{os.pathsep}{os.environ['PATH']}"
        clang = shutil.which(os.getenv("CMAKE_C_COMPILER") or "clang")
        self.assertIsNotNone(clang, "clang not found")
        self.llvm = Path(clang).resolve().parent

    def tearDown(self):
        self.assertFalse(self.xcrun_log.exists() and self.xcrun_log.read_text(), "xcrun ran")

    @staticmethod
    def shim(path, body):
        path.write_text(f"#!/bin/sh\n{body}\n")
        path.chmod(0o755)

    def sdk(self, target):
        _, name, _, tbd_target, _, _ = TARGETS[target]
        sdk = self.root / f"{name}17.0.sdk"
        framework = sdk / "System/Library/Frameworks/CoreFoundation.framework"
        for directory in (sdk / "usr/lib", sdk / "usr/include", framework):
            directory.mkdir(parents=True, exist_ok=True)
        (sdk / "usr/include/sdk_marker.h").write_text("#define MARKER 1\n")
        for path, install_name, symbols in (
                (sdk / "usr/lib/libSystem.tbd", "/usr/lib/libSystem.B.dylib", "dyld_stub_binder"),
                (sdk / "usr/lib/libc++.tbd", "/usr/lib/libc++.1.dylib", "___gxx_personality_v0"),
                (framework / "CoreFoundation.tbd",
                 "/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation", "_CFRelease")):
            path.write_text(TBD.format(target=tbd_target, name=install_name, symbols=symbols))
        return sdk

    def build_py(self, target, *arguments, **environment):
        return subprocess.run(
            [sys.executable, "-B", self.runtime / "build.py", "build", "--target", target,
             "--version", "0.0.1", "--prefix", self.root / "install", *arguments],
            env={**self.environment, **environment}, text=True, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, check=False)

    def command(self, target, *arguments, **environment):
        """Return the CMake configure command and environment that build.py uses for target."""
        recorder, record = self.root / "recorder", self.root / "record.json"
        recorder.mkdir(exist_ok=True)
        record.unlink(missing_ok=True)
        (recorder / "cmake").write_text(
            f"#!{sys.executable}\nimport json, os, sys\n"
            f"if not os.path.exists({str(record)!r}):\n"
            f"    json.dump([sys.argv, dict(os.environ)], open({str(record)!r}, 'w'))\n")
        (recorder / "cmake").chmod(0o755)
        self.shim(recorder / "make", "exit 0")
        path = f"{recorder}{os.pathsep}{self.environment['PATH']}"
        result = self.build_py(target, *arguments, PATH=path, **environment)
        self.assertEqual(result.returncode, 0, result.stdout[-3000:])
        command, environment = json.loads(record.read_text())
        environment["PATH"] = environment["PATH"].replace(f"{recorder}{os.pathsep}", "")
        return ["cmake", *command[1:]], environment

    def run_checked(self, command, **kwargs):
        result = subprocess.run([str(item) for item in command], text=True, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, check=False, **kwargs)
        self.assertEqual(result.returncode, 0, result.stdout[-6000:])
        return result.stdout

    def test_build_py_options(self):
        tools = {name: f"/tools/{name}" for name in (
            "CMAKE_C_COMPILER", "CMAKE_CXX_COMPILER", "CMAKE_C_COMPILER_LAUNCHER",
            "CMAKE_CXX_COMPILER_LAUNCHER", "CMAKE_AR", "CMAKE_RANLIB", "CMAKE_STRIP",
            "CMAKE_INSTALL_NAME_TOOL")}
        prefix = self.root / "llvm"
        (prefix / "bin").mkdir(parents=True)
        for target, (toolchain, name, arch, *_) in TARGETS.items():
            sdk = self.sdk(target)
            variable = "IPHONEOS_SDK_ROOT" if name == "iPhoneOS" else "IPHONESIMULATOR_SDK_ROOT"
            for llvm in (prefix, prefix / "bin"):
                with self.subTest(target=target, llvm=llvm.name):
                    command, environment = self.command(
                        target, "--target-toolchain", str(llvm), **tools, **{variable: str(sdk)})
                    for option in (f"-DCMAKE_OSX_SYSROOT={sdk}", "-DCMAKE_SYSTEM_NAME=iOS",
                                   f"-DCMAKE_OSX_ARCHITECTURES={arch}",
                                   f"-DCMAKE_TOOLCHAIN_FILE={self.runtime}/build/cmake/toolchain/{toolchain}.cmake",
                                   *(f"-D{key}={value}" for key, value in tools.items())):
                        self.assertIn(option, command)
                    self.assertEqual(environment["PATH"].split(os.pathsep)[0], str(prefix / "bin"))
                    self.assertEqual(environment["SDKROOT"], str(sdk))
                    self.assertEqual(environment["ZERO_AR_DATE"], "1")
            with self.subTest(target=target, sdk=None):
                result = self.build_py(target)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn(f"requires --target-sysroot or {variable}", result.stdout)

    def test_compile_and_link(self):
        project = self.root / "project"
        project.mkdir()
        (project / "CMakeLists.txt").write_text(PROJECT)
        for name, text in SOURCES.items():
            (project / name).write_text(text)
        for target, (_, _, arch, _, load_command, version) in TARGETS.items():
            with self.subTest(target=target):
                sdk = self.sdk(target)
                command, environment = self.command(target, "--target-sysroot", str(sdk))
                build, install = self.root / target, self.root / f"{target}-install"
                options = [item for item in command if item.startswith("-DCMAKE_")
                           and "INSTALL_PREFIX" not in item]
                self.run_checked(["cmake", *options, f"-DCMAKE_INSTALL_PREFIX={install}",
                                  "-S", project, "-B", build], env=environment)
                output = self.run_checked(["cmake", "--build", build, "--verbose"], env=environment)
                self.run_checked(["cmake", "--install", build], env=environment)

                cache = (build / "CMakeCache.txt").read_text()
                self.assertIn(f"CORE_FOUNDATION:FILEPATH={sdk}/System/Library/Frameworks/", cache)
                self.assertIn("HOST_HEADER:PATH=HOST_HEADER-NOTFOUND", cache)
                self.assertIn("HOST_LIBRARY:FILEPATH=HOST_LIBRARY-NOTFOUND", cache)
                for tool in ("AR", "RANLIB", "STRIP", "INSTALL_NAME_TOOL"):
                    self.assertRegex(cache, rf"(?m)^CMAKE_{tool}:FILEPATH=/.*llvm-")
                self.assertNotRegex(output, r"-(?:I|L|isystem) ?/usr/(?:include|lib)\b")
                for depfile in build.rglob("*.d"):
                    self.assertNotRegex(depfile.read_text(), r"\s/usr/include", depfile)

                for image in (install / "lib/libprobe.dylib", install / "bin/tool.app/tool"):
                    self.assertTrue(image.is_file(), image)
                    headers = self.run_checked(
                        [self.llvm / "llvm-objdump", "--macho", "--private-headers", image]).split("\n", 1)[1]
                    self.assertRegex(headers, r"MH_MAGIC_64\s+" + ("ARM64" if arch == "arm64" else "X86_64"))
                    self.assertRegex(headers, rf"cmd {load_command}\n(?:.*\n){{1,2}}.*{version}")
                    self.assertIn("@rpath/libprobe.dylib", headers)
                    self.assertNotIn(str(self.root), headers)
                    if image.name == "tool":
                        self.assertIn("path @loader_path/../lib ", headers)
                    elif target == "ios-simulator-aarch64":  # ld64.lld leaves device images unsigned
                        self.assertIn("LC_CODE_SIGNATURE", headers)
                symbols = self.run_checked([self.llvm / "llvm-nm", install / "lib/libprobe.dylib"])
                self.assertIn("T _c_value", symbols)
                self.assertNotIn("hidden_local", symbols)

    def test_runtime_and_cjthread_configure(self):
        # CJThread is built while configuring; without SDK headers only its CMake step can run.
        self.shim(self.root / "shims/make", "exit 0")
        launcher = self.root / "launcher"
        self.shim(launcher, 'exec "$@"')
        for target, (toolchain, _, arch, *_) in TARGETS.items():
            with self.subTest(target=target):
                sdk = self.sdk(target)
                clang, clangxx = self.llvm / "clang", self.llvm / "clang++"
                command, environment = self.command(
                    target, "--target-sysroot", str(sdk), CMAKE_C_COMPILER=str(clang),
                    CMAKE_CXX_COMPILER=str(clangxx), CMAKE_C_COMPILER_LAUNCHER=str(launcher),
                    CMAKE_CXX_COMPILER_LAUNCHER=str(launcher))
                build = self.root / f"{target}-runtime"
                command[command.index("-B") + 1] = str(build)
                output = self.run_checked([*command, "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON"],
                                          cwd=self.runtime, env=environment)
                self.assertIn(f"target:{toolchain}", output)

                caches = [build / "CMakeCache.txt", build / "cjthread-build/CMakeCache.txt"]
                for path in caches:
                    cache = path.read_text()
                    for entry in (rf"CMAKE_C_COMPILER:\w+={clang}", rf"CMAKE_CXX_COMPILER:\w+={re.escape(str(clangxx))}",
                                  rf"CMAKE_C_COMPILER_LAUNCHER:\w+={launcher}",
                                  rf"CMAKE_CXX_COMPILER_LAUNCHER:\w+={launcher}",
                                  rf"CMAKE_OSX_SYSROOT:\w+={sdk}", r"CMAKE_AR:\w+=.*llvm-ar",
                                  rf"CMAKE_TOOLCHAIN_FILE:\w+={self.runtime}/build/cmake/toolchain/{toolchain}.cmake"):
                        self.assertRegex(cache, rf"(?m)^{entry}")
                for entry in json.loads((build / "compile_commands.json").read_text()):
                    self.assertIn(str(sdk), entry["command"])
                    self.assertIn(f"-target {arch}-apple-ios11", entry["command"])
                    self.assertNotRegex(entry["command"], r"-(?:I|isystem) ?/usr/")
                links = [path.read_text() for path in build.rglob("link.txt")
                         if path.parent.name in ("cangjie-runtime.dir", "cjfilt.dir")]
                self.assertEqual(len(links), 2)
                for link in links:
                    self.assertIn("-fuse-ld=lld", link)
                    self.assertIn("-Wl,-x,-S", link)
                    self.assertNotRegex(link, r"-L ?/usr/|xcrun")
                rules = "".join(path.read_text() for path in build.rglob("build.make"))
                self.assertRegex(rules, rf"build_cjthread\.sh -p {toolchain} .*apple_static_lib")


if __name__ == "__main__":
    unittest.main()
