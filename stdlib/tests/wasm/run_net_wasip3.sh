#!/usr/bin/env bash
# Runs net_wasip3_test.c as a WASI 0.3 component: TCP, UDP and DNS of net_wasip3.c on several Cangjie threads.
# Usage: WASI_SYSROOT=<dir> [LLVM_BIN=<dir>] [WASMTIME=<path>] run_net_wasip3.sh [work-dir]
# Needs wasm-tools to embed the core module in the component text, and Wasmtime 51. Only loopback is used.
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../../.." && pwd)
runtime=${CJW_RUNTIME_SOURCE:-$repo/runtime/src/wasm}
native=${CJ_NET_SOURCE:-$repo/stdlib/libs/std/net/native}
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

cmake -S "$runtime" -B "$work/runtime" -DCJW_WASIP3=ON -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_C_COMPILER="$(tool clang)" -DCMAKE_AR="$(tool llvm-ar)" -DCMAKE_RANLIB="$(tool llvm-ranlib)" \
    -DWASI_SYSROOT="$WASI_SYSROOT" > "$work/runtime.log"
cmake --build "$work/runtime" -j >> "$work/runtime.log"

target=wasm32-wasip2
[ -f "$WASI_SYSROOT/lib/wasm32-wasip3/libc.a" ] && target=wasm32-unknown-wasip3
libc=$WASI_SYSROOT/lib/${target/-unknown/}
compile() { # <source> <object> [option...]
    "$(tool clang)" --target="$target" --sysroot="$WASI_SYSROOT" -O2 -Wall -Wextra -Werror -I"$native" \
        "${@:3}" -c "$1" -o "$work/$2"
}
compile "$native/net_wasip3.c" net.o
compile "$native/socket_buffer.c" buffer.o -I"$repo/runtime/src/Base/securec" -Wno-error
compile "$here/net_wasip3_test.c" test.o -I"$runtime" -DCJW_WASIP3=1
"$(tool wasm-ld)" --import-memory --fatal-warnings --export=cjw_wasip3_run --export=cjw_wasip3_callback \
    --export=cabi_realloc "$libc/crt1-command.o" "$work/test.o" "$work/net.o" \
    "$work/runtime/libcangjie-runtime.a" -L"$libc" -lc -o "$work/net.wasm"

# The core imports of module "cjcj:wasip3/sockets": <name> <canonical definition>.
sockets=$(cat <<'TABLE'
tcp-create lower (func $sockets "[static]tcp-socket.create")
tcp-bind lower (func $sockets "[method]tcp-socket.bind")
tcp-connect lower (func $sockets "[method]tcp-socket.connect") async
tcp-listen lower (func $sockets "[method]tcp-socket.listen")
tcp-send lower (func $sockets "[method]tcp-socket.send")
tcp-receive lower (func $sockets "[method]tcp-socket.receive")
tcp-get-local-address lower (func $sockets "[method]tcp-socket.get-local-address")
tcp-get-remote-address lower (func $sockets "[method]tcp-socket.get-remote-address")
tcp-set-listen-backlog-size lower (func $sockets "[method]tcp-socket.set-listen-backlog-size")
tcp-get-keep-alive-enabled lower (func $sockets "[method]tcp-socket.get-keep-alive-enabled")
tcp-set-keep-alive-enabled lower (func $sockets "[method]tcp-socket.set-keep-alive-enabled")
tcp-get-keep-alive-idle-time lower (func $sockets "[method]tcp-socket.get-keep-alive-idle-time")
tcp-set-keep-alive-idle-time lower (func $sockets "[method]tcp-socket.set-keep-alive-idle-time")
tcp-get-keep-alive-interval lower (func $sockets "[method]tcp-socket.get-keep-alive-interval")
tcp-set-keep-alive-interval lower (func $sockets "[method]tcp-socket.set-keep-alive-interval")
tcp-get-keep-alive-count lower (func $sockets "[method]tcp-socket.get-keep-alive-count")
tcp-set-keep-alive-count lower (func $sockets "[method]tcp-socket.set-keep-alive-count")
tcp-get-hop-limit lower (func $sockets "[method]tcp-socket.get-hop-limit")
tcp-set-hop-limit lower (func $sockets "[method]tcp-socket.set-hop-limit")
tcp-get-receive-buffer-size lower (func $sockets "[method]tcp-socket.get-receive-buffer-size")
tcp-set-receive-buffer-size lower (func $sockets "[method]tcp-socket.set-receive-buffer-size")
tcp-get-send-buffer-size lower (func $sockets "[method]tcp-socket.get-send-buffer-size")
tcp-set-send-buffer-size lower (func $sockets "[method]tcp-socket.set-send-buffer-size")
tcp-drop resource.drop $tcp
udp-create lower (func $sockets "[static]udp-socket.create")
udp-bind lower (func $sockets "[method]udp-socket.bind")
udp-connect lower (func $sockets "[method]udp-socket.connect")
udp-disconnect lower (func $sockets "[method]udp-socket.disconnect")
udp-send lower (func $sockets "[method]udp-socket.send") async
udp-receive lower (func $sockets "[method]udp-socket.receive") async
udp-get-local-address lower (func $sockets "[method]udp-socket.get-local-address")
udp-get-remote-address lower (func $sockets "[method]udp-socket.get-remote-address")
udp-get-unicast-hop-limit lower (func $sockets "[method]udp-socket.get-unicast-hop-limit")
udp-set-unicast-hop-limit lower (func $sockets "[method]udp-socket.set-unicast-hop-limit")
udp-get-receive-buffer-size lower (func $sockets "[method]udp-socket.get-receive-buffer-size")
udp-set-receive-buffer-size lower (func $sockets "[method]udp-socket.set-receive-buffer-size")
udp-get-send-buffer-size lower (func $sockets "[method]udp-socket.get-send-buffer-size")
udp-set-send-buffer-size lower (func $sockets "[method]udp-socket.set-send-buffer-size")
udp-drop resource.drop $udp
resolve-addresses lower (func $lookup "resolve-addresses") async
stream-tcp-read stream.read $incoming async
stream-tcp-cancel-read stream.cancel-read $incoming
stream-tcp-drop-readable stream.drop-readable $incoming
future-result-read future.read $done async
future-result-cancel-read future.cancel-read $done
future-result-drop-readable future.drop-readable $done
TABLE
)
definitions='' exports=''
while read -r name definition; do
    case $definition in
        # The host allocates lists and the text of an error in guest memory.
        lower*|future.read*) definition+=' (memory $memory) (realloc $realloc)' ;;
        stream.read*) definition+=' (memory $memory)' ;;
    esac
    definitions+="  (core func \$$name (canon $definition))"$'\n'
    exports+="      (export \"$name\" (func \$$name))"$'\n'
