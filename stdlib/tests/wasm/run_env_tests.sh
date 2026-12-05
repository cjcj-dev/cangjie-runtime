#!/usr/bin/env bash
# Usage: run_env_tests.sh CLANG WASM_LD WASI_SYSROOT OUTPUT_DIR
set -euo pipefail

clang=$1
ld=$2
sysroot=$3
out=$4
here=$(cd -- "$(dirname -- "$0")" && pwd)
native=$(cd -- "$here/../../libs/std/env/native" && pwd)
mkdir -p "$out"
out=$(cd -- "$out" && pwd)

flags=(-std=c11 -O2 -Wall -Wextra -Werror "-I$native")
wasi=(--target=wasm32-wasi "--sysroot=$sysroot")
node=${NODE:-node}

"$clang" "${wasi[@]}" "${flags[@]}" -c "$here/env_test.c" -o "$out/test.o"
exports=()
for name in env_initial env_empty env_invalid env_overwrite env_remove env_boundaries env_host_error; do
    exports+=("--export=$name")
done

link() {
    # The linker exports linear memory by default for a standalone module.
    "$ld" --no-entry "${exports[@]}" "$out/test.o" "$1" \
        "-L$sysroot/lib/wasm32-wasi" -lc -o "$2"
}

for host in wasi js; do
    if [[ $host == wasi ]]; then
        target=("${wasi[@]}")
    else
        target=(--target=wasm32-unknown-unknown -ffreestanding)
    fi
    "$clang" "${target[@]}" "${flags[@]}" -c "$native/env_wasm.c" -o "$out/env-$host.o"
    echo "PASS $host clang -Wall -Wextra -Werror"
    link "$out/env-$host.o" "$out/env-$host.wasm"

    # Disable only removal of matching entries in the production translation unit.
    sed 's/if (EntryValue(entries\[i\], name, length) != NULL) {/if (EntryValue(entries[i], name, length) != NULL \&\& name[0] == 0) {/' \
        "$native/env_wasm.c" > "$out/env-cut.c"
    rc=0
    diff -u --label env_wasm.c --label env-cut.c "$native/env_wasm.c" "$out/env-cut.c" > "$out/cut.diff" || rc=$?
    test "$rc" -eq 1
    "$clang" "${target[@]}" "${flags[@]}" -c "$out/env-cut.c" -o "$out/env-cut.o"
    link "$out/env-cut.o" "$out/env-cut.wasm"

    rc=0
    "$node" "$here/env_host_test.mjs" "$host" "$out/env-cut.wasm" > "$out/$host-red.log" 2>&1 || rc=$?
    cat "$out/$host-red.log"
    echo "red runner rc=$rc"
    test "$rc" -eq 1
    cut_line=$(awk '/red control/ {print NR}' "$here/env_test.c")
    grep -Fx "FAIL $host env_remove env_test.c:$cut_line" "$out/$host-red.log"
    test "$(grep -c '^FAIL ' "$out/$host-red.log")" -eq 1

    "$node" "$here/env_host_test.mjs" "$host" "$out/env-$host.wasm" | tee "$out/$host-green.log"
    sha256sum "$out/env-cut.wasm" "$out/env-$host.wasm"
done
