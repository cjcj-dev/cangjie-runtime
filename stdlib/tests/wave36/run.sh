#!/usr/bin/env bash
# Copyright (c) Huawei Technologies Co., Ltd. 2027. All rights reserved.
# Licensed under Apache-2.0 with Runtime Library Exception.

# Run with CANGJIE_HOME pointing to a Linux x86-64 Cangjie SDK.
set -euo pipefail
tests=$(cd "$(dirname "$0")" && pwd)
source "$tests/../wave_common.sh"

cjc+=(--int-overflow throwing)
"$tests/run_cshim.sh" || status=1
run_package time "$src"/time/*.cj -lcangjie-std-timeFFI
# Exercise saturation and failed insertions on a second deque with an allocatable
# capacity limit. The original deque still runs the real Int64 reserve cases.
sed -e 's/ArrayDeque/LimitedDeque/g' -e 's/Int64\.Max/11/g' "$src/collection/array_deque.cj" > limited_deque.cj
run_package collection "$src"/collection/*.cj limited_deque.cj
run_package sort "$src"/sort/*.cj
exit "$status"
