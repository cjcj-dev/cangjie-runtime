// Host seam of the self-hosted heap (CJW_SELFHOST_HEAP=ON), linked instead of
// CjWasmHeap.c. Allocation, marking, WeakRef clearing, the finalizer queue and
// sweeping are Cangjie (wasm_{heap,gc,roots}.cj). This file holds only what that
// package cannot express: the CJ_MCC_* names cjc lowers specially, memory.grow,
// environment and stderr access, root callbacks and catching finalizer throws.
#define _POSIX_C_SOURCE 200809L   // clock_gettime under -std=c11
#include "../CjWasmCleanup.h"
#include "../CjWasmHeap.h"
#include "../CjWasmObjectModel.h"
#include "../CjWasmRuntime.h"
#include "../CjWasmSync.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifdef __wasm_atomics__
#error "the self-hosted heap is single-threaded"
#endif

// The Cangjie side writes these structs field by field.
_Static_assert(__builtin_offsetof(CjwGcStats, gcTimeUs) == 32, "CjwGcStatsAbi: gcTimeUs at 32");
_Static_assert(__builtin_offsetof(CjwGcStats, collections) == 40, "CjwGcStatsAbi: collections at 40");
_Static_assert(__builtin_offsetof(CjwGcStats, derivedGCTibs) == 48, "CjwGcStatsAbi: derivedGCTibs at 48");
_Static_assert(sizeof(CjwHeapVerifyStats) == 20, "CjwHeapVerifyStatsAbi is 20 bytes");

// Exported by wasm_heap.cj / wasm_roots.cj.
void cjw_selfhost_mark_chain(CjwRootFrame* top);
void cjw_selfhost_mark_root(void* value, const void* slot);
void* cjw_mcc_NewObject(const void* typeInfo, uint32_t size);
void* cjw_mcc_NewPinnedObject(const void* typeInfo, uint32_t size);
void* cjw_mcc_NewWeakRefObject(const void* typeInfo, uint32_t size);
void* cjw_mcc_OnFinalizerCreated(void* obj);
void* cjw_mcc_NewArray8(const void* arrayInfo, int64_t nElems, int64_t unused);
void* cjw_mcc_NewArray16(const void* arrayInfo, int64_t nElems, int64_t unused);
void* cjw_mcc_NewArray32(const void* arrayInfo, int64_t nElems, int64_t unused);
void* cjw_mcc_NewArray64(const void* arrayInfo, int64_t nElems, int64_t unused);
void* cjw_mcc_NewObjArray(const void* arrayInfo, int64_t nElems, int64_t unused);
void* cjw_mcc_NewArray(const void* arrayInfo, int64_t nElems, int64_t unused);
void* cjw_mcc_NewArrayGeneric(const void* arrayInfo, int64_t nElems);

// Imported by the Cangjie sources.
void cjw_selfhost_fail(uint32_t errCode, int32_t exitCode);
void cjw_selfhost_heap_ready(void);
uint32_t cjw_selfhost_memory_grow(uint32_t pages);
uint32_t cjw_selfhost_memory_size(void);
uint32_t cjw_selfhost_env(uint32_t which);
uint64_t cjw_selfhost_now_us(void);
void cjw_selfhost_trace_roots(void);
int32_t cjw_selfhost_drain_blocked(void);
void cjw_selfhost_invoke_finalizer(void* obj, void* method);

__attribute__((format(printf, 1, 2)))
void cjw_diag(const char* fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n <= 0) { return; }
    size_t len = (size_t)n < sizeof(buf) ? (size_t)n : sizeof(buf) - 1;
    (void)!write(STDERR_FILENO, buf, len);
}

void cjw_selfhost_fail(uint32_t errCode, int32_t exitCode)
{
    CjwGcStats stats;
    cjw_gc_get_stats(&stats);
    cjw_diag("cangjie wasm32 runtime: self-hosted heap failure %u: heap=%zu live=%zu collections=%u\n",
             errCode, stats.heapBytes, stats.liveBytes, stats.collections);
    _exit(exitCode);
}

