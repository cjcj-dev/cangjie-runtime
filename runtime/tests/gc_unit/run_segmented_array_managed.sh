#!/usr/bin/env bash
# Managed construction plus externally driven native full/young init windows.
# The native windows do not certify a managed-stack initialization window.
set -euo pipefail

ROOT="${GC_UNIT_SOURCE_ROOT:-$(cd "$(dirname "$0")/../../.." && pwd)}"
SRC="$(dirname "$0")/segmented_array_managed.cj"
OUT="${GC_UNIT_OUT:-$ROOT/runtime/tests/gc_unit/build_standalone}"
RUNTIME_LIB_DIR="${GCV2_RUNTIME_LIB_DIR:?set GCV2_RUNTIME_LIB_DIR}"
source "$(dirname "$0")/language_toolchain.sh"
gc_unit_language_admit
gc_unit_language_environment
MODE="${1:-construct}"

case "$MODE" in
  both|full|young|construct) ;;
  *)
    echo "usage: $0 [construct|both|full|young]" >&2
    exit 2
    ;;
esac

if [[ ! -f "$RUNTIME_LIB_DIR/libcangjie-runtime.so" ]]; then
  echo "SEGMENTED_ARRAY_MANAGED_FAIL: missing product runtime in $RUNTIME_LIB_DIR" >&2
  exit 2
fi

mkdir -p "$OUT"
# Check build facts before any native ELF is listed or executed. construct
# remains the language-only allocation/checksum fixture.
if [[ "$MODE" != construct ]]; then
  python3 - "$OUT" "$RUNTIME_LIB_DIR" "$ROOT" "${GCV2_RUNTIME_OUTPUT_ROOT:-$RUNTIME_LIB_DIR/../..}" <<'PYFIXTURE'
import hashlib, json, os, sys
from pathlib import Path
out, library, root, output = map(Path, sys.argv[1:])
elf = out / 'cj_gc_unit'

def reject(reason, detail):
    print(f'SEGMENTED_EXTERNAL_FIXTURE_{reason} {detail}', file=sys.stderr)
    sys.exit(2)

if not elf.is_file() or not os.access(elf, os.X_OK):
    reject('MISSING', f'elf={elf}')
try:
    hashes = {}
    for line in (out / 'test-artifacts.sha256').read_text().splitlines():
        digest, name = line.split(maxsplit=1)
        path = Path(name).resolve()
        if path in hashes:
            raise ValueError('duplicate artifact path')
        hashes[path] = digest
    recipe = json.loads((out / 'main-build-recipe.json').read_text())
except (OSError, ValueError) as error:
    reject('FACTS_MISSING', str(error))
for path in (elf, library / 'libcangjie-runtime.so', library / 'libboundscheck.so'):
    try:
        expected = hashes[path.resolve()]
        actual = hashlib.sha256(path.read_bytes()).hexdigest()
    except (OSError, KeyError) as error:
        reject('FACTS_MISSING', str(error))
    if expected != actual:
        reject('ELF_MISMATCH' if path == elf else 'SO_MISMATCH', f'path={path}')
try:
    # product_test_configuration is zx ESM on this base (cjcj#883); the .py
    # entry is only an exec shim, so query the CLI instead of importing it.
    import subprocess
    product = subprocess.run(['node', os.path.realpath(root / 'runtime/tests/gc_unit/product_test_configuration.mjs'),
                              str(root / 'runtime'), str(library), str(output), '--with-debug'],
                             capture_output=True, text=True)
    if product.returncode:
        raise ValueError(product.stderr.strip() or f'product configuration rc={product.returncode}')
    testable, gcunit, ohos, ndebug, debug = map(int, product.stdout.split())
    compiler, flags = recipe['compiler'], recipe['flags']
    if (not isinstance(compiler, list) or not isinstance(flags, list) or
            not all(isinstance(arg, str) for arg in compiler + flags)):
        raise ValueError('native compile arguments must be string lists')
    flags = compiler[1:] + flags
    def enabled(name):
        return int('-D' + name in flags or '-D' + name + '=1' in flags)
    actual = tuple(enabled(name) for name in (
        'MRT_TESTABLE_INTERNALS', 'MRT_PRODUCT_TESTABLE_INTERNALS',
        'MRT_GC_UNIT_TESTS', 'NDEBUG', 'MRT_DEBUG'))
    expected = (testable, testable, gcunit, ndebug, debug)
    if (Path(recipe['library']).resolve() != library.resolve() or
            actual != expected or not testable or ohos):
        reject('CONFIGURATION_MISMATCH', f'flags={actual} product={expected} ohos={ohos}')
