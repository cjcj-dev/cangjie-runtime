#!/usr/bin/env bash
# Builds every runtime configuration, then runs wasip3_async_test.c as a WASI 0.3 component.
# Usage: WASI_SYSROOT=<dir> [LLVM_BIN=<dir>] [WASMTIME=<path>] run_wasip3_async_test.sh [work-dir]
# Needs wasm-tools to embed the core module in the component text.
set -euo pipefail

tests=$(cd "$(dirname "$0")" && pwd)
runtime=$(dirname "$tests")
: "${WASI_SYSROOT:?set WASI_SYSROOT to a WASI sysroot}"
bin=${LLVM_BIN:+$LLVM_BIN/}
wasmtime=${WASMTIME:-wasmtime}
if [ $# -gt 0 ]; then
    work=$1
    mkdir -p "$work"
else
    work=$(mktemp -d)
    trap 'rm -rf "$work"' EXIT
fi
tool() { command -v "$bin$1"; }

configure() {
    local name=$1
    shift
    cmake -S "$runtime" -B "$work/$name" -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_C_COMPILER="$(tool clang)" -DCMAKE_AR="$(tool llvm-ar)" -DCMAKE_RANLIB="$(tool llvm-ranlib)" \
        -DWASI_SYSROOT="$WASI_SYSROOT" -DCMAKE_INSTALL_PREFIX="$work/sdk" "$@" > "$work/$name.log" 2>&1
}
build() {
    if ! { configure "$@" && cmake --build "$work/$1" -j --target install >> "$work/$1.log" 2>&1; }; then
        cat "$work/$1.log" >&2
        exit 1
    fi
    echo "PASS build $1"
}
build default
build wasip2 -DCJW_WASIP2=ON
build wasip3 -DCJW_WASIP3=ON
for other in CJW_WASIP2 CJW_THREADS; do
    if configure "wasip3-$other" -DCJW_WASIP3=ON "-D$other=ON" || ! grep -q "CJW_WASIP3 excludes" "$work/wasip3-$other.log"; then
        echo "FAIL: CJW_WASIP3 accepted $other" >&2
        exit 1
    fi
done
for triple in wasi js wasip2 wasip3; do
    test -f "$work/sdk/runtime/lib/wasm32_${triple}_cjnative/libcangjie-runtime.a"
done

libc=$WASI_SYSROOT/lib/wasm32-wasip3
include=$WASI_SYSROOT/include/wasm32-wasip3
[ -d "$libc" ] || libc=$WASI_SYSROOT/lib/wasm32-wasip2
[ -d "$include" ] || include=$WASI_SYSROOT/include/wasm32-wasip2

guest() { # <name> <TEST_MODE>
    "$(tool clang)" --target=wasm32-unknown-wasip3 --sysroot="$WASI_SYSROOT" -isystem "$include" \
        -O2 -std=c11 -Wall -Wextra -Werror -mexception-handling -mllvm -wasm-enable-eh \
        -mllvm -wasm-use-legacy-eh=false -DCJW_WASIP3=1 -DTEST_MODE="$2" -I"$runtime" \
        -c "$tests/wasip3_async_test.c" -o "$work/$1.o"
    "$(tool wasm-ld)" --import-memory --fatal-warnings \
        --export=cjw_wasip3_run --export=cjw_wasip3_callback --export=cabi_realloc \
        "$libc/crt1-command.o" "$work/$1.o" "$work/sdk/runtime/lib/wasm32_wasip3_cjnative/libcangjie-runtime.a" \
        -L"$libc" -lc -o "$work/$1.wasm"
}

component() { # <name> <callback|start>
    local lift
    if [ "$2" = callback ]; then
        lift='(canon lift (core func $guest "cjw_wasip3_run") async
    (callback (core func $guest "cjw_wasip3_callback")))'
    else
        lift='(canon lift (core func $start "run"))'
    fi
    cat <<WAT
(component
  (import "wasi:clocks/monotonic-clock@0.3.0" (instance \$clock
    (export "now" (func (result u64)))
    (export "wait-for" (func async (param "how-long" u64)))))
  (import "wasi:io/error@0.2.0" (instance \$error (export "error" (type (sub resource)))))
  (alias export \$error "error" (type \$io-error))
  (import "wasi:io/streams@0.2.0" (instance \$streams
    (alias outer 1 \$io-error (type \$e))
    (export "error" (type \$error (eq \$e)))
    (export "output-stream" (type \$out (sub resource)))
    (type \$failure (variant (case "last-operation-failed" (own \$error)) (case "closed")))
    (export "stream-error" (type \$stream-error (eq \$failure)))
    (export "[method]output-stream.blocking-write-and-flush"
      (func (param "self" (borrow \$out)) (param "contents" (list u8)) (result (result (error \$stream-error)))))))
  (alias export \$streams "output-stream" (type \$output-stream))
  (import "wasi:cli/stderr@0.2.0" (instance \$stderr
    (alias outer 1 \$output-stream (type \$o))
    (export "output-stream" (type \$out (eq \$o)))
    (export "get-stderr" (func (result (own \$out))))))
  (import "wasi:cli/exit@0.2.0" (instance \$exit (export "exit" (func (param "status" (result))))))

  (core module \$libc (memory (export "memory") 64))
  (core instance \$libc (instantiate \$libc))
  (alias core export \$libc "memory" (core memory \$memory))
  (type \$bytes (stream u8))
  (type \$word (future u32))

  (core func \$now (canon lower (func \$clock "now")))
  (core func \$wait-for (canon lower (func \$clock "wait-for") async (memory \$memory)))
  (core func \$set-new (canon waitable-set.new))
  (core func \$set-wait (canon waitable-set.wait (memory \$memory)))
  (core func \$set-poll (canon waitable-set.poll (memory \$memory)))
  (core func \$set-drop (canon waitable-set.drop))
  (core func \$join (canon waitable.join))
  (core func \$subtask-drop (canon subtask.drop))
  (core func \$subtask-cancel (canon subtask.cancel))
  (core func \$return (canon task.return (result (result))))
  (core func \$stream-new (canon stream.new \$bytes))
  (core func \$stream-read (canon stream.read \$bytes async (memory \$memory)))
  (core func \$stream-write (canon stream.write \$bytes async (memory \$memory)))
  (core func \$stream-drop-r (canon stream.drop-readable \$bytes))
  (core func \$stream-drop-w (canon stream.drop-writable \$bytes))
  (core func \$future-new (canon future.new \$word))
  (core func \$future-read (canon future.read \$word async (memory \$memory)))
  (core func \$future-write (canon future.write \$word async (memory \$memory)))
  (core func \$future-drop-r (canon future.drop-readable \$word))
  (core func \$future-drop-w (canon future.drop-writable \$word))
  (core func \$get-stderr (canon lower (func \$stderr "get-stderr")))
  (core func \$write (canon lower (func \$streams "[method]output-stream.blocking-write-and-flush") (memory \$memory)))
  (core func \$do-exit (canon lower (func \$exit "exit")))

  ;; Just enough Preview 1 for stderr, exit and the GC clock.
  (core module \$shims
    (import "" "memory" (memory 1))
    (import "" "get-stderr" (func \$get-stderr (result i32)))
    (import "" "write" (func \$write (param i32 i32 i32 i32)))
    (import "" "exit" (func \$exit (param i32)))
    (import "" "now" (func \$now (result i64)))
    (global \$stderr (mut i32) (i32.const -1))
    (func \$none (param i32 i32) (result i32)
      (i32.store (local.get 0) (i32.const 0)) (i32.store (local.get 1) (i32.const 0)) (i32.const 0))
    (export "args_sizes_get" (func \$none))
    (export "environ_sizes_get" (func \$none))
    (func \$ok (param i32 i32) (result i32) (i32.const 0))
    (export "args_get" (func \$ok))
    (export "environ_get" (func \$ok))
    (func \$bad (param i32) (result i32) (i32.const 8))
    (export "fd_close" (func \$bad))
    (export "adapter_close_badfd" (func \$bad))
    (func (export "fd_fdstat_get") (param i32 i32) (result i32) (i32.const 8))
    (func (export "fd_seek") (param i32 i64 i32 i32) (result i32) (i32.const 8))
    (func (export "clock_time_get") (param i32 i64 i32) (result i32)
      (i64.store (local.get 2) (call \$now)) (i32.const 0))
    (func (export "proc_exit") (param i32) (call \$exit (i32.ne (local.get 0) (i32.const 0))) unreachable)
    (func (export "drop") (param i32) unreachable)
    ;; The result area is the caller's nwritten word, then the iovec it has already consumed.
    (func (export "fd_write") (param \$fd i32) (param \$iov i32) (param \$n i32) (param \$out i32) (result i32)
      (local \$total i32) (local \$len i32)
      (if (i32.eq (global.get \$stderr) (i32.const -1)) (then (global.set \$stderr (call \$get-stderr))))
      (block \$done
        (loop \$next
          (br_if \$done (i32.eqz (local.get \$n)))
          (local.set \$len (i32.load offset=4 (local.get \$iov)))
          (if (local.get \$len) (then
            (call \$write (global.get \$stderr) (i32.load (local.get \$iov)) (local.get \$len) (i32.const 16))))
          (local.set \$total (i32.add (local.get \$total) (local.get \$len)))
          (local.set \$iov (i32.add (local.get \$iov) (i32.const 8)))
          (local.set \$n (i32.sub (local.get \$n) (i32.const 1)))
          (br \$next)))
      (i32.store (local.get \$out) (local.get \$total))
      (i32.const 0)))
  (core instance \$shims (instantiate \$shims (with "" (instance
    (export "memory" (memory \$memory)) (export "get-stderr" (func \$get-stderr))
    (export "write" (func \$write)) (export "exit" (func \$do-exit))
    (export "now" (func \$now))))))
  (alias core export \$shims "drop" (core func \$unused-drop))

  $(wasm-tools print "$work/$1.wasm" | sed '1s/^(module[^ ]*.*$/(core module $guest/')
  (core instance \$guest (instantiate \$guest
    (with "env" (instance \$libc))
    (with "wasi_snapshot_preview1" (instance \$shims))
    (with "wasi:io/poll@0.2.0" (instance (export "[resource-drop]pollable" (func \$unused-drop))))
    (with "wasi:io/streams@0.2.0" (instance
      (export "[resource-drop]input-stream" (func \$unused-drop))
      (export "[resource-drop]output-stream" (func \$unused-drop))))
    (with "wasi:sockets/udp@0.2.0" (instance
      (export "[resource-drop]udp-socket" (func \$unused-drop))
      (export "[resource-drop]incoming-datagram-stream" (func \$unused-drop))
      (export "[resource-drop]outgoing-datagram-stream" (func \$unused-drop))))
    (with "wasi:sockets/tcp@0.2.0" (instance (export "[resource-drop]tcp-socket" (func \$unused-drop))))
    (with "cjcj:wasip3/async" (instance
      (export "monotonic-now" (func \$now))
      (export "monotonic-wait-for" (func \$wait-for))
      (export "waitable-set-new" (func \$set-new))
      (export "waitable-set-wait" (func \$set-wait))
      (export "waitable-set-poll" (func \$set-poll))
      (export "waitable-set-drop" (func \$set-drop))
      (export "waitable-join" (func \$join))
      (export "subtask-drop" (func \$subtask-drop))
      (export "subtask-cancel" (func \$subtask-cancel))
      (export "task-return-run" (func \$return))
      (export "stream-u8-new" (func \$stream-new))
      (export "stream-u8-read" (func \$stream-read))
      (export "stream-u8-write" (func \$stream-write))
      (export "stream-u8-drop-readable" (func \$stream-drop-r))
      (export "stream-u8-drop-writable" (func \$stream-drop-w))
      (export "future-u32-new" (func \$future-new))
      (export "future-u32-read" (func \$future-read))
      (export "future-u32-write" (func \$future-write))
      (export "future-u32-drop-readable" (func \$future-drop-r))
      (export "future-u32-drop-writable" (func \$future-drop-w))))))
  (core module \$start (import "" "_start" (func \$start))
    (func (export "run") (result i32) (call \$start) (i32.const 0)))
  (core instance \$start (instantiate \$start (with "" (instance \$guest))))
  (func \$run async (result (result)) $lift)
  (instance \$run (export "run" (func \$run)))
  (export "wasi:cli/run@0.3.0" (instance \$run)))
WAT
}

# <name> <lift> <exit code: a trap gives 134> <expected stderr>
check() {
    component "$1" "$2" > "$work/$1-$2.wat"
    local rc=0
    timeout 60 "$wasmtime" run -W exceptions=y -W component-model-async=y -S p3=y "$work/$1-$2.wat" \
        > "$work/$1-$2.out" 2>&1 || rc=$?
    if [ "$rc" -ne "$3" ] || ! grep -qF -- "$4" "$work/$1-$2.out"; then
        cat "$work/$1-$2.out" >&2
        echo "FAIL $1 ($2): exit $rc, wanted \"$4\"" >&2
        exit 1
    fi
    echo "PASS $1 ($2): $(grep -F -- "$4" "$work/$1-$2.out" | head -1)"
}

guest suite 0
guest deadlock 1
guest buried 2
guest status 3
check suite callback 0 'PASS wasip3_async'
check suite start 0 'PASS wasip3_async'
check deadlock callback 1 'waiting without a runnable task'
check buried callback 1 'resuming a fiber suspended below the running one'
check status callback 1 'main returns 3'
