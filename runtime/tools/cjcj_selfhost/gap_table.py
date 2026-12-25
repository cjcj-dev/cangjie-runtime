#!/usr/bin/env python3
"""Build the exact consumer-demand vs cjcj-runtime gap table for the
libcangjie-runtime.so self-host cutover.

Inputs (all plain text, one symbol per line unless noted):
  demand   : runtime symbols that real consumers import
             (UND of every libcangjie-std-*.so + cjc + cjc-frontend, intersected
             with the runtime's dynamic exports)
  owner    : TSV <symbol>\t<object path> -- which C++ object defines it in the
             baseline build
  cjcj     : @C exports of /root/cj_build/cjcj-runtime (CJCJ_* prefixed)
  live     : symbols that the CJCJ_SELFHOST_RUNTIME=ON build defines from
             pure-Cangjie objects (optional; produced by verify_cutover.sh)

Output: markdown table on stdout + summary counts on stderr.
"""
import re
import sys

SUBSYSTEMS = [
    ("alloc", re.compile(r"New(Object|Array|ObjArray|Pinned|Generic|AndInitEnum|Local|WeakRef)|AcquireRawData|ReleaseRawData|LocalRegion|AllocatedLocal")),
    ("barrier", re.compile(r"Barrier|WriteRef|ReadRef|WriteStatic|ReadStatic|WriteStruct|ReadStruct|WriteGeneric|ReadGeneric|ReadWeakRef|MaybeLocalWrite|AssignGeneric|AssignLocal|ArrayCopy|AtomicCompareAndSwapReference|Atomic(Read|Write|Swap)Reference|g_cj")),
    ("gc", re.compile(r"InvokeGC|GCCount|GCFreedSize|GCTimeUs|HeapSize|SetGCThreshold|Finaliz|Reference(InvokeFinalize|WaitPending|NanoTime)|SetReferenceMethods|DumpCJHeapData|StringDedup")),
    ("safepoint/stack", re.compile(r"Safepoint|StackGrow|C2NStub|N2CStub|ExclusiveScope|CheckThreadLocalDataOffset|EnterBlockingSyscall|ExitBlockingSyscall")),
    ("eh/stacktrace", re.compile(r"Throw|Exception|StackTrace|ThreadSnapshot|ImplicitException")),
    ("sync", re.compile(r"Mutex|Monitor|WaitQueue|Sema|Future")),
    ("sched/cjthread", re.compile(r"CJThread|Schedule|Processor|Schdpoll|Timer|Sleep|CJThreadResched|GScheduleManager|GGetTlsFunc|GPageSize")),
    ("loader/init", re.compile(r"PackageInit|PreInitializePackage|LibraryOnLoad|LibraryUnLoad|RuntimeInit|RuntimeStart|FiniCJRuntime|CommandLineArgs|LoadPackage")),
    ("typeinfo/mtable", re.compile(r"MTable|UpdateVMT|GetOrCreateTypeInfo$|IsSubType|IsTupleTypeOf|GetObjClass|GetTypeForAny|MethodOuterTI|CreateExportHandle|ExportedRef|CrossAccessBarrier")),
    ("signal", re.compile(r"^signal$|^sigprocmask$|SignalHandler")),
    ("log/profiler", re.compile(r"Log|CpuProfiling|Trace")),
    ("reflection", re.compile(r".")),
]

# Symbols the selfhost build cuts over (tier T1). Kept in sync with
# runtime/src/CjcjSelfhost/cjcj_cutover.cj (verify_cutover.sh checks it).
# Functional equivalents that exist in cjcj-runtime rt_api, but whose
# subsystem (heap / mutator registry / safepoint) is still C++-owned, so
# they are not link-substitutable on their own (tier T2).
RT_API_EQUIV = {
    "CJ_MCC_NewObject": "CJCJ_MCC_NewObject",
    "CJ_MCC_NewArray": "CJCJ_MCC_NewArray",
    "CJ_MCC_GetObjClass": "CJCJ_MCC_GetObjClass",
    "CJ_MCC_IsSubType": "CJCJ_MCC_IsSubType",
    "CJ_MCC_LoadBarrierOnOopFieldPreloaded": "CJCJ_MCC_LoadBarrierOnOopFieldPreloaded",
    "CJ_MCC_StoreBarrierOnHeapField": "CJCJ_MCC_StoreBarrierOnHeapField",
    "CJ_MCC_WriteRefField": "CJCJ_MCC_WriteRefField",
    "CJ_MCC_ReadRefField": "CJCJ_MCC_ReadRefField",
    "CJ_MCC_InvokeGC": "CJCJ_MCC_InvokeGC",
    "CJ_MCC_GetAllocatedHeapSize": "CJCJ_MCC_GetAllocatedHeapSize",
    "CJ_MCC_GetGCCount": "CJCJ_MCC_GetGCCount",
    "CJ_MCC_GetCJThreadNumber": "CJCJ_MCC_GetCJThreadNumber",
    "CJ_MRT_CjRuntimeInitWithConfigV1": "CJCJ_MRT_CjRuntimeInit (no config ABI)",
}


def read_set(path):
    with open(path) as f:
        return [l.strip() for l in f if l.strip()]


def main():
    demand = read_set(sys.argv[1])
    owner = {}
    for line in read_set(sys.argv[2]):
        sym, obj = line.split("\t", 1)
        obj = re.sub(r".*CMakeFiles/[^/]*\.dir/", "", obj)
        owner[sym] = obj
    cjcj = set(read_set(sys.argv[3]))
    live = set(read_set(sys.argv[4])) if len(sys.argv) > 4 else set()

    counts = {}
    print("| # | symbol | subsystem | C++ owner (baseline) | cjcj-runtime counterpart | tier |")
    print("|---|---|---|---|---|---|")
    for i, sym in enumerate(sorted(demand), 1):
        bare = sym[3:] if sym.startswith("CJ_") else sym
        sub = next(name for name, rx in SUBSYSTEMS if rx.search(bare))
        if sym in live:
            tier = "T1 live pure-Cangjie"
            cp = "runtime/src/CjcjSelfhost (rt_obj layout)"
        elif sym in RT_API_EQUIV:
            tier = "T2 model only (subsystem C++-owned)"
            cp = RT_API_EQUIV[sym]
        elif ("CJCJ_" + bare) in cjcj:
            tier = "T2 model only"
            cp = "CJCJ_" + bare
        else:
            tier = "T3 no counterpart"
            cp = "-"
        counts[tier] = counts.get(tier, 0) + 1
        print(f"| {i} | `{sym}` | {sub} | `{owner.get(sym, '?')}` | {cp} | {tier} |")
    exact = sum(1 for s in demand if s in cjcj)
    print(f"\nexact-name matches against cjcj-runtime @C exports: {exact}", file=sys.stderr)
    for k in sorted(counts):
        print(f"{k}: {counts[k]}", file=sys.stderr)
    print(f"total demand: {len(demand)}", file=sys.stderr)


if __name__ == "__main__":
    main()
