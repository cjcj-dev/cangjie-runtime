#include "CjWasmSync.h"

static CjwJspiSuspension* g_suspendedList;

void cjw_jspi_enter_suspend(CjwJspiSuspension* record)
{
    CJW_HEAP_GUARD();
    CjwExecContext* ctx = cjw_context();
    for (CjwJspiSuspension* p = g_suspendedList; p; p = p->next) {
        if (p == record) { __builtin_trap(); }
    }
    record->owner = ctx;
    record->rootTop = __cj_root_top;
    record->inFlightException = ctx->inFlightException;
    record->next = g_suspendedList;
    g_suspendedList = record;
    __cj_root_top = NULL;
    ctx->inFlightException = NULL;
    cjw_park();
}

void cjw_jspi_exit_suspend(CjwJspiSuspension* record)
{
    cjw_resume();
    CJW_HEAP_GUARD();
    CjwExecContext* ctx = cjw_context();
    CjwJspiSuspension** link = &g_suspendedList;
    while (*link && *link != record) { link = &(*link)->next; }
    if (!*link || record->owner != ctx || __cj_root_top || ctx->inFlightException) { __builtin_trap(); }
    *link = record->next;
    __cj_root_top = record->rootTop;
    ctx->inFlightException = record->inFlightException;
    *record = (CjwJspiSuspension){0};
}

void cjw_trace_suspended(CjwVisitChain chain, CjwVisitRoot root)
{
    for (CjwJspiSuspension* p = g_suspendedList; p; p = p->next) {
        chain(p->rootTop);
        root(p->inFlightException, &p->inFlightException);
    }
}
