#!/usr/bin/env bash
# End-to-end minor/major/Timer entry contract through one product runtime SO.
# Explicit fixture requests: this runner does not test automatic allocation policy.
set -euo pipefail

ROOT="${GC_UNIT_SOURCE_ROOT:-$(cd "$(dirname "$0")/../../.." && pwd)}"
UNIT_SRC="$(cd "$(dirname "$0")" && pwd)"
cd "$ROOT"
MINOR_SRC="$UNIT_SRC/phase_entry_trigger.cj"
MAJOR_SRC="$UNIT_SRC/phase_entry_major.cj"
OUT="${GC_UNIT_OUT:-$ROOT/runtime/tests/gc_unit/build_standalone}"
mkdir -p "$OUT"
# This OUT describes this invocation, including early admission/write failures.
rm -f "$OUT/toolchain.identity.json" "$OUT/admission.rc" "$OUT/phase_entry.rc"
phase_entry_exit() {
  local rc=$?
  trap - EXIT
  echo "PHASE_ENTRY_TRIGGER_EXIT rc=$rc" >&2 || :
  if printf '%s\n' "$rc" >"$OUT/phase_entry.rc"; then
    if [[ "$rc" -eq 0 ]]; then
      echo "PHASE_ENTRY_TRIGGER_OK analyzer_unit_rc=0 minor_rc=0 major_rc=0 guards=2" || :
    fi
  else
    local write_rc=$?
    echo "PHASE_ENTRY_STATUS_WRITE_FAIL rc=$write_rc invocation_rc=$rc" >&2 || :
    if [[ "$rc" -eq 0 ]]; then rc=$write_rc; fi
  fi
  exit "$rc"
}
trap phase_entry_exit EXIT
RUNTIME_LIB_DIR="${GCV2_RUNTIME_LIB_DIR:?set GCV2_RUNTIME_LIB_DIR}"
source "$UNIT_SRC/language_toolchain.sh"
if gc_unit_language_admit >"$OUT/admission.stdout" 2>"$OUT/admission.stderr"; then
  admission_rc=0
else
  admission_rc=$?
fi
if printf '%s\n' "$admission_rc" >"$OUT/admission.rc"; then
  :
else
  admission_write_rc=$?
  echo "PHASE_ENTRY_ADMISSION_STATUS_WRITE_FAIL rc=$admission_write_rc admission_rc=$admission_rc" >&2 || :
  if [[ "$admission_rc" -eq 0 ]]; then exit "$admission_write_rc"; fi
fi
if [[ "$admission_rc" -ne 0 ]]; then
  cat "$OUT/admission.stderr" >&2 || :
  exit "$admission_rc"
fi
if printf '%s\n' "$GC_UNIT_LANGUAGE_IDENTITY" >"$OUT/toolchain.identity.json"; then
  :
else
  identity_rc=$?
  rm -f "$OUT/toolchain.identity.json" || :
  exit "$identity_rc"
fi
gc_unit_language_environment
CXX_BIN="${CXX:-c++}"

for library in libcangjie-runtime.so libboundscheck.so; do
  if [[ ! -f "$RUNTIME_LIB_DIR/$library" ]]; then
    echo "PHASE_ENTRY_TRIGGER_FAIL: missing $RUNTIME_LIB_DIR/$library" >&2 || :
    exit 2
  fi
done

mkdir -p "$OUT"
MINOR_BIN="$OUT/phase_entry_minor"
MAJOR_BIN="$OUT/phase_entry_major"
REQUEST_LIB="$OUT/libphase_entry_request.so"
BUILD_LOG="$OUT/phase_entry_trigger.build.log"
MINOR_RUN_LOG="$OUT/phase_entry_minor.run.log"
MAJOR_RUN_LOG="$OUT/phase_entry_major.run.log"
SDK_RUNTIME="${CANGJIE_HOME:-}/runtime/lib/linux_x86_64_cjnative"
SDK_TOOLS="${CANGJIE_HOME:-}/tools/lib"
SDK_LLVM="${CANGJIE_HOME:-}/third_party/llvm/lib"

