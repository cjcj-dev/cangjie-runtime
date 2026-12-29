#!/usr/bin/env python3
# Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
# Licensed under Apache-2.0 with Runtime Library Exception.

"""Compare two -O2 --static-std builds of reflect_concurrent_bench.cj.

Run with the same runtime and CPU affinity for both binaries, for example

    taskset -c 0-31:2 python3 reflect_concurrent_bench.py before after --csv runs.csv

The reported ns/op is wall time divided by total operations across workers.
Each family runs in a fresh process. The Cangjie driver warms up each worker
and synchronizes the start of the timed loop.
"""

import argparse
import csv
import statistics
import subprocess
from pathlib import Path


GROUPS = ("reflect", "map1", "map16", "pool", "locks", "queue")


def measure(binary, group):
    output = subprocess.check_output([binary, group], text=True, timeout=90)
    results = {}
    for line in output.splitlines():
        name, workers, count, elapsed, checksum = line.split()
        key = (name, int(workers))
        if key in results:
            raise ValueError(f"Duplicate result for {key}")
        results[key] = (int(count), int(elapsed), int(checksum))
    if not results:
        raise ValueError(f"No results from {binary} for {group}")
    return results


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("before", type=Path)
    parser.add_argument("after", type=Path)
    parser.add_argument("--pairs", type=int, default=16)
    parser.add_argument("--csv", type=Path, required=True)
    args = parser.parse_args()
    if args.pairs < 5:
        parser.error("Use at least five pairs")
    binaries = [args.before.resolve(), args.after.resolve()]
    samples = {}
    with args.csv.open("x", newline="") as output:
        writer = csv.writer(output)
        writer.writerow(["pair", "variant", "group", "name", "threads", "operations", "ns", "checksum"])
        for pair in range(args.pairs):
            for group in GROUPS:
                runs = {}
                for variant in ((0, 1) if pair % 2 == 0 else (1, 0)):
                    runs[variant] = measure(binaries[variant], group)
                    for key, data in runs[variant].items():
                        writer.writerow([pair + 1, "AB"[variant], group, *key, *data])
                if runs[0].keys() != runs[1].keys():
                    raise ValueError(f"Different workloads in {group}")
                for key, (count, before, checksum) in runs[0].items():
                    other_count, after, other_checksum = runs[1][key]
                    if count != other_count or checksum != other_checksum:
                        raise ValueError(f"Different results for {key} in pair {pair + 1}")
                    samples.setdefault(key, []).append((before / count, after / count))
            output.flush()

    print("case workers before_ns after_ns change wins")
    for (name, workers), pairs in samples.items():
        before, after = map(statistics.median, zip(*pairs))
        wins = sum(a > b for a, b in pairs)
        print(f"{name} {workers} {before:.3f} {after:.3f} {after / before - 1:+.1%} {wins}/{len(pairs)}")


if __name__ == "__main__":
    main()
