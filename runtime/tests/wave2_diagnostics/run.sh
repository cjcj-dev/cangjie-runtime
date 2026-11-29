#!/usr/bin/env bash
# Usage: run.sh <directory containing both runtime SOs> <private output directory>
set -eu -o pipefail
here=$(cd "$(dirname "$0")" && pwd)
lib=$(realpath "$1")
out=$(realpath -m "$2")
mkdir -p "$out"
export LD_LIBRARY_PATH="$lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
c++ -std=c++17 -I"$here/../../src" "$here/diagnostics.cpp" -L"$lib" -lcangjie-runtime -ldl -o "$out/diagnostics"
ldd "$out/diagnostics" >"$out/linked.log"
sha256sum "$out/diagnostics" "$lib/libcangjie-runtime.so" "$lib/libboundscheck.so" >"$out/sha256"
c++ -std=c++17 -I"$here/../../src" "$here/named_writer.cpp" -L"$lib" -lcangjie-runtime -ldl -pthread -o "$out/named_writer"
sha256sum "$out/named_writer" >>"$out/sha256"
result=0
python3 "$here/named_dump.py" "$out/named_writer" "$lib" >"$out/named.log" 2>&1 || result=$?
echo "$result" >"$out/named.rc"
cat "$out/named.log"
for arm in loader dump; do
    rc=0
    "$out/diagnostics" "$arm" >"$out/$arm.log" 2>&1 || rc=$?
    echo "$rc" >"$out/$arm.rc"
    if (( rc != 0 )); then result=1; fi
done
if ! grep -Fq 'loading /dev/null/wave2-missing.so failed: ' "$out/loader.log"; then
    echo 'ASSERT loader error context FAIL'
    result=1
else
    echo 'ASSERT loader error context PASS'
fi
cat "$out/loader.log" "$out/dump.log"
exit "$result"
