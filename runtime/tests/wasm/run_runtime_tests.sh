#!/usr/bin/env bash
# run_runtime_tests.sh <clang> <wasm-ld> <multi-target WASI sysroot> <output directory> [installed archives parent]
set -euo pipefail
cc=$1 ld=$2 sr=$3 out=$4
node=${NODE:-node}
here=$(cd "$(dirname "$0")" && pwd)
src=$(cd "$here/../../src/wasm" && pwd)
mkdir -p "$out"
out=$(cd "$out" && pwd)
flags=(--target=wasm32-wasip1 "--sysroot=$sr" -std=c11 -O2 -Wall -Wextra -Werror
       -mexception-handling -mllvm -wasm-enable-eh "-I$src")
for mode in default wasi-threads js-threads; do
    dir="$out/$mode"
    mkdir -p "$dir"
    modeflags=(-DCJW_JS=1)
    lib="$sr/lib/wasm32-wasi"
    testfile=CjWasmReactorTest
    exports=(metadata_test handles_test stale_test kind_test cooperative_test suspend_test reenter_test
             _initialize cjw_reactor_check_ready cjw_reactor_state cjw_reactor_leave cjw_reactor_dispose
             __wasm_call_ctors CJ_MRT_CjRuntimeInit CJ_MRT_PreInitializePackage init_count init_throw guest_depth cjw_gc_enabled
             live_handle handle_roots cjw_handle_deref reenter_throw suspended_count after_rejection
             queue_throw cjw_sched_drain_one parent_restored after_task
             queue_suspend host_during_suspend overlap_test unwrapped_test)
    linkflags=()
    jspiFlags=(--max-memory=33554432)
    if [[ $mode != default ]]; then
        modeflags=(-matomics -mbulk-memory -pthread -DCJW_THREADS=1)
        if [[ $mode == js-threads ]]; then modeflags+=(-DCJW_JS=1); fi
        lib="$sr/lib/wasm32-wasi-threads"
        testfile=CjWasmThreadsTest
        exports=(_initialize tlab_test tlab_finish threads_test browser_wait_test threads_finish spawn_throw_test after_throw_test
                 finalizers_race_test finalizers_race_finish finalizers_stress_test finalizers_stress_finish wasi_thread_start)
        linkflags=(--shared-memory --import-memory --initial-memory=2097152 --max-memory=33554432)
        jspiFlags=(--export=worker_gc --export=wasi_thread_start)
    fi
    runtime=()
    for f in "$src"/*.c; do
        obj="$dir/$(basename "${f%.c}").o"
        "$cc" "${flags[@]}" "${modeflags[@]}" -c "$f" -o "$obj"
        runtime+=("$obj")
    done
    "$cc" "${flags[@]}" "${modeflags[@]}" -std=c++17 -fexceptions -fwasm-exceptions -c "$src/CjWasmCleanup.cpp" -o "$dir/cleanup.o"
    "$cc" "${flags[@]}" "${modeflags[@]}" -Wno-unused-command-line-argument -c "$src/CjWasmCatch.s" -o "$dir/catch.o"
    "$cc" "${flags[@]}" "${modeflags[@]}" -Wno-unused-command-line-argument -c "$src/CjWasmJspiAsm.s" -o "$dir/jspi.o"
    runtime+=("$dir/cleanup.o" "$dir/catch.o" "$dir/jspi.o")
    "$cc" "${flags[@]}" "${modeflags[@]}" -c "$here/$testfile.c" -o "$dir/$testfile.o"
    echo "PASS $mode cross-compile ${#runtime[@]} runtime units with -Werror"
    if (( $# >= 5 )); then
        host=wasi threads=ON
        if [[ $mode == js-threads ]]; then host=js; fi
        if [[ $mode == default ]]; then host=js; threads=OFF; fi
        runtime=("$5/install-$threads/runtime/lib/wasm32_${host}_cjnative/libcangjie-runtime.a")
    fi
    if [[ $mode == wasi-threads ]]; then
        "$cc" "${flags[@]}" "${modeflags[@]}" -c "$here/CjWasmFinalizerTest.c" -o "$dir/finalizer_test.o"
        "$ld" --export-memory --shared-memory --initial-memory=2097152 --max-memory=33554432 "$lib/crt1-command.o" \
            "$dir/finalizer_test.o" "${runtime[@]}" -L"$lib" -lc -o "$dir/finalizer_test.wasm"
        for setting in CJ_WASM_GC_VERIFY=0 CJ_WASM_GC_VERIFY=1 CJ_WASM_GC_EVERY=1; do
            env $setting "$node" --no-turbo-fast-api-calls "$here/run_wasi.mjs" "$dir/finalizer_test.wasm"
            echo "PASS threaded finalizers $setting"
        done
    fi
    "$cc" "${flags[@]}" "${modeflags[@]}" -c "$here/CjWasmJspiTest.c" -o "$dir/jspi_test.o"
    "$ld" --no-entry --export-memory "${linkflags[@]}" "${jspiFlags[@]}" --export=__stack_pointer \
        --export=_initialize --export=cjw_reactor_dispose --export=start --export=check_host --export=unwrapped \
        --export=framed --export=exclusive_start --export=queue_work --export=queue_pair --export=drain_work \
        "$dir/jspi_test.o" \
        "${runtime[@]}" -L"$lib" -lc -o "$dir/jspi.wasm"
    for every in 0 1; do
        CJ_WASM_GC_EVERY=$every timeout 60 "$node" --experimental-wasm-jspi "$here/jspi_test.mjs" "$dir/jspi.wasm"
    done
    for symbol in "${exports[@]}"; do linkflags+=("--export=$symbol"); done
    "$ld" --no-entry --export-memory "${linkflags[@]}" "$dir/$testfile.o" "${runtime[@]}" -L"$lib" -lc -o "$dir/test.wasm"
    if [[ $mode == default ]]; then
        "$node" --experimental-wasm-jspi "$here/reactor_test.mjs" "$dir/test.wasm"
        echo "Running reactor with CJ_WASM_GC_EVERY=1"
        CJ_WASM_GC_EVERY=1 "$node" --experimental-wasm-jspi "$here/reactor_test.mjs" "$dir/test.wasm"
    else
        timeout 90 "$node" "$here/threads_test.mjs" "$dir/test.wasm" "$mode" tlab
        timeout 90 "$node" "$here/threads_test.mjs" "$dir/test.wasm" "$mode"
        timeout 90 "$node" "$here/threads_test.mjs" "$dir/test.wasm" "$mode" parked
        timeout 90 "$node" "$here/threads_test.mjs" "$dir/test.wasm" "$mode" throw
        timeout 90 "$node" "$here/threads_test.mjs" "$dir/test.wasm" "$mode" finalizers
        if [[ $mode == js-threads ]]; then
            "$node" "$here/threads_test.mjs" "$dir/test.wasm" browser
        fi
    fi
done
