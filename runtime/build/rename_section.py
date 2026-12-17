#!/usr/bin/env python3
# Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
# Unified section renamer for static runtime/cjthread archives and objects:
#   - elf:   rename .text and .text.* to a C-identifier section (cjrt_text / cjthread_text)
#            so ELF linkers synthesize __start_<sec> / __stop_<sec>.
#   - coff:  rename .text and .text$* to grouped COFF sections (.text_rt$m / .text_th$m)
#            while preserving .text_rt$* and .text_th$* sentinel sections.
#   - macho: rename __TEXT,__text to __TEXT,__cjrt_text via relocatable ld (-Wl,-r)
#            respecting caller-supplied target/sysroot/deployment flags.
#
# Pure Python ELF32/ELF64 and COFF/BigObj parsers avoid host objdump and Node.js.

from __future__ import annotations

import argparse
import json
import math
import os
import shutil
import struct
import subprocess
import sys
import tempfile

ELF_MAGIC = b"\x7fELF"
LLVM_BITCODE_MAGIC = b"BC\xc0\xde"
AR_MAGIC = b"!<arch>\n"
SHN_XINDEX = 0xFFFF
COFF_BIGOBJ_UUID = bytes(
    [0xC7, 0xA1, 0xBA, 0xD1, 0xEE, 0xBA, 0xA9, 0x4B, 0xAF, 0x20, 0xFA, 0xF6, 0x6A, 0xA4, 0xDC, 0xB8]
)
COFF_MACHINES = {0x014C, 0x8664, 0xAA64, 0x01C0, 0x01C4}


def _iter_ar_members(mv: memoryview, path: str):
    pos = len(AR_MAGIC)
    total = len(mv)
    while pos + 60 <= total:
        hdr = bytes(mv[pos : pos + 60])
        if hdr[58:60] != b"`\n":
            raise ValueError(f"malformed ar member header at offset {pos} in {path}")
        name = hdr[:16].decode("ascii", errors="replace").strip()
        size = int(hdr[48:58].strip())
        body_start = pos + 60
        body_end = body_start + size
        if body_end > total:
            raise ValueError(f"truncated ar member at offset {pos} in {path}")
        yield name, mv[body_start:body_end]
        pos = body_end + (size & 1)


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
        idx_off, idx_size, idx_link = 4, 5, 6
    elif ei_class == 1:  # ELF32
        e_shoff = struct.unpack_from(endian + "I", buf, 32)[0]
        e_shentsize, e_shnum, e_shstrndx = struct.unpack_from(endian + "HHH", buf, 46)
        sh_fmt = endian + "IIIIIIII"
        min_sh = 40
        idx_off, idx_size, idx_link = 4, 5, 6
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
        for _, member in _iter_ar_members(mv, path):
            if len(member) >= 4 and member[:4] == ELF_MAGIC:
                sections.extend(_parse_elf_section_names(member))
    elif mv[:4] == ELF_MAGIC:
        sections.extend(_parse_elf_section_names(mv))
    else:
        raise ValueError(f"input is neither an ar archive nor an ELF object: {path}")
    return sections


def _decode_coff_section_name(raw_name: bytes, strtab: bytes) -> str:
    nul = raw_name.find(b"\x00")
    short = raw_name if nul < 0 else raw_name[:nul]
    text = short.decode("utf-8", errors="surrogateescape")
    if text.startswith("/") and len(text) > 1 and text[1:].isdigit():
        offset = int(text[1:])
        if offset < len(strtab):
            end = strtab.find(b"\x00", offset)
            if end < 0:
                end = len(strtab)
            return strtab[offset:end].decode("utf-8", errors="surrogateescape")
    return text


