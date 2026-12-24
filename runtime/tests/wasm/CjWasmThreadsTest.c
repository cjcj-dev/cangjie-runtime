#include "CjWasmSync.h"
#include "CjWasmObjectModel.h"
#include <assert.h>

enum { N = 4, ITERATIONS = 40 };
typedef struct { _Alignas(8) unsigned char bytes[168]; } SyncStorage;
static SyncStorage mutex, monitor;
static _Alignas(8) uint8_t ti[56] = { [CJW_TI_KIND_OFFSET] = 128, [CJW_TI_SIZE_OFFSET] = 16 };
static void* futures[N];
static _Atomic unsigned arrived;
static bool parkedHostTest;
static _Atomic unsigned collectorChosen, hostParked, worldStopped, hostCalling, hostIdle;
static unsigned counter, waiting, notified;
extern void CJ_MCC_SetCurrentCJThreadObject(void* obj);
extern void* CJ_MCC_GetCurrentCJThreadObject(void);
extern void* CJ_MRT_GetCurrentCJThread(void);
extern void* CJ_MCC_NewObject(const void* typeInfo, uint32_t size);
extern void* CJ_MCC_OnFinalizerCreated(void* object);

static void* New(size_t n)
{
    void* p = cjw_alloc(n, 8);
    *(void**)p = ti;
    return p;
}

// Run without GC_EVERY so all twelve classes stay resident together.
enum { CLASSES = 12, ROUNDS = 8 };
static uintptr_t blocks[N][CLASSES];
static _Atomic unsigned nextWorker, flushed;

static void TlabWorker(void* unit, void* arg, void* type)
{
    (void)unit;
    (void)arg;
    (void)type;
    unsigned id = atomic_fetch_add(&nextWorker, 1);
    CjwExecContext* ctx = cjw_context();
    const unsigned cells[CLASSES] = {16, 24, 32, 40, 48, 56, 64, 72, 80, 96, 112, 128};
    for (unsigned round = 0; round < ROUNDS; ++round) {
        for (unsigned i = 0; i < CLASSES; ++i) {
            uint8_t* p = New(cells[i] - 1);
            if (!round) { blocks[id][i] = (uintptr_t)p; }
            assert((uintptr_t)p == blocks[id][i] + cells[i] * round);
            assert(ctx->tlab[i].base == blocks[id][i] && ctx->tlab[i].block);
            assert(!p[8]);
            p[8] = 1;
        }
    }
    assert(ctx->pendingBytes);
    atomic_fetch_add(&arrived, 1);
    while (!atomic_load(&flushed)) { cjw_safepoint(); }
    assert(!ctx->pendingBytes);
    for (unsigned i = 0; i < CLASSES; ++i) { assert(!ctx->tlab[i].block); }
    // Leave pending bytes and partially used blocks for detach.
    (void)New(15);
    (void)New(15);
}

static CjwGcStats beforeTlab;
void tlab_test(void)
{
    cjw_reactor_check_ready();
    cjw_gc_get_stats(&beforeTlab);
    for (unsigned i = 0; i < N; ++i) {
        assert(CJ_MCC_NewCJThreadNoReturn(TlabWorker, NULL, NULL, ti));
    }
    while (atomic_load(&arrived) < N) { cjw_safepoint(); }
    for (unsigned i = 0; i < N; ++i) {
        for (unsigned j = 0; j < i; ++j) {
            for (unsigned k = 0; k < CLASSES; ++k) { assert(blocks[i][k] != blocks[j][k]); }
        }
    }
    CjwGcStats s;
    cjw_gc_get_stats(&s);
    assert(s.collections == beforeTlab.collections);
    assert(s.liveBytes - beforeTlab.liveBytes == N * ROUNDS * 768);
    atomic_store(&flushed, 1);
    cjw_reactor_leave();
}

void tlab_finish(void)
{
    cjw_reactor_check_ready();
    CjwGcStats s;
    cjw_gc_get_stats(&s);
    assert(s.allocatedBytesTotal - beforeTlab.allocatedBytesTotal == N * (ROUNDS * 768 + 32));
    cjw_collect();
    cjw_gc_get_stats(&s);
    assert(s.liveBytes <= beforeTlab.liveBytes);
    cjw_reactor_leave();
}

