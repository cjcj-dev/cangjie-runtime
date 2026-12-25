#define _POSIX_C_SOURCE 200809L
#include "CjWasmSync.h"
#include "CjWasmRuntime.h"
#ifdef CJW_WASIP3
#include "CjWasmWasip3.h"
#endif
#include <limits.h>
#include <stdlib.h>
#include <string.h>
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

// All issued handles stay visible from scheduling until detach, including
// tasks that have not yet acquired a worker. Registry operations never poll.
static void RegisterContext(CjwExecContext* ctx)
{
    ctx->id = NewId();
    ctx->next = contexts;
    contexts = ctx;
}

static void UnregisterContext(CjwExecContext* ctx)
{
    CjwExecContext** link = &contexts;
    while (*link != ctx) { link = &(*link)->next; }
    *link = ctx->next;
}

static void Attach(CjwExecContext* ctx, unsigned depth)
{
    LockRegistry();
    if (!ctx->id) { RegisterContext(ctx); }
    ctx->activeDepth = depth;
    ctx->rootTop = &__cj_root_top;
    current = ctx;
    UnlockRegistry();
    cjw_safepoint();
}

static bool IsCarrier(const CjwExecContext* ctx)
{
#ifdef CJW_WASIP3
    return ctx->carrier;
#else
    (void)ctx;
    return false;
#endif
}

void cjw_thread_counts(size_t* total, size_t* blocked)
{
    size_t nTotal = 0;
    size_t nBlocked = 0;
    LockRegistry();
    for (CjwExecContext* ctx = contexts; ctx != NULL; ctx = ctx->next) {
        if (IsCarrier(ctx)) { continue; }
        ++nTotal;
        if (ctx->activeDepth == 0) { ++nBlocked; }
    }
    UnlockRegistry();
    if (total != NULL) { *total = nTotal ? nTotal : 1u; }
    if (blocked != NULL) { *blocked = nBlocked; }
}

CjwExecContext* cjw_context(void)
{
    if (!current) { Attach(&local, 1); }
    return current;
}

CjwExecContext* cjw_host_context(void)
{
    if (!current) { Attach(&local, 0); }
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

// The parked context stays registered, including its exception and TLAB.
// Move the shadow chain out of TLS before giving that slot to the other
// context. STW must see the depth change and the new root slots together.
CjwExecContext* cjw_switch_context(CjwExecContext* next, bool finishing)
{
    CjwExecContext* prev = current;
    if (finishing) { cjw_tlab_return(prev); }
    LockRegistry();
    if (finishing) {
        UnregisterContext(prev);
    } else {
        prev->parkedTop = __cj_root_top;
        prev->rootTop = &prev->parkedTop;
        prev->parkedDepth = prev->activeDepth;
        prev->activeDepth = 0;
    }
    if (!next->id) {
        RegisterContext(next);
        next->parkedDepth = 1;
    }
    __cj_root_top = next->parkedTop;
    next->parkedTop = NULL;
    next->rootTop = &__cj_root_top;
    next->activeDepth = next->parkedDepth;
    current = next;
    UnlockRegistry();
    return prev;
}

// The suspended task keeps `ownerTop`. Calls that enter meanwhile run in the host context, whose own frames
// stay reachable through the returned slot. Returns NULL when the host context itself is suspending.
CjwRootFrame** cjw_enter_host(CjwRootFrame** ownerTop)
{
    if (current == &local || !local.rootTop) { return NULL; }
    LockRegistry();
    CjwRootFrame** hostTop = local.rootTop;
    local.rootTop = &__cj_root_top;
    current->rootTop = ownerTop;
    current = &local;
    UnlockRegistry();
    return hostTop;
}

void cjw_leave_host(CjwExecContext* owner, CjwRootFrame** hostTop)
{
    LockRegistry();
    local.rootTop = hostTop;
    owner->rootTop = &__cj_root_top;
    current = owner;
    UnlockRegistry();
}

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

bool cjw_heap_locked(void)
{
#ifdef __wasm_atomics__
    return heapDepth != 0;
#else
    return false;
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
    // Includes parked owners. Flush before the begin hook or verifier can
    // observe the heap, and before any bitmap pointers change.
    for (CjwExecContext* c = contexts; c; c = c->next) { cjw_tlab_return(c); }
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
        if (c->rootTop) { chain(*c->rootTop); }
        root(c->inFlightException, &c->inFlightException);
        root(c->currentThreadObj, &c->currentThreadObj);
        root(c->taskRoot, &c->taskRoot);
    }
}

