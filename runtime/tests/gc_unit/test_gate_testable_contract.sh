#!/usr/bin/env bash
# Gate contract fixture: TESTABLE=1 must not hide a missing managed fixture or
# a missing product hook behind the NO_CJC path.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../../.." && pwd)"
fixture="$(mktemp -d "${TMPDIR:-/tmp}/gc-unit-gate-contract.XXXXXX")"
trap 'rm -rf "$fixture"' EXIT

# The parent gate supplies its own compiler, runtime, status, mode, and skip
# controls.  Each fixture arm below owns all of those inputs; inheriting even
# one can turn a negative arm into a false PASS.
unset CANGJIE_HOME CJC GCV2_RUNTIME_LIB_DIR GCV2_RUNTIME_CONFIG \
  GCV2_RUNTIME_OUTPUT_ROOT GCV2_RUNTIME_BUILD_DIR MRT_TESTABLE_INTERNALS \
  GC_UNIT_GATE_LANGUAGE_TESTS GC_UNIT_GATE_SKIP GC_UNIT_GATE_STATUS \
  GC_UNIT_OUT GC_UNIT_TALLY_FILE GC_UNIT_FILTER GC_UNIT_GATE_RESULT \
  MRT_GC_UNIT_OHOS_HOST GC_UNIT_OHOS_HOST_TEST_ELF \
  GC_UNIT_OHOS_HOST_RECEIPT GC_UNIT_OHOS_HEADER_ROOT_TOKEN \
  GC_UNIT_BUILD_SDK GC_UNIT_LANGUAGE_SDK GC_UNIT_LANGUAGE_QUALIFICATION \
  GC_UNIT_COLOUR_CHECKER GC_UNIT_COLOUR_HOST_RUNTIME
# Synthetic gate arms likewise supply their own header root. The copied-pair
# integration regression exercises automatic publication lookup with real SOs.
export GC_UNIT_CJC_RUNTIME_LIB_DIR="$fixture/lib"
export GCV2_RUNTIME_OUTPUT_ROOT="$fixture/selected-output"
mkdir -p "$fixture/runtime/tests/gc_unit" "$fixture/runtime/src" "$fixture/runtime/build" \
  "$fixture/lib" "$fixture/bin" \
  "$fixture/sdk/bin"
cp "$ROOT/runtime/tests/gc_unit/gate_gc_unit.sh" "$fixture/runtime/tests/gc_unit/"
cp "$ROOT/runtime/tests/gc_unit/language_toolchain.sh" "$fixture/runtime/tests/gc_unit/"
cat >"$fixture/runtime/tests/gc_unit/language_toolchain.py" <<'PYADMISSION'
import hashlib
import json
import os
from pathlib import Path
import sys

def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

sdk = Path(os.environ.get('GC_UNIT_LANGUAGE_SDK', '/nonexistent'))
host = Path(os.environ['GC_UNIT_CJC_RUNTIME_LIB_DIR'])
if not (sdk / 'bin/cjc').is_file():
    reason = 'LANGUAGE_SDK_MISSING' if os.environ.get('GC_UNIT_GATE_LANGUAGE_TESTS') == 'only' else 'NO_CJC'
    print(reason, file=sys.stderr)
    sys.exit(2)
if not (host / 'libcangjie-runtime.so').is_file():
    print('LANGUAGE_HOST_RUNTIME_MISSING', file=sys.stderr)
    sys.exit(2)
std = digest(sdk / 'lib/linux_x86_64_cjnative/libcangjie-std-core.a')
print(json.dumps(dict(language=dict(cjc=digest(sdk / 'bin/cjc'),
                                   llc=digest(sdk / 'third_party/llvm/bin/llc'),
                                   opt=digest(sdk / 'third_party/llvm/bin/opt'),
                                   std=std, std_core=std),
                      compiler_host=digest(host / 'libcangjie-runtime.so')), sort_keys=True))
PYADMISSION
cp "$ROOT/runtime/tests/gc_unit/gate_evidence.py" "$fixture/runtime/tests/gc_unit/"
cp "$ROOT/runtime/build/resolve_runtime_output.sh" "$fixture/runtime/build/"
cp "$ROOT/runtime/build/resolve_runtime_headers.py" "$fixture/runtime/build/"
cp "$ROOT/runtime/tests/gc_unit/product_test_configuration.py" "$fixture/runtime/tests/gc_unit/"
cp "$ROOT/runtime/tests/gc_unit/testable_product_hooks.py" "$fixture/runtime/tests/gc_unit/"
for source in Heap/z/zGlobals.cpp Heap/z/zMarkStack.cpp Heap/z/zStat.cpp Mutator/ThreadSMR.cpp; do
  mkdir -p "$fixture/runtime/src/$(dirname "$source")"
  cp "$ROOT/runtime/src/$source" "$fixture/runtime/src/$source"
done

# Synthetic products still carry the real parser's hash-bound compile recipe.
write_product_recipe() {
  node "$ROOT/runtime/tests/gc_unit/gate_contract_build_fixture.mjs" "$ROOT" "$fixture" "$1" "$3" "${4:-0}"
  python3 - "$1" "$2" "$3" "${4:-0}" <<'PYRECIPE'
import hashlib, json, sys
from pathlib import Path
output, library = map(Path, sys.argv[1:3])
output.mkdir(parents=True, exist_ok=True)
arguments = ['clang++']
if sys.argv[3] == '1':
    arguments += ['-DMRT_GC_UNIT_OHOS_HOST=1']
if sys.argv[4] == '1':
    arguments += ['-DMRT_TESTABLE_INTERNALS=1']
recipe = dict(products={name: hashlib.sha256((library / name).read_bytes()).hexdigest()
                        for name in ('libcangjie-runtime.so', 'libboundscheck.so')},
              commands=[dict(file='/runtime/src/Heap/z/zGeneration.cpp', arguments=arguments)])
(output / 'runtime-build-inputs.txt').write_text(json.dumps(recipe))
PYRECIPE
}

cat >"$fixture/runtime/tests/gc_unit/run_standalone.sh" <<'NATIVE_DEPENDENCY'
#!/usr/bin/env bash
# test_x.cpp
mkdir -p "$GC_UNIT_OUT"
printf 'NATIVE_FIXTURE_OUT=%s\n' "$GC_UNIT_OUT" >"$GC_UNIT_OUT/cj_gc_unit"
if [[ "${GC_UNIT_BUILD_ONLY:-0}" == 1 ]]; then
  echo NATIVE_FIXTURE_BUILD >>"${GC_UNIT_GATE_TRACE:?}"