static void Worker(void* unit, void* future, void* type)
{
    (void)unit;
    assert(type == ti);
    void* self = New(16);
    CJ_MCC_SetCurrentCJThreadObject(self);
    struct { CjwRootFrame* prev; const CjwFrameRanges* ranges; uint32_t count; void* root; } f =
        { NULL, NULL, 1, New(16) };
    __cj_root_top = (CjwRootFrame*)&f;
    atomic_fetch_add(&arrived, 1);
    while (atomic_load(&arrived) < N) { cjw_safepoint(); }

    // Every worker parks inside MonitorWait with a live, independent shadow
    // stack. The last arrival wakes its peers with the mutex held recursively.
    CJ_MCC_MutexLock(&mutex);
    CJ_MCC_MutexLock(&mutex);
    if (++waiting == N) {
        CJ_MCC_MonitorNotifyAll(&monitor);
    } else {
        while (waiting < N) { assert(CJ_MCC_MonitorWait(&monitor, INT64_MAX)); }
        ++notified;
    }
    CJ_MCC_MutexUnlock(&mutex);
    assert(CJ_MCC_MutexCheckStatus(&mutex));
    CJ_MCC_MutexUnlock(&mutex);

    bool collector = parkedHostTest && !atomic_exchange(&collectorChosen, 1);
    if (collector) {
        // Force a parked host to contend for the heap during a stop before
        // the allocation-driven collections. Neither participant needs JS timers.
        while (!atomic_load(&hostParked)) { cjw_safepoint(); }
        cjw_heap_lock();
        cjw_world_stop();
        atomic_store(&worldStopped, 1);
        while (!atomic_load(&hostCalling)) {}
        __builtin_wasm_memory_atomic_wait32((int*)&hostCalling, 1, 20000000);
        cjw_world_resume();
        cjw_heap_unlock();
    }

    for (unsigned i = 0; i < ITERATIONS; ++i) {
        f.root = New(16);
        CJ_MCC_MutexLock(&mutex);
        ++counter;
        CJ_MCC_MutexUnlock(&mutex);
        if (!(i % 8)) {
            CjwHeapVerifyStats v;
            cjw_gc_verify_heap(&v);
            assert(v.objects >= 2 && !v.untraceable);
        }
        assert(cjw_heap_is_object(f.root) && cjw_heap_is_object(self));
        assert(CJ_MCC_GetCurrentCJThreadObject() == self);
    }
    if (collector) {
        while (!atomic_load(&hostIdle)) { cjw_safepoint(); }
        cjw_collect();
    }
    assert(CJ_MRT_GetCurrentCJThread() != NULL);
    __cj_root_top = NULL;
    *(uint32_t*)((uint8_t*)future + CJW_OBJECT_HEADER_SIZE + 4) = ITERATIONS;
    CJ_MCC_FutureNotifyAll(future);
}

void threads_finish(void);
void threads_test(unsigned parkedHost)
{
    cjw_reactor_check_ready();
    parkedHostTest = parkedHost != 0;
    CJ_MCC_MutexInit(&mutex);
    *(void**)(monitor.bytes + CJW_OBJECT_HEADER_SIZE) = &mutex;
    CJ_MCC_WaitQueueForMonitorInit(&monitor);
    CJ_MCC_MutexLock(&mutex);
    assert(!CJ_MCC_MonitorWait(&monitor, 10000) && CJ_MCC_MutexCheckStatus(&mutex));
    CJ_MCC_MutexUnlock(&mutex);
    for (unsigned i = 0; i < N; ++i) {
        cjw_add_root(&futures[i]);
        futures[i] = New(168);
        CJ_MCC_FutureInit(futures[i]);
        assert(CJ_MCC_NewCJThread(Worker, futures[i], NULL));
    }
    if (!parkedHostTest) {
        threads_finish();
        cjw_reactor_leave();
        return;
    }
    cjw_reactor_leave();
    atomic_store(&hostParked, 1);
    while (!atomic_load(&worldStopped)) {}
    atomic_store(&hostCalling, 1);
    for (unsigned i = 0; i < ITERATIONS; ++i) {
        uint32_t handle = cjw_handle_acquire(futures[0], 1);
        assert(cjw_handle_deref(handle, 1) == futures[0]);
        cjw_handle_release(handle, 1);
    }
    atomic_store(&hostIdle, 1);
    // Return to an idle host. The harness joins workers before re-entering.
}

void threads_finish(void)
{
    cjw_reactor_check_ready();
    for (unsigned i = 0; i < N; ++i) {
        CJ_MCC_FutureWait(futures[i], INT64_MAX);
        assert(CJ_MCC_FutureIsComplete(futures[i]));
        assert(*(uint32_t*)((uint8_t*)futures[i] + CJW_OBJECT_HEADER_SIZE + 4) == ITERATIONS);
        cjw_remove_root(&futures[i]);
    }
    assert(counter == N * ITERATIONS && notified == N - 1);
    cjw_collect();
    CjwGcStats s;
    cjw_gc_get_stats(&s);
    assert(s.collections >= N * ITERATIONS);
    cjw_reactor_leave();
}

void browser_wait_test(void)
{
    cjw_reactor_check_ready();
    SyncStorage f;
    CJ_MCC_FutureInit(&f);
    CJ_MCC_FutureWait(&f, INT64_MAX);
}

extern _Noreturn void CJ_MCC_ThrowException(void* exception);
static void ThrowTask(void* unit, void* arg, void* type)
{
    (void)unit;
    (void)type;
    CJ_MCC_ThrowException(arg);
}

