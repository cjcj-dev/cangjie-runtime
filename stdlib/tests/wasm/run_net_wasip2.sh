#!/usr/bin/env bash
# Run with an installed P2 SDK, wasm-tools and Wasmtime 39. Only loopback is used.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
"${CANGJIE_HOME:?}/bin/cjc" --target=wasm32-wasip2 "$here/net_wasip2.cj" -o "$out/net.wasm"
wasm-tools component wit "$out/net.wasm" >"$out/world.wit"
for iface in tcp udp ip-name-lookup; do
    grep -F "import wasi:sockets/$iface@" "$out/world.wit"
done
timeout 30 wasmtime run -W exceptions=y -S inherit-network=y -S allow-ip-name-lookup=y \
    -S tcp=y -S udp=y "$out/net.wasm" tcp4 tcp6 udp4 udp6 truncated dns unsupported
timeout 15 wasmtime run -W exceptions=y "$out/net.wasm" denied
