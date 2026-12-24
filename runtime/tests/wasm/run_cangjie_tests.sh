#!/usr/bin/env bash
# Usage: run_cangjie_tests.sh <outdir>
# Compiles the Cangjie programs with cjc from PATH for wasm32-wasi and runs them on Node.
set -uo pipefail
out=$1
node=${NODE:-node}
here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$out"
fails=0
check() {
    local label=$1 want=$2 marker=$3 file=$4
    shift 4
    timeout 300 env "$@" "$node" --no-turbo-fast-api-calls "$here/run_wasi.mjs" "$file" --no-color > "$out/$label.log" 2>&1
    local rc=$?
    if [[ $want == nonzero && $rc -ne 0 || $want == "$rc" ]] && grep -q -- "$marker" "$out/$label.log"; then
        echo "PASS $label $* rc=$rc"
    else
        echo "FAIL $label $* rc=$rc want=$want"
        tail -40 "$out/$label.log"
        fails=$((fails + 1))
    fi
}
modes=(CJ_WASM_GC_VERIFY=0 CJ_WASM_GC_VERIFY=1 CJ_WASM_GC_EVERY=1)

cjc --target=wasm32-wasi "$here/cangjie/finalizer.cj" -o "$out/finalizer.wasm" || exit 99
for mode in "${modes[@]}"; do check "finalizer-$mode" 0 '^FINALIZER_E2E_FAILS=0$' "$out/finalizer.wasm" "$mode"; done

echo "CANGJIE_TEST_FAILS=$fails"
exit "$fails"
