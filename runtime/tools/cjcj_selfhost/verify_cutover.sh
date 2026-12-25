#!/usr/bin/env bash
# End-to-end verification, Pure-Cangjie ABI ownership/disassembly audit,
# live zero-FFI pure-Cangjie caller check, and surgical red-to-green proof
# for CJCJ_SELFHOST_RUNTIME=ON vs OFF native libcangjie-runtime.{so,a}.
set -euo pipefail

ON_BUILD="${1:-/tmp/cjabi_rt_build_on}"
OFF_BUILD="${2:-/tmp/cjabi_rt_build_off}"
SDK_DIR="${CANGJIE_SDK_DIR:-/root/cj_build/bench_v008/sdk_v008/cangjie}"
CJCJ_RT_DIR="${CJCJ_RUNTIME_DIR:-/root/cj_build/wt_008_cjabi_cjcj_rt}"
OUT_DIR="${OUT_DIR:-/root/cj_build/wt_008_cjabi_rt/out}"

ON_SO="${ON_BUILD}/runtime-staging/lib/x86_64_Release/libcangjie-runtime.so"
OFF_SO="${OFF_BUILD}/runtime-staging/lib/x86_64_Release/libcangjie-runtime.so"
ON_A="${ON_BUILD}/runtime-staging/ar/x86_64_Release/libcangjie-runtime.a"
OFF_A="${OFF_BUILD}/runtime-staging/ar/x86_64_Release/libcangjie-runtime.a"
ON_CJO="${ON_BUILD}/cjcj_selfhost/modules/rt_obj.cjo"
ON_CC_O="${ON_BUILD}/src/CMakeFiles/cangjie-runtime.dir/CompilerCalls.cpp.o"
OFF_CC_O="${OFF_BUILD}/src/CMakeFiles/cangjie-runtime.dir/CompilerCalls.cpp.o"
ON_CJ_O="${ON_BUILD}/cjcj_selfhost/cjcj_selfhost_merged.o"
OBJDUMP="${SDK_DIR}/third_party/llvm/bin/llvm-objdump"
[[ -x "${OBJDUMP}" ]] || OBJDUMP="objdump"

CUT_PAIRS=(
    "CJ_MCC_GetObjClass:_CN6rt_obj16rtObjGetObjClassHPu"
    "CJ_MCC_GetTypeForAny:_CN6rt_obj18rtObjGetTypeForAnyHPu"
    "CJ_MCC_GetTypeName:_CN6rt_obj16rtObjGetTypeNameHPu"
    "CJ_MCC_IsInterface:_CN6rt_obj16rtObjIsInterfaceHPu"
    "CJ_MCC_IsClass:_CN6rt_obj12rtObjIsClassHPu"
    "CJ_MCC_IsStruct:_CN6rt_obj13rtObjIsStructHPu"
    "CJ_MCC_IsPrimitive:_CN6rt_obj16rtObjIsPrimitiveHPu"
    "CJ_MCC_IsGeneric:_CN6rt_obj14rtObjIsGenericHPu"
    "CJ_MCC_IsEnum:_CN6rt_obj11rtObjIsEnumHPu"
    "CJ_MCC_IsFunction:_CN6rt_obj15rtObjIsFunctionHPu"
    "CJ_MCC_IsTuple:_CN6rt_obj12rtObjIsTupleHPu"
    "CJ_MCC_IsReflectUnsupportedType:_CN6rt_obj29rtObjIsReflectUnsupportedTypeHPu"
    "CJ_MCC_GetTypeArgs:_CN6rt_obj16rtObjGetTypeArgsHPu"
    "CJ_MCC_GetSuperTypeInfo:_CN6rt_obj21rtObjGetSuperTypeInfoHPu"
)
PKG_STUBS=(_CGP6rt_objiiHv _CGP6rt_objilHv _CGP6rt_objifHv)
RT_OBJ_HELPERS=(
    _CN6rt_obj25stateWordBitsTypeInfoAddrHm
    _CN6rt_obj19typeKindIsInterfaceHa
    _CN6rt_obj15typeKindIsClassHa
    _CN6rt_obj16typeKindIsStructHa
    _CN6rt_obj23typeKindIsPrimitiveTypeHa
    _CN6rt_obj17typeKindIsGenericHa
    _CN6rt_obj14typeKindIsEnumHa
    _CN6rt_obj18typeKindIsTempEnumHa
    _CN6rt_obj14typeKindIsFuncHa
    _CN6rt_obj15typeKindIsTupleHa
    _CN6rt_obj32typeKindIsReflectUnsupportedTypeHa
)

