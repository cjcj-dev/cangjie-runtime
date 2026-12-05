#include "CjWasmRuntime.h"
#include "CjWasmSync.h"

enum { UNINIT, INITIALIZING, READY, FAILED };
static _Atomic unsigned state;
extern void __wasm_call_ctors(void);
unsigned cjw_reactor_state(void) { return atomic_load(&state); }

void cjw_reactor_check_ready(void)
{
    unsigned observed = atomic_load(&state);
    if (observed != READY) {
        if (observed == INITIALIZING) { atomic_compare_exchange_strong(&state, &observed, FAILED); }
        __builtin_trap();
    }
    cjw_resume();
}

// This object is the reactor startup object. Link it with --no-entry and
// --export=_initialize. Command modules continue to use crt1-command.o.
void _initialize(void)
{
    unsigned expected = UNINIT;
    if (!atomic_compare_exchange_strong(&state, &expected, INITIALIZING)) {
        if (expected == READY) { return; }
        atomic_store(&state, FAILED);
        __builtin_trap();
    }
    __wasm_call_ctors();
    CJ_MRT_CjRuntimeInit();
    CjwTableBounds init = __CJMetadataStart.tables[CJW_GLOBAL_INIT];
    for (uintptr_t p = init.begin; p < init.end; p += sizeof(void*)) {
        void (*fn)(void) = *(void (**)(void))p;
        if (!fn) {
            atomic_store(&state, FAILED);
            __builtin_trap();
        }
        fn();
    }
    cjw_gc_enable();
    expected = INITIALIZING;
    if (!atomic_compare_exchange_strong(&state, &expected, READY)) { __builtin_trap(); }
    cjw_park();
}
