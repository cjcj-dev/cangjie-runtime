"""Configure Apple targets on a Linux host with a real Clang, without Xcode or an Apple SDK.

Compiler detection links against stub libraries, so this needs clang, ld64.lld and the LLVM binutils.
"""
import importlib.util
import json
import logging
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

STDLIB = Path(__file__).resolve().parents[1]
# build.py target: (toolchain file, SDK, Clang triple, cjc triple, TBD target, library directory)
TARGETS = {
    "darwin-aarch64": ("darwin_aarch64", "MacOSX", "arm64-apple-macos12.0", "aarch64-apple-darwin",
                       "arm64-macos", "darwin_aarch64_cjnative"),
    "darwin-x86_64": ("darwin_x86_64", "MacOSX", "x86_64-apple-macos12.0", "x86_64-apple-darwin",
                      "x86_64-macos", "darwin_x86_64_cjnative"),
    "ios-aarch64": ("ios_arm64", "iPhoneOS", "arm64-apple-ios11", "arm64-apple-ios11",
                    "arm64-ios", "ios_aarch64_cjnative"),
    "ios-simulator-aarch64": ("ios_simulator_arm64", "iPhoneSimulator", "arm64-apple-ios11-simulator",
                              "arm64-apple-ios11-simulator", "arm64-ios-simulator",
                              "ios_simulator_aarch64_cjnative"),
    "ios-simulator-x86_64": ("ios_simulator_x86_64", "iPhoneSimulator", "x86_64-apple-ios11-simulator",
                             "x86_64-apple-ios11-simulator", "x86_64-ios-simulator",
                             "ios_simulator_x86_64_cjnative"),
}
CLANG = os.getenv("CMAKE_C_COMPILER") or "clang"
CLANGXX = os.getenv("CMAKE_CXX_COMPILER") or "clang++"


def load_build():
    spec = importlib.util.spec_from_file_location("stdlib_build", STDLIB / "build.py")
    build = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(build)
    return build


def write(path, contents=""):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(contents)


def llvm_objdump():
    """Find llvm-objdump, or the newest llvm-objdump-<version> that distributions install instead."""
    versioned = [path for directory in os.get_exec_path() for path in Path(directory).glob("llvm-objdump-*")
                 if re.fullmatch(r"llvm-objdump-[0-9]+", path.name)]
    newest = max(versioned, key=lambda path: int(path.name.rpartition("-")[2]), default=None)
    return shutil.which("llvm-objdump") or newest


def host_paths(cache):
    """Cache entries that refer to libraries or headers of the build host. Programs do come from the host."""
    return [line for line in cache.read_text().splitlines() if not line.startswith(("#", "//")) and any(
        re.match(r"(-[ILF])?/usr/(include|lib|lib64|local)(/|$)", value) and "/bin/" not in value
        for value in re.split("[; ]", line.partition("=")[2]))]


