#define _POSIX_C_SOURCE 200809L
#include "CjWasmSync.h"
#include "CjWasmRuntime.h"
#include <limits.h>
#include <stdlib.h>
#include <time.h>
#ifdef __wasm_atomics__
#include <pthread.h>
#endif

CJW_TLS CjwRootFrame* __cj_root_top;
static CJW_TLS CjwExecContext local;
static CJW_TLS CjwExecContext* current;
static CjwExecContext* contexts;
static _Atomic uint32_t nextId = 1;
#ifdef __wasm_atomics__
static atomic_flag registryLock = ATOMIC_FLAG_INIT;
static atomic_flag heapLock = ATOMIC_FLAG_INIT;
static _Atomic bool stopping;
static CJW_TLS unsigned heapDepth;
static void LockRegistry(void)
{
    while (atomic_flag_test_and_set_explicit(&registryLock, memory_order_acquire)) {}
}
static void UnlockRegistry(void) { atomic_flag_clear_explicit(&registryLock, memory_order_release); }
#else
static void LockRegistry(void) {}
static void UnlockRegistry(void) {}
#endif

static uint32_t NewId(void)
{
    uint32_t id = atomic_fetch_add(&nextId, 1);
    if (!id) { __builtin_trap(); }
    return id;
}

static void Attach(CjwExecContext* ctx, uint32_t id, unsigned depth)
{
    LockRegistry();
    ctx->id = id;
    ctx->activeDepth = depth;
    ctx->rootTop = &__cj_root_top;
    ctx->next = contexts;
    contexts = current = ctx;
    UnlockRegistry();
    cjw_safepoint();
}

CjwExecContext* cjw_context(void)
{
    if (!current) { Attach(&local, NewId(), 1); }
    return current;
}

CjwExecContext* cjw_host_context(void)
{
    if (!current) { Attach(&local, NewId(), 0); }
    return current;
}

unsigned cjw_park_activity(void)
{
    CjwExecContext* ctx = cjw_context();
    LockRegistry();
    unsigned depth = ctx->activeDepth;
    ctx->activeDepth = 0;
    UnlockRegistry();
    return depth;
}

void cjw_park(void) { (void)cjw_park_activity(); }

void cjw_restore_activity(unsigned depth)
{
    CjwExecContext* ctx = cjw_context();
    for (;;) {
        LockRegistry();
#ifdef __wasm_atomics__
        if (atomic_load(&stopping)) {
            ctx->activeDepth = 0;
            UnlockRegistry();
            continue;
        }
#endif
        ctx->activeDepth = depth;
        UnlockRegistry();
        return;
    }
}

void cjw_resume(void) { cjw_restore_activity(1); }

void cjw_safepoint(void)
{
#ifdef __wasm_atomics__
    if (!heapDepth && atomic_load_explicit(&stopping, memory_order_acquire)) {
        unsigned depth = cjw_park_activity();
        cjw_restore_activity(depth);
    }
#endif
}

void CJ_MCC_HandleSafepoint(void) { cjw_safepoint(); }

void cjw_heap_lock(void)
{
    (void)cjw_context();
#ifdef __wasm_atomics__
    if (heapDepth) { ++heapDepth; return; }
    while (atomic_flag_test_and_set_explicit(&heapLock, memory_order_acquire)) { cjw_safepoint(); }
    heapDepth = 1;
#endif
}

void cjw_heap_unlock(void)
{
#ifdef __wasm_atomics__
    if (!--heapDepth) { atomic_flag_clear_explicit(&heapLock, memory_order_release); }
#endif
}

// The heap lock elects one collector. Hold registryLock from the final
// acknowledgement through tracing so a newly attaching worker cannot enter.
void cjw_world_stop(void)
{
    (void)cjw_context();
#ifdef __wasm_atomics__
    atomic_store(&stopping, true);
    for (;;) {
        LockRegistry();
        CjwExecContext* c = contexts;
        while (c && (c == current || !c->activeDepth)) { c = c->next; }
        if (!c) { break; }
        UnlockRegistry();
    }
#endif
}

void cjw_world_resume(void)
{
#ifdef __wasm_atomics__
    atomic_store(&stopping, false);
    UnlockRegistry();
#endif
}

