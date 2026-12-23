#!/usr/bin/env python3
# Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
# This source file is part of the Cangjie project, licensed under Apache-2.0
# with Runtime Library Exception.
#
# See https://cangjie-lang.cn/pages/LICENSE for license information.
"""Check that a Linux host builds windows-x86_64 with the tools the caller selected.

Needs CMake, Clang and the LLVM binutils. The selected tools are wrappers outside PATH, so a build that
falls back to a host tool is visible. No Windows headers are needed: the runtime and CJThread are
configured in a temporary copy but not compiled. Set CJCJ_WINDOWS_TOOLCHAIN to an unpacked llvm-mingw to
also compile CJThread.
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
TARGET = "windows-x86_64"
# variable: host program behind the wrapper
TOOLS = {
    "CMAKE_C_COMPILER": "clang",
    "CMAKE_CXX_COMPILER": "clang++",
    "CMAKE_ASM_COMPILER": "clang",
    "CMAKE_AR": "llvm-ar",
    "CMAKE_RANLIB": "llvm-ranlib",
    "CMAKE_STRIP": "llvm-strip",
    "WINDOWS_EXPORT_READOBJ": "llvm-readobj",
}
LAUNCHERS = ("CMAKE_C_COMPILER_LAUNCHER", "CMAKE_CXX_COMPILER_LAUNCHER")
FORWARDED = (*TOOLS, *LAUNCHERS, "CMAKE_AR_PATH", "CMAKE_LINKER_TYPE")


@unittest.skipUnless(platform.system() == "Linux", "Linux host only")
class WindowsCrossTest(unittest.TestCase):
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
        (self.root / "toolchain/bin").mkdir(parents=True)
        self.environment = {key: value for key, value in os.environ.items()
                            if key not in FORWARDED and key not in ("CC", "CXX", "ASM")}

    @staticmethod
    def script(path, body):
        path.parent.mkdir(exist_ok=True)
        path.write_text(f"#!/bin/sh\n{body}\n")
        path.chmod(0o755)
        return str(path)

    def command(self, toolchain, **environment):
        """Return the CMake configure command and environment that build.py uses."""
        recorder, record = self.root / "recorder", self.root / "record.json"
        record.unlink(missing_ok=True)
        self.script(recorder / "make", "exit 0")
        (recorder / "cmake").write_text(
            f"#!{sys.executable}\nimport json, os, sys\n"
            f"json.dump([sys.argv, dict(os.environ)], open({str(record)!r}, 'w'))\n")
        (recorder / "cmake").chmod(0o755)
        path = f"{recorder}{os.pathsep}{self.environment['PATH']}"
        self.run_checked([sys.executable, "-B", self.runtime / "build.py", "build", "--target", TARGET,
                          "--target-toolchain", toolchain, "--version", "0.0.1",
                          "--prefix", self.root / "install"],
                         env={**self.environment, **environment, "PATH": path})
        command, recorded = json.loads(record.read_text())
        recorded["PATH"] = recorded["PATH"].replace(f"{recorder}{os.pathsep}", "")
        return ["cmake", *command[1:]], recorded

    def run_checked(self, command, **kwargs):
        result = subprocess.run([str(item) for item in command], text=True, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, check=False, **kwargs)
        self.assertEqual(result.returncode, 0, result.stdout[-6000:])
        return result.stdout

    def test_build_py_options(self):
        selected = {name: f"/tools/{name}" for name in FORWARDED}
        command, environment = self.command(self.root / "toolchain", **selected)
        for name, value in selected.items():
            self.assertEqual([item for item in command if item.startswith(f"-D{name}=")], [f"-D{name}={value}"])
        self.assertEqual(environment["PATH"].split(os.pathsep)[0], str(self.root / "toolchain/bin"))

        command, _ = self.command(self.root / "toolchain")
        self.assertEqual([item for item in command if item.startswith(tuple(f"-D{name}=" for name in FORWARDED))],
                         ["-DCMAKE_C_COMPILER=clang", "-DCMAKE_CXX_COMPILER=clang++", "-DCMAKE_AR_PATH=ar"])

    def test_selected_tools_reach_runtime_and_cjthread(self):
        selected = {}
        for name, program in TOOLS.items():
            found = shutil.which(program, path=self.environment["PATH"])
            if not found:
                self.skipTest(f"{program} not found")
            selected[name] = self.script(self.root / "selected" / f"{name}-tool", f'exec "{found}" "$@"')
        for name in LAUNCHERS:
            selected[name] = self.script(self.root / "selected" / name, 'exec "$@"')
        command, environment = self.command(self.root / "toolchain", **selected)
        # CJThread is built while configuring; without Windows headers only its CMake step can run.
        self.script(self.root / "toolchain/bin/make", "exit 0")
        build = self.root / "build"
        command[command.index("-B") + 1] = str(build)
        output = self.run_checked([*command, "-DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY"],
                                  cwd=self.runtime, env=environment)
        self.assertIn("target:cross_windows_x86_64", output)

        for path in (build / "CMakeCache.txt", build / "cjthread-build/CMakeCache.txt"):
            cache = path.read_text()
            for name, value in selected.items():
                if name == "WINDOWS_EXPORT_READOBJ" and "cjthread" in str(path):
                    continue  # CJThread has no export check
                self.assertRegex(cache, rf"(?m)^{name}:\w+={re.escape(value)}$", path)
        self.assertIn("Windows", self.system_name(build / "cjthread-build"))

        rules = "\n".join(path.read_text() for path in build.glob("**/build.make"))
        for name in ("CMAKE_C_COMPILER", "CMAKE_CXX_COMPILER", *LAUNCHERS):
            self.assertIn(selected[name], rules)
        self.assertNotRegex(rules, r"(?m)^\t(?:\S*/)?clang(?:\+\+)? ")
        self.assertIn(selected["WINDOWS_EXPORT_READOBJ"], rules)
        self.assert_install_strip(build, selected["CMAKE_STRIP"])

    def assert_install_strip(self, build, strip):
        """Check Release postprocessing of the runtime, cjfilt and trace images."""
        install = (build / "cmake_install.cmake").read_text()
        stripped = re.findall(r'COMMAND "([^"]+)"(?: "-p")?\n\s+"\$ENV{DESTDIR}\S+/(\S+)"', install)
        self.assertEqual(sorted(stripped), [(strip, image) for image in (
            "cjfilt.exe", "libcangjie-runtime.dll", "libcangjie-trace.dll")])

    def configure_with_strips(self, *names):
        """Configure without a selected strip while PATH offers only the named ones."""
        for program in ("clang", "clang++", "llvm-readobj"):
            if not shutil.which(program, path=self.environment["PATH"]):
                self.skipTest(f"{program} not found")
        toolchain = self.root / "toolchain"
        command, environment = self.command(toolchain)
        tools = toolchain / "bin"
        self.script(tools / "make", "exit 0")
        for name in names:
            self.script(tools / name, "exit 0")
        for directory in self.environment["PATH"].split(os.pathsep):
            if not directory:
                continue
            for program in Path(directory).glob("*"):
                if ("strip" not in program.name and program.is_file() and os.access(program, os.X_OK)
                        and not os.path.lexists(tools / program.name)):
                    (tools / program.name).symlink_to(program)
        environment["PATH"] = str(tools)
        build = self.root / "build"
        command[command.index("-B") + 1] = str(build)
        # For a Windows target CMake also searches its own installation prefix, usually /usr.
        command += ["-DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY", "-DCMAKE_FIND_USE_CMAKE_SYSTEM_PATH=OFF"]
        return tools, build, lambda *options: subprocess.run(
            [*command, *options], cwd=self.runtime, env=environment, text=True, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, check=False)

    def test_host_strip_is_not_used(self):
        tools, build, configure = self.configure_with_strips("strip", "x86_64-w64-mingw32-strip")
        strip = str(tools / "x86_64-w64-mingw32-strip")
        for step in ("configure", "reconfigure"):
            with self.subTest(step):
                result = configure()
                self.assertEqual(result.returncode, 0, result.stdout[-6000:])
                self.assert_install_strip(build, strip)
                for path in (build / "CMakeCache.txt", build / "cjthread-build/CMakeCache.txt"):
                    self.assertRegex(path.read_text(), rf"(?m)^CMAKE_STRIP:\w+={re.escape(strip)}$", path)

    def test_only_host_strip_fails(self):
        tools, build, configure = self.configure_with_strips("strip")
        # The first run caches the host strip; it must not count as the caller's choice in the second.
        for step in ("configure", "reconfigure"):
            with self.subTest(step):
                result = configure()
                self.assertNotEqual(result.returncode, 0, result.stdout[-6000:])
                self.assertIn("Could not find WINDOWS_STRIP", result.stdout)
                self.assertFalse((build / "cjthread-build").exists())
        # The caller can still select a strip in the same build directory.
        strip = str(tools / "strip")
        result = configure(f"-DCMAKE_STRIP={strip}")
        self.assertEqual(result.returncode, 0, result.stdout[-6000:])
        self.assert_install_strip(build, strip)

    def test_direct_cmake_archiver(self):
        # A direct CMake caller may select CMAKE_AR without the CMAKE_AR_PATH that build.py adds.
        for program in ("clang", "clang++", "llvm-ar"):
            if not shutil.which(program, path=self.environment["PATH"]):
                self.skipTest(f"{program} not found")
        toolchain = self.root / "toolchain"
        if os.environ.get("CJCJ_WINDOWS_TOOLCHAIN"):
            archiver = str(Path(os.environ["CJCJ_WINDOWS_TOOLCHAIN"]).resolve() / "bin/llvm-ar")
        else:
            archiver = self.script(self.root / "selected/llvm-ar",
                                   f'exec "{shutil.which("llvm-ar", path=self.environment["PATH"])}" "$@"')
        command, environment = self.command(toolchain)
        self.script(toolchain / "bin/make", "exit 0")
        self.script(toolchain / "bin/llvm-readobj", "exit 0")
        build = self.root / "build"
        command[command.index("-B") + 1] = str(build)
        command = [item for item in command if not item.startswith("-DCMAKE_AR_PATH=")]
        self.assertIn("-DWINDOWS_FLAG=1", command)
        command += [f"-DCMAKE_AR={archiver}", "-DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY"]
        for step in ("configure", "reconfigure"):
            with self.subTest(step):
                self.run_checked(command, cwd=self.runtime, env=environment)
                for path in (build / "CMakeCache.txt", build / "cjthread-build/CMakeCache.txt"):
                    cache = path.read_text()
                    self.assertRegex(cache, rf"(?m)^CMAKE_AR:\w+={re.escape(archiver)}$", path)
                    self.assertNotIn("llvm-ar.exe", cache, path)

    def test_default_tools_configure(self):
        # Without a selection the tools come from PATH, the toolchain directory first.
        toolchain = self.root / "toolchain"
        tools = {}
        for name in ("CMAKE_C_COMPILER", "CMAKE_CXX_COMPILER"):
            found = shutil.which(TOOLS[name], path=self.environment["PATH"])
            if not found:
                self.skipTest(f"{TOOLS[name]} not found")
            tools[name] = self.script(toolchain / "bin" / TOOLS[name], f'exec "{found}" "$@"')
        command, environment = self.command(toolchain)
        self.script(toolchain / "bin/make", "exit 0")
        self.script(toolchain / "bin/llvm-readobj", "exit 0")
        build = self.root / "build"
        command[command.index("-B") + 1] = str(build)
        self.run_checked([*command, "-DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY"],
                         cwd=self.runtime, env=environment)
        cache = (build / "cjthread-build/CMakeCache.txt").read_text()
        for name, value in tools.items():
            self.assertRegex(cache, rf"(?m)^{name}:\w+={re.escape(value)}$")
        archiver = re.search(r"(?m)^CMAKE_AR:\w+=(.+)$", cache)[1]
        self.assertIsNotNone(shutil.which(archiver, path=environment["PATH"]), archiver)

    @staticmethod
    def system_name(build):
        return next((build / "CMakeFiles").glob("*/CMakeSystem.cmake")).read_text().split(
            'set(CMAKE_SYSTEM_NAME "')[1].split('"')[0]

    @unittest.skipUnless(os.environ.get("CJCJ_WINDOWS_TOOLCHAIN"), "CJCJ_WINDOWS_TOOLCHAIN not set")
    def test_llvm_mingw_builds_cjthread(self):
        toolchain = Path(os.environ["CJCJ_WINDOWS_TOOLCHAIN"]).resolve()
        clang = str(toolchain / "bin/x86_64-w64-mingw32-clang")
        selected = {name: str(toolchain / "bin" / program) for name, program in TOOLS.items()}
        selected.update(CMAKE_C_COMPILER=clang, CMAKE_CXX_COMPILER=f"{clang}++", CMAKE_ASM_COMPILER=clang,
                        CMAKE_LINKER_TYPE="LLD")
        command, environment = self.command(toolchain, **selected)
        build = self.root / "build"
        command[command.index("-B") + 1] = str(build)
        self.run_checked(command, cwd=self.runtime, env=environment)
        for name in ("libcangjie-thread.a", "libcangjie-aio.a"):
            archives = list((self.root / "install").rglob(name))
            self.assertEqual(len(archives), 1, name)
            headers = self.run_checked([selected["WINDOWS_EXPORT_READOBJ"], "--file-headers", archives[0]])
            self.assertEqual(set(re.findall(r"Machine: (\w+)", headers)), {"IMAGE_FILE_MACHINE_AMD64"})


if __name__ == "__main__":
    unittest.main()
