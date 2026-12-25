#include "CjWasmObjectModel.h"
#include "CjWasmSync.h"
#include <stdlib.h>
#include <string.h>

// The collector consumes the same wasm32 TypeInfo prefix as generated guests.
typedef struct {
    const char* name;
    int8_t kind;
    uint8_t flags;
    uint16_t fields;
    uint32_t size;
    const void* tib;
    uint8_t rest[24];
    const void* component;
} Type;
_Static_assert(offsetof(Type, component) == CJW_TI_SUPER_OFFSET, "array component");
static const struct { uint32_t n; uint8_t bits[1]; } oneRef = {1, {1}}, snapshotRefs = {1, {0x11}};
static const Type leaf = {.name = "Leaf", .kind = CJW_KIND_CLASS};
static const Type box = {.name = "Box", .kind = CJW_KIND_STRUCT, .flags = 1, .size = 8, .tib = &oneRef};
static const Type byte = {.kind = 8, .size = 1};
static const Type bytes = {.kind = CJW_KIND_RAWARRAY, .component = &byte};
static const Type snapshot = {.kind = CJW_KIND_STRUCT, .flags = 1, .size = 32, .tib = &snapshotRefs};
static const Type snapshots = {.kind = CJW_KIND_RAWARRAY, .component = &snapshot};
static const Type traces = {.kind = CJW_KIND_RAWARRAY, .component = &leaf};
static const Type boxClass = {.name = "BoxClass", .kind = CJW_KIND_CLASS, .flags = 1, .size = 8, .tib = &oneRef};
static const Type boxes = {.kind = CJW_KIND_RAWARRAY, .component = &boxClass};
typedef struct {
    const char* name;
    int8_t kind;
    uint8_t flag;
    uint16_t fieldsNum;
    uint16_t typeArgsNum;
    void* fieldsFns;
    void* superFn;
    void* finalizer;
    void* reflection;
    void** extensionDefPtr;
    uint16_t inheritedClassNum;
} TestTemplate;
static const TestTemplate rawArrTemplate = {.name = "RawArray", .kind = CJW_KIND_RAWARRAY, .typeArgsNum = 1};
extern void* CJ_MCC_NewObject(const void*, uint32_t);
extern void* CJ_MCC_OnFinalizerCreated(void*);
extern void* CJ_MCC_GetOrCreateTypeInfo(const void*, uint32_t, void**);
extern uint8_t CJ_MCC_IsSubType(const void*, const void*);

static int64_t Length(const void* array)
{
    return *(const int64_t*)((const uint8_t*)array + CJW_ARRAY_LENGTH_OFFSET);
}

int type_identity(void)
{
    void* obj = CJ_MCC_NewObject(&leaf, 8);
    return CJ_MCC_GetTypeForAny(obj) == &leaf && CJ_MCC_GetObjClass(obj) == &leaf && !CJ_MCC_GetTypeForAny(NULL);
}

int type_name(void)
{
    const Type wrapper = {.name = "test:$Cw$closure"}, nested = {.name = "test:other:$Cw$closure"};
    return CJ_MCC_GetTypeName(&leaf) == leaf.name && !CJ_MCC_GetTypeName(NULL) &&
        CJ_MCC_IsWrapperClassForAutoEnv(&wrapper) && !CJ_MCC_IsWrapperClassForAutoEnv(&nested);
}

int payload(void)
{
    void* obj = NULL;
    cjw_add_root(&obj);
    obj = CJ_MCC_NewObject(&box, 16);
    void* child = CJ_MCC_NewObject(&leaf, 8);
    *(uint32_t*)((uint8_t*)obj + 4) = 0x11223344;
    struct { void* ref; uint32_t value; } input = {child, 42}, output = {NULL, 99};
    CJ_MCC_WriteGenericPayload(obj, &input, sizeof(input));
    cjw_collect();
    CJ_MCC_ReadGenericPayload(&output, obj, sizeof(void*));
    CJ_MCC_ReadGenericPayload(&output, NULL, sizeof(output));
    CJ_MCC_WriteGenericPayload(obj, NULL, 0);
    int ok = output.ref == child && cjw_heap_is_object(child) && output.value == 99 &&
        *(uint32_t*)((uint8_t*)obj + 4) == 0x11223344 && CJ_MCC_GetTypeForAny(obj) == &box;
    CJ_MCC_ReadGenericPayload(&output, obj, sizeof(output));
    cjw_remove_root(&obj);
    // RawArray's payload includes its length, even for a zero-length array.
    void* empty = CJ_MCC_NewArrayGeneric(&bytes, 0);
    int64_t length = -1;
    CJ_MCC_ReadGenericPayload(&length, empty, sizeof(length));
    return ok && output.value == 42 && !length;
}

