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
work=$(mktemp -d "$tests/.build.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
cd "$work"
export TMPDIR=$work CJCJ_LANG=en
export LD_LIBRARY_PATH="$sdk/runtime/lib/$target:$sdk/lib/$target:$sdk/tools/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
cjc=("$sdk/bin/cjc" --experimental --enable-local-mode --cfg local_mode_api=on --cfg arkts_interop=off)

# Compile same-package tests with the checkout so they can exercise internal APIs.
"${cjc[@]}" --no-prelude -Woff unused "$src"/core/*.cj "$tests/core.cj" -lcangjie-std-coreFFI -o core
./core 2>trace || { cat trace >&2; exit 1; }
printf 'An exception has occurred:\nStackOverflowError: empty\n' | diff -u - trace

"${cjc[@]}" "$src"/crypto/digest/*.cj "$tests/digest.cj" -o digest
./digest

"$flat/bin/flatc" --no-warnings --cangjie "$sdk/schema/StdAstFormat.fbs"
mkdir flat
"${cjc[@]}" -p "$flat/cangjie" --output-type=staticlib -o flat/libflatbuffers.a
"${cjc[@]}" -Woff unused "$src"/ast/*.cj StdAstFormat_generated.cj "$tests/ast.cj" \
    --import-path flat -L flat -lflatbuffers -lcangjie-std-astFFI -lcangjie-ast-support -lstdc++ -lgcc_s -o ast
./ast

# The compiler loads standard macros relative to its executable. Give it a private
# runtime with the rebuilt deriving packages, leaving the installed SDK intact.
runtime=$work/runtime/lib/$target
mkdir -p bin "$runtime"
cp "$sdk/bin/cjc" bin/
ln -s "$sdk/lib" "$sdk/modules" "$sdk/third_party" .
cp "$sdk/runtime/lib/$target/"*.so "$runtime/"
for pkg in api resolve impl; do
    "${cjc[@]}" -p "$src/deriving/$pkg" --output-type=dylib -o "$runtime/libcangjie-std-deriving.$pkg.so"
done
export LD_LIBRARY_PATH="$runtime:$LD_LIBRARY_PATH"
"${cjc[@]}" --dy-std -Woff unused "$src"/deriving/impl/*.cj "$tests/deriving.cj" -o deriving
./deriving

bin/cjc --compile-macro --no-sub-pkg -p "$src/deriving"
mv lib-macro_std.deriving.so "$runtime/libcangjie-std-deriving.so"
bin/cjc "$tests/order.cj" -o order
./order
sed 's/@DeriveOrder\[q, p\]/@DeriveOrder[p]/' "$tests/order.cj" > partial.cj
if bin/cjc partial.cj -o partial 2>diagnostics; then
    echo 'Partial enum order compiled successfully' >&2
    exit 1
fi
grep -Fq 'Not all attributes included: [q]' diagnostics || { cat diagnostics >&2; exit 1; }
echo 'PASS wave 28 stdlib regressions'
