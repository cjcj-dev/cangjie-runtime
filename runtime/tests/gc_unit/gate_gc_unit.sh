#!/usr/bin/env bash
# GC unit gate: the C++ suite fails closed; language-level tests normally run
# in the same invocation.  A source build may defer them until its matching std
# exists, but that is recorded separately and must later become LANGUAGE_DONE.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../../.." && pwd)"
SRC="$ROOT/runtime/tests/gc_unit"
SCRIPT="$SRC/run_standalone.sh"
FINALIZER_SCRIPT="$SRC/run_finalizer_trigger.sh"
PHASE_ENTRY_SCRIPT="$SRC/run_phase_entry_trigger.sh"
SEGMENTED_MANAGED_SCRIPT="$SRC/run_segmented_array_managed.sh"
SO_REENTRY_SCRIPT="$SRC/run_so_reentry_bounded.sh"
STATUS_FILE="${GC_UNIT_GATE_STATUS:-}"
if [[ -z "$STATUS_FILE" && -n "${GCV2_RUNTIME_LIB_DIR:-}" ]]; then
  STATUS_FILE="$GCV2_RUNTIME_LIB_DIR/gc_unit_gate.status"
elif [[ -z "$STATUS_FILE" && -n "${GCV2_RUNTIME_CONFIG:-}" ]]; then
  STATUS_FILE="$ROOT/runtime/output/temp/$GCV2_RUNTIME_CONFIG/gc_unit_gate.status"
fi
STATUS_FILE="${STATUS_FILE:-$ROOT/runtime/output/gc_unit_gate.status}"
LANGUAGE_TEST_MODE="${GC_UNIT_GATE_LANGUAGE_TESTS:-all}"
# One wall bound for every native build/run this gate starts (see the C++ suite below).
GC_UNIT_TIMEOUT="${GC_UNIT_TIMEOUT:-600}"
EVIDENCE_ROOT="${GC_UNIT_OUT:-$SRC/build_standalone}"
mkdir -p "$EVIDENCE_ROOT/gate-runs"
EVIDENCE_ROOT="$(cd "$EVIDENCE_ROOT" && pwd)"
export GC_UNIT_OUT
GC_UNIT_OUT="$(mktemp -d "$EVIDENCE_ROOT/gate-runs/run.XXXXXXXXXX")"
LATEST_STATUS_FILE="$STATUS_FILE"
STATUS_FILE="$GC_UNIT_OUT/gate.status"
export GC_UNIT_EVIDENCE_TALLY_MIRROR="${GC_UNIT_TALLY_FILE:-}"
export GC_UNIT_EVIDENCE_OHOS_MIRROR="${GC_UNIT_OHOS_HOST_RECEIPT:-}"
export GC_UNIT_TALLY_FILE="$GC_UNIT_OUT/gate_tally.txt"
export GC_UNIT_OHOS_HOST_RECEIPT="$GC_UNIT_OUT/ohos_host.receipt"
export SIGNAL_TEST_OUTPUT="$GC_UNIT_OUT/so-reentry"
python3 "$SRC/gate_evidence.py" begin "$EVIDENCE_ROOT" "$GC_UNIT_OUT"
exec 3>&1 4>&2
mkfifo "$GC_UNIT_OUT/stdout.pipe" "$GC_UNIT_OUT/stderr.pipe"
tee "$GC_UNIT_OUT/gate.stdout.log" <"$GC_UNIT_OUT/stdout.pipe" >&3 &
STDOUT_TEE_PID=$!
tee "$GC_UNIT_OUT/gate.stderr.log" <"$GC_UNIT_OUT/stderr.pipe" >&4 &
STDERR_TEE_PID=$!
exec >"$GC_UNIT_OUT/stdout.pipe" 2>"$GC_UNIT_OUT/stderr.pipe"

GATE_STATE=FAIL
GATE_PHASE=entry
CPP_RUNNER_RC=NOT_RUN
OHOS_RUNNER_RC=NOT_RUN
FINALIZER_RUNNER_RC=NOT_RUN
PHASE_ENTRY_RUNNER_RC=NOT_RUN
SO_REENTRY_RUNNER_RC=NOT_RUN
SEGMENTED_RUNNER_RC=NOT_RUN
SEGMENTED_FIXTURE_RUNNER_RC=NOT_RUN
CPP_SUITE_STATE=NOT_RUN
CPP_SUITE_SOURCE=NOT_RUN
LANGUAGE_TESTS_STATE=NOT_RUN
FINALIZER_STATE=NOT_RUN
FINALIZER_SOURCE=NOT_RUN
PHASE_ENTRY_STATE=NOT_RUN
PHASE_ENTRY_SOURCE=NOT_RUN
SEGMENTED_MANAGED_STATE=NOT_RUN
SO_REENTRY_STATE=NOT_RUN
SO_REENTRY_SOURCE=NOT_RUN
SO_REENTRY_CAN_RUN=0
SEGMENTED_MANAGED_SOURCE=NOT_RUN
SEGMENTED_MANAGED_CAN_RUN=0
OHOS_HOST_STATE=NOT_RUN
OHOS_HOST_SOURCE=NOT_RUN
OHOS_HOST_FILTERS=0
STATUS_REASON=UNEXPECTED_EXIT
TESTABLE_INTERNALS="${MRT_TESTABLE_INTERNALS:-0}"
RUNTIME_CONFIG_ID="${GCV2_RUNTIME_CONFIG:-explicit-lib-dir}"
RUNTIME_CONFIG_SIGNATURE=unrecorded
RUNTIME_SHA256=unrecorded
BOUNDSCHECK_SHA256=unrecorded
LANGUAGE_SDK=unrecorded
CJC_SHA256=unrecorded
LLC_SHA256=unrecorded
OPT_SHA256=unrecorded
STD_SHA256=unrecorded
STD_CORE_SHA256=unrecorded
CJC_RUNTIME_SHA256=unrecorded
RUNTIME_COMMIT=unrecorded
GC_UNIT_LANGUAGE_IDENTITY=unrecorded
LANGUAGE_ADMISSION_REASON=LANGUAGE_NOT_ADMITTED

