#!/usr/bin/env python3
"""Regression tests for Windows macro/DLL loading, Winsock init, and WinModuleManager.

Verifies:
1. SockWinInit is never registered as a CRT/DllMain __attribute__((constructor)),
   uses InitOnceExecuteOnce for thread-safe lazy initialization, and is called
   before Winsock use in SockCreate and std.net/dns.cj resolveDomain.
   When a Windows-targeting clang++ and MinGW sysroot are available, also
   compiles sock.cpp to a PE/COFF object and checks .ctors via objdump.
2. LoaderManager::CommitReadyNativeImages(bool commitMainExecutable) commits all
   individually confirmed READY CJ DLLs (including transitive LoadLibraryA deps)
   while gating main-executable PENDING->READY promotion on commitMainExecutable,
   and CommitNativeImageForHandle calls CommitReadyNativeImages(false).
3. WinModuleManager synchronizes winModules with winModulesMutex across
   GetWinModuleByPc, GetWinModuleByName, ReadModuleInfo, and Fini, checks
   GetModuleInformation return status, and frees duplicate WinModule on race.
"""

from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

REPO_ROOT = Path(__file__).resolve().parents[2]
RUNTIME_ROOT = REPO_ROOT / "runtime"
SOCK_CPP = RUNTIME_ROOT / "src/CJThread/src/aio/sock/src/sock.cpp"
SOCK_IMPL_H = RUNTIME_ROOT / "src/CJThread/src/aio/sock/include/inner/sock_impl.h"
DNS_CJ = REPO_ROOT / "stdlib/libs/std/net/dns.cj"
LOADER_H = RUNTIME_ROOT / "src/LoaderManager.h"
LOADER_CPP = RUNTIME_ROOT / "src/LoaderManager.cpp"
WINMOD_H = RUNTIME_ROOT / "src/os/Windows/WinModuleManager.h"
WINMOD_CPP = RUNTIME_ROOT / "src/os/Windows/WinModuleManager.cpp"


def _extract_function_body(text: str, signature_regex: str) -> str:
    m = re.search(signature_regex, text, re.MULTILINE)
    if not m:
        raise AssertionError(f"Function not found: {signature_regex}")
    brace_start = text.find("{", m.end() - 1)
    if brace_start < 0:
        raise AssertionError(f"Opening brace not found for: {signature_regex}")
    depth = 0
    for idx in range(brace_start, len(text)):
        ch = text[idx]
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                return text[brace_start : idx + 1]
    raise AssertionError(f"Unbalanced braces for: {signature_regex}")


