#!/usr/bin/env bash
# Copyright (c) Huawei Technologies Co., Ltd. 2027. All rights reserved.
# Licensed under Apache-2.0 with Runtime Library Exception.

# Run with CANGJIE_HOME pointing to a Linux x86-64 Cangjie SDK.
set -euo pipefail
tests=$(cd "$(dirname "$0")" && pwd)
src=$(cd "$tests/../../libs/std" && pwd)
sdk=${CANGJIE_HOME:?Set CANGJIE_HOME to the SDK root}
target=linux_x86_64_cjnative
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
export TMPDIR=$work CJCJ_LANG=en
export LD_LIBRARY_PATH="$sdk/runtime/lib/$target:$sdk/runtime/lib/$target/pcre2:$sdk/lib/$target:$sdk/tools/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"

# Compile the checkout in each test package to reach the internal heap operations.
status=0
run_package() {
    local pkg=$1
    shift
    { echo "package std.$pkg"; cat "$tests/../wave34/check.cj"; } > checks.cj
    "$sdk/bin/cjc" --experimental --enable-local-mode --cfg local_mode_api=on --cfg arkts_interop=off \
        --int-overflow throwing -Woff unused -Woff deprecated "$src/$pkg/"*.cj "$tests/$pkg.cj" checks.cj "$@" -o "$pkg"
    "./$pkg" || status=1
}

"$tests/run_cshim.sh" || status=1
run_package time -lcangjie-std-timeFFI
# Exercise saturation and failed insertions on a second deque with an allocatable
# capacity limit. The original deque still runs the real Int64 reserve cases.
sed -e 's/ArrayDeque/LimitedDeque/g' -e 's/Int64\.Max/11/g' "$src/collection/array_deque.cj" > limited_deque.cj
run_package collection limited_deque.cj
run_package sort
exit "$status"