uint32_t cjw_selfhost_memory_grow(uint32_t pages) { return (uint32_t)__builtin_wasm_memory_grow(0, pages); }
uint32_t cjw_selfhost_memory_size(void) { return (uint32_t)__builtin_wasm_memory_size(0); }

static bool EnvEnabled(const char* name)
{
    const char* value = getenv(name);
    return value != NULL && value[0] == '1';
}

static void PrintStatsAtExit(void)
{
    CjwGcStats stats;
    cjw_gc_get_stats(&stats);
    cjw_diag("cangjie wasm32 runtime: gc stats: heap=%zu live=%zu allocated=%zu freed=%zu collections=%u chunks=%u "
             "collecting=%d\n",
             stats.heapBytes, stats.liveBytes, stats.allocatedBytesTotal, stats.freedBytesTotal,
             stats.collections, stats.chunks, cjw_gc_enabled());
}

// rt_wasm's package initializer assigns every global of that package, which would wipe
// a live heap. Run it here, before the image registers roots or allocates. It assigns
// its globals, then initializes std.core, which enters cjw_initialize_image again. From
// that point the heap is final. Earlier set-ups serve only rt_wasm's own string
// literals; those have no outgoing references and behave as static data.
void InitHeapPackage(void) __asm__("_CGP7rt_wasmiiHv");
static enum { HEAP_UNPREPARED, HEAP_PREPARING, HEAP_LIVE } g_heapPhase;

// The heap package calls this whenever it sets the heap up.
void cjw_selfhost_heap_ready(void)
{
    if (g_heapPhase == HEAP_LIVE) { cjw_unsupported("resetting the live self-hosted heap", CJW_RC_GC_INTEGRITY); }
}

int cjw_selfhost_prepare(void)
{
    if (g_heapPhase == HEAP_UNPREPARED) {
        g_heapPhase = HEAP_PREPARING;
        InitHeapPackage();
        if (g_heapPhase != HEAP_LIVE) { cjw_unsupported("a heap package that skips std.core", CJW_RC_GC_INTEGRITY); }
        return 0;
    }
    if (g_heapPhase != HEAP_PREPARING) { return 0; }
    (void)cjw_heap_is_object(NULL); // sets the heap up if nothing has allocated yet
    g_heapPhase = HEAP_LIVE;
    if (EnvEnabled("CJ_WASM_GC_STATS")) { atexit(PrintStatsAtExit); }
    return 1;
}

// which: 0 collect at every allocation, 1 poison freed cells, 2 growth percentage.
uint32_t cjw_selfhost_env(uint32_t which)
{
    if (which == 0) {
        if (EnvEnabled("CJ_WASM_HEAP_REDZONE")) {
            cjw_unsupported("CJ_WASM_HEAP_REDZONE with the self-hosted heap", CJW_RC_UNSUPPORTED);
        }
        const char* verify = getenv("CJ_WASM_GC_VERIFY");
        if (verify != NULL && verify[0] >= '1' && verify[0] <= '3') {
            cjw_unsupported("CJ_WASM_GC_VERIFY with the self-hosted heap", CJW_RC_UNSUPPORTED);
        }
        return EnvEnabled("CJ_WASM_GC_EVERY");
    }
    if (which == 1) { return EnvEnabled("CJ_WASM_GC_POISON"); }
    const char* value = getenv("CJ_WASM_GOGC");
    if (value == NULL || *value == '\0') { return 100; }
    if (strcmp(value, "off") == 0) { return 0; }
    uint64_t percent = 0;
    while (*value >= '0' && *value <= '9' && percent <= UINT32_MAX) {
        percent = percent * 10 + (uint64_t)(*value++ - '0');
    }
    return *value == '\0' && percent <= UINT32_MAX ? (uint32_t)percent : 100;
}

uint64_t cjw_selfhost_now_us(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) { return 0; }
    return (uint64_t)now.tv_sec * 1000000u + (uint64_t)now.tv_nsec / 1000u;
}

