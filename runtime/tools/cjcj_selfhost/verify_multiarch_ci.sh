#!/usr/bin/env bash
# Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
# This source file is part of the Cangjie project, licensed under Apache-2.0
# with Runtime Library Exception.
#
# Multi-architecture (`aarch64` + `x86_64`) and 5-CI-target (`linux-x64`,
# `linux-arm64`, `darwin-arm64`, `darwin-x64`, `windows-x64`) verification
# suite for `CjcjSelfhost.cmake` and `cjcj_abi_bridge.S`:
#   [1] AArch64 & x86_64 multi-assembler syntax, `#error` guard, 4-byte `ret`
#       vs 1-byte `retq` `_CGP*` stub audit, and ARMv8.0-A `ldar`/`stlr` check.
#   [2] 12-arm CMake CI configure & fail-closed matrix across all 5 CI targets
#       + OHOS/Android + missing/stale `cjcj-runtime` + missing `cjc` + R2G.
#   [3] Full Linux AArch64 7-package CMake + Ninja build (`cjcj_selfhost_merged.o`
#       + shared `ELF64 AArch64` SO + 7 `.cjo` modules), 88-symbol + 28-alias
#       parity audit, `0` bad undefs, `0` `__atomic_*` leaks, and live `N=3`
#       `qemu-aarch64` execution of zero-FFI `-O0` & `-O2` pure-Cangjie callers.
#   [4] Dual surgical Red-to-Green mutation proof on Linux AArch64 (`rt_obj` +
#       `rt_sync`) without recompiling the pure-Cangjie AArch64 caller.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
RUNTIME_DIR="$(cd "${SCRIPT_DIR}/../.." && pwd)"
SELFHOST_CMAKE="${RUNTIME_DIR}/src/CjcjSelfhost/CjcjSelfhost.cmake"
BRIDGE_S="${RUNTIME_DIR}/src/CjcjSelfhost/cjcj_abi_bridge.S"

SDK_DIR="${CANGJIE_SDK_DIR:-/root/cj_build/bench_v008/sdk_v008/cangjie}"
HOST_CJC="${CJCJ_VERIFY_CJC:-/root/cj_build/wt_008_fix_freestanding_rtmem/target/release/bin/cjc}"
[[ -x "${HOST_CJC}" ]] || HOST_CJC="${SDK_DIR}/bin/cjc"
CJCJ_RT_SRC="${CJCJ_RUNTIME_DIR:-/root/cj_build/wt_008_cjabi_cjcj_rt}"
if [[ ! -f "${CJCJ_RT_SRC}/packages/rt_obj/object_header.cj" ]]; then
    CJCJ_RT_SRC="$(cd "${RUNTIME_DIR}/../../cjcj-runtime" && pwd)"
fi

CLANG="${CLANG:-clang}"
A64_GCC="${A64_GCC:-aarch64-linux-gnu-gcc}"
READELF="${SDK_DIR}/third_party/llvm/bin/llvm-readelf"
[[ -x "${READELF}" ]] || READELF="llvm-readelf"
NM="${SDK_DIR}/third_party/llvm/bin/llvm-nm"
[[ -x "${NM}" ]] || NM="llvm-nm"
OBJDUMP="${SDK_DIR}/third_party/llvm/bin/llvm-objdump"
[[ -x "${OBJDUMP}" ]] || OBJDUMP="aarch64-linux-gnu-objdump"
QEMU_A64="${QEMU_A64:-qemu-aarch64}"
A64_SYSROOT="${A64_SYSROOT:-/usr/aarch64-linux-gnu}"

WORK_DIR="$(mktemp -d /tmp/cjabi_multiarch_ci.XXXXXX)"
CJCJ_RT_DIR="${WORK_DIR}/cjcj_rt_sandbox"
mkdir -p "${CJCJ_RT_DIR}"
cp -a "${CJCJ_RT_SRC}/packages" "${CJCJ_RT_DIR}/packages"
RT_OBJ_FILE="${CJCJ_RT_DIR}/packages/rt_obj/object_header.cj"
RT_SYNC_FILE="${CJCJ_RT_DIR}/packages/rt_sync/src/sync_primitives.cj"
cp -a "${RT_OBJ_FILE}" "${WORK_DIR}/object_header.cj.bak"
cp -a "${RT_SYNC_FILE}" "${WORK_DIR}/sync_primitives.cj.bak"
cp -a "${SELFHOST_CMAKE}" "${WORK_DIR}/CjcjSelfhost.cmake.bak"
cleanup_and_restore() {
    cp "${WORK_DIR}/CjcjSelfhost.cmake.bak" "${SELFHOST_CMAKE}" 2>/dev/null || true
    rm -rf "${WORK_DIR}"
}
trap cleanup_and_restore EXIT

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

echo "=== [0] Host & input provenance ==="
uptime
sha256sum "${SELFHOST_CMAKE}" "${BRIDGE_S}" "${CJCJ_RT_DIR}/packages/rt_asm/src/aarch64.S" "${CJCJ_RT_DIR}/packages/rt_asm/src/x86_64.S"

