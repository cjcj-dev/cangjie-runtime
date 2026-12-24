#!/bin/bash
# Builds and runs the wasm32-wasi heap/GC unit tests under node:wasi.
#   run_heap_tests.sh <clang> <wasm-ld> <wasi-sysroot> <run_wasi.mjs> <outdir> [heap.c override]
# Exit status = number of failed expectations (0 = all met). Prints HEAP_TEST_FAILS=<n>.
set -u
CC=$1; LD=$2; SR=$3; RUN=$4; OUT=$5
NODE=${NODE:-node}
# V8 crashes in a GC triggered from the WASI fd_write fast-API callback once the linear memory is large
# (InnerPointerToCodeCache::GetCacheEntry, node v20.19.0 and v22.23.3); disable fast API calls.
NODE_FLAGS=${NODE_FLAGS:---no-turbo-fast-api-calls}
HERE=$(cd "$(dirname "$0")" && pwd); SRC=$(cd "$HERE/../../src/wasm" && pwd)
HEAPC=${6:-$SRC/CjWasmHeap.c}
mkdir -p "$OUT"; cd "$OUT" || exit 99
# Same compile options as the product library (runtime/src/wasm/CMakeLists.txt), including wasm EH.
FLAGS="--target=wasm32-wasip1 --sysroot=$SR -O2 -std=c11 -Wall -Wextra -Werror -fno-exceptions -mexception-handling -mllvm -wasm-enable-eh -I$SRC"
FAILS=0
unset CJ_WASM_GC_POISON CJ_WASM_HEAP_REDZONE CJ_WASM_GOGC CJ_WASM_GC_EVERY
"$CC" $FLAGS -std=c++17 -fexceptions -fwasm-exceptions -c "$SRC/CjWasmCleanup.cpp" -o cleanup.o || exit 99
"$CC" $FLAGS -Wno-unused-command-line-argument -c "$SRC/CjWasmCatch.s" -o catch.o || exit 99
"$CC" $FLAGS -Wno-unused-command-line-argument -c "$SRC/CjWasmJspiAsm.s" -o jspi.o || exit 99
COMMON=(cleanup.o catch.o jspi.o)
for name in CjWasmThreads CjWasmJspi CjWasmHandles; do
  "$CC" $FLAGS -c "$SRC/$name.c" -o "$name.o" || exit 99
  COMMON+=("$name.o")
