#!/usr/bin/env bash
# Usage: run_cangjie_tests.sh <outdir> [wasm32-wasi|wasm32-js]
# Compile with cjc from PATH and run the resulting test programs on Node.
set -uo pipefail
out=$1
target=${2:-wasm32-wasi}
node=${NODE:-node}
here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$out"
fails=0
check() {
    local label=$1 want=$2 marker=$3
    shift 3
    timeout 300 "$@" > "$out/$label.log" 2>&1
    local rc=$?
    if [[ $want == "$rc" ]] && grep -q -- "$marker" "$out/$label.log"; then
        echo "PASS $label rc=$rc"
    else
        echo "FAIL $label rc=$rc want=$want"
        tail -40 "$out/$label.log"
        fails=$((fails + 1))
    fi
}
modes=(CJ_WASM_GC_VERIFY=0 CJ_WASM_GC_VERIFY=1 CJ_WASM_GC_EVERY=1)
wasi=("$node" --no-turbo-fast-api-calls "$here/run_wasi.mjs")

if [[ $target == wasm32-wasi ]]; then
    cjc --target="$target" "$here/cangjie/finalizer.cj" -o "$out/finalizer.wasm" || exit 99
    for mode in "${modes[@]}"; do
        check "finalizer-$mode" 0 '^FINALIZER_E2E_FAILS=0$' env "$mode" "${wasi[@]}" "$out/finalizer.wasm" --no-color
    done
    cjc --target="$target" "$here/cangjie/sleep.cj" -o "$out/sleep.wasm" || exit 99
    check sleep 0 '^SLEEP_FAILS=0$' "${wasi[@]}" "$out/sleep.wasm" --no-color
elif [[ $target != wasm32-js ]]; then
    echo "Unsupported target: $target" >&2
    exit 2
fi

# The test macros run in cjc, so their package and std.ast come from the host SDK.
# HOST_MACRO_PATH names another copy when the SDK's was built by a different cjc.
if [[ -z ${HOST_MACRO_PATH:-} ]]; then
    HOST_MACRO_PATH=$out/macros
    mkdir -p "$HOST_MACRO_PATH/std"
    cp "$CANGJIE_HOME"/modules/linux_*/std/std.{ast,unittest.testmacro}.cjo "$HOST_MACRO_PATH/std/" || exit 99
    # Some host SDKs ship std.ast's flatbuffers dependency separately.
    flatbuffers=$CANGJIE_HOME/third_party/flatbuffers/modules/flatbuffers.cjo
    if [[ -f $flatbuffers ]]; then
        cp "$flatbuffers" "$HOST_MACRO_PATH/" || exit 99
    fi
fi
for suite in pass fail; do
    cjc --test --target="$target" --import-path "$HOST_MACRO_PATH" "$here/cangjie/unittest_$suite.cj" -o "$out/unittest_$suite.wasm" || exit 99
done

passed='PASSED: 6, SKIPPED: 0, ERROR: 0'
if [[ $target == wasm32-js ]]; then
    pass=("$node" "$out/unittest_pass.mjs" --no-color)
    check unittest-pass 0 "$passed" "${pass[@]}"
    fail=("$node" "$out/unittest_fail.mjs" --no-color)
    # Isolate an assertion so the separate uncaught exception cannot account for its exit status.
    check unittest-assert 1 'Assert Failed:' "${fail[@]}" --filter=Failing.failsAssert
    check unittest-fail 1 'FAILED: 2' "${fail[@]}"
    for marker in 'Assert Failed:' 'Expect Failed:' 'PASSED: 1, SKIPPED: 0, ERROR: 1'; do
        if ! grep -qF -- "$marker" "$out/unittest-fail.log"; then
            echo "FAIL unittest-fail missing $marker"
            fails=$((fails + 1))
        fi
    done
    cjc --target="$target" --import-path "$HOST_MACRO_PATH" "$here/cangjie/unittest_report.cj" -o "$out/unittest_report.wasm" || exit 99
    check unittest-report 0 'Assert Failed:' "$node" "$out/unittest_report.mjs"
    check unittest-bench 0 'PASSED: 1, SKIPPED: 0, ERROR: 0' "${pass[@]}" --bench
    for option in report-path report-format baseline-path internal-testrunner-input-path; do
        check "unsupported-$option" 1 "'--$option' requires a filesystem" "${pass[@]}" "--$option=xml"
    done
else
    for mode in "${modes[@]}"; do
        check "unittest-pass-$mode" 0 "$passed" env "$mode" "${wasi[@]}" "$out/unittest_pass.wasm" --no-color
        check "unittest-fail-$mode" 1 'FAILED: 2' env "$mode" "${wasi[@]}" "$out/unittest_fail.wasm" --no-color
    done
fi

echo "CANGJIE_TEST_FAILS=$fails"
exit "$fails"
