#!/usr/bin/env bash
# Linux x86-64; pass lib/x86_64_Release from the testable C++ runtime build.
set -euo pipefail
tests=$(cd "$(dirname "$0")" && pwd)
rt=$tests/../../../runtime
lib=$(cd "${1:?expected testable runtime library directory}" && pwd)
cj=$rt/src/CJThread/src
np=$cj/runtime/netpoll
work=$(mktemp -d "${TMPDIR:-/tmp}/upstream_native.XXXXXX")
trap 'rm -rf "$work"' EXIT
cd "$work"
flags=(-std=gnu++17 -I"$rt/src" -I"$rt/include" -I"$rt/src/Heap/z/os/linux")
clang++ "${flags[@]}" -DCANGJIE -DMRT_HARDWARE_PLATFORM=MRT_X86 -DMRT_LINUX -DVOS_WORDSIZE=64 \
    -I"$rt/src/Base/securec" -I"$np/include/inner" -I"$np/include/linux/inner" -I"$np/src" \
    -I"$cj/base/log/include" -I"$cj/base/mid/include" -ffunction-sections -fdata-sections \
    -Wl,--gc-sections "$tests/netpoll.cpp" -o netpoll
./netpoll
clang++ "${flags[@]}" -fno-rtti -DMRT_GC_UNIT_TESTS=1 -DMRT_TESTABLE_INTERNALS=1 \
    -DMRT_PRODUCT_TESTABLE_INTERNALS=1 -I"$rt/src/Heap" -I"$rt/src/Base" \
    -I"$cj/runtime/schedule/include" -I"$lib/../../include" "$tests/runtime.cpp" \
    -L"$lib" -lcangjie-runtime -o native
LD_LIBRARY_PATH="$lib:${LD_LIBRARY_PATH:-}" ./native >sampling.log 2>&1
grep 'Current Value: 2147483647' sampling.log