echo "=== [1] Multi-assembler syntax, #error guard & stub size/encoding audit ==="
ASM_DIR="${WORK_DIR}/asm_audit"
mkdir -p "${ASM_DIR}"

"${CLANG}" --target=aarch64-linux-gnu -Wall -Werror -c "${BRIDGE_S}" -o "${ASM_DIR}/bridge_clang_a64.o"
"${CLANG}" --target=aarch64-linux-gnu -Wall -Werror -c "${CJCJ_RT_DIR}/packages/rt_asm/src/aarch64.S" -o "${ASM_DIR}/rt_asm_clang_a64.o"
"${CLANG}" --target=x86_64-linux-gnu -Wall -Werror -c "${BRIDGE_S}" -o "${ASM_DIR}/bridge_clang_x64.o"
"${CLANG}" --target=x86_64-linux-gnu -Wall -Werror -c "${CJCJ_RT_DIR}/packages/rt_asm/src/x86_64.S" -o "${ASM_DIR}/rt_asm_clang_x64.o"
if command -v "${A64_GCC}" >/dev/null 2>&1; then
    "${A64_GCC}" -Wall -Werror -c "${BRIDGE_S}" -o "${ASM_DIR}/bridge_gcc_a64.o"
    "${A64_GCC}" -Wall -Werror -c "${CJCJ_RT_DIR}/packages/rt_asm/src/aarch64.S" -o "${ASM_DIR}/rt_asm_gcc_a64.o"
fi

set +e
"${CLANG}" --target=riscv64-linux-gnu -c "${BRIDGE_S}" -o "${ASM_DIR}/bridge_bad.o" 2>"${ASM_DIR}/bridge_bad.err"
bad_arch_rc=$?
set -e
test "${bad_arch_rc}" -ne 0
/usr/bin/grep -q "cjcj_abi_bridge.S supports only x86_64 and aarch64 ELF targets" "${ASM_DIR}/bridge_bad.err"

a64_4b_stubs=$("${READELF}" -s -W "${ASM_DIR}/bridge_clang_a64.o" | awk '$4=="FUNC" && $8 ~ /^_CGP/ && $3==4 {c++} END{print c+0}')
x64_1b_stubs=$("${READELF}" -s -W "${ASM_DIR}/bridge_clang_x64.o" | awk '$4=="FUNC" && $8 ~ /^_CGP/ && $3==1 {c++} END{print c+0}')
a64_ret_insns=$("${OBJDUMP}" -d "${ASM_DIR}/bridge_clang_a64.o" | /usr/bin/grep -cE 'd65f03c0[[:space:]]+ret' || true)
a64_ldar_insns=$("${OBJDUMP}" -d "${ASM_DIR}/bridge_clang_a64.o" | /usr/bin/grep -cE '\bldarh?\b' || true)
a64_stlr_insns=$("${OBJDUMP}" -d "${ASM_DIR}/bridge_clang_a64.o" | /usr/bin/grep -cE '\bstlrh?\b' || true)
echo "  bridge_a64: 4B_stubs=${a64_4b_stubs}/21 ret_encodings=${a64_ret_insns} ldar=${a64_ldar_insns} stlr=${a64_stlr_insns}"
echo "  bridge_x64: 1B_stubs=${x64_1b_stubs}/21 | unsupported_arch_rc=${bad_arch_rc}"
test "${a64_4b_stubs}" -eq 21
test "${x64_1b_stubs}" -eq 21
test "${a64_ret_insns}" -ge 21
test "${a64_ldar_insns}" -eq 3
test "${a64_stlr_insns}" -eq 3

echo "=== [2] 12-Arm CMake CI Configure & Fail-Closed Matrix (All 5 CI Platforms + Missing/Stale Dir) ==="
MAT_SRC="${WORK_DIR}/matrix_proj"
mkdir -p "${MAT_SRC}"
cat > "${MAT_SRC}/CMakeLists.txt" <<EOF
cmake_minimum_required(VERSION 3.19)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
set(CMAKE_C_COMPILER_WORKS 1)
project(CjcjSelfhostMatrix C ASM)
if (DEFINED SIM_HOST_SYSTEM_NAME)
    set(CMAKE_HOST_SYSTEM_NAME "\${SIM_HOST_SYSTEM_NAME}")
endif()
if (DEFINED SIM_HOST_PROCESSOR)
    set(CMAKE_HOST_SYSTEM_PROCESSOR "\${SIM_HOST_PROCESSOR}")
endif()
if (DEFINED SIM_SYSTEM_NAME)
    set(CMAKE_SYSTEM_NAME "\${SIM_SYSTEM_NAME}")
endif()
if (DEFINED SIM_PROCESSOR)
    set(CMAKE_SYSTEM_PROCESSOR "\${SIM_PROCESSOR}")
endif()
if (DEFINED SIM_CROSSCOMPILING)
    set(CMAKE_CROSSCOMPILING "\${SIM_CROSSCOMPILING}")
endif()
include("${SELFHOST_CMAKE}")
message(STATUS "MATRIX_RESULT: CJCJ_SELFHOST_RUNTIME=\${CJCJ_SELFHOST_RUNTIME} EXT=\${CJCJ_SELFHOST_EXTENDED_ACTIVE} ARCH=\${CJCJ_SELFHOST_TARGET_ARCH_RESOLVED}")
EOF