else
  echo CPP_SUITE >>"${GC_UNIT_GATE_TRACE:?}"
  mkdir -p "$(dirname "${GC_UNIT_TALLY_FILE:?}")"
  echo "[========] 1 tests: 1 passed, 0 failed" >"$GC_UNIT_TALLY_FILE"
fi
NATIVE_DEPENDENCY
printf '#!/usr/bin/env bash\necho FINALIZER_TRIGGER >>"${GC_UNIT_GATE_TRACE:?}"\nexit 0\n' >"$fixture/runtime/tests/gc_unit/run_finalizer_trigger.sh"
printf '#!/usr/bin/env bash\necho PHASE_ENTRY_TRIGGER >>"${GC_UNIT_GATE_TRACE:?}"\nexit 0\n' >"$fixture/runtime/tests/gc_unit/run_phase_entry_trigger.sh"
printf '#!/usr/bin/env bash\necho SO_REENTRY_BOUNDED\nexit 0\n' \
  >"$fixture/runtime/tests/gc_unit/run_so_reentry_bounded.sh"
chmod +x "$fixture/runtime/tests/gc_unit/run_standalone.sh" \
  "$fixture/runtime/tests/gc_unit/run_finalizer_trigger.sh" \
  "$fixture/runtime/tests/gc_unit/run_phase_entry_trigger.sh" \
  "$fixture/runtime/tests/gc_unit/run_so_reentry_bounded.sh"
printf 'int main() {}\n' >"$fixture/runtime/tests/gc_unit/test_defect_regressions.cpp"
printf 'placeholder\n' >"$fixture/runtime/tests/gc_unit/finalizer_trigger.cj"
printf 'placeholder\n' >"$fixture/runtime/tests/gc_unit/phase_entry_trigger.cj"
printf 'placeholder\n' >"$fixture/runtime/tests/gc_unit/phase_entry_major.cj"
printf 'placeholder\n' >"$fixture/runtime/tests/gc_unit/so_reentry_probe.cpp"
printf 'test_x.cpp\n' >"$fixture/runtime/tests/gc_unit/CMakeLists.txt"
touch "$fixture/runtime/tests/gc_unit/known_failures.txt"
printf 'placeholder\n' >"$fixture/lib/libcangjie-runtime.so"
printf 'placeholder\n' >"$fixture/lib/libboundscheck.so"
printf '#!/usr/bin/env bash\nexit 0\n' >"$fixture/bin/nm"
chmod +x "$fixture/bin/nm"

cat >"$fixture/bin/nm" <<'NM'
#!/usr/bin/env bash
printf '00000000 T CJ_GetUIThreadStackTop
00000010 T CJ_PushUIThreadStackTop
'
NM

# The OHOS-host compiler must consume generated headers from the same output
# identity as the selected runtime SO.  Keep the runner otherwise successful
# in the negative arm so the exact path assertion, rather than an earlier
# compilation or receipt failure, is what turns red.
cp "$fixture/runtime/tests/gc_unit/run_standalone.sh" "$fixture/default-runner.sh"
printf '#!/usr/bin/env bash\nheader_root=${GC_UNIT_OHOS_HEADER_ROOT_TOKEN:-${GCV2_RUNTIME_OUTPUT_ROOT:?}/include}\nreceipt=${GC_UNIT_OHOS_HOST_RECEIPT:-${GC_UNIT_OUT:?}/ohos_host.receipt}\necho "GC_UNIT_OHOS_HOST_HEADER_ROOT=$header_root"\nprintf "RESULT=PASS\\nFILTER_HANDLER=PASS\\nFILTER_MAJOR=PASS\\nFILTER_POST=PASS\\nFILTER_EMPTY=PASS\\n" >"$receipt"\nexit 0\n' \
  >"$fixture/runtime/tests/gc_unit/run_standalone.sh"
chmod +x "$fixture/runtime/tests/gc_unit/run_standalone.sh"
ohos_output_root="$fixture/selected-output"
mkdir -p "$ohos_output_root/include"
write_product_recipe "$ohos_output_root" "$fixture/lib" 1
PATH="$fixture/bin:$PATH" GC_UNIT_GATE_CONTRACT_SELFTEST=1 MRT_GC_UNIT_OHOS_HOST=ON \
  GCV2_RUNTIME_OUTPUT_ROOT="$ohos_output_root" GCV2_RUNTIME_LIB_DIR="$fixture/lib" \
  GC_UNIT_OUT="$fixture/ohos-good-out" GC_UNIT_GATE_STATUS="$fixture/ohos-good.status" \
  bash "$fixture/runtime/tests/gc_unit/gate_gc_unit.sh" >"$fixture/ohos-good.log" 2>&1
set +e
PATH="$fixture/bin:$PATH" GC_UNIT_GATE_CONTRACT_SELFTEST=1 MRT_GC_UNIT_OHOS_HOST=ON \
  GCV2_RUNTIME_OUTPUT_ROOT="$ohos_output_root" GCV2_RUNTIME_LIB_DIR="$fixture/lib" \
  GC_UNIT_OHOS_HEADER_ROOT_TOKEN="$fixture/stale-output/include" \
  GC_UNIT_OUT="$fixture/ohos-mismatch-out" GC_UNIT_GATE_STATUS="$fixture/ohos-mismatch.status" \
  bash "$fixture/runtime/tests/gc_unit/gate_gc_unit.sh" >"$fixture/ohos-mismatch.log" 2>&1
ohos_mismatch_rc=$?
set -e
[[ $ohos_mismatch_rc -eq 1 ]]
/usr/bin/grep -qx 'REASON=OHOS_HOST_HEADER_ROOT_MISMATCH' "$fixture/ohos-mismatch.status"
/usr/bin/grep -q 'compiler did not use the selected configuration header root' \
  "$fixture/ohos-mismatch.log"
printf 'OHOS header identity: rc=0 mismatch_rc=%s root=%s/include\n' \
  "$ohos_mismatch_rc" "$ohos_output_root"
