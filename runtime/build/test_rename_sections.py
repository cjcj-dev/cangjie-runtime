#!/usr/bin/env python3
# Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
# Unit tests for elf_rename_section.py (multi-arch ELF32/ELF64 archives without
# external objdump) and windows_rename_section.mjs (preserving COFF .text_rt$a/$z
# and .text_th$a/$z sentinels while renaming .text and .text$*).

import os
import re
import shutil
import subprocess
import sys
import tempfile

BUILD_DIR = os.path.dirname(os.path.abspath(__file__))
ELF_SCRIPT = os.path.join(BUILD_DIR, "elf_rename_section.py")
WIN_SCRIPT = os.path.join(BUILD_DIR, "windows_rename_section.mjs")

sys.path.insert(0, BUILD_DIR)
import elf_rename_section  # noqa: E402


def _find_tool(candidates: list[str]) -> str | None:
    for c in candidates:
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

            before = elf_rename_section.collect_elf_sections(ar_path)
            assert ".text" in before, f"{triple}: missing .text before rename: {before}"
            assert ".text.hot_helper" in before, f"{triple}: missing .text.hot_helper"
            assert ".text.unlikely.cold_helper" in before, f"{triple}: missing .text.unlikely.cold_helper"
            assert ".rodata.keep_me" in before, f"{triple}: missing .rodata.keep_me"

            subprocess.check_call([sys.executable, ELF_SCRIPT, llvm_objcopy, target_sec, ar_path])
            after = elf_rename_section.collect_elf_sections(ar_path)
            assert not any(n == ".text" or n.startswith(".text.") for n in after), (
                f"{triple}: .text* leaked after rename: {after}"
            )
            assert after.count(target_sec) >= 3, (
                f"{triple}: expected >=3 {target_sec} sections, got {after}"
            )
            assert ".rodata.keep_me" in after, f"{triple}: .rodata.keep_me lost"

            # Verify idempotency when re-run on an already-renamed archive
            subprocess.check_call([sys.executable, ELF_SCRIPT, llvm_objcopy, target_sec, ar_path])
            after2 = elf_rename_section.collect_elf_sections(ar_path)
            assert after2 == after, f"{triple}: rename not idempotent"
            print(f"PASS elf_multiarch triple={triple} target_sec={target_sec} count={after.count(target_sec)}")


def test_windows_coff_sentinels(clang: str, ar: str, node: str, coff_objdump: str, coff_objcopy: str) -> None:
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

        # Verify all 4 sentinel symbols are external (global) in COFF symbol table
        nm_out = subprocess.check_output([coff_objdump, "-t", obj_path], text=True)
        for sym in ("g_cjrtTextStart", "g_cjrtTextEnd", "g_cjThreadTextStart", "g_cjThreadTextEnd"):
            assert sym in nm_out, f"missing sentinel symbol {sym} in COFF symbol table"
            sym_lines = [ln for ln in nm_out.splitlines() if sym in ln]
            assert any("External" in ln or " g " in ln or "(scl   2)" in ln for ln in sym_lines), (
                f"sentinel {sym} is not external/global: {sym_lines}"
            )

        subprocess.check_call([node, WIN_SCRIPT, coff_objdump, coff_objcopy, ar_path])
        hdr_out = subprocess.check_output([coff_objdump, "-h", ar_path], text=True)
        names = re.findall(r"^\s*\d+\s+(\S+)\s+[0-9a-fA-F]+\s+", hdr_out, re.MULTILINE)

        assert ".text_rt$m" in names, f"missing .text_rt$m in {names}"
        assert ".text_rt$m$foo" in names, f"missing .text_rt$m$foo in {names}"
        for sentinel in (".text_rt$a", ".text_rt$z", ".text_th$a", ".text_th$z"):
            assert sentinel in names, f"sentinel {sentinel} mangled or missing in {names}"
        assert ".text" not in names and ".text$foo" not in names, f"unrenamed .text left in {names}"
        assert not any(n.startswith(".text_rt$m$_rt$") or n.startswith(".text_rt$m$_th$") for n in names), (
            f"sentinels were mangled: {names}"
        )

        # Idempotency check
        subprocess.check_call([node, WIN_SCRIPT, coff_objdump, coff_objcopy, ar_path])
        print(f"PASS windows_coff_sentinels sections={names}")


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
    node = _find_tool(["node"])
    coff_objdump = _find_tool(["x86_64-w64-mingw32-objdump", "llvm-objdump", "llvm-objdump-14"])
    coff_objcopy = _find_tool(["x86_64-w64-mingw32-objcopy", llvm_objcopy or ""])

    assert clang and ar and llvm_objcopy, (
        f"missing required ELF test tools: clang={clang} ar={ar} llvm_objcopy={llvm_objcopy}"
    )
    test_elf_multiarch(clang, ar, llvm_objcopy)

    assert node and coff_objdump and coff_objcopy, (
        f"missing required COFF test tools: node={node} objdump={coff_objdump} objcopy={coff_objcopy}"
    )
    test_windows_coff_sentinels(clang, ar, node, coff_objdump, coff_objcopy)
    print("ALL_RENAME_SECTION_TESTS_PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
