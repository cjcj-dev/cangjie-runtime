#!/usr/bin/env bash
set -euo pipefail

script_dir="$(cd "$(dirname "$0")" && pwd)"
runtime_dir="$(cd "${script_dir}/.." && pwd)"
build_dir="$(mktemp -d "${TMPDIR:-/tmp}/stw-diagnostics-unit.XXXXXX")"
trap 'rm -rf "${build_dir}"' EXIT

"${CXX:-c++}" -std=c++14 -O1 -fno-omit-frame-pointer -Wall -Wextra -Werror -pthread \
    -I"${runtime_dir}/src" \
    "${script_dir}/stw_diagnostics_unit.cpp" -o "${build_dir}/stw_diagnostics_unit" -ldl
"${build_dir}/stw_diagnostics_unit"
