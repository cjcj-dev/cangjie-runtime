#!/usr/bin/env bash
# Copyright (c) Huawei Technologies Co., Ltd. 2027. All rights reserved.
# Licensed under Apache-2.0 with Runtime Library Exception.

# Run with CANGJIE_HOME pointing to a Linux x86-64 Cangjie SDK.
set -euo pipefail
tests=$(cd "$(dirname "$0")" && pwd)
source "$tests/../wave_common.sh"

run_package argopt "$src"/argopt/*.cj
run_package core --no-prelude "$src"/core/*.cj -lcangjie-std-coreFFI
run_package fs "$src"/fs/*.cj -lcangjie-std-fsFFI
run_package net "$src/net/uint128.cj"
run_package unittest "$src"/unittest/*.cj -lcangjie-std-unittestFFI
run_package unittest.diff "$src"/unittest/diff/*.cj

run_ast
exit "$status"