void cjw_thread_detach(void)
{
    if (!current) { return; }
    cjw_heap_lock();
    cjw_tlab_return(current);
    LockRegistry();
    UnregisterContext(current);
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

static CjwExecContext* FindThread(void* handle)
{
    for (CjwExecContext* c = contexts; c; c = c->next) {
        if (c->id == (uintptr_t)handle) { return c; }
    }
    return NULL;
}

static int ThreadState(const CjwExecContext* ctx)
{
    if (!ctx->rootTop) { return 1; } // ready
    return ctx->activeDepth ? 2 : 3; // running or pending
}

int64_t CJ_MRT_GetCJThreadState(void* handle)
{
    LockRegistry();
    CjwExecContext* ctx = FindThread(handle);
    int state = ctx ? ThreadState(ctx) : -1; // native idle/invalid handle
    UnlockRegistry();
    return state;
}

void CJ_MRT_SetCJThreadName(void* handle, const uint8_t* name, size_t len)
{
    if (!name) { return; }
    LockRegistry();
    CjwExecContext* ctx = FindThread(handle);
    if (ctx) {
        if (len >= sizeof(ctx->name)) { len = sizeof(ctx->name) - 1; }
        memcpy(ctx->name, name, len);
        ctx->name[len] = 0;
    }
    UnlockRegistry();
}

typedef struct {
    uint32_t id;
    int state;
    char name[sizeof(local.name)];
} ThreadRecord;

static ThreadRecord CopyRecord(const CjwExecContext* ctx)
{
    ThreadRecord r = { .id = ctx->id, .state = ThreadState(ctx) };
    memcpy(r.name, ctx->name, sizeof(r.name));
    return r;
}

_Static_assert(offsetof(CjwThreadSnapshot, id) == 8 && offsetof(CjwThreadSnapshot, stackTrace) == 16 &&
    offsetof(CjwThreadSnapshot, state) == 24 && sizeof(CjwThreadSnapshot) == 32, "ThreadSnapshotInfo layout");

static CjwThreadSnapshot MakeSnapshot(const ThreadRecord* r, void* trace, const void* charArray)
{
    size_t len = strlen(r->name);
    void* name = CJ_MCC_NewArray8(charArray, len, 0);
    memcpy((uint8_t*)name + CJW_ARRAY_HEADER_SIZE, r->name, len);
    return (CjwThreadSnapshot){ name, r->id, trace, r->state };
}

CjwThreadSnapshot CJ_MCC_GetCurrentThreadSnapshot(const void* stackArray, const void* charArray)
{
    CjwExecContext* ctx = cjw_context();
    LockRegistry();
    ThreadRecord record = CopyRecord(ctx);
    UnlockRegistry();
    struct { CjwRootFrame* prev; const CjwFrameRanges* ranges; uint32_t nslots; void* trace; } frame =
        { __cj_root_top, NULL, 1, NULL };
    __cj_root_top = (CjwRootFrame*)&frame;
    frame.trace = CJ_MCC_NewArrayGeneric(stackArray, 0);
    CjwThreadSnapshot result = MakeSnapshot(&record, frame.trace, charArray);
    __cj_root_top = frame.prev;
    return result;
}

void* CJ_MCC_GetAllThreadSnapshot(const void* snapshotArray, const void* stackArray, const void* charArray)
{
    (void)cjw_context();
    LockRegistry();
    size_t count = 0;
    for (CjwExecContext* c = contexts; c; c = c->next) { count += !IsCarrier(c); }
    ThreadRecord* records = calloc(count, sizeof(*records));
    if (!records) { cjw_unsupported("allocating thread snapshot records", CJW_RC_UNSUPPORTED); }
    size_t i = 0;
    for (CjwExecContext* c = contexts; c; c = c->next) {
        if (!IsCarrier(c)) { records[i++] = CopyRecord(c); }
    }
    UnlockRegistry();

    void* array = NULL;
    void* trace = NULL;
    cjw_add_root(&array);
    cjw_add_root(&trace);
    array = CJ_MCC_NewArrayGeneric(snapshotArray, count);
    trace = CJ_MCC_NewArrayGeneric(stackArray, 0);
    CjwThreadSnapshot* entries = (CjwThreadSnapshot*)((uint8_t*)array + CJW_ARRAY_HEADER_SIZE);
    for (i = 0; i < count; ++i) { entries[i] = MakeSnapshot(&records[i], trace, charArray); }
    free(records);
    cjw_remove_root(&trace);
    cjw_remove_root(&array);
    return array;
}

typedef struct {
    CjwRootFrame* parentTop;
    void* execute;
    void* closure;
} ExclusiveCall;

static void InvokeExclusive(void* data)
{
    ExclusiveCall* call = data;
    // The two AutoEnv payload slots hold the generic and concrete wrappers.
    // std.core.ExclusiveScope.run uses the concrete Unit wrapper. Its ABI is
    // (sret, environment, closure argument, environment TypeInfo).
    typedef void (*ExecuteUnit)(void*, void*, void*, const void*);
    ExecuteUnit execute;
    memcpy(&execute, (uint8_t*)call->execute + CJW_OBJECT_HEADER_SIZE + sizeof(void*), sizeof(execute));
    _Alignas(8) uint8_t unit = 0;
    execute(&unit, call->execute, call->closure, CJ_MCC_GetTypeForAny(call->execute));
}

// A scope excludes drains on its worker until cleanup, even while another
// stack is current. JSPI always resumes on the same worker, in any order.
static CJW_TLS unsigned exclusiveDepth;

bool cjw_in_exclusive_scope(void) { return exclusiveDepth != 0; }

static void LeaveExclusive(void* data, bool unwinding)
{
    if (unwinding) { __cj_root_top = ((ExclusiveCall*)data)->parentTop; }
    --exclusiveDepth;
}

void CJ_MCC_ExclusiveScope(void* execute, void* closure)
{
    ExclusiveCall call = { __cj_root_top, execute, closure };
    (void)cjw_context();
    ++exclusiveDepth;
    cjw_call_with_cleanup(InvokeExclusive, &call, LeaveExclusive);
}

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
    Waiter* waiters;
} WaitQueue;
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
#elif defined(CJW_WASIP3)
    // Waiters recheck their word after every step, so cjw_notify_word has nothing to do.
    return cjw_wasip3_wait_word(word, expected, ns);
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
#ifdef CJW_WASIP3
    return (int64_t)cjw_wasip3_monotonic_now();
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) { __builtin_trap(); }
    return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