void oversized_payload(void)
{
    uint8_t output[9];
    CJ_MCC_ReadGenericPayload(output, CJ_MCC_NewObject(&box, 16), sizeof(output));
}

int atomic_refs(void)
{
    void* a = (void*)&leaf;
    void* b = (void*)&box;
    void* field = a;
    return CJ_MCC_AtomicSwapReference(b, NULL, &field, 0) == a &&
        !CJ_MCC_AtomicCompareAndSwapReference(a, NULL, NULL, &field, 0, 0) && field == b &&
        CJ_MCC_AtomicCompareAndSwapReference(b, a, NULL, &field, 0, 0) && field == a;
}

static _Alignas(8) uint8_t mutexStorage[168], queue[168], otherQueue[168];
static struct { _Alignas(8) uint8_t header[8]; void* mutex; } monitor = {.mutex = mutexStorage};

static void Notify(void* unit, void* arg, void* ti)
{
    (void)unit;
    (void)arg;
    (void)ti;
    CJ_MCC_MutexLock(mutexStorage);
    CJ_MCC_MultiConditionMonitorNotifyAll(&monitor, otherQueue);
    CJ_MCC_MultiConditionMonitorNotify(&monitor, queue);
    CJ_MCC_MutexUnlock(mutexStorage);
}

int multi_condition(void)
{
    if (CJ_MCC_MutexInit(mutexStorage) || CJ_MCC_WaitQueueInit(queue) || CJ_MCC_WaitQueueInit(otherQueue)) {
        return 0;
    }
    CJ_MCC_MutexLock(mutexStorage);
    CJ_MCC_MutexLock(mutexStorage);
    void* arg = CJ_MCC_NewObject(&leaf, 8);
    void* handle = CJ_MCC_NewCJThreadNoReturn(Notify, arg, NULL, (void*)&leaf);
    int ok = handle && CJ_MCC_MultiConditionMonitorWait(&monitor, queue, 5000000000LL);
    CJ_MCC_MutexUnlock(mutexStorage);
    ok = ok && CJ_MCC_MutexCheckStatus(mutexStorage);
    CJ_MCC_MutexUnlock(mutexStorage);
    return ok;
}

int export_handles(void)
{
    void* obj = CJ_MCC_NewObject(&leaf, 8);
    uint64_t handle = CJ_MCC_CreateExportHandle(obj);
    cjw_collect();
    CJ_MCC_CrossAccessBarrier(handle);
    if (handle == UINT64_MAX || CJ_MCC_GetExportedRef(handle) != obj || !cjw_heap_is_object(obj)) { return 0; }
    CJ_MCC_RemoveExportedRef(handle);
    uint64_t next = CJ_MCC_CreateExportHandle(obj);
    CJ_MCC_RemoveExportedRef(handle);
    int ok = next != handle && !CJ_MCC_GetExportedRef(handle) && CJ_MCC_GetExportedRef(next) == obj;
    CJ_MCC_RemoveExportedRef(next);
    cjw_collect();
    return ok && !cjw_heap_is_object(obj) && CJ_MCC_CreateExportHandle(NULL) == UINT64_MAX;
}

int string_dedup(void)
{
    void* candidate = CJ_MCC_NewArray8(&bytes, 3, 0);
    return CJ_MCC_StringDedupCanonical(&bytes, candidate) == candidate &&
        !CJ_MCC_StringDedupCanonical(&bytes, NULL);
}

typedef void (*Wrapper)(void*, void*, void*, const void*);
static struct { _Alignas(8) const Type* ti; uint32_t pad; Wrapper generic, concrete; } executor;
static int calls;

