#!/usr/bin/env bash
# Linux x86-64. Source the rebuilt SDK's envsetup.sh before running this script.
set -euo pipefail
tests=$(cd "$(dirname "$0")" && pwd)
src=$tests/../../libs/std
work=$(mktemp -d "${TMPDIR:-/tmp}/upstream_1231.XXXXXX")
trap 'rm -rf "$work"' EXIT
cd "$work"
export LD_LIBRARY_PATH="$CANGJIE_HOME/runtime/lib/linux_x86_64_cjnative/pcre2:${LD_LIBRARY_PATH:-}"
cjc --test "$tests/stdlib.cj" -o checks
timeout 45 ./checks
./checks --help >help.log 2>&1
grep -q csv-raw help.log
cjc --test "$tests/../regex_wave2.cj" -o regex
timeout 45 ./regex
for probe in timeout snapshot; do
    cjc "$tests/$probe.cj" -o "$probe"
    timeout 45 "./$probe"
done
clang -shared -fPIC "$tests/heap_error.c" -o heap.so
cjc "$tests/heap_error.cj" -o heap_error
LD_PRELOAD="$work/heap.so" ./heap_error

# Exercise package-private state without adding test hooks to the library.
flags=(--experimental --enable-local-mode --cfg local_mode_api=off --cfg arkts_interop=off -Woff unused -Woff deprecated)
cjc "${flags[@]}" --no-prelude "$src"/core/*.cj "$tests/core.cj" -lcangjie-std-coreFFI -o core
timeout 45 ./core
cjc "${flags[@]}" "$src"/reflect/*.cj "$tests/reflect.cj" -o reflect
timeout 45 ./reflect