def _parse_coff_sections(buf: memoryview) -> list[tuple[str, int, int]]:
    if len(buf) < 20:
        return []
    sig1, sig2 = struct.unpack_from("<HH", buf, 0)
    if sig1 == 0x0000 and sig2 == 0xFFFF:
        # ANON_OBJECT_HEADER_BIGOBJ
        if len(buf) < 56:
            return []
        version, machine = struct.unpack_from("<HH", buf, 4)
        if version < 2 or bytes(buf[12:28]) != COFF_BIGOBJ_UUID or machine not in COFF_MACHINES:
            return []
        num_sections, sym_off, num_syms = struct.unpack_from("<III", buf, 44)
        sec_off = 56
        sym_size = 20
    else:
        if sig1 not in COFF_MACHINES:
            return []
        num_sections = sig2
        sym_off, num_syms, opt_size = struct.unpack_from("<IIH", buf, 8)
        sec_off = 20 + opt_size
        sym_size = 18

    if num_sections == 0 or sec_off + num_sections * 40 > len(buf):
        return []

    strtab = b""
    if sym_off != 0:
        strtab_off = sym_off + num_syms * sym_size
        if strtab_off + 4 <= len(buf):
            strtab_size = struct.unpack_from("<I", buf, strtab_off)[0]
            strtab_end = min(len(buf), strtab_off + strtab_size)
            strtab = bytes(buf[strtab_off:strtab_end])

    sections: list[tuple[str, int, int]] = []
    for i in range(num_sections):
        off = sec_off + i * 40
        raw_name = bytes(buf[off : off + 8])
        raw_size = struct.unpack_from("<I", buf, off + 16)[0]
        characteristics = struct.unpack_from("<I", buf, off + 36)[0]
        align_code = (characteristics >> 20) & 0xF
        alignment = 1 << (align_code - 1) if align_code > 0 else 1
        name = _decode_coff_section_name(raw_name, strtab)
        sections.append((name, raw_size, alignment))
    return sections


def collect_coff_sections(path: str) -> list[tuple[str, int, int]]:
    with open(path, "rb") as f:
        data = f.read()
    mv = memoryview(data)
    sections: list[tuple[str, int, int]] = []
    if mv[: len(AR_MAGIC)] == AR_MAGIC:
        for name, member in _iter_ar_members(mv, path):
            if name in ("/", "//", "/SYM64/"):
                continue
            sections.extend(_parse_coff_sections(member))
    else:
        parsed = _parse_coff_sections(mv)
        if not parsed:
            raise ValueError(f"input is neither an ar archive nor a COFF object: {path}")
        sections.extend(parsed)
    return sections


def _elf_needs_rename(name: str) -> bool:
    return name == ".text" or name.startswith(".text.")


def _coff_is_grouped_runtime_text(name: str) -> bool:
    return name.startswith(".text_rt$") or name.startswith(".text_th$")


def _coff_needs_rename(name: str) -> bool:
    return name.startswith(".text") and not _coff_is_grouped_runtime_text(name)


def coff_renamed_name(name: str, prefix: str = ".text_rt$m") -> str:
    if not _coff_needs_rename(name):
        return name
    suffix = name[5:]
    if suffix.startswith("$"):
        return prefix + suffix
    return f"{prefix}${suffix}" if suffix else prefix


def _coff_signature(sections: list[tuple[str, int, int]]) -> list[tuple[str, int, int]]:
    sig: list[tuple[str, int, int]] = []
    for name, size, align in sections:
        aligned = int(math.ceil(size / align) * align) if align > 0 else size
        sig.append((name, aligned, align))
    sig.sort()
    return sig


def _quote_rsp(arg: str) -> str:
    return '"' + arg.replace("\\", "\\\\").replace('"', '\\"') + '"'


def _archive_member_name(raw_name: str, long_names: bytes | None) -> str:
    name = raw_name.strip()
    if name in ("/", "//", "/SYM64/"):
        return name
    if name.startswith("/") and name[1:].isdigit() and long_names is not None:
        offset = int(name[1:])
        if offset < len(long_names):
            end = long_names.find(b"\n", offset)
            if end < 0:
                end = long_names.find(b"\x00", offset)
            if end < 0:
                end = len(long_names)
            name = long_names[offset:end].decode("utf-8", errors="surrogateescape")
    if name.endswith("/"):
        name = name[:-1]
    return name