#endif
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
static void MonitorNotify(Mutex* mutex, Waiter** waiters, bool all)
{
    if (!CJ_MCC_MutexCheckStatus(mutex)) { __builtin_trap(); }
    while (*waiters) {
        Waiter* w = *waiters;
        *waiters = w->next;
        atomic_store(&w->signaled, 1);
        cjw_notify_word(&w->signaled, 1);
        if (!all) { break; }
    }
}
typedef struct {
    Mutex* mutex;
    Waiter** waiters;
    Waiter self;
    uint64_t depth;
    int64_t ns;
    bool reentered;
} MonitorScope;

static void ReenterMonitor(MonitorScope* scope)
{
    CJ_MCC_MutexLock(scope->mutex);
    scope->mutex->depth = scope->depth;
    scope->reentered = true;
    if (atomic_load(&scope->self.signaled)) { return; }
    Waiter** link = scope->waiters;
    while (*link != &scope->self) { link = &(*link)->next; }
    *link = scope->self.next;
}

// Both the wait and the lock can start a task that throws.
static void AwaitMonitor(void* data)
{
    MonitorScope* scope = data;
    AwaitSignal(&scope->self.signaled, scope->ns);
    ReenterMonitor(scope);
}

static void LeaveMonitor(void* data, bool unwinding)
{
    (void)unwinding;
    MonitorScope* scope = data;
    if (scope->reentered) { return; }
    ++exclusiveDepth; // starts no task: its exception would escape from this cleanup
    ReenterMonitor(scope);
    --exclusiveDepth;
}

static uint8_t MonitorWait(Mutex* mutex, Waiter** waiters, int64_t ns)
{
    if (!CJ_MCC_MutexCheckStatus(mutex)) { __builtin_trap(); }
    if (ns <= 0) { return false; }
#if defined(__wasm_atomics__) && defined(CJW_JS)
    if (cjw_js_is_main_thread()) { __builtin_trap(); }
#endif
    MonitorScope scope = { .mutex = mutex, .waiters = waiters, .self = { .next = *waiters },
        .depth = mutex->depth, .ns = ns };
    *waiters = &scope.self;
    mutex->depth = 1;
    CJ_MCC_MutexUnlock(mutex);
    cjw_call_with_cleanup(AwaitMonitor, &scope, LeaveMonitor);
    return atomic_load(&scope.self.signaled) != 0;
}

