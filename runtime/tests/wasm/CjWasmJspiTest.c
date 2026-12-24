#include "CjWasmSync.h"
#include "CjWasmRuntime.h"
#include <assert.h>

__attribute__((import_module("test"), import_name("wait")))
extern void wait_for_host(void* token);
__attribute__((import_module("test"), import_name("reenter")))
extern void reenter(void);
extern _Noreturn void CJ_MCC_ThrowException(void* exception);

static _Alignas(8) uint8_t type[56] = { [CJW_TI_KIND_OFFSET] = 128, [CJW_TI_SIZE_OFFSET] = 16 };
static _Alignas(8) uint8_t mutex[168];
typedef struct { CjwRootFrame* prev; const CjwFrameRanges* ranges; uint32_t count; void* root; } Frame;
typedef struct {
    void* object;
    void* exception;
    uintptr_t low;
    void* thread;
} State;
// Deliberately unregistered. Only the parked frames and contexts keep these alive.
static State states[8];

static void* New(unsigned value)
{
    uint32_t* p = cjw_alloc(16, 8);
    *(void**)p = type;
    p[2] = value;
    return p;
}

static void Check(State* s, unsigned id)
{
    assert(cjw_heap_is_object(s->object));
    assert(((uint32_t*)s->object)[2] == id);
    assert(cjw_heap_is_object(s->exception));
    assert(((uint32_t*)s->exception)[2] == id + 100);
}

static __attribute__((noinline)) void Deep(unsigned id, unsigned depth)
{
    volatile unsigned words[512];
    for (unsigned i = 0; i < 512; ++i) { words[i] = id * 100000 + depth * 512 + i; }
    Frame frame = { __cj_root_top, NULL, 1, New(id) };
    __cj_root_top = (CjwRootFrame*)&frame;
    State* s = &states[id];
    if (depth) {
        Deep(id, depth - 1);
    } else {
        assert((uintptr_t)&words[0] >= s->low);
        s->object = frame.root;
        s->exception = New(id + 100);
        cjw_context()->inFlightException = s->exception;
        cjw_collect();
        if (id == 7) { reenter(); }
        if (id == 3) { CJ_MCC_ThrowException(s->exception); }
        if (id == 1) { CJ_MCC_MutexLock(mutex); }
        if (id == 2) { assert(!CJ_MCC_MutexTryLock(mutex)); }
        for (unsigned n = 0; n < (id == 5 ? 2u : 1u); ++n) {
            cjw_jspi_call(wait_for_host, (void*)(uintptr_t)id);
            assert(CJ_MRT_GetCurrentCJThread() == s->thread);
            assert(cjw_context()->inFlightException == s->exception);
            assert(cjw_jspi_stack_limit() == s->low);
            Check(s, id);
            cjw_collect();
        }
        if (id == 1) {
            assert(CJ_MCC_MutexCheckStatus(mutex));
            CJ_MCC_MutexUnlock(mutex);
        }
        if (id == 4) { CJ_MCC_ThrowException(s->exception); }
        cjw_context()->inFlightException = NULL;
    }
    assert(__cj_root_top == (CjwRootFrame*)&frame && cjw_heap_is_object(frame.root));
    for (unsigned i = 0; i < 512; ++i) { assert(words[i] == id * 100000 + depth * 512 + i); }
    __cj_root_top = frame.prev;
}

static void Body(void* token)
{
    unsigned id = (uintptr_t)token;
    assert(!__cj_root_top && !cjw_context()->inFlightException);
    states[id].low = cjw_jspi_stack_limit();
    states[id].thread = CJ_MRT_GetCurrentCJThread();
    assert(states[id].low && !(states[id].low & 15));
    Deep(id, 48);
}

static void Export(void* token) { cjw_reactor_call(Body, token); }

// Exactly the codegen boundary: no address-taken arguments or sret on the host stack.
void start(unsigned id) { cjw_jspi_entry(Export, (void*)(uintptr_t)id); }

void check_host(unsigned pendingMask, unsigned deadMask)
{
    assert(!cjw_jspi_stack_limit() && !__cj_root_top && !cjw_context()->inFlightException);
    assert(!cjw_context()->activeDepth);
    cjw_reactor_check_ready();
    size_t total, blocked;
    cjw_thread_counts(&total, &blocked);
    assert(blocked == (size_t)__builtin_popcount(pendingMask) && total == blocked + 1);
    cjw_collect();
    for (unsigned id = 1; id < 8; ++id) {
        State* s = &states[id];
        if (pendingMask & (1u << id)) {
            Check(s, id);
            for (unsigned other = 1; other < id; ++other) {
                if (!(pendingMask & (1u << other))) { continue; }
                assert(s->low != states[other].low && s->thread != states[other].thread);
            }
        }
        if (deadMask & (1u << id)) {
            assert(!cjw_heap_is_object(s->object) && !cjw_heap_is_object(s->exception));
            assert(CJ_MRT_GetCJThreadState(s->thread) == -1);
        }
    }
    cjw_reactor_leave();
}

#ifdef __wasm_atomics__
static void CollectOnWorker(void* unit, void* arg, void* ti)
{
    (void)unit; (void)arg; (void)ti;
    assert(!cjw_jspi_stack_limit() && !__cj_root_top);
    cjw_collect();
    Check(&states[1], 1);
    Check(&states[2], 2);
}

void worker_gc(void)
{
    cjw_reactor_check_ready();
    assert(CJ_MCC_NewCJThreadNoReturn(CollectOnWorker, NULL, NULL, type));
    cjw_reactor_leave();
}
#endif
