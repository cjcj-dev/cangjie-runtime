#include "CjWasmSync.h"
#include "CjWasmRuntime.h"
#include <stdlib.h>

enum { STACK_BYTES = 1u << 20, GUARD_BYTES = 4096, CANARY = 0x434a5350 };

typedef struct CjwJspiFiber {
    uintptr_t hostSP; // CjWasmJspiAsm.s reads this on both exits
    CjwJspiFiber* parent;
    CjwExecContext* host;
    CjwExecContext* owner; // may be a cooperative task running on this stack
    CjwExecContext context;
} Fiber;
_Static_assert(offsetof(Fiber, hostSP) == 0, "JSPI trampoline ABI");

typedef struct {
    _Alignas(16) volatile uint32_t guard[GUARD_BYTES / sizeof(uint32_t)];
    uint8_t stack[STACK_BYTES];
    Fiber fiber;
} Slab;
_Static_assert(offsetof(Slab, fiber) % 16 == 0, "Wasm stack alignment");

static CJW_TLS Fiber* activeFiber;
extern void cjw_fiber_import(Fiber* fiber, CjwCall import, void* arg);

// Private to the runtime. Export glue must get its owner from cjw_jspi_entry.
Fiber* cjw_active_fiber(void) { return activeFiber; }

static Slab* Storage(Fiber* fiber)
{
    return (Slab*)((uintptr_t)fiber - offsetof(Slab, fiber));
}

uintptr_t cjw_jspi_stack_limit(void)
{
    return activeFiber ? (uintptr_t)Storage(activeFiber)->stack : 0;
}

static void CheckStack(Fiber* fiber, uintptr_t sp)
{
    Slab* slab = Storage(fiber);
    if (fiber != activeFiber || sp < (uintptr_t)slab->stack || sp > (uintptr_t)fiber || (sp & 15) ||
        slab->guard[GUARD_BYTES / sizeof(uint32_t) - 1] != CANARY) {
        __builtin_trap();
    }
}

// Bind to the *current* caller on every resume. A nested promising export
// can outlive the export that started it synchronously.
static void Enter(Fiber* fiber, uintptr_t hostSP)
{
    (void)cjw_host_context();
    CJW_HEAP_GUARD();
    fiber->hostSP = hostSP;
    fiber->parent = activeFiber;
    fiber->host = cjw_switch_context(fiber->owner, false);
    activeFiber = fiber;
}

Fiber* cjw_fiber_create(uintptr_t hostSP)
{
    Slab* slab = aligned_alloc(16, sizeof(Slab));
    if (!slab) {
        cjw_diag("cangjie wasm32 runtime: out of memory allocating %zu bytes for JSPI stack\n", sizeof(Slab));
        exit(CJW_RC_UNSUPPORTED);
    }
    slab->guard[GUARD_BYTES / sizeof(uint32_t) - 1] = CANARY;
    Fiber* fiber = &slab->fiber;
    *fiber = (Fiber){ .owner = &fiber->context };
    Enter(fiber, hostSP);
    return fiber;
}

uintptr_t cjw_fiber_suspend(Fiber* fiber, uintptr_t sp)
{
    CheckStack(fiber, sp);
    CJW_HEAP_GUARD();
    fiber->owner = cjw_switch_context(fiber->host, false);
    activeFiber = fiber->parent;
    return fiber->hostSP;
}

void cjw_fiber_resume(Fiber* fiber, uintptr_t hostSP)
{
    Enter(fiber, hostSP);
}

void cjw_fiber_destroy(Fiber* fiber, uintptr_t sp)
{
    // Already back on the caller's linear stack. Unwound frames must be
    // unlinked before the heap lock can poll a safepoint.
    __cj_root_top = NULL;
    CheckStack(fiber, sp);
    cjw_heap_lock();
    cjw_switch_context(fiber->host, true);
    activeFiber = fiber->parent;
    cjw_heap_unlock();
    free(Storage(fiber));
}

typedef struct CjwJspiSuspension {
    struct CjwJspiSuspension* next;
    CjwRootFrame* rootTop;
    CjwRootFrame** hostTop; // frames of the host context below a suspended task, NULL if the host suspended
    void* inFlightException;
    CjwExecContext* owner;
    unsigned activeDepth;
} CjwJspiSuspension;

static CjwJspiSuspension* g_suspendedList;

// Compatibility for old callers on the original thread stack. Without
// an entry trampoline there is no way to move already-addressed frames.
// Wrapped exports can overlap this call and each other.
static CJW_TLS CjwJspiSuspension* g_hostSuspension;

static void cjw_jspi_enter_suspend(CjwJspiSuspension* record)
{
    CJW_HEAP_GUARD();
    CjwExecContext* ctx = cjw_context();
    g_hostSuspension = record;
    record->owner = ctx;
    record->rootTop = __cj_root_top;
    record->inFlightException = ctx->inFlightException;
    record->next = g_suspendedList;
    g_suspendedList = record;
    __cj_root_top = NULL;
    ctx->inFlightException = NULL;
    record->activeDepth = cjw_park_activity();
    record->hostTop = cjw_enter_host(&record->rootTop);
}

static void cjw_jspi_exit_suspend(CjwJspiSuspension* record)
{
    CJW_HEAP_GUARD();
    CjwExecContext* ctx = record->owner;
    CjwJspiSuspension** link = &g_suspendedList;
    while (*link && *link != record) { link = &(*link)->next; }
    if (!*link || g_hostSuspension != record) {
        cjw_heap_unlock();
        __builtin_trap();
    }
    if (record->hostTop) { cjw_leave_host(ctx, record->hostTop); }
    if (cjw_context() != ctx) { cjw_heap_unlock(); __builtin_trap(); }
    cjw_restore_activity(record->activeDepth);
    *link = record->next;
    __cj_root_top = record->rootTop;
    if (!ctx->inFlightException) { ctx->inFlightException = record->inFlightException; }
    *record = (CjwJspiSuspension){0};
    g_hostSuspension = NULL;
}

typedef struct {
    CjwJspiSuspension record;
    CjwCall import;
    void* arg;
} SuspendedCall;

static void InvokeImport(void* data)
{
    SuspendedCall* call = data;
    call->import(call->arg);
}

static void FinishImport(void* data, bool unwinding)
{
    (void)unwinding;
    cjw_jspi_exit_suspend(&((SuspendedCall*)data)->record);
}

void cjw_jspi_fiber_call(CjwJspiFiber* owner, CjwCall import, void* arg)
{
    if (!owner || owner != activeFiber) { __builtin_trap(); }
    cjw_fiber_import(owner, import, arg);
}

// Keep the address-taken suspension record out of the rejecting path. A
// Wasm trap does not restore __stack_pointer on return to a JS callback.
static __attribute__((noinline)) void CallOnHost(CjwCall import, void* arg)
{
    SuspendedCall call = { .import = import, .arg = arg };
    cjw_jspi_enter_suspend(&call.record);
    cjw_call_with_cleanup(InvokeImport, &call, FinishImport);
}

void cjw_jspi_call(CjwCall import, void* arg)
{
    // A synchronous JS callback can reenter on the outer fiber's stack.
    if (activeFiber || g_hostSuspension) { __builtin_trap(); }
    CallOnHost(import, arg);
}

void cjw_trace_suspended(CjwVisitChain chain, CjwVisitRoot root)
{
    for (CjwJspiSuspension* p = g_suspendedList; p; p = p->next) {
        // The context of a suspended task is registered and traces its own rootTop.
        chain(p->hostTop ? *p->hostTop : p->rootTop);
        root(p->inFlightException, &p->inFlightException);
    }
}
