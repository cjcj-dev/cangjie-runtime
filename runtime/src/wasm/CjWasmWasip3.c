// Fiber scheduler over one Component Model waitable set.
//
// Core Wasm cannot leave a call frame parked and return to the host, so a suspended fiber keeps its
// engine frames and runs its siblings above them. Fibers therefore resume in LIFO order.
#include "CjWasmWasip3.h"
#include "CjWasmRuntime.h"
#include <stdlib.h>
#include <string.h>

CJW_P3_IMPORT("waitable-set-new") uint32_t cjw_p3_import_ws_new(void);
CJW_P3_IMPORT("waitable-set-wait") uint32_t cjw_p3_import_ws_wait(uint32_t ws, uint32_t payload);
CJW_P3_IMPORT("waitable-set-poll") uint32_t cjw_p3_import_ws_poll(uint32_t ws, uint32_t payload);
CJW_P3_IMPORT("waitable-set-drop") void cjw_p3_import_ws_drop(uint32_t ws);
CJW_P3_IMPORT("waitable-join") void cjw_p3_import_waitable_join(uint32_t waitable, uint32_t ws);
CJW_P3_IMPORT("subtask-cancel") uint32_t cjw_p3_import_subtask_cancel(uint32_t subtask);
CJW_P3_IMPORT("subtask-drop") void cjw_p3_import_subtask_drop(uint32_t subtask);
CJW_P3_IMPORT("task-return-run") void cjw_p3_import_task_return_run(int32_t discriminant);
CJW_P3_IMPORT("monotonic-now") uint64_t cjw_p3_import_monotonic_now(void);
CJW_P3_IMPORT("monotonic-wait-for") uint32_t cjw_p3_import_monotonic_wait_for(uint64_t ns);

extern void __wasm_call_ctors(void);
extern void __wasm_call_dtors(void);
extern int __main_void(void); // wasi-libc: collects argv and calls __main_argc_argv

// Both records live on the stack of the waiting fiber.
typedef struct Waiter {
    struct Waiter* next;
    uint32_t handle;
    uint32_t event;
    CjwP3Cancel cancel; // stops the operation if an exception interrupts the wait
    bool ownsSubtask;   // drop the handle when the wait ends, however it ends
    const struct Waiter* until; // timer that ends the wait early, or NULL
    uint32_t payload;
    bool ready;
} Waiter;

// Both ends of a stream or future created here. An end is 0 once closed or handed over.
typedef struct Pair {
    struct Pair* next;
    uint32_t ends[2];
} Pair;

typedef struct WordWait {
    struct WordWait* next;
    _Atomic uint32_t* word;
    uint32_t expected;
    int64_t ns;
    bool changed;
} WordWait;

static Waiter* waiters;
static WordWait* wordWaits;
static Pair* pairs;
static uint32_t waitSet;
static uint32_t pending; // joined waiters without their event
static uint64_t completed;
static uint32_t eventPayload[2]; // waitable handle, event-specific code
static bool insideRun;
static int mainResult;

uint32_t cjw_wasip3_pending_waitables(void) { return pending; }
uint64_t cjw_wasip3_completed_events(void) { return completed; }
uint64_t cjw_wasip3_monotonic_now(void) { return cjw_p3_import_monotonic_now(); }

static bool Dispatch(uint32_t event)
{
    if (event == CJW_P3_EVENT_NONE) { return false; }
    Waiter* w = waiters;
    while (w && w->handle != eventPayload[0]) { w = w->next; }
    if (!w || w->ready || w->event != event) { __builtin_trap(); }
    // A subtask also reports STARTING -> STARTED.
    if (event == CJW_P3_EVENT_SUBTASK && eventPayload[1] < CJW_P3_SUBTASK_RETURNED) { return true; }
    w->payload = eventPayload[1];
    w->ready = true;
    --pending;
    ++completed;
    return true;
}