void cjw_trace_contexts(CjwVisitChain chain, CjwVisitRoot root)
{
    for (CjwExecContext* c = contexts; c; c = c->next) {
        chain(*c->rootTop);
        root(c->inFlightException, &c->inFlightException);
        root(c->currentThreadObj, &c->currentThreadObj);
        root(c->taskRoot, &c->taskRoot);
        // Sweep reconstructs every free list, including these unused cells.
        c->tlab = NULL;
    }
}

void cjw_thread_detach(void)
{
    if (!current) { return; }
    cjw_heap_lock();
    cjw_tlab_return(current);
    LockRegistry();
    CjwExecContext** link = &contexts;
    while (*link != current) { link = &(*link)->next; }
    *link = current->next;
    *current = (CjwExecContext){0};
    current = NULL;
    __cj_root_top = NULL;
    UnlockRegistry();
    cjw_heap_unlock();
}

void CJ_MCC_SetCurrentCJThreadObject(void* obj) { cjw_context()->currentThreadObj = obj; }
bool CJ_MCC_IsThreadObjectInited(void) { return cjw_context()->currentThreadObj != NULL; }
void* CJ_MCC_GetCurrentCJThreadObject(void) { return cjw_context()->currentThreadObj; }
void* CJ_MRT_GetCurrentCJThreadObject(void) { return CJ_MCC_GetCurrentCJThreadObject(); }
void* CJ_MRT_GetCurrentCJThread(void) { return (void*)(uintptr_t)cjw_context()->id; }
int64_t CJ_MRT_GetCJThreadId(void* handle) { return (uintptr_t)handle; }

// Managed fields precede the runtime-owned state in each 168-byte sync object.
typedef struct {
    _Alignas(8) char header[CJW_OBJECT_HEADER_SIZE];
    _Atomic uint64_t owner;
    uint64_t depth;
    _Atomic uint64_t state;
    _Atomic uint32_t sequence;
} Mutex;
typedef struct Waiter {
    struct Waiter* next;
    _Atomic uint32_t signaled;
} Waiter;
typedef struct {
    _Alignas(8) char header[CJW_OBJECT_HEADER_SIZE];
    Mutex* mutex;
    Waiter* waiters;
} Monitor;
typedef struct {
    _Alignas(8) char header[CJW_OBJECT_HEADER_SIZE];
    void* managed[4];
    _Atomic uint32_t done;
} Future;

void cjw_notify_word(_Atomic uint32_t* word, int count)
{
#ifdef __wasm_atomics__
    __builtin_wasm_memory_atomic_notify((int*)word, count);
#else
    (void)word;
    (void)count;
#endif
}

#ifdef CJW_JS
#ifdef __wasm_atomics__
__attribute__((import_module("cangjie_threads"), import_name("is_main_thread")))
extern int cjw_js_is_main_thread(void);
// Use the wasi-libc pthread bootstrap on both hosts. The pool starts its
// worker instance at wasi_thread_start(tid, startArgs), with shared memory.
__attribute__((import_module("cangjie_threads"), import_name("spawn")))
extern int cjw_js_pool_spawn(void* startArgs);
int __imported_wasi_thread_spawn(void* startArgs) { return cjw_js_pool_spawn(startArgs); }
#endif
#endif

bool cjw_wait_word(_Atomic uint32_t* word, uint32_t expected, int64_t ns)
{
#ifdef __wasm_atomics__
#ifdef CJW_JS
    if (cjw_js_is_main_thread()) { __builtin_trap(); }
#endif
    unsigned depth = cjw_park_activity();
    int status = __builtin_wasm_memory_atomic_wait32((int*)word, (int)expected, ns);
    cjw_restore_activity(depth);
    return status != 2;
#else
    (void)ns;
    if (atomic_load(word) != expected) { return true; }
    if (cjw_sched_drain_one()) { return true; }
    if (ns >= 0 && ns != INT64_MAX) { return false; }
    cjw_unsupported("waiting without a runnable task", CJW_RC_THREADS);
#endif
}

_Static_assert(offsetof(Mutex, owner) == 8 && offsetof(Mutex, depth) == 16 &&
    offsetof(Mutex, state) == 24, "compiler mutex fast path");
int64_t GetCJThreadIdForMutexOpt(void) { return cjw_context()->id; }

