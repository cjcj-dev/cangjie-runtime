#include "CjWasmSync.h"

typedef struct CjwJspiSuspension {
    struct CjwJspiSuspension* next;
    CjwRootFrame* rootTop;
    void* inFlightException;
    CjwExecContext* owner;
    unsigned activeDepth;
} CjwJspiSuspension;

static CjwJspiSuspension* g_suspendedList;

static void cjw_jspi_enter_suspend(CjwJspiSuspension* record)
{
    CJW_HEAP_GUARD();
    CjwExecContext* ctx = cjw_context();
    for (CjwJspiSuspension* p = g_suspendedList; p; p = p->next) {
        if (p == record) { cjw_heap_unlock(); __builtin_trap(); }
    }
    record->owner = ctx;
    record->rootTop = __cj_root_top;
    record->inFlightException = ctx->inFlightException;
    record->next = g_suspendedList;
    g_suspendedList = record;
    __cj_root_top = NULL;
    ctx->inFlightException = NULL;
    record->activeDepth = cjw_park_activity();
}

static void cjw_jspi_exit_suspend(CjwJspiSuspension* record)
{
    CJW_HEAP_GUARD();
    CjwExecContext* ctx = cjw_context();
    CjwJspiSuspension** link = &g_suspendedList;
    while (*link && *link != record) { link = &(*link)->next; }
    if (!*link || record->owner != ctx) {
        cjw_heap_unlock();
        __builtin_trap();
    }
    cjw_restore_activity(record->activeDepth);
    *link = record->next;
    __cj_root_top = record->rootTop;
    if (!ctx->inFlightException) { ctx->inFlightException = record->inFlightException; }
    *record = (CjwJspiSuspension){0};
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
        chain(p->rootTop);
        root(p->inFlightException, &p->inFlightException);
    }
}
