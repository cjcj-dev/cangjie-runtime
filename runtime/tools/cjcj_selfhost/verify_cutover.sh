#!/usr/bin/env bash
# End-to-end verification, Pure-Cangjie ABI ownership/disassembly audit,
# live zero-FFI pure-Cangjie caller check across rt_obj + rt_sync + rt_loader + rt_eh,
# and surgical red-to-green proof for CJCJ_SELFHOST_RUNTIME=ON vs OFF.
#   CANGJIE_HOME=<sdk v0.0.8+> CJCJ_RUNTIME_DIR=<cjcj-runtime> verify_cutover.sh <ON build> <OFF build>
# Both variables must name what the ON build was configured with. Step 4 edits CJCJ_RUNTIME_DIR in
# place and restores it. OUT_DIR (default <ON build>/out) receives the verified libraries.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ON_BUILD="${1:?usage: verify_cutover.sh <ON build> <OFF build>}"
OFF_BUILD="${2:?usage: verify_cutover.sh <ON build> <OFF build>}"
SDK_DIR="${CANGJIE_HOME:?set CANGJIE_HOME to a Cangjie SDK v0.0.8 or newer}"
HOST_CJC="${CJCJ_HOST_CJC:-${SDK_DIR}/bin/cjc}"
HOST_SDK_DIR="${CJCJ_HOST_SDK_DIR:-$(cd "$(dirname "${HOST_CJC}")/.." && pwd)}"
CJCJ_RT_DIR="${CJCJ_RUNTIME_DIR:?set CJCJ_RUNTIME_DIR to the cjcj-runtime checkout of the ON build}"
OUT_DIR="${OUT_DIR:-${ON_BUILD}/out}"

ON_SO="${ON_BUILD}/runtime-staging/lib/x86_64_Release/libcangjie-runtime.so"
OFF_SO="${OFF_BUILD}/runtime-staging/lib/x86_64_Release/libcangjie-runtime.so"
ON_A="${ON_BUILD}/runtime-staging/ar/x86_64_Release/libcangjie-runtime.a"
OFF_A="${OFF_BUILD}/runtime-staging/ar/x86_64_Release/libcangjie-runtime.a"
ON_MOD_DIR="${ON_BUILD}/cjcj_selfhost/modules"
ON_CC_O="${ON_BUILD}/src/CMakeFiles/cangjie-runtime.dir/CompilerCalls.cpp.o"
OFF_CC_O="${OFF_BUILD}/src/CMakeFiles/cangjie-runtime.dir/CompilerCalls.cpp.o"
ON_EH_O="${ON_BUILD}/src/Exception/CMakeFiles/Exception.dir/EhTable.cpp.o"
OFF_EH_O="${OFF_BUILD}/src/Exception/CMakeFiles/Exception.dir/EhTable.cpp.o"
ON_EXCEPTION_O="${ON_BUILD}/src/Exception/CMakeFiles/Exception.dir/Exception.cpp.o"
ON_MF_O="${ON_BUILD}/src/ObjectModel/CMakeFiles/ObjectModel.dir/MFunc.cpp.o"
OFF_MF_O="${OFF_BUILD}/src/ObjectModel/CMakeFiles/ObjectModel.dir/MFunc.cpp.o"
ON_CJFILE_O="${ON_BUILD}/src/Loader/BinaryFile/CjFile/CMakeFiles/CjFile.dir/CjFile.cpp.o"
ON_SMH_O="${ON_BUILD}/src/UnwindStack/CMakeFiles/UnwindStack.dir/StackMetadataHelper.cpp.o"
OFF_SMH_O="${OFF_BUILD}/src/UnwindStack/CMakeFiles/UnwindStack.dir/StackMetadataHelper.cpp.o"
ON_FI_O="${ON_BUILD}/src/UnwindStack/CMakeFiles/UnwindStack.dir/FrameInfo.cpp.o"
ON_CJ_O="${ON_BUILD}/cjcj_selfhost/cjcj_selfhost_merged.o"
OBJDUMP="${SDK_DIR}/third_party/llvm/bin/llvm-objdump"
[[ -x "${OBJDUMP}" ]] || OBJDUMP="objdump"