write_status() {
  local status_dir tmp
  status_dir="$(dirname "$STATUS_FILE")"
  mkdir -p "$status_dir"
  tmp="$STATUS_FILE.tmp.$$"
  {
    echo "SCHEMA_VERSION=1"
    echo "PHASE=$GATE_PHASE"
    echo "CPP_RUNNER_RC=$CPP_RUNNER_RC"
    echo "OHOS_RUNNER_RC=$OHOS_RUNNER_RC"
    echo "FINALIZER_RUNNER_RC=$FINALIZER_RUNNER_RC"
    echo "PHASE_ENTRY_RUNNER_RC=$PHASE_ENTRY_RUNNER_RC"
    echo "SO_REENTRY_RUNNER_RC=$SO_REENTRY_RUNNER_RC"
    echo "SEGMENTED_RUNNER_RC=$SEGMENTED_RUNNER_RC"
    echo "SEGMENTED_FIXTURE_RUNNER_RC=$SEGMENTED_FIXTURE_RUNNER_RC"
    echo "RUN_ID=$(basename "$GC_UNIT_OUT")"
    echo "EVIDENCE_DIR=$GC_UNIT_OUT"
    echo "GATE=$GATE_STATE"
    echo "LANGUAGE_TEST_MODE=$LANGUAGE_TEST_MODE"
    echo "LANGUAGE_TESTS=$LANGUAGE_TESTS_STATE"
    echo "CPP_SUITE=$CPP_SUITE_STATE"
    echo "CPP_SUITE_SOURCE=$CPP_SUITE_SOURCE"
    echo "FINALIZER_TRIGGER=$FINALIZER_STATE"
    echo "FINALIZER_TRIGGER_SOURCE=$FINALIZER_SOURCE"
    echo "PHASE_ENTRY_TRIGGER=$PHASE_ENTRY_STATE"
    echo "PHASE_ENTRY_TRIGGER_SOURCE=$PHASE_ENTRY_SOURCE"
    echo "SO_REENTRY_BOUNDED=$SO_REENTRY_STATE"
    echo "SO_REENTRY_BOUNDED_SOURCE=$SO_REENTRY_SOURCE"
    echo "SO_REENTRY_BOUNDED_CAN_RUN=$SO_REENTRY_CAN_RUN"
    echo "SEGMENTED_ARRAY_MANAGED=$SEGMENTED_MANAGED_STATE"
    echo "SEGMENTED_ARRAY_MANAGED_SOURCE=$SEGMENTED_MANAGED_SOURCE"
    echo "SEGMENTED_ARRAY_MANAGED_CAN_RUN=$SEGMENTED_MANAGED_CAN_RUN"
    echo "OHOS_HOST=$OHOS_HOST_STATE"
    echo "OHOS_HOST_SOURCE=$OHOS_HOST_SOURCE"
    echo "OHOS_HOST_FILTERS=$OHOS_HOST_FILTERS"
    echo "RUNTIME_CONFIG_ID=$RUNTIME_CONFIG_ID"
    echo "RUNTIME_CONFIG_SIGNATURE=$RUNTIME_CONFIG_SIGNATURE"
    echo "RUNTIME_SHA256=$RUNTIME_SHA256"
    echo "BOUNDSCHECK_SHA256=$BOUNDSCHECK_SHA256"
    echo "LANGUAGE_SDK=$LANGUAGE_SDK"
    echo "BUILD_SDK=${GC_UNIT_BUILD_SDK:-unrecorded}"
    echo "TOOLCHAIN_IDENTITY=$GC_UNIT_LANGUAGE_IDENTITY"
    echo "CJC_SHA256=$CJC_SHA256"
    echo "LLC_SHA256=$LLC_SHA256"
    echo "OPT_SHA256=$OPT_SHA256"
    echo "STD_SHA256=$STD_SHA256"
    echo "STD_CORE_SHA256=$STD_CORE_SHA256"
    echo "CJC_RUNTIME_SHA256=$CJC_RUNTIME_SHA256"
    echo "RUNTIME_COMMIT=$RUNTIME_COMMIT"
    echo "REASON=$STATUS_REASON"
  } >"$tmp"
  mv -f "$tmp" "$STATUS_FILE"
  mkdir -p "$(dirname "$LATEST_STATUS_FILE")"
  tmp="$(mktemp "$LATEST_STATUS_FILE.tmp.XXXXXXXXXX")"
  cp "$STATUS_FILE" "$tmp"
  mv -f "$tmp" "$LATEST_STATUS_FILE"
}

on_exit() {
  local rc=$?
  trap - EXIT
  set +e
  write_status
  local evidence_rc=$?
  exec 1>&3 2>&4
  wait "$STDOUT_TEE_PID" || evidence_rc=1
  wait "$STDERR_TEE_PID" || evidence_rc=1
  rm -f "$GC_UNIT_OUT/stdout.pipe" "$GC_UNIT_OUT/stderr.pipe"
  python3 "$SRC/gate_evidence.py" finish "$EVIDENCE_ROOT" "$GC_UNIT_OUT" "$rc" || evidence_rc=1
  if [[ $evidence_rc -ne 0 && $rc -eq 0 ]]; then
    rc=7
    GATE_STATE=FAIL
    STATUS_REASON=EVIDENCE_FAILURE
    write_status
    python3 "$SRC/gate_evidence.py" finish "$EVIDENCE_ROOT" "$GC_UNIT_OUT" "$rc" || true
    echo "GC_UNIT_GATE_FAIL: evidence finalization failed" >&2
  fi
  exit "$rc"
}
trap on_exit EXIT
trap 'STATUS_REASON=SIGNAL_TERM; exit 143' TERM
trap 'STATUS_REASON=SIGNAL_INT; exit 130' INT
STATUS_REASON=STARTED
GATE_STATE=STARTED
write_status
GATE_STATE=FAIL

case "$LANGUAGE_TEST_MODE" in
  all|defer|only) ;;
  *)
    STATUS_REASON=INVALID_LANGUAGE_TEST_MODE
    echo "GC_UNIT_GATE_FAIL: GC_UNIT_GATE_LANGUAGE_TESTS must be all, defer, or only (got '$LANGUAGE_TEST_MODE')" >&2
    exit 2
    ;;
esac