// Progress without blocking. Deliver first: a waiter that is ready resumes before more siblings
// stack up above it.
static bool Poll(void)
{
    return pending && Dispatch(cjw_p3_import_ws_poll(waitSet, (uint32_t)(uintptr_t)eventPayload));
}

static bool Step(void) { return Poll() || cjw_sched_drain_one(); }

static void Block(void)
{
    (void)Dispatch(cjw_p3_import_ws_wait(waitSet, (uint32_t)(uintptr_t)eventPayload));
}

void cjw_wasip3_track_pair(uint32_t rx, uint32_t tx)
{
    Pair* p = malloc(sizeof(*p));
    if (!p) { cjw_unsupported("allocating WASI 0.3 channel tracking", CJW_RC_UNSUPPORTED); }
    *p = (Pair){ .next = pairs, .ends = { rx, tx } };
    pairs = p;
}

void cjw_wasip3_release_end(uint32_t handle)
{
    for (Pair** link = &pairs; *link; link = &(*link)->next) {
        Pair* p = *link;
        int i = p->ends[1] == handle;
        if (p->ends[i] != handle) { continue; }
        p->ends[i] = 0;
        if (!p->ends[1 - i]) {
            *link = p->next;
            free(p);
        }
        return;
    }
}

// True if only code in this component can complete the operation on `handle`.
static bool PeerIsLocal(uint32_t handle)
{
    for (Pair* p = pairs; p; p = p->next) {
        if (p->ends[0] == handle || p->ends[1] == handle) { return p->ends[0] && p->ends[1]; }
    }
    return false;
}

// The running fiber waits for code in this component, but no task is left to start and the fibers
// below resume only after this one. It can never continue; do not block on unrelated host waits below.
static void Stall(void)
{
    bool buried = false;
    for (Waiter* w = waiters; w; w = w->next) {
        buried |= w->ready || !PeerIsLocal(w->handle);
    }
    for (WordWait* w = wordWaits; w; w = w->next) { buried |= atomic_load(w->word) != w->expected; }
    cjw_unsupported(buried ? "resuming a fiber suspended below the running one" :
        "waiting without a runnable task", CJW_RC_THREADS);
}

static void WaitEvent(void* data)
{
    Waiter* w = data;
    while (!w->ready) {
        bool expired = w->until && w->until->ready;
        if (expired ? Poll() : Step()) { continue; }
        if (expired) { return; } // LeaveEvent cancels the operation
        if (!w->until && PeerIsLocal(w->handle)) { Stall(); }
        else { Block(); }
    }
}

// The synchronous built-ins trap on a member of a waitable set.
static void Cancel(Waiter* w)
{
    cjw_p3_import_waitable_join(w->handle, 0);
    uint32_t result = w->cancel(w->handle);
    if (result == CJW_P3_BLOCKED) {
        cjw_p3_import_waitable_join(w->handle, waitSet);
    } else {
        w->payload = result;
        w->ready = true;
        --pending;
    }
}

static void LeaveEvent(void* data, bool unwinding)
{
    (void)unwinding; // `w->ready` tells more
    Waiter* w = data;
    if (waiters != w) { __builtin_trap(); }
    if (!w->ready && w->cancel) {
        // The deadline passed, or an exception of a sibling passes through. The host may use the caller's
        // buffer until the operation has resolved. Only deliver events here: a new task could throw out of
        // the cleanup.
        Cancel(w);
    }
    while (!w->ready && (w->cancel || w->ownsSubtask)) { Block(); }
    waiters = w->next;
    if (!w->ready) { --pending; }
    cjw_p3_import_waitable_join(w->handle, 0);
    if (w->ownsSubtask) { cjw_p3_import_subtask_drop(w->handle); }
}

static void Enter(Waiter* w)
{
    if (!waitSet) { waitSet = cjw_p3_import_ws_new(); }
    w->next = waiters;
    cjw_p3_import_waitable_join(w->handle, waitSet);
    waiters = w;
    ++pending;
}

static uint32_t Await(Waiter w)
{
    Enter(&w);
    cjw_call_with_cleanup(WaitEvent, &w, LeaveEvent);
    return w.payload;
}

