#!/usr/bin/env bash
# Copyright (c) Huawei Technologies Co., Ltd. 2027. All rights reserved.
# Licensed under Apache-2.0 with Runtime Library Exception.

# Tests the error paths of the std C shims on a Linux host. Usage: [CC=clang] run_cshim.sh
set -euo pipefail
tests=$(cd "$(dirname "$0")" && pwd)
src=$(cd "$tests/../../libs/std" && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
status=0

run() { # <name> <source> <native directory> [option...]
    local name=$1 source=$2 native=$3
    shift 3
    if "${CC:-cc}" -std=gnu11 -O1 -Wall -Wextra -Wno-unused-parameter "$@" -I"$src/$native" "$tests/$source" -o "$work/$name" &&
        "$work/$name"; then
        echo "PASS $name"
    else
        echo "FAIL $name"
        status=1
    fi
}

# These sources need WASI or Apple headers, so test the text of the functions with host stubs.
extract() { # <source> <output> <sed range>...
    local source=$1 output=$2 range text
    shift 2
    mkdir -p "$(dirname "$output")"
    for range in "$@"; do
        text=$(sed -n "$range" "$source")
        [ -n "$text" ] || { echo "No match for $range in $source" >&2; exit 1; }
        printf '%s\n' "$text"
    done > "$output"
}

run processor_count processor_count.c runtime/native
run clock_failure clock_failure.c time/native
run raw_address_len raw_address_len.c net/native
for version in 2 3; do
    extract "$src/net/native/net_wasip$version.c" "$work/p$version/get_option_int.inc" \
        '/^enum {$/,/^};/p' '/^static int socketError;/p' '/^static int fail(/,/^}/p' \
        '/^int CJ_SockErrnoGet(/,/^}/p' '/^int CJ_GetOptionInt(/,/^}/p'
    run "get_option_int_p$version" get_option_int.c net/native -I"$work/p$version"
done
extract "$src/process/native/process_impl_macos.c" "$work/process/process_time.inc" \
    '/^int64_t GetSystemTimeOrUserTime(/,/^}/p'
run process_time_ios process_time.c process/native -I"$work/process" -D__ios__
run process_time_macos process_time.c process/native -I"$work/process"
exit "$status"