# This check exercises the gate's own contract.  It runs before any skip,
# runtime build, or capability probing so a broken contract cannot be hidden by
# NO_CJC or an explicit skip.  The contract fixture invokes a private copy of
# this gate; its recursion guard is intentionally scoped to that synthetic child
# only.
if [[ "${GC_UNIT_GATE_CONTRACT_SELFTEST:-0}" != "1" ]]; then
  GATE_PHASE=contract
  # The fixture owns both product-shape inputs. The real post-build command
  # exports them, so merely assigning OHOS_HOST=0 still leaked TESTABLE=1 into
  # the fixture's first standalone pair and made that control arm fail early.
  if ! env -u MRT_TESTABLE_INTERNALS -u MRT_GC_UNIT_OHOS_HOST \
      bash "$SRC/test_gate_testable_contract.sh"; then
    echo "GC_UNIT_GATE_FAIL: testable gate contract failed" >&2
    exit 2
  fi
  echo "GATE_TESTABLE_CONTRACT_OK"
  # Invocation ownership is the reason this gate allocates a private evidence
  # directory, so its regression runs here rather than only when asked by hand.
  # The scratch root stays outside this run's evidence directory: a fixture file
  # is not a product artifact and must not enter the archived output manifest.
  mkdir -p "$EVIDENCE_ROOT/selftest-tmp"
  if ! ( cd "$SRC" && TMPDIR="$EVIDENCE_ROOT/selftest-tmp" \
      python3 -m unittest -v test_gate_evidence ); then
    echo "GC_UNIT_GATE_FAIL: gate invocation evidence contract failed" >&2
    exit 2
  fi
  echo "GATE_INVOCATION_EVIDENCE_OK"
  if ! bash "$SRC/test_parallel_runner.sh"; then
    echo "GC_UNIT_GATE_FAIL: parallel runner contract failed" >&2
    exit 2
  fi
  echo "GATE_PARALLEL_RUNNER_CONTRACT_OK"
fi


# Invalidate any previous PASS before doing work.  The EXIT trap covers normal
# failures, but it cannot run after SIGKILL or machine loss; leaving an old PASS
# readable during a new run would let a composition gate accept stale evidence.
STATUS_REASON=STARTED
write_status

if [[ "${GC_UNIT_GATE_SKIP:-0}" == "1" ]]; then
  GATE_STATE=NOT_RUN
  STATUS_REASON=EXPLICIT_SKIP
  echo "GC_UNIT_GATE_NOT_RUN reason=EXPLICIT_SKIP status=$STATUS_FILE"
  exit 0
fi

case "$TESTABLE_INTERNALS" in
  0|1) ;;
  *)
    STATUS_REASON=INVALID_TESTABLE_INTERNALS
    echo "GC_UNIT_GATE_FAIL: MRT_TESTABLE_INTERNALS must be 0 or 1 (got '$TESTABLE_INTERNALS')" >&2
    exit 2
    ;;
esac

if [[ ! -d "$SRC" ]]; then
  echo "GC_UNIT_GATE_FAIL: missing $SRC" >&2
  exit 2
fi
if [[ "$LANGUAGE_TEST_MODE" != "only" && ! -f "$SCRIPT" ]]; then
  echo "GC_UNIT_GATE_FAIL: missing run_standalone.sh" >&2
  exit 2
fi
if [[ ! -f "$SO_REENTRY_SCRIPT" || ! -f "$SRC/so_reentry_probe.cpp" ]]; then
  echo "GC_UNIT_GATE_FAIL: missing bounded stack-overflow recovery test" >&2
  exit 2
fi
if [[ ! -f "$FINALIZER_SCRIPT" || ! -f "$SRC/finalizer_trigger.cj" ||
      ! -f "$PHASE_ENTRY_SCRIPT" || ! -f "$SRC/phase_entry_trigger.cj" ||
      ! -f "$SRC/phase_entry_major.cj" ]]; then
  echo "GC_UNIT_GATE_FAIL: missing end-to-end language-level test" >&2
  exit 2
fi
if [[ "$TESTABLE_INTERNALS" == "1" &&
      ( ! -f "$SEGMENTED_MANAGED_SCRIPT" || ! -f "$SRC/segmented_array_managed.cj" ) ]]; then
  # TESTABLE_INTERNALS is an explicit product/test contract.  Do this check
  # before capability probing so a missing managed fixture cannot be hidden by
  # a product SO that was built without the test hook.
  echo "GC_UNIT_GATE_FAIL: missing managed segmented-array language-level test" >&2
  exit 2
fi
if [[ "$LANGUAGE_TEST_MODE" != "only" && ! -f "$SRC/test_defect_regressions.cpp" ]]; then
  echo "GC_UNIT_GATE_FAIL: missing defect regression suite (Phase 2)" >&2
  exit 2
fi

if [[ -n "${GCV2_RUNTIME_CONFIG:-}" ]]; then
  resolved_config_lib=$(bash "$ROOT/runtime/build/resolve_runtime_output.sh" \
    "$ROOT/runtime" "$GCV2_RUNTIME_CONFIG") || {
      STATUS_REASON=RUNTIME_CONFIG_MISMATCH
      exit 2
  }
  if [[ -n "${GCV2_RUNTIME_LIB_DIR:-}" &&
        "$(realpath "$GCV2_RUNTIME_LIB_DIR")" != "$resolved_config_lib" ]]; then
    STATUS_REASON=RUNTIME_CONFIG_MISMATCH
    echo "GC_UNIT_GATE_FAIL: explicit library directory does not match GCV2_RUNTIME_CONFIG" >&2
    exit 2
  fi
  GCV2_RUNTIME_LIB_DIR="$resolved_config_lib"
  GCV2_RUNTIME_OUTPUT_ROOT="$ROOT/runtime/output/temp/$GCV2_RUNTIME_CONFIG"
  export GCV2_RUNTIME_LIB_DIR
  export GCV2_RUNTIME_OUTPUT_ROOT
elif [[ -z "${GCV2_RUNTIME_LIB_DIR:-}" ]]; then
  STATUS_REASON=MISSING_RUNTIME_CONFIG
  echo "GC_UNIT_GATE_FAIL: set GCV2_RUNTIME_CONFIG or GCV2_RUNTIME_LIB_DIR" >&2
  exit 2