echo "=== [0] Host & artifact provenance ==="
uptime
test -f "${ON_CJO}"
sha256sum "${ON_SO}" "${OFF_SO}" "${ON_A}" "${OFF_A}" "${ON_CJO}"
stat -c '%n %s bytes' "${ON_SO}" "${OFF_SO}" "${ON_CJO}"

WORK_DIR="$(mktemp -d /tmp/cjabi_verify.XXXXXX)"
trap 'rm -rf "${WORK_DIR}"' EXIT

nm --defined-only -g "${ON_CC_O}"  | awk '{print $3}' | sort -u > "${WORK_DIR}/on_cc.syms"
nm --defined-only -g "${OFF_CC_O}" | awk '{print $3}' | sort -u > "${WORK_DIR}/off_cc.syms"
nm --defined-only -g "${ON_CJ_O}"  | awk '{print $3}' | sort -u > "${WORK_DIR}/on_cj.syms"
nm -D --defined-only "${ON_SO}"  | awk '{print $3}' | sed 's/@.*//' | sort -u > "${WORK_DIR}/on.exp"
nm -D --defined-only "${OFF_SO}" | awk '{print $3}' | sed 's/@.*//' | sort -u > "${WORK_DIR}/off.exp"
nm -D --defined-only "${ON_SO}"  | awk '{sub(/@.*/, "", $3); print $3, $1}' > "${WORK_DIR}/on.addrs"

echo "=== [1] Pure-Cangjie ABI symbol & zero-byte alias audit (ON vs OFF) ==="
on_cc=0; off_cc=0; on_cj_pure=0; on_so_pure=0; off_so_pure=0; exact_alias=0
for pair in "${CUT_PAIRS[@]}"; do
    legacy="${pair%%:*}"
    cj_sym="${pair#*:}"
    grep -qx "${legacy}" "${WORK_DIR}/on_cc.syms"  && on_cc=$((on_cc+1)) || true
    grep -qx "${legacy}" "${WORK_DIR}/off_cc.syms" && off_cc=$((off_cc+1)) || true
    grep -qx "${cj_sym}" "${WORK_DIR}/on_cj.syms"  && on_cj_pure=$((on_cj_pure+1)) || true
    grep -qx "${cj_sym}" "${WORK_DIR}/on.exp"      && on_so_pure=$((on_so_pure+1)) || true
    grep -qx "${cj_sym}" "${WORK_DIR}/off.exp"     && off_so_pure=$((off_so_pure+1)) || true
    a_cj=$(awk -v s="${cj_sym}" '$1==s {print $2; exit}' "${WORK_DIR}/on.addrs")
    a_lg=$(awk -v s="${legacy}" '$1==s {print $2; exit}' "${WORK_DIR}/on.addrs")
    if [[ -n "${a_cj}" && "${a_cj}" == "${a_lg}" ]]; then
        exact_alias=$((exact_alias+1))
    fi
done
on_stubs=0; off_stubs=0
for st in "${PKG_STUBS[@]}"; do
    grep -qx "${st}" "${WORK_DIR}/on.exp"  && on_stubs=$((on_stubs+1)) || true
    grep -qx "${st}" "${WORK_DIR}/off.exp" && off_stubs=$((off_stubs+1)) || true
