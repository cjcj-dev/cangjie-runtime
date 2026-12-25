#!/usr/bin/env bash
# run_guest_calls.sh <clang> <wasm-ld> <WASI sysroot> <parent of install-OFF/ON> <output>
set -euo pipefail
cc=$1 ld=$2 sr=$3 archives=$4 out=$5
here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$out"
for threads in OFF ON; do
    for host in wasi js; do
        mode="$host-$threads"
        flags=(--target=wasm32-wasip1 "--sysroot=$sr" -O2 -std=c11 -Wall -Wextra -Werror "-I$here/..")
        link=(--no-entry --fatal-warnings --export-memory)
        lib="$sr/lib/wasm32-wasi"
        if [[ $threads == ON ]]; then
            flags+=(-matomics -mbulk-memory -pthread)
            lib+=-threads
            link+=(--shared-memory --import-memory --initial-memory=2097152 --max-memory=33554432 --export=wasi_thread_start)
        fi
        for symbol in cjw_gc_enable pkg_init_and_ext_scale type_identity type_name payload oversized_payload string_dedup \
                      exclusive_scope recycled_block_zero_and_budget sweep_large_and_free_coalesce \
                      page_dir_concurrent_grow current_snapshot all_snapshots worker_finished atomic_refs multi_condition export_handles; do
            link+=("--export=$symbol")
        done
        "$cc" "${flags[@]}" -c "$here/guest_calls.c" -o "$out/$mode.o"
        "$ld" "${link[@]}" "$out/$mode.o" "$archives/install-$threads/runtime/lib/wasm32_${host}_cjnative/libcangjie-runtime.a" \
            -L"$lib" -lc -o "$out/$mode.wasm"
        echo "$mode"
        timeout 60 "${NODE:-node}" "$here/guest_calls.mjs" "$out/$mode.wasm"
        timeout 60 "${NODE:-node}" "$here/guest_calls.mjs" "$out/$mode.wasm" paced
        rc=0
        "${NODE:-node}" "$here/guest_calls.mjs" "$out/$mode.wasm" oversized >"$out/$mode.bounds.log" 2>&1 || rc=$?
        [[ $rc == 135 ]] && grep -q 'generic payload exceeds instance size' "$out/$mode.bounds.log" || exit 1
        echo "PASS oversized_payload rc=$rc"
    done
done
p2_archive="$archives/install-P2/runtime/lib/wasm32_wasip2_cjnative/libcangjie-runtime.a"
if [[ -f "$p2_archive" && -f "$sr/lib/wasm32-wasip2/libc.a" ]]; then
    mode="wasip2-OFF"
    p2_flags=(--target=wasm32-wasip2 "--sysroot=$sr" -O2 -std=c11 -Wall -Wextra -Werror
              -mexception-handling -mllvm -wasm-enable-eh -mllvm -wasm-use-legacy-eh=false "-I$here/..")
    p2_link=(--no-entry --fatal-warnings --export-memory)
    for symbol in cjw_gc_enable pkg_init_and_ext_scale type_identity type_name payload oversized_payload string_dedup \
                  exclusive_scope recycled_block_zero_and_budget sweep_large_and_free_coalesce \
                  page_dir_concurrent_grow current_snapshot all_snapshots worker_finished atomic_refs multi_condition export_handles; do
        p2_link+=("--export=$symbol")
    done
    "$cc" "${p2_flags[@]}" -c "$here/guest_calls.c" -o "$out/$mode.o"
    "$ld" "${p2_link[@]}" "$out/$mode.o" "$p2_archive" "$sr/lib/wasm32-wasip2/libc.a" -o "$out/$mode.wasm"
    echo "$mode"
    timeout 60 "${NODE:-node}" --experimental-wasm-exnref "$here/guest_calls.mjs" "$out/$mode.wasm"
    timeout 60 "${NODE:-node}" --experimental-wasm-exnref "$here/guest_calls.mjs" "$out/$mode.wasm" paced
    rc=0
    "${NODE:-node}" --experimental-wasm-exnref "$here/guest_calls.mjs" "$out/$mode.wasm" oversized >"$out/$mode.bounds.log" 2>&1 || rc=$?
    [[ $rc == 135 ]] && grep -q 'generic payload exceeds instance size' "$out/$mode.bounds.log" || exit 1
    echo "PASS oversized_payload rc=$rc"
fi