class BuildArguments(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.sdk = self.root / "Apple.sdk"
        self.sdk.mkdir()
        self.tools = self.root / "llvm/bin"
        for name in ("clang", "clang++", "clang-19", "clang++-19"):
            write(self.tools / name)
            (self.tools / name).chmod(0o755)

    def run_build(self, target, *arguments, macos=False, **environment):
        build = load_build()
        clean = {k: v for k, v in os.environ.items()
                 if k not in ("CC", "CXX", "SDKROOT", "MACOS_SDK_ROOT") and not k.startswith("CMAKE_")}
        with (patch.object(build, "BUILD_DIR", str(self.root / "build")),
              patch.dict(os.environ, {**clean, **environment}, clear=True),
              patch.object(build, "LOG", logging.getLogger(__name__), create=True),
              patch.object(build.subprocess, "Popen") as popen, patch.object(build, "log_output"),
              patch.object(build, "IS_MACOS", macos), patch.object(build, "IS_LINUX", not macos),
              patch.object(build, "IS_WINDOWS", False),
              patch.object(sys, "argv", ["build.py", "build", "-t", "release", "-j1", "--target", target,
                                         *arguments])):
            popen.return_value.returncode = 0
            build.main()
            configure = popen.call_args_list[0]
        definitions = dict(a[2:].split("=", 1) for a in configure.args[0] if a.startswith("-D"))
        return definitions, configure.kwargs

    def test_targets(self):
        for target, (toolchain, *_) in TARGETS.items():
            with self.subTest(target=target):
                defs, kwargs = self.run_build(target, "--target-sysroot", str(self.sdk),
                                              "--target-toolchain", str(self.tools))
                self.assertEqual(defs["CMAKE_TOOLCHAIN_FILE"], f"../../cmake/{toolchain}_toolchain.cmake")
                self.assertEqual(defs["CANGJIE_TARGET_SYSROOT"], str(self.sdk))
                self.assertEqual(defs["CMAKE_C_COMPILER"], str(self.tools / "clang"))
                self.assertEqual(kwargs["env"]["CXX"], str(self.tools / "clang++"))
                self.assertEqual(kwargs["env"]["SDKROOT"], str(self.sdk))
        self.assertEqual(Path(self.run_build("darwin-aarch64", "--target-sysroot", str(self.sdk),
                         "--target-toolchain", str(self.tools))[1]["cwd"]).name, "build-libs-aarch64-apple-darwin")

    def test_overrides_and_llvm_prefix(self):
        defs, _ = self.run_build(
            "darwin-aarch64", "--target-toolchain", str(self.tools.parent), MACOS_SDK_ROOT=str(self.sdk),
            CMAKE_C_COMPILER=str(self.tools / "clang-19"), CMAKE_CXX_COMPILER=str(self.tools / "clang++-19"),
            CMAKE_AR="/x/llvm-ar", CMAKE_C_COMPILER_LAUNCHER="sccache")
        self.assertEqual(defs["CANGJIE_TARGET_TOOLCHAIN"], str(self.tools))
        self.assertEqual(defs["CANGJIE_TARGET_SYSROOT"], str(self.sdk))
        self.assertEqual(defs["CMAKE_C_COMPILER"], str(self.tools / "clang-19"))
        self.assertEqual(defs["CMAKE_CXX_COMPILER"], str(self.tools / "clang++-19"))
        self.assertEqual(defs["CMAKE_AR"], "/x/llvm-ar")
        self.assertEqual(defs["CMAKE_C_COMPILER_LAUNCHER"], "sccache")

    def test_rejects_missing_sdk_or_compiler(self):
        empty = self.root / "empty"
        empty.mkdir()
        for target, arguments, environment in (
                ("darwin-aarch64", [], {}),
                ("darwin-aarch64", ["--target-sysroot", str(self.root / "absent.sdk")], {}),
                # A macOS SDK from the environment must not be used for iOS.
                ("ios-aarch64", ["--target-toolchain", str(self.tools)], {"SDKROOT": str(self.sdk)}),
                ("darwin-aarch64", ["--target-sysroot", str(self.sdk), "--target-toolchain", str(empty)], {})):
            with self.subTest(target=target, arguments=arguments), self.assertRaises(SystemExit):
                with self.assertLogs(__name__, logging.ERROR):
                    self.run_build(target, *arguments, **environment)

    def test_macos_host_arguments_unchanged(self):
        for target in ("darwin-x86_64", "ios-aarch64"):
            defs, kwargs = self.run_build(target, "--target-sysroot", "/sdk", "--target-toolchain",
                                          str(self.tools), macos=True, CMAKE_AR="/x/llvm-ar")
            self.assertEqual(defs["CANGJIE_TARGET_SYSROOT"], "/sdk")
            self.assertFalse({"CMAKE_C_COMPILER", "CMAKE_CXX_COMPILER", "CMAKE_AR"} & defs.keys())
            self.assertNotIn("SDKROOT", kwargs["env"])


@unittest.skipUnless(platform.system() == "Linux" and shutil.which(CLANG) and shutil.which("ld64.lld"),
                     "requires a Linux host with clang and ld64.lld")
class Configure(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        cls.root = root = Path(temp.name)
        source, home = root / "stdlib", root / "home"
        (source / "third_party").mkdir(parents=True)
        for rel in ("CMakeLists.txt", "cmake", "libs", "third_party/CMakeLists.txt", "third_party/cmake"):
            (source / rel).symlink_to(STDLIB / rel)
        pcre = source / "third_party/pcre2/pcre2"
        write(pcre / "CMakeLists.txt", """cmake_minimum_required(VERSION 3.16)
project(pcre_fixture C)
include(GNUInstallDirs)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
add_library(pcre2-8 SHARED pcre.c)
# Like the real project, link one dylib to another; CMake then validates its rpath support.
add_library(pcre2-posix SHARED pcre.c)
target_link_libraries(pcre2-posix pcre2-8)
install(TARGETS pcre2-8 pcre2-posix DESTINATION lib)
install(FILES pcre2.h DESTINATION include)
# The real project looks for libedit like this; the other probes match on any Linux host with C headers.
find_path(EDITLINE_INCLUDE_DIR readline.h PATH_SUFFIXES editline edit/readline)
find_path(HOST_INCLUDE_DIR stdio.h)
find_library(HOST_LIBRARY NAMES c PATH_SUFFIXES x86_64-linux-gnu aarch64-linux-gnu)
find_library(SDK_LIBRARY NAMES System)
""")
        write(pcre / "pcre2.h")
        write(pcre / "pcre.c", "int pcre_probe(void);\nint pcre_probe(void) { return 0; }\n")
        for rel in ("schema/StdAstFormat.fbs", "include/cangjie/Basic/UGTypeKind.h",
                    "third_party/flatbuffers/bin/flatc", "third_party/flatbuffers/cangjie/fixture.cj",
                    "third_party/flatbuffers/include/flatbuffers/flatbuffers.h"):
            write(home / rel)
        cls.source, cls.home, cls.sysroots, cls.builds = source, home, {}, {}
        for target, (_, sdk, _, _, tbd, _) in TARGETS.items():
            sysroot = root / target / (sdk + ".sdk")
            for library in ("System", "c++", "m"):
                write(sysroot / f"usr/lib/lib{library}.tbd", "--- !tapi-tbd\ntbd-version: 4\n"
                      f"targets: [ {tbd} ]\ninstall-name: '/usr/lib/lib{library}.dylib'\nexports:\n"
                      f"  - targets: [ {tbd} ]\n    symbols: [ dyld_stub_binder, ___stack_chk_fail, "
                      "___stack_chk_guard ]\n...\n")
            write(sysroot / "SDKSettings.json",
                  json.dumps({"Version": "15.2", "MaximumDeploymentTarget": "15.2.99"}))
            cls.sysroots[target] = sysroot
            build, result = cls.configure(target, "build", f"-DCANGJIE_TARGET_SYSROOT={sysroot}")
            if result.returncode:
                raise AssertionError(f"{target}: configure rc={result.returncode}\n{result.stdout}")
            cls.builds[target] = build, sysroot, result.stdout

    @classmethod
    def configure(cls, target, name, *definitions, **environment):
        build = cls.root / target / name
        clean = {k: v for k, v in os.environ.items() if k not in ("SDKROOT", "CMAKE_AR")}
        return build, subprocess.run(
            ["cmake", "-S", cls.source, "-B", build, "-G", "Ninja",
             f"-DCMAKE_TOOLCHAIN_FILE={STDLIB}/cmake/{TARGETS[target][0]}_toolchain.cmake",
             "-DCANGJIE_SKIP_FIND_OPENSSL=ON", "-DCMAKE_BUILD_TYPE=Release",
             f"-DCMAKE_INSTALL_PREFIX={cls.root}/output", *definitions],
            env={**clean, "CC": CLANG, "CXX": CLANGXX, "CANGJIE_HOME": str(cls.home), **environment},
            text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)

    def each(self):
        for target, expected in TARGETS.items():
            yield (*self.builds[target], *expected)

    def link(self, build, target):
        return subprocess.check_output(["ninja", "-C", build, "-t", "commands", target], text=True).splitlines()

    def test_platform_and_tools(self):
        for build, sysroot, output, *_ in self.each():
            self.assertNotIn("System is unknown to cmake", output)
            self.assertNotIn("xcrun", output)
            for cache in (build / "CMakeCache.txt", build / "third_party/pcre2-build/CMakeCache.txt"):
                text = cache.read_text()
                self.assertIn(f"CMAKE_OSX_SYSROOT:PATH={sysroot}\n", text)
                for tool in ("CMAKE_AR", "CMAKE_RANLIB", "CMAKE_STRIP", "CMAKE_INSTALL_NAME_TOOL"):
                    self.assertRegex(text, rf"(?m)^{tool}:[A-Z]+=.*/llvm-", cache)

    def test_sdk_without_target_sysroot(self):
        self.assertIsNone(shutil.which("xcrun"))
        for target in ("darwin-aarch64", "darwin-x86_64", "ios-aarch64"):
            sysroot = self.sysroots[target]
            for source, definitions, environment in (
                    ("CMAKE_OSX_SYSROOT", [f"-DCMAKE_OSX_SYSROOT={sysroot}"], {}),
                    ("SDKROOT", [], {"SDKROOT": str(sysroot)})):
                with self.subTest(target=target, source=source):
                    build, result = self.configure(target, source, *definitions, **environment)
                    self.assertEqual(result.returncode, 0, result.stdout)
                    self.assertNotIn("xcrun", result.stdout)
                    link = next(s for s in self.link(build, "std-core") if "/ld64.lld " in s)
                    self.assertIn(f"-syslibroot {sysroot} ", link)
                    if target.startswith("darwin"):
                        self.assertIn("-platform_version macos 12.0.0 15.2 ", link)

    def test_missing_sdk_never_runs_xcrun(self):
        log = self.root / "xcrun.log"
        write(self.root / "xcrun/xcrun", f"#!/bin/sh\necho \"$@\" >> '{log}'\nexit 1\n")
        (self.root / "xcrun/xcrun").chmod(0o755)
        path = str(self.root / "xcrun") + os.pathsep + os.environ["PATH"]
        for target in TARGETS:
            with self.subTest(target=target):
                _, result = self.configure(target, "missing-sdk", PATH=path)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("requires an Apple SDK directory", " ".join(result.stdout.split()))
                self.assertFalse(log.exists(), "xcrun was invoked")

    def test_no_host_libraries_or_headers(self):
        for build, sysroot, *_ in self.each():
            for cache in (build / "CMakeCache.txt", build / "third_party/pcre2-build/CMakeCache.txt"):
                with self.subTest(cache=str(cache)):
                    self.assertEqual(host_paths(cache), [])
            text = cache.read_text()
            for name in ("EDITLINE_INCLUDE_DIR", "HOST_INCLUDE_DIR", "HOST_LIBRARY"):
                with self.subTest(sysroot=str(sysroot), name=name):
                    self.assertRegex(text, f"(?m)^{name}:[A-Z]+={name}-NOTFOUND$")
            self.assertIn(f"SDK_LIBRARY:FILEPATH={sysroot}/usr/lib/libSystem.tbd\n", text)

    def test_target_openssl_outside_sdk(self):
        prefix = self.root / "openssl"
        write(prefix / "include/openssl/ssl.h")
        write(prefix / "include/openssl/opensslv.h", '# define OPENSSL_VERSION_STR "3.0.0"\n')
        for library in ("ssl", "crypto"):
            write(prefix / f"lib/lib{library}.dylib")
        build, result = self.configure(
            "darwin-aarch64", "openssl", f"-DCANGJIE_TARGET_SYSROOT={self.sysroots['darwin-aarch64']}",
            "-DCANGJIE_SKIP_FIND_OPENSSL=OFF", f"-DCANGJIE_TARGET_LIB={prefix}/lib")
        self.assertEqual(result.returncode, 0, result.stdout)
        cache = (build / "CMakeCache.txt").read_text()
        for entry in ("INCLUDE_DIR:PATH={}/include", "SSL_LIBRARY:FILEPATH={}/lib/libssl.dylib",
                      "CRYPTO_LIBRARY:FILEPATH={}/lib/libcrypto.dylib"):
            self.assertIn(f"OPENSSL_{entry.format(prefix)}\n", cache)

    def test_compilers_from_target_toolchain(self):
        tools = self.root / "toolchain"
        tools.mkdir()
        for name, compiler in (("clang", CLANG), ("clang++", CLANGXX)):
            (tools / name).symlink_to(shutil.which(compiler))
        build, result = self.configure(
            "darwin-aarch64", "toolchain", f"-DCANGJIE_TARGET_SYSROOT={self.sysroots['darwin-aarch64']}",
            f"-DCANGJIE_TARGET_TOOLCHAIN={tools}", CC="", CXX="")
        self.assertEqual(result.returncode, 0, result.stdout)
        for cache in (build / "CMakeCache.txt", build / "third_party/pcre2-build/CMakeCache.txt"):
            self.assertRegex(cache.read_text(), rf"(?m)^CMAKE_C_COMPILER:[A-Z]+={tools}/clang$")

    def test_native_compile_commands(self):
        for build, sysroot, _, _, _, triple, *_ in self.each():
            entries = json.loads((build / "compile_commands.json").read_text())
            entries += json.loads((build / "third_party/pcre2-build/compile_commands.json").read_text())
            self.assertGreater(len(entries), 20)
            for entry in entries:
                expected = triple
                if "ios" in triple and entry["file"].endswith("ast_api.cpp"):
                    # libc++ requires iOS 12.
                    expected = triple.replace("ios11", "ios12")
                targets = [a for a in entry["command"].split() if a.startswith("--target=")]
                self.assertEqual(targets[-1], "--target=" + expected, entry["file"])
                self.assertIn(f"-isysroot {sysroot}", entry["command"])

    def test_native_link(self):
        objdump = llvm_objdump()
        self.assertIsNotNone(objdump, "llvm-objdump is required to inspect the linked image")
        for build, _, _, *_ in self.each():
            link = self.link(build, "stdFFI")[-1]
            self.assertIn("-fuse-ld=lld", link)
            self.assertIn("-install_name @rpath/libstdFFI.dylib", link)
            # Installing must not rewrite an image signed by ld64.lld.
            for script in build.rglob("cmake_install.cmake"):
                self.assertNotIn("install-name-tool", script.read_text(), script)
            header = subprocess.check_output(
                [objdump, "--macho", "--dylib-id", build / "third_party/pcre2/lib/libpcre2-8.dylib"], text=True)
            self.assertIn("@rpath/libpcre2-8.dylib", header)

    def test_cangjie_commands(self):
        for build, sysroot, _, _, _, _, cjc_triple, _, directory in self.each():
            steps = self.link(build, "std-core")
            self.assertTrue(any(f"--target={cjc_triple}" in s and "/std.core.a " in s for s in steps))
            link = next(s for s in steps if "/ld64.lld " in s)
            self.assertIn(f"-syslibroot {sysroot} ", link)
            self.assertIn("-install_name @rpath/libcangjie-std-core.dylib", link)
            self.assertIn(f"/lib/{directory}/libcangjie-std-core.dylib", link)


@unittest.skipUnless(platform.system() == "Linux", "requires a Linux host")
class SDKVersion(unittest.TestCase):
    """ReadDarwinSDKInfo without xcrun."""
    PLIST = '<plist version="1.0"><dict>\n\t<key>Version</key>\n\t<string>14.5</string>\n</dict></plist>\n'

    def read_sdk(self, name="Apple.sdk", link=None, **settings):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            sdk, log = root / name, root / "xcrun.log"
            sdk.mkdir()
            for extension, contents in settings.items():
                write(sdk / f"SDKSettings.{extension}", contents)
            if link:
                (root / link).symlink_to(sdk)
                sdk = root / link
            write(root / "bin/xcrun", f"#!/bin/sh\necho \"$@\" >> '{log}'\necho 99.0\n")
            (root / "bin/xcrun").chmod(0o755)
            write(root / "CMakeLists.txt", f"""cmake_minimum_required(VERSION 3.16.5)
project(sdk_fixture NONE)
include("{STDLIB}/cmake/modules/ReadDarwinSDKInfo.cmake")
""")
            result = subprocess.run(
                ["cmake", "-S", root, "-B", root / "build", f"-DCMAKE_OSX_SYSROOT={sdk}"],
                env={**os.environ, "PATH": str(root / "bin") + os.pathsep + os.environ["PATH"]},
                text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
            self.assertFalse(log.exists(), "xcrun was invoked")
            return result

    def test_sources(self):
        for expected, arguments in (
                ("15.2", {"json": '{"Version": "15.2"}', "plist": self.PLIST, "name": "MacOSX13.3.sdk"}),
                ("14.5", {"json": "{}", "plist": self.PLIST, "name": "MacOSX13.3.sdk"}),
                ("14.5", {"plist": self.PLIST}),
                ("13.3", {"json": "{}", "plist": "bplist00", "name": "MacOSX13.3.sdk"}),
                ("13.3", {"name": "MacOSX13.3.sdk", "link": "MacOSX.sdk"})):
            with self.subTest(expected=expected, arguments=arguments):
                result = self.read_sdk(**arguments)
                self.assertEqual(result.returncode, 0, result.stdout)
                self.assertIn(f"CANGJIE_MACOSX_SDK_VERSION: {expected}\n", result.stdout)

    def test_unknown_version(self):
        result = self.read_sdk()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("Cannot determine the macOS SDK version", " ".join(result.stdout.split()))


if __name__ == "__main__":
    unittest.main()
