#!/usr/bin/env python3
# Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
# Unit tests for unified runtime/build/rename_section.py:
#   - ELF multi-arch (x86_64, aarch64, arm32) without external objdump
#   - COFF sentinel preservation (.text_rt$a/$z, .text_th$a/$z) without Node.js or objdump
#   - Mach-O argument forwarding, semicolon expansion, and stub exclusion

import json
import os
import shutil
import subprocess
import sys
import tempfile

BUILD_DIR = os.path.dirname(os.path.abspath(__file__))
SCRIPT = os.path.join(BUILD_DIR, "rename_section.py")

sys.path.insert(0, BUILD_DIR)
import rename_section  # noqa: E402


def _find_tool(candidates: list[str]) -> str | None:
    for c in candidates:
        if not c:
            continue
        p = shutil.which(c)
        if p:
            return p
        if os.path.isfile(c) and os.access(c, os.X_OK):
            return c
    return None


def test_elf_multiarch(clang: str, ar: str, llvm_objcopy: str) -> None:
    targets = [
        ("x86_64-unknown-linux-gnu", "cjrt_text"),
        ("aarch64-unknown-linux-gnu", "cjrt_text"),
        ("arm-unknown-linux-gnueabihf", "cjthread_text"),
    ]
    src_asm = """
        .text
        .globl fn_plain
    fn_plain:
        .byte 0x00, 0x00, 0x00, 0x00

        .section .text.hot_helper,"ax",%progbits
        .globl fn_hot
    fn_hot:
        .byte 0x00, 0x00, 0x00, 0x00

        .section .text.unlikely.cold_helper,"ax",%progbits
        .globl fn_cold
    fn_cold:
        .byte 0x00, 0x00, 0x00, 0x00

        .section .rodata.keep_me,"a",%progbits
        .ascii "keep\\0"
    """
    with tempfile.TemporaryDirectory(prefix="test-elf-rename-") as td:
        asm_path = os.path.join(td, "sample.S")
        with open(asm_path, "w", encoding="utf-8") as f:
            f.write(src_asm)

        for triple, target_sec in targets:
            obj_path = os.path.join(td, f"{triple}.o")
            ar_path = os.path.join(td, f"lib{triple}.a")
            subprocess.check_call([clang, "-target", triple, "-c", asm_path, "-o", obj_path])
            subprocess.check_call([ar, "rcs", ar_path, obj_path])

            before = rename_section.collect_elf_sections(ar_path)
            assert ".text" in before, f"{triple}: missing .text before rename: {before}"
            assert ".text.hot_helper" in before, f"{triple}: missing .text.hot_helper"
            assert ".text.unlikely.cold_helper" in before, f"{triple}: missing .text.unlikely.cold_helper"
            assert ".rodata.keep_me" in before, f"{triple}: missing .rodata.keep_me"

            subprocess.check_call(
                [sys.executable, SCRIPT, "elf", "--objcopy", llvm_objcopy, "--target-section", target_sec, ar_path]
            )
            after = rename_section.collect_elf_sections(ar_path)
            assert not any(n == ".text" or n.startswith(".text.") for n in after), (
                f"{triple}: .text* leaked after rename: {after}"
            )
            assert after.count(target_sec) >= 3, (
                f"{triple}: expected >=3 {target_sec} sections, got {after}"
            )
            assert ".rodata.keep_me" in after, f"{triple}: .rodata.keep_me lost"

            # Idempotency check
            subprocess.check_call(
                [sys.executable, SCRIPT, "elf", "--objcopy", llvm_objcopy, "--target-section", target_sec, ar_path]
            )
            after2 = rename_section.collect_elf_sections(ar_path)
            assert after2 == after, f"{triple}: rename not idempotent"
            print(f"PASS elf_multiarch triple={triple} target_sec={target_sec} count={after.count(target_sec)}")


def test_elf_mixed_bitcode(clang: str, ar: str, llvm_objcopy: str) -> None:
    with tempfile.TemporaryDirectory(prefix="test-elf-mixed-") as td:
        bitcode_src = os.path.join(td, "bitcode.c")
        elf_src = os.path.join(td, "elf.S")
        bitcode_obj = os.path.join(td, "bitcode.o")
        elf_obj = os.path.join(td, "elf.o")
        archive = os.path.join(td, "libmixed.a")
        with open(bitcode_src, "w", encoding="utf-8") as f:
            f.write("void bitcode_function(void) {}\n")
        with open(elf_src, "w", encoding="utf-8") as f:
            f.write(".text\n.globl elf_function\nelf_function:\n    ret\n")

        subprocess.check_call(
            [clang, "-target", "x86_64-unknown-linux-gnu", "-flto", "-c", bitcode_src, "-o", bitcode_obj]
        )
        subprocess.check_call(
            [clang, "-target", "x86_64-unknown-linux-gnu", "-c", elf_src, "-o", elf_obj]
        )
        subprocess.check_call(
            [
                sys.executable,
                SCRIPT,
                "elf",
                "--objcopy",
                llvm_objcopy,
                "--target-section",
                "cjrt_text",
                bitcode_obj,
            ]
        )
        subprocess.check_call([ar, "rcs", archive, bitcode_obj, elf_obj])
        assert rename_section.collect_elf_sections(archive).count(".text") == 1

        subprocess.check_call(
            [
                sys.executable,
                SCRIPT,
                "elf",
                "--objcopy",
                llvm_objcopy,
                "--target-section",
                "cjrt_text",
                archive,
            ]
        )
        after = rename_section.collect_elf_sections(archive)
        assert ".text" not in after and "cjrt_text" in after, f"ELF member was not renamed: {after}"
        members = subprocess.check_output([ar, "t", archive], text=True).splitlines()
        assert members == ["bitcode.o", "elf.o"], f"archive members changed: {members}"

        subprocess.check_call(
            [
                sys.executable,
                SCRIPT,
                "elf",
                "--objcopy",
                llvm_objcopy,
                "--target-section",
                "cjrt_text",
                archive,
            ]
        )
        assert rename_section.collect_elf_sections(archive) == after
        print("PASS elf_mixed_bitcode preserved_bitcode_member=true")