static void Execute(void* unit, void* env, void* arg, const void* ti)
{
    if (unit && env == &executor && arg == &calls && ti == &leaf) { ++calls; }
}

int exclusive_scope(void)
{
    executor.ti = &leaf;
    executor.concrete = Execute;
    CJ_MCC_ExclusiveScope(&executor, &calls);
    SetDebugLocation();
    return calls == 1;
}

static bool Matches(CjwThreadSnapshot snap, void* handle, const char* name, int state)
{
    return snap.id == (uintptr_t)handle && snap.state == state && CJ_MCC_GetTypeForAny(snap.name) == &bytes &&
        Length(snap.name) == (int64_t)strlen(name) &&
        !memcmp((uint8_t*)snap.name + CJW_ARRAY_HEADER_SIZE, name, strlen(name)) &&
        CJ_MCC_GetTypeForAny(snap.stackTrace) == &traces && Length(snap.stackTrace) == 0;
}

static bool Contains(void* array, void* handle, const char* name, int state)
{
    CjwThreadSnapshot* entries = (CjwThreadSnapshot*)((uint8_t*)array + CJW_ARRAY_HEADER_SIZE);
    for (int64_t i = 0; i < Length(array); ++i) {
        if (Matches(entries[i], handle, name, state)) { return true; }
    }
    return false;
}

int current_snapshot(void)
{
    void* self = CJ_MRT_GetCurrentCJThread();
    const char name[] = "0123456789012345678901234567890extra";
    CJ_MRT_SetCJThreadName(self, (const uint8_t*)name, sizeof(name) - 1);
    CjwThreadSnapshot s = CJ_MCC_GetCurrentThreadSnapshot(&traces, &bytes);
    return CJ_MRT_GetCJThreadState(self) == 2 && CJ_MRT_GetCJThreadState(NULL) == -1 &&
        Matches(s, self, "0123456789012345678901234567890", 2);
}

#ifdef __wasm_atomics__
static _Atomic uint32_t arrived, released;
#endif
static void* worker;

static void Worker(void* unit, void* arg, void* ti)
{
    (void)unit;
    (void)arg;
    (void)ti;
#ifdef __wasm_atomics__
    cjw_park();
    atomic_store(&arrived, 1);
    while (!atomic_load(&released)) {}
    cjw_resume();
#endif
}

int all_snapshots(void)
{
    void* self = CJ_MRT_GetCurrentCJThread();
    // Use an existing managed object as the scheduler argument.
    void* arg = CJ_MCC_NewObject(&leaf, 8);
    worker = CJ_MCC_NewCJThreadNoReturn(Worker, arg, NULL, (void*)&leaf);
    if (!worker) { return 0; }
    int state = 1;
#ifdef __wasm_atomics__
    while (!atomic_load(&arrived)) { cjw_safepoint(); }
    state = 3;
#endif
    CJ_MRT_SetCJThreadName(worker, (const uint8_t*)"worker!", 6);
    void* all = CJ_MCC_GetAllThreadSnapshot(&snapshots, &traces, &bytes);
    int ok = CJ_MRT_GetCJThreadState(worker) == state && CJ_MCC_GetTypeForAny(all) == &snapshots &&
        Length(all) == 2 && Contains(all, worker, "worker", state) &&
        Contains(all, self, "0123456789012345678901234567890", 2);
#ifdef __wasm_atomics__
    atomic_store(&released, 1);
    cjw_park();
#else
    ok = cjw_sched_drain_one() && ok;
#endif
    return ok;
}

int worker_finished(void)
{
    cjw_resume();
    return CJ_MRT_GetCJThreadState(worker) == -1;
}

