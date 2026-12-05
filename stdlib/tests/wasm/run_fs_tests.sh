#!/usr/bin/env bash
# Usage: run_fs_tests.sh CLANG WASM_LD WASI_SYSROOT GUEST_BUILD_DIR OUTPUT_DIR
set -euo pipefail

clang=$1
ld=$2
sysroot=$3
lib=$4/lib
out=$5
here=$(cd -- "$(dirname -- "$0")" && pwd)
mkdir -p "$out"

"$clang" --target=wasm32-wasi --sysroot="$sysroot" -Wall -Wextra -Werror \
    -c "$here/fs_test.c" -o "$out/fs_test.o"
"$ld" --entry=_initialize "$sysroot/lib/wasm32-wasi/crt1-reactor.o" \
    --export=fs_invalid --export=fs_directory --export=fs_copy --export=fs_pair \
    "$out/fs_test.o" "$lib/libcangjie-std-fsFFI.a" "$lib/libboundscheck-static.a" \
    -L"$sysroot/lib/wasm32-wasi" -lc -o "$out/fs_test.wasm"
"${NODE:-node}" "$here/fs_host_test.mjs" "$out/fs_test.wasm"