fi
if [[ -z "${GCV2_RUNTIME_LIB_DIR:-}" || ! -f "$GCV2_RUNTIME_LIB_DIR/libcangjie-runtime.so" ]]; then
  STATUS_REASON=MISSING_RUNTIME
  echo "GC_UNIT_GATE_FAIL: no libcangjie-runtime.so (set GCV2_RUNTIME_LIB_DIR)" >&2
  exit 2
fi
if [[ -n "${GCV2_RUNTIME_CONFIG:-}" ]]; then
  RUNTIME_CONFIG_ID="$GCV2_RUNTIME_CONFIG"
  config_manifest="$ROOT/runtime/output/temp/$RUNTIME_CONFIG_ID/runtime-build-config.txt"
  RUNTIME_CONFIG_SIGNATURE=$(/usr/bin/sed -n 's/^CONFIG_SIGNATURE_SHA256=//p' "$config_manifest")
fi
if [[ -z "${GCV2_RUNTIME_OUTPUT_ROOT:-}" ]]; then
  GCV2_RUNTIME_OUTPUT_ROOT=$(python3 "$ROOT/runtime/build/resolve_runtime_headers.py" \
    "$ROOT/runtime" "$GCV2_RUNTIME_LIB_DIR")
  export GCV2_RUNTIME_OUTPUT_ROOT
fi
# Use the same hash-bound product recipe as run_standalone. Environment
# spellings (ON/1/unset) cannot change the selected product's platform.
PRODUCT_CONFIGURATION=$(python3 "$SRC/product_test_configuration.py" \
  "$ROOT/runtime" "$GCV2_RUNTIME_LIB_DIR" "$GCV2_RUNTIME_OUTPUT_ROOT")
read -r SO_TESTABLE SO_GC_UNIT_TESTS OHOS_HOST SO_NDEBUG <<<"$PRODUCT_CONFIGURATION"
RUNTIME_SHA256=$(sha256sum "$GCV2_RUNTIME_LIB_DIR/libcangjie-runtime.so" | awk '{print $1}')
if [[ -f "$GCV2_RUNTIME_LIB_DIR/libboundscheck.so" ]]; then
  BOUNDSCHECK_SHA256=$(sha256sum "$GCV2_RUNTIME_LIB_DIR/libboundscheck.so" | awk '{print $1}')
fi
echo "GC_UNIT_RUNTIME_IDENTITY config=$RUNTIME_CONFIG_ID signature=$RUNTIME_CONFIG_SIGNATURE runtime_sha256=$RUNTIME_SHA256 boundscheck_sha256=$BOUNDSCHECK_SHA256 lib_dir=$GCV2_RUNTIME_LIB_DIR"

# The OHOS-host arm is a separate product shape and a focused four-process
# suite. It must neither borrow the default suite's stamp nor depend on a Cangjie
# SDK. run_standalone verifies the product receipt, product/test symbol
# ownership, dispatch disassembly, and one exact completion token per filter.
if [[ "$OHOS_HOST" == "1" ]]; then
  mkdir -p "$GC_UNIT_OUT"
  OHOS_RECEIPT="${GC_UNIT_OHOS_HOST_RECEIPT:-$GC_UNIT_OUT/ohos_host.receipt}"
  rm -f "$OHOS_RECEIPT"
  # Verify the selected product even when the caller reuses a test ELF.
  nm --defined-only "$GCV2_RUNTIME_LIB_DIR/libcangjie-runtime.so" \
    >"$GC_UNIT_OUT/ohos_host_product.full-defined.txt"
  for symbol in CJ_GetUIThreadStackTop CJ_PushUIThreadStackTop; do
    if ! /usr/bin/grep -Eq "[[:space:]]${symbol}(@@?[^[:space:]]+)?$" \
        "$GC_UNIT_OUT/ohos_host_product.full-defined.txt"; then
      STATUS_REASON=OHOS_HOST_PRODUCT_SYMBOL_MISSING
      echo "GC_UNIT_OHOS_HOST_PRODUCT_SYMBOL_MISSING symbol=$symbol" >&2
      exit 21
    fi
  done
  OHOS_HOST_STATE=FAIL
  OHOS_HOST_SOURCE=FRESH
  STATUS_REASON=OHOS_HOST_FAILURE
  GC_UNIT_TIMEOUT="${GC_UNIT_TIMEOUT:-600}"
  GATE_PHASE=ohos
  set +e
  timeout "$GC_UNIT_TIMEOUT" bash "$SCRIPT" >"$GC_UNIT_OUT/ohos_host_gate.log" 2>&1
  ohos_rc=$?
  OHOS_RUNNER_RC=$ohos_rc
  set -e
  if [[ $ohos_rc -eq 124 ]]; then
    STATUS_REASON=OHOS_HOST_TIMEOUT
    echo "GC_UNIT_GATE_FAIL: OHOS-host suite timed out after ${GC_UNIT_TIMEOUT}s" >&2
    exit 6
  fi
  # An explicitly reused ELF performs no compilation; its product ownership
  # and receipt are checked by the runner below. Only a fresh compile emits
  # the header-selection record.
  if [[ -z "${GC_UNIT_OHOS_HOST_TEST_ELF:-}" ]] && ! /usr/bin/grep -Fqx \
      "GC_UNIT_OHOS_HOST_HEADER_ROOT=$GCV2_RUNTIME_OUTPUT_ROOT/include" \
      "$GC_UNIT_OUT/ohos_host_gate.log"; then
    STATUS_REASON=OHOS_HOST_HEADER_ROOT_MISMATCH
    echo "GC_UNIT_GATE_FAIL: OHOS-host compiler did not use the selected configuration header root" >&2
    tail -20 "$GC_UNIT_OUT/ohos_host_gate.log" >&2 || true
    exit 1
  fi
  if [[ $ohos_rc -ne 0 || ! -f "$OHOS_RECEIPT" ]] ||
      ! /usr/bin/grep -qx 'RESULT=PASS' "$OHOS_RECEIPT" ||
      ! /usr/bin/grep -qx 'FILTER_HANDLER=PASS' "$OHOS_RECEIPT" ||
      ! /usr/bin/grep -qx 'FILTER_MAJOR=PASS' "$OHOS_RECEIPT" ||
      ! /usr/bin/grep -qx 'FILTER_POST=PASS' "$OHOS_RECEIPT" ||
      ! /usr/bin/grep -qx 'FILTER_EMPTY=PASS' "$OHOS_RECEIPT"; then
    echo "GC_UNIT_GATE_FAIL: OHOS-host receipt incomplete (rc=$ohos_rc receipt=$OHOS_RECEIPT)" >&2
    tail -20 "$GC_UNIT_OUT/ohos_host_gate.log" >&2 || true
    exit 1
  fi
  OHOS_HOST_STATE=PASS
  OHOS_HOST_FILTERS=4
  CPP_SUITE_STATE=PASS
  CPP_SUITE_SOURCE=FRESH
  GATE_STATE=PASS
  STATUS_REASON=PASS
  echo "GC_UNIT_GATE_OHOS_HOST_OK filters=4 receipt=$OHOS_RECEIPT status=$STATUS_FILE"
  exit 0
