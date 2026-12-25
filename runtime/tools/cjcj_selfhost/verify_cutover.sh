#!/usr/bin/env bash
# End-to-end verification, A/B symbol ownership check, and surgical red-to-green
# proof for CJCJ_SELFHOST_RUNTIME=ON vs OFF native libcangjie-runtime.{so,a}.
set -euo pipefail

ON_BUILD="${1:-/tmp/rtcut_build_on}"
OFF_BUILD="${2:-/tmp/rtcut_build_off}"
SDK_DIR="${CANGJIE_SDK_DIR:-/tmp/v006_reg_sdk/sdk/cangjie}"
CJCJ_RT_DIR="${CJCJ_RUNTIME_DIR:-/root/cj_build/cjcj-runtime}"
OUT_DIR="${OUT_DIR:-/root/cj_build/wt_008_rt_native_cutover/out}"

ON_SO="${ON_BUILD}/runtime-staging/lib/x86_64_Release/libcangjie-runtime.so"
OFF_SO="${OFF_BUILD}/runtime-staging/lib/x86_64_Release/libcangjie-runtime.so"
ON_A="${ON_BUILD}/runtime-staging/ar/x86_64_Release/libcangjie-runtime.a"
OFF_A="${OFF_BUILD}/runtime-staging/ar/x86_64_Release/libcangjie-runtime.a"
ON_CC_O="${ON_BUILD}/src/CMakeFiles/cangjie-runtime.dir/CompilerCalls.cpp.o"
OFF_CC_O="${OFF_BUILD}/src/CMakeFiles/cangjie-runtime.dir/CompilerCalls.cpp.o"
ON_CJ_O="${ON_BUILD}/cjcj_selfhost/cjcj_selfhost_merged.o"

CUT_SYMS=(
    CJ_MCC_GetObjClass CJ_MCC_GetTypeForAny CJ_MCC_GetTypeName
    CJ_MCC_IsInterface CJ_MCC_IsClass CJ_MCC_IsStruct CJ_MCC_IsPrimitive
    CJ_MCC_IsGeneric CJ_MCC_IsEnum CJ_MCC_IsFunction CJ_MCC_IsTuple
    CJ_MCC_IsReflectUnsupportedType CJ_MCC_GetTypeArgs CJ_MCC_GetSuperTypeInfo
)

echo "=== [0] Host & artifact provenance ==="
uptime
sha256sum "${ON_SO}" "${OFF_SO}" "${ON_A}" "${OFF_A}"
stat -c '%n %s bytes' "${ON_SO}" "${OFF_SO}"

WORK_DIR="$(mktemp -d /tmp/rtcut_verify.XXXXXX)"
trap 'rm -rf "${WORK_DIR}"' EXIT

nm --defined-only -g "${ON_CC_O}"  | awk '{print $3}' | sort -u > "${WORK_DIR}/on_cc.syms"
nm --defined-only -g "${OFF_CC_O}" | awk '{print $3}' | sort -u > "${WORK_DIR}/off_cc.syms"
nm --defined-only -g "${ON_CJ_O}"  | awk '{print $3}' | sort -u > "${WORK_DIR}/on_cj.syms"
nm -D --defined-only "${ON_SO}"  | awk '{print $3}' | sed 's/@.*//' | sort -u > "${WORK_DIR}/on.exp"
nm -D --defined-only "${OFF_SO}" | awk '{print $3}' | sed 's/@.*//' | sort -u > "${WORK_DIR}/off.exp"

echo "=== [1] Symbol & object ownership audit (ON vs OFF) ==="
on_cc=0; off_cc=0; on_cj=0; on_so=0; off_so=0
for s in "${CUT_SYMS[@]}"; do
    grep -qx "${s}" "${WORK_DIR}/on_cc.syms"  && on_cc=$((on_cc+1)) || true
    grep -qx "${s}" "${WORK_DIR}/off_cc.syms" && off_cc=$((off_cc+1)) || true
    grep -qx "${s}" "${WORK_DIR}/on_cj.syms"  && on_cj=$((on_cj+1)) || true
    grep -qx "${s}" "${WORK_DIR}/on.exp"      && on_so=$((on_so+1)) || true
    grep -qx "${s}" "${WORK_DIR}/off.exp"     && off_so=$((off_so+1)) || true
done
echo "  cutover_count=${#CUT_SYMS[@]}: ON_CompilerCalls=${on_cc} OFF_CompilerCalls=${off_cc} ON_cjcj_merged=${on_cj} ON_SO=${on_so} OFF_SO=${off_so}"
test "${on_cc}" -eq 0
test "${off_cc}" -eq "${#CUT_SYMS[@]}"
test "${on_cj}" -eq "${#CUT_SYMS[@]}"
test "${on_so}" -eq "${#CUT_SYMS[@]}"
test "${off_so}" -eq "${#CUT_SYMS[@]}"

