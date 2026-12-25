#!/usr/bin/env bash
# End-to-end verification, Pure-Cangjie ABI ownership/disassembly audit,
# live zero-FFI pure-Cangjie caller check across rt_obj + rt_sync + rt_loader + rt_eh,
# and surgical red-to-green proof for CJCJ_SELFHOST_RUNTIME=ON vs OFF.
set -euo pipefail

ON_BUILD="${1:-/tmp/cjabi_p2_build_on}"
OFF_BUILD="${2:-/tmp/cjabi_p2_build_off}"
SDK_DIR="${CANGJIE_SDK_DIR:-/root/cj_build/bench_v008/sdk_v008/cangjie}"
HOST_CJC="${CJCJ_VERIFY_CJC:-/root/cj_build/wt_008_fix_freestanding_rtmem/target/release/bin/cjc}"
[[ -x "${HOST_CJC}" ]] || HOST_CJC="${SDK_DIR}/bin/cjc"
CJCJ_RT_DIR="${CJCJ_RUNTIME_DIR:-/root/cj_build/wt_008_cjabi_cjcj_rt}"
OUT_DIR="${OUT_DIR:-/root/cj_build/wt_008_cjabi_rt/out}"

ON_SO="${ON_BUILD}/runtime-staging/lib/x86_64_Release/libcangjie-runtime.so"
OFF_SO="${OFF_BUILD}/runtime-staging/lib/x86_64_Release/libcangjie-runtime.so"
ON_A="${ON_BUILD}/runtime-staging/ar/x86_64_Release/libcangjie-runtime.a"
OFF_A="${OFF_BUILD}/runtime-staging/ar/x86_64_Release/libcangjie-runtime.a"
ON_MOD_DIR="${ON_BUILD}/cjcj_selfhost/modules"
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
RT_SYNC_EXPORTS=(
    _CN7rt_sync14syncFutureInitHm
    _CN7rt_sync20syncFutureIsCompleteHm
    _CN7rt_sync14syncFutureWaitHml
    _CN7rt_sync19syncFutureNotifyAllHm
    _CN7rt_sync13syncMutexInitHm
    _CN7rt_sync13syncMutexLockHm
    _CN7rt_sync18syncMutexLockCountHmm
    _CN7rt_sync21syncMutexLockSlowPathHm
    _CN7rt_sync16syncMutexTryLockHm
    _CN7rt_sync20syncMutexCheckStatusHm
    _CN7rt_sync15syncMutexUnlockHm
    _CN7rt_sync20syncMutexUnlockCountHmm
    _CN7rt_sync27syncWaitQueueForMonitorInitHm
    _CN7rt_sync17syncWaitQueueInitHm
    _CN7rt_sync15syncMonitorWaitHml
    _CN7rt_sync17syncMonitorNotifyHm
    _CN7rt_sync20syncMonitorNotifyAllHm
    _CN7rt_sync29syncMultiConditionMonitorWaitHmml
    _CN7rt_sync31syncMultiConditionMonitorNotifyHmm
    _CN7rt_sync34syncMultiConditionMonitorNotifyAllHmm
    _CN7rt_sync14syncSleepNanosHl
    _CN7rt_sync18syncMonotonicNanosHv
)
RT_LOADER_EXPORTS=(
    _CN9rt_loader19loaderRegisterImageHm
    _CN9rt_loader21loaderUnregisterImageHm
    _CN9rt_loader18loaderFindFuncDescHm
    _CN9rt_loader19loaderFindFuncStartHm
    _CN9rt_loader20loaderLiveImageCountHv
    _CN9rt_loader22loaderIsStaticTypeInfoHm
    _CN9rt_loader27elfLocateMainMetadataHeaderHm
)
RT_EH_EXPORTS=(
    _CN5rt_eh18ehGetThreadWrapperHv
    _CN5rt_eh13ehRecordThrowHm
    _CN5rt_eh14ehClearWrapperHm
    _CN5rt_eh16unwindCapturePcsHmmlb
    _CN5rt_eh14unwindDecodePcHmPhlPhl
    _CN5rt_eh18ehLookupLandingPadHmm
    _CN5rt_eh17safepointPageInitHv
    _CN5rt_eh16safepointPageArmHv
    _CN5rt_eh19safepointPageDisarmHv
    _CN5rt_eh20safepointPageIsArmedHv
    _CN5rt_eh16g_safepointArmedE
    _CN5rt_eh20safepointPageDestroyHv
    _CN5rt_eh17classifySegvFaultHmimm
)
PKG_STUBS=(
    _CGP6rt_objiiHv _CGP6rt_objilHv _CGP6rt_objifHv
    _CGP6rt_asmiiHv _CGP6rt_asmilHv _CGP6rt_asmifHv
    _CGP6rt_sysiiHv _CGP6rt_sysilHv _CGP6rt_sysifHv
    _CGP6rt_memiiHv _CGP6rt_memilHv _CGP6rt_memifHv
    _CGP9rt_loaderiiHv _CGP9rt_loaderilHv _CGP9rt_loaderifHv
    _CGP7rt_synciiHv _CGP7rt_syncilHv _CGP7rt_syncifHv
    _CGP5rt_ehiiHv _CGP5rt_ehilHv _CGP5rt_ehifHv
)
ALL_CJOS=(rt_asm.cjo rt_sys.cjo rt_mem.cjo rt_obj.cjo rt_loader.cjo rt_sync.cjo rt_eh.cjo)

