#!/usr/bin/env python3
"""Observe physical commits through strace; no runtime counters or interposition.

Use the same product-linked cj_gc_unit ELF and replace only LD_LIBRARY_PATH.
Supports both the legacy memfd backing arm (cjHeapBacking=memfd: fallocate gate)
and the default Linux AnonTHP arm (fallocate=0 + MADV_HUGEPAGE gate).
ZGC anchors: zPageAllocator.cpp:952-994 (prime), :690-697 (cache return).
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import time


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def run_arm(args, arm_name, extra_env, expect_anon_thp, force_nohuge=False):
    arm_dir = args.out / arm_name
    arm_dir.mkdir(parents=True, exist_ok=True)
    artifacts = [args.elf, args.lib / "libcangjie-runtime.so", args.lib / "libboundscheck.so"]
    identity = {str(p.resolve()): sha256(p) for p in artifacts}
    env = dict(os.environ, LD_LIBRARY_PATH=str(args.lib.resolve()))
    env.pop("cjHeapBacking", None)
    env.pop("cjUseTransparentHugePages", None)
    env.update(extra_env)
    trace = arm_dir / "syscalls.log"
    log = arm_dir / "run.log"
    before = subprocess.check_output(["uptime"], text=True).strip()
    start = time.monotonic()
    trace_expr = "trace=fallocate,madvise,mmap,mprotect,write" if expect_anon_thp else "trace=fallocate,write"
    with log.open("w") as output:
        run = subprocess.run([
            "strace", "-f", "-s", "512", "-e", trace_expr,
            "-o", str(trace), str(args.elf.resolve()),
            "--gtest_filter=PrimeCache.RepeatedPagesReuseCommittedCapacity",
        ], env=env, stdout=output, stderr=subprocess.STDOUT, timeout=60)
    after = subprocess.check_output(["uptime"], text=True).strip()
    falloc_counts = [0, 0, 0, 0]
    hugepage_counts = [0, 0, 0, 0]
    nohugepage_counts = [0, 0, 0, 0]
    # Anonymous commit must be mprotect(PROT_NONE->RW) of the existing reservation:
    # a RW MAP_FIXED anonymous mmap (the pre-R4 commit) unmaps the VMA first.
    # map()/unmap() PROT_NONE placeholders are not commits and are not counted.
    map_fixed_rw_counts = [0, 0, 0, 0]
    mprotect_rw_counts = [0, 0, 0, 0]
    dontneed_counts = [0, 0, 0, 0]
    began, ended = [], []
    active = None
    for line in trace.read_text().splitlines():
        marker = re.search(r'write\(1, "PrimeCache begin round=(\d+)', line)
        if marker:
            active = int(marker[1])
            began.append(active)
        marker = re.search(r'write\(1, "PrimeCache round=(\d+)', line)
        if marker:
            ended.append(int(marker[1]))
            active = None
        # mode=0 allocates backing. FALLOC_FL_PUNCH_HOLE is uncommit.
        if active is not None and re.search(r'fallocate\(\d+, 0, .*\)\s+= 0$', line):
            falloc_counts[active] += 1
        if active is not None and re.search(r'madvise\(.*MADV_HUGEPAGE\)\s+= 0$', line):
            hugepage_counts[active] += 1
        if active is not None and re.search(r'madvise\(.*MADV_NOHUGEPAGE\)\s+= 0$', line):
            nohugepage_counts[active] += 1
        if active is not None and re.search(r'mmap\(0x[0-9a-f]+, \d+, PROT_READ\|PROT_WRITE, '
                                            r'[A-Z_|]*MAP_FIXED[A-Z_|]*, -1, 0\)', line) \
                and "MAP_ANONYMOUS" in line:
            map_fixed_rw_counts[active] += 1
        if active is not None and re.search(r'mprotect\(0x[0-9a-f]+, (\d+), PROT_READ\|PROT_WRITE\)\s+= 0$', line):
            if int(re.search(r'mprotect\(0x[0-9a-f]+, (\d+)', line)[1]) % (2 * 1024 * 1024) == 0:
                mprotect_rw_counts[active] += 1
        if active is not None and re.search(r'madvise\(.*MADV_DONTNEED\)\s+= 0$', line):
            dontneed_counts[active] += 1
    qualified = run.returncode == 0 and began == list(range(4)) and ended == list(range(4))
    # 32 small pages, four granules primed. First round is the positive
    # control: cold pages really commit. Every later round must reuse them.
    first = 32 if args.cold_baseline else 28
    if expect_anon_thp:
        # Every anonymous commit issues exactly one THP policy madvise: HUGEPAGE
        # for large heaps, NOHUGEPAGE for small heaps / cjUseTransparentHugePages=0.
        expected_falloc = [0, 0, 0, 0]
        expected_policy = [first, 0, 0, 0]
        policy_counts = [h + n for h, n in zip(hugepage_counts, nohugepage_counts)]
        passed = qualified and falloc_counts == expected_falloc and policy_counts == expected_policy
        if force_nohuge:
            passed = passed and hugepage_counts == [0, 0, 0, 0] and nohugepage_counts == expected_policy
        # Zero VMA-replacing commits; one VMA-preserving mprotect per commit (positive control).
        passed = passed and map_fixed_rw_counts == [0, 0, 0, 0] and mprotect_rw_counts == expected_policy
        result = dict(arm=arm_name, rc=run.returncode, qualified=qualified,
                      fallocate_counts=falloc_counts, expected_fallocate=expected_falloc,
                      madv_hugepage_counts=hugepage_counts, madv_nohugepage_counts=nohugepage_counts,
                      expected_madv_policy=expected_policy, force_nohuge=force_nohuge,
                      map_fixed_rw_counts=map_fixed_rw_counts, mprotect_rw_counts=mprotect_rw_counts,
                      madv_dontneed_counts=dontneed_counts,
                      passed=passed, identity=identity,
                      cpu_affinity=sorted(os.sched_getaffinity(0)),
                      uptime_before=before, uptime_after=after,
                      wall=time.monotonic() - start, began=began, ended=ended)
    else:
        expected_falloc = [first, 0, 0, 0]
        passed = qualified and falloc_counts == expected_falloc
        result = dict(arm=arm_name, rc=run.returncode, qualified=qualified,
                      counts=falloc_counts, expected=expected_falloc,
                      passed=passed, identity=identity,
                      cpu_affinity=sorted(os.sched_getaffinity(0)),
                      uptime_before=before, uptime_after=after,
                      wall=time.monotonic() - start, began=began, ended=ended)
    (arm_dir / "result.json").write_text(json.dumps(result, indent=2) + "\n")
    return result


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--elf", type=Path, required=True)
    parser.add_argument("--lib", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--cold-baseline", action="store_true")
    parser.add_argument("--backing", choices=["both", "memfd", "anon"], default="both")
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    arms = {}
    if args.backing in ("both", "memfd"):
        arms["memfd"] = run_arm(args, "memfd", {"cjHeapBacking": "memfd"}, expect_anon_thp=False)
    if args.backing in ("both", "anon"):
        arms["anon_thp"] = run_arm(args, "anon_thp", {}, expect_anon_thp=True)
        arms["anon_nothp"] = run_arm(args, "anon_nothp", {"cjUseTransparentHugePages": "0"},
                                     expect_anon_thp=True, force_nohuge=True)
    passed = all(r["passed"] for r in arms.values())
    summary = dict(passed=passed, backing=args.backing, arms=arms)
    (args.out / "result.json").write_text(json.dumps(summary, indent=2) + "\n")
    print("PRIME_COMMIT_TARGET " + json.dumps(summary, sort_keys=True))
    return 0 if passed else 1


if __name__ == "__main__":
    raise SystemExit(main())
