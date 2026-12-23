// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

// stub need to be 16-byte aligned, so we should use (8 * even numbers)
#define CalleeSavedRegistersStubFrameSize           (12 * 8)
#define CalleeSavedRegistersStubFrameSize1           (14 * 8)

////////////////////////////////////////////////////////////////////////////////
// CalleeSavedRegistersStub simply forwards arguments passed by runtime, i.e., arguments for compiled method are passed
// according to C/C++ calling convention, which usually means efficiency.
////////////////////////////////////////////////////////////////////////////////
// the frame layout of stack(growing downwards) after CalleeSavedRegistersStub frame is built looks like:
//                 | ...          |
//                 | ra           | return address for the caller of CalleeSavedRegistersStub
// caller rbp  --> | rbp          |
//                 | ...          |
//                 | ra           |
//   stub rbp  --> | caller rbp   | <== CalleeSavedRegistersStub Start
// callee register | %r15         |
//                 | %r14         |
//                 | %r13         |
//                 | %r12         |
//                 | %rdi         |
//                 | %rsi         |
//                 | %rbx         |
// 16-byte aligned | null         | <==CalleeSavedRegistersStubFrameSize, CalleeSavedRegistersStub frame ends at here

    .macro CalleeSavedRegistersStub, funcName, funcNameStub
    .def    \funcNameStub;
    .scl    2;
    .type   32;
    .endef
    .globl \funcNameStub
    .p2align    4, 0x90
\funcNameStub:
.seh_proc \funcNameStub
    pushq   %rbp
    .seh_pushreg %rbp

    subq	$CalleeSavedRegistersStubFrameSize, %rsp
    .seh_stackalloc CalleeSavedRegistersStubFrameSize
    leaq	CalleeSavedRegistersStubFrameSize(%rsp), %rbp
    .seh_setframe %rbp, CalleeSavedRegistersStubFrameSize

    movq    %r15, -8(%rbp)
    .seh_savereg %r15, CalleeSavedRegistersStubFrameSize - 8
    movq    %r14, -16(%rbp)
    .seh_savereg %r14, CalleeSavedRegistersStubFrameSize - 16
    movq    %r13, -24(%rbp)
    .seh_savereg %r13, CalleeSavedRegistersStubFrameSize - 24
    movq    %r12, -32(%rbp)
    .seh_savereg %r12, CalleeSavedRegistersStubFrameSize - 32
    movq    %rdi, -40(%rbp)
    .seh_savereg %rdi, CalleeSavedRegistersStubFrameSize - 40
    movq    %rsi, -48(%rbp)
    .seh_savereg %rsi, CalleeSavedRegistersStubFrameSize - 48
    movq    %rbx, -56(%rbp)
    .seh_savereg %rbx, CalleeSavedRegistersStubFrameSize - 56
    .seh_endprologue

    callq   \funcName
    movq    %rax, -64(%rbp)

    callq   MRT_GetThreadLocalData
    movq    %rax, %r15

    movq    %rbp, %rcx
    xorl    %edx, %edx
    callq   MRT_CompleteWindowsExceptionReturn

    movq    -64(%rbp),  %rax
    movq    -16(%rbp), %r14
    movq    -24(%rbp), %r13
    movq    -32(%rbp), %r12
    movq    -40(%rbp), %rdi
    movq    -48(%rbp), %rsi
    movq    -56(%rbp), %rbx

    leaq    0(%rbp), %rsp
    popq    %rbp
    retq
    .seh_endproc
    .endm

.macro CalleeSavedRegistersStubWithMoreArgs, funcName, funcNameStub
    .def    \funcNameStub;
    .scl    2;
    .type   32;
    .endef
    .globl \funcNameStub
    .p2align    4, 0x90