set +e
PYTHONDONTWRITEBYTECODE=1 python3 -m unittest \
  "$ROOT/runtime/tests/perf_vs_official/test_analyze_youngstw.py" \
  "$ROOT/runtime/tests/perf_vs_official/test_gclog_schema.py" \
  "$ROOT/runtime/tests/perf_vs_official/test_phase_entry_guard.py" \
  "$ROOT/runtime/tests/perf_vs_official/test_wait_phase_entry_cycle.py" \
  >"$OUT/schema_ledger.unit.log" 2>&1
analyzer_unit_rc=$?
set -e
if printf '%s\n' "$analyzer_unit_rc" >"$OUT/schema_ledger.unit.rc"; then
  :
else
  analyzer_write_rc=$?
  echo "PHASE_ENTRY_ANALYZER_STATUS_WRITE_FAIL rc=$analyzer_write_rc analyzer_unit_rc=$analyzer_unit_rc" >&2 || :
  if [[ "$analyzer_unit_rc" -ne 0 ]]; then exit 1; fi
  exit "$analyzer_write_rc"
fi

if [[ "${PHASE_ENTRY_REUSE_ELFS:-0}" != 1 ]]; then
  "$CXX_BIN" -std=gnu++17 -O0 -fPIC -shared -I"$ROOT/runtime/src" -I"$ROOT/runtime/include" \
    -I"$ROOT/runtime/src/Heap/z/os/linux" \
    -I"$ROOT/runtime/src/CJThread/src/runtime/schedule/include" \
    -I"$RUNTIME_LIB_DIR/../../include" \
    -I"$ROOT/runtime/third_party/third_party_bounds_checking_function/include" \
    "$UNIT_SRC/phase_entry_request.cpp" \
    -L"$RUNTIME_LIB_DIR" -Wl,-rpath,"$RUNTIME_LIB_DIR" -lcangjie-runtime -lboundscheck \
    -o "$REQUEST_LIB" >"$BUILD_LOG" 2>&1
  LD_LIBRARY_PATH="${GC_UNIT_CJC_RUNTIME_LIB_DIR:?set GC_UNIT_CJC_RUNTIME_LIB_DIR to the compiler host runtime}:$SDK_TOOLS:$SDK_LLVM${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
    gc_unit_language_compile "$MINOR_SRC" -O0 --static-std -L"$RUNTIME_LIB_DIR" -L"$OUT" -lphase_entry_request \
    -o "$MINOR_BIN" >>"$BUILD_LOG" 2>&1
  LD_LIBRARY_PATH="${GC_UNIT_CJC_RUNTIME_LIB_DIR:?set GC_UNIT_CJC_RUNTIME_LIB_DIR to the compiler host runtime}:$SDK_TOOLS:$SDK_LLVM${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
    gc_unit_language_compile "$MAJOR_SRC" -O0 --static-std -L"$RUNTIME_LIB_DIR" -o "$MAJOR_BIN" >>"$BUILD_LOG" 2>&1
else
  if [[ ! -f "$REQUEST_LIB" ]]; then
    echo "PHASE_ENTRY_TRIGGER_FAIL: missing $REQUEST_LIB" >&2 || :
    exit 2
  fi
  for binary in "$MINOR_BIN" "$MAJOR_BIN"; do
    if [[ ! -x "$binary" ]]; then
      echo "PHASE_ENTRY_TRIGGER_FAIL: PHASE_ENTRY_REUSE_ELFS=1 but missing $binary" >&2 || :
      exit 2
    fi
  done
  echo "reused existing ELF files" >"$BUILD_LOG"
fi

sha256sum "$RUNTIME_LIB_DIR/libcangjie-runtime.so" "$RUNTIME_LIB_DIR/libboundscheck.so" \
  "$MINOR_BIN" "$MAJOR_BIN" "$REQUEST_LIB" >"$OUT/product-and-two-elf.sha256"
