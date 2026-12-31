#!/usr/bin/env bash
# Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
# Licensed under Apache-2.0 with Runtime Library Exception.

# Run with CANGJIE_HOME pointing to a Linux x86-64 Cangjie SDK.
set -euo pipefail
tests=$(cd "$(dirname "$0")" && pwd)
src=$(cd "$tests/../../libs/std" && pwd)
sdk=${CANGJIE_HOME:?Set CANGJIE_HOME to the SDK root}
target=linux_x86_64_cjnative
flat=$sdk/third_party/flatbuffers
work=$(mktemp -d "${TMPDIR:-/tmp}/wave32.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
cd "$work"
export TMPDIR=$work CJCJ_LANG=en
export LD_LIBRARY_PATH="$sdk/runtime/lib/$target:$sdk/lib/$target:$sdk/tools/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
cjc=("$sdk/bin/cjc" --experimental --enable-local-mode --cfg local_mode_api=on --cfg arkts_interop=off)
cc=("${CC:-clang}" -O2 -Wall -Wextra -I "$src/core/native" "$tests/string_search.c")
status=0
check() {
    if "./$1"; then echo "PASS $1"; else echo "FAIL $1"; status=1; fi
}

"${cc[@]}" -DFORCE_SCALAR -o string_scalar
check string_scalar
"${cc[@]}" -mavx2 -mfma -o string_simd
check string_simd

# Compile same-package tests with the checkout instead of the installed packages.
# The reflect copy exposes parseGeneric, whose result is not observable through TypeInfo.get.
mkdir reflect_src
cp "$src"/reflect/*.cj reflect_src/
sed -i 's/private static func parseGeneric(/static func parseGeneric(/' reflect_src/type_info_cjnative.cj
"${cjc[@]}" -Woff unused -Woff deprecated reflect_src/*.cj "$tests/reflect.cj" -o reflect
check reflect

"$flat/bin/flatc" --no-warnings --cangjie "$sdk/schema/StdAstFormat.fbs"
mkdir flat
"${cjc[@]}" -p "$flat/cangjie" --output-type=staticlib -o flat/libflatbuffers.a
"${cjc[@]}" -Woff unused "$src"/ast/*.cj StdAstFormat_generated.cj "$tests/ast.cj" \
    --import-path flat -L flat -lflatbuffers -lcangjie-std-astFFI -lcangjie-ast-support -lstdc++ -lgcc_s -o ast
check ast
exit "$status"