fi

# Resolve cjc before the stamp fast path.  Otherwise a stamp from an earlier
# compiler-equipped build could turn today's missing compiler into a cached
# PASS instead of a missing-compiler failure.
FINALIZER_CAN_RUN=0
source "$SRC/language_toolchain.sh"
if [[ "$LANGUAGE_TEST_MODE" != "defer" ]]; then
  if gc_unit_language_admit 2>"$GC_UNIT_OUT/language_admission.log"; then
    FINALIZER_CAN_RUN=1
    LANGUAGE_SDK="$GC_UNIT_LANGUAGE_SDK"
    echo "GC_UNIT_LANGUAGE_IDENTITY $GC_UNIT_LANGUAGE_IDENTITY"
  else
    LANGUAGE_ADMISSION_REASON=$(cat "$GC_UNIT_OUT/language_admission.log")
    echo "$LANGUAGE_ADMISSION_REASON" >&2
    if [[ "$LANGUAGE_TEST_MODE" == "only" ]]; then
      STATUS_REASON="$LANGUAGE_ADMISSION_REASON"
      exit 2
    fi
  fi
fi


STAMP="$GC_UNIT_OUT/.gate_stamp"
SO="$GCV2_RUNTIME_LIB_DIR/libcangjie-runtime.so"
if python3 "$SRC/testable_product_hooks.py" --source "$ROOT/runtime/src" --so "$SO"; then
  SEGMENTED_MANAGED_CAN_RUN=1
  if [[ ! -f "$SEGMENTED_MANAGED_SCRIPT" || ! -f "$SRC/segmented_array_managed.cj" ]]; then
    echo "GC_UNIT_GATE_FAIL: product SO exposes current test hooks but the managed test is missing" >&2
    exit 2
  fi
elif [[ "$SO_TESTABLE" == "1" || "$TESTABLE_INTERNALS" == "1" ]]; then
  echo "GC_UNIT_GATE_FAIL: TESTABLE_INTERNALS=1 but product SO lacks current test hooks" >&2
  exit 2
fi

# The bounded stack-overflow recovery assertion reaches the product through the
# cjthread guard ABI. Probe the product SO for it rather than assuming a shape.
# The symbol list goes to a file first: `nm | grep -q` leaves grep early, nm dies
# of SIGPIPE, and under `set -o pipefail` the whole pipeline reports 141 — which
# silently kept this arm at CAN_RUN=0 on the full-size product SO.
SO_REENTRY_SYMBOLS="$GC_UNIT_OUT/.so_reentry_symbols"
mkdir -p "$GC_UNIT_OUT"
if nm --defined-only "$SO" >"$SO_REENTRY_SYMBOLS" 2>/dev/null &&
   /usr/bin/grep -Eq '[[:space:]]CJ_CJThreadStackGuardExpand(@@?[^[:space:]]+)?$' "$SO_REENTRY_SYMBOLS" &&
   /usr/bin/grep -Eq '[[:space:]]CJ_CJThreadStackGuardRecover(@@?[^[:space:]]+)?$' "$SO_REENTRY_SYMBOLS" &&
   /usr/bin/grep -Eq '[[:space:]]CJ_CJThreadStackGuardGet(@@?[^[:space:]]+)?$' "$SO_REENTRY_SYMBOLS"; then
  SO_REENTRY_CAN_RUN=1
fi

# The SDK is also a cache input: --static-std embeds archives into every
# managed executable. Hash every installed std archive, not just std.core.
LANGUAGE_IDENTITY_FILE="$GC_UNIT_OUT/.gate_language_identity"
language_identity() {
  printf '%s\n' "$GC_UNIT_LANGUAGE_IDENTITY"
}

# A fixture compiled from current headers against an older product SO is a third
# program, not a control arm.  Every native producer path calls this first.
reject_stale_product_so() {
  local newer_src
  # Headers count: zIterator.inline.hpp and friends are compiled into the SO too.
  newer_src=$(find "$ROOT/runtime/src" \( -name '*.cpp' -o -name '*.c' -o -name '*.h' -o -name '*.hpp' -o -name '*.inl' \) \
    -newer "$SO" -print -quit 2>/dev/null)
  if [[ -n "$newer_src" ]]; then
    STATUS_REASON=PRODUCT_SO_OLDER_THAN_SOURCES
    echo "GC_UNIT_GATE_FAIL: $SO is older than runtime sources -- rebuild before trusting this suite:" >&2
    echo "$newer_src" | sed 's/^/  /' >&2
    exit 4
  fi
}