def _read_archive_members(path: str) -> list[tuple[str, bytes]]:
    with open(path, "rb") as f:
        data = f.read()
    mv = memoryview(data)
    if mv[: len(AR_MAGIC)] != AR_MAGIC:
        raise ValueError(f"input is not an ar archive: {path}")

    raw_members = list(_iter_ar_members(mv, path))
    long_names = None
    for raw_name, member in raw_members:
        if raw_name == "//":
            long_names = bytes(member)
            break
    members = []
    for raw_name, member in raw_members:
        name = _archive_member_name(raw_name, long_names)
        if name in ("/", "//", "/SYM64/"):
            continue
        members.append((name, bytes(member)))
    return members


def _find_archive_tool(objcopy: str) -> str:
    objcopy_path = os.path.abspath(objcopy)
    objcopy_name = os.path.basename(objcopy_path)
    sibling = os.path.join(os.path.dirname(objcopy_path), objcopy_name.replace("objcopy", "ar"))
    for candidate in (sibling, shutil.which("llvm-ar"), shutil.which("ar")):
        if candidate and os.path.isfile(candidate) and os.access(candidate, os.X_OK):
            return candidate
    raise RuntimeError(f"rename_section(elf): unable to find ar tool for {objcopy}")


def _run_objcopy_on_elf(objcopy: str, target_sec: str, source: str, output: str) -> None:
    names = sorted({n for n in collect_elf_sections(source) if _elf_needs_rename(n)})
    if not names:
        shutil.copyfile(source, output)
        return
    command = [objcopy, "-D"]
    for name in names:
        command.extend(("--rename-section", f"{name}={target_sec}"))
    command.extend((source, output))
    subprocess.check_call(command)


def _run_elf_archive(objcopy: str, target_sec: str, archive_abs: str) -> int:
    members = _read_archive_members(archive_abs)
    # llvm-objcopy rejects an archive as soon as it reaches an LLVM bitcode
    # member, even when the archive also contains ordinary ELF objects.
    elf_members = [
        (index, name, data)
        for index, (name, data) in enumerate(members)
        if data[:4] == ELF_MAGIC
    ]
    if not elf_members:
        return 0

    tmp_dir = tempfile.mkdtemp(prefix=".elf-text-rename-", dir=os.path.dirname(archive_abs))
    tmp_out = os.path.join(tmp_dir, os.path.basename(archive_abs))
    try:
        member_paths = []
        used_names: set[str] = set()
        elf_indices = {index for index, _, _ in elf_members}
        for index, (name, data) in enumerate(members):
            safe_name = os.path.basename(name) or f"member-{index}.o"
            if safe_name in used_names:
                stem, suffix = os.path.splitext(safe_name)
                safe_name = f"{stem}-{index}{suffix}"
            used_names.add(safe_name)
            source = os.path.join(tmp_dir, safe_name)
            output = os.path.join(tmp_dir, f"renamed-{index}-{safe_name}")
            with open(source, "wb") as f:
                f.write(data)
            if index in elf_indices:
                _run_objcopy_on_elf(objcopy, target_sec, source, output)
                os.replace(output, source)
            member_paths.append(source)

        ar = _find_archive_tool(objcopy)
        subprocess.check_call([ar, "rcsD", tmp_out, *member_paths])
        after = collect_elf_sections(tmp_out)
        remaining = [n for n in after if _elf_needs_rename(n)]
        if remaining:
            raise RuntimeError(
                f"rename_section(elf): unrenamed .text sections remain in {tmp_out}: {remaining[:5]}"
            )
        if target_sec not in after:
            raise RuntimeError(
                f"rename_section(elf): target section {target_sec} missing from {tmp_out}"
            )
        os.replace(tmp_out, archive_abs)
    finally:
        if os.path.isdir(tmp_dir):
            shutil.rmtree(tmp_dir)
    return 0


