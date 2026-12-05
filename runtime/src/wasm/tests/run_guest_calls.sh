#!/usr/bin/env bash
# run_guest_calls.sh <clang> <wasm-ld> <WASI sysroot> <parent of install-OFF/ON> <output>
set -euo pipefail
cc=$1 ld=$2 sr=$3 archives=$4 out=$5
here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$out"
for threads in OFF ON; do
    for host in wasi js; do
        mode="$host-$threads"
        flags=(--target=wasm32-wasi "--sysroot=$sr" -O2 -std=c11 -Wall -Wextra -Werror "-I$here/..")
        link=(--no-entry --fatal-warnings --export-memory)
        lib="$sr/lib/wasm32-wasi"
        if [[ $threads == ON ]]; then
            flags+=(-matomics -mbulk-memory -pthread)
            lib+=-threads
            link+=(--shared-memory --import-memory --initial-memory=2097152 --max-memory=33554432 --export=wasi_thread_start)
        fi
        for symbol in cjw_gc_enable type_identity type_name payload oversized_payload string_dedup exclusive_scope \
                      current_snapshot all_snapshots worker_finished atomic_refs multi_condition export_handles; do
            link+=("--export=$symbol")
        done
        "$cc" "${flags[@]}" -c "$here/guest_calls.c" -o "$out/$mode.o"
        "$ld" "${link[@]}" "$out/$mode.o" "$archives/install-$threads/runtime/lib/wasm32_${host}_cjnative/libcangjie-runtime.a" \
            -L"$lib" -lc -o "$out/$mode.wasm"
        echo "$mode"
        timeout 60 "${NODE:-node}" "$here/guest_calls.mjs" "$out/$mode.wasm"
        rc=0
        "${NODE:-node}" "$here/guest_calls.mjs" "$out/$mode.wasm" oversized >"$out/$mode.bounds.log" 2>&1 || rc=$?
        [[ $rc == 135 ]] && grep -q 'generic payload exceeds instance size' "$out/$mode.bounds.log" || exit 1
        echo "PASS oversized_payload rc=$rc"
    done
done