for binary in "$MINOR_BIN" "$MAJOR_BIN"; do
  LD_LIBRARY_PATH="$OUT:$RUNTIME_LIB_DIR:$SDK_RUNTIME${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
    ldd "$binary" >"$OUT/$(basename "$binary").ldd.txt"
done

set +e
LD_LIBRARY_PATH="$OUT:$RUNTIME_LIB_DIR:$SDK_RUNTIME${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
  MRT_GC_LOG=1 MRT_LOG_LEVEL=e cjGCInterval=3600s cjHeapSize=1GB \
  PYTHONPATH="$ROOT/runtime/tests/perf_vs_official${PYTHONPATH:+:$PYTHONPATH}" \
  python3 "$UNIT_SRC/wait_phase_entry_cycle.py" "$MINOR_BIN" "$MINOR_RUN_LOG"
minor_rc=$?
LD_LIBRARY_PATH="$RUNTIME_LIB_DIR:$SDK_RUNTIME${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
  MRT_GC_LOG=1 MRT_LOG_LEVEL=e cjGCInterval=3600s cjHeapSize=1GB \
  timeout 60s "$MAJOR_BIN" >"$MAJOR_RUN_LOG" 2>&1
major_rc=$?
set -e
if printf 'minor_rc=%s\nmajor_rc=%s\n' "$minor_rc" "$major_rc" >"$OUT/program.rc"; then
  :
else
  program_write_rc=$?
  echo "PHASE_ENTRY_PROGRAM_STATUS_WRITE_FAIL rc=$program_write_rc minor_rc=$minor_rc major_rc=$major_rc" >&2 || :
  if [[ "$analyzer_unit_rc" -ne 0 || "$minor_rc" -ne 0 || "$major_rc" -ne 0 ]]; then exit 1; fi
  exit "$program_write_rc"
fi

guard_log() {
  local mode="$1"
  local log="$2"
  local guard_log="$OUT/$mode.guard.log"
  # This function is called in an if condition; errexit is disabled throughout
  # its body. Both the check and its required record need explicit outcomes.
  local rc=0
  if PYTHONDONTWRITEBYTECODE=1 python3 "$ROOT/runtime/tests/perf_vs_official/phase_entry_guard.py" \
      "$mode" "$log" >"$guard_log" 2>&1; then
    :
  else
    rc=$?
  fi
  if printf '%s\n' "$rc" >"$OUT/$mode.guard.rc"; then
    :
  else
    local write_rc=$?
    echo "PHASE_ENTRY_GUARD_STATUS_WRITE_FAIL mode=$mode rc=$write_rc guard_rc=$rc" >&2 || :
    if [[ "$rc" -eq 0 ]]; then rc=$write_rc; fi
  fi
  return "$rc"
}

if guard_log minor "$MINOR_RUN_LOG"; then minor_guard_rc=0; else minor_guard_rc=$?; fi
if guard_log major "$MAJOR_RUN_LOG"; then major_guard_rc=0; else major_guard_rc=$?; fi

if [[ $analyzer_unit_rc -ne 0 ||
      $minor_rc -ne 0 || $major_rc -ne 0 ||
      $minor_guard_rc -ne 0 || $major_guard_rc -ne 0 ]]; then
  echo "PHASE_ENTRY_TRIGGER_FAIL analyzer_unit_rc=$analyzer_unit_rc " \
       "minor_rc=$minor_rc major_rc=$major_rc " \
       "minor_guard_rc=$minor_guard_rc major_guard_rc=$major_guard_rc" >&2 || :
  tail -30 "$OUT/schema_ledger.unit.log" >&2 || :
  tail -30 "$MINOR_RUN_LOG" >&2 || :
  tail -30 "$MAJOR_RUN_LOG" >&2 || :
  exit 1
fi
