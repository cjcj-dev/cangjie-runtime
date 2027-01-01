#!/usr/bin/env python3
# Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
# This source file is part of the Cangjie project, licensed under Apache-2.0
# with Runtime Library Exception.
#
# See https://cangjie-lang.cn/pages/LICENSE for license information.

"""Exercise the stdlib build CLI, generated compiler commands and install rules."""

from itertools import product
import os
from pathlib import Path
import platform
import runpy
import shlex
import shutil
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


def run(*argv, env=None):
    return subprocess.run(argv, check=True, text=True, stdout=subprocess.PIPE, env=env).stdout


def ninja_commands(source, build, target, *flags, env=None):
    run("cmake", "-S", source, "-B", build, "-G", "Ninja", *flags, env=env)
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
if(SIMULATE_WINDOWS_COMPILER)
    set(CMAKE_HOST_WIN32 ON)
endif()
set(CANGJIE_CODEGEN_CJNATIVE_BACKEND ON)
set(TARGET_TRIPLE_DIRECTORY_PREFIX linux_x86_64)
include("@MODULE@")
add_cangjie_library(sample IS_PACKAGE IS_STDLIB IS_CJNATIVE_BACKEND
    MODULE_NAME std PACKAGE_NAME sample SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
""".replace("@MODULE@", ADD_SOURCE.as_posix()),
            encoding="utf-8",
        )
        cls.commands = {}
        cls.raw_commands = {}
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
            cls.raw_commands[mode] = commands
            cls.commands[mode] = cjc_commands(commands)
            cls.install[mode] = (build / "cmake_install.cmake").read_text(encoding="utf-8")

    def test_cangjie_compiler_launcher(self):
        cmake_launcher = "CMAKE_CANGJIE_COMPILER_LAUNCHER"
        env_launcher = "CANGJIE_COMPILER_LAUNCHER"
        env = {k: v for k, v in os.environ.items() if k not in (cmake_launcher, env_launcher)}
        with tempfile.TemporaryDirectory() as tmp:
            build = Path(tmp) / "build"
            fallback = str(Path(tmp) / "Program Files" / "sccache.exe")
            explicit = str(Path(tmp) / "other tools" / "sccache.exe")
            launcher_env = {**env, env_launcher: fallback}
            for compiler, flags in [("cjc", []), ("cjc.exe", ["-DSIMULATE_WINDOWS_COMPILER=ON"])]:
                # Separate build directories keep their compiler suffix across reconfigure.
                out = build / compiler
                def commands(config_env, *extra):
                    return [cmd for cmd in ninja_commands(
                        self.archive_source, out, "all", *flags, *extra, env=config_env
                    ) if compiler in cmd]

                direct = commands(env)
                self.assertEqual(len(direct), 2)  # native archive and LTO bitcode
                for cmd in direct:
                    self.assertTrue(cmd[cmd.index(compiler) - 1].startswith("LIBRARY_PATH="))
                for settings, extra, prefix in [
                    (launcher_env, [], [fallback]),
                    ({**launcher_env, cmake_launcher: explicit}, [], [explicit]),
                    (launcher_env, [f"-D{cmake_launcher}={explicit};--flag;two words"],
                     [explicit, "--flag", "two words"]),
                    (launcher_env, [f"-D{cmake_launcher}="], []),
                ]:
                    with self.subTest(compiler=compiler, prefix=prefix):
                        expected = []
                        for cmd in direct:
                            i = cmd.index(compiler)
                            expected.append(cmd[:i] + prefix + cmd[i:])
                        self.assertEqual(commands(settings, *extra), expected)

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
        for mode, expected in [("default", False), ("debug_info", False),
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
                self.assertNotIn("--apc=1", args)
                self.assertIn("-j1", args)
                self.assertIn("-O2", args)
                self.assertIn("std.sample.cjo", self.install[mode])
                self.assertFalse(
                    any("x" in cmd and any(tok.endswith("std.sample.a") for tok in cmd) and "cjc" not in cmd
                        for cmd in self.raw_commands[mode]),
                    self.raw_commands[mode],
                )

    def test_force_link_archives_and_ohos_threads(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            source = root / "src"
            source.mkdir()
            archive = root / "std.sample.a"
            archive.write_text("!<arch>\n", encoding="utf-8")
            (source / "CMakeLists.txt").write_text(
                """cmake_minimum_required(VERSION 3.16.5)
project(StdlibForceLinkOptions NONE)
set(CANGJIE_CODEGEN_CJNATIVE_BACKEND ON)
set(CJNATIVE_BACKEND cjnative)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_C_COMPILER clang)
set(RUNTIME_COMMON_LIB_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
if(SIMULATE_HOST_WIN32)
    set(CMAKE_HOST_WIN32 ON)
else()
    set(CMAKE_HOST_WIN32 OFF)
endif()
if(PLATFORM STREQUAL "darwin")
    set(DARWIN ON)
    set(CMAKE_SYSTEM_NAME Darwin)
    set(CMAKE_SHARED_LIBRARY_SUFFIX .dylib)
    set(TARGET_TRIPLE_DIRECTORY_PREFIX darwin_x86_64)
    set(CANGJIE_DSYMUTIL dsymutil)
elseif(PLATFORM STREQUAL "mingw")
    set(MINGW ON)
    set(WIN32 ON)
    set(CMAKE_SYSTEM_NAME Windows)
    set(CMAKE_SHARED_LIBRARY_SUFFIX .dll)
    set(TARGET_TRIPLE_DIRECTORY_PREFIX windows_x86_64)
    set(LINKER_OPTION_PREFIX "-Wl,")
elseif(PLATFORM STREQUAL "ohos")
    set(OHOS ON)
    set(OHOS_MAX_PAGE_SIZE 4096)
    set(CMAKE_SYSTEM_NAME Linux)
    set(CMAKE_SHARED_LIBRARY_SUFFIX .so)
    set(TARGET_TRIPLE_DIRECTORY_PREFIX linux_ohos_x86_64)
    set(LINKER_OPTION_PREFIX "")
else()
    set(CMAKE_SYSTEM_NAME Linux)
    set(CMAKE_SHARED_LIBRARY_SUFFIX .so)
    set(TARGET_TRIPLE_DIRECTORY_PREFIX linux_x86_64)
    set(LINKER_OPTION_PREFIX "-Wl,")
endif()
function(cj_resolve_depends output)
    set(${output} ${ARGN} PARENT_SCOPE)
endfunction()
list(APPEND CMAKE_MODULE_PATH "@STDLIB@/libs/cmake")
include(MakeCJNATIVEStdSharedLib)
make_cangjie_lib(std-sample IS_SHARED FORCE_LINK_ARCHIVES "@ARCHIVE@")
""".replace("@STDLIB@", STDLIB.as_posix()).replace("@ARCHIVE@", archive.as_posix()),
                encoding="utf-8",
            )
            cases = [
                ("linux", "OFF", ["-Wl,--whole-archive", archive.as_posix(), "-Wl,--no-whole-archive"]),
                ("darwin", "OFF", ["-force_load", archive.as_posix()]),
                ("mingw", "OFF", ["-Wl,--whole-archive", archive.as_posix(), "-Wl,--no-whole-archive"]),
                ("ohos", "OFF", ["--whole-archive", archive.as_posix(), "--no-whole-archive"]),
                ("ohos", "ON", ["--whole-archive", archive.as_posix(), "--no-whole-archive"]),
            ]
            for platform, host_win32, expected_seq in cases:
                with self.subTest(platform=platform, host_win32=host_win32):
                    build = root / f"{platform}-{host_win32}"
                    commands = ninja_commands(
                        source, build, "std-sample",
                        f"-DPLATFORM={platform}",
                        f"-DSIMULATE_HOST_WIN32={host_win32}",
                        "-DCMAKE_BUILD_TYPE=Release",
                    )
                    link_flag = "-dylib" if platform == "darwin" else "-shared"
                    links = [args for args in commands if link_flag in args]
                    self.assertEqual(len(links), 1, commands)
                    args = links[0]
                    start = args.index(expected_seq[0])
                    self.assertEqual(args[start:start + len(expected_seq)], expected_seq, args)
                    self.assertNotIn("--threads=1", args, args)
                    self.assertTrue(any(tok.endswith("/cjstart.o") for tok in args), args)
                    self.assertFalse(any("cjld.shared.lds" in tok for tok in args), args)
                    self.assertFalse(any(tok.endswith("/section.o") for tok in args), args)
                    # File-level dependency edge on the force-linked archive must exist in Ninja.
                    ext = {"darwin": ".dylib", "mingw": ".dll"}.get(platform, ".so")
                    triple = {
                        "darwin": "darwin_x86_64",
                        "mingw": "windows_x86_64",
                        "ohos": "linux_ohos_x86_64",
                        "linux": "linux_x86_64",
                    }[platform]
                    query = run("ninja", "-C", build, "-t", "query",
                                f"lib/{triple}_cjnative/libcangjie-std-sample{ext}")
                    self.assertIn(archive.as_posix(), query.split("  outputs:")[0], query)

    def test_linux_bundled_lld_selection(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            source = root / "src"
            source.mkdir()
            sdk = root / "sdk"
            lld = sdk / "third_party/llvm/bin/ld.lld"
            lld.parent.mkdir(parents=True)
            lld.write_text("", encoding="utf-8")
            (source / "CMakeLists.txt").write_text(
                """cmake_minimum_required(VERSION 3.16.5)
project(StdlibLinuxLld NONE)
set(CANGJIE_CODEGEN_CJNATIVE_BACKEND ON)
set(CJNATIVE_BACKEND cjnative)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SHARED_LIBRARY_SUFFIX .so)
set(TARGET_TRIPLE_DIRECTORY_PREFIX linux_x86_64)
set(CMAKE_C_COMPILER clang)
set(CMAKE_C_COMPILER_ID "${COMPILER_ID}")
set(TRIPLE x86_64-unknown-linux-gnu)
set(LINKER_OPTION_PREFIX "-Wl,")
set(RUNTIME_COMMON_LIB_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
function(cj_resolve_depends output)
    set(${output} ${ARGN} PARENT_SCOPE)
endfunction()
list(APPEND CMAKE_MODULE_PATH "@STDLIB@/libs/cmake")
include(MakeCJNATIVEStdSharedLib)
make_cangjie_lib(std-sample IS_SHARED)
""".replace("@STDLIB@", STDLIB.as_posix()),
                encoding="utf-8",
            )
            env_with_sdk = {**os.environ, "CANGJIE_HOME": sdk.as_posix()}
            env_no_sdk = {k: v for k, v in os.environ.items() if k != "CANGJIE_HOME"}
            for name, compiler_id, env, expect_lld in [
                ("clang-with-sdk", "Clang", env_with_sdk, True),
                ("clang-without-sdk", "Clang", env_no_sdk, False),
                ("gnu-with-sdk", "GNU", env_with_sdk, False),
            ]:
                with self.subTest(case=name):
                    cmds = ninja_commands(
                        source, root / name, "std-sample",
                        f"-DCOMPILER_ID={compiler_id}",
                        "-DCMAKE_BUILD_TYPE=Release",
                        env=env,
                    )
                    links = [args for args in cmds if "-shared" in args]
                    self.assertEqual(len(links), 1, cmds)
                    args = links[0]
                    search_paths = [arg for arg in args if arg.startswith("-L")]
                    self.assertEqual(search_paths[0], f"-L{(root / name).as_posix()}/lib/linux_x86_64_cjnative",
                                     search_paths)
                    expected_flag = f"-fuse-ld={lld.as_posix()}"
                    self.assertEqual(expected_flag in args, expect_lld, args)
                    if expect_lld:
                        self.assertTrue(
                            any(tok.startswith(f"LD_LIBRARY_PATH={(sdk / 'third_party/llvm/lib').as_posix()}:")
                                for tok in args),
                            args,
                        )

    def test_arm_host_detection(self):
        # platform.uname().processor is empty or "unknown" on many Linux distributions.
        for machine, expected in [("aarch64", True), ("arm64", True), ("ARM64", True), ("arm", True),
                                  ("x86_64", False), ("AMD64", False)]:
            with self.subTest(machine=machine):
                uname = platform.uname_result("Linux", "host", "6.0", "1", machine)
                with patch.object(platform, "uname", return_value=uname):
                    build = runpy.run_path(str(STDLIB / "build.py"))
                self.assertEqual(build["IS_ARM"], expected)

    def test_build_cli_reconfigures_both_cache_values(self):
        main = runpy.run_path(str(STDLIB / "build.py"))["main"]
        launchers = {
            f"CMAKE_{lang}_COMPILER_LAUNCHER": "/path with spaces/launcher;--flag"
            for lang in ("C", "CXX", "CANGJIE")
        }
        with (tempfile.TemporaryDirectory() as build_dir,
              patch.object(subprocess, "Popen") as popen,
              patch.dict(os.environ, launchers)):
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
                        for key, value in launchers.items():
                            self.assertEqual(cmake_calls[0].kwargs["env"][key], value)
                        cmake_args = cmake_calls[0].args[0]
                        for option, value in [(DEBUG, debug_info), (BITCODE, bitcode)]:
                            self.assertEqual([arg for arg in cmake_args if arg.startswith(f"-D{option}=")],
                                             [f"-D{option}={value}"])


class PackageSelection(unittest.TestCase):
    """build.py --packages and --configure-only against a real CMake/Ninja tree."""

    def setUp(self):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.source = Path(work.name) / "std lib"
        self.source.mkdir()
        shutil.copy(STDLIB / "build.py", self.source)
        (self.source / "cmake").mkdir()
        for toolchain in (STDLIB / "cmake").glob("*_toolchain.cmake"):
            (self.source / "cmake" / toolchain.name).touch()
        (self.source / "CMakeLists.txt").write_text(
            """cmake_minimum_required(VERSION 3.16.5)
project(PackageSelection NONE)
foreach(pkg core net unittest unittest.mock)
    set(native "${CMAKE_BINARY_DIR}/modules/host/std/std.${pkg}.a")
    set(bitcode "${CMAKE_BINARY_DIR}/modules/host_bc/std/libstd.${pkg}.bc")
    set(core)
    if(NOT pkg STREQUAL "core")
        set(core "${CMAKE_BINARY_DIR}/modules/host/std/std.core.a")
    endif()
    add_custom_command(OUTPUT "${native}" COMMAND ${CMAKE_COMMAND} -E touch "${native}" DEPENDS ${core} VERBATIM)
    add_custom_command(OUTPUT "${bitcode}" COMMAND ${CMAKE_COMMAND} -E touch "${bitcode}" DEPENDS "${native}" VERBATIM)
    add_custom_target(${pkg} ALL DEPENDS "${native}" "${bitcode}")
endforeach()
add_custom_command(OUTPUT lib/std.net.a COMMAND ${CMAKE_COMMAND} -E make_directory lib
    COMMAND ${CMAKE_COMMAND} -E touch lib/std.net.a VERBATIM)
add_custom_target(unrelated ALL DEPENDS lib/std.net.a)
file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/modules/host/std" "${CMAKE_BINARY_DIR}/modules/host_bc/std")
""", encoding="utf-8")

    def build(self, *flags):
        return subprocess.run([sys.executable, "-I", "build.py", "build", "-t", "release", "-j2", *flags],
                              cwd=self.source, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)

    def outputs(self):
        build = self.source / "build/build"
        return sorted(file.relative_to(build).as_posix() for file in build.rglob("*") if file.suffix in (".a", ".bc"))

    def test_configure_only_then_selected_packages_with_dependencies(self):
        configured = self.build("--configure-only")
        self.assertEqual(configured.returncode, 0, configured.stdout)
        self.assertTrue((self.source / "build/build/build.ninja").is_file())
        self.assertEqual(self.outputs(), [])
        selected = self.build("--packages", "std.net,std.unittest")
        self.assertEqual(selected.returncode, 0, selected.stdout)
        self.assertEqual(self.outputs(), [
            "modules/host/std/std.core.a", "modules/host/std/std.net.a", "modules/host/std/std.unittest.a",
            "modules/host_bc/std/libstd.net.bc", "modules/host_bc/std/libstd.unittest.bc",
        ])

    def test_default_builds_everything(self):
        built = self.build()
        self.assertEqual(built.returncode, 0, built.stdout)
        self.assertEqual(len(self.outputs()), 9)

    def test_invalid_selections_fail_before_compiling(self):
        for flags, message in [
            (["--packages", "std.net,std.missing"], "unknown stdlib packages: std.missing"),
            (["--packages", "std.net,"], "must be comma-separated package names"),
            (["--packages", "net"], "must be comma-separated package names"),
            (["--packages", "std.net", "--configure-only"], "not allowed with argument"),
        ]:
            with self.subTest(flags=flags):
                rejected = self.build(*flags)
                self.assertNotEqual(rejected.returncode, 0)
                self.assertIn(message, rejected.stdout)
                self.assertEqual(self.outputs(), [])


if __name__ == "__main__":
    unittest.main()