STALE_RT="${WORK_DIR}/stale_cjcj_rt"
mkdir -p "${STALE_RT}/packages/rt_obj"
printf "package rt_obj\npublic func legacyOnly(): Int64 { return 0 }\n" > "${STALE_RT}/packages/rt_obj/object_header.cj"
FAKE_OLD_CJC="${WORK_DIR}/fake_old_cjc"
printf "#!/usr/bin/env bash\necho 'Usage: cjc [options] file.cj'\nexit 0\n" > "${FAKE_OLD_CJC}"
chmod +x "${FAKE_OLD_CJC}"
EMPTY_PATH_DIR="${WORK_DIR}/empty_bin"
mkdir -p "${EMPTY_PATH_DIR}"

run_matrix_arm() {
    local arm_id="$1"; local expect_rc="$2"; local expect_pat="$3"; shift 3
    local bdir="${WORK_DIR}/mat_${arm_id}"
    local log="${WORK_DIR}/mat_${arm_id}.log"
    set +e
    env -u CJCJ_SELFHOST_RUNTIME -u CJCJ_RUNTIME_DIR -u CJCJ_SELFHOST_CJC \
        -u CJCJ_SELFHOST_CANGJIE_HOME -u CJCJ_SELFHOST_CJC_LIBRARY_PATH -u CANGJIE_HOME \
        cmake -G Ninja -S "${MAT_SRC}" -B "${bdir}" "$@" >"${log}" 2>&1
    local rc=$?
    set -e
    if [[ "${expect_rc}" == "0" ]]; then
        if [[ "${rc}" -ne 0 ]]; then
            echo "  FAIL [${arm_id}]: expected rc=0, got rc=${rc}"; cat "${log}"; exit 1
        fi
    else
        if [[ "${rc}" -eq 0 ]]; then
            echo "  FAIL [${arm_id}]: expected non-zero fail-closed rc, got rc=0"; cat "${log}"; exit 1
        fi
    fi
    local flat_log="${WORK_DIR}/mat_${arm_id}.flat"
    tr '\n' ' ' < "${log}" | tr -s ' ' > "${flat_log}"
    if ! /usr/bin/grep -qE "${expect_pat}" "${flat_log}"; then
        echo "  FAIL [${arm_id}]: missing expected diagnostic '${expect_pat}'"; cat "${log}"; exit 1
    fi
    echo "  PASS [${arm_id}] (rc=${rc}): matched '${expect_pat}'"
}

# M1-M4: Non-Linux CI platforms default cleanly to OFF without breaking configure
run_matrix_arm "M1_darwin_arm64_default" 0 "MATRIX_RESULT: CJCJ_SELFHOST_RUNTIME=OFF" \
    -DSIM_SYSTEM_NAME=Darwin -DSIM_PROCESSOR=arm64 -DMACOS_FLAG=1
run_matrix_arm "M2_darwin_x64_default" 0 "MATRIX_RESULT: CJCJ_SELFHOST_RUNTIME=OFF" \
    -DSIM_SYSTEM_NAME=Darwin -DSIM_PROCESSOR=x86_64 -DMACOS_FLAG=1
run_matrix_arm "M3_windows_x64_default" 0 "MATRIX_RESULT: CJCJ_SELFHOST_RUNTIME=OFF" \
    -DSIM_SYSTEM_NAME=Windows -DSIM_PROCESSOR=x86_64 -DWINDOWS_FLAG=1
run_matrix_arm "M4_ohos_android_arm64_default" 0 "MATRIX_RESULT: CJCJ_SELFHOST_RUNTIME=OFF" \
    -DSIM_SYSTEM_NAME=Linux -DSIM_PROCESSOR=aarch64 -DOHOS_FLAG=1

# M5-M7: GitHub Actions Stage-0 Linux builds without cjcj-runtime or --freestanding cjc default gracefully to OFF
run_matrix_arm "M5_linux_x64_ci_missing_rt_dir" 0 "CJCJ_SELFHOST_RUNTIME=OFF \\(auto: cjcj-runtime checkout not found" \
    -DSIM_SYSTEM_NAME=Linux -DSIM_PROCESSOR=x86_64 -DSIM_CROSSCOMPILING=OFF \
    -DCJCJ_RUNTIME_DIR="${WORK_DIR}/nonexistent_cjcj_runtime" -DCJCJ_SELFHOST_CJC="${HOST_CJC}" -DCJCJ_SELFHOST_CANGJIE_HOME="${SDK_DIR}"
run_matrix_arm "M6_linux_arm64_ci_missing_rt_dir" 0 "CJCJ_SELFHOST_RUNTIME=OFF \\(auto: cjcj-runtime checkout not found" \
    -DSIM_HOST_PROCESSOR=aarch64 -DSIM_SYSTEM_NAME=Linux -DSIM_PROCESSOR=aarch64 -DSIM_CROSSCOMPILING=OFF \
    -DCJCJ_RUNTIME_DIR="${WORK_DIR}/nonexistent_cjcj_runtime" -DCJCJ_SELFHOST_CJC="${HOST_CJC}" -DCJCJ_SELFHOST_CANGJIE_HOME="${SDK_DIR}"