def run_elf(objcopy: str, target_sec: str, archive: str) -> int:
    archive_abs = os.path.abspath(archive)
    with open(archive_abs, "rb") as f:
        magic = f.read(8)
    if magic[:4] == LLVM_BITCODE_MAGIC:
        return 0
    if magic != AR_MAGIC and magic[:4] != ELF_MAGIC:
        raise ValueError(f"input is neither an ar archive, an ELF object, nor LLVM bitcode: {archive_abs}")

    before = collect_elf_sections(archive_abs)
    names = sorted({n for n in before if _elf_needs_rename(n)})
    if not names:
        return 0

    if magic == AR_MAGIC:
        members = _read_archive_members(archive_abs)
        if any(data[:4] != ELF_MAGIC for _, data in members):
            return _run_elf_archive(objcopy, target_sec, archive_abs)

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
        remaining = [n for n in after if _elf_needs_rename(n)]
        if remaining:
            raise RuntimeError(
                f"rename_section(elf): unrenamed .text sections remain in {tmp_out}: {remaining[:5]}"
            )
        if target_sec not in after:
            raise RuntimeError(
                f"rename_section(elf): target section {target_sec} missing from {tmp_out}"
            )
        os.replace(tmp_out, archive_abs)
    finally:
        for p in (rsp, tmp_out):
            if os.path.exists(p):
                os.unlink(p)
        if os.path.isdir(tmp_dir):
            os.rmdir(tmp_dir)
    return 0


def run_coff(objcopy: str, prefix: str, archive: str) -> int:
    archive_abs = os.path.abspath(archive)
    before = collect_coff_sections(archive_abs)
    if not before:
        raise RuntimeError(f"rename_section(coff): no COFF sections decoded in {archive_abs}")
    names = sorted({name for name, _, _ in before if _coff_needs_rename(name)})
    if not names:
        if not any(name.startswith(prefix) for name, _, _ in before):
            raise RuntimeError(f"rename_section(coff): archive has no runtime text ({prefix}): {archive_abs}")
        return 0

    tmp_dir = tempfile.mkdtemp(prefix=".coff-text-rename-", dir=os.path.dirname(archive_abs))
    tmp_out = os.path.join(tmp_dir, os.path.basename(archive_abs))
    rsp = os.path.join(tmp_dir, "objcopy.rsp")
    try:
        with open(rsp, "w", encoding="utf-8") as f:
            f.write("-D\n")
            for name in names:
                dst = coff_renamed_name(name, prefix)
                f.write(f"--rename-section {_quote_rsp(f'{name}={dst}')}\n")
            f.write(f"{_quote_rsp(archive_abs)}\n{_quote_rsp(tmp_out)}\n")
        subprocess.check_call([objcopy, f"@{rsp}"])
        after = collect_coff_sections(tmp_out)
        expected = _coff_signature([(coff_renamed_name(n, prefix), s, a) for n, s, a in before])
        if _coff_signature(after) != expected:
            raise RuntimeError(f"rename_section(coff): section rename/size verification failed: {tmp_out}")
        os.replace(tmp_out, archive_abs)
    finally:
        for p in (rsp, tmp_out):
            if os.path.exists(p):
                os.unlink(p)
        if os.path.isdir(tmp_dir):
            os.rmdir(tmp_dir)
    return 0


