#!/usr/bin/env bash
# Run against an x86-64 Linux CMake build with MRT_TESTABLE_INTERNALS enabled.
set -euo pipefail
build=$(realpath "${1:?usage: run_gc_w5.sh TESTABLE_BUILD_DIR}")
cd "$(dirname "$0")/.."
lib="$build/runtime-staging/lib/x86_64_Release"
cxx=${CXX:-clang++}
out="$build/gc_w5/${cxx##*/}"
mkdir -p "$out"
# Use the DSO's live barrier masks and heap bounds even with GCC's PIE defaults.
"$cxx" -std=c++17 -O3 -fPIC -fvisibility-inlines-hidden -fno-rtti -DLINUX \
    -DMRT_USE_COPYGC -DMRT_USE_CJTHREAD_RENAME -DMRT_GC_UNIT_TESTS=1 \
    -DMRT_TESTABLE_INTERNALS=1 -DMRT_PRODUCT_TESTABLE_INTERNALS=1 \
    -Itests/gc_unit -Isrc -Isrc/Heap -Isrc/Heap/z/os/linux -Iinclude \
    -I"$build/runtime-staging/include" -Ithird_party/third_party_bounds_checking_function/include \
    tests/gc_unit/gc_unit_main.cpp tests/gc_unit/gc_cycle_sequence_fixture.cpp \
    tests/gc_unit/gc_worker_fixture.cpp test/gc_w5.cpp test/gc_w7.cpp -L"$lib" -lcangjie-runtime \
    -lboundscheck -pthread -ldl -o "$out/cj_gc_w5"
bash tests/gc_unit/run_parallel_tests.sh "$out/cj_gc_w5" --main-only "$out" "$lib"