run_matrix_arm "M7_linux_x64_ci_old_cjc_default" 0 "CJCJ_SELFHOST_RUNTIME=OFF \\(auto: cjc .* lacks --freestanding" \
    -DSIM_SYSTEM_NAME=Linux -DSIM_PROCESSOR=x86_64 -DSIM_CROSSCOMPILING=OFF \
    -DCJCJ_RUNTIME_DIR="${CJCJ_RT_DIR}" -DCJCJ_SELFHOST_CJC="${FAKE_OLD_CJC}"

# M8a-M8b: Native Linux x86_64 & Linux aarch64 auto-enable ON when --freestanding cjc + cjcj-runtime are present
HOST_LD_PATH="${SDK_DIR}/runtime/lib/linux_x86_64_cjnative:${SDK_DIR}/third_party/llvm/lib"
run_matrix_arm "M8a_linux_x64_auto_on" 0 "MATRIX_RESULT: CJCJ_SELFHOST_RUNTIME=ON EXT=ON ARCH=x86_64" \
    -DSIM_HOST_PROCESSOR=x86_64 -DSIM_SYSTEM_NAME=Linux -DSIM_PROCESSOR=x86_64 -DSIM_CROSSCOMPILING=OFF \
    -DCJCJ_RUNTIME_DIR="${CJCJ_RT_DIR}" -DCJCJ_SELFHOST_CJC="${HOST_CJC}" \
    -DCJCJ_SELFHOST_CANGJIE_HOME="${SDK_DIR}" -DCJCJ_SELFHOST_CJC_LIBRARY_PATH="${HOST_LD_PATH}"
run_matrix_arm "M8b_linux_arm64_auto_on" 0 "MATRIX_RESULT: CJCJ_SELFHOST_RUNTIME=ON EXT=ON ARCH=aarch64" \
    -DSIM_HOST_PROCESSOR=aarch64 -DSIM_SYSTEM_NAME=Linux -DSIM_PROCESSOR=aarch64 -DSIM_CROSSCOMPILING=OFF \
    -DCJCJ_SELFHOST_LD="$(command -v aarch64-linux-gnu-ld || command -v ld.lld)" \
    -DCJCJ_SELFHOST_OBJCOPY="$(command -v aarch64-linux-gnu-objcopy || command -v llvm-objcopy)" \
    -DCJCJ_RUNTIME_DIR="${CJCJ_RT_DIR}" -DCJCJ_SELFHOST_CJC="${HOST_CJC}" \
    -DCJCJ_SELFHOST_CANGJIE_HOME="${SDK_DIR}" -DCJCJ_SELFHOST_CJC_LIBRARY_PATH="${HOST_LD_PATH}"

# M9-M12: Explicit -DCJCJ_SELFHOST_RUNTIME=ON strictly fails closed on invalid platform / missing dir / stale dir / old cjc
run_matrix_arm "M9_explicit_on_darwin_failclosed" 1 "CJCJ_SELFHOST_RUNTIME=ON requires a Linux x86_64 or aarch64 ELF target" \
    -DCJCJ_SELFHOST_RUNTIME=ON -DSIM_SYSTEM_NAME=Darwin -DSIM_PROCESSOR=arm64 -DMACOS_FLAG=1
run_matrix_arm "M10_explicit_on_windows_failclosed" 1 "CJCJ_SELFHOST_RUNTIME=ON requires a Linux x86_64 or aarch64 ELF target" \
    -DCJCJ_SELFHOST_RUNTIME=ON -DSIM_SYSTEM_NAME=Windows -DSIM_PROCESSOR=x86_64 -DWINDOWS_FLAG=1
run_matrix_arm "M11_explicit_on_missing_dir_failclosed" 1 "has no packages/rt_obj/object_header.cj" \
    -DCJCJ_SELFHOST_RUNTIME=ON -DSIM_SYSTEM_NAME=Linux -DSIM_PROCESSOR=aarch64 \
    -DCJCJ_RUNTIME_DIR="${WORK_DIR}/nonexistent_cjcj_runtime" -DCJCJ_SELFHOST_CJC="${HOST_CJC}" \
    -DCJCJ_SELFHOST_CANGJIE_HOME="${SDK_DIR}" -DCJCJ_SELFHOST_CJC_LIBRARY_PATH="${HOST_LD_PATH}"
run_matrix_arm "M12a_explicit_on_stale_dir_failclosed" 1 "without Pure-Cangjie ABI exports \\(rtObjGetObjClass" \
    -DCJCJ_SELFHOST_RUNTIME=ON -DSIM_SYSTEM_NAME=Linux -DSIM_PROCESSOR=x86_64 \
    -DCJCJ_RUNTIME_DIR="${STALE_RT}" -DCJCJ_SELFHOST_CJC="${HOST_CJC}" \
    -DCJCJ_SELFHOST_CANGJIE_HOME="${SDK_DIR}" -DCJCJ_SELFHOST_CJC_LIBRARY_PATH="${HOST_LD_PATH}"