run_language_tests() {
  GATE_PHASE=language
  LANGUAGE_TESTS_STATE=LANGUAGE_RUNNING

  # Only fresh language execution needs a native fixture. The CPP cache copies
  # completion stamps, not executables, into this invocation's private OUT.
  # A fresh CPP run has already produced the same target here; do not run it
  # again or turn build-only preparation into a CPP-suite PASS.
  if [[ $SEGMENTED_MANAGED_CAN_RUN -eq 1 && "$CPP_SUITE_SOURCE" != FRESH ]]; then
    STATUS_REASON=SEGMENTED_FIXTURE_BUILD_FAILURE
    # only and CPP-cache reruns skip the main-path freshness check; reject a stale
    # SO here, before any fixture is compiled against it.
    reject_stale_product_so
    if [[ ! -f "$SCRIPT" ]]; then
      STATUS_REASON=SEGMENTED_FIXTURE_PRODUCER_MISSING
      echo "GC_UNIT_GATE_FAIL: missing native fixture producer $SCRIPT" >&2
      return 2
    fi
    if [[ -e "$GC_UNIT_OUT/cj_gc_unit" || -e "$GC_UNIT_OUT/test-artifacts.sha256" ||
          -e "$GC_UNIT_OUT/main-build-recipe.json" ]]; then
      STATUS_REASON=SEGMENTED_FIXTURE_UNEXPECTED_INPUT
      echo "GC_UNIT_GATE_FAIL: refusing to overwrite a native fixture in this invocation" >&2
      return 2
    fi
    # Same wall bound as the C++ suite: a hung fixture build must fail the gate, not hang it.
    if GC_UNIT_BUILD_ONLY=1 timeout "$GC_UNIT_TIMEOUT" bash "$SCRIPT" >"$GC_UNIT_OUT/segmented_fixture_build.log" 2>&1; then
      SEGMENTED_FIXTURE_RUNNER_RC=0
    else
      SEGMENTED_FIXTURE_RUNNER_RC=$?
      if [[ $SEGMENTED_FIXTURE_RUNNER_RC -eq 124 ]]; then
        STATUS_REASON=SEGMENTED_FIXTURE_BUILD_TIMEOUT
        echo "GC_UNIT_GATE_FAIL: native fixture build did not finish within ${GC_UNIT_TIMEOUT}s" >&2
        exit 6
      fi
      echo "GC_UNIT_GATE_FAIL: native fixture build failed (rc=$SEGMENTED_FIXTURE_RUNNER_RC)" >&2
      return "$SEGMENTED_FIXTURE_RUNNER_RC"
    fi
  fi

  # Root classification has a language-visible consequence that a C++ fixture
  # alone cannot prove: unreachable objects must actually execute ~init.
  FINALIZER_STATE=FAIL
  FINALIZER_SOURCE=FRESH
  STATUS_REASON=FINALIZER_TRIGGER_FAILURE
  if ! (gc_unit_language_environment; bash "$FINALIZER_SCRIPT"); then
    FINALIZER_RUNNER_RC=${PIPESTATUS[0]}
    echo "GC_UNIT_GATE_FAIL: end-to-end finalizer trigger test failed" >&2
    return 1
  fi
  FINALIZER_RUNNER_RC=0
  FINALIZER_STATE=PASS

  PHASE_ENTRY_STATE=FAIL
  PHASE_ENTRY_SOURCE=FRESH
  STATUS_REASON=PHASE_ENTRY_TRIGGER_FAILURE
  if ! (gc_unit_language_environment; bash "$PHASE_ENTRY_SCRIPT"); then
    PHASE_ENTRY_RUNNER_RC=${PIPESTATUS[0]}
    echo "GC_UNIT_GATE_FAIL: forwarding-carrier phase entry test failed" >&2
    return 1
  fi
  PHASE_ENTRY_RUNNER_RC=0
  PHASE_ENTRY_STATE=PASS

  if [[ $SO_REENTRY_CAN_RUN -eq 1 ]]; then
    SO_REENTRY_STATE=FAIL
    SO_REENTRY_SOURCE=FRESH
    STATUS_REASON=SO_REENTRY_BOUNDED_FAILURE
    if ! bash "$SO_REENTRY_SCRIPT"; then
      SO_REENTRY_RUNNER_RC=${PIPESTATUS[0]}
      echo "GC_UNIT_GATE_FAIL: bounded stack-overflow recovery test failed" >&2
      return 1
    fi
    SO_REENTRY_RUNNER_RC=0
    SO_REENTRY_STATE=PASS
  fi

  if [[ $SEGMENTED_MANAGED_CAN_RUN -eq 1 ]]; then
    SEGMENTED_MANAGED_STATE=FAIL
    SEGMENTED_MANAGED_SOURCE=FRESH
    STATUS_REASON=SEGMENTED_ARRAY_MANAGED_FAILURE
    if (gc_unit_language_environment; bash "$SEGMENTED_MANAGED_SCRIPT" both); then
      SEGMENTED_RUNNER_RC=0
    else
      SEGMENTED_RUNNER_RC=$?
      echo "GC_UNIT_GATE_FAIL: managed segmented-array product entry test failed" >&2
      return 1
    fi
    SEGMENTED_RUNNER_RC=0
    SEGMENTED_MANAGED_STATE=PASS
  fi

  LANGUAGE_TESTS_STATE=LANGUAGE_DONE
  mkdir -p "$GC_UNIT_OUT"
  language_identity >"$LANGUAGE_IDENTITY_FILE"
}

# only is deliberately fresh and bypasses the all-mode stamp: a stamp made by
# another compiler/std pair cannot prove that this source SDK ran the tests.
if [[ "$LANGUAGE_TEST_MODE" == "only" ]]; then
  if ! run_language_tests; then
    exit 1
  fi
  GATE_STATE=PASS
  STATUS_REASON=PASS
  echo "GC_UNIT_GATE_LANGUAGE_OK mode=only status=$STATUS_FILE"
  exit 0
fi

# Two source lists name this suite: CMakeLists.txt (behind MRT_GC_UNIT_TESTS, default OFF) and
# run_standalone.sh (the one that actually runs).  test_z_forwarding_life.cpp sat in the first and
# not the second, so its three tests had never executed once.  A file present but not compiled looks
# exactly like a file that passes.
in_cmake=$(grep -oE 'test_[a-z0-9_]+\.cpp' "$SRC/CMakeLists.txt" | sort -u)
in_script=$(grep -oE 'test_[a-z0-9_]+\.cpp' "$SCRIPT" | sort -u)
drift=$(comm -3 <(echo "$in_cmake") <(echo "$in_script"))
if [[ -n "$drift" ]]; then
  echo "GC_UNIT_GATE_FAIL: CMakeLists.txt and run_standalone.sh disagree on the test list:" >&2
  echo "$drift" | sed 's/^/  /' >&2
  exit 5
fi

# The suite links -lcangjie-runtime, so it measures the .so, not the source tree -- but it compiles
# the product *headers* into its own binary.  A .so older than the sources therefore gives every test
# a new inline half and an old compiled half, which is not a control arm, it is a third program.
# (Observed 2026-08-18: exactly this skew flipped the Remset results and read as a fresh regression.)
reject_stale_product_so

