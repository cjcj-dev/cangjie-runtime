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

cjc --target=wasm32-wasi "$here/cangjie/sleep.cj" -o "$out/sleep.wasm" || exit 99
check sleep 0 '^SLEEP_FAILS=0$' "$out/sleep.wasm"

# The test macros run in cjc, so their package and std.ast come from the host SDK.
# HOST_MACRO_PATH names another copy when the SDK's was built by a different cjc.
if [[ -z ${HOST_MACRO_PATH:-} ]]; then
    HOST_MACRO_PATH=$out/macros
    mkdir -p "$HOST_MACRO_PATH/std"
    cp "$CANGJIE_HOME"/modules/linux_*/std/std.{ast,unittest.testmacro}.cjo "$HOST_MACRO_PATH/std/" || exit 99
fi
for suite in pass fail; do
    cjc --test --target=wasm32-wasi --import-path "$HOST_MACRO_PATH" "$here/cangjie/unittest_$suite.cj" -o "$out/unittest_$suite.wasm" || exit 99
done
for mode in "${modes[@]}"; do
    check "unittest-pass-$mode" 0 'PASSED: 4, SKIPPED: 0, ERROR: 0' "$out/unittest_pass.wasm" "$mode"
    check "unittest-fail-$mode" nonzero 'FAILED: 2' "$out/unittest_fail.wasm" "$mode"
done

echo "CANGJIE_TEST_FAILS=$fails"
exit "$fails"