on_cj_undef=$(nm "${ON_CJ_O}" | grep -c ' U ' || true)
on_leaked=$(grep -cE '_CN6rt_obj|_CN12cjcj_cutover' "${WORK_DIR}/on.exp" || true)
on_rt_obj_local=$(nm "${ON_SO}" | grep -c '_CN6rt_obj' || true)
off_rt_obj_local=$(nm "${OFF_SO}" | grep -c '_CN6rt_obj' || true)
on_ar_has=$(ar t "${ON_A}" | grep -c '^cjcj_selfhost_merged.o$' || true)
off_ar_has=$(ar t "${OFF_A}" | grep -c '^cjcj_selfhost_merged.o$' || true)
echo "  ON_merged_undef=${on_cj_undef} ON_dynsym_leaks=${on_leaked} ON_rt_obj_local=${on_rt_obj_local} OFF_rt_obj_local=${off_rt_obj_local} ON_a_has_merged=${on_ar_has} OFF_a_has_merged=${off_ar_has}"
test "${on_cj_undef}" -eq 0
test "${on_leaked}" -eq 0
test "${on_rt_obj_local}" -ge 1
test "${off_rt_obj_local}" -eq 0
test "${on_ar_has}" -eq 1
test "${off_ar_has}" -eq 0

missing_vs_off=$(comm -23 "${WORK_DIR}/off.exp" "${WORK_DIR}/on.exp" | wc -l)
extra_vs_off=$(comm -13 "${WORK_DIR}/off.exp" "${WORK_DIR}/on.exp" | wc -l)
echo "  dynsym diff ON vs OFF: missing=${missing_vs_off} extra=${extra_vs_off}"
test "${missing_vs_off}" -eq 0
test "${extra_vs_off}" -eq 0

echo "=== [2] Live E2E native execution (cjc self-host + 6-part E2E suite, N=3 A/B) ==="
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
E2E_SRC="${SCRIPT_DIR}/e2e_suite.cj"
E2E_BIN="${WORK_DIR}/e2e_suite"
ON_SO_DIR="$(dirname "${ON_SO}")"
OFF_SO_DIR="$(dirname "${OFF_SO}")"

# Compile E2E suite using cjc ITSELF dynamically linked against ON libcangjie-runtime.so
LD_DEBUG=libs LD_PRELOAD="${ON_SO}" \
    LD_LIBRARY_PATH="${ON_SO_DIR}:${SDK_DIR}/runtime/lib/linux_x86_64_cjnative:${SDK_DIR}/third_party/llvm/lib" \
    CANGJIE_HOME="${SDK_DIR}" \
    "${SDK_DIR}/bin/cjc" -O2 "${E2E_SRC}" -o "${E2E_BIN}" 2>"${WORK_DIR}/cjc_ld.log"
cjc_loaded=$(grep -m1 "calling init: ${ON_SO}" "${WORK_DIR}/cjc_ld.log" || true)
echo "  cjc compiled e2e_suite rc=0; loaded: ${cjc_loaded}"
test -n "${cjc_loaded}"
sha256sum "${E2E_BIN}"

for arm in ON OFF; do
    if [[ "${arm}" == "ON" ]]; then
        so_dir="${ON_SO_DIR}"; so_path="${ON_SO}"
    else
        so_dir="${OFF_SO_DIR}"; so_path="${OFF_SO}"
    fi
    for i in 1 2 3; do
        t0=$(date +%s%N)
        LD_DEBUG=libs LD_LIBRARY_PATH="${so_dir}:${SDK_DIR}/runtime/lib/linux_x86_64_cjnative" \
            "${E2E_BIN}" >"${WORK_DIR}/${arm}_${i}.out" 2>"${WORK_DIR}/${arm}_${i}.ld"
        t1=$(date +%s%N)
        ms=$(( (t1 - t0) / 1000000 ))
        grep -q "calling init: ${so_path}" "${WORK_DIR}/${arm}_${i}.ld"
        grep -q "E2E_6_TYPES: OK" "${WORK_DIR}/${arm}_${i}.out"
        echo "  arm=${arm} run=${i} rc=0 wall_ms=${ms} $(grep E2E_2_REFLECT "${WORK_DIR}/${arm}_${i}.out")"
    done
done