done
echo "  cutover_count=${#CUT_PAIRS[@]}: ON_CompilerCalls=${on_cc} OFF_CompilerCalls=${off_cc} ON_merged_pure_CJ=${on_cj_pure} ON_SO_pure_CJ=${on_so_pure} OFF_SO_pure_CJ=${off_so_pure} zero_byte_alias_matches=${exact_alias}"
echo "  lifecycle_stubs: ON_SO=${on_stubs}/${#PKG_STUBS[@]} OFF_SO=${off_stubs}/${#PKG_STUBS[@]}"
test "${on_cc}" -eq 0
test "${off_cc}" -eq "${#CUT_PAIRS[@]}"
test "${on_cj_pure}" -eq "${#CUT_PAIRS[@]}"
test "${on_so_pure}" -eq "${#CUT_PAIRS[@]}"
test "${off_so_pure}" -eq 0
test "${exact_alias}" -eq "${#CUT_PAIRS[@]}"
test "${on_stubs}" -eq "${#PKG_STUBS[@]}"
test "${off_stubs}" -eq 0

on_cj_undef=$(nm "${ON_CJ_O}" | grep -c ' U ' || true)
on_leaked_cutover=$(grep -c '_CN12cjcj_cutover' "${WORK_DIR}/on.exp" || true)
on_ar_has=$(ar t "${ON_A}" | grep -c '^cjcj_selfhost_merged.o$' || true)
off_ar_has=$(ar t "${OFF_A}" | grep -c '^cjcj_selfhost_merged.o$' || true)
missing_vs_off=$(comm -23 "${WORK_DIR}/off.exp" "${WORK_DIR}/on.exp" | wc -l)
extra_vs_off=$(comm -13 "${WORK_DIR}/off.exp" "${WORK_DIR}/on.exp" | wc -l)
expected_extra=$(( ${#CUT_PAIRS[@]} + ${#RT_OBJ_HELPERS[@]} + ${#PKG_STUBS[@]} ))
echo "  ON_merged_undef=${on_cj_undef} ON_cutover_leaks=${on_leaked_cutover} ON_a_has_merged=${on_ar_has} OFF_a_has_merged=${off_ar_has}"
echo "  dynsym diff ON vs OFF: missing=${missing_vs_off} extra=${extra_vs_off} (expected=${expected_extra}: 14 rtObj* + 11 leaf helpers + 3 _CGP6rt_obj*)"
test "${on_cj_undef}" -eq 0
test "${on_leaked_cutover}" -eq 0
test "${on_ar_has}" -eq 1
test "${off_ar_has}" -eq 0
test "${missing_vs_off}" -eq 0
test "${extra_vs_off}" -eq "${expected_extra}"

echo "=== [1b] Disassembly proof of pure-Cangjie exports inside ON libcangjie-runtime.so ==="
"${OBJDUMP}" -d "${ON_SO}" | awk '/<_CN6rt_obj16rtObjGetObjClassHPu>:/,/^$/'
"${OBJDUMP}" -d "${ON_SO}" | awk '/<_CN6rt_obj12rtObjIsClassHPu>:/,/^$/'
"${OBJDUMP}" -d "${ON_SO}" | awk '/<_CN6rt_obj21rtObjGetSuperTypeInfoHPu>:/,/^$/'

echo "=== [2] Live Zero-FFI Pure-Cangjie ABI Caller (ZERO foreign func, ZERO @C) ==="
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PURE_SRC="${SCRIPT_DIR}/pure_cjabi_caller.cj"
ON_SO_DIR="$(dirname "${ON_SO}")"
OFF_SO_DIR="$(dirname "${OFF_SO}")"
ON_MOD_DIR="$(dirname "${ON_CJO}")"

foreign_hits=$(/usr/bin/grep -cE '^[[:space:]]*foreign[[:space:]]+func|^[[:space:]]*@C\b' "${PURE_SRC}" || true)
echo "  pure_cjabi_caller.cj foreign_func_or_atC_count=${foreign_hits}"
test "${foreign_hits}" -eq 0

# Build -O0 (out-of-line direct dynamic calls to _CN6rt_obj* in libcangjie-runtime.so)
# and -O2 (@Frozen cross-package inlining from rt_obj.cjo), linking ONLY against ON SO.
PURE_O0="${WORK_DIR}/pure_cjabi_o0"
PURE_O2="${WORK_DIR}/pure_cjabi_o2"
mkdir -p "${WORK_DIR}/o0_temps" "${WORK_DIR}/o2_temps"
LD_LIBRARY_PATH="${ON_SO_DIR}:${SDK_DIR}/runtime/lib/linux_x86_64_cjnative:${SDK_DIR}/third_party/llvm/lib" \
    CANGJIE_HOME="${SDK_DIR}" \
    "${SDK_DIR}/bin/cjc" -O0 --import-path "${ON_MOD_DIR}" -L "${ON_SO_DIR}" \
    --save-temps="${WORK_DIR}/o0_temps" "${PURE_SRC}" -o "${PURE_O0}"
LD_LIBRARY_PATH="${ON_SO_DIR}:${SDK_DIR}/runtime/lib/linux_x86_64_cjnative:${SDK_DIR}/third_party/llvm/lib" \
    CANGJIE_HOME="${SDK_DIR}" \
    "${SDK_DIR}/bin/cjc" -O2 --import-path "${ON_MOD_DIR}" -L "${ON_SO_DIR}" \
    --save-temps="${WORK_DIR}/o2_temps" "${PURE_SRC}" -o "${PURE_O2}"

O0_ASM="${WORK_DIR}/o0_temps/pure_cjabi_caller.s"
O2_ASM="${WORK_DIR}/o2_temps/pure_cjabi_caller.s"
o0_dyn_rtobj=$(nm -D -u "${PURE_O0}" | grep -c '_CN6rt_obj' || true)
o0_bad_stubs=$(awk '/^_CN7default14probeClassPredHPu:/,/^	\.size/' "${O0_ASM}" | grep -cE 'CJ_MCC_C2NStub|CalleeSaved|CJ_MCC_IsClass' || true)
o2_bad_stubs=$(awk '/^_CN7default14probeClassPredHPu:/,/^	\.size/' "${O2_ASM}" | grep -cE 'CJ_MCC_C2NStub|CalleeSaved|CJ_MCC_IsClass|callq' || true)
echo "  pure_cjabi_o0 dynamic _CN6rt_obj imports=${o0_dyn_rtobj} | o0 probeClassPred bad_stubs=${o0_bad_stubs} | o2 probeClassPred bad_stubs_or_calls=${o2_bad_stubs}"
test "${o0_dyn_rtobj}" -ge 14
test "${o0_bad_stubs}" -eq 0
test "${o2_bad_stubs}" -eq 0
echo "  --- -O0 probeClassPred (direct pure-Cangjie call to _CN6rt_obj12rtObjIsClassHPu) ---"
awk '/^_CN7default14probeClassPredHPu:/,/^	\.size/' "${O0_ASM}"
echo "  --- -O2 probeSuperInfo (@Frozen inline from rt_obj.cjo, 0 calls) ---"
awk '/^_CN7default14probeSuperInfoHPu:/,/^	\.size/' "${O2_ASM}"

for bin in "${PURE_O0}" "${PURE_O2}"; do
    LD_DEBUG=libs LD_LIBRARY_PATH="${ON_SO_DIR}:${SDK_DIR}/runtime/lib/linux_x86_64_cjnative" \
        "${bin}" >"${WORK_DIR}/$(basename "${bin}").out" 2>"${WORK_DIR}/$(basename "${bin}").ld"
    grep -q "calling init: ${ON_SO}" "${WORK_DIR}/$(basename "${bin}").ld"
    grep -q "PURE_CJABI_CALLER_14_OF_14: OK" "${WORK_DIR}/$(basename "${bin}").out"
    echo "  live $(basename "${bin}"): rc=0 $(cat "${WORK_DIR}/$(basename "${bin}").out")"
done

echo "=== [3] Live E2E native execution (cjc self-host + 6-part E2E suite, N=3 A/B) ==="
E2E_SRC="${SCRIPT_DIR}/e2e_suite.cj"
E2E_BIN="${WORK_DIR}/e2e_suite"

LD_DEBUG=libs LD_PRELOAD="${ON_SO}" \
    LD_LIBRARY_PATH="${ON_SO_DIR}:${SDK_DIR}/runtime/lib/linux_x86_64_cjnative:${SDK_DIR}/third_party/llvm/lib" \
    CANGJIE_HOME="${SDK_DIR}" \
    "${SDK_DIR}/bin/cjc" -O2 "${E2E_SRC}" -o "${E2E_BIN}" 2>"${WORK_DIR}/cjc_ld.log"
cjc_loaded=$(grep -m1 "calling init: ${ON_SO}" "${WORK_DIR}/cjc_ld.log" || true)
echo "  cjc compiled e2e_suite rc=0; loaded: ${cjc_loaded}"
test -n "${cjc_loaded}"
sha256sum "${E2E_BIN}" "${PURE_O0}" "${PURE_O2}"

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

echo "=== [4] Surgical Red-to-Green mutation proof on rt_obj/object_header.cj ==="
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

ninja -C "${ON_BUILD}" cjcj-selfhost-objects
python3 - "${ON_BUILD}" <<'PYEOF'
import subprocess, sys
bdir = sys.argv[1]
out = subprocess.check_output(["ninja", "-C", bdir, "-t", "commands", "cangjie-runtime"], text=True)
link_cmd = [l.split("&& cd ")[0] for l in out.splitlines() if "libcangjie-runtime.so" in l and "clang++" in l][0]
subprocess.check_call(link_cmd, shell=True, cwd=bdir)
PYEOF

set +e
LD_LIBRARY_PATH="${ON_SO_DIR}:${SDK_DIR}/runtime/lib/linux_x86_64_cjnative" \
    "${PURE_O0}" >"${WORK_DIR}/r2g_red_pure.out" 2>&1
red_pure_rc=$?
LD_LIBRARY_PATH="${ON_SO_DIR}:${SDK_DIR}/runtime/lib/linux_x86_64_cjnative" \
    "${E2E_BIN}" >"${WORK_DIR}/r2g_red_on.out" 2>&1
red_on_rc=$?
LD_LIBRARY_PATH="${OFF_SO_DIR}:${SDK_DIR}/runtime/lib/linux_x86_64_cjnative" \
    "${E2E_BIN}" >"${WORK_DIR}/r2g_red_off.out" 2>&1
red_off_rc=$?
set -e
echo "  R2G RED: pure_cjabi_o0_rc=${red_pure_rc} ($(head -n 1 "${WORK_DIR}/r2g_red_pure.out")) | e2e_ON_rc=${red_on_rc} | e2e_OFF_rc=${red_off_rc}"
test "${red_pure_rc}" -ne 0
grep -q "FAIL: rtObjIsClass" "${WORK_DIR}/r2g_red_pure.out"
test "${red_on_rc}" -ne 0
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
    "${PURE_O0}" >"${WORK_DIR}/r2g_green_pure.out" 2>&1
LD_LIBRARY_PATH="${ON_SO_DIR}:${SDK_DIR}/runtime/lib/linux_x86_64_cjnative" \
    "${E2E_BIN}" >"${WORK_DIR}/r2g_green_on.out" 2>&1
echo "  R2G GREEN: pure_cjabi_o0_rc=0 ($(cat "${WORK_DIR}/r2g_green_pure.out")) | e2e_ON_rc=0 ($(grep E2E_2_REFLECT "${WORK_DIR}/r2g_green_on.out"))"

echo "=== [5] Publish drop-in SO, archive & pure-Cangjie .cjo modules to ${OUT_DIR} ==="
mkdir -p "${OUT_DIR}/modules"
cp -f "${ON_SO}" "${OUT_DIR}/libcangjie-runtime.so"
cp -f "${ON_A}" "${OUT_DIR}/libcangjie-runtime.a"
cp -f "${ON_CJO}" "${OUT_DIR}/modules/rt_obj.cjo"
sha256sum "${OUT_DIR}/libcangjie-runtime.so" "${OUT_DIR}/libcangjie-runtime.a" "${OUT_DIR}/modules/rt_obj.cjo" | tee "${OUT_DIR}/SHA256SUMS"
uptime
echo "VERIFY_CUTOVER_ALL_PASS"