# Reusing an explicitly supplied ELF does not compile headers. The runner's
# receipt remains mandatory, but a fresh-compilation record is not required.
PATH="$fixture/bin:$PATH" GC_UNIT_GATE_CONTRACT_SELFTEST=1 MRT_GC_UNIT_OHOS_HOST=ON \
  GCV2_RUNTIME_OUTPUT_ROOT="$ohos_output_root" GCV2_RUNTIME_LIB_DIR="$fixture/lib" \
  GC_UNIT_OHOS_HOST_TEST_ELF="$fixture/reused-elf" \
  GC_UNIT_OHOS_HEADER_ROOT_TOKEN=not-a-fresh-compile \
  GC_UNIT_OUT="$fixture/ohos-reused-out" GC_UNIT_GATE_STATUS="$fixture/ohos-reused.status" \
  bash "$fixture/runtime/tests/gc_unit/gate_gc_unit.sh" >"$fixture/ohos-reused.log" 2>&1
/usr/bin/grep -qx 'GATE=PASS' "$fixture/ohos-reused.status"
echo 'OHOS explicit ELF reuse: rc=0 receipt=PASS'
# Missing either host stub must stop before a successful synthetic runner,
# including the explicit-ELF path. Similar names must not satisfy identity.
cp "$fixture/bin/nm" "$fixture/ohos-nm"
for missing in CJ_GetUIThreadStackTop CJ_PushUIThreadStackTop; do
  sed "s/${missing}/${missing}_unrelated/" "$fixture/ohos-nm" >"$fixture/bin/nm"
  for reuse in fresh reused; do
    out="$fixture/missing-$missing-$reuse"
    mkdir -p "$out"
    printf 'FILTER_POST=PASS\n' >"$out/ohos_host.receipt"
    reuse_elf=""
    [[ "$reuse" == fresh ]] || reuse_elf="$fixture/reused-elf"
    set +e
    PATH="$fixture/bin:$PATH" GC_UNIT_GATE_CONTRACT_SELFTEST=1 MRT_GC_UNIT_OHOS_HOST=ON \
      GCV2_RUNTIME_OUTPUT_ROOT="$ohos_output_root" GCV2_RUNTIME_LIB_DIR="$fixture/lib" \
      GC_UNIT_OHOS_HOST_TEST_ELF="$reuse_elf" \
      GC_UNIT_OUT="$out" GC_UNIT_GATE_STATUS="$out/status" \
      bash "$fixture/runtime/tests/gc_unit/gate_gc_unit.sh" >"$out/run.log" 2>&1
    missing_rc=$?
    set -e
    [[ $missing_rc -eq 21 ]]
    /usr/bin/grep -qx 'OHOS_HOST=NOT_RUN' "$out/status"
    /usr/bin/grep -qx 'OHOS_HOST_FILTERS=0' "$out/status"
    [[ ! -e "$out/ohos_host.receipt" && ! -e "$out/ohos_host_gate.log" ]]
    printf 'OHOS missing stub: symbol=%s reuse=%s rc=%s filters=NOT_RUN\n' "$missing" "$reuse" "$missing_rc"
  done
done
mv "$fixture/ohos-nm" "$fixture/bin/nm"
# A successful legacy three-filter receipt must not certify the handler chain.
sed -i 's/FILTER_HANDLER=PASS/FILTER_HANDLER=NOT_RUN/' "$fixture/runtime/tests/gc_unit/run_standalone.sh"
set +e
PATH="$fixture/bin:$PATH" GC_UNIT_GATE_CONTRACT_SELFTEST=1 MRT_GC_UNIT_OHOS_HOST=ON \
  GCV2_RUNTIME_OUTPUT_ROOT="$ohos_output_root" GCV2_RUNTIME_LIB_DIR="$fixture/lib" \
  GC_UNIT_OUT="$fixture/ohos-handler-missing-out" GC_UNIT_GATE_STATUS="$fixture/ohos-handler-missing.status" \
  bash "$fixture/runtime/tests/gc_unit/gate_gc_unit.sh" >"$fixture/ohos-handler-missing.log" 2>&1
ohos_handler_rc=$?
set -e
[[ $ohos_handler_rc -eq 1 ]]
/usr/bin/grep -qx 'REASON=OHOS_HOST_FAILURE' "$fixture/ohos-handler-missing.status"
/usr/bin/grep -q 'OHOS-host receipt incomplete' "$fixture/ohos-handler-missing.log"
printf 'OHOS handler receipt: good_rc=0 missing_rc=%s target=receipt-incomplete\n' "$ohos_handler_rc"
printf '#!/usr/bin/env bash\nexit 0\n' >"$fixture/bin/nm"
mv "$fixture/default-runner.sh" "$fixture/runtime/tests/gc_unit/run_standalone.sh"
write_product_recipe "$GCV2_RUNTIME_OUTPUT_ROOT" "$fixture/lib" 0

# Configuration selection is a gate input, not a directory scan.  Prove the
# requested manifest is accepted and an explicit path from another
# configuration is rejected before either product can reach the suite.
config_id=linux-x86_64-release-default-111111111111
config_lib="$fixture/runtime/output/temp/$config_id/lib/x86_64_Release"
mkdir -p "$config_lib" "$fixture/other-lib"
printf 'runtime-configured\n' >"$config_lib/libcangjie-runtime.so"
printf 'bounds-configured\n' >"$config_lib/libboundscheck.so"
printf 'runtime-other\n' >"$fixture/other-lib/libcangjie-runtime.so"
printf '%s\n' \
  'SCHEMA_VERSION=1' \
  "CONFIG_ID=$config_id" \
  'CONFIG_SIGNATURE_SHA256=1111111111111111111111111111111111111111111111111111111111111111' \
  "RUNTIME_SHA256=$(sha256sum "$config_lib/libcangjie-runtime.so" | awk '{print $1}')" \
  "BOUNDSCHECK_SHA256=$(sha256sum "$config_lib/libboundscheck.so" | awk '{print $1}')" \
  "LIB_DIR=$config_lib" >"$fixture/runtime/output/temp/$config_id/runtime-build-config.txt"

write_product_recipe "$fixture/runtime/output/temp/$config_id" "$config_lib" 0

PATH="$fixture/bin:$PATH" GC_UNIT_GATE_TRACE="$fixture/config.trace" \
  GC_UNIT_OUT="$fixture/config-out" GC_UNIT_GATE_CONTRACT_SELFTEST=1 \
  GC_UNIT_GATE_LANGUAGE_TESTS=defer GCV2_RUNTIME_CONFIG="$config_id" \
  GCV2_RUNTIME_LIB_DIR="$config_lib" \
  bash "$fixture/runtime/tests/gc_unit/gate_gc_unit.sh" >"$fixture/config.log" 2>&1
config_status="$config_lib/gc_unit_gate.status"
if [[ ! -f "$config_status" ]]; then
  echo "CONFIG_STATUS_LOCATION_FAIL: expected status beside selected runtime: $config_status" >&2
  exit 1