# Skip when nothing under test has changed since the last green run.  Without this the gate rebuilds
# ~20 translation units on every incremental runtime build and gets switched off within a day, which
# is how this suite spent its whole life behind a default-OFF flag.
if [[ -f "$STAMP" && "$STAMP" -nt "$SO" ]]; then
  # Every file in the suite directory, not just sources: known_failures.txt, this script and the two
  # test lists all change the verdict.  Keying the cache on *.cpp/*.h alone meant editing a waiver
  # was never re-checked -- caught by firing that arm on purpose and watching it read green.
  newer=$(find "$SRC" -path "$EVIDENCE_ROOT" -prune -o -type f -newer "$STAMP" -print -quit 2>/dev/null)
  if [[ -z "$newer" ]]; then
    CPP_SUITE_STATE=PASS
    CPP_SUITE_SOURCE=CACHE
    if [[ "$LANGUAGE_TEST_MODE" == "defer" ]]; then
      LANGUAGE_TESTS_STATE=LANGUAGE_DEFERRED
      GATE_STATE=PASS
      STATUS_REASON=LANGUAGE_DEFERRED
      echo "GC_UNIT_GATE_OK language=deferred cpp_suite=PASS(cache) status=$STATUS_FILE"
      exit 0
    fi
    if [[ $FINALIZER_CAN_RUN -eq 0 ]]; then
      STATUS_REASON="$LANGUAGE_ADMISSION_REASON"
      echo "GC_UNIT_GATE_FAIL reason=$STATUS_REASON cpp_suite=PASS(cache) status=$STATUS_FILE" >&2
      exit 2
    fi
    if [[ ! -f "$LANGUAGE_IDENTITY_FILE" ]] || ! cmp -s <(language_identity) "$LANGUAGE_IDENTITY_FILE"; then
      if ! run_language_tests; then
        exit 1
      fi
      GATE_STATE=PASS
      STATUS_REASON=PASS
      touch "$STAMP"
      echo "GC_UNIT_GATE_OK cpp_suite=PASS(cache) language=fresh status=$STATUS_FILE"
      exit 0
    fi
    FINALIZER_STATE=PASS
    FINALIZER_SOURCE=CACHE
    PHASE_ENTRY_STATE=PASS
    PHASE_ENTRY_SOURCE=CACHE
    if [[ $SO_REENTRY_CAN_RUN -eq 1 ]]; then
      SO_REENTRY_STATE=PASS
      SO_REENTRY_SOURCE=CACHE
    fi
    if [[ $SEGMENTED_MANAGED_CAN_RUN -eq 1 ]]; then
      SEGMENTED_MANAGED_STATE=PASS
      SEGMENTED_MANAGED_SOURCE=CACHE
    fi
    LANGUAGE_TESTS_STATE=LANGUAGE_DONE
    GATE_STATE=PASS
    STATUS_REASON=CACHED_PASS
    echo "GC_UNIT_GATE_OK (cached: runtime and suite both older than last green run) status=$STATUS_FILE"
    exit 0
  fi
fi

KNOWN="$SRC/known_failures.txt"
OUT="$GC_UNIT_OUT/gate_run.log"
TALLY="$GC_UNIT_OUT/gate_tally.txt"
mkdir -p "$GC_UNIT_OUT"
# The tally is completion evidence, not a cache.  Remove it before every run so an early compiler
# error, signal or timeout cannot make this invocation consume a previous run's success.
rm -f "$TALLY"
export GC_UNIT_TALLY_FILE="$TALLY"
# Timeout, because a hanging test is not a failing test. The suite runs in tens of seconds; the one
# time it did not, a perturbation reintroduced an unbounded probe loop and the *build* hung rather
# than the gate reporting anything -- POST_BUILD inherits the hang, so `cmake --build` never
# returned and the only signal was a 600s wall. 600s is far above the observed wall, so it cannot
# fire on a slow machine.
GC_UNIT_TIMEOUT="${GC_UNIT_TIMEOUT:-600}"
GATE_PHASE=cpp
set +e
GC_UNIT_BUILD_ONLY=0 timeout "$GC_UNIT_TIMEOUT" bash "$SCRIPT" >"$OUT" 2>&1
suite_rc=$?
CPP_RUNNER_RC=$suite_rc
set -e
tail -20 "$OUT"

# A successful parallel runner can bury an earlier failure in gate_run.log.
# Use only this invocation's artifacts; a records rejection can invalidate
# any phase even if its own process returned the expected status.
report_suite_diagnostics() {
  local log rc_file expected teardown_ok=0
  /usr/bin/grep -E '^(GC_UNIT_OTHER_VM_(EXIT|TEARDOWN)_RC=|TEARDOWN_CONSTRUCT|TEARDOWN_RECORDS_REJECT|ASSERT_TEARDOWN_)' "$OUT" || true
  if /usr/bin/grep -Fxq 'GC_UNIT_OTHER_VM_TEARDOWN_RC=0' "$OUT" &&
      [[ -f "$GC_UNIT_OUT/teardown-aggregate.rc" && $(<"$GC_UNIT_OUT/teardown-aggregate.rc") == 0 ]]; then
    teardown_ok=1
  fi
  log="$GC_UNIT_OUT/other_vm_exit.log"
  if [[ -f "$log" ]] && ! /usr/bin/grep -Fxq 'GC_UNIT_OTHER_VM_EXIT_RC=0' "$OUT"; then
    echo "  last lines of $log:"
    tail -20 "$log" || true
  fi
  for log in "$GC_UNIT_OUT"/teardown*.log; do
    [[ -f "$log" ]] || continue
    rc_file="${log%.log}.rc"
    expected=0
    case "${log##*/}" in
      teardown-live.log) expected=1 ;;  # Intentional rejection of the live sample.
      teardown-records.log) rc_file="$GC_UNIT_OUT/teardown-aggregate.rc" ;;
    esac
    if [[ $teardown_ok == 1 && -f "$rc_file" && $(<"$rc_file") == "$expected" ]]; then
      continue
    fi
    echo "  last lines of $log:"
    tail -20 "$log" || true
  done
}