int32_t CJ_MCC_MutexInit(void* ptr)
{
    Mutex* m = ptr;
    atomic_init(&m->owner, 0);
    m->depth = 0;
    atomic_init(&m->state, 0);
    atomic_init(&m->sequence, 0);
    return 0;
}
bool CJ_MCC_MutexCheckStatus(const void* ptr)
{
    return atomic_load(&((const Mutex*)ptr)->owner) == cjw_context()->id;
}
bool CJ_MCC_MutexTryLock(void* ptr)
{
    Mutex* m = ptr;
    uint32_t id = cjw_context()->id;
    if (atomic_load(&m->owner) != id) {
        uint64_t expected = 0;
        if (!atomic_compare_exchange_strong(&m->state, &expected, 4)) { return false; }
        atomic_store(&m->owner, id);
    }
    ++m->depth;
    return true;
}
void CJ_MCC_MutexLock(void* ptr)
{
    Mutex* m = ptr;
    while (!CJ_MCC_MutexTryLock(m)) {
        uint32_t seq = atomic_load(&m->sequence);
        if (atomic_load(&m->state)) { (void)cjw_wait_word(&m->sequence, seq, -1); }
    }
}
void CJ_MCC_MutexUnlock(void* ptr)
{
    Mutex* m = ptr;
    if (!CJ_MCC_MutexCheckStatus(m)) { __builtin_trap(); }
    if (!--m->depth) {
        atomic_store(&m->owner, 0);
        atomic_store(&m->state, 0);
        atomic_fetch_add(&m->sequence, 1);
        cjw_notify_word(&m->sequence, 1);
    }
}
void CJ_MCC_MutexLockSlowPath(void* ptr) { CJ_MCC_MutexLock(ptr); }
static int64_t NanoTime(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) { __builtin_trap(); }
    return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

static void AwaitSignal(_Atomic uint32_t* word, int64_t ns)
{
    if (atomic_load(word)) { return; }
    int64_t start = NanoTime(), remaining = ns;
    while (!atomic_load(word)) {
        if (!cjw_wait_word(word, 0, remaining)) { break; }
        if (ns >= 0 && ns != INT64_MAX) {
            remaining = ns - (NanoTime() - start);
            if (remaining <= 0) { break; }
        }
    }
}

int32_t CJ_MCC_WaitQueueForMonitorInit(void* ptr)
{
    ((Monitor*)ptr)->waiters = NULL;
    return 0;
}

// Monitor callers own the associated recursive Mutex. A private futex per
// waiter makes notify-one distinct from notify-all even during unlock-to-wait.
static void MonitorNotify(Monitor* m, bool all)
{
    if (!CJ_MCC_MutexCheckStatus(m->mutex)) { __builtin_trap(); }
    while (m->waiters) {
        Waiter* w = m->waiters;
        m->waiters = w->next;
        atomic_store(&w->signaled, 1);
        cjw_notify_word(&w->signaled, 1);
        if (!all) { break; }
    }
}
void CJ_MCC_MonitorNotify(void* ptr) { MonitorNotify(ptr, false); }
void CJ_MCC_MonitorNotifyAll(void* ptr) { MonitorNotify(ptr, true); }
uint8_t CJ_MCC_MonitorWait(void* ptr, int64_t ns)
{
    Monitor* m = ptr;
    Mutex* mutex = m->mutex;
    if (!CJ_MCC_MutexCheckStatus(mutex)) { __builtin_trap(); }
    if (ns <= 0) { return false; }
#if defined(__wasm_atomics__) && defined(CJW_JS)
    if (cjw_js_is_main_thread()) { __builtin_trap(); }
#endif
    Waiter w = { .next = m->waiters };
    m->waiters = &w;
    uint64_t depth = mutex->depth;
    mutex->depth = 1;
    CJ_MCC_MutexUnlock(mutex);
    AwaitSignal(&w.signaled, ns);
    CJ_MCC_MutexLock(mutex);
    mutex->depth = depth;
    if (atomic_load(&w.signaled)) { return true; }
    Waiter** link = &m->waiters;
    while (*link != &w) { link = &(*link)->next; }
    *link = w.next;
    return false;
}