fi
/usr/bin/grep -qx "RUNTIME_CONFIG_ID=$config_id" "$config_status"
/usr/bin/grep -Eq '^RUNTIME_SHA256=[0-9a-f]{64}$' "$config_status"
/usr/bin/grep -Eq '^BOUNDSCHECK_SHA256=[0-9a-f]{64}$' "$config_status"
/usr/bin/grep -q "GC_UNIT_RUNTIME_IDENTITY config=$config_id" "$fixture/config.log"

set +e
PATH="$fixture/bin:$PATH" GC_UNIT_GATE_CONTRACT_SELFTEST=1 \
  GC_UNIT_GATE_LANGUAGE_TESTS=defer GCV2_RUNTIME_CONFIG="$config_id" \
  GCV2_RUNTIME_LIB_DIR="$fixture/other-lib" GC_UNIT_GATE_STATUS="$fixture/config-mismatch.status" \
  bash "$fixture/runtime/tests/gc_unit/gate_gc_unit.sh" >"$fixture/config-mismatch.log" 2>&1
config_mismatch_rc=$?
set -e
[[ $config_mismatch_rc -eq 2 ]]
/usr/bin/grep -qx 'REASON=RUNTIME_CONFIG_MISMATCH' "$fixture/config-mismatch.status"
/usr/bin/grep -q 'explicit library directory does not match' "$fixture/config-mismatch.log"
printf 'CONFIG selection: rc=0 mismatch_rc=%s id=%s\n' "$config_mismatch_rc" "$config_id"

set +e
PATH="$fixture/bin:$PATH" CJC=/nonexistent MRT_TESTABLE_INTERNALS=1 \
  GC_UNIT_GATE_CONTRACT_SELFTEST=1 GC_UNIT_GATE_SKIP=0 \
  GCV2_RUNTIME_LIB_DIR="$fixture/lib" GC_UNIT_GATE_STATUS="$fixture/testable-missing.status" \
  bash "$fixture/runtime/tests/gc_unit/gate_gc_unit.sh" >"$fixture/testable-missing.log" 2>&1
testable_missing_rc=$?
PATH="$fixture/bin:$PATH" CJC=/nonexistent MRT_TESTABLE_INTERNALS=0 GC_UNIT_GATE_SKIP=1 \
  GC_UNIT_GATE_CONTRACT_SELFTEST=1 \
  GCV2_RUNTIME_LIB_DIR="$fixture/lib" GC_UNIT_GATE_STATUS="$fixture/default-no-cjc.status" \
  bash "$fixture/runtime/tests/gc_unit/gate_gc_unit.sh" >"$fixture/default-no-cjc.log" 2>&1
default_no_cjc_rc=$?
set -e

testable_missing_reason=$(sed -n 's/^REASON=//p' "$fixture/testable-missing.status")
default_no_cjc_reason=$(sed -n 's/^REASON=//p' "$fixture/default-no-cjc.status")
printf 'TESTABLE=1 missing fixture: rc=%s reason=%s\n' "$testable_missing_rc" "$testable_missing_reason"
printf 'TESTABLE=0 explicit-skip control: rc=%s reason=%s\n' "$default_no_cjc_rc" "$default_no_cjc_reason"

[[ "$testable_missing_rc" -eq 2 && "$testable_missing_reason" == STARTED ]]
grep -q 'missing managed segmented-array language-level test' "$fixture/testable-missing.log"
[[ "$default_no_cjc_rc" -eq 0 && "$default_no_cjc_reason" == EXPLICIT_SKIP ]]

# Second negative arm: once the managed fixture exists, TESTABLE=1 still must
# reject a product SO that lacks the hook it promises.
printf '#!/usr/bin/env bash\nexit 0\n' >"$fixture/runtime/tests/gc_unit/run_segmented_array_managed.sh"
chmod +x "$fixture/runtime/tests/gc_unit/run_segmented_array_managed.sh"
printf 'main(): Int64 { return 0 }\n' >"$fixture/runtime/tests/gc_unit/segmented_array_managed.cj"
set +e
PATH="$fixture/bin:$PATH" CJC=/nonexistent MRT_TESTABLE_INTERNALS=1 \
  GC_UNIT_GATE_CONTRACT_SELFTEST=1 GC_UNIT_GATE_SKIP=0 \
  GCV2_RUNTIME_LIB_DIR="$fixture/lib" GC_UNIT_GATE_STATUS="$fixture/testable-hook-missing.status" \
  bash "$fixture/runtime/tests/gc_unit/gate_gc_unit.sh" >"$fixture/testable-hook-missing.log" 2>&1
testable_hook_missing_rc=$?
set -e
testable_hook_missing_reason=$(sed -n 's/^REASON=//p' "$fixture/testable-hook-missing.status")
printf 'TESTABLE=1 missing hook: rc=%s reason=%s\n' "$testable_hook_missing_rc" "$testable_hook_missing_reason"
[[ "$testable_hook_missing_rc" -eq 2 && "$testable_hook_missing_reason" == STARTED ]]
grep -q 'TESTABLE_INTERNALS=1 but product SO lacks current test hooks' "$fixture/testable-hook-missing.log"

