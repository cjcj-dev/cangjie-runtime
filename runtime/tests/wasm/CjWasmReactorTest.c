#include "CjWasmSync.h"
#include "CjWasmObjectModel.h"
#include <assert.h>

__attribute__((import_module("test"), import_name("init")))
extern void init_callback(void);
__attribute__((import_module("test"), import_name("suspend")))
extern void suspend_callback(void);

static int initializations, packageInitializations;
static void PackageInit(void) { ++packageInitializations; }
static void (*const packageFn)(void) = PackageInit;
int init_count(void) { return initializations; }
unsigned guest_depth(void) { return cjw_context()->activeDepth; }
static void Init(void)
{
    assert(cjw_reactor_state() == 1);
    ++initializations;
    init_callback();
}
static void* staticRoot;
__attribute__((used, section("cjmetadata_gcroots"))) static void** const rootSlot = &staticRoot;
__attribute__((used, section("cjmetadata_globalinitfunc"))) static void (*const initFn)(void) = Init;
static _Alignas(8) uint8_t leaf[56] = { [CJW_TI_KIND_OFFSET] = 128, [CJW_TI_SIZE_OFFSET] = 16 };
static void* Leaf(void)
{
    void* p = cjw_alloc(16, 8);
    *(void**)p = leaf;
    return p;
}

extern uint8_t CJ_MCC_IsSubType(const void* type, const void* super);
typedef struct {
    uint32_t argc;
    uint8_t direct, flags;
    uint16_t methods;
    void* target;
    void* interface;
    void* where;
    void* table;
} Extension;

void metadata_test(void)
{
    cjw_reactor_check_ready();
    assert(initializations == 1);
    for (unsigned i = 0; i < CJW_CFILE_MAX; ++i) {
        CjwTableBounds b = __CJMetadataStart.tables[i];
        if (i == CJW_GLOBAL_INIT || i == CJW_GCROOTS) {
            assert(b.begin == (uintptr_t)(i == CJW_GLOBAL_INIT ? (const void*)&initFn : (const void*)&rootSlot));
            assert(b.end - b.begin == sizeof(void*));
        } else {
            assert(b.begin == 0 && b.end == 0);
        }
    }
    staticRoot = Leaf();
    cjw_collect();
    assert(cjw_heap_is_object(staticRoot));
    staticRoot = NULL;

    static CjwMetadataHeader package;
    static void* packageRoot;
    static void** const packageSlot = &packageRoot;
    static _Alignas(8) uint8_t iface[56] = { [CJW_TI_KIND_OFFSET] = 129 };
    static _Alignas(8) uint8_t legacyIface[56] = { [CJW_TI_KIND_OFFSET] = 129 };
    static Extension extension = { .direct = 1, .target = leaf, .interface = iface };
    static Extension legacy = { .direct = 1, .target = leaf, .interface = legacyIface };
    static Extension* defs[] = { &extension };
    static Extension* legacyDefs[] = { &legacy };
    package = __CJMetadataStart;
    package.tables[CJW_GLOBAL_INIT] = (CjwTableBounds){(uintptr_t)&packageFn, (uintptr_t)(&packageFn + 1)};
    package.tables[CJW_GCROOTS] = (CjwTableBounds){(uintptr_t)&packageSlot, (uintptr_t)(&packageSlot + 1)};
    package.tables[CJW_INNER_EXTENSIONS] = (CjwTableBounds){(uintptr_t)defs, (uintptr_t)(defs + 1)};
    CJ_MRT_PreInitializePackage((uintptr_t)&package);
    CJ_MRT_PreInitializePackage((uintptr_t)&package);
    assert(packageInitializations == 1);
    packageRoot = Leaf();
    cjw_collect();
    assert(cjw_heap_is_object(packageRoot) && CJ_MCC_IsSubType(leaf, iface));
    CJ_MCC_WasmRegisterExtensionDefs(legacyDefs, 1);
    assert(CJ_MCC_IsSubType(leaf, legacyIface));
    packageRoot = NULL;
    cjw_reactor_leave();
}

static uint32_t expired;
void handles_test(void)
{
    uint32_t ids[300];
    for (unsigned i = 0; i < 300; ++i) { ids[i] = cjw_handle_acquire(Leaf(), 7); }
    cjw_collect();
    for (unsigned i = 0; i < 300; ++i) { assert(cjw_heap_is_object(cjw_handle_deref(ids[i], 7))); }
    expired = ids[299];
    void* old = cjw_handle_deref(expired, 7);
    for (unsigned i = 0; i < 300; ++i) { cjw_handle_release(ids[i], 7); }
    cjw_collect();
    assert(!cjw_heap_is_object(old));
    ids[0] = cjw_handle_acquire(Leaf(), 7);
    assert((ids[0] ^ expired) == (3u << 20));
}
void stale_test(void) { (void)cjw_handle_deref(expired, 7); }
void kind_test(void) { cjw_handle_release(expired + (1u << 20), 8); }

typedef struct { CjwRootFrame* prev; const CjwFrameRanges* ranges; uint32_t count; void* root; } Frame;
static void SuspendImport(void* arg) { (void)arg; suspend_callback(); }
static void Suspend(void* owner)
{
    Frame f = { __cj_root_top, NULL, 1, Leaf() };
    __cj_root_top = (CjwRootFrame*)&f;
    void* exception = Leaf();
    cjw_context()->inFlightException = exception;
    if (owner) { cjw_jspi_fiber_call(owner, SuspendImport, NULL); }
    else { cjw_jspi_call(SuspendImport, NULL); }
    assert(__cj_root_top == (CjwRootFrame*)&f && cjw_context()->inFlightException == exception);
    assert(cjw_heap_is_object(f.root) && cjw_heap_is_object(exception));
    __cj_root_top = f.prev;
    cjw_context()->inFlightException = NULL;
    cjw_collect();
    assert(!cjw_heap_is_object(f.root) && !cjw_heap_is_object(exception));
}
void suspend_test(void) { cjw_reactor_call(Suspend, NULL); }

