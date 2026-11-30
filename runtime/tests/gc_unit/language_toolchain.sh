#!/usr/bin/env bash

gc_unit_language_admit() {
  local admission fields
  GC_UNIT_LANGUAGE_IDENTITY=unrecorded
  admission="$(python3 "$(dirname "${BASH_SOURCE[0]}")/language_toolchain.py")" || return "$?"
  fields="$(
    python3 -c 'import json,sys; record=json.loads(sys.argv[1]); print(*(record["language"][key] for key in ("cjc", "llc", "opt", "std", "std_core")), record["compiler_host"])' "$admission"
  )" || return "$?"
  read -r CJC_SHA256 LLC_SHA256 OPT_SHA256 STD_SHA256 STD_CORE_SHA256 CJC_RUNTIME_SHA256 <<<"$fields" || return "$?"
  GC_UNIT_LANGUAGE_IDENTITY="$admission"
  CJC_BIN="$GC_UNIT_LANGUAGE_SDK/bin/cjc"
}

gc_unit_language_environment() {
  export CANGJIE_HOME="$GC_UNIT_LANGUAGE_SDK"
  export CJC="$CJC_BIN"
}

gc_unit_language_compile() {
  local compiler_rc=0 write_rc=0
  "$CJC_BIN" "$@" || compiler_rc=$?
  # A failed compile.rc append must never mask the compiler outcome.
  printf '%s\n' "$compiler_rc" >>"${GC_UNIT_OUT:?}/compile.rc" || write_rc=$?
  if [ "$compiler_rc" -ne 0 ]; then
    return "$compiler_rc"
  fi
  return "$write_rc"
}