if [[ -n "${GC_UNIT_CONTRACT_PRODUCT_SO:-}" ]]; then
  hook_pids=()
  hook_start=$SECONDS
  for arm in candidate cut restored; do
    (
    library="$fixture/$arm-lib"
    output="$fixture/$arm-output"
    mkdir -p "$library"
    cp "$fixture/lib/libboundscheck.so" "$library/"
    cp "$GC_UNIT_CONTRACT_PRODUCT_SO" "$library/libcangjie-runtime.so"
    if [[ "$arm" == cut ]]; then
      symbol=$(PATH=/usr/bin:/bin nm -D --defined-only "$library/libcangjie-runtime.so" |
        awk '$3 ~ /ZFailLargerCommits/ { sub(/@.*/, "", $3); print $3 }')
      [[ -n "$symbol" && "$symbol" != *$'\n'* ]]
      node "$ROOT/runtime/tests/gc_unit/cut_testable_hook.mjs" "$library/libcangjie-runtime.so" "$symbol"
    fi
    write_product_recipe "$output" "$library" 0 1
    set +e
    PATH=/usr/bin:/bin CJC=/nonexistent MRT_TESTABLE_INTERNALS=1 \
      GC_UNIT_GATE_TRACE="$fixture/$arm.trace" GC_UNIT_OUT="$fixture/$arm-out" \
      GC_UNIT_GATE_CONTRACT_SELFTEST=1 GC_UNIT_GATE_LANGUAGE_TESTS=defer \
      GCV2_RUNTIME_LIB_DIR="$library" GCV2_RUNTIME_OUTPUT_ROOT="$output" \
      GC_UNIT_GATE_STATUS="$fixture/$arm.status" \
      bash "$fixture/runtime/tests/gc_unit/gate_gc_unit.sh" >"$fixture/$arm.log" 2>&1
    hook_arm_rc=$?
    set -e
    digest=$(sha256sum "$library/libcangjie-runtime.so" | awk '{print $1}')
    printf 'REAL_HOOK_ARM=%s rc=%s sha256=%s\n' "$arm" "$hook_arm_rc" "$digest"
    grep -q '^TESTABLE_PRODUCT_HOOK_TARGETS=5$' "$fixture/$arm.log"
    if [[ "$arm" == cut ]]; then
      [[ "$hook_arm_rc" == 2 ]]
      [[ $(/usr/bin/grep -c '^TESTABLE_PRODUCT_HOOK_MISSING=' "$fixture/$arm.log") == 1 ]]
      grep -qx 'TESTABLE_PRODUCT_HOOK_MISSING=ZFailLargerCommits' "$fixture/$arm.log"
      [[ ! -f "$fixture/$arm.trace" ]]
    else
      [[ "$hook_arm_rc" == 0 ]]
      [[ "$(cat "$fixture/$arm.trace")" == CPP_SUITE ]]
    fi
    if [[ -n "${GC_UNIT_CONTRACT_EVIDENCE:-}" ]]; then
      mkdir -p "$GC_UNIT_CONTRACT_EVIDENCE"
      cp "$fixture/$arm.log" "$fixture/$arm.status" "$GC_UNIT_CONTRACT_EVIDENCE/"
    fi
    ) &
    hook_pids+=("$!")
  done
  for hook_pid in "${hook_pids[@]}"; do
    wait "$hook_pid"
  done
  printf 'REAL_HOOK_ARMS=3 wall=%s\n' "$((SECONDS-hook_start))"
fi

cp "$fixture/runtime/src/Heap/z/zGlobals.cpp" "$fixture/zGlobals.cpp.saved"
sed '/^size_t ZFailLargerCommits =/d' "$fixture/zGlobals.cpp.saved" >"$fixture/runtime/src/Heap/z/zGlobals.cpp"
set +e
python3 "$fixture/runtime/tests/gc_unit/testable_product_hooks.py" --source "$fixture/runtime/src" \
  >"$fixture/shrunk-targets.log" 2>&1
shrunk_targets_rc=$?
set -e
[[ "$shrunk_targets_rc" == 2 ]]
grep -q 'target set shrank: expected at least 5, found 4' "$fixture/shrunk-targets.log"
printf 'SHRUNK_TARGETS_RC=%s\n' "$shrunk_targets_rc"
cp "$fixture/zGlobals.cpp.saved" "$fixture/runtime/src/Heap/z/zGlobals.cpp"

# Mode matrix: defer executes only C++; only prepares a native fixture without
# executing the CPP suite, then runs language entries. Default remains combined.
printf '#!/usr/bin/env bash\n' >"$fixture/bin/nm"
python3 "$ROOT/runtime/tests/gc_unit/testable_product_hooks.py" --source "$ROOT/runtime/src" |
  sed -n 's/^TESTABLE_PRODUCT_HOOK_TARGET=\([^ ]*\) .*/\1/p' |
  while read -r hook; do
    if [[ "$hook" == *::* ]]; then
      printf 'echo "00000000 T MapleRuntime::%s()@@CANGJIE"\n' "$hook"
    else
      printf 'echo "00000000 B MapleRuntime::%s@@CANGJIE"\n' "$hook"
    fi
  done >>"$fixture/bin/nm"
printf '#!/usr/bin/env bash\nexit 0\n' >"$fixture/sdk/bin/cjc"
chmod +x "$fixture/sdk/bin/cjc"
mkdir -p "$fixture/sdk/third_party/llvm/bin" "$fixture/sdk/lib/linux_x86_64_cjnative"
printf 'fixture llc\n' >"$fixture/sdk/third_party/llvm/bin/llc"
printf 'fixture opt\n' >"$fixture/sdk/third_party/llvm/bin/opt"
printf 'fixture std\n' >"$fixture/sdk/lib/linux_x86_64_cjnative/libcangjie-std-core.a"
printf '#!/usr/bin/env bash\ngrep -Fqx "NATIVE_FIXTURE_OUT=$GC_UNIT_OUT" "$GC_UNIT_OUT/cj_gc_unit" || exit 2\necho SEGMENTED_ARRAY_MANAGED >>"${GC_UNIT_GATE_TRACE:?}"\nexit 0\n' \
  >"$fixture/runtime/tests/gc_unit/run_segmented_array_managed.sh"
chmod +x "$fixture/runtime/tests/gc_unit/run_segmented_array_managed.sh"
touch "$fixture/lib/libcangjie-runtime.so"

PATH="$fixture/bin:$PATH" MRT_GC_UNIT_OHOS_HOST=1 GC_UNIT_GATE_TRACE="$fixture/defer.trace" GC_UNIT_OUT="$fixture/defer-out" \
  GC_UNIT_GATE_CONTRACT_SELFTEST=1 GC_UNIT_GATE_LANGUAGE_TESTS=defer \
  GCV2_RUNTIME_LIB_DIR="$fixture/lib" GC_UNIT_GATE_STATUS="$fixture/defer.status" \
  bash "$fixture/runtime/tests/gc_unit/gate_gc_unit.sh" >"$fixture/defer.log" 2>&1
[[ "$(cat "$fixture/defer.trace")" == CPP_SUITE ]]
/usr/bin/grep -qx 'LANGUAGE_TESTS=LANGUAGE_DEFERRED' "$fixture/defer.status"

set +e
PATH="$fixture/bin:$PATH" GC_UNIT_GATE_TRACE="$fixture/only-missing.trace" \
  GC_UNIT_OUT="$fixture/only-missing-out" GC_UNIT_GATE_CONTRACT_SELFTEST=1 \
  GC_UNIT_GATE_LANGUAGE_TESTS=only GCV2_RUNTIME_LIB_DIR="$fixture/lib" \
  GC_UNIT_GATE_STATUS="$fixture/only-missing.status" \
  bash "$fixture/runtime/tests/gc_unit/gate_gc_unit.sh" >"$fixture/only-missing.log" 2>&1
