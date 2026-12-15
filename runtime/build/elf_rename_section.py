#!/usr/bin/env python3
# Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
# Rename .text and .text.* sections in an ELF static archive (or relocatable
# object) to a valid C identifier section name (e.g. cjrt_text or cjthread_text)
# so ELF linkers synthesize __start_<sec> / __stop_<sec> natively without a
# custom linker script.
#
# Parses ELF32/ELF64 section headers directly in Python so multi-arch cross
# builds (x86_64, aarch64, arm32, etc.) do not depend on a host objdump binary.

import os
import struct
import subprocess
import sys
import tempfile

ELF_MAGIC = b"\x7fELF"
AR_MAGIC = b"!<arch>\n"
SHN_XINDEX = 0xFFFF


def _parse_elf_section_names(buf: memoryview) -> list[str]:
    if len(buf) < 52 or buf[:4] != ELF_MAGIC:
        return []
    ei_class = buf[4]
    ei_data = buf[5]
    if ei_data == 1:
        endian = "<"
    elif ei_data == 2:
        endian = ">"
    else:
        raise ValueError(f"unsupported ELF endianness: {ei_data}")

    if ei_class == 2:  # ELF64
        if len(buf) < 64:
            raise ValueError("truncated ELF64 header")
        e_shoff = struct.unpack_from(endian + "Q", buf, 40)[0]
        e_shentsize, e_shnum, e_shstrndx = struct.unpack_from(endian + "HHH", buf, 58)
        sh_fmt = endian + "IIQQQQII"
        min_sh = 64
        idx_name, idx_off, idx_size, idx_link = 0, 4, 5, 6
    elif ei_class == 1:  # ELF32
        e_shoff = struct.unpack_from(endian + "I", buf, 32)[0]
        e_shentsize, e_shnum, e_shstrndx = struct.unpack_from(endian + "HHH", buf, 46)
        sh_fmt = endian + "IIIIIIII"
        min_sh = 40
        idx_name, idx_off, idx_size, idx_link = 0, 4, 5, 6
    else:
        raise ValueError(f"unsupported ELF class: {ei_class}")

    if e_shoff == 0 or e_shentsize < min_sh:
        return []
    if e_shoff + e_shentsize > len(buf):
        raise ValueError("ELF section header table out of bounds")

    sh0 = struct.unpack_from(sh_fmt, buf, e_shoff)
    shnum = sh0[idx_size] if e_shnum == 0 else e_shnum
    shstrndx = sh0[idx_link] if e_shstrndx == SHN_XINDEX else e_shstrndx
    if shnum == 0 or shstrndx >= shnum:
        return []
    if e_shoff + shnum * e_shentsize > len(buf):
        raise ValueError("ELF section headers exceed object bounds")

    shstr_hdr = struct.unpack_from(sh_fmt, buf, e_shoff + shstrndx * e_shentsize)
    str_off, str_size = shstr_hdr[idx_off], shstr_hdr[idx_size]
    if str_off + str_size > len(buf):
        raise ValueError("ELF .shstrtab out of bounds")
    shstrtab = bytes(buf[str_off : str_off + str_size])

    names: list[str] = []
    for i in range(shnum):
        sh_name = struct.unpack_from(endian + "I", buf, e_shoff + i * e_shentsize)[0]
        if sh_name >= len(shstrtab):
            continue
        end = shstrtab.find(b"\x00", sh_name)
        if end < 0:
            end = len(shstrtab)
        names.append(shstrtab[sh_name:end].decode("utf-8", errors="surrogateescape"))
    return names


def collect_elf_sections(path: str) -> list[str]:
    with open(path, "rb") as f:
        data = f.read()
    mv = memoryview(data)
    sections: list[str] = []
    if mv[: len(AR_MAGIC)] == AR_MAGIC:
        pos = len(AR_MAGIC)
        total = len(mv)
        while pos + 60 <= total:
            hdr = bytes(mv[pos : pos + 60])
            if hdr[58:60] != b"`\n":
                raise ValueError(f"malformed ar member header at offset {pos} in {path}")
            size = int(hdr[48:58].strip())
            body_start = pos + 60
            body_end = body_start + size
            if body_end > total:
                raise ValueError(f"truncated ar member at offset {pos} in {path}")
            member = mv[body_start:body_end]
            if len(member) >= 4 and member[:4] == ELF_MAGIC:
                sections.extend(_parse_elf_section_names(member))
            pos = body_end + (size & 1)
    elif mv[:4] == ELF_MAGIC:
        sections.extend(_parse_elf_section_names(mv))
    else:
        raise ValueError(f"input is neither an ar archive nor an ELF object: {path}")
    return sections


def _needs_rename(name: str) -> bool:
    return name == ".text" or name.startswith(".text.")


def _quote_rsp(arg: str) -> str:
    return '"' + arg.replace("\\", "\\\\").replace('"', '\\"') + '"'


def main(argv: list[str] | None = None) -> int:
    args = sys.argv[1:] if argv is None else argv
    if len(args) == 3:
        objcopy, target_sec, archive = args
    elif len(args) == 4:
        # Backward-compatible 4-arg form (<ignored_objdump> <objcopy> <target_section> <archive>).
        _, objcopy, target_sec, archive = args
    else:
        sys.stderr.write(
            "usage: elf_rename_section.py <objcopy> <target_section> <archive>\n"
        )
        return 2

    archive_abs = os.path.abspath(archive)
    before = collect_elf_sections(archive_abs)
    names = sorted({n for n in before if _needs_rename(n)})
    if not names:
        return 0

    tmp_dir = tempfile.mkdtemp(prefix=".elf-text-rename-", dir=os.path.dirname(archive_abs))
    tmp_out = os.path.join(tmp_dir, os.path.basename(archive_abs))
    rsp = os.path.join(tmp_dir, "objcopy.rsp")
    try:
        with open(rsp, "w", encoding="utf-8") as f:
            f.write("-D\n")
            for name in names:
                f.write(f"--rename-section {_quote_rsp(f'{name}={target_sec}')}\n")
            f.write(f"{_quote_rsp(archive_abs)}\n{_quote_rsp(tmp_out)}\n")
        subprocess.check_call([objcopy, f"@{rsp}"])
        after = collect_elf_sections(tmp_out)
        remaining = [n for n in after if _needs_rename(n)]
        if remaining:
            raise RuntimeError(
                f"elf_rename_section: unrenamed .text sections remain in {tmp_out}: {remaining[:5]}"
            )
        if target_sec not in after:
            raise RuntimeError(
                f"elf_rename_section: target section {target_sec} missing from {tmp_out}"
            )
        os.replace(tmp_out, archive_abs)
    finally:
        for p in (rsp, tmp_out):
            if os.path.exists(p):
                os.unlink(p)
        if os.path.isdir(tmp_dir):
            os.rmdir(tmp_dir)
    return 0


if __name__ == "__main__":
    sys.exit(main())
