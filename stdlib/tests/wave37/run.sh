#!/usr/bin/env bash
# Copyright (c) Huawei Technologies Co., Ltd. 2027. All rights reserved.
# Licensed under Apache-2.0 with Runtime Library Exception.

# Run with CANGJIE_HOME pointing to a Linux x86-64 Cangjie SDK.
set -euo pipefail
tests=$(cd "$(dirname "$0")" && pwd)
source "$tests/../wave_common.sh"

run_package fs "$src"/fs/*.cj -lcangjie-std-fsFFI
run_package queue "$src"/collection/concurrent/*.cj -lcangjie-std-collection.concurrentFFI

# Intercept cancellation only in this test's copy of the scheduler.
mkdir sync_src
cp "$src"/sync/*.cj sync_src/
sed -e 's/private let cancelCount =/let cancelCount =/' \
    -e 's/cancelAccounted.compareAndSwap(false, true)/publishCancellation(this)/' \
    "$src/sync/timer.cj" > sync_src/timer.cj
run_package timer_cancel sync_src/*.cj

"${cjc[@]}" --test "$src"/database/sql/*.cj "$tests/sql_test.cj" -o sql
./sql || status=1
run_ast
exit "$status"