void spawn_throw_test(void)
{
    cjw_reactor_check_ready();
    assert(CJ_MCC_NewCJThreadNoReturn(ThrowTask, New(16), NULL, ti));
    cjw_reactor_leave();
}

void after_throw_test(void)
{
    cjw_reactor_check_ready();
    cjw_collect();
    cjw_reactor_leave();
}

// ---------------------------------------------------------------------------
// Multithreaded finalizer drain race & stress test (-DCJW_THREADS=1).
enum { FIN_BATCH = 16, FIN_STRESS_ITERS = 64, FIN_STRESS_PER_ITER = 4 };
static _Alignas(8) uint8_t tiSlowFin[56];
static _Alignas(8) uint8_t tiFastFin[56];
static _Alignas(8) uint8_t tiStressFin[56];
static _Atomic unsigned fin1Entered, fin2Collected, slowFinRuns, fastFinRuns, stressFinRuns;

static void SlowFin(void* self, const void* outer)
{
    (void)self;
    (void)outer;
    atomic_store(&fin1Entered, 1);
    while (!atomic_load(&fin2Collected)) { cjw_safepoint(); }
    atomic_fetch_add(&slowFinRuns, 1);
}

static void FastFin(void* self, const void* outer)
{
    (void)self;
    (void)outer;
    atomic_fetch_add(&fastFinRuns, 1);
}

static void StressFin(void* self, const void* outer)
{
    (void)self;
    (void)outer;
    atomic_fetch_add(&stressFinRuns, 1);
}

static void InitFinTI(uint8_t* dst, void (*fn)(void*, const void*))
{
    *(int8_t*)(dst + CJW_TI_KIND_OFFSET) = (int8_t)-128;
    dst[CJW_TI_FLAG_OFFSET] = CJW_FLAG_HAS_FINALIZER_BIT;
    *(uint32_t*)(dst + CJW_TI_SIZE_OFFSET) = 8;
    *(void (**)(void*, const void*))(dst + CJW_TI_SOURCE_GENERIC_OFFSET) = fn;
}

static void DropFin(const void* fti)
{
    void* o = CJ_MCC_NewObject(fti, 16);
    (void)CJ_MCC_OnFinalizerCreated(o);
}

static void FinDrainerWorker(void* unit, void* arg, void* type)
{
    (void)unit; (void)arg; (void)type;
    DropFin(tiSlowFin);
    cjw_collect();
}

static void FinEnqueuerWorker(void* unit, void* arg, void* type)
{
    (void)unit; (void)arg; (void)type;
    while (!atomic_load(&fin1Entered)) { cjw_safepoint(); }
    for (unsigned i = 0; i < FIN_BATCH; ++i) { DropFin(tiFastFin); }
    // Collect enqueues FIN_BATCH items while FinDrainerWorker holds g_draining == 1.
    // FinEnqueuerWorker's drain returns immediately; FinDrainerWorker must drain them before exiting.
    cjw_collect();
    atomic_store(&fin2Collected, 1);
}

static void FinStressWorker(void* unit, void* arg, void* type)
{
    (void)unit; (void)arg; (void)type;
    for (unsigned i = 0; i < FIN_STRESS_ITERS; ++i) {
        for (unsigned j = 0; j < FIN_STRESS_PER_ITER; ++j) { DropFin(tiStressFin); }
        if ((i & 3u) == 0) { cjw_collect(); }
    }
}

void finalizers_race_test(void)
{
    cjw_reactor_check_ready();
    InitFinTI(tiSlowFin, SlowFin);
    InitFinTI(tiFastFin, FastFin);
    InitFinTI(tiStressFin, StressFin);
    assert(CJ_MCC_NewCJThreadNoReturn(FinDrainerWorker, NULL, NULL, ti));
    assert(CJ_MCC_NewCJThreadNoReturn(FinEnqueuerWorker, NULL, NULL, ti));
    cjw_reactor_leave();
}

void finalizers_race_finish(void)
{
    cjw_reactor_check_ready();
    // Do NOT call cjw_collect() here: all FIN_BATCH finalizers enqueued by worker 2 while worker 1
    // was draining must already have run (zero stranded finalizers).
    assert(atomic_load(&slowFinRuns) == 1);
    assert(atomic_load(&fastFinRuns) == FIN_BATCH);
    cjw_reactor_leave();
}

void finalizers_stress_test(void)
{
    cjw_reactor_check_ready();
    for (unsigned i = 0; i < N; ++i) {
        assert(CJ_MCC_NewCJThreadNoReturn(FinStressWorker, NULL, NULL, ti));
    }
    cjw_reactor_leave();
}

void finalizers_stress_finish(void)
{
    cjw_reactor_check_ready();
    cjw_collect();
    assert(atomic_load(&stressFinRuns) == N * FIN_STRESS_ITERS * FIN_STRESS_PER_ITER);
    CjwHeapVerifyStats v;
    cjw_gc_verify_heap(&v);
    assert(!v.untraceable);
    cjw_reactor_leave();
}