run_matrix_arm "M12b_explicit_on_old_cjc_failclosed" 1 "does not run or lacks --freestanding" \
    -DCJCJ_SELFHOST_RUNTIME=ON -DSIM_SYSTEM_NAME=Linux -DSIM_PROCESSOR=x86_64 \
    -DCJCJ_RUNTIME_DIR="${CJCJ_RT_DIR}" -DCJCJ_SELFHOST_CJC="${FAKE_OLD_CJC}"

echo "=== [3] Full Linux AArch64 7-Package CMake Build, 88-Symbol Audit & Live qemu-aarch64 Execution ==="
A64_PROJ="${WORK_DIR}/a64_proj"
A64_BUILD="${WORK_DIR}/a64_build"
mkdir -p "${A64_PROJ}"

cat > "${A64_PROJ}/CMakeLists.txt" <<EOF
cmake_minimum_required(VERSION 3.19)
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
set(CMAKE_C_COMPILER "${CLANG}")
set(CMAKE_C_COMPILER_TARGET aarch64-linux-gnu)
set(CMAKE_ASM_COMPILER "${CLANG}")
set(CMAKE_ASM_COMPILER_TARGET aarch64-linux-gnu)
set(CMAKE_C_COMPILER_WORKS 1)
set(CMAKE_ASM_COMPILER_WORKS 1)
project(AArch64CjcjSelfhost C ASM)
include("${SELFHOST_CMAKE}")
add_library(cangjie-selfhost-aarch64 SHARED a64_anchor.c)
target_link_options(cangjie-selfhost-aarch64 PRIVATE
    "-Wl,-z,relro" "-Wl,-z,now" "-Wl,-z,noexecstack"
    "-Wl,--gc-sections" "-Wl,-Bsymbolic" "-Wl,--no-undefined")
cjcj_selfhost_attach(cangjie-selfhost-aarch64)
EOF
cat > "${A64_PROJ}/a64_anchor.c" <<'EOF'
int cjcj_selfhost_aarch64_anchor(void) { return 0; }
EOF

cmake -G Ninja -S "${A64_PROJ}" -B "${A64_BUILD}" \
    -DCJCJ_SELFHOST_RUNTIME=ON \
    -DCJCJ_SELFHOST_CJC="${HOST_CJC}" \
    -DCJCJ_SELFHOST_CANGJIE_HOME="${SDK_DIR}" \
    -DCJCJ_SELFHOST_CJC_LIBRARY_PATH="${HOST_LD_PATH}" \
    -DCJCJ_RUNTIME_DIR="${CJCJ_RT_DIR}"
ninja -C "${A64_BUILD}"

A64_MERGED="${A64_BUILD}/cjcj_selfhost/cjcj_selfhost_merged.o"
A64_MOD_DIR="${A64_BUILD}/cjcj_selfhost/modules"
A64_STAGE_MOD_DIR="${A64_BUILD}/runtime-staging/modules"
A64_SO="${A64_BUILD}/libcangjie-selfhost-aarch64.so"

"${READELF}" -h "${A64_MERGED}" | /usr/bin/grep -E "Machine:[[:space:]]*AArch64" >/dev/null
"${READELF}" -h "${A64_SO}"     | /usr/bin/grep -E "Machine:[[:space:]]*AArch64" >/dev/null
for cjo in "${ALL_CJOS[@]}"; do
    test -s "${A64_MOD_DIR}/${cjo}"
    test -s "${A64_STAGE_MOD_DIR}/${cjo}"
done
sha256sum "${A64_MERGED}" "${A64_SO}" "${A64_MOD_DIR}"/*.cjo

"${NM}" --defined-only -g "${A64_MERGED}" | awk '{print $3}' | sort -u > "${WORK_DIR}/a64_merged.syms"
"${NM}" -D --defined-only "${A64_SO}"     | awk '{sub(/@.*/, "", $3); print $3}' | sort -u > "${WORK_DIR}/a64_so.exp"
"${NM}" -D --defined-only "${A64_SO}"     | awk '{sub(/@.*/, "", $3); print $3, $1}' > "${WORK_DIR}/a64_so.addrs"

count_present() {
    local file="$1"; shift
    local c=0
    for s in "$@"; do
        /usr/bin/grep -qx "${s}" "${file}" && c=$((c+1)) || true
    done
    echo "${c}"
}

a64_pure_obj=0; a64_alias_cj=0; a64_alias_mcc=0
for pair in "${CUT_PAIRS[@]}"; do
    legacy="${pair%%:*}"
    twin="${legacy#CJ_}"
    cj_sym="${pair#*:}"
    /usr/bin/grep -qx "${cj_sym}" "${WORK_DIR}/a64_so.exp" && a64_pure_obj=$((a64_pure_obj+1)) || true
    addr_cj=$(awk -v s="${cj_sym}" '$1==s {print $2; exit}' "${WORK_DIR}/a64_so.addrs")
    addr_lg=$(awk -v s="${legacy}" '$1==s {print $2; exit}' "${WORK_DIR}/a64_so.addrs")
    addr_tw=$(awk -v s="${twin}"   '$1==s {print $2; exit}' "${WORK_DIR}/a64_so.addrs")
    [[ -n "${addr_cj}" && "${addr_cj}" == "${addr_lg}" ]] && a64_alias_cj=$((a64_alias_cj+1)) || true
    [[ -n "${addr_cj}" && "${addr_cj}" == "${addr_tw}" ]] && a64_alias_mcc=$((a64_alias_mcc+1)) || true