done <<< "$sockets"

cat > "$work/net.wat" <<WAT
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

  (import "wasi:sockets/types@0.3.0" (instance \$sockets
    (export "tcp-socket" (type \$tcp (sub resource)))
    (export "udp-socket" (type \$udp (sub resource)))
    (type \$codes (variant
      (case "access-denied") (case "not-supported") (case "invalid-argument") (case "out-of-memory")
      (case "timeout") (case "invalid-state") (case "address-not-bindable") (case "address-in-use")
      (case "remote-unreachable") (case "connection-refused") (case "connection-broken") (case "connection-reset")
      (case "connection-aborted") (case "datagram-too-large")
      (case "other" (option string))))
    (export "error-code" (type \$error (eq \$codes)))
    (type \$families (enum "ipv4" "ipv6"))
    (export "ip-address-family" (type \$family (eq \$families)))
    (type \$four' (tuple u8 u8 u8 u8))
    (type \$six' (tuple u16 u16 u16 u16 u16 u16 u16 u16))
    (type \$ips (variant (case "ipv4" \$four') (case "ipv6" \$six')))
    (export "ip-address" (type \$ip (eq \$ips)))
    (type \$v4' (record (field "port" u16) (field "address" \$four')))
    (export "ipv4-socket-address" (type \$v4 (eq \$v4')))
    (type \$v6' (record (field "port" u16) (field "flow-info" u32) (field "address" \$six') (field "scope-id" u32)))
    (export "ipv6-socket-address" (type \$v6 (eq \$v6')))
    (type \$addresses (variant (case "ipv4" \$v4) (case "ipv6" \$v6)))
    (export "ip-socket-address" (type \$addr (eq \$addresses)))
    (type \$connections (stream (own \$tcp)))
    (export "[static]tcp-socket.create" (func (param "address-family" \$family) (result (result (own \$tcp) (error \$error)))))
    (export "[method]tcp-socket.bind" (func (param "self" (borrow \$tcp)) (param "local-address" \$addr) (result (result (error \$error)))))
    (export "[method]tcp-socket.connect" (func async (param "self" (borrow \$tcp)) (param "remote-address" \$addr) (result (result (error \$error)))))
    (export "[method]tcp-socket.listen" (func (param "self" (borrow \$tcp)) (result (result \$connections (error \$error)))))
    (export "[method]tcp-socket.send" (func (param "self" (borrow \$tcp)) (param "data" (stream u8)) (result (future (result (error \$error))))))
    (export "[method]tcp-socket.receive" (func (param "self" (borrow \$tcp)) (result (tuple (stream u8) (future (result (error \$error)))))))
    (export "[method]tcp-socket.get-local-address" (func (param "self" (borrow \$tcp)) (result (result \$addr (error \$error)))))
    (export "[method]tcp-socket.get-remote-address" (func (param "self" (borrow \$tcp)) (result (result \$addr (error \$error)))))
    (export "[method]tcp-socket.set-listen-backlog-size" (func (param "self" (borrow \$tcp)) (param "value" u64) (result (result (error \$error)))))
    (export "[method]tcp-socket.get-keep-alive-enabled" (func (param "self" (borrow \$tcp)) (result (result bool (error \$error)))))
    (export "[method]tcp-socket.set-keep-alive-enabled" (func (param "self" (borrow \$tcp)) (param "value" bool) (result (result (error \$error)))))
    (export "[method]tcp-socket.get-keep-alive-idle-time" (func (param "self" (borrow \$tcp)) (result (result u64 (error \$error)))))
    (export "[method]tcp-socket.set-keep-alive-idle-time" (func (param "self" (borrow \$tcp)) (param "value" u64) (result (result (error \$error)))))
    (export "[method]tcp-socket.get-keep-alive-interval" (func (param "self" (borrow \$tcp)) (result (result u64 (error \$error)))))
    (export "[method]tcp-socket.set-keep-alive-interval" (func (param "self" (borrow \$tcp)) (param "value" u64) (result (result (error \$error)))))
    (export "[method]tcp-socket.get-keep-alive-count" (func (param "self" (borrow \$tcp)) (result (result u32 (error \$error)))))
    (export "[method]tcp-socket.set-keep-alive-count" (func (param "self" (borrow \$tcp)) (param "value" u32) (result (result (error \$error)))))
    (export "[method]tcp-socket.get-hop-limit" (func (param "self" (borrow \$tcp)) (result (result u8 (error \$error)))))
    (export "[method]tcp-socket.set-hop-limit" (func (param "self" (borrow \$tcp)) (param "value" u8) (result (result (error \$error)))))
    (export "[method]tcp-socket.get-receive-buffer-size" (func (param "self" (borrow \$tcp)) (result (result u64 (error \$error)))))
    (export "[method]tcp-socket.set-receive-buffer-size" (func (param "self" (borrow \$tcp)) (param "value" u64) (result (result (error \$error)))))
    (export "[method]tcp-socket.get-send-buffer-size" (func (param "self" (borrow \$tcp)) (result (result u64 (error \$error)))))
    (export "[method]tcp-socket.set-send-buffer-size" (func (param "self" (borrow \$tcp)) (param "value" u64) (result (result (error \$error)))))
    (export "[static]udp-socket.create" (func (param "address-family" \$family) (result (result (own \$udp) (error \$error)))))
    (export "[method]udp-socket.bind" (func (param "self" (borrow \$udp)) (param "local-address" \$addr) (result (result (error \$error)))))
    (export "[method]udp-socket.connect" (func (param "self" (borrow \$udp)) (param "remote-address" \$addr) (result (result (error \$error)))))
    (export "[method]udp-socket.disconnect" (func (param "self" (borrow \$udp)) (result (result (error \$error)))))
    (export "[method]udp-socket.send" (func async (param "self" (borrow \$udp)) (param "data" (list u8)) (param "remote-address" (option \$addr)) (result (result (error \$error)))))
    (export "[method]udp-socket.receive" (func async (param "self" (borrow \$udp)) (result (result (tuple (list u8) \$addr) (error \$error)))))
    (export "[method]udp-socket.get-local-address" (func (param "self" (borrow \$udp)) (result (result \$addr (error \$error)))))
    (export "[method]udp-socket.get-remote-address" (func (param "self" (borrow \$udp)) (result (result \$addr (error \$error)))))
    (export "[method]udp-socket.get-unicast-hop-limit" (func (param "self" (borrow \$udp)) (result (result u8 (error \$error)))))
    (export "[method]udp-socket.set-unicast-hop-limit" (func (param "self" (borrow \$udp)) (param "value" u8) (result (result (error \$error)))))
    (export "[method]udp-socket.get-receive-buffer-size" (func (param "self" (borrow \$udp)) (result (result u64 (error \$error)))))
    (export "[method]udp-socket.set-receive-buffer-size" (func (param "self" (borrow \$udp)) (param "value" u64) (result (result (error \$error)))))
    (export "[method]udp-socket.get-send-buffer-size" (func (param "self" (borrow \$udp)) (result (result u64 (error \$error)))))
    (export "[method]udp-socket.set-send-buffer-size" (func (param "self" (borrow \$udp)) (param "value" u64) (result (result (error \$error)))))
  ))
  (alias export \$sockets "tcp-socket" (type \$tcp))
  (alias export \$sockets "udp-socket" (type \$udp))
  (alias export \$sockets "error-code" (type \$error))
  (alias export \$sockets "ip-address" (type \$ip))
  (import "wasi:sockets/ip-name-lookup@0.3.0" (instance \$lookup
    (alias outer 1 \$ip (type \$ips))
    (export "ip-address" (type \$ip (eq \$ips)))
    (type \$codes (variant
      (case "access-denied") (case "invalid-argument") (case "name-unresolvable")
      (case "temporary-resolver-failure") (case "permanent-resolver-failure") (case "other" (option string))))
    (export "error-code" (type \$error (eq \$codes)))
    (export "resolve-addresses" (func async (param "name" string) (result (result (list \$ip) (error \$error)))))))

  (core module \$libc (memory (export "memory") 64))
  (core instance \$libc (instantiate \$libc))
  (alias core export \$libc "memory" (core memory \$memory))
  (type \$bytes (stream u8))
  (type \$word (future u32))

  (type \$incoming (stream (own \$tcp)))
  (type \$done (future (result (error \$error))))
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
  (core func \$stream-cancel-r (canon stream.cancel-read \$bytes))
  (core func \$stream-cancel-w (canon stream.cancel-write \$bytes))
  (core func \$stream-drop-r (canon stream.drop-readable \$bytes))
  (core func \$stream-drop-w (canon stream.drop-writable \$bytes))
  (core func \$future-new (canon future.new \$word))
  (core func \$future-read (canon future.read \$word async (memory \$memory)))
  (core func \$future-write (canon future.write \$word async (memory \$memory)))
  (core func \$future-cancel-r (canon future.cancel-read \$word))
  (core func \$future-cancel-w (canon future.cancel-write \$word))
  (core func \$future-drop-r (canon future.drop-readable \$word))
  (core func \$future-drop-w (canon future.drop-writable \$word))
  (core func \$get-stderr (canon lower (func \$stderr "get-stderr")))
  (core func \$write (canon lower (func \$streams "[method]output-stream.blocking-write-and-flush") (memory \$memory)))
  (core func \$do-exit (canon lower (func \$exit "exit")))

  ;; The guest's allocator exists only after its imports, so these call it through a table.
  (core module \$allocator
    (type \$realloc (func (param i32 i32 i32 i32) (result i32)))
    (table (export "table") 1 funcref)
    (func (export "realloc") (type \$realloc)
      (call_indirect (type \$realloc) (local.get 0) (local.get 1) (local.get 2) (local.get 3) (i32.const 0))))
  (core instance \$allocator (instantiate \$allocator))
  (alias core export \$allocator "realloc" (core func \$realloc))
$definitions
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

  $(wasm-tools print "$work/net.wasm" | sed '1s/^(module[^ ]*.*$/(core module $guest/')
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
      (export "future-u32-drop-writable" (func \$future-drop-w))))
    (with "cjcj:wasip3/sockets" (instance
$exports    ))))
  (core module \$fill
    (import "" "table" (table 1 funcref))
    (import "" "cabi_realloc" (func \$realloc (param i32 i32 i32 i32) (result i32)))
    (elem (i32.const 0) func \$realloc))
  (alias core export \$allocator "table" (core table \$table))
  (alias core export \$guest "cabi_realloc" (core func \$cabi-realloc))
  (core instance (instantiate \$fill (with "" (instance
    (export "table" (table \$table)) (export "cabi_realloc" (func \$cabi-realloc))))))
  (func \$run async (result (result)) (canon lift (core func \$guest "cjw_wasip3_run") async
    (callback (core func \$guest "cjw_wasip3_callback"))))
  (instance \$run (export "run" (func \$run)))
  (export "wasi:cli/run@0.3.0" (instance \$run)))
WAT

# Without inherit-network the host denies every address, loopback included.
timeout "${LIMIT:-60}" "$wasmtime" run -W exceptions=y -W component-model-async=y -S p3=y -S tcp=y -S udp=y \
    -S allow-ip-name-lookup=y -S inherit-network=y "$work/net.wat"