typedef struct {
    Waiter timer; // first: LeaveEvent receives the same pointer
    Waiter operation;
} TimedWait;

static void WaitTimed(void* data)
{
    TimedWait* t = data;
    t->operation.payload = Await(t->operation);
}

static uint32_t AwaitUntil(Waiter w, uint64_t deadline)
{
    if (deadline == UINT64_MAX) { return Await(w); }
    uint64_t now = cjw_wasip3_monotonic_now();
    TimedWait t = { .operation = w };
    uint32_t status = deadline > now ? cjw_p3_import_monotonic_wait_for(deadline - now) : CJW_P3_SUBTASK_RETURNED;
    t.timer = (Waiter){ .handle = status >> 4, .event = CJW_P3_EVENT_SUBTASK,
        .cancel = cjw_p3_import_subtask_cancel, .ownsSubtask = true };
    t.operation.until = &t.timer;
    if ((status & 0xf) == CJW_P3_SUBTASK_RETURNED) { // no handle was allocated
        t.timer.ready = true;
        return Await(t.operation);
    }
    Enter(&t.timer);
    cjw_call_with_cleanup(WaitTimed, &t, LeaveEvent);
    return t.operation.payload;
}

uint32_t cjw_wasip3_await_operation(uint32_t handle, uint32_t event, CjwP3Cancel cancel)
{
    return Await((Waiter){ .handle = handle, .event = event, .cancel = cancel });
}

uint32_t cjw_wasip3_await_operation_until(uint32_t handle, uint32_t event, CjwP3Cancel cancel, uint64_t deadline)
{
    return AwaitUntil((Waiter){ .handle = handle, .event = event, .cancel = cancel }, deadline);
}

uint32_t cjw_wasip3_await_subtask_until(uint32_t status, uint64_t deadline)
{
    if ((status & 0xf) == CJW_P3_SUBTASK_RETURNED) { return CJW_P3_SUBTASK_RETURNED; }
    return AwaitUntil((Waiter){ .handle = status >> 4, .event = CJW_P3_EVENT_SUBTASK,
        .cancel = cjw_p3_import_subtask_cancel, .ownsSubtask = true }, deadline);
}

void cjw_wasip3_interrupt(uint32_t handle)
{
    for (Waiter* w = waiters; w; w = w->next) {
        if (w->handle != handle || w->ready || !w->cancel) { continue; }
        Cancel(w);
        while (!w->ready) { Block(); }
    }
}

int32_t cjw_wasip3_await_waitable(uint32_t handle, uint32_t expectedEvent, uint32_t* outPayload)
{
    uint32_t payload = cjw_wasip3_await_operation(handle, expectedEvent, NULL);
    if (outPayload) { *outPayload = payload; }
    return 0;
}

int32_t cjw_wasip3_await_subtask(uint32_t status)
{
    if ((status & 0xf) == CJW_P3_SUBTASK_RETURNED) { return 0; } // no handle was allocated
    uint32_t state = Await((Waiter){ .handle = status >> 4, .event = CJW_P3_EVENT_SUBTASK,
        .cancel = cjw_p3_import_subtask_cancel, .ownsSubtask = true });
    return state == CJW_P3_SUBTASK_RETURNED ? 0 : 1;
}

uint32_t cjw_wasip3_subtask_cancel(uint32_t subtask)
{
    uint32_t state = cjw_p3_import_subtask_cancel(subtask);
    if (state == CJW_P3_BLOCKED) {
        // Requesting cancellation twice traps, so an interrupted wait only drains.
        return Await((Waiter){ .handle = subtask, .event = CJW_P3_EVENT_SUBTASK, .ownsSubtask = true });
    }
    cjw_p3_import_subtask_drop(subtask);
    return state;
}

int32_t cjw_wasip3_sleep_ns(uint64_t ns)
{
    return cjw_wasip3_await_subtask(cjw_p3_import_monotonic_wait_for(ns));
}