void CJ_MCC_FutureInit(void* ptr) { atomic_init(&((Future*)ptr)->done, 0); }
uint8_t CJ_MCC_FutureIsComplete(const void* ptr) { return atomic_load(&((const Future*)ptr)->done) != 0; }
void CJ_MCC_FutureNotifyAll(void* ptr)
{
    Future* f = ptr;
    atomic_store(&f->done, 1);
    cjw_notify_word(&f->done, INT_MAX);
}
void CJ_MCC_FutureWait(void* ptr, int64_t ns)
{
    AwaitSignal(&((Future*)ptr)->done, ns);
}
void CJ_MRT_FutureWait(void* ptr, int64_t ns) { CJ_MCC_FutureWait(ptr, ns); }

// Cangjie Unit uses an indirect return slot. Generic Future.execute receives
// the receiver and its TypeInfo after the return slot.
typedef struct Task {
    struct Task* next;
    void (*execute)(void*, void*, void*);
    void* arg;
    void* typeInfo;
    uint32_t id;
} Task;

#ifndef __wasm_atomics__
typedef struct { Task* head; Task* tail; } CjwReadyQueue;
static CjwReadyQueue ready;
#endif

typedef struct {
    Task* task;
    CjwExecContext ctx;
    CjwExecContext* parent;
    CjwRootFrame* parentTop;
} TaskScope;

static void ExecuteTask(void* data)
{
    TaskScope* scope = data;
    unsigned char unit = 0;
    scope->task->execute(&unit, scope->ctx.taskRoot, scope->task->typeInfo);
}

static void FinishTask(void* data, bool unwinding)
{
    TaskScope* scope = data;
    // Frames of the task body have unwound. Detaching can itself safepoint.
    __cj_root_top = NULL;
    if (unwinding && scope->parent && scope->ctx.inFlightException) {
        scope->parent->inFlightException = scope->ctx.inFlightException;
    }
    cjw_thread_detach();
    free(scope->task);
    if (scope->parent) {
        current = scope->parent;
        __cj_root_top = scope->parentTop;
        current->rootTop = &__cj_root_top;
    }
}

static void* RunTask(void* arg)
{
    Task* task = arg;
    TaskScope scope = { .task = task, .parent = current, .parentTop = __cj_root_top };
    if (current) { current->rootTop = &scope.parentTop; }
    __cj_root_top = NULL;
    Attach(&scope.ctx, task->id, 1);
    scope.ctx.taskRoot = task->arg;
    cjw_remove_root(&task->arg);
    cjw_call_with_cleanup(ExecuteTask, &scope, FinishTask);
    return NULL;
}

bool cjw_sched_drain_one(void)
{
#ifdef __wasm_atomics__
    return false;
#else
    Task* task = ready.head;
    if (!task) { return false; }
    ready.head = task->next;
    if (!ready.head) { ready.tail = NULL; }
    (void)cjw_context();
    RunTask(task);
    return true;
#endif
}

static void* Spawn(void* fn, void* arg, void* typeInfo)
{
    (void)cjw_context();
    Task* task = calloc(1, sizeof(*task));
    if (!task) { return NULL; }
    uint32_t id = NewId();
    task->id = id;
    task->execute = fn;
    task->arg = arg;
    task->typeInfo = typeInfo;
    cjw_add_root(&task->arg);
#ifdef __wasm_atomics__
    // wasi-libc builds the worker stack and TLS block and calls wasi_thread_spawn.
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_t worker;
    unsigned depth = cjw_park_activity();
    int error = pthread_create(&worker, &attr, RunTask, task);
    cjw_restore_activity(depth);
    pthread_attr_destroy(&attr);
    if (error) {
        cjw_remove_root(&task->arg);
        free(task);
        return NULL;
    }
#else
    if (ready.tail) { ready.tail->next = task; }
    else { ready.head = task; }
    ready.tail = task;
#endif
    return (void*)(uintptr_t)id;
}
void* CJ_MCC_NewCJThread(void* fn, void* future, void* scheduler)
{
    (void)scheduler;
    return Spawn(fn, future, *(void**)future);
}
void* CJ_MCC_NewCJThreadNoReturn(void* fn, void* closure, void* scheduler, void* typeInfo)
{
    (void)scheduler;
    return Spawn(fn, closure, typeInfo);
}