except (OSError, ValueError, KeyError, TypeError) as error:
    reject('CONFIGURATION_MISMATCH', str(error))
print(f'SEGMENTED_EXTERNAL_FIXTURE_IDENTITY_OK elf={elf} library={library}')
PYFIXTURE
fi
BIN="$OUT/segmented_array_managed"
BUILD_LOG="$OUT/segmented_array_managed.build.log"
FULL_LOG="$OUT/segmented_array_managed.full.log"
YOUNG_LOG="$OUT/segmented_array_managed.young.log"
SDK_RUNTIME="${CANGJIE_HOME:-}/runtime/lib/linux_x86_64_cjnative"
SDK_TOOLS="${CANGJIE_HOME:-}/tools/lib"
SDK_LLVM="${CANGJIE_HOME:-}/third_party/llvm/lib"

LD_LIBRARY_PATH="${GC_UNIT_CJC_RUNTIME_LIB_DIR:?set GC_UNIT_CJC_RUNTIME_LIB_DIR to the compiler host runtime}:$SDK_TOOLS:$SDK_LLVM${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
  gc_unit_language_compile "$SRC" -O0 --static-std -o "$BIN" >"$BUILD_LOG" 2>&1

# The language fixture retains its real compiler allocation/checksum coverage.
set +e
LD_LIBRARY_PATH="$RUNTIME_LIB_DIR:$SDK_RUNTIME${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
  MRT_LOG_LEVEL=e cjGCInterval=3600s cjHeapSize=64MB \
  timeout 60s "$BIN" >"$OUT/segmented_array_managed.construct.log" 2>&1
construct_rc=$?
set -e
test "$construct_rc" = 0
/usr/bin/grep -q '^SEGMENTED_ARRAY_MANAGED_FIXTURE_OK checksum=37$' "$OUT/segmented_array_managed.construct.log"
echo "SEGMENTED_ARRAY_CONSTRUCT_OK rc=$construct_rc"

# The product has no test-mode GC request or fprintf hook. Consume the native
# external fixture built by the same standalone invocation and selected SO.
# Controller authorization: #1318 advisor 20260929T185603Z.
run_external_window() {
  local mode=$1 filter=$2 log=$3
  local expected_mode=8
  if [[ "$mode" == young ]]; then expected_mode=4; fi
  local elf="$OUT/cj_gc_unit"
  if [[ ! -x "$elf" ]]; then
    echo "SEGMENTED_EXTERNAL_FIXTURE_MISSING elf=$elf" >&2
    return 2
  fi
  local rc
  rm -f "$log" "$log.tally"
  set +e
  LD_LIBRARY_PATH="$RUNTIME_LIB_DIR${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
    MRT_LOG_LEVEL=e cjGCInterval=3600s GC_UNIT_TALLY_FILE="$log.tally" \
    timeout 60s "$elf" --gtest_filter="$filter" >"$log" 2>&1
  rc=$?
  set -e
  if [[ "$rc" -ne 0 ]]; then
    echo "SEGMENTED_EXTERNAL_WINDOW_FAILURE mode=$mode rc=$rc" >&2
    return "$rc"
  fi
  if ! /usr/bin/grep -Fqx "[  RUN   ] $filter" "$log" ||
     ! /usr/bin/grep -Fqx "GC_UNIT_OTHER_VM_OKIDOKI $filter" "$log" ||
     ! /usr/bin/grep -q "^SEGMENTED_RESULT_TARGET mode=$expected_mode .*mismatches=0 .*gc=1 header=1" "$log" ||
     ! /usr/bin/grep -Fqx 'SEGMENTED_PASSES=2' "$log" ||
     ! /usr/bin/grep -Fqx '[========] 1 tests: 1 passed, 0 failed' "$log.tally" ||
     [[ $(wc -l <"$log.tally") -ne 1 ]]; then
    echo "SEGMENTED_EXTERNAL_WINDOW_RESULT_MISMATCH mode=$mode filter=$filter" >&2
    return 1
  fi
  echo "SEGMENTED_ARRAY_NATIVE_WINDOW_OK mode=$mode rc=$rc"
}
if [[ "$MODE" == both || "$MODE" == full ]]; then
  run_external_window full SegmentedArrayInit.EpochFlipRestartsAndRewritesPublishedBlock "$FULL_LOG"
fi
if [[ "$MODE" == both || "$MODE" == young ]]; then
  run_external_window young SegmentedArrayInit.YoungGcRepairsIncompleteArrayRoot "$YOUNG_LOG"
fi