static void WaitWord(void* data)
{
    WordWait* w = data;
    bool timed = w->ns >= 0 && w->ns != INT64_MAX;
    uint64_t deadline = timed ? cjw_wasip3_monotonic_now() + (uint64_t)w->ns : 0;
    while (!(w->changed = atomic_load(w->word) != w->expected)) {
        uint64_t now = timed ? cjw_wasip3_monotonic_now() : 0;
        if (timed && now >= deadline) { return; }
        if (Step()) { continue; }
        // Nothing can start, and fibers below resume only after this one returns. The word can no
        // longer change, so sleep through the rest.
        if (timed) { (void)cjw_wasip3_sleep_ns(deadline - now); }
        else { Stall(); }
    }
}

static void LeaveWord(void* data, bool unwinding)
{
    (void)unwinding;
    wordWaits = ((WordWait*)data)->next;
}

bool cjw_wasip3_wait_word(_Atomic uint32_t* word, uint32_t expected, int64_t ns)
{
    WordWait w = { .next = wordWaits, .word = word, .expected = expected, .ns = ns };
    wordWaits = &w;
    cjw_call_with_cleanup(WaitWord, &w, LeaveWord);
    return w.changed;
}

typedef struct {
    CjwCall call;
    void* arg;
    CjwExecContext* host;
} FiberCall;

static void InvokeFiber(void* data)
{
    FiberCall* f = data;
    f->call(f->arg);
}

static void LeaveFiber(void* data, bool unwinding)
{
    // The fiber's context dies with it, and here the exception continues into managed frames.
    void* exception = cjw_context()->inFlightException;
    if (unwinding && exception) { ((FiberCall*)data)->host->inFlightException = exception; }
}

static void FiberBody(CjwJspiFiber* owner, void* data)
{
    (void)owner;
    cjw_call_with_cleanup(InvokeFiber, data, LeaveFiber);
}

void cjw_wasip3_run_fiber(CjwCall call, void* arg)
{
    FiberCall f = { .call = call, .arg = arg, .host = cjw_context() };
    cjw_jspi_entry(FiberBody, &f);
}

bool cjw_wasip3_finish_main(int rc)
{
    if (insideRun) { mainResult = rc; }
    return insideRun;
}

static void RunMain(void* unused)
{
    (void)unused;
    int rc = __main_void();
    if (rc) { mainResult = rc; }
}

__attribute__((visibility("default")))
int32_t cjw_wasip3_run(void)
{
    __wasm_call_ctors();
    cjw_context()->carrier = true;
    insideRun = true;
    cjw_wasip3_run_fiber(RunMain, NULL);
    __wasm_call_dtors();
    if (waitSet) { cjw_p3_import_ws_drop(waitSet); }
    waitSet = 0;
    cjw_p3_import_task_return_run(mainResult == 0 ? 0 : 1);
    return CJW_P3_CB_EXIT;
}

// The async lift needs a callback, but cjw_wasip3_run waits in place and never returns
// CJW_P3_CB_WAIT: suspended fibers would lose their engine frames.
__attribute__((visibility("default")))
int32_t cjw_wasip3_callback(int32_t event, int32_t p1, int32_t p2)
{
    (void)event;
    (void)p1;
    (void)p2;
    cjw_unsupported("a WASI 0.3 callback without a returned wait", CJW_RC_THREADS);
}

__attribute__((weak, visibility("default")))
void* cabi_realloc(void* oldPtr, size_t oldSize, size_t align, size_t newSize)
{
    if (!newSize) {
        if (oldSize) { free(oldPtr); }
        return (void*)align;
    }
    size_t unit = align < sizeof(void*) ? sizeof(void*) : align;
    void* p = newSize > SIZE_MAX - (unit - 1) ? NULL : aligned_alloc(unit, (newSize + unit - 1) & ~(unit - 1));
    if (!p) { __builtin_trap(); }
    if (oldSize) {
        memcpy(p, oldPtr, oldSize < newSize ? oldSize : newSize);
        free(oldPtr);
    }
    return p;
}