only_missing_rc=$?
set -e
[[ "$only_missing_rc" -eq 2 ]]
/usr/bin/grep -qx 'REASON=LANGUAGE_SDK_MISSING' "$fixture/only-missing.status"

PATH="$fixture/bin:$PATH" MRT_GC_UNIT_OHOS_HOST=ON GC_UNIT_GATE_TRACE="$fixture/only.trace" GC_UNIT_OUT="$fixture/only-out" \
  GC_UNIT_GATE_CONTRACT_SELFTEST=1 GC_UNIT_GATE_LANGUAGE_TESTS=only \
  GC_UNIT_BUILD_SDK="$fixture/sdk" GC_UNIT_LANGUAGE_SDK="$fixture/sdk" CJC="$fixture/sdk/bin/cjc" \
  GCV2_RUNTIME_LIB_DIR="$fixture/lib" GC_UNIT_GATE_STATUS="$fixture/only.status" \
  bash "$fixture/runtime/tests/gc_unit/gate_gc_unit.sh" >"$fixture/only.log" 2>&1
echo "LANGUAGE_ENTRY_ASSERT mode=only trace=$(paste -sd, "$fixture/only.trace")"
[[ "$(cat "$fixture/only.trace")" == $'NATIVE_FIXTURE_BUILD\nFINALIZER_TRIGGER\nPHASE_ENTRY_TRIGGER\nSEGMENTED_ARRAY_MANAGED' ]]
/usr/bin/grep -qx 'LANGUAGE_TESTS=LANGUAGE_DONE' "$fixture/only.status"

PATH="$fixture/bin:$PATH" GC_UNIT_GATE_TRACE="$fixture/all.trace" GC_UNIT_OUT="$fixture/all-out" \
  GC_UNIT_GATE_CONTRACT_SELFTEST=1 GC_UNIT_BUILD_SDK="$fixture/sdk" GC_UNIT_LANGUAGE_SDK="$fixture/sdk" CJC="$fixture/sdk/bin/cjc" \
  GCV2_RUNTIME_LIB_DIR="$fixture/lib" GC_UNIT_GATE_STATUS="$fixture/all.status" \
  bash "$fixture/runtime/tests/gc_unit/gate_gc_unit.sh" >"$fixture/all.log" 2>&1
[[ "$(cat "$fixture/all.trace")" == $'CPP_SUITE\nFINALIZER_TRIGGER\nPHASE_ENTRY_TRIGGER\nSEGMENTED_ARRAY_MANAGED' ]]
/usr/bin/grep -qx 'LANGUAGE_TESTS=LANGUAGE_DONE' "$fixture/all.status"

# Missing compilers must fail both C++ completion paths. A stamped C++ PASS
# does not supply language evidence, even when it came from a full run.
for source in fresh cache; do
  out="$fixture/no-cjc-$source-out"
  mkdir -p "$out"
  if [[ "$source" == cache ]]; then
    PATH="$fixture/bin:$PATH" GC_UNIT_BUILD_SDK="$fixture/sdk" GC_UNIT_LANGUAGE_SDK="$fixture/sdk" CJC="$fixture/sdk/bin/cjc" \
      GC_UNIT_GATE_TRACE="$fixture/no-cjc-seed.trace" \
      GC_UNIT_OUT="$out" GC_UNIT_GATE_CONTRACT_SELFTEST=1 \
      GCV2_RUNTIME_LIB_DIR="$fixture/lib" GC_UNIT_GATE_STATUS="$fixture/no-cjc-seed.status" \
      bash "$fixture/runtime/tests/gc_unit/gate_gc_unit.sh" >"$fixture/no-cjc-seed.log" 2>&1
  fi
  set +e
  PATH="$fixture/bin:$PATH" CJC="$fixture/missing-cjc" GC_UNIT_GATE_TRACE="$fixture/no-cjc-$source.trace" \
    GC_UNIT_OUT="$out" GC_UNIT_GATE_CONTRACT_SELFTEST=1 \
    GCV2_RUNTIME_LIB_DIR="$fixture/lib" GC_UNIT_GATE_STATUS="$fixture/no-cjc-$source.status" \
    bash "$fixture/runtime/tests/gc_unit/gate_gc_unit.sh" >"$fixture/no-cjc-$source.log" 2>&1
  missing_rc=$?
  set -e
  echo "LANGUAGE_MISSING_ASSERT source=$source rc=$missing_rc"
  [[ $missing_rc -eq 2 ]]
  /usr/bin/grep -qx 'GATE=FAIL' "$fixture/no-cjc-$source.status"
  /usr/bin/grep -qx 'REASON=NO_CJC' "$fixture/no-cjc-$source.status"
  /usr/bin/grep -qx "CPP_SUITE_SOURCE=${source^^}" "$fixture/no-cjc-$source.status"
done

# The identity must describe the components actually selected, and changing
# any embedded compiler/std input must execute the language consumers again.
for component in cjc llc opt std; do
  case "$component" in
    cjc) file=bin/cjc; key=CJC_SHA256 ;;
    llc) file=third_party/llvm/bin/llc; key=LLC_SHA256 ;;
    opt) file=third_party/llvm/bin/opt; key=OPT_SHA256 ;;
    std) file=lib/linux_x86_64_cjnative/libcangjie-std-core.a; key=STD_SHA256 ;;
  esac
  previous=$(sed -n "s/^$key=//p" "$fixture/all.status")
  printf '\n# identity change\n' >>"$fixture/sdk/$file"
  rm -f "$fixture/all.trace"
  PATH="$fixture/bin:$PATH" GC_UNIT_GATE_TRACE="$fixture/all.trace" GC_UNIT_OUT="$fixture/all-out" \
    GC_UNIT_GATE_CONTRACT_SELFTEST=1 GC_UNIT_BUILD_SDK="$fixture/sdk" GC_UNIT_LANGUAGE_SDK="$fixture/sdk" CJC="$fixture/sdk/bin/cjc" \
    GCV2_RUNTIME_LIB_DIR="$fixture/lib" GC_UNIT_GATE_STATUS="$fixture/all.status" \
    bash "$fixture/runtime/tests/gc_unit/gate_gc_unit.sh" >"$fixture/all-$component.log" 2>&1
  actual=$(sed -n "s/^$key=//p" "$fixture/all.status")
  echo "LANGUAGE_IDENTITY_ASSERT component=$component previous=$previous actual=$actual"
  [[ "$actual" =~ ^[0-9a-f]{64}$ && "$actual" != "$previous" ]]
  if [[ "$component" != std ]]; then
    [[ "$actual" == "$(sha256sum "$fixture/sdk/$file" | awk '{print $1}')" ]]
  fi
  echo "LANGUAGE_REEXEC_ASSERT component=$component trace=$(test ! -f "$fixture/all.trace" || paste -sd, "$fixture/all.trace")"
  [[ "$(cat "$fixture/all.trace" 2>/dev/null || true)" == $'NATIVE_FIXTURE_BUILD\nFINALIZER_TRIGGER\nPHASE_ENTRY_TRIGGER\nSEGMENTED_ARRAY_MANAGED' ]]
  /usr/bin/grep -qx 'CPP_SUITE_SOURCE=CACHE' "$fixture/all.status"
  /usr/bin/grep -qx 'LANGUAGE_TESTS=LANGUAGE_DONE' "$fixture/all.status"