def build_macho_commands(
    compiler: str,
    objects: list[str],
    target: str = "",
    sysroot: str = "",
    min_version_flag: str = "",
    target_section: str = "__TEXT,__cjrt_text",
    excludes: list[str] | None = None,
) -> list[tuple[str, list[str]]]:
    skip_tokens = excludes if excludes is not None else ["C2NStub", "N2CStub"]
    flattened: list[str] = []
    for raw in objects:
        for item in raw.split(";"):
            item = item.strip()
            if item:
                flattened.append(item)

    resolved_sysroot = sysroot
    if not resolved_sysroot and sys.platform == "darwin":
        sdk_name = "macosx"
        if "ios" in target and "simulator" in target:
            sdk_name = "iphonesimulator"
        elif "ios" in target:
            sdk_name = "iphoneos"
        resolved_sysroot = subprocess.check_output(
            ["xcrun", "--sdk", sdk_name, "--show-sdk-path"], text=True
        ).strip()

    base_flags: list[str] = []
    if target:
        base_flags.extend(["-target", target])
    if min_version_flag:
        base_flags.append(min_version_flag)
    if resolved_sysroot:
        base_flags.extend(["-isysroot", resolved_sysroot])
    base_flags.append(f"-Wl,-r,-rename_section,__TEXT,__text,{target_section}")

    commands: list[tuple[str, list[str]]] = []
    for obj in flattened:
        base = os.path.basename(obj)
        if any(tok and tok in base for tok in skip_tokens):
            continue
        commands.append((obj, [compiler, *base_flags, obj]))
    return commands


def run_macho(args: argparse.Namespace) -> int:
    commands = build_macho_commands(
        compiler=args.compiler,
        objects=args.objects,
        target=args.target,
        sysroot=args.sysroot,
        min_version_flag=args.min_version_flag,
        target_section=args.target_section,
        excludes=args.exclude if args.exclude else ["C2NStub", "N2CStub"],
    )
    if args.dry_run:
        print(json.dumps([cmd + ["-o", obj] for obj, cmd in commands]))
        return 0

    for obj, cmd in commands:
        obj_abs = os.path.abspath(obj)
        fd, tmp_out = tempfile.mkstemp(prefix=".macho-rename-", suffix=".o", dir=os.path.dirname(obj_abs))
        os.close(fd)
        try:
            subprocess.check_call(cmd + ["-o", tmp_out])
            os.replace(tmp_out, obj_abs)
        finally:
            if os.path.exists(tmp_out):
                os.unlink(tmp_out)
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Unified ELF/COFF/Mach-O text section renamer")
    sub = parser.add_subparsers(dest="mode", required=True)

    p_elf = sub.add_parser("elf", help="Rename ELF .text/.text.* sections in archive/object")
    p_elf.add_argument("--objcopy", required=True)
    p_elf.add_argument("--target-section", required=True)
    p_elf.add_argument("archive")

    p_coff = sub.add_parser("coff", help="Rename COFF .text/.text$* sections while preserving sentinels")
    p_coff.add_argument("--objcopy", required=True)
    p_coff.add_argument("--prefix", default=".text_rt$m")
    p_coff.add_argument("archive")

    p_macho = sub.add_parser("macho", help="Rename Mach-O __TEXT,__text via relocatable ld (-Wl,-r)")
    p_macho.add_argument("--compiler", required=True)
    p_macho.add_argument("--target", default="")
    p_macho.add_argument("--sysroot", default="")
    p_macho.add_argument("--min-version-flag", default="")
    p_macho.add_argument("--target-section", default="__TEXT,__cjrt_text")
    p_macho.add_argument("--exclude", action="append", default=[])
    p_macho.add_argument("--dry-run", action="store_true")
    p_macho.add_argument("objects", nargs="*")

    parsed = parser.parse_args(argv)
    if parsed.mode == "elf":
        return run_elf(parsed.objcopy, parsed.target_section, parsed.archive)
    if parsed.mode == "coff":
        return run_coff(parsed.objcopy, parsed.prefix, parsed.archive)
    if parsed.mode == "macho":
        return run_macho(parsed)
    return 2


if __name__ == "__main__":
    sys.exit(main())