echo "=== [3] Surgical Red-to-Green mutation proof on rt_obj/object_header.cj ==="
RT_OBJ_FILE="${CJCJ_RT_DIR}/packages/rt_obj/object_header.cj"
PRE_SHA=$(sha256sum "${RT_OBJ_FILE}" | awk '{print $1}')
cp -a "${RT_OBJ_FILE}" "${WORK_DIR}/object_header.cj.bak"
restore_rt_obj() {
    cp "${WORK_DIR}/object_header.cj.bak" "${RT_OBJ_FILE}"
}
trap 'restore_rt_obj; rm -rf "${WORK_DIR}"' EXIT

python3 - "${RT_OBJ_FILE}" <<'PYEOF'
import sys
p = sys.argv[1]
s = open(p).read()
needle = "public func typeKindIsClass(kind: Int8): Bool {\n"
i = s.index(needle)
j = s.index("\n}\n", i)
mutated = s[:i + len(needle)] + "    return false // R2G_MUTATION" + s[j:]
open(p, "w").write(mutated)
PYEOF

# Rebuild cjcj_selfhost_merged.o + relink ON libcangjie-runtime.so (skip heavy gc_unit POST_BUILD)
ninja -C "${ON_BUILD}" cjcj-selfhost-objects
# Relink SO directly using the exact link command from build.ninja (or touch & relink)
python3 - "${ON_BUILD}" <<'PYEOF'
import subprocess, sys
bdir = sys.argv[1]
# Extract link command for libcangjie-runtime.so from ninja -t commands
out = subprocess.check_output(["ninja", "-C", bdir, "-t", "commands", "cangjie-runtime"], text=True)
link_cmd = None
for line in out.splitlines():
    if "libcangjie-runtime.so" in line and "clang++" in line:
        # Strip the POST_BUILD publish_runtime_output.py chain so relink is instant
        link_cmd = line.split("&& cd ")[0]
        break
assert link_cmd, "link command not found"
subprocess.check_call(link_cmd, shell=True, cwd=bdir)
PYEOF

set +e
LD_LIBRARY_PATH="${ON_SO_DIR}:${SDK_DIR}/runtime/lib/linux_x86_64_cjnative" \
    "${E2E_BIN}" >"${WORK_DIR}/r2g_red_on.out" 2>&1
red_on_rc=$?
LD_LIBRARY_PATH="${OFF_SO_DIR}:${SDK_DIR}/runtime/lib/linux_x86_64_cjnative" \
    "${E2E_BIN}" >"${WORK_DIR}/r2g_red_off.out" 2>&1
red_off_rc=$?
set -e
red_msg=$(grep -m1 -E 'FAIL:|Exception|Error' "${WORK_DIR}/r2g_red_on.out" || head -n 2 "${WORK_DIR}/r2g_red_on.out" | tr '\n' ' ')
echo "  R2G RED: ON_rc=${red_on_rc} (${red_msg}) | OFF_rc=${red_off_rc}"
test "${red_on_rc}" -ne 0
grep -qE 'FAIL: dog not ClassTypeInfo|Exception|Error' "${WORK_DIR}/r2g_red_on.out"
test "${red_off_rc}" -eq 0

restore_rt_obj
POST_SHA=$(sha256sum "${RT_OBJ_FILE}" | awk '{print $1}')
echo "  R2G restore: PRE_SHA=${PRE_SHA} POST_SHA=${POST_SHA}"
test "${PRE_SHA}" = "${POST_SHA}"

ninja -C "${ON_BUILD}" cjcj-selfhost-objects
python3 - "${ON_BUILD}" <<'PYEOF'
import subprocess, sys
bdir = sys.argv[1]
out = subprocess.check_output(["ninja", "-C", bdir, "-t", "commands", "cangjie-runtime"], text=True)
link_cmd = [l.split("&& cd ")[0] for l in out.splitlines() if "libcangjie-runtime.so" in l and "clang++" in l][0]
subprocess.check_call(link_cmd, shell=True, cwd=bdir)
PYEOF

LD_LIBRARY_PATH="${ON_SO_DIR}:${SDK_DIR}/runtime/lib/linux_x86_64_cjnative" \
    "${E2E_BIN}" >"${WORK_DIR}/r2g_green_on.out" 2>&1
echo "  R2G GREEN: ON_rc=0 ($(grep E2E_2_REFLECT "${WORK_DIR}/r2g_green_on.out"))"

echo "=== [4] Publish drop-in SO to ${OUT_DIR} ==="
mkdir -p "${OUT_DIR}"
cp -f "${ON_SO}" "${OUT_DIR}/libcangjie-runtime.so"
cp -f "${ON_A}" "${OUT_DIR}/libcangjie-runtime.a"
sha256sum "${OUT_DIR}/libcangjie-runtime.so" "${OUT_DIR}/libcangjie-runtime.a" | tee "${OUT_DIR}/SHA256SUMS"
uptime
echo "VERIFY_CUTOVER_ALL_PASS"