void CJ_MCC_MonitorNotify(void* ptr)
{
    Monitor* m = ptr;
    MonitorNotify(m->mutex, &m->waiters, false);
}

void CJ_MCC_MonitorNotifyAll(void* ptr)
{
    Monitor* m = ptr;
    MonitorNotify(m->mutex, &m->waiters, true);
}

uint8_t CJ_MCC_MonitorWait(void* ptr, int64_t ns)
{
    Monitor* m = ptr;
    return MonitorWait(m->mutex, &m->waiters, ns);
}

int32_t CJ_MCC_WaitQueueInit(void* ptr)
{
    ((WaitQueue*)ptr)->waiters = NULL;
    return 0;
}

uint8_t CJ_MCC_MultiConditionMonitorWait(void* monitor, void* queue, int64_t ns)
{
    return MonitorWait(((Monitor*)monitor)->mutex, &((WaitQueue*)queue)->waiters, ns);
}

void CJ_MCC_MultiConditionMonitorNotify(void* monitor, void* queue)
{
    MonitorNotify(((Monitor*)monitor)->mutex, &((WaitQueue*)queue)->waiters, false);
}

void CJ_MCC_MultiConditionMonitorNotifyAll(void* monitor, void* queue)
{
    MonitorNotify(((Monitor*)monitor)->mutex, &((WaitQueue*)queue)->waiters, true);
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
    void* typeInfo;
    CjwExecContext ctx;
} Task;

#ifndef __wasm_atomics__
typedef struct { Task* head; Task* tail; } CjwReadyQueue;
static CjwReadyQueue ready;
#endif

typedef struct {
    Task* task;
    unsigned parentDepth;
    CjwExecContext* parent;
    CjwRootFrame* parentTop;
} TaskScope;

static void ExecuteTask(void* data)
{
    TaskScope* scope = data;
    unsigned char unit = 0;
    scope->task->execute(&unit, scope->task->ctx.taskRoot, scope->task->typeInfo);
}

static void FinishTask(void* data, bool unwinding)
{
    TaskScope* scope = data;
    // Frames of the task body have unwound. Detaching can itself safepoint.
    __cj_root_top = NULL;
    if (unwinding && scope->parent && scope->task->ctx.inFlightException) {
        scope->parent->inFlightException = scope->task->ctx.inFlightException;
    }
    cjw_thread_detach();
    free(scope->task);
    if (scope->parent) {
        current = scope->parent;
        __cj_root_top = scope->parentTop;
        current->rootTop = &__cj_root_top;
        cjw_restore_activity(scope->parentDepth);
    }
}

static void* RunTask(void* arg)
{
    Task* task = arg;
    TaskScope scope = { .task = task, .parent = current, .parentTop = __cj_root_top };
    if (current) {
        scope.parentDepth = cjw_park_activity();
        current->rootTop = &scope.parentTop;
    }
    __cj_root_top = NULL;
    Attach(&task->ctx, 1);
    cjw_call_with_cleanup(ExecuteTask, &scope, FinishTask);
    return NULL;
}

#ifdef CJW_WASIP3
static void RunTaskOnFiber(void* task)
{
    cjw_context()->carrier = true;
    RunTask(task);
}
#endif

bool cjw_sched_drain_one(void)
{
#ifdef __wasm_atomics__
    return false;
#else
    Task* task = ready.head;
    if (!task || cjw_in_exclusive_scope()) { return false; }
    ready.head = task->next;
    if (!ready.head) { ready.tail = NULL; }
    (void)cjw_context();
#ifdef CJW_WASIP3
    cjw_wasip3_run_fiber(RunTaskOnFiber, task);
#else
    RunTask(task);
#endif
    return true;
#endif
}

static void* Spawn(void* fn, void* arg, void* typeInfo)
{
    (void)cjw_context();
    Task* task = calloc(1, sizeof(*task));
    if (!task) { return NULL; }

    task->execute = fn;
    task->ctx.taskRoot = arg;
    task->typeInfo = typeInfo;
    LockRegistry();
    RegisterContext(&task->ctx);
    uint32_t id = task->ctx.id;
    UnlockRegistry();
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
        LockRegistry();
        UnregisterContext(&task->ctx);
        UnlockRegistry();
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