extern _Noreturn void CJ_MCC_ThrowException(void* exception);
void init_throw(void) { CJ_MCC_ThrowException(Leaf()); }
static void* replacement;
static void Throw(void* arg)
{
    (void)arg;
    replacement = Leaf();
    CJ_MCC_ThrowException(replacement);
}
void reenter_throw(void) { cjw_reactor_call(Throw, NULL); }

static unsigned chains;
static void CountChain(CjwRootFrame* top) { (void)top; ++chains; }
static void IgnoreRoot(void* value, const void* slot) { (void)value; (void)slot; }
unsigned suspended_count(void)
{
    chains = 0;
    cjw_trace_suspended(CountChain, IgnoreRoot);
    return chains;
}

void after_rejection(void)
{
    cjw_reactor_check_ready();
    assert(!__cj_root_top && replacement && cjw_context()->inFlightException == replacement);
    cjw_collect();
    assert(cjw_heap_is_object(replacement));
    cjw_context()->inFlightException = NULL;
    cjw_reactor_leave();
}

void reenter_test(void)
{
    cjw_reactor_check_ready();
    assert(!__cj_root_top && !cjw_context()->inFlightException);
    Frame host = { NULL, NULL, 1, Leaf() };
    __cj_root_top = (CjwRootFrame*)&host;
    cjw_collect();
    assert(cjw_heap_is_object(host.root));
    __cj_root_top = NULL;
    cjw_reactor_leave();
}

static unsigned executed;
static void Execute(void* unit, void* f, void* ti)
{
    (void)unit;
    assert(ti == leaf && !__cj_root_top && !cjw_context()->inFlightException);
    ++executed;
    cjw_collect();
    assert(cjw_heap_is_object(f));
    CJ_MCC_FutureNotifyAll(f);
}
void cooperative_test(void)
{
    void* f = cjw_alloc(168, 8);
    *(void**)f = leaf;
    CJ_MCC_FutureInit(f);
    assert(CJ_MCC_NewCJThread(Execute, f, NULL));
    assert(!executed && !CJ_MCC_FutureIsComplete(f));
    cjw_collect();
    assert(cjw_heap_is_object(f) && cjw_sched_drain_one());
    assert(executed == 1 && CJ_MCC_FutureIsComplete(f) && !cjw_sched_drain_one());
}

static CjwExecContext* parent;
static Frame parentFrame;
static void ThrowTask(void* unit, void* arg, void* type)
{
    (void)unit;
    (void)type;
    CJ_MCC_ThrowException(arg);
}

void queue_throw(void)
{
    parent = cjw_context();
    parentFrame = (Frame){ NULL, NULL, 1, Leaf() };
    __cj_root_top = (CjwRootFrame*)&parentFrame;
    assert(CJ_MCC_NewCJThreadNoReturn(ThrowTask, Leaf(), NULL, leaf));
}

// A cooperative task suspends while host calls keep entering.
static void SuspendTask(void* unit, void* arg, void* type)
{
    (void)unit; (void)arg; (void)type;
    CjwExecContext* self = cjw_context();
    assert(self != parent);
    Suspend(NULL);
    assert(cjw_context() == self && self->rootTop == &__cj_root_top && self->taskRoot == arg);
    assert(cjw_heap_is_object(arg));
}
void queue_suspend(void)
{
    parent = cjw_context();
    parentFrame = (Frame){ NULL, NULL, 1, Leaf() };
    __cj_root_top = (CjwRootFrame*)&parentFrame;
    assert(CJ_MCC_NewCJThreadNoReturn(SuspendTask, Leaf(), NULL, leaf));
}
int host_during_suspend(void)
{
    if (cjw_context() != parent || parent->rootTop != &__cj_root_top || __cj_root_top) { return 0; }
    Frame f = { NULL, NULL, 1, Leaf() };
    __cj_root_top = (CjwRootFrame*)&f;
    cjw_collect();
    __cj_root_top = NULL;
    return cjw_heap_is_object(f.root) && cjw_heap_is_object(parentFrame.root);
}
void unwrapped_test(void) { cjw_jspi_call(SuspendImport, NULL); }
static void AsyncExport(CjwJspiFiber* owner, void* arg)
{
    (void)arg;
    cjw_reactor_fiber_call(owner, Suspend, owner);
}
void overlap_test(void) { cjw_jspi_entry(AsyncExport, NULL); }

int parent_restored(void)
{
    return cjw_context() == parent && parent->rootTop == &__cj_root_top &&
        __cj_root_top == (CjwRootFrame*)&parentFrame;
}

void after_task(void)
{
    chains = 0;
    cjw_trace_contexts(CountChain, IgnoreRoot);
    assert(chains == 1);
    cjw_collect();
    assert(cjw_heap_is_object(parentFrame.root) && cjw_heap_is_object(parent->inFlightException));
    parent->inFlightException = NULL;
    __cj_root_top = NULL;
    cooperative_test();
}

uint32_t live_handle(void) { return cjw_handle_acquire(Leaf(), 7); }
static unsigned roots;
static void CountRoot(void* value, const void* slot) { (void)value; (void)slot; ++roots; }
unsigned handle_roots(void)
{
    roots = 0;
    cjw_trace_handles(CountRoot);
    return roots;
}
