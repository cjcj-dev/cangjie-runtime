#!/usr/bin/env bash
# Copyright (c) Huawei Technologies Co., Ltd. 2027. All rights reserved.
# Licensed under Apache-2.0 with Runtime Library Exception.

# Run with CANGJIE_HOME pointing to a Linux x86-64 Cangjie SDK.
set -euo pipefail
tests=$(cd "$(dirname "$0")" && pwd)
src=$(cd "$tests/../../libs/std" && pwd)
sdk=${CANGJIE_HOME:?Set CANGJIE_HOME to the SDK root}
target=linux_x86_64_cjnative
flat=$sdk/third_party/flatbuffers
work=$(mktemp -d "$tests/.build.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
cd "$work"
export TMPDIR=$work CJCJ_LANG=en
export LD_LIBRARY_PATH="$sdk/runtime/lib/$target:$sdk/runtime/lib/$target/pcre2:$sdk/lib/$target:$sdk/tools/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
cjc=("$sdk/bin/cjc" --experimental --enable-local-mode --cfg local_mode_api=on --cfg arkts_interop=off -Woff unused -Woff deprecated)

# Compile the checkout and the tests in the same package to exercise internal APIs.
status=0
run_package() {
    local pkg=$1
    shift
    { echo "package std.$pkg"; cat "$tests/check.cj"; } > checks.cj
    "${cjc[@]}" "$@" "$tests/$pkg.cj" checks.cj -o "$pkg"
    "./$pkg" || status=1
}

run_package argopt "$src"/argopt/*.cj
run_package core --no-prelude "$src"/core/*.cj -lcangjie-std-coreFFI
run_package fs "$src"/fs/*.cj -lcangjie-std-fsFFI
run_package net "$src/net/uint128.cj"
run_package unittest "$src"/unittest/*.cj -lcangjie-std-unittestFFI
run_package unittest.diff "$src"/unittest/diff/*.cj

"$flat/bin/flatc" --no-warnings --cangjie "$sdk/schema/StdAstFormat.fbs"
mkdir flat
"${cjc[@]}" -p "$flat/cangjie" --output-type=staticlib -o flat/libflatbuffers.a
run_package ast "$src"/ast/*.cj StdAstFormat_generated.cj --import-path flat -L flat \
    -lflatbuffers -lcangjie-std-astFFI -lcangjie-ast-support -lstdc++ -lgcc_s
exit "$status"