# Like HotSpot gtestMain.cpp after RUN_ALL_TESTS(), preserve process failure:
# a tally cannot prove that the runner's other required work completed.
if [[ $suite_rc -ne 0 ]]; then
  CPP_SUITE_STATE=FAIL
  CPP_SUITE_SOURCE=FRESH
  report_suite_diagnostics >&2
  if [[ $suite_rc -eq 124 ]]; then
    STATUS_REASON=CPP_SUITE_TIMEOUT
    echo "GC_UNIT_GATE_FAIL: suite did not finish within ${GC_UNIT_TIMEOUT}s -- a test is hung, not slow" >&2
    echo "  last lines of $OUT:" >&2
    tail -5 "$OUT" >&2
    exit 6
  fi
  STATUS_REASON=CPP_SUITE_EXIT_FAILURE
  echo "GC_UNIT_GATE_FAIL: suite exited unsuccessfully (rc=$suite_rc)" >&2
  exit 1
fi

# The failure-set checks below additionally diagnose stale known-failure entries.
# `|| true` on both: with zero failures grep exits 1, and under `set -e` + `pipefail` that kills the
# gate *after* the suite has already printed a clean tally -- a guard that only survives when it has
# something to complain about.  Observed here on the first all-green run.
actual=$(grep -oE '^\[  FAIL  \] [A-Za-z0-9_]+\.[A-Za-z0-9_]+' "$OUT" | sed -E 's/^.*\] //' | sort -u || true)
allowed=$(grep -vE '^\s*(#|$)' "$KNOWN" | tr -d ' \t' | sort -u || true)

# Parse sanity, not an empty-list check: an empty allowlist is the normal, desired state.  Only a
# file that HAS non-comment lines yet parses to nothing indicates the reader is broken.
if [[ -z "$allowed" ]] && grep -qE '^[A-Za-z]' "$KNOWN"; then
  echo "GC_UNIT_GATE_FAIL: known_failures.txt has entries but parsed to nothing -- reader is broken" >&2
  exit 3
fi
# A grep that matches nothing and a run that never happened produce the same empty string, and this
# campaign has already read one for the other.  Require one exact tally from the suite's independent
# evidence file before trusting an empty set.  Parsing the merged stdout/stderr log here reintroduces
# the atexit interleaving failure this file exists to prevent.
if [[ ! -f "$TALLY" ]] || ! grep -qxE '\[========\] [0-9]+ tests: [0-9]+ passed, [0-9]+ failed' "$TALLY" ||
    [[ $(wc -l <"$TALLY") -ne 1 ]]; then
  CPP_SUITE_STATE=FAIL
  CPP_SUITE_SOURCE=FRESH
  STATUS_REASON=CPP_SUITE_INCOMPLETE
  echo "GC_UNIT_GATE_FAIL: no valid independent tally -- the suite did not run to completion (rc=$suite_rc)" >&2
  exit 3
fi
tally_tests=$(sed -E 's/^\[========\] ([0-9]+) tests: ([0-9]+) passed, ([0-9]+) failed$/\1/' "$TALLY")
tally_passed=$(sed -E 's/^\[========\] ([0-9]+) tests: ([0-9]+) passed, ([0-9]+) failed$/\2/' "$TALLY")
tally_failed=$(sed -E 's/^\[========\] ([0-9]+) tests: ([0-9]+) passed, ([0-9]+) failed$/\3/' "$TALLY")
# Completion of an empty selection is not evidence that any test executed.
if [[ $tally_tests -eq 0 ]]; then
  CPP_SUITE_STATE=FAIL
  CPP_SUITE_SOURCE=FRESH
  STATUS_REASON=CPP_SUITE_EMPTY
  echo "GC_UNIT_GATE_FAIL: suite executed no tests (tests=$tally_tests)" >&2
  exit 3
fi
actual_count=0
if [[ -n "$actual" ]]; then
  actual_count=$(echo "$actual" | wc -l)
fi
if [[ $((tally_passed + tally_failed)) -ne $tally_tests || $actual_count -ne $tally_failed ]]; then
  CPP_SUITE_STATE=FAIL
  CPP_SUITE_SOURCE=FRESH
  STATUS_REASON=CPP_SUITE_EVIDENCE_MISMATCH
  echo "GC_UNIT_GATE_FAIL: tally/failure evidence mismatch (tests=$tally_tests passed=$tally_passed failed=$tally_failed parsed_failures=$actual_count)" >&2
  exit 3
fi

new_fail=$(comm -23 <(echo "$actual") <(echo "$allowed") || true)
fixed=$(comm -13 <(echo "$actual") <(echo "$allowed") || true)

rc=0
if [[ -n "$new_fail" ]]; then
  echo "GC_UNIT_GATE_FAIL: failures not in known_failures.txt:" >&2
  echo "$new_fail" | sed 's/^/  /' >&2
  rc=1
fi
if [[ -n "$fixed" ]]; then
  echo "GC_UNIT_GATE_FAIL: these are listed as failing but now pass -- delete their entries:" >&2
  echo "$fixed" | sed 's/^/  /' >&2
  rc=1
fi
if [[ $rc -ne 0 ]]; then
  CPP_SUITE_STATE=FAIL
  CPP_SUITE_SOURCE=FRESH
  STATUS_REASON=CPP_SUITE_FAILURE
  echo "  full log: $OUT" >&2
  exit "$rc"
fi

CPP_SUITE_STATE=PASS
CPP_SUITE_SOURCE=FRESH

if [[ "$LANGUAGE_TEST_MODE" == "defer" ]]; then
  LANGUAGE_TESTS_STATE=LANGUAGE_DEFERRED
  GATE_STATE=PASS
  STATUS_REASON=LANGUAGE_DEFERRED
  echo "GC_UNIT_GATE_OK language=deferred cpp_suite=PASS(fresh) status=$STATUS_FILE"
  exit 0
fi

if [[ $FINALIZER_CAN_RUN -eq 0 ]]; then
  STATUS_REASON="$LANGUAGE_ADMISSION_REASON"
  echo "GC_UNIT_GATE_FAIL reason=$STATUS_REASON cpp_suite=PASS(fresh) status=$STATUS_FILE" >&2
  exit 2
fi

if ! run_language_tests; then
  exit 1
fi

GATE_STATE=PASS
STATUS_REASON=PASS
touch "$STAMP"
n_allowed=$(echo "$allowed" | grep -c . || true)
echo "GC_UNIT_GATE_OK tests=$tally_tests known_failures=$n_allowed (suite rc=$suite_rc) status=$STATUS_FILE"