done
a64_helpers=$(count_present "${WORK_DIR}/a64_so.exp" "${RT_OBJ_HELPERS[@]}")
a64_sync=$(count_present "${WORK_DIR}/a64_so.exp" "${RT_SYNC_EXPORTS[@]}")
a64_loader=$(count_present "${WORK_DIR}/a64_so.exp" "${RT_LOADER_EXPORTS[@]}")
a64_eh=$(count_present "${WORK_DIR}/a64_so.exp" "${RT_EH_EXPORTS[@]}")
a64_stubs=$(count_present "${WORK_DIR}/a64_so.exp" "${PKG_STUBS[@]}")
a64_bad_undef=$("${NM}" -u "${A64_MERGED}" | awk 'NF>=1 {print $NF}' | /usr/bin/grep -vE '^(memset|memcpy)$' | wc -l || true)
a64_atomic_leaks=$(/usr/bin/grep -c '^__atomic_' "${WORK_DIR}/a64_so.exp" || true)
a64_total_pure=$(( a64_pure_obj + a64_helpers + a64_sync + a64_loader + a64_eh + a64_stubs ))

echo "  AArch64 pure-Cangjie exports: total=${a64_total_pure}/88 (rt_obj=${a64_pure_obj}/14 helpers=${a64_helpers}/11 rt_sync=${a64_sync}/22 rt_loader=${a64_loader}/7 rt_eh=${a64_eh}/13 stubs=${a64_stubs}/21)"
echo "  AArch64 zero-byte aliases: CJ_MCC_*=${a64_alias_cj}/14 MCC_*=${a64_alias_mcc}/14 | bad_undef=${a64_bad_undef} | atomic_leaks=${a64_atomic_leaks}"
test "${a64_total_pure}" -eq 88
test "${a64_alias_cj}" -eq 14
test "${a64_alias_mcc}" -eq 14
test "${a64_bad_undef}" -eq 0
test "${a64_atomic_leaks}" -eq 0

echo "=== [3b] AArch64 Disassembly Proof (rtObjGetObjClass, _CGP6rt_objiiHv 4B ret, syncSleepNanos SYS_nanosleep=101) ==="
aarch64-linux-gnu-objdump -d "${A64_SO}" | awk '/<_CN6rt_obj16rtObjGetObjClassHPu>:/,/^$/'
aarch64-linux-gnu-objdump -d "${A64_SO}" | awk '/<_CGP6rt_objiiHv>:/,/^$/'
aarch64-linux-gnu-objdump -d "${A64_SO}" | awk '/<_CN7rt_sync14syncSleepNanosHl>:/{p=1} p{if(++n<=28) print} /^$/{if(p) p=0}'

echo "=== [3c] Live Zero-FFI AArch64 Pure-Cangjie Caller (-O0 & -O2) under qemu-aarch64 (N=3) ==="
A64_CALLER_CJ="${SCRIPT_DIR}/aarch64_pure_cjabi_caller.cj"
foreign_hits=$(/usr/bin/grep -cE '^[[:space:]]*foreign[[:space:]]+func|^[[:space:]]*@C\b' "${A64_CALLER_CJ}" || true)
echo "  aarch64_pure_cjabi_caller.cj foreign_func_or_atC_count=${foreign_hits}"
test "${foreign_hits}" -eq 0

cat > "${WORK_DIR}/a64_runner.c" <<'EOF'
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

extern int64_t _CN10a64_caller25runPureCjAbiAarch64ChecksHPh(uint8_t* scratch);
extern void _CGP6rt_objiiHv(void);
extern void _CGP6rt_objilHv(void);
extern void _CGP6rt_objifHv(void);
extern void _CGP6rt_asmiiHv(void);
extern void _CGP6rt_sysiiHv(void);
extern void _CGP6rt_memiiHv(void);
extern void _CGP9rt_loaderiiHv(void);
extern void _CGP7rt_synciiHv(void);
extern void _CGP5rt_ehiiHv(void);

int main(void) {
    /* 1. Execute 4-byte AArch64 `ret` lifecycle stubs live */
    _CGP6rt_objiiHv(); _CGP6rt_objilHv(); _CGP6rt_objifHv();
    _CGP6rt_asmiiHv(); _CGP6rt_sysiiHv(); _CGP6rt_memiiHv();
    _CGP9rt_loaderiiHv(); _CGP7rt_synciiHv(); _CGP5rt_ehiiHv();

    /* 2. Verify runtime dlsym zero-byte alias equality */
    void* p_pure = dlsym(RTLD_DEFAULT, "_CN6rt_obj12rtObjIsClassHPu");
    void* p_cjmcc = dlsym(RTLD_DEFAULT, "CJ_MCC_IsClass");
    void* p_mcc = dlsym(RTLD_DEFAULT, "MCC_IsClass");
    if (!p_pure || p_pure != p_cjmcc || p_pure != p_mcc) {
        fprintf(stderr, "FAIL: dlsym alias mismatch pure=%p cj=%p mcc=%p\n", p_pure, p_cjmcc, p_mcc);
        return 90;
    }

    /* 3. Execute zero-FFI pure-Cangjie 4-package checks */
    static _Alignas(64) uint8_t scratch[16384];
    memset(scratch, 0, sizeof(scratch));
    int64_t rc = _CN10a64_caller25runPureCjAbiAarch64ChecksHPh(scratch);
    if (rc != 0) {
        fprintf(stderr, "FAIL: aarch64 pure-Cangjie caller rc=%lld\n", (long long)rc);
        return (int)rc;
    }
    puts("AARCH64_PURE_CJABI_4PKG_ALL_PASS: OK");
    return 0;
}
EOF

