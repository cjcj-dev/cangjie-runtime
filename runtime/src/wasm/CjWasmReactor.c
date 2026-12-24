#include "CjWasmRuntime.h"
#include "CjWasmSync.h"

enum { UNINIT, INITIALIZING, READY, FAILED, DISPOSED };
static _Atomic unsigned state;
static unsigned guestCalls; // heap lock, includes suspended exports

extern void __wasm_call_ctors(void);
extern CjwJspiFiber* cjw_active_fiber(void);
unsigned cjw_reactor_state(void) { return atomic_load(&state); }

void cjw_reactor_fail_initialization(void)
{
    unsigned expected = INITIALIZING;
    atomic_compare_exchange_strong(&state, &expected, FAILED);
}

void cjw_reactor_check_ready(void)
{
    CjwExecContext* ctx = cjw_host_context();
    cjw_heap_lock();
    if (atomic_load(&state) != READY) {
        cjw_reactor_fail_initialization();
        cjw_heap_unlock();
        __builtin_trap();
    }
    ++guestCalls;
    cjw_restore_activity(ctx->activeDepth + 1);
    cjw_heap_unlock();
}

void cjw_reactor_leave(void)
{
    CjwExecContext* ctx = cjw_context();
    cjw_heap_lock();
    if (!guestCalls || !ctx->activeDepth) {
        cjw_heap_unlock();
        __builtin_trap();
    }
    cjw_restore_activity(ctx->activeDepth - 1);
    --guestCalls;
    cjw_heap_unlock();
}

typedef struct {
    CjwCall call;
    void* arg;
    CjwRootFrame* top;
} Export;

static void InvokeExport(void* data)
{
    Export* e = data;
    e->call(e->arg);
}

static void LeaveExport(void* data, bool unwinding)
{
    if (unwinding) { __cj_root_top = ((Export*)data)->top; }
    cjw_reactor_leave();
}

// Keep the address-taken Export off the rejecting path. Wasm traps do not
// restore the interrupted fiber's linear stack pointer.
static __attribute__((noinline)) void CallExport(CjwCall call, void* arg)
{
    cjw_reactor_check_ready();
    Export e = {call, arg, __cj_root_top};
    cjw_call_with_cleanup(InvokeExport, &e, LeaveExport);
}

void cjw_reactor_call(CjwCall call, void* arg)
{
    if (cjw_active_fiber() != NULL) { __builtin_trap(); }
    CallExport(call, arg);
}

void cjw_reactor_fiber_call(CjwJspiFiber* owner, CjwCall call, void* arg)
{
    if (!owner || owner != cjw_active_fiber()) { __builtin_trap(); }
    CallExport(call, arg);
}

void cjw_reactor_dispose(void)
{
    (void)cjw_host_context();
    cjw_heap_lock();
    unsigned observed = atomic_load(&state);
    do {
        if (observed == INITIALIZING || guestCalls) {
            cjw_heap_unlock();
            __builtin_trap();
        }
        if (observed == DISPOSED) { cjw_heap_unlock(); return; }
    } while (!atomic_compare_exchange_strong(&state, &observed, DISPOSED));
    cjw_handles_dispose();
    cjw_heap_unlock();
}

#ifdef CJW_JS
// The JS adapter calls this export when disposing its instance.
__attribute__((export_name("cjw_dispose")))
void cjw_dispose(void) { cjw_reactor_dispose(); }
#endif

static void Initialize(void* runCtors)
{
    if (*(bool*)runCtors) { __wasm_call_ctors(); }
    CJ_MRT_CjRuntimeInit();
    cjw_initialize_image(0);
}

static void FinishInitialization(void* data, bool unwinding)
{
    (void)data;
    if (unwinding) {
        __cj_root_top = NULL;
        cjw_reactor_fail_initialization();
    } else {
        unsigned expected = INITIALIZING;
        if (!atomic_compare_exchange_strong(&state, &expected, READY)) {
            cjw_park();
            __builtin_trap();
        }
    }
    cjw_park();
}

static void Start(bool runCtors)
{
    unsigned expected = UNINIT;
    if (!atomic_compare_exchange_strong(&state, &expected, INITIALIZING)) {
        if (expected == READY) { return; }
        cjw_reactor_fail_initialization();
        __builtin_trap();
    }
    cjw_resume();
    cjw_call_with_cleanup(Initialize, &runCtors, FinishInitialization);
}

void cjw_initialize_library(void) { Start(false); }
void _initialize(void) { Start(true); }
