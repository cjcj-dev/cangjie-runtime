#!/bin/bash
# Usage: run.sh [llvm-mingw bin directory]. The stub test also needs wine.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
src=$here/../../src
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
"${CXX:-c++}" -std=c++17 -Wall -Wextra -I"$src/os/Windows" "$here/unwind_info_test.cpp" -o "$out/unwind_info_test"
"$out/unwind_info_test"
"${CXX:-c++}" -std=c++17 -Wall -Wextra -D_WIN64 -I"$src" -I"$src/../include" \
    "$here/n2c_unwind_status_test.cpp" "$src/UnwindStack/UnwindContext.cpp" -o "$out/n2c_unwind_status_test"
"$out/n2c_unwind_status_test"
[ $# -ge 1 ] || { echo "SKIP local region stub: no llvm-mingw given"; exit 0; }
# Only the macros and one stub: the full file references the whole runtime.
{
    awk '/\.global unwindPCForC2RStubStart/{exit}{print}' "$src/arch/x86_64_windows/CalleeSavedStub.S"
    echo '    LocalRegionStub MCC_StartLocalRegion CJ_MCC_StartLocalRegion'
} > "$out/stub.S"
"$1/x86_64-w64-mingw32-clang++" -static "$here/local_region_stub_test.cpp" "$out/stub.S" -o "$out/stub.exe"
WINEDEBUG=-all wine "$out/stub.exe"