for opt in O0 O2; do
    mkdir -p "${WORK_DIR}/a64_${opt}"
    (
        cd "${WORK_DIR}/a64_${opt}"
        LD_LIBRARY_PATH="${HOST_LD_PATH}" CANGJIE_HOME="${SDK_DIR}" \
            "${HOST_CJC}" --freestanding --target=aarch64-unknown-linux-gnu "-${opt}" \
            --import-path "${A64_MOD_DIR}" "${A64_CALLER_CJ}" \
            --output-type=staticlib -o "${WORK_DIR}/a64_${opt}/liba64_caller.a"
    )
    "${CLANG}" --target=aarch64-linux-gnu -O2 "${WORK_DIR}/a64_runner.c" \
        "${WORK_DIR}/a64_${opt}/liba64_caller.a" \
        -L"${A64_BUILD}" -lcangjie-selfhost-aarch64 -ldl \
        "-Wl,-rpath,${A64_BUILD}" \
        -o "${WORK_DIR}/a64_runner_${opt}"
done

o0_dyn_rtobj=$("${NM}" -D -u "${WORK_DIR}/a64_runner_O0" | /usr/bin/grep -c '_CN6rt_obj' || true)
o0_dyn_rtsync=$("${NM}" -D -u "${WORK_DIR}/a64_runner_O0" | /usr/bin/grep -c '_CN7rt_sync' || true)
o0_dyn_rtloader=$("${NM}" -D -u "${WORK_DIR}/a64_runner_O0" | /usr/bin/grep -c '_CN9rt_loader' || true)
o0_dyn_rteh=$("${NM}" -D -u "${WORK_DIR}/a64_runner_O0" | /usr/bin/grep -c '_CN5rt_eh' || true)
echo "  a64_runner_O0 dynamic imports: rt_obj=${o0_dyn_rtobj} rt_sync=${o0_dyn_rtsync} rt_loader=${o0_dyn_rtloader} rt_eh=${o0_dyn_rteh}"
test "${o0_dyn_rtobj}" -ge 14
test "${o0_dyn_rtsync}" -ge 10
test "${o0_dyn_rtloader}" -ge 4
test "${o0_dyn_rteh}" -ge 8
sha256sum "${WORK_DIR}/a64_runner_O0" "${WORK_DIR}/a64_runner_O2"

for opt in O0 O2; do
    for run_i in 1 2 3; do
        t0=$(date +%s%N)
        "${QEMU_A64}" -L "${A64_SYSROOT}" "${WORK_DIR}/a64_runner_${opt}" > "${WORK_DIR}/qemu_${opt}_${run_i}.out"
        t1=$(date +%s%N)
        ms=$(( (t1 - t0) / 1000000 ))
        /usr/bin/grep -qx "AARCH64_PURE_CJABI_4PKG_ALL_PASS: OK" "${WORK_DIR}/qemu_${opt}_${run_i}.out"
        echo "  qemu-aarch64 opt=-${opt} run=${run_i} rc=0 wall_ms=${ms}: $(cat "${WORK_DIR}/qemu_${opt}_${run_i}.out")"
    done
done

echo "=== [4] Surgical Red-to-Green Proofs (AArch64 Runtime SO + CMake CI Guard) ==="
PRE_OBJ_SHA=$(sha256sum "${RT_OBJ_FILE}" | awk '{print $1}')
PRE_SYNC_SHA=$(sha256sum "${RT_SYNC_FILE}" | awk '{print $1}')
PRE_CMAKE_SHA=$(sha256sum "${SELFHOST_CMAKE}" | awk '{print $1}')

# R2G-A1: Mutate rt_obj.typeKindIsClass -> false, rebuild ONLY libcangjie-selfhost-aarch64.so (do NOT recompile a64_runner_O0!)
python3 - "${RT_OBJ_FILE}" <<'PYEOF'
import sys
p = sys.argv[1]
s = open(p).read()
needle = "public func typeKindIsClass(kind: Int8): Bool {\n"
i = s.index(needle)
j = s.index("\n}\n", i)
open(p, "w").write(s[:i + len(needle)] + "    return false // R2G_A64_MUTATION" + s[j:])
PYEOF
ninja -C "${A64_BUILD}"
set +e
"${QEMU_A64}" -L "${A64_SYSROOT}" "${WORK_DIR}/a64_runner_O0" >"${WORK_DIR}/r2g_a1.out" 2>&1
r2g_a1_rc=$?
set -e
echo "  R2G-A1 (AArch64 rt_obj.typeKindIsClass->false) RED: rc=${r2g_a1_rc} ($(tr '\n' ' ' < "${WORK_DIR}/r2g_a1.out"))"
test "${r2g_a1_rc}" -eq 6
cp "${WORK_DIR}/object_header.cj.bak" "${RT_OBJ_FILE}"