// Regression 1: initial linear memory has no 512 KiB static BSS bloat on non-threaded guests,
// package-init tokens remain address-stable across slab growth (> 8 inline + > 64 slab slots)
// with O(1) hash lookup, extension-def tables grow past the 4-entry inline buffer, and export
// handles grow their outer slab directory cleanly past 256 slots.
int pkg_init_and_ext_scale(void)
{
#ifndef __wasm_atomics__
    if (__builtin_wasm_memory_size(0) > 4u) { return 0; }
#endif
    static uint8_t pkgs[100];
    void* outerTok = NULL;
    if (CJ_MCC_PackageInitBegin(&pkgs[0], &pkgs[0], 0, &outerTok) != CJW_PI_EXECUTE || !outerTok) {
        return 0;
    }
    for (unsigned i = 1; i < 100; ++i) {
        void* tok = NULL;
        if (CJ_MCC_PackageInitBegin(&pkgs[i], &pkgs[0], i & 3u, &tok) != CJW_PI_EXECUTE || !tok) {
            return 0;
        }
        CJ_MCC_PackageInitComplete(tok);
        if (CJ_MCC_PackageInitBegin(&pkgs[i], &pkgs[0], i & 3u, &tok) != CJW_PI_READY || tok != NULL) {
            return 0;
        }
    }
    void* reentTok = (void*)1;
    if (CJ_MCC_PackageInitBegin(&pkgs[0], &pkgs[0], 0, &reentTok) != CJW_PI_REENTRANT || reentTok != NULL) {
        return 0;
    }
    CJ_MCC_PackageInitComplete(outerTok);
    if (CJ_MCC_PackageInitBegin(&pkgs[0], &pkgs[0], 0, &reentTok) != CJW_PI_READY) {
        return 0;
    }

    typedef struct __attribute__((packed, aligned(4))) {
        uint32_t argNum;
        uint8_t isInterfaceTypeInfo;
        uint8_t flag;
        uint16_t funcTableSize;
        const void* target;
        const void* interface;
        void* whereCondFn;
        void** funcTable;
    } ExtDef;
    static _Alignas(8) uint8_t targetTi[56] = { [CJW_TI_KIND_OFFSET] = (uint8_t)CJW_KIND_CLASS, [CJW_TI_SIZE_OFFSET] = 16 };
    static _Alignas(8) uint8_t ifaces[8][56];
    static ExtDef extStorage[8];
    static ExtDef* extTables[8][1];
    for (unsigned i = 0; i < 8; ++i) {
        memset(ifaces[i], 0, sizeof(ifaces[i]));
        ifaces[i][CJW_TI_KIND_OFFSET] = (uint8_t)CJW_KIND_INTERFACE;
        extStorage[i] = (ExtDef){.isInterfaceTypeInfo = 1, .target = targetTi, .interface = ifaces[i]};
        extTables[i][0] = &extStorage[i];
        CJ_MCC_WasmRegisterExtensionDefs(extTables[i], 1);
    }
    for (unsigned i = 0; i < 8; ++i) {
        if (!CJ_MCC_IsSubType(targetTi, ifaces[i])) { return 0; }
    }

    uint64_t handles[300];
    for (unsigned i = 0; i < 300; ++i) {
        void* o = CJ_MCC_NewObject(&leaf, 16);
        handles[i] = CJ_MCC_CreateExportHandle(o);
        if (handles[i] == UINT64_MAX) { return 0; }
    }
    cjw_collect();
    int ok = 1;
    for (unsigned i = 0; i < 300; ++i) {
        void* o = CJ_MCC_GetExportedRef(handles[i]);
        if (!o || !cjw_heap_is_object(o)) { ok = 0; }
        CJ_MCC_RemoveExportedRef(handles[i]);
    }
    cjw_collect();
    return ok;
}

static unsigned g_budgetFinRuns;
static void BudgetFinalizer(void* self, const void* outer)
{
    (void)self;
    (void)outer;
    ++g_budgetFinRuns;
}