def test_windows_coff_sentinels(clang: str, ar: str, coff_objcopy: str) -> None:
    coff_asm = """
        .text
        .globl fn_default
    fn_default:
        ret

        .section .text$foo,"xr"
        .globl fn_foo
    fn_foo:
        ret

        .section .text_rt$a,"xr"
        .globl g_cjrtTextStart
    g_cjrtTextStart:

        .section .text_rt$z,"xr"
        .globl g_cjrtTextEnd
    g_cjrtTextEnd:

        .section .text_th$a,"xr"
        .globl g_cjThreadTextStart
    g_cjThreadTextStart:

        .section .text_th$z,"xr"
        .globl g_cjThreadTextEnd
    g_cjThreadTextEnd:
    """
    with tempfile.TemporaryDirectory(prefix="test-win-rename-") as td:
        asm_path = os.path.join(td, "stack_mgr_mock.S")
        obj_path = os.path.join(td, "stack_mgr_mock.obj")
        ar_path = os.path.join(td, "libcangjie-runtime.a")
        with open(asm_path, "w", encoding="utf-8") as f:
            f.write(coff_asm)
        subprocess.check_call([clang, "-target", "x86_64-w64-mingw32", "-c", asm_path, "-o", obj_path])
        subprocess.check_call([ar, "rcs", ar_path, obj_path])

        before_names = [name for name, _, _ in rename_section.collect_coff_sections(ar_path)]
        assert ".text" in before_names and ".text$foo" in before_names, f"unexpected COFF before: {before_names}"

        subprocess.check_call(
            [sys.executable, SCRIPT, "coff", "--objcopy", coff_objcopy, "--prefix", ".text_rt$m", ar_path]
        )
        names = [name for name, _, _ in rename_section.collect_coff_sections(ar_path)]

        assert ".text_rt$m" in names, f"missing .text_rt$m in {names}"
        assert ".text_rt$m$foo" in names, f"missing .text_rt$m$foo in {names}"
        for sentinel in (".text_rt$a", ".text_rt$z", ".text_th$a", ".text_th$z"):
            assert sentinel in names, f"sentinel {sentinel} mangled or missing in {names}"
        assert ".text" not in names and ".text$foo" not in names, f"unrenamed .text left in {names}"
        assert not any(n.startswith(".text_rt$m$_rt$") or n.startswith(".text_rt$m$_th$") for n in names), (
            f"sentinels were mangled: {names}"
        )

        # Idempotency check
        subprocess.check_call(
            [sys.executable, SCRIPT, "coff", "--objcopy", coff_objcopy, "--prefix", ".text_rt$m", ar_path]
        )
        names2 = [name for name, _, _ in rename_section.collect_coff_sections(ar_path)]
        assert names2 == names, f"COFF rename not idempotent: {names2} vs {names}"
        print(f"PASS windows_coff_sentinels sections={names}")


def test_macho_command_generation() -> None:
    out = subprocess.check_output(
        [
            sys.executable,
            SCRIPT,
            "macho",
            "--dry-run",
            "--compiler",
            "/usr/bin/clang",
            "--target",
            "arm64-apple-ios15.0",
            "--sysroot",
            "/SDK/iPhoneOS.sdk",
            "--min-version-flag=-mios-version-min=15.0",
            "/tmp/a.o;/tmp/C2NStub.S.o;/tmp/b.o",
            "/tmp/N2CStub.S.o;/tmp/c.o",
        ],
        text=True,
    )
    cmds = json.loads(out)
    assert len(cmds) == 3, f"expected 3 objects after skipping C2NStub/N2CStub, got {cmds}"
    expected_objs = ["/tmp/a.o", "/tmp/b.o", "/tmp/c.o"]
    for obj, cmd in zip(expected_objs, cmds):
        assert cmd == [
            "/usr/bin/clang",
            "-target",
            "arm64-apple-ios15.0",
            "-mios-version-min=15.0",
            "-isysroot",
            "/SDK/iPhoneOS.sdk",
            "-Wl,-r,-rename_section,__TEXT,__text,__TEXT,__cjrt_text",
            obj,
            "-o",
            obj,
        ], f"unexpected macho command: {cmd}"
    print(f"PASS macho_command_generation count={len(cmds)}")


def main() -> int:
    clang = _find_tool(["clang"])
    ar = _find_tool(["llvm-ar", "ar"])
    llvm_objcopy = _find_tool(
        [
            os.environ.get("TEST_LLVM_OBJCOPY", ""),
            "llvm-objcopy",
            "llvm-objcopy-15",
            "llvm-objcopy-14",
        ]
    )
    coff_objcopy = _find_tool(["x86_64-w64-mingw32-objcopy", llvm_objcopy or ""])

    assert clang and ar and llvm_objcopy, (
        f"missing required ELF test tools: clang={clang} ar={ar} llvm_objcopy={llvm_objcopy}"
    )
    test_elf_multiarch(clang, ar, llvm_objcopy)
    test_elf_mixed_bitcode(clang, ar, llvm_objcopy)

    assert coff_objcopy, f"missing required COFF objcopy tool: {coff_objcopy}"
    test_windows_coff_sentinels(clang, ar, coff_objcopy)

    test_macho_command_generation()
    print("ALL_RENAME_SECTION_TESTS_PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
