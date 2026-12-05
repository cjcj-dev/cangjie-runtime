#include "CjWasmObjectModel.h"
#include "CjWasmSync.h"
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
extern void* CJ_MCC_NewObject(const void*, uint32_t);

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