// Regression 2: completely reclaimed 4 KiB small blocks are bulk-zeroed when re-carved,
// fast-budget allocations flush accurate byte statistics to cjw_gc_get_stats, and pending
// finalizers still drain cleanly across allocations.
int recycled_block_zero_and_budget(void)
{
    cjw_collect();
    struct {
        CjwRootFrame* prev;
        const CjwFrameRanges* ranges;
        uint32_t nslots;
        void* slots[128];
    } frame = { __cj_root_top, NULL, 128, {0} };
    __cj_root_top = (CjwRootFrame*)&frame;

    CjwGcStats s0;
    cjw_gc_get_stats(&s0);
    // 28-byte request (+1 I-SLACK = 29 -> 32-byte class = 128 cells per 4 KiB block).
    for (unsigned i = 0; i < 128; ++i) {
        uint8_t* p = (uint8_t*)CJ_MCC_NewObject(&leaf, 28);
        frame.slots[i] = p;
        memset(p + CJW_OBJECT_HEADER_SIZE, 0xA5, 20);
    }
    CjwGcStats s1;
    cjw_gc_get_stats(&s1);
    if (s1.allocatedBytesTotal < s0.allocatedBytesTotal + 128u * 32u || s1.liveBytes < 128u * 32u) {
        __cj_root_top = frame.prev;
        return 0;
    }

    // Drop the entire block so Sweep turns it back into BK_FREE (used == 0, !fresh).
    frame.nslots = 0;
    memset(frame.slots, 0, sizeof(frame.slots));
    cjw_collect();

    frame.nslots = 128;
    for (unsigned i = 0; i < 128; ++i) {
        uint8_t* p = (uint8_t*)CJ_MCC_NewObject(&leaf, 28);
        frame.slots[i] = p;
        for (unsigned k = CJW_OBJECT_HEADER_SIZE; k < 28; ++k) {
            if (p[k] != 0) {
                __cj_root_top = frame.prev;
                return 0;
            }
        }
    }

    static _Alignas(8) uint8_t finTi[56];
    memset(finTi, 0, sizeof(finTi));
    *(int8_t*)(finTi + CJW_TI_KIND_OFFSET) = CJW_KIND_CLASS;
    finTi[CJW_TI_FLAG_OFFSET] = CJW_FLAG_HAS_FINALIZER_BIT;
    *(uint32_t*)(finTi + CJW_TI_SIZE_OFFSET) = 8;
    *(void (**)(void*, const void*))(finTi + CJW_TI_SOURCE_GENERIC_OFFSET) = BudgetFinalizer;
    g_budgetFinRuns = 0;
    (void)CJ_MCC_OnFinalizerCreated(CJ_MCC_NewObject(finTi, 16));
    frame.nslots = 0;
    cjw_collect();
    (void)CJ_MCC_NewObject(&leaf, 16);
    __cj_root_top = frame.prev;
    return g_budgetFinRuns == 1;
}

// Regression 3: mark-sweep correctly traces mixed static TypeInfos (fast g_staticTiLimit),
// runtime-allocated generic TypeInfos (CheckTypeSlow above g_heapMinAddr), sparse reference
// arrays, and multi-block BK_LARGE_HEAD objects, clearing oldAlloc[b * 8] on surviving large
// objects so dropping them on a later cycle reclaims and coalesces their block runs.
int sweep_large_and_free_coalesce(void)
{
    cjw_collect();
    static _Alignas(8) uint8_t byteFull[56];
    *(const char**)byteFull = "UInt8";
    *(int8_t*)(byteFull + CJW_TI_KIND_OFFSET) = 8;
    *(uint32_t*)(byteFull + CJW_TI_SIZE_OFFSET) = 1;
    void* rtArg = byteFull;
    const void* rtByteArrTi = CJ_MCC_GetOrCreateTypeInfo(&rawArrTemplate, 1, &rtArg);
    if (!rtByteArrTi || CJ_MCC_GetOrCreateTypeInfo(&rawArrTemplate, 1, &rtArg) != rtByteArrTi) {
        return 0;
    }

    struct {
        CjwRootFrame* prev;
        const CjwFrameRanges* ranges;
        uint32_t nslots;
        void* arr;
        void* bigDie;
        void* bigSurvive;
        void* rtArr;
    } frame = { __cj_root_top, NULL, 4, NULL, NULL, NULL, NULL };
    __cj_root_top = (CjwRootFrame*)&frame;

    frame.arr = CJ_MCC_NewArrayGeneric(&boxes, 32);
    for (unsigned i = 0; i < 32; ++i) {
        if (i & 1u) {
            void* b = CJ_MCC_NewObject(&boxClass, 16);
            ((void**)((uint8_t*)frame.arr + CJW_ARRAY_HEADER_SIZE))[i] = b;
            void* child = CJ_MCC_NewObject(&leaf, 16);
            *(void**)((uint8_t*)b + CJW_OBJECT_HEADER_SIZE) = child;
        }
    }
    frame.bigDie = CJ_MCC_NewArray8(&bytes, 16384, 0);
    frame.bigSurvive = CJ_MCC_NewArray8(&bytes, 24576, 0);
    frame.rtArr = CJ_MCC_NewArray8(rtByteArrTi, 64, 0);
    for (unsigned i = 0; i < 64; ++i) { (void)CJ_MCC_NewObject(&leaf, 24); }

    // Cycle 1: unroot bigDie so it dies in this sweep while bigSurvive, rtArr and box->leaf survive.
    void* deadBig = frame.bigDie;
    frame.bigDie = NULL;
    cjw_collect();
    CjwHeapVerifyStats v;
    cjw_gc_verify_heap(&v);
    if (cjw_heap_is_object(deadBig) || !cjw_heap_is_object(frame.bigSurvive) ||
        !cjw_heap_is_object(frame.rtArr) || v.untraceable != 0) {
        __cj_root_top = frame.prev;
        return 0;
    }

    // Cycle 2: drop bigSurvive; if Sweep left a stale mark bit in markBits for a surviving
    // BK_LARGE_HEAD, bigSurvive would remain falsely marked here.
    void* oldBig = frame.bigSurvive;
    frame.bigSurvive = NULL;
    cjw_collect();
    if (cjw_heap_is_object(oldBig)) {
        __cj_root_top = frame.prev;
        return 0;
    }

    void* bigMerged = CJ_MCC_NewArray8(&bytes, 36864, 0);
    int ok = bigMerged != NULL && cjw_heap_is_object(bigMerged) && cjw_heap_is_object(frame.arr);
    __cj_root_top = frame.prev;
    cjw_collect();
    return ok;
}