\funcNameStub:
.seh_proc \funcNameStub
    pushq   %rbp
    .seh_pushreg %rbp

    subq	$CalleeSavedRegistersStubFrameSize1, %rsp
    .seh_stackalloc CalleeSavedRegistersStubFrameSize1
    leaq	CalleeSavedRegistersStubFrameSize1(%rsp), %rbp
    .seh_setframe %rbp, CalleeSavedRegistersStubFrameSize1


    movq    %r15, -8(%rbp)
    .seh_savereg %r15, CalleeSavedRegistersStubFrameSize1 - 8
    movq    %r14, -16(%rbp)
    .seh_savereg %r14, CalleeSavedRegistersStubFrameSize1 - 16
    movq    %r13, -24(%rbp)
    .seh_savereg %r13, CalleeSavedRegistersStubFrameSize1 - 24
    movq    %r12, -32(%rbp)
    .seh_savereg %r12, CalleeSavedRegistersStubFrameSize1 - 32
    movq    %rdi, -40(%rbp)
    .seh_savereg %rdi, CalleeSavedRegistersStubFrameSize1 - 40
    movq    %rsi, -48(%rbp)
    .seh_savereg %rsi, CalleeSavedRegistersStubFrameSize1 - 48
    movq    %rbx, -56(%rbp)
    .seh_savereg %rbx, CalleeSavedRegistersStubFrameSize1 - 56
    .seh_endprologue

    movq    0x30(%rbp), %rax
    movq    %rax, -80(%rbp)

    callq   \funcName
    movq    %rax, -64(%rbp)

    callq   MRT_GetThreadLocalData
    movq    %rax, %r15

    movq    %rbp, %rcx
    xorl    %edx, %edx
    callq   MRT_CompleteWindowsExceptionReturn

    movq    -64(%rbp),  %rax
    movq    -16(%rbp), %r14
    movq    -24(%rbp), %r13
    movq    -32(%rbp), %r12
    movq    -40(%rbp), %rdi
    movq    -48(%rbp), %rsi
    movq    -56(%rbp), %rbx

    leaq    0(%rbp), %rsp
    popq    %rbp
    retq
    .seh_endproc
    .endm

    .macro LocalRegionStub, funcName, funcNameStub
    .def    \funcNameStub;
    .scl    2;
    .type   32;
    .endef
    .globl \funcNameStub
    .p2align    4, 0x90
\funcNameStub:
.seh_proc \funcNameStub
    pushq   %rbp
    .seh_pushreg %rbp

    subq	$CalleeSavedRegistersStubFrameSize, %rsp
    .seh_stackalloc CalleeSavedRegistersStubFrameSize
    leaq	CalleeSavedRegistersStubFrameSize(%rsp), %rbp
    .seh_setframe %rbp, CalleeSavedRegistersStubFrameSize

    movq    %r15, -8(%rbp)
    .seh_savereg %r15, CalleeSavedRegistersStubFrameSize - 8
    movq    %r14, -16(%rbp)
    .seh_savereg %r14, CalleeSavedRegistersStubFrameSize - 16
    movq    %r13, -24(%rbp)
    .seh_savereg %r13, CalleeSavedRegistersStubFrameSize - 24
    movq    %r12, -32(%rbp)
    .seh_savereg %r12, CalleeSavedRegistersStubFrameSize - 32
    movq    %rdi, -40(%rbp)
    .seh_savereg %rdi, CalleeSavedRegistersStubFrameSize - 40
    movq    %rsi, -48(%rbp)
    .seh_savereg %rsi, CalleeSavedRegistersStubFrameSize - 48
    movq    %rbx, -56(%rbp)
    .seh_savereg %rbx, CalleeSavedRegistersStubFrameSize - 56
    .seh_endprologue

    // The caller's RBP is not its frame address on Win64; ask the unwinder.
    movq    %rbp, %rcx
    callq   MRT_GetStubCallerFrameAddress
    movq    %rax, %rcx
    callq   \funcName

    callq   MRT_GetThreadLocalData
    movq    %rax, %r15

    movq    -16(%rbp), %r14
    movq    -24(%rbp), %r13
    movq    -32(%rbp), %r12
    movq    -40(%rbp), %rdi
    movq    -48(%rbp), %rsi
    movq    -56(%rbp), %rbx

    leaq    0(%rbp), %rsp
    popq    %rbp
    retq
    .seh_endproc
    .endm