# R2G-A2: Mutate rt_sync.syncMutexTryLock -> false, rebuild ONLY libcangjie-selfhost-aarch64.so
python3 - "${RT_SYNC_FILE}" <<'PYEOF'
import sys
p = sys.argv[1]
s = open(p).read()
needle = "public func syncMutexTryLock(mutexAddr: UInt64): Bool {\n"
i = s.index(needle)
j = s.index("\n}\n", i)
open(p, "w").write(s[:i + len(needle)] + "    let _ = mutexAddr; return false // R2G_A64_MUTATION" + s[j:])
PYEOF
ninja -C "${A64_BUILD}"
set +e
"${QEMU_A64}" -L "${A64_SYSROOT}" "${WORK_DIR}/a64_runner_O0" >"${WORK_DIR}/r2g_a2.out" 2>&1
r2g_a2_rc=$?
set -e
echo "  R2G-A2 (AArch64 rt_sync.syncMutexTryLock->false) RED: rc=${r2g_a2_rc} ($(tr '\n' ' ' < "${WORK_DIR}/r2g_a2.out"))"
test "${r2g_a2_rc}" -eq 22
cp "${WORK_DIR}/sync_primitives.cj.bak" "${RT_SYNC_FILE}"

# R2G-A3: Mutate CjcjSelfhost.cmake CI auto-off guard -> force ON when cjcj-runtime missing -> verify M5 turns RED!
python3 - "${SELFHOST_CMAKE}" <<'PYEOF'
import sys
p = sys.argv[1]
s = open(p).read()
target = 'set(_cjcj_auto_off_reason "cjcj-runtime checkout not found at \'${_probe_rt_dir}\'")'
assert target in s
open(p, "w").write(s.replace(target, 'set(_cjcj_resolved_bool ON) # R2G_CMAKE_GUARD_CUT', 1))
PYEOF
set +e
env -u CJCJ_SELFHOST_RUNTIME -u CJCJ_RUNTIME_DIR -u CJCJ_SELFHOST_CJC -u CANGJIE_HOME \
    cmake -G Ninja -S "${MAT_SRC}" -B "${WORK_DIR}/r2g_cmake_cut" \
    -DSIM_SYSTEM_NAME=Linux -DSIM_PROCESSOR=x86_64 -DSIM_CROSSCOMPILING=OFF \
    -DCJCJ_RUNTIME_DIR="${WORK_DIR}/nonexistent_cjcj_runtime" \
    -DCJCJ_SELFHOST_CJC="${HOST_CJC}" -DCJCJ_SELFHOST_CANGJIE_HOME="${SDK_DIR}" \
    >"${WORK_DIR}/r2g_a3.out" 2>&1
r2g_a3_rc=$?
set -e
echo "  R2G-A3 (CMake CI missing-dir guard cut) RED: rc=${r2g_a3_rc}"
test "${r2g_a3_rc}" -ne 0
cp "${WORK_DIR}/CjcjSelfhost.cmake.bak" "${SELFHOST_CMAKE}"

POST_OBJ_SHA=$(sha256sum "${RT_OBJ_FILE}" | awk '{print $1}')
POST_SYNC_SHA=$(sha256sum "${RT_SYNC_FILE}" | awk '{print $1}')
POST_CMAKE_SHA=$(sha256sum "${SELFHOST_CMAKE}" | awk '{print $1}')
echo "  R2G restore check: OBJ=${PRE_OBJ_SHA}==${POST_OBJ_SHA} | SYNC=${PRE_SYNC_SHA}==${POST_SYNC_SHA} | CMAKE=${PRE_CMAKE_SHA}==${POST_CMAKE_SHA}"
test "${PRE_OBJ_SHA}" = "${POST_OBJ_SHA}"
test "${PRE_SYNC_SHA}" = "${POST_SYNC_SHA}"
test "${PRE_CMAKE_SHA}" = "${POST_CMAKE_SHA}"

ninja -C "${A64_BUILD}"
"${QEMU_A64}" -L "${A64_SYSROOT}" "${WORK_DIR}/a64_runner_O0" >"${WORK_DIR}/r2g_green_o0.out"
"${QEMU_A64}" -L "${A64_SYSROOT}" "${WORK_DIR}/a64_runner_O2" >"${WORK_DIR}/r2g_green_o2.out"
/usr/bin/grep -qx "AARCH64_PURE_CJABI_4PKG_ALL_PASS: OK" "${WORK_DIR}/r2g_green_o0.out"
/usr/bin/grep -qx "AARCH64_PURE_CJABI_4PKG_ALL_PASS: OK" "${WORK_DIR}/r2g_green_o2.out"
echo "  R2G GREEN: a64_runner_O0=OK a64_runner_O2=OK"

uptime
echo "VERIFY_MULTIARCH_CI_ALL_PASS"