#ifdef __wasm_atomics__
static _Atomic uint32_t growWorkerReady, growWorkerGo, growWorkerDone;
static uintptr_t g_workerGrownPages[16];
static void* g_workerMallocs[16];

static void GrowRaceWorker(void* unit, void* arg, void* ti)
{
    (void)unit;
    (void)arg;
    (void)ti;
    cjw_park();
    atomic_store(&growWorkerReady, 1);
    while (!atomic_load(&growWorkerGo)) {}
    for (unsigned i = 0; i < 16; ++i) {
        size_t p = __builtin_wasm_memory_grow(0, 1);
        if (p != (size_t)-1) { g_workerGrownPages[i] = (uintptr_t)p << 16; }
        void* m = malloc(256);
        if (m) {
            memset(m, 0x3C, 256);
            g_workerMallocs[i] = m;
        }
    }
    atomic_store(&growWorkerDone, 1);
    cjw_resume();
}
#endif

// Regression 4: g_pageDir grows safely across its initial 256-page boundary even when
// non-managed linear memory grows between chunks or concurrently on another thread
// outside CJW_HEAP_GUARD() while NewChunk is executing.
int page_dir_concurrent_grow(void)
{
    (void)CJ_MCC_NewObject(&leaf, 16);
    // Warm dlmalloc free space so NewChunk's metadata calloc does not perturb curMemPages.
    void* warm = malloc(131072);
    if (!warm) { return 0; }
    memset(warm, 0, 131072);
    free(warm);

    uint8_t* sentinels[8] = {0};
    for (unsigned i = 0; i < 8; ++i) {
        sentinels[i] = (uint8_t*)malloc(1024);
        if (!sentinels[i]) { return 0; }
        memset(sentinels[i], 0x5A, 1024);
    }

    uint32_t cur0 = (uint32_t)__builtin_wasm_memory_size(0);
    uint32_t basePage = 0;
    while (basePage < cur0 && !cjw_heap_contains((const void*)((uintptr_t)basePage << 16))) {
        ++basePage;
    }
    if (basePage >= cur0) { return 0; }

    // A 1,048,576-byte byte array (+16 B header + slack = 257 blocks) always allocates a fresh
    // 17-page chunk; curMemPages == basePage + 239 hits exact need == 256 == initial g_pageDirCap.
#ifdef __wasm_atomics__
    atomic_store(&growWorkerReady, 0);
    atomic_store(&growWorkerGo, 0);
    atomic_store(&growWorkerDone, 0);
    memset(g_workerGrownPages, 0, sizeof(g_workerGrownPages));
    memset(g_workerMallocs, 0, sizeof(g_workerMallocs));
    void* wArg = CJ_MCC_NewObject(&leaf, 8);
    if (!CJ_MCC_NewCJThreadNoReturn(GrowRaceWorker, wArg, NULL, (void*)&leaf)) { return 0; }
    while (!atomic_load(&growWorkerReady)) { cjw_safepoint(); }
    uint32_t targetBefore = basePage + 230u;
#else
    uint32_t targetBefore = basePage + 238u;
#endif
    uintptr_t foreignPre = 0, foreignPost = 0;
    uint32_t cur = (uint32_t)__builtin_wasm_memory_size(0);
    if (cur < targetBefore) {
        size_t old = __builtin_wasm_memory_grow(0, targetBefore - cur);
        if (old == (size_t)-1) { return 0; }
        foreignPre = (uintptr_t)old << 16;
    }

    struct {
        CjwRootFrame* prev;
        const CjwFrameRanges* ranges;
        uint32_t nslots;
        void* a1;
        void* a2;
    } frame = { __cj_root_top, NULL, 2, NULL, NULL };
    __cj_root_top = (CjwRootFrame*)&frame;

#ifdef __wasm_atomics__
    atomic_store(&growWorkerGo, 1);
#endif
    frame.a1 = CJ_MCC_NewArray8(&bytes, 1048576, 0);
    size_t gap = __builtin_wasm_memory_grow(0, 5);
    if (gap != (size_t)-1) { foreignPost = (uintptr_t)gap << 16; }
    frame.a2 = CJ_MCC_NewArray8(&bytes, 1048576, 0);
#ifdef __wasm_atomics__
    cjw_park();
    while (!atomic_load(&growWorkerDone)) {}
    cjw_resume();
#endif

    int ok = frame.a1 != NULL && frame.a2 != NULL && gap != (size_t)-1;
    if (basePage > 0 && cjw_heap_contains((const void*)0)) { ok = 0; }
    if (foreignPre && (cjw_heap_contains((const void*)foreignPre) || cjw_heap_is_object((const void*)foreignPre))) {
        ok = 0;
    }
    if (foreignPost && (cjw_heap_contains((const void*)foreignPost) || cjw_heap_is_object((const void*)foreignPost))) {
        ok = 0;
    }
    if (!cjw_heap_is_object(frame.a1) || !cjw_heap_is_object(frame.a2) ||
        !cjw_heap_contains((const uint8_t*)frame.a1 + CJW_ARRAY_HEADER_SIZE + 1048575) ||
        !cjw_heap_contains((const uint8_t*)frame.a2 + CJW_ARRAY_HEADER_SIZE + 1048575)) {
        ok = 0;
    }
#ifdef __wasm_atomics__
    for (unsigned i = 0; i < 16; ++i) {
        if (!g_workerGrownPages[i] || cjw_heap_contains((const void*)g_workerGrownPages[i])) { ok = 0; }
        if (!g_workerMallocs[i] || cjw_heap_contains(g_workerMallocs[i])) { ok = 0; }
        free(g_workerMallocs[i]);
    }
#endif
    for (unsigned i = 0; i < 8; ++i) {
        for (unsigned k = 0; k < 1024; ++k) {
            if (sentinels[i][k] != 0x5A) { ok = 0; }
        }
        free(sentinels[i]);
    }

    CjwHeapVerifyStats v;
    cjw_gc_verify_heap(&v);
    if (v.untraceable != 0) { ok = 0; }

    uint64_t h = CJ_MCC_CreateExportHandle(CJ_MCC_NewObject(&leaf, 16));
    if (h == UINT64_MAX || !CJ_MCC_GetExportedRef(h)) { ok = 0; }
    CJ_MCC_RemoveExportedRef(h);

    void* old1 = frame.a1;
    void* old2 = frame.a2;
    frame.nslots = 0;
    frame.a1 = frame.a2 = NULL;
    __cj_root_top = frame.prev;
    cjw_collect();
    if (cjw_heap_is_object(old1) || cjw_heap_is_object(old2)) { ok = 0; }
    return ok;
}