# All 49 cut-over runtime ABI symbols (17 rt_obj + 30 rt_loader + 2 rt_eh).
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
    "CJ_MCC_IsWrapperClassForAutoEnv:_CN6rt_obj29rtObjIsWrapperClassForAutoEnvHPu"
    "CJ_MCC_GetNumOfFunctionSignatureTypes:_CN6rt_obj35rtObjGetNumOfFunctionSignatureTypesHPu"
    "CJ_MCC_GetFunctionSignatureTypes:_CN6rt_obj30rtObjGetFunctionSignatureTypesHPu"
    "CJ_MCC_GetTypeInfoModifier:_CN9rt_loader25loaderGetTypeInfoModifierHPu"
    "CJ_MCC_IsBox:_CN9rt_loader11loaderIsBoxHPu"
    "CJ_MCC_GetQualifiedNameLength:_CN9rt_loader28loaderGetQualifiedNameLengthHPu"
    "CJ_MCC_GetQualifiedName:_CN9rt_loader22loaderGetQualifiedNameHPuPh"
    "CJ_MCC_GetNumOfInstanceMethodInfos:_CN9rt_loader33loaderGetNumOfInstanceMethodInfosHPu"
    "CJ_MCC_GetInstanceMethodInfo:_CN9rt_loader27loaderGetInstanceMethodInfoHPuj"
    "CJ_MCC_GetNumOfStaticMethodInfos:_CN9rt_loader31loaderGetNumOfStaticMethodInfosHPu"
    "CJ_MCC_GetStaticMethodInfo:_CN9rt_loader25loaderGetStaticMethodInfoHPuj"
    "CJ_MCC_GetMethodName:_CN9rt_loader19loaderGetMethodNameHPu"
    "CJ_MCC_GetMethodModifier:_CN9rt_loader23loaderGetMethodModifierHPu"
    "CJ_MCC_MethodEntryPointIsNull:_CN9rt_loader28loaderMethodEntryPointIsNullHPu"
    "CJ_MCC_GetNumOfActualParameters:_CN9rt_loader30loaderGetNumOfActualParametersHPu"
    "CJ_MCC_GetNumOfGenericParameters:_CN9rt_loader31loaderGetNumOfGenericParametersHPu"
    "CJ_MCC_GetGenericParameterInfo:_CN9rt_loader29loaderGetGenericParameterInfoHPuj"
    "CJ_MCC_GetNumOfInstanceFieldInfos:_CN9rt_loader32loaderGetNumOfInstanceFieldInfosHPu"
    "CJ_MCC_GetInstanceFieldInfo:_CN9rt_loader26loaderGetInstanceFieldInfoHPuj"
    "CJ_MCC_GetNumOfStaticFieldInfos:_CN9rt_loader30loaderGetNumOfStaticFieldInfosHPu"
    "CJ_MCC_GetStaticFieldInfo:_CN9rt_loader24loaderGetStaticFieldInfoHPuj"
    "CJ_MCC_GetInstanceFieldModifier:_CN9rt_loader30loaderGetInstanceFieldModifierHPu"
    "CJ_MCC_GetInstanceFieldName:_CN9rt_loader26loaderGetInstanceFieldNameHPuPu"
    "CJ_MCC_GetInstanceFieldType:_CN9rt_loader26loaderGetInstanceFieldTypeHPuPu"
    "CJ_MCC_GetStaticFieldModifier:_CN9rt_loader28loaderGetStaticFieldModifierHPu"
    "CJ_MCC_GetStaticFieldName:_CN9rt_loader24loaderGetStaticFieldNameHPu"
    "CJ_MCC_GetStaticFieldType:_CN9rt_loader24loaderGetStaticFieldTypeHPu"
    "CJ_MCC_GetParameterName:_CN9rt_loader22loaderGetParameterNameHPu"
    "CJ_MCC_GetParameterIndex:_CN9rt_loader23loaderGetParameterIndexHPu"
    "CJ_MCC_GetParameterType:_CN9rt_loader22loaderGetParameterTypeHPu"
    "CJ_MCC_GetNumOfEnumConstructorInfos:_CN9rt_loader34loaderGetNumOfEnumConstructorInfosHPu"
    "CJ_MCC_GetEnumConstructorInfo:_CN9rt_loader28loaderGetEnumConstructorInfoHPuj"
    "CJ_MCC_GetEnumConstructorName:_CN9rt_loader28loaderGetEnumConstructorNameHPu"
    "CJ_MCC_EndCatch:_CN5rt_eh10ehEndCatchHv"
    "__ccc_personality_v0:_CN5rt_eh15ehPersonalityV0Hv"
)
TYPEINFO_LEAF_NAMES=(
    loaderTypeInfoIsSubType
    loaderTypeInfoGetMTable
    loaderTypeInfoGetMethodOuterTI
    loaderTypeInfoGetMTableAndOuterTI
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
    _CN6rt_obj24rtStackMapDecodePrologueHPhPjPjj
    _CN6rt_obj23rtStackMapDecodeLineNumHPhrrb
    _CN6rt_obj11scanEhTableHPhrrPRNY_11TypeInfoRawE
)
# C sync entries served by `rt_sync/src/sync_live.cj` (C symbol:Cangjie symbol).
RT_SYNC_LIVE_PAIRS=(
    MCC_FutureInit:_CN7rt_sync18syncLiveFutureInitHm
    CJ_MCC_FutureInit:_CN7rt_sync18syncLiveFutureInitHm
    MCC_FutureIsComplete:_CN7rt_sync24syncLiveFutureIsCompleteHm
    CJ_MCC_FutureIsComplete:_CN7rt_sync24syncLiveFutureIsCompleteHm
    MRT_FutureWait:_CN7rt_sync18syncLiveFutureWaitHml
    MCC_FutureNotifyAll:_CN7rt_sync23syncLiveFutureNotifyAllHm
    CJ_MCC_FutureNotifyAll:_CN7rt_sync23syncLiveFutureNotifyAllHm
    MCC_MutexInit:_CN7rt_sync17syncLiveMutexInitHm
    CJ_MCC_MutexInit:_CN7rt_sync17syncLiveMutexInitHm
    MCC_MutexLock:_CN7rt_sync17syncLiveMutexLockHm
    MCC_MutexLockSlowPath:_CN7rt_sync25syncLiveMutexLockSlowPathHm
    MCC_MutexTryLock:_CN7rt_sync20syncLiveMutexTryLockHm
    CJ_MCC_MutexTryLock:_CN7rt_sync20syncLiveMutexTryLockHm
    MCC_MutexCheckStatus:_CN7rt_sync24syncLiveMutexCheckStatusHm
    CJ_MCC_MutexCheckStatus:_CN7rt_sync24syncLiveMutexCheckStatusHm
    MCC_MutexUnlock:_CN7rt_sync19syncLiveMutexUnlockHm
    CJ_MCC_MutexUnlock:_CN7rt_sync19syncLiveMutexUnlockHm
    MCC_WaitQueueInit:_CN7rt_sync21syncLiveWaitQueueInitHm
    CJ_MCC_WaitQueueInit:_CN7rt_sync21syncLiveWaitQueueInitHm
    MCC_WaitQueueForMonitorInit:_CN7rt_sync31syncLiveWaitQueueForMonitorInitHm
    CJ_MCC_WaitQueueForMonitorInit:_CN7rt_sync31syncLiveWaitQueueForMonitorInitHm
    MonitorWait:_CN7rt_sync19syncLiveMonitorParkHmml
    MCC_MonitorWait:_CN7rt_sync19syncLiveMonitorWaitHml
    MCC_MonitorNotify:_CN7rt_sync21syncLiveMonitorNotifyHm
    CJ_MCC_MonitorNotify:_CN7rt_sync21syncLiveMonitorNotifyHm
    MCC_MonitorNotifyAll:_CN7rt_sync24syncLiveMonitorNotifyAllHm
    CJ_MCC_MonitorNotifyAll:_CN7rt_sync24syncLiveMonitorNotifyAllHm
    MCC_MultiConditionMonitorWait:_CN7rt_sync24syncLiveMultiMonitorWaitHmml
    MCC_MultiConditionMonitorNotify:_CN7rt_sync26syncLiveMultiMonitorNotifyHmm
    CJ_MCC_MultiConditionMonitorNotify:_CN7rt_sync26syncLiveMultiMonitorNotifyHmm
    MCC_MultiConditionMonitorNotifyAll:_CN7rt_sync29syncLiveMultiMonitorNotifyAllHmm
    CJ_MCC_MultiConditionMonitorNotifyAll:_CN7rt_sync29syncLiveMultiMonitorNotifyAllHmm
    MRT_Sleep:_CN7rt_sync13syncLiveSleepHl
    MRT_SetCJThreadName:_CN7rt_sync21syncLiveSetThreadNameHmmm
    CJ_MRT_SetCJThreadName:_CN7rt_sync21syncLiveSetThreadNameHmmm
    MRT_GetCJThreadId:_CN7rt_sync19syncLiveGetThreadIdHm
    CJ_MRT_GetCJThreadId:_CN7rt_sync19syncLiveGetThreadIdHm
    MRT_GetCJThreadState:_CN7rt_sync22syncLiveGetThreadStateHm
    CJ_MRT_GetCJThreadState:_CN7rt_sync22syncLiveGetThreadStateHm
    MRT_GetCurrentCJThread:_CN7rt_sync21syncLiveCurrentThreadHv
    CJ_MRT_GetCurrentCJThread:_CN7rt_sync21syncLiveCurrentThreadHv
    MRT_ThreadWait:_CN7rt_sync18syncLiveThreadWaitHv
    MRT_ThreadResumeAndWait:_CN7rt_sync27syncLiveThreadResumeAndWaitHm
    MRT_ThreadReady:_CN7rt_sync19syncLiveThreadReadyHm
)
# ZForwarding table entries served by `rt_zgc/src/z_forwarding.cj` (C symbol:Cangjie symbol).
# Allocation and safepoint-requester entries served by rt_zgc_cycle.
RT_ZGC_CYCLE_LIVE_PAIRS=(
    CJCJ_ZObjectAllocatorAlloc:_CN12rt_zgc_cycle25zObjectAllocatorLiveAllocHmmmm
    CJCJ_ZObjectAllocatorInstall:_CN12rt_zgc_cycle27zObjectAllocatorLiveInstallHmmmmm
    CJCJ_ZObjectAllocatorRemaining:_CN12rt_zgc_cycle29zObjectAllocatorLiveRemainingHm
    CJCJ_ZTlabAllocate:_CN12rt_zgc_cycle17zTlabLiveAllocateHmm
    CJCJ_ZTlabFill:_CN12rt_zgc_cycle13zTlabLiveFillHmmmm
    CJCJ_ZTlabExtendedEnd:_CN12rt_zgc_cycle20zTlabLiveExtendedEndHmmm
    CJCJ_ZObjArrayFillPairs:_CN12rt_zgc_cycle22zObjArrayLiveFillPairsHmmmm
    CJCJ_ZMutatorSetSuspension:_CN12rt_zgc_cycle25zMutatorLiveSetSuspensionHmm
    CJCJ_ZMutatorClearSuspension:_CN12rt_zgc_cycle27zMutatorLiveClearSuspensionHmm
    CJCJ_ZMutatorRequestAll:_CN12rt_zgc_cycle22zMutatorLiveRequestAllHmmmm
    CJCJ_ZMutatorCompactRunning:_CN12rt_zgc_cycle26zMutatorLiveCompactRunningHmmmm
)
RT_ZGC_LIVE_PAIRS=(
    "${RT_ZGC_CYCLE_LIVE_PAIRS[@]}"
    CJCJ_ZForwardingNEntries:_CN6rt_zgc19zForwardingNEntriesHm
    CJCJ_ZForwardingFind:_CN6rt_zgc19zForwardingLiveFindHPmmm
    CJCJ_ZForwardingInsert:_CN6rt_zgc21zForwardingLiveInsertHPmmmmPm
    CJCJ_ZGranuleMapLiveGet:_CN6rt_zgc18zGranuleMapLiveGetHPmmm
    CJCJ_ZGranuleMapLiveGetAcquire:_CN6rt_zgc25zGranuleMapLiveGetAcquireHPmmm
    CJCJ_ZGranuleMapLivePut:_CN6rt_zgc18zGranuleMapLivePutHPmmmm
    CJCJ_ZGranuleMapLiveReleasePut:_CN6rt_zgc25zGranuleMapLiveReleasePutHPmmmm
    CJCJ_ZGranuleMapLivePutRange:_CN6rt_zgc23zGranuleMapLivePutRangeHPmmmmm
    CJCJ_ZGranuleMapLiveReleasePutRange:_CN6rt_zgc30zGranuleMapLiveReleasePutRangeHPmmmmm
    CJCJ_ZMarkStackCreate:_CN6rt_zgc19zMarkStackCreateAbiHb
    CJCJ_ZMarkStackDestroy:_CN6rt_zgc20zMarkStackDestroyAbiHm
    CJCJ_ZMarkStackIsEmpty:_CN6rt_zgc20zMarkStackIsEmptyAbiHm
    CJCJ_ZMarkStackIsFull:_CN6rt_zgc19zMarkStackIsFullAbiHm
    CJCJ_ZMarkStackSize:_CN6rt_zgc17zMarkStackSizeAbiHm
    CJCJ_ZMarkStackCapacity:_CN6rt_zgc21zMarkStackCapacityAbiHm
    CJCJ_ZMarkStackPushRaw:_CN6rt_zgc17zMarkStackPushAbiHmm
    CJCJ_ZMarkStackPopRaw:_CN6rt_zgc16zMarkStackPopAbiHmPm
    CJCJ_ZMarkStackEntryObjectRaw:_CN6rt_zgc24zMarkStackEntryObjectRawHmbbbb
    CJCJ_ZMarkStackEntryPartialRaw:_CN6rt_zgc25zMarkStackEntryPartialRawHmmbh
    CJCJ_ZBarrierLiveIsLoadGoodOrNull:_CN6rt_zgc28zBarrierLiveIsLoadGoodOrNullHmm
    CJCJ_ZBarrierLiveIsMarkGood:_CN6rt_zgc22zBarrierLiveIsMarkGoodHmm
    CJCJ_ZBarrierLiveIsStoreGood:_CN6rt_zgc23zBarrierLiveIsStoreGoodHmm
    CJCJ_ZBarrierLiveIsMarkYoungGood:_CN6rt_zgc27zBarrierLiveIsMarkYoungGoodHmmm
    CJCJ_ZBarrierLiveIsFinalizableGood:_CN6rt_zgc29zBarrierLiveIsFinalizableGoodHmmm
    CJCJ_ZBarrierLiveLoadAtomic:_CN6rt_zgc22zBarrierLiveLoadAtomicHPm
    CJCJ_ZPageLiveAllocObjectAtomic:_CN6rt_zgc26zPageLiveAllocObjectAtomicHPmmmmmm
    CJCJ_ZLiveMapLiveGet:_CN6rt_zgc15zLiveMapLiveGetHPmPmmmj
    CJCJ_ZLiveMapLiveSet:_CN6rt_zgc15zLiveMapLiveSetHPmPmmmb
    CJCJ_ZLiveMapLiveInc:_CN6rt_zgc15zLiveMapLiveIncHPjPmjm
    CJCJ_ZMarkPrefetchRingSwap:_CN6rt_zgc21zMarkPrefetchRingSwapHPmmmm
    CJCJ_ZMarkPrefetchRingTake:_CN6rt_zgc21zMarkPrefetchRingTakeHPm
    CJCJ_ZStoreBarrierBufferLiveCurrent:_CN6rt_zgc30zStoreBarrierBufferLiveCurrentHPh
    CJCJ_ZStoreBarrierBufferLivePending:_CN6rt_zgc30zStoreBarrierBufferLivePendingHPh
    CJCJ_ZStoreBarrierBufferLiveTryPush:_CN6rt_zgc30zStoreBarrierBufferLiveTryPushHPhmm
    CJCJ_ZStoreBarrierBufferLivePop:_CN6rt_zgc26zStoreBarrierBufferLivePopHPhPmPm
    CJCJ_ZStoreBarrierBufferLiveClear:_CN6rt_zgc28zStoreBarrierBufferLiveClearHPh
    CJCJ_ZStoreBarrierBufferLiveInstallColor:_CN6rt_zgc35zStoreBarrierBufferLiveInstallColorHPhm
    CJCJ_ZThreadLocalAllocBufferLiveAllocate:_CN6rt_zgc35zThreadLocalAllocBufferLiveAllocateHPmmm
    CJCJ_ZThreadLocalAllocBufferLiveUsed:_CN6rt_zgc31zThreadLocalAllocBufferLiveUsedHmm
    CJCJ_ZThreadLocalAllocBufferLiveInitialWaste:_CN6rt_zgc39zThreadLocalAllocBufferLiveInitialWasteHmm
    CJCJ_ZRememberedSetLiveTest:_CN12rt_zgc_cycle22zRememberedSetLiveTestHPmmm
    CJCJ_ZRememberedSetLiveSet:_CN12rt_zgc_cycle21zRememberedSetLiveSetHPmmm
    CJCJ_ZRememberedSetLiveClear:_CN12rt_zgc_cycle23zRememberedSetLiveClearHPmmm
    CJCJ_ZRememberedSetLiveClearRange:_CN12rt_zgc_cycle28zRememberedSetLiveClearRangeHPmmmm
    CJCJ_ZRememberedSetLiveNext:_CN12rt_zgc_cycle22zRememberedSetLiveNextHPmmm
    CJCJ_ZRememberedSetLiveCopyAndClear:_CN12rt_zgc_cycle30zRememberedSetLiveCopyAndClearHPmPmm
    CJCJ_ZRelocateCopyObject:_CN12rt_zgc_cycle23zRelocateLiveCopyObjectHmmmm
    CJCJ_ZRelocateToAge:_CN12rt_zgc_cycle18zRelocateLiveToAgeHmm
    CJCJ_ZRelocateDroppedAge:_CN12rt_zgc_cycle23zRelocateLiveDroppedAgeHm
    CJCJ_ZPartitionIncreaseCapacity:_CN12rt_zgc_cycle30zPartitionLiveIncreaseCapacityHmmm
    CJCJ_ZPartitionDecreaseCapacity:_CN12rt_zgc_cycle30zPartitionLiveDecreaseCapacityHmmmm
    CJCJ_ZPartitionHarvestTarget:_CN12rt_zgc_cycle27zPartitionLiveHarvestTargetHmmmmm
    CJCJ_ZPartitionChargeUsed:_CN12rt_zgc_cycle24zPartitionLiveChargeUsedHmm
    CJCJ_ZPartitionReleaseUsed:_CN12rt_zgc_cycle25zPartitionLiveReleaseUsedHmm
    CJCJ_ZPageAllocatorPartitionIndex:_CN12rt_zgc_cycle32zPageAllocatorLivePartitionIndexHmmm
    CJCJ_ZCycleSelect:_CN12rt_zgc_cycle16zCycleLiveSelectHm
    CJCJ_ZCycleMarkNStripes:_CN12rt_zgc_cycle22zCycleLiveMarkNStripesHmm
    CJCJ_ZCycleMarkStripeIndex:_CN12rt_zgc_cycle25zCycleLiveMarkStripeIndexHmmm
    CJCJ_ZCycleHeurMediumPageSize:_CN12rt_zgc_cycle28zCycleLiveHeurMediumPageSizeHmm
    CJCJ_ZCycleHeurEffectiveMedium:_CN12rt_zgc_cycle29zCycleLiveHeurEffectiveMediumHmmm
    CJCJ_ZCycleHeurInitialSoftMax:_CN12rt_zgc_cycle28zCycleLiveHeurInitialSoftMaxHmm
    CJCJ_ZCycleHeurShardCount:_CN12rt_zgc_cycle24zCycleLiveHeurShardCountHmmm
    CJCJ_ZCycleHeurTenuringLimit:_CN12rt_zgc_cycle27zCycleLiveHeurTenuringLimitHmmm
    CJCJ_ZCycleStatHeapDerive:_CN12rt_zgc_cycle24zCycleLiveStatHeapDeriveHm
    CJCJ_ZRootsReferenceInactive:_CN12rt_zgc_cycle27zRootsLiveReferenceInactiveHmm
    CJCJ_ZRootsReferenceSoftlyLive:_CN12rt_zgc_cycle29zRootsLiveReferenceSoftlyLiveHmm
    CJCJ_ZRootsListAppend:_CN12rt_zgc_cycle20zRootsLiveListAppendHmm
    CJCJ_ZRootsListTake:_CN12rt_zgc_cycle18zRootsLiveListTakeHm
    CJCJ_ZRootsPendingPublish:_CN12rt_zgc_cycle24zRootsLivePendingPublishHmmmm
    CJCJ_ZRootsCountersReset:_CN12rt_zgc_cycle23zRootsLiveCountersResetHmmm
    CJCJ_ZRootsCountersSum:_CN12rt_zgc_cycle21zRootsLiveCountersSumHmmmm
    CJCJ_ZRootsWorkerGate:_CN12rt_zgc_cycle20zRootsLiveWorkerGateHmmmm
    CJCJ_ZRootsPendingPresent:_CN12rt_zgc_cycle24zRootsLivePendingPresentHmm
    CJCJ_ZRootsWatermarkReset:_CN12rt_zgc_cycle24zRootsLiveWatermarkResetHmm
    CJCJ_ZRootsWatermarkColor:_CN12rt_zgc_cycle24zRootsLiveWatermarkColorHmmm
    CJCJ_ZRootsWatermarkSave:_CN12rt_zgc_cycle23zRootsLiveWatermarkSaveHmmmm
    CJCJ_ZRootsWatermarkShift:_CN12rt_zgc_cycle24zRootsLiveWatermarkShiftHmmm
    CJCJ_ZRootsInstallMasks:_CN12rt_zgc_cycle22zRootsLiveInstallMasksHmm
)
# New ON-only dynamic symbols of the live sync layer.
RT_SYNC_LIVE_EXPORTS=(
    _CN7rt_sync13syncLiveSleepHl
    _CN7rt_sync17syncLiveMutexInitHm
    _CN7rt_sync17syncLiveMutexLockHm
    _CN7rt_sync18syncLiveFutureInitHm
    _CN7rt_sync18syncLiveFutureWaitHml
    _CN7rt_sync19syncLiveMonitorParkHmml
    _CN7rt_sync19syncLiveMonitorWaitHml
    _CN7rt_sync19syncLiveMutexUnlockHm
    _CN7rt_sync20syncLiveMutexTryLockHm
    _CN7rt_sync21syncLiveMonitorNotifyHm
    _CN7rt_sync21syncLiveWaitQueueInitHm
    _CN7rt_sync21syncSetRefResolveHookHFCmmmEm
    _CN7rt_sync22syncSetSaferegionHooksHFCmmmEY2_m
    _CN7rt_sync23syncLiveFutureNotifyAllHm
    _CN7rt_sync24syncLiveFutureIsCompleteHm
    _CN7rt_sync24syncLiveMonitorNotifyAllHm
    _CN7rt_sync24syncLiveMultiMonitorWaitHmml
    _CN7rt_sync24syncLiveMutexCheckStatusHm
    _CN7rt_sync24syncLiveMutexFullyUnlockHm
    _CN7rt_sync25syncLiveMutexLockSlowPathHm
    _CN7rt_sync26syncLiveMultiMonitorNotifyHmm
    _CN7rt_sync28syncLiveFutureNodeIsCompleteHm
    _CN7rt_sync29syncLiveMultiMonitorNotifyAllHmm
    _CN7rt_sync31syncLiveWaitQueueForMonitorInitHm
    CJCJ_SyncFutureNodeIsComplete
    _CN7rt_sync18syncLiveRetireDeadHv
    _CN7rt_sync21syncLiveSetThreadNameHmmm
    _CN7rt_sync19syncLiveGetThreadIdHm
    _CN7rt_sync22syncLiveGetThreadStateHm
    _CN7rt_sync21syncLiveCurrentThreadHv
    _CN7rt_sync18syncLiveThreadWaitHv
    _CN7rt_sync27syncLiveThreadResumeAndWaitHm
    _CN7rt_sync19syncLiveThreadReadyHm
    CJCJ_SyncMutexFullyUnlock
    CJCJ_SyncSetSaferegionHooks
    CJCJ_SyncSetRefResolveHook
    CJCJ_SyncHookSleep
    CJCJ_SyncHookResched
    cj_sync_set_hooks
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
    _CN9rt_loader15cjHeaderIsValidHm
    _CN9rt_loader18cjHeaderTableBeginHml
    _CN9rt_loader17cjHeaderTableSizeHml
    _CN9rt_loader25cjHeaderReadGcFlagsPackedHm
    _CN9rt_loader23cjHeaderValidateGcFlagsHm
    _CN9rt_loader22cjHeaderSdkVersionCStrHm
    _CN9rt_loader22funcDescDecodeAtOffsetHmjPhl
    _CN9rt_loader13strPoolDecodeHmmPhl
)
# C++ frame, unwind and catch entry points owned by rt_eh (`frame_unwind.cj`).
RT_EH_FRAME_PAIRS=(
    "_ZNK12MapleRuntime12MachineFrame14IsN2CStubFrameEv:_CN5rt_eh12ehFrameIsN2CHm"
    "_ZNK12MapleRuntime12MachineFrame14IsC2NStubFrameEv:_CN5rt_eh12ehFrameIsC2NHm"
    "_ZNK12MapleRuntime12MachineFrame14IsC2RStubFrameEv:_CN5rt_eh12ehFrameIsC2RHm"
    "_ZNK12MapleRuntime12MachineFrame20IsExclusiveStubFrameEv:_CN5rt_eh18ehFrameIsExclusiveHm"
    "_ZNK12MapleRuntime12MachineFrame20IsStackGrowStubFrameEv:_CN5rt_eh18ehFrameIsStackGrowHm"
    "_ZNK12MapleRuntime12MachineFrame27IsSafepointHandlerStubFrameEv:_CN5rt_eh18ehFrameIsSafepointHm"
    "_ZNK12MapleRuntime12MachineFrame33IsReturnSafepointHandlerStubFrameEv:_CN5rt_eh24ehFrameIsReturnSafepointHm"
    "_ZNK12MapleRuntime12MachineFrame14IsRuntimeFrameEv:_CN5rt_eh16ehFrameIsRuntimeHm"
    "_ZNK12MapleRuntime12MachineFrame18IsInterpreterFrameEv:_CN5rt_eh20ehFrameIsInterpreterHm"
    "_ZNK12MapleRuntime12MachineFrame14IsC2IStubFrameEv:_CN5rt_eh12ehFrameIsC2IHm"
    "_ZNK12MapleRuntime12MachineFrame10IsI2IFrameEv:_CN5rt_eh12ehFrameIsI2IHm"
    "_ZNK12MapleRuntime12MachineFrame10IsI2NFrameEv:_CN5rt_eh12ehFrameIsI2NHm"
    "_ZNK12MapleRuntime12MachineFrame13IsAnchorFrameEPKj:_CN5rt_eh15ehFrameIsAnchorHmm"
    "_ZNK12MapleRuntime12MachineFrame26UnwindToCallerMachineFrameERS0_:_CN5rt_eh13ehFrameUnwindHmm"
    "_ZNK12MapleRuntime13UnwindContext21UnwindToCallerContextERS0_:_CN5rt_eh15ehContextUnwindHmm"
    "_ZNK12MapleRuntime13UnwindContext32UnwindToCallerContextFromN2CStubERS0_:_CN5rt_eh18ehContextUnwindN2CHmm"
    "_ZN12MapleRuntime13UnwindContext17GoIntoManagedCodeEv:_CN5rt_eh21ehContextEnterManagedHm"
    "_ZN12MapleRuntime13UnwindContext16GoIntoNativeCodeEPKjPv:_CN5rt_eh20ehContextEnterNativeHmmm"
    "_ZN12MapleRuntime12StackManager14IsRuntimeFrameEm:_CN5rt_eh13ehPcIsRuntimeHm"
    "_ZN12MapleRuntime12StackManager21IsInterpreterCodeAddrEm:_CN5rt_eh17ehPcIsInterpreterHm"
    "_ZN12MapleRuntime16StackFrameStream22AnalyseAndSetFrameTypeERNS_13UnwindContextE:_CN5rt_eh16ehStreamClassifyHmm"
    "_ZNK12MapleRuntime16StackFrameStream12IsN2CContextERKNS_13UnwindContextE:_CN5rt_eh20ehStreamIsN2CContextHmm"
    "_ZN12MapleRuntime16ExceptionManager10BeginCatchEPNS_16ExceptionWrapperE:_CN5rt_eh12ehBeginCatchHm"
    "MRT_GetTopManagedPC:_CN5rt_eh14ehTopManagedPcHv"
    "_ZN12MapleRuntime16ExceptionManager14ThrowExceptionERKPNS_7MObjectE:_CN5rt_eh11ehThrowSlotHm"
    "MCC_ThrowException:_CN5rt_eh13ehThrowObjectHm"
    "MRT_ThrowPendingException:_CN5rt_eh14ehThrowPendingHm"
    "_ZN12MapleRuntime11EHStackInfo16FillInStackTraceEv:_CN5rt_eh11ehWalkThrowHm"
    "_ZN12MapleRuntime14PrintStackInfo16FillInStackTraceEv:_CN5rt_eh11ehWalkPrintHm"
    "_ZN12MapleRuntime16StackFrameStream28CheckTopUnwindContextAndInitERNS_13UnwindContextE:_CN5rt_eh11ehStreamTopHmm"
    "_ZNK12MapleRuntime9StackInfo29ExtractLiteFrameInfoFromStackERSt6vectorImSaImEEm:_CN5rt_eh12ehLiteFramesHmmm"
    "_ZN12MapleRuntime16StackFrameStream5StartEv:_CN5rt_eh13ehStreamStartHm"
    "_ZN12MapleRuntime16StackFrameStream4NextEv:_CN5rt_eh12ehStreamNextHm"
    "_ZN12MapleRuntime16StackFrameStream6RebaseEl:_CN5rt_eh14ehStreamRebaseHmm"
    "_ZN12MapleRuntime16StackFrameStream17UpdateRegisterMapERKNS_9FrameInfoE:_CN5rt_eh17ehStreamUpdateMapHmm"
    "_ZNK12MapleRuntime16StackFrameStream18CheckRegisterRootsEv:_CN5rt_eh18ehStreamCheckRootsHm"
    "_ZNK12MapleRuntime16StackFrameStream29GetAnchorFAFromMutatorContextEv:_CN5rt_eh20ehStreamThreadAnchorHm"
    "_ZN12MapleRuntime9StackInfo18ProcessOnIterationERKNS_9FrameInfoE:_CN5rt_eh18ehStackOnIterationHmm"
    "_ZN12MapleRuntime9StackInfo28GetStackTraceByLiteFrameInfoEmmmRNS_17StackTraceElementE:_CN5rt_eh14ehDescribeLiteHmmmm"
    "_ZN12MapleRuntime9StackInfo29GetStackTraceByLiteFrameInfosERKSt6vectorImSaImEERS1_INS_17StackTraceElementESaIS6_EE:_CN5rt_eh20ehDescribeLiteFramesHmm"
    "_ZN12MapleRuntime16ExceptionManager22ThrowImplicitExceptionENS0_21ImplicitExceptionTypeE:_CN5rt_eh15ehRaiseImplicitHh"
    "_ZN12MapleRuntime16ExceptionManager11OutOfMemoryEv:_CN5rt_eh13ehOutOfMemoryHm"
    "_ZN12MapleRuntime16ExceptionManager22LocalRegionOutOfMemoryEv:_CN5rt_eh24ehLocalRegionOutOfMemoryHm"
    "_ZN12MapleRuntime16ExceptionManager13StackOverflowEjPv:_CN5rt_eh15ehStackOverflowHjm"
    "_ZN12MapleRuntime16ExceptionManager28IncompatiblePackageExpectionENS_7CStringE:_CN5rt_eh21ehIncompatiblePackageHm"
    "_ZN12MapleRuntime16ExceptionManager13DumpExceptionEv:_CN5rt_eh15ehDumpExceptionHm"
    "MCC_ThrowStackOverflowError:_CN5rt_eh20ehThrowStackOverflowHj"
)
RT_EH_EXPORTS=(
    _CN5rt_eh16ehBindFrameTableHm
    _CN5rt_eh10ehDispatchHmm
    _CN5rt_eh18ehGetThreadWrapperHv
    _CN5rt_eh13ehRecordThrowHm
    _CN5rt_eh14ehClearWrapperHm
    _CN5rt_eh16unwindCapturePcsHmmlb
    _CN5rt_eh14unwindDecodePcHmPhlPhl
    _CN5rt_eh18ehLookupLandingPadHmm
    _CN5rt_eh10ehScanLsdaHPhmmmPmPm
    _CN5rt_eh18ehDecodeLineNumberHPhrrb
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

RT_MUTATOR_SIG_EXPORTS=(
    "_CN6rt_api10rtSigRouteHi"
    "_CN6rt_api15rtSigPendingAddHmi"
    "_CN6rt_api16rtSigPendingTakeHmi"
    "_CN6rt_api19rtSigMaskDropMarkedHmmmi"
    "_CN6rt_api14rtSigChainPlanHmjim"
    "_CN6rt_api16rtSigHandlerFindHmmmm"
    "_CN6rt_api15rtSigCodeNameIdHii"
    "_CN6rt_api18rtMutSetSaferegionHmj"
    "_CN6rt_api17rtMutInSaferegionHm"
    "_CN6rt_api17rtMutPublishLeaveHmm"
    "_CN6rt_api15rtMutSuspendSetHmj"
    "_CN6rt_api17rtMutSuspendClearHmj"
    "_CN6rt_api16rtMutSuspendLoadHm"
    "_CN6rt_api18rtMutSuspendActionHjb"
    "_CN6rt_api13rtMutParkNextHbb"
    "_CN6rt_api23rtMutWatermarkNeedsPollHbmmm"
    "_CN6rt_api17rtMutEnumYoungSetHmb"
    "_CN6rt_api17rtMutEnumYoungGetHm"
    "_CN6rt_api15rtMgrReaderSlotHmm"
    "_CN6rt_api18rtMgrReadersActiveHmmmm"
)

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
    /usr/bin/grep -qx "${legacy}" "${WORK_DIR}/on_cc.syms"  && on_cc=$((on_cc+1)) || true
    /usr/bin/grep -qx "${legacy}" "${WORK_DIR}/off_cc.syms" && off_cc=$((off_cc+1)) || true
    /usr/bin/grep -qx "${cj_sym}" "${WORK_DIR}/on_cj.syms"  && on_cj_pure=$((on_cj_pure+1)) || true
    /usr/bin/grep -qx "${cj_sym}" "${WORK_DIR}/on.exp"      && on_so_pure=$((on_so_pure+1)) || true
    /usr/bin/grep -qx "${cj_sym}" "${WORK_DIR}/off.exp"     && off_so_pure=$((off_so_pure+1)) || true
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
        /usr/bin/grep -qx "${s}" "${file}" && c=$((c+1)) || true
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

echo "  cut_pairs: ON_CC=${on_cc} OFF_CC=${off_cc} ON_CJ=${on_cj_pure}/${#CUT_PAIRS[@]} ON_SO=${on_so_pure}/${#CUT_PAIRS[@]} OFF_SO=${off_so_pure}/${#CUT_PAIRS[@]} aliases=${exact_alias}/${#CUT_PAIRS[@]}"
echo "  rt_obj   : helpers=${on_helpers}/${#RT_OBJ_HELPERS[@]}"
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

echo "=== [1a-typeinfo] Pure rt_loader TypeInfo/ExtensionData leaves are present in the source cutover ==="
TYPEINFO_SOURCE="${CJCJ_RT_DIR}/packages/rt_loader/src/type_info.cj"
test -f "${TYPEINFO_SOURCE}"
typeinfo_source_hits=0
for leaf in "${TYPEINFO_LEAF_NAMES[@]}"; do
    /usr/bin/grep -q "public func ${leaf}" "${TYPEINFO_SOURCE}"
    typeinfo_source_hits=$((typeinfo_source_hits + 1))
done
echo "  rt_loader/type_info.cj leaves=${typeinfo_source_hits}/${#TYPEINFO_LEAF_NAMES[@]}"
test "${typeinfo_source_hits}" -eq "${#TYPEINFO_LEAF_NAMES[@]}"

# Internal C++ Loader / StackMap / EH leaf object ownership checks (ON vs OFF).
on_eh_cpp_dec=0
if [[ -f "${ON_EH_O}" ]]; then
    on_eh_cpp_dec=$(nm --defined-only -g "${ON_EH_O}"  | /usr/bin/grep -cE 'BuildEHTable|ScanEHTable|MatchActionTable|ReadULEB128|ReadSLEB128|ReadAbsPtr|ReadUData4|ReadIndirPcRel' || true)
fi
off_eh_cpp_dec=$(nm --defined-only -g "${OFF_EH_O}" | /usr/bin/grep -cE 'BuildEHTable|ScanEHTable|MatchActionTable|ReadULEB128|ReadSLEB128|ReadAbsPtr|ReadUData4|ReadIndirPcRel' || true)
on_eh_imports_cj=$(nm -u "${ON_EXCEPTION_O}" | /usr/bin/grep -c '_CN5rt_eh10ehScanLsdaHPhmmmPmPm' || true)
test ! -e "${ON_MF_O}"
on_mf_cpp_dec=$(find "${ON_BUILD}/src" -name '*.cpp.o' -exec nm --defined-only {} + 2>/dev/null |
    /usr/bin/grep -cE 'GetStrPoolDictSplitSize|ULEBDecodeSingleStr|FastULEBDecode' || true)
off_mf_cpp_dec=$(nm --defined-only -g "${OFF_MF_O}" | /usr/bin/grep -cE 'GetStrPoolDictSplitSize|ULEBDecode|FastULEBDecode|Split|Merge' || true)
# `MFuncDesc::GetStringFromDict` is inline in ON: count the objects that call the Cangjie decoder.
on_mf_imports_cj=$(find "${ON_BUILD}/src" -name '*.cpp.o' -exec nm -Au {} + 2>/dev/null |
    /usr/bin/grep -c '_CN9rt_loader22funcDescDecodeAtOffsetHmjPhl' || true)
on_cjfile_imports_cj=$(nm -u "${ON_CJFILE_O}" | /usr/bin/grep -c '_CN9rt_loader' || true)
on_smh_imports_cj=$(nm -u "${ON_FI_O}" | /usr/bin/grep -c '_CN5rt_eh18ehDecodeLineNumberHPhrrb' || true)
on_eh_missing=$([[ ! -f "${ON_EH_O}" ]] && echo 1 || echo 0)
on_smh_missing=$([[ ! -f "${ON_SMH_O}" ]] && echo 1 || echo 0)
off_smh_present=$([[ -f "${OFF_SMH_O}" ]] && echo 1 || echo 0)
echo "  EhTable.cpp.o : ON_missing=${on_eh_missing} ON_cpp_decoders=${on_eh_cpp_dec} OFF_cpp_decoders=${off_eh_cpp_dec} ON_imports_rt_eh=${on_eh_imports_cj}"
echo "  MFunc.cpp.o   : ON_cpp_decoders=${on_mf_cpp_dec} OFF_cpp_decoders=${off_mf_cpp_dec} ON_imports_rt_loader=${on_mf_imports_cj}"
echo "  CjFile.cpp.o  : ON_imports_rt_loader=${on_cjfile_imports_cj} | StackMetadataHelper.cpp.o: ON_missing=${on_smh_missing} OFF_present=${off_smh_present} FrameInfo.cpp.o: ON_imports_rt_eh=${on_smh_imports_cj}"
test "${on_eh_cpp_dec}" -eq 0
test "${off_eh_cpp_dec}" -ge 8
test "${on_eh_imports_cj}" -eq 1
test "${on_mf_cpp_dec}" -eq 0
test "${off_mf_cpp_dec}" -ge 5
test "${on_mf_imports_cj}" -ge 1
test "${on_eh_missing}" -eq 1
test "${on_smh_missing}" -eq 1
test "${off_smh_present}" -eq 1
test "${on_cjfile_imports_cj}" -eq 9
test "${on_smh_imports_cj}" -eq 1

# Only standard libc `memset`/`memcpy`/`calloc`/`free` are allowed as external refs in merged.o (0 __atomic_*, 0 .ti, 0 std.core).
on_cj_bad_undef=$(nm -u "${ON_CJ_O}" | awk '{print $NF}' | /usr/bin/grep -vE '^(memset|memcpy|calloc|free)$' | wc -l || true)
on_leaked_atomic=$(/usr/bin/grep -c '^__atomic_' "${WORK_DIR}/on.exp" || true)
on_leaked_cutover=$(/usr/bin/grep -c '_CN12cjcj_cutover' "${WORK_DIR}/on.exp" || true)
on_ar_has=$(ar t "${ON_A}" | /usr/bin/grep -c '^cjcj_selfhost_merged.o$' || true)
off_ar_has=$(ar t "${OFF_A}" | /usr/bin/grep -c '^cjcj_selfhost_merged.o$' || true)
REMOVED_CPP_RE='^(_ZN12MapleRuntime(10ULEBDecode|14FastULEBDecode|19ULEBDecodeSingleStr|23GetStrPoolDictSplitSize|5Merge|5Split|4SLRU|8LRUCache|7EHTable)|_ZNK12MapleRuntime7EHTable|_ZNSt.*LRUCache|_ZNSt6vectorIN12MapleRuntime7CString)'
# C++ decoders are never dynamic exports, so compare .symtab for their removal.
for arm in on off; do
    so_var="${arm^^}_SO"
    nm --defined-only "${!so_var}" | awk '{print $NF}' | sort -u > "${WORK_DIR}/${arm}.all"
done
removed_cpp_vs_off=$(comm -23 "${WORK_DIR}/off.all" "${WORK_DIR}/on.all" | /usr/bin/grep -cE "${REMOVED_CPP_RE}" || true)
# Detect whether ON was built with CJCJ_SELFHOST_SCHED=ON (compiles out libcangjie-thread.a,
# SignalStack.cpp, and CjTimer.cpp; internal C++ CJThread helpers are intentionally absent).
ON_HAS_SELFHOST_SCHED=$(/usr/bin/grep -c '^_CN8rt_sched20schedLiveScheduleNewHim$' "${WORK_DIR}/on.exp" || true)
if [[ "${ON_HAS_SELFHOST_SCHED}" -ge 1 ]]; then
    # Every non-CJThread-internal symbol (including all CJ_MCC_*, CJ_MRT_*, InitCJRuntime,
    # sigaction/signal/sigprocmask, CJThreadKey*) MUST stay present (0 missing).
    missing_vs_off=$( { comm -23 "${WORK_DIR}/off.exp" "${WORK_DIR}/on.exp" | /usr/bin/grep -Ev '^CJ_(CJThread|Schedule|Processor|Schd|Netpoll|Timer|Waitqueue|Sema|Syscall|Schmon|Thread|G|Log|Rand|Error|Lua|Bind|Unbind|Rebind|SetScheduler|GetCJThread|WakeIdle|Current)' || true; } | wc -l)
    # Also verify all 30 stdlib-imported CJ_* scheduler/netpoll/timer/sema ABI symbols are present.
    for std_sym in CJ_CJThreadGetId CJ_CJThreadPark CJ_CJThreadReady CJ_CJThreadResched \
                   CJ_CurrentCPUTicks CJ_CurrentNanotimeGet CJ_GGetTlsFunc CJ_GPageSize \
                   CJ_GScheduleManager CJ_LogInfoWritable CJ_LogWrite CJ_ProcessorLocalWrite \
                   CJ_ProcessorWake CJ_SchdpollAdd CJ_SchdpollDel CJ_SchdpollReady CJ_SchdpollWait \
                   CJ_ScheduleDumpTrace CJ_ScheduleGlobalWrite CJ_ScheduleRecursiveLockCreate \
                   CJ_ScheduleStartTrace CJ_ScheduleStopTrace CJ_ScheduleTraceEvent \
                   CJ_SemaAcquire CJ_SemaDelete CJ_SemaNew CJ_SemaRelease \
                   CJ_TimerNew CJ_TimerRelease CJ_TimerTryStop; do
        /usr/bin/grep -qx "${std_sym}" "${WORK_DIR}/on.exp" || missing_vs_off=$((missing_vs_off+1))
    done
else
    missing_vs_off=$(comm -23 "${WORK_DIR}/off.exp" "${WORK_DIR}/on.exp" | wc -l)
fi
extra_vs_off=$(comm -13 "${WORK_DIR}/off.exp" "${WORK_DIR}/on.exp" | wc -l)
expected_extra=$(( ${#CUT_PAIRS[@]} + ${#RT_OBJ_HELPERS[@]} + ${#RT_SYNC_EXPORTS[@]} + ${#RT_SYNC_LIVE_EXPORTS[@]} + ${#RT_MUTATOR_SIG_EXPORTS[@]} + ${#RT_LOADER_EXPORTS[@]} + ${#RT_EH_EXPORTS[@]} + ${#PKG_STUBS[@]} ))
echo "  ON_merged_bad_undef=${on_cj_bad_undef} ON_atomic_leaks=${on_leaked_atomic} ON_cutover_leaks=${on_leaked_cutover} ON_a_has_merged=${on_ar_has} OFF_a_has_merged=${off_ar_has}"
echo "  dynsym diff ON vs OFF: missing_abi=${missing_vs_off} removed_internal_cpp_decoders=${removed_cpp_vs_off} extra=${extra_vs_off} (expected>=${expected_extra})"
test "${on_cj_bad_undef}" -eq 0
test "${on_leaked_atomic}" -eq 0
test "${on_leaked_cutover}" -eq 0
test "${on_ar_has}" -eq 1
test "${off_ar_has}" -eq 0
test "${missing_vs_off}" -eq 0
test "${removed_cpp_vs_off}" -ge 8
test "${extra_vs_off}" -ge "${expected_extra}"

echo "=== [1a] Closed export surface (no bare MCC_* and no C++ _Z* in .dynsym) ==="
for arm in on off; do
    n_total=$(wc -l < "${WORK_DIR}/${arm}.exp")
    n_mcc=$(/usr/bin/grep -c '^MCC_' "${WORK_DIR}/${arm}.exp" || true)
    n_cxx=$(/usr/bin/grep -c '^_Z' "${WORK_DIR}/${arm}.exp" || true)
    n_cj_mcc=$(/usr/bin/grep -c '^CJ_MCC_' "${WORK_DIR}/${arm}.exp" || true)
    echo "  ${arm}: total=${n_total} MCC_=${n_mcc} _Z=${n_cxx} CJ_MCC_=${n_cj_mcc}"
    test "${n_mcc}" -eq 0
    test "${n_cxx}" -eq 0
    test "${n_cj_mcc}" -gt 0
done

echo "=== [1a-sync] Live sync cutover: Sync.cpp.o / CjTimer.cpp.o vs rt_sync ==="
sync_syms() {
    local objs
    objs=$(find "$1" \( -name 'Sync.cpp.o' -o -name 'SyncGcGlue.cpp.o' -o -name 'CjTimer.cpp.o' \) -path '*CMakeFiles*')
    # shellcheck disable=SC2086
    nm --defined-only -g ${objs} | awk 'NF==3 {print $3}' | sort -u
}
sync_syms "${ON_BUILD}" > "${WORK_DIR}/on_sync.syms"
sync_syms "${OFF_BUILD}" > "${WORK_DIR}/off_sync.syms"
nm --defined-only "${ON_SO}" | awk 'NF==3 {print $3, $1}' > "${WORK_DIR}/on.symtab.addrs"
sync_on_cpp=0; sync_off_cpp=0; sync_alias=0
for pair in "${RT_SYNC_LIVE_PAIRS[@]}"; do
    legacy="${pair%%:*}"; cj_sym="${pair#*:}"
    /usr/bin/grep -qx "${legacy}" "${WORK_DIR}/on_sync.syms"  && sync_on_cpp=$((sync_on_cpp+1)) || true
    /usr/bin/grep -qx "${legacy}" "${WORK_DIR}/off_sync.syms" && sync_off_cpp=$((sync_off_cpp+1)) || true
    a_cj=$(awk -v s="${cj_sym}" '$1==s {print $2; exit}' "${WORK_DIR}/on.symtab.addrs")
    a_lg=$(awk -v s="${legacy}" '$1==s {print $2; exit}' "${WORK_DIR}/on.symtab.addrs")
    [[ -n "${a_cj}" && "${a_cj}" == "${a_lg}" ]] && sync_alias=$((sync_alias+1)) || true
done
echo "  C++ definitions: ON=${sync_on_cpp} OFF=${sync_off_cpp}; ON names at rt_sync addresses=${sync_alias}/${#RT_SYNC_LIVE_PAIRS[@]}"
test "${sync_on_cpp}" -eq 0
test "${sync_off_cpp}" -eq "${#RT_SYNC_LIVE_PAIRS[@]}"
test "${sync_alias}" -eq "${#RT_SYNC_LIVE_PAIRS[@]}"
sync_tu_on=$(find "${ON_BUILD}" -name 'Sync.cpp.o' -path '*CMakeFiles*' | wc -l)
sync_tu_off=$(find "${OFF_BUILD}" -name 'Sync.cpp.o' -path '*CMakeFiles*' | wc -l)
retire_cj=$(awk '$1=="_CN7rt_sync18syncLiveRetireDeadHv" {print $2; exit}' "${WORK_DIR}/on.symtab.addrs")
retire_c=$(awk '$1=="CJCJ_SyncRetireDead" {print $2; exit}' "${WORK_DIR}/on.symtab.addrs")
echo "  Sync.cpp.o: ON=${sync_tu_on} OFF=${sync_tu_off}; CJCJ_SyncRetireDead=${retire_c} rt_sync=${retire_cj}"
if [[ "${ON_HAS_SELFHOST_SCHED}" -ge 1 ]]; then test "${sync_tu_on}" -eq 0; fi
test "${sync_tu_off}" -eq 1
test -n "${retire_cj}"
test "${retire_c}" = "${retire_cj}"

echo "=== [1a-mutsig] Live signal/mutator cutover: Signal and Mutator objects vs rt_api ==="
# Demangled C++ helpers whose definitions the ON build compiles out.
MUTSIG_CPP_HELPERS=(
    "MapleRuntime::AdjustSignalMask("
    "MapleRuntime::MutatorManager::CarrierReaderSlot("
    "MapleRuntime::MutatorManager::ManagementReadersActive("
)
MUTSIG_OBJS=(Signal/CMakeFiles/*/SignalStack.cpp.o Signal/CMakeFiles/*/SignalUtils.cpp.o
    Mutator/CMakeFiles/*/Mutator.cpp.o Mutator/CMakeFiles/*/MutatorManager.cpp.o)
shopt -s nullglob
nm --defined-only "${ON_SO}" | awk 'NF==3 {print $3}' | sort > "${WORK_DIR}/on.symtab"
nm --defined-only "${OFF_SO}" | awk 'NF==3 {print $3}' | sort > "${WORK_DIR}/off.symtab"
mutsig_on=0; mutsig_off=0
for sym in "${RT_MUTATOR_SIG_EXPORTS[@]}"; do
    # Exactly one definition in ON, none in OFF.
    [[ "$(/usr/bin/grep -cx "${sym}" "${WORK_DIR}/on.symtab" || true)" == 1 ]] && mutsig_on=$((mutsig_on+1)) || true
    /usr/bin/grep -qx "${sym}" "${WORK_DIR}/off.symtab" && mutsig_off=$((mutsig_off+1)) || true
done
for arm in on off; do
    build="${ON_BUILD}"; [[ "${arm}" == off ]] && build="${OFF_BUILD}"
    : > "${WORK_DIR}/${arm}.mutsig.imports"; : > "${WORK_DIR}/${arm}.mutsig.defs"
    for pattern in "${MUTSIG_OBJS[@]}"; do
        # SignalStack.cpp is intentionally absent from the ON cutover.
        # shellcheck disable=SC2086
        objs=( ${build}/src/${pattern} )
        if [[ "${#objs[@]}" -eq 0 ]]; then
            [[ "${arm}" == on ]] && continue
            exit 1
        fi
        obj="${objs[0]}"
        nm -u "${obj}" | awk '$2 ~ /^_CN6rt_api/ {print $2}' > "${WORK_DIR}/obj.imports"
        cat "${WORK_DIR}/obj.imports" >> "${WORK_DIR}/${arm}.mutsig.imports"
        nm -C --defined-only "${obj}" >> "${WORK_DIR}/${arm}.mutsig.defs"
        [[ "${arm}" == off ]] || test -s "${WORK_DIR}/obj.imports"
    done
done
sort -u "${WORK_DIR}/on.mutsig.imports" > "${WORK_DIR}/on.mutsig.used"
printf '%s\n' "${RT_MUTATOR_SIG_EXPORTS[@]}" | sort > "${WORK_DIR}/mutsig.names"
mutsig_used=$(comm -12 "${WORK_DIR}/on.mutsig.used" "${WORK_DIR}/mutsig.names" | wc -l)
mutsig_off_imports=$(wc -l < "${WORK_DIR}/off.mutsig.imports")
mutsig_on_cpp=0; mutsig_off_cpp=0
for helper in "${MUTSIG_CPP_HELPERS[@]}"; do
    /usr/bin/grep -qF " T ${helper}" "${WORK_DIR}/on.mutsig.defs" && mutsig_on_cpp=$((mutsig_on_cpp+1)) || true
    /usr/bin/grep -qF " T ${helper}" "${WORK_DIR}/off.mutsig.defs" && mutsig_off_cpp=$((mutsig_off_cpp+1)) || true
done
echo "  rt_api definitions: ON=${mutsig_on}/${#RT_MUTATOR_SIG_EXPORTS[@]} OFF=${mutsig_off}; imported by Signal/Mutator objects: ON=${mutsig_used} OFF=${mutsig_off_imports}; C++ helper definitions: ON=${mutsig_on_cpp} OFF=${mutsig_off_cpp}/${#MUTSIG_CPP_HELPERS[@]}"
comm -13 "${WORK_DIR}/on.mutsig.used" "${WORK_DIR}/mutsig.names" | sed 's/^/  not imported by these four objects: /'
test "${mutsig_on}" -eq "${#RT_MUTATOR_SIG_EXPORTS[@]}"
test "${mutsig_off}" -eq 0
test "${mutsig_off_imports}" -eq 0
test "${mutsig_used}" -ge 10
test "${mutsig_on_cpp}" -eq 0
test "${mutsig_off_cpp}" -eq "${#MUTSIG_CPP_HELPERS[@]}"

if [[ "${ON_HAS_SELFHOST_SCHED}" -ge 1 ]]; then
echo "=== [1a-sched] Live CJThread/Netpoll/Timer/Signal cutover: libcangjie-thread.a + SignalStack.cpp + CjTimer.cpp vs rt_sched ==="
RT_SCHED_LIVE_PAIRS=(
    CJ_ScheduleNew:_CN8rt_sched20schedLiveScheduleNewHim
    CJ_ScheduleStart:_CN8rt_sched22schedLiveScheduleStartHv
    CJ_ScheduleStop:_CN8rt_sched21schedLiveScheduleStopHm
    CJ_CJThreadNew:_CN8rt_sched20schedLiveCJThreadNewHmmmmjjm
    CJ_CJThreadPark:_CN8rt_sched21schedLiveCJThreadParkHmjm
    CJ_CJThreadReady:_CN8rt_sched22schedLiveCJThreadReadyHm
    CJ_CJThreadResched:_CN8rt_sched16schedLiveReschedHv
    CJ_ProcessorWake:_CN8rt_sched22schedLiveProcessorWakeHmm
    CJ_WaitqueuePark:_CN8rt_sched22schedLiveWaitqueueParkHmlmmb
    CJ_SemaAcquire:_CN8rt_sched20schedLiveSemaAcquireHmb
    CJ_SchdpollAdd:_CN8rt_sched20schedLiveSchdpollAddHi
    CJ_SchdpollWait:_CN8rt_sched21schedLiveSchdpollWaitHmi
    CJ_TimerNew:_CN8rt_sched17schedLiveTimerNewHmmmm
    CJ_TimerSleep:_CN8rt_sched19schedLiveTimerSleepHl
    CJ_GScheduleManager:_CN8rt_sched17g_schedManagerAbiE
    sigaction:_CN8rt_sched18schedLiveSigactionHimm
    signal:_CN8rt_sched15schedLiveSignalHim
    sigprocmask:_CN8rt_sched20schedLiveSigprocmaskHimm
)
on_has_cjthread_a=0; [[ -f "${ON_BUILD}/runtime-staging/lib/libcangjie-thread.a" ]] && on_has_cjthread_a=1
off_has_cjthread_a=0; [[ -f "${OFF_BUILD}/runtime-staging/lib/libcangjie-thread.a" ]] && off_has_cjthread_a=1
on_has_sigstack_o=$(find "${ON_BUILD}" -name 'SignalStack.cpp.o' -path '*CMakeFiles*' | wc -l)
off_has_sigstack_o=$(find "${OFF_BUILD}" -name 'SignalStack.cpp.o' -path '*CMakeFiles*' | wc -l)
on_cjtimer_syms=$(nm --defined-only -g $(find "${ON_BUILD}" -name 'CjTimer.cpp.o' -path '*CMakeFiles*') | awk 'NF==3 && $2=="T" {print $3}' | wc -l)
sched_alias=0
for pair in "${RT_SCHED_LIVE_PAIRS[@]}"; do
    legacy="${pair%%:*}"; cj_sym="${pair#*:}"
    a_cj=$(awk -v s="${cj_sym}" '$1==s {print $2; exit}' "${WORK_DIR}/on.symtab.addrs")
    a_lg=$(awk -v s="${legacy}" '$1==s {print $2; exit}' "${WORK_DIR}/on.symtab.addrs")
    [[ -n "${a_cj}" && "${a_cj}" == "${a_lg}" ]] && sched_alias=$((sched_alias+1)) || true
done
echo "  libcangjie-thread.a: ON=${on_has_cjthread_a} OFF=${off_has_cjthread_a} | SignalStack.cpp.o: ON=${on_has_sigstack_o} OFF=${off_has_sigstack_o} | CjTimer.cpp.o T_syms: ON=${on_cjtimer_syms}"
echo "  ON scheduler/netpoll/timer/signal names at rt_sched addresses=${sched_alias}/${#RT_SCHED_LIVE_PAIRS[@]}"
test "${on_has_cjthread_a}" -eq 0
test "${off_has_cjthread_a}" -eq 1
test "${on_has_sigstack_o}" -eq 0
test "${off_has_sigstack_o}" -ge 1
test "${on_cjtimer_syms}" -eq 0
test "${sched_alias}" -eq "${#RT_SCHED_LIVE_PAIRS[@]}"
fi

echo "=== [1a-eh] Live EH cutover: every C++ object vs rt_eh ==="
# Weak definitions count too, so an inline copy in any object is caught.
cxx_syms() {
    find "$1/src" -name '*.cpp.o' -path '*CMakeFiles*' -print0 | xargs -0 nm --defined-only -g 2>/dev/null |
        awk 'NF==3 {print $3}' | sort -u
}
cxx_syms "${ON_BUILD}" > "${WORK_DIR}/on_cxx.syms"
cxx_syms "${OFF_BUILD}" > "${WORK_DIR}/off_cxx.syms"
eh_on_cpp=0; eh_off_cpp=0; eh_alias=0
for pair in "${RT_EH_FRAME_PAIRS[@]}"; do
    legacy="${pair%%:*}"; cj_sym="${pair#*:}"
    /usr/bin/grep -qx "${legacy}" "${WORK_DIR}/on_cxx.syms"  && eh_on_cpp=$((eh_on_cpp+1)) || true
    /usr/bin/grep -qx "${legacy}" "${WORK_DIR}/off_cxx.syms" && eh_off_cpp=$((eh_off_cpp+1)) || true
    a_cj=$(awk -v s="${cj_sym}" '$1==s {print $2; exit}' "${WORK_DIR}/on.symtab.addrs")
    a_lg=$(awk -v s="${legacy}" '$1==s {print $2; exit}' "${WORK_DIR}/on.symtab.addrs")
    [[ -n "${a_cj}" && "${a_cj}" == "${a_lg}" ]] && eh_alias=$((eh_alias+1)) || true
done
echo "  C++ definitions: ON=${eh_on_cpp} OFF=${eh_off_cpp}; ON names at rt_eh addresses=${eh_alias}/${#RT_EH_FRAME_PAIRS[@]}"
test "${eh_on_cpp}" -eq 0
test "${eh_off_cpp}" -eq "${#RT_EH_FRAME_PAIRS[@]}"
test "${eh_alias}" -eq "${#RT_EH_FRAME_PAIRS[@]}"

echo "=== [1a-loader] Live ObjectModel cutover: ObjectModel.dir objects vs rt_loader ==="
# Pairs come from the binding table the ON build was configured with.
mapfile -t RT_OBJECT_MODEL_PAIRS < <(sed -n \
    '/^set(CJCJ_SELFHOST_RT_OBJECT_MODEL_BINDINGS$/,/)$/s/^ *"\(.*\)")*$/\1/p' \
    "${SCRIPT_DIR}/../../src/CjcjSelfhost/CjcjSelfhost.cmake")
om_syms() {
    find "$1/src/ObjectModel" -name '*.cpp.o' -exec nm --defined-only {} + | awk 'NF==3 {print $3}' | sort -u
}
om_syms "${ON_BUILD}" > "${WORK_DIR}/on_om.syms"
om_syms "${OFF_BUILD}" > "${WORK_DIR}/off_om.syms"
om_on_cpp=0; om_off_cpp=0; om_alias=0
for pair in "${RT_OBJECT_MODEL_PAIRS[@]}"; do
    legacy="${pair%%:*}"; cj_sym="${pair#*:}"
    /usr/bin/grep -qx "${legacy}" "${WORK_DIR}/on_om.syms"  && om_on_cpp=$((om_on_cpp+1)) || true
    /usr/bin/grep -qx "${legacy}" "${WORK_DIR}/off_om.syms" && om_off_cpp=$((om_off_cpp+1)) || true
    a_cj=$(awk -v s="${cj_sym}" '$1==s {print $2; exit}' "${WORK_DIR}/on.symtab.addrs")
    a_lg=$(awk -v s="${legacy}" '$1==s {print $2; exit}' "${WORK_DIR}/on.symtab.addrs")
    [[ -n "${a_cj}" && "${a_cj}" == "${a_lg}" ]] && om_alias=$((om_alias+1)) || true
done
om_pkg_info=$(find "${ON_BUILD}/src/ObjectModel" -name 'PackageInfo.cpp.o' | wc -l)
test -e "${OFF_BUILD}/src/ObjectModel/CMakeFiles/ObjectModel.dir/PackageInfo.cpp.o"
echo "  C++ definitions: ON=${om_on_cpp} OFF=${om_off_cpp}; ON names at rt_loader addresses=${om_alias}/${#RT_OBJECT_MODEL_PAIRS[@]}; ON PackageInfo.cpp.o files=${om_pkg_info}"
test "${#RT_OBJECT_MODEL_PAIRS[@]}" -ge 45
test "${om_on_cpp}" -eq 0
test "${om_off_cpp}" -eq "${#RT_OBJECT_MODEL_PAIRS[@]}"
test "${om_alias}" -eq "${#RT_OBJECT_MODEL_PAIRS[@]}"
test "${om_pkg_info}" -eq 0

echo "=== [1a-loader-elf] Live CJFile metadata and generic TypeInfo fast map cutover ==="
mapfile -t RT_LOADER_ELF_PAIRS < <(sed -n \
    '/^set(CJCJ_SELFHOST_RT_LOADER_ELF_BINDINGS$/,/)$/s/^ *"\(.*\)")*$/\1/p' \
    "${SCRIPT_DIR}/../../src/CjcjSelfhost/CjcjSelfhost.cmake")
elf_syms() {
    { find "$1/src/Loader" -name '*.cpp.o' -print0
      find "$1/src/CMakeFiles" -name 'TypeInfoManager.cpp.o' -print0; } |
        xargs -0 nm --defined-only | awk 'NF==3 {print $3}' | sort -u
}
elf_syms "${ON_BUILD}" > "${WORK_DIR}/on_elf.syms"
elf_syms "${OFF_BUILD}" > "${WORK_DIR}/off_elf.syms"
elf_on_cpp=0; elf_off_cpp=0; elf_alias=0
for pair in "${RT_LOADER_ELF_PAIRS[@]}"; do
    legacy="${pair%%:*}"; cj_sym="${pair#*:}"
    /usr/bin/grep -qx "${legacy}" "${WORK_DIR}/on_elf.syms"  && elf_on_cpp=$((elf_on_cpp+1)) || true
    /usr/bin/grep -qx "${legacy}" "${WORK_DIR}/off_elf.syms" && elf_off_cpp=$((elf_off_cpp+1)) || true
    a_cj=$(awk -v s="${cj_sym}" '$1==s {print $2; exit}' "${WORK_DIR}/on.symtab.addrs")
    a_lg=$(awk -v s="${legacy}" '$1==s {print $2; exit}' "${WORK_DIR}/on.symtab.addrs")
    [[ -n "${a_cj}" && "${a_cj}" == "${a_lg}" ]] && elf_alias=$((elf_alias+1)) || true
done
elf_on_rec=$(/usr/bin/grep -c 'CJFile24RecordNativeMetaSections' "${WORK_DIR}/on_elf.syms" || true)
elf_off_rec=$(/usr/bin/grep -c 'CJFile24RecordNativeMetaSections' "${WORK_DIR}/off_elf.syms" || true)
echo "  C++ definitions: ON=${elf_on_cpp} OFF=${elf_off_cpp}; ON names at rt_loader addresses=${elf_alias}/${#RT_LOADER_ELF_PAIRS[@]}; CJFile::RecordNativeMetaSections ON=${elf_on_rec} OFF=${elf_off_rec}"
test "${#RT_LOADER_ELF_PAIRS[@]}" -ge 6
test "${elf_on_cpp}" -eq 0
test "${elf_off_cpp}" -eq "${#RT_LOADER_ELF_PAIRS[@]}"
test "${elf_alias}" -eq "${#RT_LOADER_ELF_PAIRS[@]}"
test "${elf_on_rec}" -eq 0
test "${elf_off_rec}" -eq 1

echo "=== [1a-loader-full] Live extension, enum, version and type-name metadata cutover ==="
full_table() {
    sed -n "/^set($1\$/,/)\$/p" "${SCRIPT_DIR}/../../src/CjcjSelfhost/CjcjSelfhost.cmake" | sed -n 's/^ *"\{0,1\}\(_[A-Za-z0-9_:]*\).*/\1/p'
}
mapfile -t RT_LOADER_FULL_PAIRS < <(full_table CJCJ_SELFHOST_RT_LOADER_FULL_BINDINGS)
mapfile -t RT_LOADER_FULL_LEAVES < <(full_table CJCJ_SELFHOST_RT_LOADER_FULL_LEAVES)
full_syms() {
    find "$1/src/Loader" "$1/src/ObjectModel" -name '*.cpp.o' -exec nm "$2" {} + | awk 'NF {print $NF}' | sort -u
}
full_syms "${ON_BUILD}" --defined-only > "${WORK_DIR}/on_full.syms"
full_syms "${OFF_BUILD}" --defined-only > "${WORK_DIR}/off_full.syms"
full_syms "${ON_BUILD}" --undefined-only > "${WORK_DIR}/on_full.undef"
full_syms "${OFF_BUILD}" --undefined-only > "${WORK_DIR}/off_full.undef"
full_on_cpp=0; full_off_cpp=0; full_alias=0; full_on_calls=0; full_off_calls=0
for pair in "${RT_LOADER_FULL_PAIRS[@]}"; do
    legacy="${pair%%:*}"; cj_sym="${pair##*:}"
    /usr/bin/grep -qx "${legacy}" "${WORK_DIR}/on_full.syms"  && full_on_cpp=$((full_on_cpp+1)) || true
    /usr/bin/grep -qx "${legacy}" "${WORK_DIR}/off_full.syms" && full_off_cpp=$((full_off_cpp+1)) || true
    a_cj=$(awk -v s="${cj_sym}" '$1==s {print $2; exit}' "${WORK_DIR}/on.symtab.addrs")
    a_lg=$(awk -v s="${legacy}" '$1==s {print $2; exit}' "${WORK_DIR}/on.symtab.addrs")
    [[ -n "${a_cj}" && "${a_cj}" == "${a_lg}" ]] && full_alias=$((full_alias+1)) || true
done
for leaf in "${RT_LOADER_FULL_LEAVES[@]}"; do
    /usr/bin/grep -qx "${leaf}" "${WORK_DIR}/on_full.undef"  && full_on_calls=$((full_on_calls+1)) || true
    /usr/bin/grep -qx "${leaf}" "${WORK_DIR}/off_full.undef" && full_off_calls=$((full_off_calls+1)) || true
done
echo "  C++ definitions: ON=${full_on_cpp} OFF=${full_off_cpp}; ON names at rt_loader addresses=${full_alias}/${#RT_LOADER_FULL_PAIRS[@]}; leaves referenced by C++ objects ON=${full_on_calls}/${#RT_LOADER_FULL_LEAVES[@]} OFF=${full_off_calls}"
test "${#RT_LOADER_FULL_PAIRS[@]}" -eq 4
test "${#RT_LOADER_FULL_LEAVES[@]}" -eq 6
test "${full_on_cpp}" -eq 0
test "${full_off_cpp}" -eq "${#RT_LOADER_FULL_PAIRS[@]}"
test "${full_alias}" -eq "${#RT_LOADER_FULL_PAIRS[@]}"
test "${full_on_calls}" -eq "${#RT_LOADER_FULL_LEAVES[@]}"
test "${full_off_calls}" -eq 0

echo "=== [1a-loader-layout] Live CJFile accessors and runtime type layout cutover ==="
mapfile -t RT_LOADER_LAYOUT_PAIRS < <(full_table CJCJ_SELFHOST_RT_LOADER_LAYOUT_BINDINGS)
mapfile -t RT_LOADER_LAYOUT_LEAVES < <(full_table CJCJ_SELFHOST_RT_LOADER_LAYOUT_LEAVES)
layout_syms() {
    { find "$1/src/Loader" -name '*.cpp.o' -print0
      find "$1/src/CMakeFiles" -name 'TypeInfoManager.cpp.o' -print0; } |
        xargs -0 nm "$2" | awk 'NF {print $NF}' | sort -u
}
for side in on off; do
    side_build="${ON_BUILD}"; [[ "${side}" == off ]] && side_build="${OFF_BUILD}"
    layout_syms "${side_build}" --defined-only > "${WORK_DIR}/${side}_layout.syms"
    layout_syms "${side_build}" --undefined-only > "${WORK_DIR}/${side}_layout.undef"
done
layout_on_cpp=0; layout_off_cpp=0; layout_alias=0; layout_on_calls=0; layout_off_calls=0
for pair in "${RT_LOADER_LAYOUT_PAIRS[@]}"; do
    legacy="${pair%%:*}"; cj_sym="${pair##*:}"
    /usr/bin/grep -qx "${legacy}" "${WORK_DIR}/on_layout.syms"  && layout_on_cpp=$((layout_on_cpp+1)) || true
    /usr/bin/grep -qx "${legacy}" "${WORK_DIR}/off_layout.syms" && layout_off_cpp=$((layout_off_cpp+1)) || true
    a_cj=$(awk -v s="${cj_sym}" '$1==s {print $2; exit}' "${WORK_DIR}/on.symtab.addrs")
    a_lg=$(awk -v s="${legacy}" '$1==s {print $2; exit}' "${WORK_DIR}/on.symtab.addrs")
    [[ -n "${a_cj}" && "${a_cj}" == "${a_lg}" ]] && layout_alias=$((layout_alias+1)) || true
done
for leaf in "${RT_LOADER_LAYOUT_LEAVES[@]}"; do
    /usr/bin/grep -qx "${leaf}" "${WORK_DIR}/on_layout.undef"  && layout_on_calls=$((layout_on_calls+1)) || true
    /usr/bin/grep -qx "${leaf}" "${WORK_DIR}/off_layout.undef" && layout_off_calls=$((layout_off_calls+1)) || true
done
layout_on_gci=$(/usr/bin/grep -c '^_ZN12MapleRuntime10TypeGCInfo' "${WORK_DIR}/on_layout.syms" || true)
layout_off_gci=$(/usr/bin/grep -c '^_ZN12MapleRuntime10TypeGCInfo' "${WORK_DIR}/off_layout.syms" || true)
echo "  C++ definitions: ON=${layout_on_cpp} OFF=${layout_off_cpp}; ON names at rt_loader addresses=${layout_alias}/${#RT_LOADER_LAYOUT_PAIRS[@]}"
echo "  leaves referenced by C++ objects: ON=${layout_on_calls}/${#RT_LOADER_LAYOUT_LEAVES[@]} OFF=${layout_off_calls}; TypeGCInfo definitions ON=${layout_on_gci} OFF=${layout_off_gci}"
test "${#RT_LOADER_LAYOUT_PAIRS[@]}" -eq 15
test "${#RT_LOADER_LAYOUT_LEAVES[@]}" -eq 13
test "${layout_on_cpp}" -eq 0
test "${layout_off_cpp}" -eq "${#RT_LOADER_LAYOUT_PAIRS[@]}"
test "${layout_alias}" -eq "${#RT_LOADER_LAYOUT_PAIRS[@]}"
test "${layout_on_calls}" -eq "${#RT_LOADER_LAYOUT_LEAVES[@]}"
test "${layout_off_calls}" -eq 0
test "${layout_on_gci}" -eq 0
test "${layout_off_gci}" -ge 3

echo "=== [1a-loader-objmodel] Live FieldInfo / MethodInfo / MObject cutover ==="
mapfile -t RT_LOADER_OBJMODEL_PAIRS < <(full_table CJCJ_SELFHOST_RT_LOADER_OBJMODEL_BINDINGS)
mapfile -t RT_LOADER_OBJMODEL_LEAVES < <(full_table CJCJ_SELFHOST_RT_LOADER_OBJMODEL_LEAVES)
objmodel_syms() { find "$1/src/ObjectModel" -name '*.cpp.o' -exec nm "$2" {} + | awk 'NF {print $NF}' | sort -u; }
for side in on off; do
    side_build="${ON_BUILD}"; [[ "${side}" == off ]] && side_build="${OFF_BUILD}"
    objmodel_syms "${side_build}" --defined-only > "${WORK_DIR}/${side}_objmodel.syms"
    objmodel_syms "${side_build}" --undefined-only > "${WORK_DIR}/${side}_objmodel.undef"
done
objmodel_on_cpp=0; objmodel_off_cpp=0; objmodel_alias=0; objmodel_on_calls=0; objmodel_off_calls=0
for pair in "${RT_LOADER_OBJMODEL_PAIRS[@]}"; do
    legacy="${pair%%:*}"; cj_sym="${pair##*:}"
    /usr/bin/grep -qx "${legacy}" "${WORK_DIR}/on_objmodel.syms"  && objmodel_on_cpp=$((objmodel_on_cpp+1)) || true
    /usr/bin/grep -qx "${legacy}" "${WORK_DIR}/off_objmodel.syms" && objmodel_off_cpp=$((objmodel_off_cpp+1)) || true
    a_cj=$(awk -v s="${cj_sym}" '$1==s {print $2; exit}' "${WORK_DIR}/on.symtab.addrs")
    a_lg=$(awk -v s="${legacy}" '$1==s {print $2; exit}' "${WORK_DIR}/on.symtab.addrs")
    [[ -n "${a_cj}" && "${a_cj}" == "${a_lg}" ]] && objmodel_alias=$((objmodel_alias+1)) || true
done
for leaf in "${RT_LOADER_OBJMODEL_LEAVES[@]}"; do
    /usr/bin/grep -qx "${leaf}" "${WORK_DIR}/on_objmodel.undef"  && objmodel_on_calls=$((objmodel_on_calls+1)) || true
    /usr/bin/grep -qx "${leaf}" "${WORK_DIR}/off_objmodel.undef" && objmodel_off_calls=$((objmodel_off_calls+1)) || true
done
objmodel_on_files=$(find "${ON_BUILD}/src/ObjectModel" -name '*.cpp.o' -printf '%f\n' | LC_ALL=C sort | tr '\n' ' ')
objmodel_off_files=$(find "${OFF_BUILD}/src/ObjectModel" -name '*.cpp.o' -printf '%f\n' | LC_ALL=C sort | tr '\n' ' ')
echo "  C++ definitions: ON=${objmodel_on_cpp} OFF=${objmodel_off_cpp}; ON names at rt_loader addresses=${objmodel_alias}/${#RT_LOADER_OBJMODEL_PAIRS[@]}"
echo "  leaves referenced by C++ objects: ON=${objmodel_on_calls}/${#RT_LOADER_OBJMODEL_LEAVES[@]} OFF=${objmodel_off_calls}"
echo "  ObjectModel objects ON : ${objmodel_on_files}"
echo "  ObjectModel objects OFF: ${objmodel_off_files}"
test "${#RT_LOADER_OBJMODEL_PAIRS[@]}" -eq 2
test "${#RT_LOADER_OBJMODEL_LEAVES[@]}" -eq 10
test "${objmodel_on_cpp}" -eq 0
test "${objmodel_off_cpp}" -eq "${#RT_LOADER_OBJMODEL_PAIRS[@]}"
test "${objmodel_alias}" -eq "${#RT_LOADER_OBJMODEL_PAIRS[@]}"
test "${objmodel_on_calls}" -eq "${#RT_LOADER_OBJMODEL_LEAVES[@]}"
test "${objmodel_off_calls}" -eq 0
test "${objmodel_on_files}" == "FieldInfo.cpp.o MClass.cpp.o MObject.cpp.o MethodInfo.cpp.o "
test "${objmodel_off_files}" == "FieldInfo.cpp.o MClass.cpp.o MFunc.cpp.o MObject.cpp.o MethodInfo.cpp.o PackageInfo.cpp.o "

echo "=== [1a-zgc] Live ZGC heap hot paths: Heap objects vs rt_zgc ==="
zgc_refs() {
    find "$1" -path '*CMakeFiles*' -name '*.cpp.o' -path '*/Heap/*' -exec nm -u {} + 2>/dev/null |
        awk '$1=="U" && $2 ~ /^CJCJ_Z/ {print $2}' | sort -u
}
zgc_on_refs=$(zgc_refs "${ON_BUILD}" | wc -l)
zgc_off_refs=$(zgc_refs "${OFF_BUILD}" | wc -l)
zgc_known_on=$(comm -12 <(zgc_refs "${ON_BUILD}") <(for pair in "${RT_ZGC_LIVE_PAIRS[@]}"; do printf '%s\n' "${pair%%:*}"; done | sort -u) | wc -l)
zgc_unknown_on=$(comm -23 <(zgc_refs "${ON_BUILD}") <(for pair in "${RT_ZGC_LIVE_PAIRS[@]}"; do printf '%s\n' "${pair%%:*}"; done | sort -u) | wc -l)
zgc_alias=0
for pair in "${RT_ZGC_LIVE_PAIRS[@]}"; do
    a_c=$(awk -v s="${pair%%:*}" '$1==s {print $2; exit}' "${WORK_DIR}/on.symtab.addrs")
    a_cj=$(awk -v s="${pair#*:}" '$1==s {print $2; exit}' "${WORK_DIR}/on.symtab.addrs")
    [[ -n "${a_cj}" && "${a_cj}" == "${a_c}" ]] && zgc_alias=$((zgc_alias+1)) || true
done
echo "  C++ imports: ON=${zgc_on_refs} (known=${zgc_known_on}) OFF=${zgc_off_refs}; at rt_zgc addresses=${zgc_alias}/${#RT_ZGC_LIVE_PAIRS[@]}"
test "${zgc_on_refs}" -gt 3
test "${zgc_known_on}" -eq "${zgc_on_refs}"
test "${zgc_unknown_on}" -eq 0
test "${zgc_off_refs}" -eq 0
test "${zgc_alias}" -eq "${#RT_ZGC_LIVE_PAIRS[@]}"

echo "=== [1a-zgc-cycle] Allocation and safepoint requests: all C++ objects vs rt_zgc_cycle ==="
cxx_syms() {
    find "$1/src" -path '*CMakeFiles*' -name '*.cpp.o' -exec nm "$2" {} + 2>/dev/null | awk 'NF>=2 {print $NF}' | sort -u
}
cxx_syms "${ON_BUILD}" --undefined-only > "${WORK_DIR}/on.cxx.undef"
cxx_syms "${ON_BUILD}" --defined-only > "${WORK_DIR}/on.cxx.def"
cxx_syms "${OFF_BUILD}" --undefined-only > "${WORK_DIR}/off.cxx.undef"
cxx_syms "${OFF_BUILD}" --defined-only > "${WORK_DIR}/off.cxx.def"
for pair in "${RT_ZGC_CYCLE_LIVE_PAIRS[@]}"; do
    c_sym="${pair%%:*}"
    [[ "${pair#*:}" == _CN12rt_zgc_cycle* ]]
    grep -qx "${c_sym}" "${WORK_DIR}/on.cxx.undef"
    ! grep -qx "${c_sym}" "${WORK_DIR}/on.cxx.def" || exit 1
    ! grep -qx "${c_sym}" "${WORK_DIR}/off.cxx.undef" || exit 1
done
# The C++ bodies these entries replace are compiled into OFF only.
for cxx in AllocBuffer14AllocateInTLABEm; do
    grep -q "${cxx}" "${WORK_DIR}/off.cxx.def"
    ! grep -q "${cxx}" "${WORK_DIR}/on.cxx.def" || exit 1
done
echo "  ${#RT_ZGC_CYCLE_LIVE_PAIRS[@]} entries: imported by C++ in ON, defined by no C++ object, absent from OFF"
echo "=== [1a-zgc-cycle] ZRelocate and ZPageAllocator objects vs rt_zgc_cycle ==="
# <object> <symbol prefix> <expected imports>: ON imports every entry from rt_zgc_cycle, OFF imports none,
# and no C++ object in either build defines one.
for spec in zRelocate:CJCJ_ZRelocate:3 zPageAllocator:CJCJ_ZPa:6 zRelocationSetSelector:CJCJ_ZCycle:1 \
        zMarkStack:CJCJ_ZCycle:2 zHeuristics:CJCJ_ZCycle:5 zStat:CJCJ_ZCycle:1 \
        zReferenceProcessor:CJCJ_ZRoots:9 zStackWatermark:CJCJ_ZRoots:4 zThreadLocalData:CJCJ_ZRoots:1; do
    IFS=: read -r cyc_obj cyc_prefix cyc_want <<< "${spec}"
    for cyc_arm in "${ON_BUILD}:${cyc_want}" "${OFF_BUILD}:0"; do
        cyc_file=$(find "${cyc_arm%:*}" -path '*CMakeFiles*' -name "${cyc_obj}.cpp.o" | sort | head -n 1)
        test -n "${cyc_file}"
        cyc_got=$(nm -u "${cyc_file}" | awk -v p="^${cyc_prefix}" '$2 ~ p' | sort -u | wc -l)
        cyc_def=$(find "${cyc_arm%:*}" -path '*CMakeFiles*' -name '*.cpp.o' -exec nm --defined-only {} + 2>/dev/null |
            awk -v p="^${cyc_prefix}" '$3 ~ p' | wc -l)
        echo "  ${cyc_obj}.cpp.o: imports=${cyc_got} (want ${cyc_arm##*:}) C++ definitions=${cyc_def} [${cyc_arm%:*}]"
        test "${cyc_got}" -eq "${cyc_arm##*:}"
        test "${cyc_def}" -eq 0
    done
done

echo "=== [1b] Disassembly proof of pure-Cangjie exports inside ON libcangjie-runtime.so ==="
"${OBJDUMP}" -d "${ON_SO}" | awk '/<_CN6rt_obj16rtObjGetObjClassHPu>:/,/^$/'
"${OBJDUMP}" -d "${ON_SO}" | awk '/<_CN9rt_loader25loaderGetTypeInfoModifierHPu>:/{p=1;n=0} p{if(++n<=25) print} /^$/{if(p) p=0}'
"${OBJDUMP}" -d "${ON_SO}" | awk '/<_CN9rt_loader22funcDescDecodeAtOffsetHmjPhl>:/{p=1;n=0} p{if(++n<=20) print} /^$/{if(p) p=0}'
"${OBJDUMP}" -d "${ON_SO}" | awk '/<_CN5rt_eh10ehScanLsdaHPhmmmPmPm>:/{p=1;n=0} p{if(++n<=25) print} /^$/{if(p) p=0}'
"${OBJDUMP}" -d "${ON_SO}" | awk '/<_CN6rt_obj24rtStackMapDecodePrologueHPhPjPjj>:/{p=1;n=0} p{if(++n<=20) print} /^$/{if(p) p=0}'

echo "=== [2] Live Zero-FFI 4-Package Pure-Cangjie ABI Caller (ZERO foreign func, ZERO @C) ==="
PURE_SRC="${SCRIPT_DIR}/pure_cjabi_caller.cj"
ON_SO_DIR="$(dirname "${ON_SO}")"
OFF_SO_DIR="$(dirname "${OFF_SO}")"

foreign_hits=$(/usr/bin/grep -cE '^[[:space:]]*foreign[[:space:]]+func|^[[:space:]]*@C\b' "${PURE_SRC}" || true)
echo "  pure_cjabi_caller.cj foreign_func_or_atC_count=${foreign_hits}"
test "${foreign_hits}" -eq 0

PURE_O0="${WORK_DIR}/pure_cjabi_o0"
PURE_O2="${WORK_DIR}/pure_cjabi_o2"
mkdir -p "${WORK_DIR}/o0_temps" "${WORK_DIR}/o2_temps"
LD_LIBRARY_PATH="${ON_SO_DIR}:${HOST_SDK_DIR}/runtime/lib/linux_x86_64_cjnative:${HOST_SDK_DIR}/third_party/llvm/lib" \
    CANGJIE_HOME="${HOST_SDK_DIR}" \
    "${HOST_CJC}" -O0 --import-path "${ON_MOD_DIR}" -L "${ON_SO_DIR}" \
    --save-temps="${WORK_DIR}/o0_temps" "${PURE_SRC}" -o "${PURE_O0}"
LD_LIBRARY_PATH="${ON_SO_DIR}:${HOST_SDK_DIR}/runtime/lib/linux_x86_64_cjnative:${HOST_SDK_DIR}/third_party/llvm/lib" \
    CANGJIE_HOME="${HOST_SDK_DIR}" \
    "${HOST_CJC}" -O2 --import-path "${ON_MOD_DIR}" -L "${ON_SO_DIR}" \
    --save-temps="${WORK_DIR}/o2_temps" "${PURE_SRC}" -o "${PURE_O2}"

O0_ASM="${WORK_DIR}/o0_temps/pure_cjabi_caller.s"
O2_ASM="${WORK_DIR}/o2_temps/pure_cjabi_caller.s"
o0_dyn_rtobj=$(nm -D -u "${PURE_O0}" | /usr/bin/grep -c '_CN6rt_obj' || true)
o0_dyn_rtsync=$(nm -D -u "${PURE_O0}" | /usr/bin/grep -c '_CN7rt_sync' || true)
o0_dyn_rtloader=$(nm -D -u "${PURE_O0}" | /usr/bin/grep -c '_CN9rt_loader' || true)
o0_dyn_rteh=$(nm -D -u "${PURE_O0}" | /usr/bin/grep -c '_CN5rt_eh' || true)
o0_bad_stubs=$(awk '/^_CN7default14probeClassPredHPu:/,/^	\.size/' "${O0_ASM}" | /usr/bin/grep -cE 'CJ_MCC_C2NStub|CalleeSaved|CJ_MCC_IsClass' || true)
o0_sleep_bad=$(awk '/^_CN7default14probeSyncSleepHl:/,/^	\.size/' "${O0_ASM}" | /usr/bin/grep -cE 'CJ_MCC_C2NStub|CalleeSaved|CJ_MRT_Sleep' || true)
o2_bad_stubs=$(awk '/^_CN7default14probeClassPredHPu:/,/^	\.size/' "${O2_ASM}" | /usr/bin/grep -cE 'CJ_MCC_C2NStub|CalleeSaved|CJ_MCC_IsClass|callq' || true)
echo "  pure_cjabi_o0 dynamic imports: rt_obj=${o0_dyn_rtobj} rt_sync=${o0_dyn_rtsync} rt_loader=${o0_dyn_rtloader} rt_eh=${o0_dyn_rteh}"
echo "  bad_stubs: o0_class=${o0_bad_stubs} o0_sleep=${o0_sleep_bad} o2_class=${o2_bad_stubs}"
test "${o0_dyn_rtobj}" -ge 7
test "${o0_dyn_rtsync}" -ge 10
test "${o0_dyn_rtloader}" -ge 16
test "${o0_dyn_rteh}" -ge 9
test "${o0_bad_stubs}" -eq 0
test "${o0_sleep_bad}" -eq 0
test "${o2_bad_stubs}" -eq 0

for bin in "${PURE_O0}" "${PURE_O2}"; do
    LD_DEBUG=libs LD_LIBRARY_PATH="${ON_SO_DIR}:${SDK_DIR}/runtime/lib/linux_x86_64_cjnative" \
        "${bin}" >"${WORK_DIR}/$(basename "${bin}").out" 2>"${WORK_DIR}/$(basename "${bin}").ld"
    /usr/bin/grep -q "calling init: ${ON_SO}" "${WORK_DIR}/$(basename "${bin}").ld"
    /usr/bin/grep -q "PURE_CJABI_CALLER_8PKG_ALL11_PASS: OK" "${WORK_DIR}/$(basename "${bin}").out"
    echo "  live $(basename "${bin}"): rc=0 $(cat "${WORK_DIR}/$(basename "${bin}").out")"
done

echo "=== [3] Live E2E native execution (cjc self-host + 6-part E2E suite, N=3 A/B) ==="
E2E_SRC="${SCRIPT_DIR}/e2e_suite.cj"
E2E_BIN="${WORK_DIR}/e2e_suite"

LD_DEBUG=libs LD_PRELOAD="${ON_SO}" \
    LD_LIBRARY_PATH="${ON_SO_DIR}:${HOST_SDK_DIR}/runtime/lib/linux_x86_64_cjnative:${HOST_SDK_DIR}/third_party/llvm/lib" \
    CANGJIE_HOME="${HOST_SDK_DIR}" \
    "${HOST_CJC}" -O2 "${E2E_SRC}" -o "${E2E_BIN}" 2>"${WORK_DIR}/cjc_ld.log"
cjc_loaded=$(/usr/bin/grep -m1 "calling init: ${ON_SO}" "${WORK_DIR}/cjc_ld.log" || true)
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
        /usr/bin/grep -q "calling init: ${so_path}" "${WORK_DIR}/${arm}_${i}.ld"
        /usr/bin/grep -q "E2E_6_TYPES: OK" "${WORK_DIR}/${arm}_${i}.out"
        echo "  arm=${arm} run=${i} rc=0 wall_ms=${ms} $(/usr/bin/grep E2E_5_EH "${WORK_DIR}/${arm}_${i}.out")"
    done
done

echo "=== [4] 4-Subsystem Surgical Red-to-Green mutation proof (rt_obj + rt_sync + rt_eh + rt_loader) ==="
RT_OBJ_FILE="${CJCJ_RT_DIR}/packages/rt_obj/object_header.cj"
RT_SYNC_FILE="${CJCJ_RT_DIR}/packages/rt_sync/src/sync_primitives.cj"
RT_EH_FILE="${CJCJ_RT_DIR}/packages/rt_eh/src/stack_unwind.cj"
RT_FRAME_FILE="${CJCJ_RT_DIR}/packages/rt_eh/src/frame_unwind.cj"
RT_LOADER_FILE="${CJCJ_RT_DIR}/packages/rt_loader/src/func_desc.cj"
RT_SCHED_FILE="${CJCJ_RT_DIR}/packages/rt_sched/sched_live.cj"
PRE_OBJ_SHA=$(sha256sum "${RT_OBJ_FILE}" | awk '{print $1}')
PRE_SYNC_SHA=$(sha256sum "${RT_SYNC_FILE}" | awk '{print $1}')
PRE_FRAME_SHA=$(sha256sum "${RT_FRAME_FILE}" | awk '{print $1}')
PRE_EH_SHA=$(sha256sum "${RT_EH_FILE}" | awk '{print $1}')
PRE_LOADER_SHA=$(sha256sum "${RT_LOADER_FILE}" | awk '{print $1}')
PRE_SCHED_SHA=$(sha256sum "${RT_SCHED_FILE}" | awk '{print $1}')
cp -a "${RT_OBJ_FILE}" "${WORK_DIR}/object_header.cj.bak"
cp -a "${RT_SYNC_FILE}" "${WORK_DIR}/sync_primitives.cj.bak"
cp -a "${RT_EH_FILE}" "${WORK_DIR}/stack_unwind.cj.bak"
cp -a "${RT_FRAME_FILE}" "${WORK_DIR}/frame_unwind.cj.bak"
cp -a "${RT_LOADER_FILE}" "${WORK_DIR}/func_desc.cj.bak"
cp -a "${RT_SCHED_FILE}" "${WORK_DIR}/sched_live.cj.bak"
restore_all() {
    cp "${WORK_DIR}/object_header.cj.bak" "${RT_OBJ_FILE}"
    cp "${WORK_DIR}/sync_primitives.cj.bak" "${RT_SYNC_FILE}"
    cp "${WORK_DIR}/stack_unwind.cj.bak" "${RT_EH_FILE}"
    cp "${WORK_DIR}/frame_unwind.cj.bak" "${RT_FRAME_FILE}"
    cp "${WORK_DIR}/func_desc.cj.bak" "${RT_LOADER_FILE}"
    cp "${WORK_DIR}/sched_live.cj.bak" "${RT_SCHED_FILE}"
}
trap 'restore_all; relink_on_so >/dev/null 2>&1 || true; rm -rf "${WORK_DIR}"' EXIT

relink_on_so() {
    ninja -C "${ON_BUILD}" -j2 cjcj-selfhost-objects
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
open(p, "w").write(s[:i + len(needle)] + "    let _ = kind; return false // R2G_MUTATION" + s[j:])
PYEOF
relink_on_so

set +e
LD_LIBRARY_PATH="${ON_SO_DIR}:${SDK_DIR}/runtime/lib/linux_x86_64_cjnative" "${PURE_O0}" >"${WORK_DIR}/r2g1_pure.out" 2>&1; r1_pure=$?
LD_LIBRARY_PATH="${ON_SO_DIR}:${SDK_DIR}/runtime/lib/linux_x86_64_cjnative" "${E2E_BIN}" >"${WORK_DIR}/r2g1_on.out" 2>&1; r1_on=$?
LD_LIBRARY_PATH="${OFF_SO_DIR}:${SDK_DIR}/runtime/lib/linux_x86_64_cjnative" "${E2E_BIN}" >"${WORK_DIR}/r2g1_off.out" 2>&1; r1_off=$?
set -e
echo "  R2G-1 (rt_obj)    RED: pure_o0_rc=${r1_pure} ($(head -n 1 "${WORK_DIR}/r2g1_pure.out")) | e2e_ON_rc=${r1_on} | e2e_OFF_rc=${r1_off}"
test "${r1_pure}" -ne 0
/usr/bin/grep -q "FAIL: rtObjIsClass" "${WORK_DIR}/r2g1_pure.out"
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
echo "  R2G-2 (rt_sync)   RED: pure_o0_rc=${r2_pure} ($(head -n 1 "${WORK_DIR}/r2g2_pure.out"))"
test "${r2_pure}" -eq 22
/usr/bin/grep -q "FAIL: syncMutexTryLock" "${WORK_DIR}/r2g2_pure.out"
cp "${WORK_DIR}/sync_primitives.cj.bak" "${RT_SYNC_FILE}"

# R2G-3: Mutate rt_eh.ehScanLsda -> force uncaught (proves EhTable.cpp routes live throw/catch through pure-Cangjie rt_eh!)
python3 - "${RT_EH_FILE}" <<'PYEOF'
import sys
p = sys.argv[1]
s = open(p).read()
old = "    return res.isCaught\n}"
assert old in s
open(p, "w").write(s.replace(old, "    let _ = res; return false // R2G_MUTATION\n}", 1))
PYEOF
relink_on_so

set +e
LD_LIBRARY_PATH="${ON_SO_DIR}:${SDK_DIR}/runtime/lib/linux_x86_64_cjnative" "${E2E_BIN}" >"${WORK_DIR}/r2g3_on.out" 2>&1; r3_on=$?
LD_LIBRARY_PATH="${OFF_SO_DIR}:${SDK_DIR}/runtime/lib/linux_x86_64_cjnative" "${E2E_BIN}" >"${WORK_DIR}/r2g3_off.out" 2>&1; r3_off=$?
set -e
r3_on_eh=$(/usr/bin/grep -c "E2E_5_EH: OK" "${WORK_DIR}/r2g3_on.out" || true)
r3_off_eh=$(/usr/bin/grep -c "E2E_5_EH: OK" "${WORK_DIR}/r2g3_off.out" || true)
echo "  R2G-3 (rt_eh)     RED: e2e_ON_rc=${r3_on} ON_E2E_5_EH_OK=${r3_on_eh} (uncaught throw, E2E_1..4 still OK) | e2e_OFF_rc=${r3_off} OFF_E2E_5_EH_OK=${r3_off_eh}"
/usr/bin/grep -q "E2E_4_THREADS: OK" "${WORK_DIR}/r2g3_on.out"
test "${r3_on_eh}" -eq 0
test "${r3_off_eh}" -eq 1
test "${r3_off}" -eq 0
cp "${WORK_DIR}/stack_unwind.cj.bak" "${RT_EH_FILE}"

# R2G-4: Mutate rt_loader.funcDescDecodeAtOffset -> return 0 (proves MFunc.cpp stack-trace stringpool decode routes through pure-Cangjie rt_loader!)
python3 - "${RT_LOADER_FILE}" <<'PYEOF'
import sys
p = sys.argv[1]
s = open(p).read()
old = "    return res.len\n}"
assert old in s
open(p, "w").write(s.replace(old, "    let _ = res; return 0 // R2G_MUTATION\n}", 1))
PYEOF
relink_on_so

set +e
LD_LIBRARY_PATH="${ON_SO_DIR}:${SDK_DIR}/runtime/lib/linux_x86_64_cjnative" "${E2E_BIN}" >"${WORK_DIR}/r2g4_on.out" 2>&1; r4_on=$?
LD_LIBRARY_PATH="${OFF_SO_DIR}:${SDK_DIR}/runtime/lib/linux_x86_64_cjnative" "${E2E_BIN}" >"${WORK_DIR}/r2g4_off.out" 2>&1; r4_off=$?
set -e
echo "  R2G-4 (rt_loader) RED: e2e_ON_rc=${r4_on} ($(/usr/bin/grep 'FAIL: eh' "${WORK_DIR}/r2g4_on.out" || true)) | e2e_OFF_rc=${r4_off}"
test "${r4_on}" -eq 9
/usr/bin/grep -q "E2E_4_THREADS: OK" "${WORK_DIR}/r2g4_on.out"
/usr/bin/grep -q "FAIL: eh .* frameDecoded=false" "${WORK_DIR}/r2g4_on.out"
test "${r4_off}" -eq 0
cp "${WORK_DIR}/func_desc.cj.bak" "${RT_LOADER_FILE}"

if [[ "${ON_HAS_SELFHOST_SCHED}" -ge 1 ]]; then
# R2G-5: Mutate rt_sched.schedLiveCJThreadNewWithCreator -> return 0 (proves live spawn routes through pure-Cangjie rt_sched!)
python3 - "${RT_SCHED_FILE}" <<'PYEOF'
import sys
p = sys.argv[1]
s = open(p).read()
needle = "    return schedLiveCJThreadNewCore(sch, attr, fnPtr, argStart, argSize, rootColor, ip, funcStart, funcDesc, 0u64)\n"
assert needle in s
open(p, "w").write(s.replace(needle, "    let _ = (sch, attr, fnPtr, argStart, argSize, rootColor, ip, funcStart, funcDesc); return 0u64 // R2G_MUTATION\n", 1))
PYEOF
relink_on_so

set +e
LD_LIBRARY_PATH="${ON_SO_DIR}:${SDK_DIR}/runtime/lib/linux_x86_64_cjnative" timeout 10 "${E2E_BIN}" >"${WORK_DIR}/r2g5_on.out" 2>&1; r5_on=$?
LD_LIBRARY_PATH="${OFF_SO_DIR}:${SDK_DIR}/runtime/lib/linux_x86_64_cjnative" timeout 10 "${E2E_BIN}" >"${WORK_DIR}/r2g5_off.out" 2>&1; r5_off=$?
set -e
r5_on_thr=$(/usr/bin/grep -c "E2E_4_THREADS: OK" "${WORK_DIR}/r2g5_on.out" || true)
echo "  R2G-5 (rt_sched)  RED: e2e_ON_rc=${r5_on} ON_E2E_4_THREADS_OK=${r5_on_thr} | e2e_OFF_rc=${r5_off}"
test "${r5_on}" -ne 0
test "${r5_on_thr}" -eq 0
test "${r5_off}" -eq 0
fi

cp "${WORK_DIR}/func_desc.cj.bak" "${RT_LOADER_FILE}"

# R2G-5: Mutate rt_eh.ehBeginCatch -> hand the handler no exception (proves live catch entry runs in rt_eh)
python3 - "${RT_FRAME_FILE}" <<'PYEOF'
import sys
p = sys.argv[1]
s = open(p).read()
old = "    return thrown\n}"
assert s.count(old) == 1
open(p, "w").write(s.replace(old, "    let _ = thrown; return 0u64 // R2G_MUTATION\n}"))
PYEOF
relink_on_so

set +e
LD_LIBRARY_PATH="${ON_SO_DIR}:${SDK_DIR}/runtime/lib/linux_x86_64_cjnative" "${E2E_BIN}" >"${WORK_DIR}/r2g5_on.out" 2>&1; r5_on=$?
LD_LIBRARY_PATH="${OFF_SO_DIR}:${SDK_DIR}/runtime/lib/linux_x86_64_cjnative" "${E2E_BIN}" >"${WORK_DIR}/r2g5_off.out" 2>&1; r5_off=$?
set -e
r5_on_eh=$(/usr/bin/grep -c "E2E_5_EH: OK" "${WORK_DIR}/r2g5_on.out" || true)
r5_off_eh=$(/usr/bin/grep -c "E2E_5_EH: OK" "${WORK_DIR}/r2g5_off.out" || true)
echo "  R2G-5 (rt_eh catch) RED: e2e_ON_rc=${r5_on} ON_E2E_5_EH_OK=${r5_on_eh} | e2e_OFF_rc=${r5_off} OFF_E2E_5_EH_OK=${r5_off_eh}"
test "${r5_on}" -ne 0
test "${r5_on_eh}" -eq 0
test "${r5_off_eh}" -eq 1
test "${r5_off}" -eq 0

restore_all
test "${PRE_FRAME_SHA}" = "$(sha256sum "${RT_FRAME_FILE}" | awk '{print $1}')"
POST_OBJ_SHA=$(sha256sum "${RT_OBJ_FILE}" | awk '{print $1}')
POST_SYNC_SHA=$(sha256sum "${RT_SYNC_FILE}" | awk '{print $1}')
POST_EH_SHA=$(sha256sum "${RT_EH_FILE}" | awk '{print $1}')
POST_LOADER_SHA=$(sha256sum "${RT_LOADER_FILE}" | awk '{print $1}')
POST_SCHED_SHA=$(sha256sum "${RT_SCHED_FILE}" | awk '{print $1}')
echo "  R2G restore: OBJ=${PRE_OBJ_SHA}==${POST_OBJ_SHA} | SYNC=${PRE_SYNC_SHA}==${POST_SYNC_SHA} | EH=${PRE_EH_SHA}==${POST_EH_SHA} | LOADER=${PRE_LOADER_SHA}==${POST_LOADER_SHA} | SCHED=${PRE_SCHED_SHA}==${POST_SCHED_SHA}"
test "${PRE_OBJ_SHA}" = "${POST_OBJ_SHA}"
test "${PRE_SYNC_SHA}" = "${POST_SYNC_SHA}"
test "${PRE_EH_SHA}" = "${POST_EH_SHA}"
test "${PRE_LOADER_SHA}" = "${POST_LOADER_SHA}"
test "${PRE_SCHED_SHA}" = "${POST_SCHED_SHA}"
relink_on_so

LD_LIBRARY_PATH="${ON_SO_DIR}:${SDK_DIR}/runtime/lib/linux_x86_64_cjnative" "${PURE_O0}" >"${WORK_DIR}/r2g_green_pure.out" 2>&1
LD_LIBRARY_PATH="${ON_SO_DIR}:${SDK_DIR}/runtime/lib/linux_x86_64_cjnative" "${E2E_BIN}" >"${WORK_DIR}/r2g_green_on.out" 2>&1
echo "  R2G GREEN: pure_o0_rc=0 ($(cat "${WORK_DIR}/r2g_green_pure.out")) | e2e_ON_rc=0 ($(/usr/bin/grep E2E_5_EH "${WORK_DIR}/r2g_green_on.out"))"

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