.global unwindPCForC2RStubStart
unwindPCForC2RStubStart:
    // These entries can raise after managed callbacks or a direct throw. On
    // Windows they need the same return bridge as allocating runtime calls.
    CalleeSavedRegistersStub MCC_ThrowException CJ_MCC_ThrowException
    CalleeSavedRegistersStub MCC_OnFinalizerCreated CJ_MCC_OnFinalizerCreated
    CalleeSavedRegistersStub MCC_ReferenceInvokeFinalize CJ_MCC_ReferenceInvokeFinalize
    CalleeSavedRegistersStub MCC_ReferenceWaitPending CJ_MCC_ReferenceWaitPending
    CalleeSavedRegistersStub MCC_PackageInitBegin CJ_MCC_PackageInitBegin
    CalleeSavedRegistersStub MCC_PackageInitComplete CJ_MCC_PackageInitComplete
    CalleeSavedRegistersStub MCC_PackageInitFail CJ_MCC_PackageInitFail
    CalleeSavedRegistersStub MCC_PackageInitAbort CJ_MCC_PackageInitAbort
CalleeSavedRegistersStub MCC_NewObject CJ_MCC_NewObject
CalleeSavedRegistersStub MCC_NewWeakRefObject CJ_MCC_NewWeakRefObject
CalleeSavedRegistersStub MCC_NewObjArray CJ_MCC_NewObjArray
CalleeSavedRegistersStub MCC_NewArray CJ_MCC_NewArray
CalleeSavedRegistersStub MCC_NewArray8 CJ_MCC_NewArray8
CalleeSavedRegistersStub MCC_NewArray16 CJ_MCC_NewArray16
CalleeSavedRegistersStub MCC_NewArray32 CJ_MCC_NewArray32
CalleeSavedRegistersStub MCC_NewArray64 CJ_MCC_NewArray64
CalleeSavedRegistersStub MCC_InvokeGCImpl CJ_MCC_InvokeGC
CalleeSavedRegistersStub MCC_FillInStackTraceImpl CJ_MCC_FillInStackTrace
    .global CJ_MCC_FillInStackTraceImpl
    .set CJ_MCC_FillInStackTraceImpl, CJ_MCC_FillInStackTrace
CalleeSavedRegistersStub MCC_StringDedupCanonicalImpl CJ_MCC_StringDedupCanonical
    .global CJ_MCC_StringDedupCanonicalImpl
    .set CJ_MCC_StringDedupCanonicalImpl, CJ_MCC_StringDedupCanonical