done
"$CC" $FLAGS -c "$HEAPC" -o heap.o; c1=$?
"$CC" $FLAGS -c "$HERE/CjWasmHeapTest.c" -o heap_test.o; c2=$?
"$LD" -o heap_test.wasm "$SR/lib/wasm32-wasi/crt1-command.o" heap.o heap_test.o "${COMMON[@]}" -L"$SR/lib/wasm32-wasi" -lc; c3=$?
echo "build cc_heap=$c1 cc_test=$c2 ld=$c3"
if [ $c1 -ne 0 ] || [ $c2 -ne 0 ] || [ $c3 -ne 0 ]; then echo "HEAP_TEST_FAILS=99"; exit 99; fi
sha256sum heap_test.wasm; echo "node=$("$NODE" --version) flags=$NODE_FLAGS"
"$NODE" $NODE_FLAGS "$RUN" heap_test.wasm all > all.out 2> all.err; r=$?
cat all.out
grep -q '^HEAP_UNIT_FAILS=0$' all.out && [ $r -eq 0 ] || FAILS=$((FAILS+1))
echo "mode all rc=$r"
run_positive() {
  local label=$1 mode=$2 marker=$3
  shift 3
  if env "$@" "$NODE" $NODE_FLAGS "$RUN" heap_test.wasm "$mode" > "$label.out" 2> "$label.err" &&
      grep -q "^$marker$" "$label.out"; then
    echo "PASS $label $*"
  else
    cat "$label.out" "$label.err"
    echo "FAIL $label $*"
    FAILS=$((FAILS+1))
  fi
}
run_positive poison all HEAP_UNIT_FAILS=0 CJ_WASM_GC_POISON=1
run_positive coalesce coalesce "PASS large_coalesce"
run_positive coalesce_poison coalesce "PASS large_coalesce" CJ_WASM_GC_POISON=1
run_positive coalesce_redzone coalesce "PASS large_coalesce" CJ_WASM_HEAP_REDZONE=1
run_positive pacer_default pacer16 "PASS gogc_pacer"
run_positive pacer_floor pacer8 "PASS gogc_pacer" CJ_WASM_GOGC=25
run_positive pacer_scaled pacer24 "PASS gogc_pacer" CJ_WASM_GOGC=150
run_positive pacer_off pacer_off "PASS gogc_pacer" CJ_WASM_GOGC=off
# mode expected_rc expected_stderr_fragment
# Sweep the limit by one page over a whole chunk: depending on what is left, either memory.grow or the chunk
# metadata allocation is the first to fail.
for pages in $(seq 256 271); do
  "$LD" -o heap_oom.wasm --max-memory=$((pages * 65536)) "$SR/lib/wasm32-wasi/crt1-command.o" heap.o heap_test.o \
    "${COMMON[@]}" -L"$SR/lib/wasm32-wasi" -lc || exit 99
  for want in oom_recovery:0 oom_after_gc:0 oom_exhausted:135; do
    mode=${want%:*}
    "$NODE" $NODE_FLAGS "$RUN" heap_oom.wasm $mode > $mode.out 2> $mode.err; r=$?
    v=PASS; [ $r = ${want#*:} ] || v=FAIL
    [ $r = 0 ] || grep -q 'out of memory allocating' $mode.err || v=FAIL
    [ $v = PASS ] || FAILS=$((FAILS+1))
    echo "$v mode=$mode max_pages=$pages rc=$r want=${want#*:}"
  done
done
while read -r mode want frag; do
  "$NODE" $NODE_FLAGS "$RUN" heap_test.wasm "$mode" > "$mode.out" 2> "$mode.err"; r=$?
  msg=$(grep -v -i 'experimentalwarning\|trace-warnings' "$mode.err" | head -c 220 | tr '\n' '|')
  v=FAIL; if [ "$r" = "$want" ] && { [ "$frag" = - ] || grep -q -- "$frag" "$mode.err"; }; then v=PASS; fi
  [ $v = PASS ] || FAILS=$((FAILS+1))
  echo "$v mode=$mode rc=$r want=$want out=$(tr '\n' '|' < "$mode.out") err=$msg"
done <<'MODES'
gate 0 -
collect_before_enable 0 -
no_gctib 135 no GC tib
rt_varray 135 no derivable runtime field layout
wild_ti 139 outside linear memory
tib_beyond 139 beyond its
array_bounds 139 exceeds its
negative_length 139 negative length -9223372036854775808
negative_leaf_length 139 negative length -1
frame_order 139 is not below its caller frame
null_slot 139 entry 0 (0) is NULL
table_in_heap 139 is NULL or inside the managed heap
verify_interior 139 not at the start of a live object
MODES
# Runtime-held roots: full runtime (CjWasmRuntime.c + heap) with a test-supplied Cangjie entry.
RTC=${7:-$SRC/CjWasmRuntime.c}
"$CC" $FLAGS -c "$SRC/CjWasmReactor.c" -o reactor.o && "$CC" $FLAGS -c "$SRC/CjstartWasm.c" -o start.o && "$CC" $FLAGS -c "$RTC" -o rt.o && "$CC" $FLAGS -c "$HERE/CjWasmRuntimeRootTest.c" -o rt_root_test.o && \
  "$LD" -o rt_root_test.wasm "$SR/lib/wasm32-wasi/crt1-command.o" rt.o heap.o rt_root_test.o start.o reactor.o "${COMMON[@]}" -L"$SR/lib/wasm32-wasi" -lc; c4=$?
r=NA; [ $c4 -eq 0 ] && { "$NODE" $NODE_FLAGS "$RUN" rt_root_test.wasm > rt_root.out 2> rt_root.err; r=$?; }
v=FAIL; [ "$r" = 0 ] && grep -q '^THREAD_ROOT_FAILS=0$' rt_root.out && v=PASS
[ $v = PASS ] || FAILS=$((FAILS+1))
echo "$v mode=rt_thread_root rc=$r want=0 build=$c4 out=$(tr '\n' '|' < rt_root.out 2>/dev/null)"
"$CC" $FLAGS -c "$HERE/CjWasmTypeQueryTest.c" -o type_query_test.o && \
  "$LD" -o type_query_test.wasm "$SR/lib/wasm32-wasi/crt1-command.o" rt.o heap.o type_query_test.o start.o reactor.o "${COMMON[@]}" -L"$SR/lib/wasm32-wasi" -lc; c5=$?
r=NA; [ $c5 -eq 0 ] && { "$NODE" $NODE_FLAGS "$RUN" type_query_test.wasm > type_query.out 2> type_query.err; r=$?; }
v=FAIL; [ "$r" = 0 ] && grep -q '^TYPE_QUERY_FAILS=0$' type_query.out && v=PASS
[ $v = PASS ] || FAILS=$((FAILS+1))
echo "$v mode=type_query rc=$r want=0 build=$c5 out=$(tr '\n' '|' < type_query.out 2>/dev/null)"
"$CC" $FLAGS -c "$HERE/CjWasmFinalizerTest.c" -o finalizer_test.o && \
  "$LD" -o finalizer_test.wasm "$SR/lib/wasm32-wasi/crt1-command.o" rt.o heap.o finalizer_test.o start.o reactor.o "${COMMON[@]}" -L"$SR/lib/wasm32-wasi" -lc; c6=$?
for setting in CJ_WASM_GC_VERIFY=0 CJ_WASM_GC_VERIFY=1 CJ_WASM_GC_EVERY=1 CJ_WASM_GC_POISON=1 CJ_WASM_HEAP_REDZONE=1; do
  r=NA; [ $c6 -eq 0 ] && { env $setting "$NODE" $NODE_FLAGS "$RUN" finalizer_test.wasm > finalizer.out 2> finalizer.err; r=$?; }
  v=FAIL; [ "$r" = 0 ] && grep -q '^FINALIZER_FAILS=0$' finalizer.out && v=PASS
  [ $v = PASS ] || FAILS=$((FAILS+1))
  echo "$v mode=finalizer $setting rc=$r want=0 build=$c6 out=$(tr '\n' '|' < finalizer.out 2>/dev/null)"
done
echo "HEAP_TEST_FAILS=$FAILS"
exit $FAILS
