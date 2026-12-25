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
# The wasip3 triple needs a libc of its own.
target=wasm32-wasip2
[ -f "$WASI_SYSROOT/lib/wasm32-wasip3/libc.a" ] && target=wasm32-unknown-wasip3
grep -q -- "--target=$target " "$work/wasip3/compile_commands.json"
for symbol in __wasm_get_stack_pointer __wasm_set_stack_pointer __wasm_get_tls_base; do
    if [ "$target" = wasm32-wasip2 ] && "$(tool llvm-nm)" -u "$work/wasip3/libcangjie-runtime.a" | grep "$symbol" > /dev/null; then
        echo "FAIL: the runtime needs $symbol" >&2
        exit 1
    fi
done
mkdir -p "$work/sysroot/lib/wasm32-wasip3"
touch "$work/sysroot/lib/wasm32-wasip3/libc.a"
(WASI_SYSROOT=$work/sysroot; configure wasip3-libc -DCJW_WASIP3=ON)
grep -q -- '--target=wasm32-unknown-wasip3 ' "$work/wasip3-libc/compile_commands.json"
echo "PASS target $target, wasm32-unknown-wasip3 with a wasip3 libc"
for other in CJW_WASIP2 CJW_THREADS; do
    if configure "wasip3-$other" -DCJW_WASIP3=ON "-D$other=ON" || ! grep -q "CJW_WASIP3 excludes" "$work/wasip3-$other.log"; then
        echo "FAIL: CJW_WASIP3 accepted $other" >&2
        exit 1
    fi
done
for triple in wasi js wasip2 wasip3; do
    test -f "$work/sdk/runtime/lib/wasm32_${triple}_cjnative/libcangjie-runtime.a"
done

libc=$WASI_SYSROOT/lib/${target/-unknown/}

guest() { # <name> <TEST_MODE> [reactor]
    local link=(--export=cjw_wasip3_run --export=cjw_wasip3_callback --export=cabi_realloc "$libc/crt1-command.o")
    [ "${3-}" = reactor ] && link=(--no-entry --export=_initialize --export-dynamic)
    "$(tool clang)" --target="$target" --sysroot="$WASI_SYSROOT" \
        -O2 -std=c11 -Wall -Wextra -Werror -mexception-handling -mllvm -wasm-enable-eh \
        -mllvm -wasm-use-legacy-eh=false -DCJW_WASIP3=1 -DTEST_MODE="$2" -I"$runtime" \
        -c "$tests/wasip3_async_test.c" -o "$work/$1.o"
    "$(tool wasm-ld)" --import-memory --fatal-warnings \
        "${link[@]}" "$work/$1.o" "$work/sdk/runtime/lib/wasm32_wasip3_cjnative/libcangjie-runtime.a" \
        -L"$libc" -lc -o "$work/$1.wasm"
}