CalleeSavedRegistersStubWithMoreArgs MCC_DecodeStackTraceImpl CJ_MCC_DecodeStackTrace
CalleeSavedRegistersStub MCC_GetAllThreadSnapshotImpl CJ_MCC_GetAllThreadSnapshot
CalleeSavedRegistersStub MCC_GetCurrentThreadSnapshotImpl CJ_MCC_GetCurrentThreadSnapshot
CalleeSavedRegistersStub MCC_AcquireRawData CJ_MCC_AcquireRawData
CalleeSavedRegistersStub MRT_FutureWait CJ_MCC_FutureWait
CalleeSavedRegistersStub MCC_MutexLock CJ_MCC_MutexLock
CalleeSavedRegistersStub MCC_MutexLockSlowPath CJ_MCC_MutexLockSlowPath
CalleeSavedRegistersStub MCC_MonitorWait CJ_MCC_MonitorWait
CalleeSavedRegistersStub MCC_MultiConditionMonitorWait CJ_MCC_MultiConditionMonitorWait
CalleeSavedRegistersStub MRT_Sleep CJ_MRT_Sleep
CalleeSavedRegistersStub MRT_ThreadWait CJ_MRT_ThreadWait
CalleeSavedRegistersStub MRT_ThreadResumeAndWait CJ_MRT_ThreadResumeAndWait
CalleeSavedRegistersStub MRT_ThreadReady CJ_MRT_ThreadReady
CalleeSavedRegistersStub MCC_NewPinnedObject CJ_MCC_NewPinnedObject
CalleeSavedRegistersStub MCC_NewCJThread CJ_MCC_NewCJThread
CalleeSavedRegistersStub MCC_NewCJThreadNoReturn CJ_MCC_NewCJThreadNoReturn
CalleeSavedRegistersStub MCC_ApplyCJInstanceMethod CJ_MCC_ApplyCJInstanceMethod
CalleeSavedRegistersStub MCC_ApplyCJStaticMethod CJ_MCC_ApplyCJStaticMethod
CalleeSavedRegistersStub MCC_ApplyCJGenericInstanceMethod CJ_MCC_ApplyCJGenericInstanceMethod
CalleeSavedRegistersStub MCC_ApplyCJGenericStaticMethod CJ_MCC_ApplyCJGenericStaticMethod
CalleeSavedRegistersStub MCC_GetMethodAnnotations CJ_MCC_GetMethodAnnotations
CalleeSavedRegistersStub MCC_GetInstanceFieldAnnotations CJ_MCC_GetInstanceFieldAnnotations
CalleeSavedRegistersStub MCC_GetStaticFieldAnnotations CJ_MCC_GetStaticFieldAnnotations
CalleeSavedRegistersStub MCC_GetParameterAnnotations CJ_MCC_GetParameterAnnotations
CalleeSavedRegistersStub MCC_GetTypeInfoAnnotations CJ_MCC_GetTypeInfoAnnotations
CalleeSavedRegistersStub MCC_GetInstanceFieldValue CJ_MCC_GetInstanceFieldValue
CalleeSavedRegistersStub MCC_GetStaticFieldValue CJ_MCC_GetStaticFieldValue
CalleeSavedRegistersStub MCC_NewArrayGeneric CJ_MCC_NewArrayGeneric
CalleeSavedRegistersStub MCC_NewAndInitEnumTupleObject CJ_MCC_NewAndInitEnumTupleObject
CalleeSavedRegistersStub MCC_GetAssociatedValues CJ_MCC_GetAssociatedValues
CalleeSavedRegistersStub MCC_DumpCJHeapData CJ_MCC_DumpCJHeapData
    LocalRegionStub MCC_StartLocalRegion CJ_MCC_StartLocalRegion
    LocalRegionStub MCC_EndLocalRegion CJ_MCC_EndLocalRegion
    CalleeSavedRegistersStub MCC_NewLocalObject CJ_MCC_NewLocalObject
    CalleeSavedRegistersStub MCC_NewLocalFinalizer CJ_MCC_NewLocalFinalizer
    CalleeSavedRegistersStub MCC_NewLocalArray CJ_MCC_NewLocalArray
    CalleeSavedRegistersStub MCC_NewLocalObjArray CJ_MCC_NewLocalObjArray
    CalleeSavedRegistersStub MCC_NewLocalArray8 CJ_MCC_NewLocalArray8
    CalleeSavedRegistersStub MCC_NewLocalArray16 CJ_MCC_NewLocalArray16
    CalleeSavedRegistersStub MCC_NewLocalArray32 CJ_MCC_NewLocalArray32
    CalleeSavedRegistersStub MCC_NewLocalArray64 CJ_MCC_NewLocalArray64
    CalleeSavedRegistersStub MCC_NewLocalGenericObject CJ_MCC_NewLocalGenericObject
    CalleeSavedRegistersStub MCC_NewLocalGenericArray CJ_MCC_NewLocalGenericArray
    CalleeSavedRegistersStub MCC_NewLocalWeakRefObject CJ_MCC_NewLocalWeakRefObject
    CalleeSavedRegistersStub MCC_AddLocalFinalizer CJ_MCC_AddLocalFinalizer
    CalleeSavedRegistersStub MCC_RemoveLocalFinalizer CJ_MCC_RemoveLocalFinalizer


CalleeSavedRegistersStub MCC_LoadPackage CJ_MCC_LoadPackage
CalleeSavedRegistersStub MCC_GetSubPackages CJ_MCC_GetSubPackages
CalleeSavedRegistersStub MCC_StartCpuProfiling CJ_MCC_StartCpuProfiling
CalleeSavedRegistersStub MCC_StopCpuProfiling CJ_MCC_StopCpuProfiling
CalleeSavedRegistersStub MCC_SetReferenceMethods CJ_MCC_SetReferenceMethods
CalleeSavedRegistersStub MRT_PreInitializePackage CJ_MRT_PreInitializePackage
.global unwindPCForC2RStubEnd
unwindPCForC2RStubEnd:
