#!/usr/bin/env bash
# Build a wasm32 runtime with CJW_SELFHOST_HEAP=ON, link a Cangjie program
# against it and run the program on Wasmtime.
#   run_selfhost_heap_test.sh <host sdk> <target sdk> <wasmtime> <empty work dir> [--mutate]
# <host sdk> supplies LLVM and the libraries cjc loads. <target sdk> (v0.0.8+) is the CANGJIE_HOME
# of the build; it supplies cjc, the target's std modules and libraries, and wasi-sysroot.
# WASM_TARGET selects wasm32-wasip2 (default) or wasm32-wasi.
# --mutate also breaks the collector in several ways and requires the program to fail.
set -euo pipefail
HOST_SDK=$(realpath "$1"); TARGET_SDK=$(realpath "$2"); WASMTIME=$(realpath "$3"); WORK=$(realpath -m "$4")
MUTATE=${5:-}
SRC=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
LLVM=$HOST_SDK/third_party/llvm/bin
JOBS=${JOBS:-2}
WASM_TARGET=${WASM_TARGET:-wasm32-wasip2}
case $WASM_TARGET in
  wasm32-wasip2) TARGET_OPTIONS=(-DCJW_WASIP2=ON) ;;
  wasm32-wasi) TARGET_OPTIONS=() ;;
  *) echo "FAIL: unsupported WASM_TARGET $WASM_TARGET" >&2; exit 1 ;;
esac
TARGET=${WASM_TARGET//-/_}_cjnative
export LD_LIBRARY_PATH=$HOST_SDK/runtime/lib/linux_x86_64_cjnative:$HOST_SDK/tools/lib:$HOST_SDK/third_party/llvm/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}
fail() { echo "FAIL: $*" >&2; exit 1; }
mkdir -p "$WORK"
[[ -z $(ls -A "$WORK") ]] || fail "$WORK is not empty"

build() { # <source dir> <dir> <cmake options...>
  local src=$1 dir=$2; shift 2
  { cmake -G Ninja -S "$src" -B "$WORK/$dir" -DCMAKE_C_COMPILER="$LLVM/clang" -DCMAKE_AR="$LLVM/llvm-ar" \
      -DCMAKE_RANLIB="$LLVM/llvm-ranlib" -DWASI_SYSROOT="$TARGET_SDK/third_party/wasi-sysroot" "${TARGET_OPTIONS[@]}" "$@" \
    && ninja -j "$JOBS" -C "$WORK/$dir"; } >"$WORK/$dir.log" 2>&1 || { tail -40 "$WORK/$dir.log"; fail "build $dir"; }
}
link_program() { # <archive> <view dir> <output>
  local view=$WORK/$2 entry
  mkdir -p "$view/runtime/lib/$TARGET"
  for entry in "$TARGET_SDK"/*; do
    [[ ${entry##*/} == runtime ]] || ln -sfn "$entry" "$view/${entry##*/}"
  done
  ln -sfn "$HOST_SDK/runtime/lib/linux_x86_64_cjnative" "$view/runtime/lib/linux_x86_64_cjnative"
  cp "$1" "$view/runtime/lib/$TARGET/libcangjie-runtime.a"
  (cd "$view" && CANGJIE_HOME=$view "$TARGET_SDK/bin/cjc" --target="$WASM_TARGET" -O2 \
    "$SRC/tests/selfhost_heap_test.cj" -o "$3") >"$view/cjc.log" 2>&1 || { tail -40 "$view/cjc.log"; fail "link $2"; }
}
run() { # <module> <log> [wasmtime options...]
  local module=$1 log=$2; shift 2
  timeout 60 "$WASMTIME" run -W exceptions=y "$@" "$module" >"$log" 2>&1
}
owner() { # <archive> <symbol>: the member that defines it
  "$LLVM/llvm-nm" -A --defined-only "$1" 2>/dev/null | awk -v s="$2" '$NF==s && $(NF-1)=="T" {n=split($1,p,":"); print p[n-1]}'
}
# A string only CjWasmHeap.c contains; program modules are stripped of symbols.
C_HEAP_MARK='GC integrity failure'
SELFHOST_MARK='self-hosted heap failure'

echo "[1/4] build the runtime with CJW_SELFHOST_HEAP=OFF (control) and default ON"
build "$SRC" off -DCJW_SELFHOST_HEAP=OFF
build "$SRC" on -DCANGJIE_HOME="$TARGET_SDK"
OFF=$WORK/off/libcangjie-runtime.a; ON=$WORK/on/libcangjie-runtime.a

echo "[2/4] archive symbols"
"$LLVM/llvm-ar" t "$OFF" | grep -qx CjWasmHeap.c.o || fail "OFF archive lacks CjWasmHeap.c.o"
! "$LLVM/llvm-ar" t "$ON" | grep -qx CjWasmHeap.c.o || fail "ON archive contains CjWasmHeap.c.o"
exports() { "$LLVM/llvm-nm" --defined-only "$1" 2>/dev/null | awk '$2=="T" && $3 ~ /^(cjw_|CJ_)/ {print $3}' | sort -u; }
missing=$(comm -23 <(exports "$OFF") <(exports "$ON"))
[[ -z $missing ]] || fail "symbols missing with the option ON: $missing"
for symbol in cjw_heap_alloc cjw_alloc cjw_gc_collect cjw_finalizers_drain cjw_static_root_table_register cjw_ti_ensure_gctib; do
  [[ $(owner "$ON" "$symbol") == rt_wasm.o ]] || fail "$symbol is not defined by rt_wasm.o"
  [[ $(owner "$OFF" "$symbol") == CjWasmHeap.c.o ]] || fail "$symbol is not defined by CjWasmHeap.c.o with the option OFF"
done
# rt_wasm.o defines the allocation entry points itself, without C forwarders.
for symbol in $(exports "$OFF" | grep -E '^CJ_MCC_(New(Pinned|WeakRef)?Object|New(Obj)?Array.*|OnFinalizerCreated)$'); do
  [[ $(owner "$ON" "$symbol") == rt_wasm.o ]] || fail "$symbol is not defined by rt_wasm.o"
done
echo "  ON: $(exports "$ON" | grep -c .) runtime symbols, none missing; the heap is rt_wasm.o"

echo "[3/4] live run"
for mode in off on; do
  archive=$OFF; [[ $mode == off ]] || archive=$ON
  link_program "$archive" "view-$mode" "$WORK/$mode.wasm"
  for env in "" CJ_WASM_GC_POISON=1; do
    run "$WORK/$mode.wasm" "$WORK/$mode.out" ${env:+--env $env} || { rc=$?; cat "$WORK/$mode.out"; fail "$mode ${env:-default}: exit $rc"; }
    [[ $(grep -c '^ok  ' "$WORK/$mode.out") == 12 && $(tail -1 "$WORK/$mode.out") == "selfhost heap: 0 failed" ]] \
      || { cat "$WORK/$mode.out"; fail "$mode ${env:-default}: unexpected output"; }
    echo "  $mode ${env:-default}: exit 0, 12 checks ok"
  done
  # A second statistics line would mean that the heap was set up twice.
  run "$WORK/$mode.wasm" "$WORK/$mode.stats" --env CJ_WASM_GC_STATS=1 || fail "$mode with statistics: exit $?"
  [[ $(grep -c 'gc stats:' "$WORK/$mode.stats") == 1 ]] || { cat "$WORK/$mode.stats"; fail "$mode: expected one statistics line"; }
  echo "  $mode: $(grep -o 'gc stats:.*' "$WORK/$mode.stats")"
done
# The allocation fast path counts its bytes lazily; both heaps must agree on the total.
allocated() { grep -o ' allocated=[0-9]*' "$WORK/$1.stats"; }
[[ $(allocated off) == $(allocated on) ]] || fail "allocated bytes differ: off$(allocated off), on$(allocated on)"
grep -qa "$C_HEAP_MARK" "$WORK/off.wasm" && ! grep -qa "$SELFHOST_MARK" "$WORK/off.wasm" || fail "off.wasm does not use the C heap"
grep -qa "$SELFHOST_MARK" "$WORK/on.wasm" && ! grep -qa "$C_HEAP_MARK" "$WORK/on.wasm" || fail "on.wasm does not use the self-hosted heap"
echo "  on.wasm carries the self-hosted heap and no CjWasmHeap.c string"

[[ $MUTATE == --mutate ]] || { echo "[4/4] mutations skipped (--mutate)"; echo PASS; exit 0; }
echo "[4/4] each broken collector must fail the live run"
mutate() { # <name> <file> <exact line> <replacement>
  local dir=$WORK/mut-$1 rc=0
  mkdir -p "$dir/src"; cp -r "$SRC" "$dir/src/wasm"; cp -r "$SRC/../../cmake" "$dir/cmake"
  python3 - "$dir/src/wasm/selfhost/$2" "$3" "$4" <<'PY' || fail "mutation $1 does not apply"
import sys
path, old, new = sys.argv[1:]
lines = open(path).read().split('\n')
hits = [i for i, line in enumerate(lines) if line.strip() == old]
assert len(hits) >= 1, old
for i in hits: lines[i] = new
open(path, 'w').write('\n'.join(lines))
PY
  build "$dir/src/wasm" "mut-$1/build" -DCANGJIE_HOME="$TARGET_SDK"
  link_program "$dir/build/libcangjie-runtime.a" "view-mut-$1" "$WORK/mut-$1.wasm"
  run "$WORK/mut-$1.wasm" "$dir/out" --env CJ_WASM_GC_POISON=1 || rc=$?
  [[ $rc != 0 ]] || fail "mutation $1 survived"
  echo "  $1: exit $rc; $(grep -am1 -E '^FAIL|heap failure|memory fault|wasm trap' "$dir/out" | cut -c1-110)"
}
mutate no-roots wasm_roots.cj 'traceRuntimeRoots()' ''
mutate no-weak-clear wasm_gc.cj 'clearWeakRefs()' ''
mutate no-finalizers wasm_gc.cj 'selectFinalizable()' ''
mutate null-alloc wasm_heap.cj 'return cjw_heap_alloc(size)' 'return 0u32'
run "$WORK/on.wasm" "$WORK/on.out" --env CJ_WASM_GC_POISON=1 || fail "restored heap: exit $?"
echo "  restored: exit 0"
echo PASS