component() { # <name> <callback|start|async-cancel|reactor>
    local lift cancel=''
    local start='(import "" "_start" (func $start))
    (func (export "run") (result i32) (call $start) (i32.const 0))'
    local export='(instance $run (export "run" (func $run)))
  (export "wasi:cli/run@0.3.0" (instance $run))'
    local type='(result)'
    [ "$2" = async-cancel ] && cancel=async
    if [ "$2" = reactor ]; then
        lift='(canon lift (core func $guest "probe"))'
        start='(import "" "_initialize" (func $start)) (start $start)'
        export='(export "probe" (func $run))'
        type=u32
    elif [ "$2" != start ]; then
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

  (import "wasi:cli/types@0.3.0" (instance \$types
    (type \$codes (enum "io" "illegal-byte-sequence" "pipe"))
    (export "error-code" (type (eq \$codes)))))
  (alias export \$types "error-code" (type \$code))
  (import "wasi:cli/stdin@0.3.0" (instance \$stdin
    (alias outer 1 \$code (type \$c))
    (export "error-code" (type \$code (eq \$c)))
    (export "read-via-stream" (func (result (tuple (stream u8) (future (result (error \$code)))))))))

  (core module \$libc (memory (export "memory") 64))
  (core instance \$libc (instantiate \$libc))
  (alias core export \$libc "memory" (core memory \$memory))
  (type \$bytes (stream u8))
  (type \$word (future u32))

  (core func \$read-stdin (canon lower (func \$stdin "read-via-stream") (memory \$memory)))
  (core func \$now (canon lower (func \$clock "now")))
  (core func \$wait-for (canon lower (func \$clock "wait-for") async (memory \$memory)))
  (core func \$set-new (canon waitable-set.new))
  (core func \$set-wait (canon waitable-set.wait (memory \$memory)))
  (core func \$set-poll (canon waitable-set.poll (memory \$memory)))
  (core func \$set-drop (canon waitable-set.drop))
  (core func \$join (canon waitable.join))
  (core func \$subtask-drop (canon subtask.drop))
  (core func \$subtask-cancel (canon subtask.cancel $cancel))
  (core func \$return (canon task.return (result (result))))
  (core func \$stream-new (canon stream.new \$bytes))
  (core func \$stream-read (canon stream.read \$bytes async (memory \$memory)))
  (core func \$stream-write (canon stream.write \$bytes async (memory \$memory)))
  (core func \$stream-cancel-r (canon stream.cancel-read \$bytes $cancel))
  (core func \$stream-cancel-w (canon stream.cancel-write \$bytes $cancel))
  (core func \$stream-drop-r (canon stream.drop-readable \$bytes))
  (core func \$stream-drop-w (canon stream.drop-writable \$bytes))
  (core func \$future-new (canon future.new \$word))
  (core func \$future-read (canon future.read \$word async (memory \$memory)))
  (core func \$future-write (canon future.write \$word async (memory \$memory)))
  (core func \$future-cancel-r (canon future.cancel-read \$word $cancel))
  (core func \$future-cancel-w (canon future.cancel-write \$word $cancel))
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
    (with "test" (instance (export "read-stdin" (func \$read-stdin))))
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
      (export "stream-u8-cancel-read" (func \$stream-cancel-r))
      (export "stream-u8-cancel-write" (func \$stream-cancel-w))
      (export "stream-u8-drop-readable" (func \$stream-drop-r))
      (export "stream-u8-drop-writable" (func \$stream-drop-w))
      (export "future-u32-new" (func \$future-new))
      (export "future-u32-read" (func \$future-read))
      (export "future-u32-write" (func \$future-write))
      (export "future-u32-cancel-read" (func \$future-cancel-r))
      (export "future-u32-cancel-write" (func \$future-cancel-w))
      (export "future-u32-drop-readable" (func \$future-drop-r))
      (export "future-u32-drop-writable" (func \$future-drop-w))))))
  (core module \$start $start)
  (core instance \$start (instantiate \$start (with "" (instance \$guest))))
  (func \$run async (result $type) $lift)
  $export)
WAT
}

# <name> <lift> <exit code: a trap gives 134> <expected output>
check() {
    component "$1" "$2" > "$work/$1-$2.wat"
    local rc=0 options=(-W exceptions=y -W component-model-async=y -S p3=y)
    [ "$2" = async-cancel ] && options+=(-W component-model-more-async-builtins=y)
    [ "$2" = reactor ] && options+=(--invoke 'probe()')
    [ "$1" = big_stream ] && options+=(-S hostcall-fuel=536870912) # Wasmtime's own copy limit is lower
    timeout "${LIMIT:-60}" "$wasmtime" run "${options[@]}" "$work/$1-$2.wat" \
        < <([ "$1" != host_stream ] || for line in one two; do sleep 1; echo "$line"; done) > "$work/$1-$2.out" 2>&1 || rc=$?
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
guest ping_pong 4
guest no_writer 5
guest big_stream 6
guest host_stream 7
guest reactor 8 reactor
guest mixed_deadlock 9
check suite callback 0 'PASS wasip3_async'
check suite start 0 'PASS wasip3_async'
check deadlock callback 1 'waiting without a runnable task'
check buried callback 1 'resuming a fiber suspended below the running one'
check status callback 1 'main returns 3'
check suite async-cancel 0 'PASS wasip3_async'
LIMIT=10 check ping_pong callback 1 'resuming a fiber suspended below the running one'
LIMIT=10 check no_writer callback 1 'waiting without a runnable task'
check big_stream callback 0 'PASS 268435456 bytes'
check host_stream callback 0 'PASS host stream'
check reactor reactor 0 20260424
LIMIT=2 check mixed_deadlock callback 1 'resuming a fiber suspended below the running one'
