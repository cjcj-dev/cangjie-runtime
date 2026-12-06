#!/usr/bin/env python3
# Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
# This source file is part of the Cangjie project, licensed under Apache-2.0
# with Runtime Library Exception.
#
# See https://cangjie-lang.cn/pages/LICENSE for license information.

"""Exercise the stdlib build CLI, generated compiler commands and install rules."""

from itertools import product
from pathlib import Path
import runpy
import shlex
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch


STDLIB = Path(__file__).resolve().parents[1]
ADD_SOURCE = STDLIB / "cmake/modules/AddCangjieSource.cmake"
DEBUG = "CANGJIE_STDLIB_DEBUG_INFO"
BITCODE = "CANGJIE_STDLIB_BUILD_LTO_BC"
DEBUG_CASES = [
    ("Release", None, False),
    ("Release", "OFF", False),
    ("Release", "ON", True),
    ("MinSizeRel", None, False),
    ("MinSizeRel", "OFF", False),
    ("MinSizeRel", "ON", True),
    ("Debug", None, True),
    ("Debug", "OFF", False),
    ("RelWithDebInfo", None, True),
    ("RelWithDebInfo", "OFF", False),
]


def run(*argv):
    return subprocess.run(argv, check=True, text=True, stdout=subprocess.PIPE).stdout


def ninja_commands(source, build, target, *flags):
    run("cmake", "-S", source, "-B", build, "-G", "Ninja", *flags)
    return [shlex.split(line) for line in run("ninja", "-C", build, "-t", "commands", target).splitlines()]


def cjc_commands(commands):
    result = []
    for tokens in commands:
        for i, token in enumerate(tokens):
            if token in ("cjc", "cjc.exe"):
                end = tokens.index("&&", i) if "&&" in tokens[i:] else len(tokens)
                result.append(tokens[i + 1:end])
    return result