done
rm -f "$fixture/all.trace"
PATH="$fixture/bin:$PATH" GC_UNIT_GATE_TRACE="$fixture/all.trace" GC_UNIT_OUT="$fixture/all-out" \
  GC_UNIT_GATE_CONTRACT_SELFTEST=1 GC_UNIT_BUILD_SDK="$fixture/sdk" GC_UNIT_LANGUAGE_SDK="$fixture/sdk" CJC="$fixture/sdk/bin/cjc" \
  GCV2_RUNTIME_LIB_DIR="$fixture/lib" GC_UNIT_GATE_STATUS="$fixture/all.status" \
  bash "$fixture/runtime/tests/gc_unit/gate_gc_unit.sh" >"$fixture/all-cached.log" 2>&1
[[ ! -f "$fixture/all.trace" ]]
/usr/bin/grep -qx 'REASON=CACHED_PASS' "$fixture/all.status"
echo 'LANGUAGE_CACHE_ASSERT unchanged=cache changed=fresh'

# Identity collection must not allow an incomplete SDK or a missing compiler
# host to reach a managed consumer. Both all and only use the same binding.
for mode in all only; do
  set +e
  PATH="$fixture/bin:$PATH" GC_UNIT_GATE_CONTRACT_SELFTEST=1 \
    GC_UNIT_GATE_LANGUAGE_TESTS="$mode" GC_UNIT_OUT="$fixture/host-missing-$mode" \
    GC_UNIT_GATE_TRACE="$fixture/host-missing-$mode.trace" \
    GC_UNIT_BUILD_SDK="$fixture/sdk" GC_UNIT_LANGUAGE_SDK="$fixture/sdk" CJC="$fixture/sdk/bin/cjc" \
    GC_UNIT_CJC_RUNTIME_LIB_DIR="$fixture/missing-host" \
    GCV2_RUNTIME_LIB_DIR="$fixture/lib" GC_UNIT_GATE_STATUS="$fixture/host-missing-$mode.status" \
    bash "$fixture/runtime/tests/gc_unit/gate_gc_unit.sh" >"$fixture/host-missing-$mode.log" 2>&1
  host_rc=$?
  set -e
  echo "LANGUAGE_HOST_ASSERT mode=$mode rc=$host_rc"
  [[ "$host_rc" -eq 2 ]]
  /usr/bin/grep -qx 'REASON=LANGUAGE_HOST_RUNTIME_MISSING' "$fixture/host-missing-$mode.status"
done

# The bounded stack-overflow recovery arm's two files are a precondition of the
# gate, not an optional extra: a gate that silently skipped the arm because the
# product entry it measures is absent would report a pass it never earned.
mv "$fixture/runtime/tests/gc_unit/so_reentry_probe.cpp" "$fixture/so_reentry_probe.cpp"
set +e
PATH="$fixture/bin:$PATH" GC_UNIT_GATE_CONTRACT_SELFTEST=1 \
  GC_UNIT_GATE_LANGUAGE_TESTS=defer GC_UNIT_OUT="$fixture/so-reentry-missing-out" \
  GCV2_RUNTIME_LIB_DIR="$fixture/lib" GC_UNIT_GATE_STATUS="$fixture/so-reentry-missing.status" \
  bash "$fixture/runtime/tests/gc_unit/gate_gc_unit.sh" >"$fixture/so-reentry-missing.log" 2>&1
so_reentry_missing_rc=$?
set -e
echo "SO_REENTRY_MISSING_ASSERT rc=$so_reentry_missing_rc"
[[ $so_reentry_missing_rc -eq 2 ]]
/usr/bin/grep -q 'missing bounded stack-overflow recovery test' "$fixture/so-reentry-missing.log"
mv "$fixture/so_reentry_probe.cpp" "$fixture/runtime/tests/gc_unit/so_reentry_probe.cpp"

# A completed tally cannot override the process status, and even a successful
# process must have executed a nonempty suite. Run the real gate with controlled
# runner outputs; each arm has its own output directory to force fresh execution.
cp "$fixture/runtime/tests/gc_unit/run_standalone.sh" "$fixture/saved-runner.sh"
contract_failures=0
for arm in normal empty_success empty_failure process_failure timeout; do
  tests=1; suite_rc=0; expected_rc=0; expected_reason=LANGUAGE_DEFERRED
  case "$arm" in
    empty_success) tests=0; expected_rc=3; expected_reason=CPP_SUITE_EMPTY ;;
    empty_failure) tests=0; suite_rc=1; expected_rc=1; expected_reason=CPP_SUITE_EXIT_FAILURE ;;
    timeout) suite_rc=124; expected_rc=6; expected_reason=CPP_SUITE_TIMEOUT ;;
    process_failure) suite_rc=7; expected_rc=1; expected_reason=CPP_SUITE_EXIT_FAILURE ;;
  esac
  cat >"$fixture/runtime/tests/gc_unit/run_standalone.sh" <<RUNNER
#!/usr/bin/env bash
# test_x.cpp
printf '[========] $tests tests: $tests passed, 0 failed\n' >"\$GC_UNIT_TALLY_FILE"
if [[ "$arm" == process_failure || "$arm" == timeout ]]; then
  echo "other VM child exit diagnostic" >"\$GC_UNIT_OUT/other_vm_exit.log"
  echo "GC_UNIT_OTHER_VM_EXIT_RC=7"
  echo 1 >"\$GC_UNIT_OUT/teardown-live.rc"
  echo "expected live control" >"\$GC_UNIT_OUT/teardown-live.log"
  echo 0 >"\$GC_UNIT_OUT/teardown-aggregate.rc"
  echo "GC_UNIT_OTHER_VM_TEARDOWN_RC=0"
