#!/usr/bin/env bash
# Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
# Licensed under Apache-2.0 with Runtime Library Exception.

# Check code that depends on the width of IntNative on x86-64 and on wasm32.
# Run with CANGJIE_HOME pointing to a Linux x86-64 Cangjie SDK with the wasm32-wasi target.
set -euo pipefail
tests=$(cd "$(dirname "$0")" && pwd)
src=$(cd "$tests/../../libs/std" && pwd)
sdk=${CANGJIE_HOME:?Set CANGJIE_HOME to the SDK root}
target=linux_x86_64_cjnative
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
export TMPDIR=$work
export LD_LIBRARY_PATH="$sdk/runtime/lib/$target:$sdk/lib/$target:$sdk/tools/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
cjc=("$sdk/bin/cjc" -Woff all)
native=(--experimental --enable-local-mode --cfg local_mode_api=on)

"${cjc[@]}" "${native[@]}" --cfg arkts_interop=off --no-prelude "$src"/core/*.cj "$tests/libc.cj" -lcangjie-std-coreFFI -o libc
./libc
"${cjc[@]}" "${native[@]}" "$src"/math/numeric/*.cj "$tests/numeric.cj" -o numeric
./numeric

# cjc cannot lower local mode for WebAssembly, so std.core does not build there as a whole.
# Build the allocation functions of libc.cj on their own; they do not use local mode.
{ sed -e 's/^package std\.core$/package libc_width/' -e '/func mallocCString/,$d' "$src/core/libc.cj"; echo '}'; } > libc.cj
grep -q 'static func malloc<T>' libc.cj
sed 's/^package std\.core$/package libc_width/' "$tests/libc.cj" > main.cj
"${cjc[@]}" --target=wasm32-wasi libc.cj main.cj -o libc.wasm
node --no-warnings "$tests/wasi.mjs" libc.wasm
"${cjc[@]}" --target=wasm32-wasi "$src"/math/numeric/*.cj "$tests/numeric.cj" -o numeric.wasm
node --no-warnings "$tests/wasi.mjs" numeric.wasm
echo 'PASS native integer width'