class StdlibBuildOptions(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        work = tempfile.TemporaryDirectory()
        cls.addClassCleanup(work.cleanup)
        root = Path(work.name)
        source = root / "src"
        cls.archive_source = source
        source.mkdir()
        (source / "sample.cj").write_text("package sample\n", encoding="utf-8")
        (source / "CMakeLists.txt").write_text(
            """cmake_minimum_required(VERSION 3.16.5)
project(StdlibBuildOptions NONE)
set(CANGJIE_CODEGEN_CJNATIVE_BACKEND ON)
set(TARGET_TRIPLE_DIRECTORY_PREFIX linux_x86_64)
include("@MODULE@")
add_cangjie_library(sample IS_PACKAGE IS_STDLIB IS_CJNATIVE_BACKEND
    MODULE_NAME std PACKAGE_NAME sample SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
""".replace("@MODULE@", ADD_SOURCE.as_posix()),
            encoding="utf-8",
        )
        cls.commands = {}
        cls.install = {}
        for mode, *flags in [
            ("default",),
            ("debug_info", f"-D{DEBUG}=ON"),
            ("no_bc", f"-D{BITCODE}=OFF"),
            ("fast", f"-D{DEBUG}=OFF", f"-D{BITCODE}=OFF"),
            ("save", f"-D{BITCODE}=OFF", "-DCANGJIE_BUILD_ARGS=--save-temps=explicit"),
        ]:
            build = root / mode
            commands = ninja_commands(source, build, "all", "-DCMAKE_BUILD_TYPE=Release", *flags)
            cls.commands[mode] = cjc_commands(commands)
            cls.install[mode] = (build / "cmake_install.cmake").read_text(encoding="utf-8")

    def test_debug_flag(self):
        for mode, expected in [("default", False), ("debug_info", True),
                               ("no_bc", False), ("fast", False)]:
            with self.subTest(mode=mode):
                self.assertTrue(self.commands[mode], "archive command missing")
                for args in self.commands[mode]:
                    self.assertEqual("-g" in args, expected, args)

        with tempfile.TemporaryDirectory() as tmp:
            for build_type, debug_info, expected in DEBUG_CASES:
                with self.subTest(build_type=build_type, debug_info=debug_info):
                    flags = [] if debug_info is None else [f"-D{DEBUG}={debug_info}"]
                    commands = cjc_commands(ninja_commands(
                        self.archive_source, Path(tmp) / f"{build_type}-{debug_info}", "all",
                        f"-DCMAKE_BUILD_TYPE={build_type}", *flags,
                    ))
                    self.assertTrue(commands, "archive command missing")
                    for args in commands:
                        self.assertEqual("-g" in args, expected, args)

    def test_shared_link_flags(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            source = root / "src"
            source.mkdir()
            (source / "CMakeLists.txt").write_text(
                """cmake_minimum_required(VERSION 3.16.5)
project(StdlibSharedLinkOptions NONE)
set(CANGJIE_CODEGEN_CJNATIVE_BACKEND ON)
set(CJNATIVE_BACKEND cjnative)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_C_COMPILER clang)
set(LINKER_OPTION_PREFIX "-Wl,")
set(RUNTIME_COMMON_LIB_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
if(DARWIN)
    set(CMAKE_SYSTEM_NAME Darwin)
    set(CMAKE_SHARED_LIBRARY_SUFFIX .dylib)
    set(TARGET_TRIPLE_DIRECTORY_PREFIX darwin_x86_64)
    set(CANGJIE_DSYMUTIL dsymutil)
else()
    set(CMAKE_SYSTEM_NAME Linux)
    set(CMAKE_SHARED_LIBRARY_SUFFIX .so)
    set(TARGET_TRIPLE_DIRECTORY_PREFIX linux_x86_64)
endif()
if(WITH_ADD_CANGJIE_SOURCE)
    include("@STDLIB@/cmake/modules/AddCangjieSource.cmake")
else()
    function(cj_resolve_depends output)
        set(${output} ${ARGN} PARENT_SCOPE)
    endfunction()
endif()
list(APPEND CMAKE_MODULE_PATH "@STDLIB@/libs/cmake")
include(MakeCJNATIVEStdSharedLib)
add_custom_target(boundscheck)
make_cangjie_lib(std-sample IS_SHARED)
""".replace("@STDLIB@", STDLIB.as_posix()),
                encoding="utf-8",
            )
            platforms = [("OFF", "-shared"), ("ON", "-dylib")]
            for with_add_source, (darwin, link_flag), (build_type, debug_info, expect_debug) in product(
                ("ON", "OFF"), platforms, DEBUG_CASES
            ):
                with self.subTest(with_add_source=with_add_source, darwin=darwin,
                                  build_type=build_type, debug_info=debug_info):
                    flags = [] if debug_info is None else [f"-D{DEBUG}={debug_info}"]
                    build = root / f"{with_add_source}-{darwin}-{build_type}-{debug_info}"
                    commands = ninja_commands(
                        source, build, "std-sample", f"-DCMAKE_BUILD_TYPE={build_type}",
                        f"-DDARWIN={darwin}", f"-DWITH_ADD_CANGJIE_SOURCE={with_add_source}", *flags,
                    )
                    links = [args for args in commands if link_flag in args]
                    self.assertEqual(len(links), 1, commands)
                    expect_strip = not expect_debug and build_type in ("Release", "MinSizeRel")
                    self.assertEqual("-g" in links[0], darwin == "OFF" and expect_debug, links[0])
                    self.assertEqual("-s" in links[0], darwin == "OFF" and expect_strip, links[0])

    def test_bitcode_command_and_install(self):
        for mode, expected in [("default", True), ("debug_info", True),
                               ("no_bc", False), ("fast", False)]:
            with self.subTest(mode=mode):
                commands = self.commands[mode]
                lto = [args for args in commands if "--lto=full" in args]
                self.assertEqual(len(lto), int(expected), commands)
                if expected:
                    self.assertTrue(lto[0][lto[0].index("--output") + 1].endswith("libstd.sample.bc"))
                self.assertEqual("libstd.sample.bc" in self.install[mode], expected)

    def test_save_temps(self):
        for mode, expected in [("default", True), ("debug_info", True),
                               ("no_bc", False), ("fast", False), ("save", True)]:
            with self.subTest(mode=mode):
                native = [a for a in self.commands[mode] if "--lto=full" not in a]
                self.assertEqual(len(native), 1)
                saved = [arg for arg in native[0] if arg.startswith("--save-temps=")]
                self.assertEqual(len(saved), int(expected), native)
                if mode == "save":
                    self.assertEqual(saved, ["--save-temps=explicit"])

    def test_native_archive_and_module(self):
        for mode, commands in self.commands.items():
            with self.subTest(mode=mode):
                native = [args for args in commands if "--lto=full" not in args]
                self.assertEqual(len(native), 1)
                args = native[0]
                self.assertTrue(args[args.index("--output") + 1].endswith("std.sample.a"))
                self.assertIn("--output-type=staticlib", args)
                self.assertIn("--apc=1", args)
                self.assertIn("-O2", args)
                self.assertIn("std.sample.cjo", self.install[mode])

    def test_build_cli_reconfigures_both_cache_values(self):
        main = runpy.run_path(str(STDLIB / "build.py"))["main"]
        with tempfile.TemporaryDirectory() as build_dir, patch.object(subprocess, "Popen") as popen:
            cmake_build_dir = str(Path(build_dir) / "build")
            popen.return_value.stdout.readline.return_value = b""
            popen.return_value.returncode = 0
            with patch.dict(main.__globals__, BUILD_DIR=build_dir, CMAKE_BUILD_DIR=cmake_build_dir,
                            LOG=Mock(), check_compiler=Mock()):
                for build_type, flags, debug_info, bitcode in [
                    ("release", ["--stdlib-debug-info=on", "--stdlib-build-lto-bc=off"], "ON", "OFF"),
                    ("release", [], "OFF", "ON"),
                    ("minsizerel", [], "OFF", "ON"),
                    ("debug", [], "ON", "ON"),
                    ("debug", ["--stdlib-build-lto-bc=off"], "ON", "OFF"),
                    ("relwithdebinfo", [], "ON", "ON"),
                    ("relwithdebinfo", ["--stdlib-debug-info=off"], "OFF", "ON"),
                    ("relwithdebinfo", ["--stdlib-debug-info", "off", "--stdlib-build-lto-bc", "off"],
                     "OFF", "OFF"),
                    ("relwithdebinfo", [], "ON", "ON"),
                ]:
                    with self.subTest(build_type=build_type, flags=flags):
                        popen.reset_mock()
                        with patch.object(sys, "argv", ["build.py", "build", "-t", build_type, "-j1", *flags]):
                            main()
                        cmake_calls = [call for call in popen.call_args_list if call.args[0][0] == "cmake"]
                        self.assertEqual(len(cmake_calls), 1, popen.call_args_list)
                        self.assertEqual(cmake_calls[0].kwargs["cwd"], cmake_build_dir)
                        cmake_args = cmake_calls[0].args[0]
                        for option, value in [(DEBUG, debug_info), (BITCODE, bitcode)]:
                            self.assertEqual([arg for arg in cmake_args if arg.startswith(f"-D{option}=")],
                                             [f"-D{option}={value}"])


if __name__ == "__main__":
    unittest.main()