class WindowsLoaderAndWinsockTest(unittest.TestCase):
    def test_sock_win_init_not_constructor_and_lazily_invoked(self):
        sock_src = SOCK_CPP.read_text(encoding="utf-8")
        sock_h = SOCK_IMPL_H.read_text(encoding="utf-8")
        dns_src = DNS_CJ.read_text(encoding="utf-8")

        # Must never run Winsock startup under Windows LdrpLoaderLock in DllMain.
        self.assertIsNone(
            re.search(r"__attribute__\s*\(\s*\(\s*constructor\s*\)\s*\)\s*void\s+SockWinInit", sock_src),
            "SockWinInit must not carry __attribute__((constructor))",
        )
        self.assertIn("void SockWinInit(void);", sock_h)

        init_body = _extract_function_body(sock_src, r"\bvoid\s+SockWinInit\s*\(\s*void\s*\)")
        self.assertIn("InitOnceExecuteOnce", init_body)
        self.assertIn("SockWinInitOnceCallback", init_body)

        create_body = _extract_function_body(sock_src, r"\blong\s+long\s+SockCreate\s*\([^)]*\)")
        self.assertIn("SockWinInit();", create_body)

        # std.net DNS resolution can run before SockCreate on Windows.
        self.assertIn('foreign func CJ_SockWinInit(): Unit', dns_src)
        resolve_body = _extract_function_body(dns_src, r"\bfunc\s+resolveDomain\s*\([^)]*\)")
        init_pos = resolve_body.find("ensureWinsockInitialized()")
        gai_pos = resolve_body.find("getaddrinfo(")
        self.assertGreater(init_pos, 0, "resolveDomain must call ensureWinsockInitialized()")
        self.assertGreater(gai_pos, init_pos, "ensureWinsockInitialized() must precede getaddrinfo()")

    def test_loader_manager_commits_transitive_ready_dlls(self):
        loader_h = LOADER_H.read_text(encoding="utf-8")
        loader_cpp = LOADER_CPP.read_text(encoding="utf-8")

        self.assertIn("void CommitReadyNativeImages(bool commitMainExecutable = true);", loader_h)
        self.assertNotIn("CommitReadyNativeImages(void* onlyHandle", loader_h)

        commit_body = _extract_function_body(
            loader_cpp, r"\bvoid\s+LoaderManager::CommitReadyNativeImages\s*\([^)]*\)"
        )
        self.assertNotIn("onlyHandle", commit_body)
        self.assertIn("commitMainExecutable", commit_body)
        self.assertRegex(commit_body, r"if\s*\(\s*record->state\s*==\s*NativeImageState::READY\s*\)")

        handle_body = _extract_function_body(
            loader_cpp, r"\bbool\s+LoaderManager::CommitNativeImageForHandle\s*\([^)]*\)"
        )
        self.assertIn("CommitReadyNativeImages(false);", handle_body)
        self.assertIn("record->state == NativeImageState::PUBLISHED", handle_body)

    def test_win_module_manager_synchronization_and_dedup(self):
        hdr = WINMOD_H.read_text(encoding="utf-8")
        src = WINMOD_CPP.read_text(encoding="utf-8")

        self.assertIn("#include <mutex>", hdr)
        self.assertIn("mutable std::mutex winModulesMutex;", hdr)

        for sig in [
            r"\bWinModuleManager::GetWinModuleByPc\s*\([^)]*\)\s*const",
            r"\bWinModuleManager::GetWinModuleByName\s*\([^)]*\)\s*const",
            r"\bWinModuleManager::Fini\s*\(\s*\)\s*const",
        ]:
            body = _extract_function_body(src, sig)
            self.assertIn("std::lock_guard<std::mutex>", body)
            self.assertIn("winModulesMutex", body)

        read_body = _extract_function_body(src, r"\bWinModuleManager::ReadModuleInfo\s*\([^)]*\)")
        self.assertIn("winModulesMutex", read_body)
        self.assertIn("if (!GetModuleInformation(", read_body)
        self.assertIn("if (!winModules.emplace(winModule).second)", read_body)
        self.assertIn("delete winModule;", read_body)

    def test_sock_cpp_mingw_object_has_no_sock_win_init_ctor(self):
        clang = shutil.which("clang++-15") or shutil.which("clang++")
        objdump = shutil.which("x86_64-w64-mingw32-objdump")
        nm = shutil.which("x86_64-w64-mingw32-nm")
        mingw_inc = Path("/usr/x86_64-w64-mingw32/include")
        mingw_cxx = Path("/usr/lib/gcc/x86_64-w64-mingw32/10-posix/include/c++")
        if not (clang and objdump and nm and mingw_inc.is_dir() and mingw_cxx.is_dir()):
            self.skipTest("Windows cross-compile toolchain (clang++ + mingw-w64-posix) not installed")

        cjthread_src = RUNTIME_ROOT / "src/CJThread/src"
        inc_flags = []
        for d in cjthread_src.rglob("*"):
            if not d.is_dir():
                continue
            if d.name not in ("include", "inner", "x86_64"):
                continue
            if any(part in ("linux", "macos", "ios", "arm", "arm32", "arm64") for part in d.parts):
                continue
            inc_flags.append(f"-I{d}")

        with tempfile.TemporaryDirectory(prefix="sock_win_ctor_") as td:
            stub_inc = Path(td) / "stub_inc"
            stub_inc.mkdir()
            (stub_inc / "afunix.h").write_text("", encoding="utf-8")
            obj = Path(td) / "sock_win.o"
            cmd = [
                clang,
                "-target", "x86_64-w64-mingw32",
                "-std=gnu++17",
                "-fno-exceptions",
                "-fno-rtti",
                "-D_WIN64",
                "-D_WIN32_WINNT=0x0600",
                "-DMRT_WINDOWS",
                "-DNOMINMAX",
                "-DMRT_USE_CJTHREAD_RENAME",
                "-Wno-inconsistent-dllimport",
                "-isystem", str(mingw_cxx),
                "-isystem", str(mingw_cxx / "x86_64-w64-mingw32"),
                "-isystem", str(mingw_inc),
                f"-I{RUNTIME_ROOT / 'third_party/third_party_bounds_checking_function/include'}",
                f"-I{RUNTIME_ROOT / 'include'}",
                f"-I{RUNTIME_ROOT / 'src'}",
                f"-I{RUNTIME_ROOT / 'src/os/Windows'}",
                *inc_flags,
                f"-I{stub_inc}",
                "-c", str(SOCK_CPP),
                "-o", str(obj),
            ]
            res = subprocess.run(cmd, capture_output=True, text=True)
            self.assertEqual(res.returncode, 0, f"compile failed:\n{res.stderr}")

            nm_out = subprocess.check_output([nm, str(obj)], text=True)
            self.assertRegex(nm_out, r"\bT\s+CJ_SockWinInit\b")
            self.assertIn("InitOnceExecuteOnce", nm_out)

            ctors_out = subprocess.check_output([objdump, "-dr", "-j", ".ctors", str(obj)], text=True)
            self.assertNotIn("SockWinInit", ctors_out, "CJ_SockWinInit must not appear in PE .ctors")


if __name__ == "__main__":
    unittest.main()