void cjw_selfhost_trace_roots(void)
{
    (void)cjw_context();   // links the current context before the walk
    cjw_trace_contexts(cjw_selfhost_mark_chain, cjw_selfhost_mark_root);
    cjw_trace_suspended(cjw_selfhost_mark_chain, cjw_selfhost_mark_root);
    cjw_trace_handles(cjw_selfhost_mark_root);
}

int32_t cjw_selfhost_drain_blocked(void) { return cjw_in_exclusive_scope(); }

typedef struct { void* obj; void (*finalize)(void*, const void*); } FinalizeCall;

static void InvokeFinalize(void* data)
{
    const FinalizeCall* call = (const FinalizeCall*)data;
    call->finalize(call->obj, cjw_obj_ti(call->obj));
}

// The interrupted code may be unwinding; its exception and the object stay rooted here.
void cjw_selfhost_invoke_finalizer(void* obj, void* method)
{
    CjwExecContext* ctx = cjw_context();
    struct { CjwRootFrame* prev; const CjwFrameRanges* ranges; uint32_t nslots; void* obj; void* inFlight; } frame =
        { __cj_root_top, NULL, 2, obj, ctx->inFlightException };
    __cj_root_top = (CjwRootFrame*)&frame;
    ctx->inFlightException = NULL;
    FinalizeCall call = { obj, (void (*)(void*, const void*))method };
    (void)cjw_call_catching(InvokeFinalize, &call);   // a throwing finalizer is dropped
    ctx->inFlightException = frame.inFlight;
    __cj_root_top = frame.prev;
}

void cjw_finalizer_invoke(void* obj)
{
    void* method = cjw_finalizer_of(obj);
    if (method == NULL) { cjw_unsupported("finalizing an object whose type has no finalizer", CJW_RC_GC_INTEGRITY); }
    FinalizeCall call = { obj, (void (*)(void*, const void*))method };
    InvokeFinalize(&call);
}

void cjw_gc_set_hook(CjwGcHook hook, void* arg)
{
    (void)arg;
    if (hook != NULL) { cjw_unsupported("GC hooks with the self-hosted heap", CJW_RC_UNSUPPORTED); }
}

void cjw_tlab_return(CjwExecContext* context) { (void)context; }   // no per-thread buffers
void cjw_collect(void) { (void)cjw_gc_collect(); }

size_t cjw_arena_bytes(void)
{
    CjwGcStats stats;
    cjw_gc_get_stats(&stats);
    return stats.liveBytes;
}

// cjc lowers these names itself, so a Cangjie package cannot define them.
void* CJ_MCC_NewObject(const void* ti, uint32_t size) { return cjw_mcc_NewObject(ti, size); }
void* CJ_MCC_NewPinnedObject(const void* ti, uint32_t size) { return cjw_mcc_NewPinnedObject(ti, size); }
void* CJ_MCC_NewWeakRefObject(const void* ti, uint32_t size) { return cjw_mcc_NewWeakRefObject(ti, size); }
void* CJ_MCC_OnFinalizerCreated(void* obj) { return cjw_mcc_OnFinalizerCreated(obj); }
void* CJ_MCC_NewArray8(const void* ti, int64_t n, int64_t unused) { return cjw_mcc_NewArray8(ti, n, unused); }
void* CJ_MCC_NewArray16(const void* ti, int64_t n, int64_t unused) { return cjw_mcc_NewArray16(ti, n, unused); }
void* CJ_MCC_NewArray32(const void* ti, int64_t n, int64_t unused) { return cjw_mcc_NewArray32(ti, n, unused); }
void* CJ_MCC_NewArray64(const void* ti, int64_t n, int64_t unused) { return cjw_mcc_NewArray64(ti, n, unused); }
void* CJ_MCC_NewObjArray(const void* ti, int64_t n, int64_t unused) { return cjw_mcc_NewObjArray(ti, n, unused); }
void* CJ_MCC_NewArray(const void* ti, int64_t n, int64_t unused) { return cjw_mcc_NewArray(ti, n, unused); }
void* CJ_MCC_NewArrayGeneric(const void* ti, int64_t n) { return cjw_mcc_NewArrayGeneric(ti, n); }
