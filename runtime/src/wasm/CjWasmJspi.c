#include "CjWasmSync.h"

typedef struct CjwJspiSuspension {
    struct CjwJspiSuspension* next;
    CjwRootFrame* rootTop;
    CjwRootFrame** hostTop; // frames of the host context below a suspended task, NULL if the host suspended
    void* inFlightException;
    CjwExecContext* owner;
    unsigned activeDepth;
} CjwJspiSuspension;

static CjwJspiSuspension* g_suspendedList;

// The suspension that owns the linear stack of this thread. JSPI switches the engine stack only: every call still
// shares one __stack_pointer. If a second call suspended and the first resumed before it, the epilogues of the
// first would raise __stack_pointer over the live frames (and this record) of the second.
//
// Overlapping suspensions need a compiler/export-glue ABI: each promising export must select its own linear stack
// segment before its prologue runs and return the segment after its epilogue, with __stack_pointer saved and
// restored around the suspending import, and segment bounds available to the stack overflow check. Until then a
// second suspension traps, including one whose import would have completed synchronously.
static CJW_TLS CjwJspiSuspension* g_stackSuspension;

static void cjw_jspi_enter_suspend(CjwJspiSuspension* record)
{
    if (g_stackSuspension) {
        cjw_diag("cangjie wasm32 runtime: overlapping JSPI suspension: another call is suspended on this stack\n");
        __builtin_trap();
    }
    CJW_HEAP_GUARD();
    CjwExecContext* ctx = cjw_context();
    g_stackSuspension = record;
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
    if (!*link || g_stackSuspension != record) {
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
    g_stackSuspension = NULL;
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

void cjw_jspi_call(CjwCall import, void* arg)
{
    SuspendedCall call = { .import = import, .arg = arg };
    cjw_jspi_enter_suspend(&call.record);
    cjw_call_with_cleanup(InvokeImport, &call, FinishImport);
}

void cjw_trace_suspended(CjwVisitChain chain, CjwVisitRoot root)
{
    for (CjwJspiSuspension* p = g_suspendedList; p; p = p->next) {
        // The context of a suspended task is registered and traces its own rootTop.
        chain(p->hostTop ? *p->hostTop : p->rootTop);
        root(p->inFlightException, &p->inFlightException);
    }
}
