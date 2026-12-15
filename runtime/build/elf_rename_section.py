#!/usr/bin/env python3
# Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
# Rename .text and .text.* sections in an ELF static archive to a valid C
# identifier section name (e.g. cjrt_text or cjthread_text) so ELF linkers
# synthesize __start_<sec> / __stop_<sec> natively without a custom linker script.

import os
import re
import subprocess
import sys
import tempfile


def main() -> int:
    if len(sys.argv) != 5:
        sys.stderr.write(
            "usage: elf_rename_section.py <objdump> <objcopy> <target_section> <archive>\n"
        )
        return 2
    objdump, objcopy, target_sec, archive = sys.argv[1:5]
    out = subprocess.check_output([objdump, "-h", archive], text=True)
    sec_re = re.compile(r"^\s*\d+\s+(\S+)\s+[0-9a-fA-F]+\s+")
    names = sorted(
        {
            m.group(1)
            for line in out.splitlines()
            if (m := sec_re.match(line))
            and (m.group(1) == ".text" or m.group(1).startswith(".text."))
        }
    )
    if not names:
        return 0

    archive_abs = os.path.abspath(archive)
    tmp_dir = tempfile.mkdtemp(prefix=".elf-text-rename-", dir=os.path.dirname(archive_abs))
    tmp_out = os.path.join(tmp_dir, os.path.basename(archive_abs))
    rsp = os.path.join(tmp_dir, "objcopy.rsp")
    try:
        with open(rsp, "w", encoding="utf-8") as f:
            f.write("-D\n")
            for name in names:
                f.write(f'--rename-section "{name}={target_sec}"\n')
            f.write(f'"{archive_abs}"\n"{tmp_out}"\n')
        subprocess.check_call([objcopy, f"@{rsp}"])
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