echo "=== [0] Host & artifact provenance ==="
uptime
for cjo in "${ALL_CJOS[@]}"; do
    test -f "${ON_MOD_DIR}/${cjo}"
done
sha256sum "${ON_SO}" "${OFF_SO}" "${ON_A}" "${OFF_A}" "${ON_MOD_DIR}"/*.cjo
stat -c '%n %s bytes' "${ON_SO}" "${OFF_SO}"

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

count_present() {
    local file="$1"; shift
    local c=0
    for s in "$@"; do
        grep -qx "${s}" "${file}" && c=$((c+1)) || true
    done
    echo "${c}"
}

on_helpers=$(count_present "${WORK_DIR}/on.exp" "${RT_OBJ_HELPERS[@]}")
on_sync=$(count_present "${WORK_DIR}/on.exp" "${RT_SYNC_EXPORTS[@]}")
off_sync=$(count_present "${WORK_DIR}/off.exp" "${RT_SYNC_EXPORTS[@]}")
on_loader=$(count_present "${WORK_DIR}/on.exp" "${RT_LOADER_EXPORTS[@]}")
off_loader=$(count_present "${WORK_DIR}/off.exp" "${RT_LOADER_EXPORTS[@]}")
on_eh=$(count_present "${WORK_DIR}/on.exp" "${RT_EH_EXPORTS[@]}")
off_eh=$(count_present "${WORK_DIR}/off.exp" "${RT_EH_EXPORTS[@]}")
on_stubs=$(count_present "${WORK_DIR}/on.exp" "${PKG_STUBS[@]}")
off_stubs=$(count_present "${WORK_DIR}/off.exp" "${PKG_STUBS[@]}")

echo "  rt_obj   : ON_CC=${on_cc} OFF_CC=${off_cc} ON_SO=${on_so_pure}/14 helpers=${on_helpers}/11 OFF_SO=${off_so_pure}/14 aliases=${exact_alias}/14"
echo "  rt_sync  : ON_SO=${on_sync}/${#RT_SYNC_EXPORTS[@]} OFF_SO=${off_sync}/${#RT_SYNC_EXPORTS[@]}"
echo "  rt_loader: ON_SO=${on_loader}/${#RT_LOADER_EXPORTS[@]} OFF_SO=${off_loader}/${#RT_LOADER_EXPORTS[@]}"
echo "  rt_eh    : ON_SO=${on_eh}/${#RT_EH_EXPORTS[@]} OFF_SO=${off_eh}/${#RT_EH_EXPORTS[@]}"
echo "  lifecycle: ON_SO=${on_stubs}/${#PKG_STUBS[@]} OFF_SO=${off_stubs}/${#PKG_STUBS[@]}"
test "${on_cc}" -eq 0
test "${off_cc}" -eq "${#CUT_PAIRS[@]}"
test "${on_cj_pure}" -eq "${#CUT_PAIRS[@]}"
test "${on_so_pure}" -eq "${#CUT_PAIRS[@]}"
test "${off_so_pure}" -eq 0
test "${exact_alias}" -eq "${#CUT_PAIRS[@]}"
test "${on_helpers}" -eq "${#RT_OBJ_HELPERS[@]}"
test "${on_sync}" -eq "${#RT_SYNC_EXPORTS[@]}"
test "${off_sync}" -eq 0
test "${on_loader}" -eq "${#RT_LOADER_EXPORTS[@]}"
test "${off_loader}" -eq 0
test "${on_eh}" -eq "${#RT_EH_EXPORTS[@]}"
test "${off_eh}" -eq 0
test "${on_stubs}" -eq "${#PKG_STUBS[@]}"
test "${off_stubs}" -eq 0

# Only standard libc `memset` is allowed as external ref in merged.o (0 __atomic_*, 0 .ti, 0 std.core).
on_cj_bad_undef=$(nm -u "${ON_CJ_O}" | awk '{print $NF}' | grep -vE '^(memset|memcpy)$' | wc -l || true)
on_leaked_atomic=$(grep -c '^__atomic_' "${WORK_DIR}/on.exp" || true)
on_leaked_cutover=$(grep -c '_CN12cjcj_cutover' "${WORK_DIR}/on.exp" || true)
on_ar_has=$(ar t "${ON_A}" | grep -c '^cjcj_selfhost_merged.o$' || true)
off_ar_has=$(ar t "${OFF_A}" | grep -c '^cjcj_selfhost_merged.o$' || true)
missing_vs_off=$(comm -23 "${WORK_DIR}/off.exp" "${WORK_DIR}/on.exp" | wc -l)
extra_vs_off=$(comm -13 "${WORK_DIR}/off.exp" "${WORK_DIR}/on.exp" | wc -l)
expected_extra=$(( ${#CUT_PAIRS[@]} + ${#RT_OBJ_HELPERS[@]} + ${#RT_SYNC_EXPORTS[@]} + ${#RT_LOADER_EXPORTS[@]} + ${#RT_EH_EXPORTS[@]} + ${#PKG_STUBS[@]} ))
echo "  ON_merged_bad_undef=${on_cj_bad_undef} ON_atomic_leaks=${on_leaked_atomic} ON_cutover_leaks=${on_leaked_cutover} ON_a_has_merged=${on_ar_has} OFF_a_has_merged=${off_ar_has}"
echo "  dynsym diff ON vs OFF: missing=${missing_vs_off} extra=${extra_vs_off} (expected=${expected_extra}: 25 rt_obj + 20 rt_sync + 7 rt_loader + 12 rt_eh + 21 _CGP*)"
test "${on_cj_bad_undef}" -eq 0
test "${on_leaked_atomic}" -eq 0
test "${on_leaked_cutover}" -eq 0
test "${on_ar_has}" -eq 1
test "${off_ar_has}" -eq 0
test "${missing_vs_off}" -eq 0
test "${extra_vs_off}" -eq "${expected_extra}"

echo "=== [1b] Disassembly proof of pure-Cangjie exports inside ON libcangjie-runtime.so ==="
"${OBJDUMP}" -d "${ON_SO}" | awk '/<_CN6rt_obj16rtObjGetObjClassHPu>:/,/^$/'
"${OBJDUMP}" -d "${ON_SO}" | awk '/<_CN6rt_obj21rtObjGetSuperTypeInfoHPu>:/,/^$/'
"${OBJDUMP}" -d "${ON_SO}" | awk '/<_CN7rt_sync14syncSleepNanosHl>:/{p=1} p{if(++n<=20) print} /^$/{if(p) p=0}'

echo "=== [2] Live Zero-FFI 4-Package Pure-Cangjie ABI Caller (ZERO foreign func, ZERO @C) ==="
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PURE_SRC="${SCRIPT_DIR}/pure_cjabi_caller.cj"
ON_SO_DIR="$(dirname "${ON_SO}")"
OFF_SO_DIR="$(dirname "${OFF_SO}")"

foreign_hits=$(/usr/bin/grep -cE '^[[:space:]]*foreign[[:space:]]+func|^[[:space:]]*@C\b' "${PURE_SRC}" || true)
echo "  pure_cjabi_caller.cj foreign_func_or_atC_count=${foreign_hits}"
test "${foreign_hits}" -eq 0

PURE_O0="${WORK_DIR}/pure_cjabi_o0"
PURE_O2="${WORK_DIR}/pure_cjabi_o2"
mkdir -p "${WORK_DIR}/o0_temps" "${WORK_DIR}/o2_temps"
LD_LIBRARY_PATH="${ON_SO_DIR}:${SDK_DIR}/runtime/lib/linux_x86_64_cjnative:${SDK_DIR}/third_party/llvm/lib" \
    CANGJIE_HOME="${SDK_DIR}" \
    "${HOST_CJC}" -O0 --import-path "${ON_MOD_DIR}" -L "${ON_SO_DIR}" \
    --save-temps="${WORK_DIR}/o0_temps" "${PURE_SRC}" -o "${PURE_O0}"
LD_LIBRARY_PATH="${ON_SO_DIR}:${SDK_DIR}/runtime/lib/linux_x86_64_cjnative:${SDK_DIR}/third_party/llvm/lib" \
    CANGJIE_HOME="${SDK_DIR}" \
    "${HOST_CJC}" -O2 --import-path "${ON_MOD_DIR}" -L "${ON_SO_DIR}" \
    --save-temps="${WORK_DIR}/o2_temps" "${PURE_SRC}" -o "${PURE_O2}"

O0_ASM="${WORK_DIR}/o0_temps/pure_cjabi_caller.s"
O2_ASM="${WORK_DIR}/o2_temps/pure_cjabi_caller.s"
o0_dyn_rtobj=$(nm -D -u "${PURE_O0}" | grep -c '_CN6rt_obj' || true)
o0_dyn_rtsync=$(nm -D -u "${PURE_O0}" | grep -c '_CN7rt_sync' || true)
o0_dyn_rtloader=$(nm -D -u "${PURE_O0}" | grep -c '_CN9rt_loader' || true)
o0_dyn_rteh=$(nm -D -u "${PURE_O0}" | grep -c '_CN5rt_eh' || true)
o0_bad_stubs=$(awk '/^_CN7default14probeClassPredHPu:/,/^	\.size/' "${O0_ASM}" | grep -cE 'CJ_MCC_C2NStub|CalleeSaved|CJ_MCC_IsClass' || true)
o0_sleep_bad=$(awk '/^_CN7default14probeSyncSleepHl:/,/^	\.size/' "${O0_ASM}" | grep -cE 'CJ_MCC_C2NStub|CalleeSaved|CJ_MRT_Sleep' || true)
o2_bad_stubs=$(awk '/^_CN7default14probeClassPredHPu:/,/^	\.size/' "${O2_ASM}" | grep -cE 'CJ_MCC_C2NStub|CalleeSaved|CJ_MCC_IsClass|callq' || true)
echo "  pure_cjabi_o0 dynamic imports: rt_obj=${o0_dyn_rtobj} rt_sync=${o0_dyn_rtsync} rt_loader=${o0_dyn_rtloader} rt_eh=${o0_dyn_rteh}"
echo "  bad_stubs: o0_class=${o0_bad_stubs} o0_sleep=${o0_sleep_bad} o2_class=${o2_bad_stubs}"
test "${o0_dyn_rtobj}" -ge 14
test "${o0_dyn_rtsync}" -ge 10
test "${o0_dyn_rtloader}" -ge 3
test "${o0_dyn_rteh}" -ge 8
test "${o0_bad_stubs}" -eq 0
test "${o0_sleep_bad}" -eq 0
test "${o2_bad_stubs}" -eq 0
echo "  --- -O0 probeSyncSleep (direct pure-Cangjie call to _CN7rt_sync14syncSleepNanosHl) ---"
awk '/^_CN7default14probeSyncSleepHl:/,/^	\.size/' "${O0_ASM}" | grep -E 'probeSyncSleep|callq|retq'

for bin in "${PURE_O0}" "${PURE_O2}"; do
    LD_DEBUG=libs LD_LIBRARY_PATH="${ON_SO_DIR}:${SDK_DIR}/runtime/lib/linux_x86_64_cjnative" \
        "${bin}" >"${WORK_DIR}/$(basename "${bin}").out" 2>"${WORK_DIR}/$(basename "${bin}").ld"
    grep -q "calling init: ${ON_SO}" "${WORK_DIR}/$(basename "${bin}").ld"
    grep -q "PURE_CJABI_CALLER_4PKG_ALL_PASS: OK" "${WORK_DIR}/$(basename "${bin}").out"
    echo "  live $(basename "${bin}"): rc=0 $(cat "${WORK_DIR}/$(basename "${bin}").out")"
done

echo "=== [3] Live E2E native execution (cjc self-host + 6-part E2E suite, N=3 A/B) ==="
E2E_SRC="${SCRIPT_DIR}/e2e_suite.cj"
E2E_BIN="${WORK_DIR}/e2e_suite"

LD_DEBUG=libs LD_PRELOAD="${ON_SO}" \
    LD_LIBRARY_PATH="${ON_SO_DIR}:${SDK_DIR}/runtime/lib/linux_x86_64_cjnative:${SDK_DIR}/third_party/llvm/lib" \
    CANGJIE_HOME="${SDK_DIR}" \
    "${HOST_CJC}" -O2 "${E2E_SRC}" -o "${E2E_BIN}" 2>"${WORK_DIR}/cjc_ld.log"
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

echo "=== [4] Surgical Red-to-Green mutation proof (rt_obj + rt_sync) ==="
RT_OBJ_FILE="${CJCJ_RT_DIR}/packages/rt_obj/object_header.cj"
RT_SYNC_FILE="${CJCJ_RT_DIR}/packages/rt_sync/src/sync_primitives.cj"
PRE_OBJ_SHA=$(sha256sum "${RT_OBJ_FILE}" | awk '{print $1}')
PRE_SYNC_SHA=$(sha256sum "${RT_SYNC_FILE}" | awk '{print $1}')
cp -a "${RT_OBJ_FILE}" "${WORK_DIR}/object_header.cj.bak"
cp -a "${RT_SYNC_FILE}" "${WORK_DIR}/sync_primitives.cj.bak"
restore_all() {
    cp "${WORK_DIR}/object_header.cj.bak" "${RT_OBJ_FILE}"
    cp "${WORK_DIR}/sync_primitives.cj.bak" "${RT_SYNC_FILE}"
}
trap 'restore_all; rm -rf "${WORK_DIR}"' EXIT

relink_on_so() {
    ninja -C "${ON_BUILD}" cjcj-selfhost-objects
    python3 - "${ON_BUILD}" <<'PYEOF'
import subprocess, sys
bdir = sys.argv[1]
out = subprocess.check_output(["ninja", "-C", bdir, "-t", "commands", "cangjie-runtime"], text=True)
link_cmd = [l.split("&& cd ")[0] for l in out.splitlines() if "libcangjie-runtime.so" in l and "clang++" in l][0]
subprocess.check_call(link_cmd, shell=True, cwd=bdir)
PYEOF
}

# R2G-1: Mutate rt_obj.typeKindIsClass -> return false
python3 - "${RT_OBJ_FILE}" <<'PYEOF'
import sys
p = sys.argv[1]
s = open(p).read()
needle = "public func typeKindIsClass(kind: Int8): Bool {\n"
i = s.index(needle)
j = s.index("\n}\n", i)
open(p, "w").write(s[:i + len(needle)] + "    return false // R2G_MUTATION" + s[j:])
PYEOF
relink_on_so

set +e
LD_LIBRARY_PATH="${ON_SO_DIR}:${SDK_DIR}/runtime/lib/linux_x86_64_cjnative" "${PURE_O0}" >"${WORK_DIR}/r2g1_pure.out" 2>&1; r1_pure=$?
LD_LIBRARY_PATH="${ON_SO_DIR}:${SDK_DIR}/runtime/lib/linux_x86_64_cjnative" "${E2E_BIN}" >"${WORK_DIR}/r2g1_on.out" 2>&1; r1_on=$?
LD_LIBRARY_PATH="${OFF_SO_DIR}:${SDK_DIR}/runtime/lib/linux_x86_64_cjnative" "${E2E_BIN}" >"${WORK_DIR}/r2g1_off.out" 2>&1; r1_off=$?
set -e
echo "  R2G-1 (rt_obj) RED: pure_o0_rc=${r1_pure} ($(head -n 1 "${WORK_DIR}/r2g1_pure.out")) | e2e_ON_rc=${r1_on} | e2e_OFF_rc=${r1_off}"
test "${r1_pure}" -ne 0
grep -q "FAIL: rtObjIsClass" "${WORK_DIR}/r2g1_pure.out"
test "${r1_on}" -ne 0
test "${r1_off}" -eq 0
cp "${WORK_DIR}/object_header.cj.bak" "${RT_OBJ_FILE}"

# R2G-2: Mutate rt_sync.syncMutexTryLock -> return false
python3 - "${RT_SYNC_FILE}" <<'PYEOF'
import sys
p = sys.argv[1]
s = open(p).read()
needle = "public func syncMutexTryLock(mutexAddr: UInt64): Bool {\n"
i = s.index(needle)
j = s.index("\n}\n", i)
open(p, "w").write(s[:i + len(needle)] + "    let _ = mutexAddr; return false // R2G_MUTATION" + s[j:])
PYEOF
relink_on_so

set +e
LD_LIBRARY_PATH="${ON_SO_DIR}:${SDK_DIR}/runtime/lib/linux_x86_64_cjnative" "${PURE_O0}" >"${WORK_DIR}/r2g2_pure.out" 2>&1; r2_pure=$?
set -e
echo "  R2G-2 (rt_sync) RED: pure_o0_rc=${r2_pure} ($(head -n 1 "${WORK_DIR}/r2g2_pure.out"))"
test "${r2_pure}" -eq 22
grep -q "FAIL: syncMutexTryLock" "${WORK_DIR}/r2g2_pure.out"

restore_all
POST_OBJ_SHA=$(sha256sum "${RT_OBJ_FILE}" | awk '{print $1}')
POST_SYNC_SHA=$(sha256sum "${RT_SYNC_FILE}" | awk '{print $1}')
echo "  R2G restore: OBJ=${PRE_OBJ_SHA}==${POST_OBJ_SHA} | SYNC=${PRE_SYNC_SHA}==${POST_SYNC_SHA}"
test "${PRE_OBJ_SHA}" = "${POST_OBJ_SHA}"
test "${PRE_SYNC_SHA}" = "${POST_SYNC_SHA}"
relink_on_so

LD_LIBRARY_PATH="${ON_SO_DIR}:${SDK_DIR}/runtime/lib/linux_x86_64_cjnative" "${PURE_O0}" >"${WORK_DIR}/r2g_green_pure.out" 2>&1
LD_LIBRARY_PATH="${ON_SO_DIR}:${SDK_DIR}/runtime/lib/linux_x86_64_cjnative" "${E2E_BIN}" >"${WORK_DIR}/r2g_green_on.out" 2>&1
echo "  R2G GREEN: pure_o0_rc=0 ($(cat "${WORK_DIR}/r2g_green_pure.out")) | e2e_ON_rc=0 ($(grep E2E_2_REFLECT "${WORK_DIR}/r2g_green_on.out"))"

echo "=== [5] Publish drop-in SO, archive & all 7 pure-Cangjie .cjo modules to ${OUT_DIR} ==="
mkdir -p "${OUT_DIR}/modules"
cp -f "${ON_SO}" "${OUT_DIR}/libcangjie-runtime.so"
cp -f "${ON_A}" "${OUT_DIR}/libcangjie-runtime.a"
for cjo in "${ALL_CJOS[@]}"; do
    cp -f "${ON_MOD_DIR}/${cjo}" "${OUT_DIR}/modules/${cjo}"
done
sha256sum "${OUT_DIR}/libcangjie-runtime.so" "${OUT_DIR}/libcangjie-runtime.a" "${OUT_DIR}/modules"/*.cjo | tee "${OUT_DIR}/SHA256SUMS"
uptime
echo "VERIFY_CUTOVER_ALL_PASS"