fi
exit $suite_rc
RUNNER
  set +e
  PATH="$fixture/bin:$PATH" GC_UNIT_GATE_CONTRACT_SELFTEST=1 \
    GC_UNIT_GATE_LANGUAGE_TESTS=defer GC_UNIT_OUT="$fixture/completion-$arm" \
    GCV2_RUNTIME_LIB_DIR="$fixture/lib" GC_UNIT_GATE_STATUS="$fixture/completion-$arm.status" \
    bash "$fixture/runtime/tests/gc_unit/gate_gc_unit.sh" >"$fixture/completion-$arm.log" 2>&1
  gate_rc=$?
  set -e
  reason=$(sed -n 's/^REASON=//p' "$fixture/completion-$arm.status")
  echo "COMPLETION_ASSERT arm=$arm suite_rc=$suite_rc tests=$tests gate_rc=$gate_rc reason=$reason expected_rc=$expected_rc expected_reason=$expected_reason"
  if [[ "$gate_rc" != "$expected_rc" || "$reason" != "$expected_reason" ]]; then
    echo "COMPLETION_FAIL arm=$arm"
    contract_failures=$((contract_failures + 1))
  fi
  if [[ "$arm" == process_failure || "$arm" == timeout ]]; then
    if ! /usr/bin/grep -Fxq 'other VM child exit diagnostic' "$fixture/completion-$arm.log"; then
      echo "DIAGNOSTIC_ASSERT_FAIL arm=$arm missing other_vm_exit.log detail" >&2
      contract_failures=$((contract_failures + 1))
    fi
    if /usr/bin/grep -Fxq 'expected live control' "$fixture/completion-$arm.log"; then
      echo "DIAGNOSTIC_ASSERT_FAIL arm=$arm reported accepted live control" >&2
      contract_failures=$((contract_failures + 1))
    fi
  fi
done

# Reproduce the output order of standalone: teardown rejects the exited
# phase, then the real parallel runner prints 32 passing cases and exits 0.
cat >"$fixture/bin/Main" <<'CASES'
#!/usr/bin/env bash
if [[ "$1" == --gtest_list_tests ]]; then
  echo "${0##*/}."
  printf '  Case%s\n' {1..16}
  exit 0
fi
name=${1#--gtest_filter=}
printf '[  RUN   ] %s\n[  PASS  ] %s\n' "$name" "$name"
echo '[========] 1 tests: 1 passed, 0 failed' >"$GC_UNIT_TALLY_FILE"
CASES
chmod +x "$fixture/bin/Main"
ln -s Main "$fixture/bin/Publication"
cp "$ROOT/runtime/tests/gc_unit/run_parallel_tests.sh" "$fixture/runtime/tests/gc_unit/"
cat >"$fixture/runtime/tests/gc_unit/run_standalone.sh" <<'RUNNER'
#!/usr/bin/env bash
# test_x.cpp
set -eu
src=$(dirname "$0")
echo 'GC_UNIT_OTHER_VM_EXIT_RC=0'
echo 'healthy other VM output' >"$GC_UNIT_OUT/other_vm_exit.log"
echo 'exited probe detail: unexpected clear word' >"$GC_UNIT_OUT/teardown-exited.log"
echo 1 >"$GC_UNIT_OUT/teardown-exited.rc"
echo 'TEARDOWN_RECORDS_REJECT exited: rc=1, expected=0'
echo 'TEARDOWN_CONSTRUCT_EXITED_RC=1'
echo 'ASSERT_TEARDOWN_BEFORE_SENTINEL samples=1 PASS'
echo 'GC_UNIT_OTHER_VM_TEARDOWN_RC=1'
echo 1 >"$GC_UNIT_OUT/teardown-aggregate.rc"
GC_UNIT_TEST_FILTER= GC_UNIT_MAIN_ENV= GC_UNIT_TEST_TIMEOUT=10 GC_UNIT_JOBS=2 bash "$src/run_parallel_tests.sh" "$(command -v Main)" "$(command -v Publication)" \
  "$GC_UNIT_OUT" "$GCV2_RUNTIME_LIB_DIR"
exit 1
RUNNER
diag_rc=0
PATH="$fixture/bin:$PATH" GC_UNIT_GATE_CONTRACT_SELFTEST=1 \
  GC_UNIT_GATE_LANGUAGE_TESTS=defer GC_UNIT_OUT="$fixture/diag-out" \
  GCV2_RUNTIME_LIB_DIR="$fixture/lib" GC_UNIT_GATE_STATUS="$fixture/diag.status" \
  bash "$fixture/runtime/tests/gc_unit/gate_gc_unit.sh" >"$fixture/diag.stdout" 2>"$fixture/diag.stderr" || diag_rc=$?
[[ $diag_rc == 1 ]]
/usr/bin/grep -Fxq '[  PASSED  ] 32 tests.' "$fixture/diag.stdout"
/usr/bin/grep -Fq 'GC_UNIT_RUN_DONE rc=0 main_rc=0 publication_rc=0' "$fixture/diag.stdout"
/usr/bin/grep -Fxq 'REASON=CPP_SUITE_EXIT_FAILURE' "$fixture/diag.status"
for line in 'GC_UNIT_OTHER_VM_EXIT_RC=0' 'GC_UNIT_OTHER_VM_TEARDOWN_RC=1' \
    'TEARDOWN_RECORDS_REJECT exited: rc=1, expected=0' 'TEARDOWN_CONSTRUCT_EXITED_RC=1' \
    'ASSERT_TEARDOWN_BEFORE_SENTINEL samples=1 PASS' 'exited probe detail: unexpected clear word'; do
  if ! /usr/bin/grep -Fxq "$line" "$fixture/diag.stderr"; then
    echo "DIAGNOSTIC_ASSERT_FAIL missing from gate stderr: $line" >&2
    contract_failures=$((contract_failures + 1))
  fi
done
if /usr/bin/grep -Fq 'healthy other VM output' "$fixture/diag.stderr"; then exit 1; fi
mv "$fixture/saved-runner.sh" "$fixture/runtime/tests/gc_unit/run_standalone.sh"
[[ $contract_failures -eq 0 ]]
echo "DIAGNOSTIC_ASSERT_PASS gate_rc=$diag_rc parallel_pass=32 markers_and_phase_detail=visible"
