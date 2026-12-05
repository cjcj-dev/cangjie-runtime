#include "CjWasmSync.h"
#include "CjWasmObjectModel.h"
#include <assert.h>

__attribute__((import_module("test"), import_name("init")))
extern void init_callback(void);
__attribute__((import_module("test"), import_name("suspend")))
extern void suspend_callback(void);

static int initializations;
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
    package.tables[CJW_GCROOTS] = (CjwTableBounds){(uintptr_t)&packageSlot, (uintptr_t)(&packageSlot + 1)};
    package.tables[CJW_INNER_EXTENSIONS] = (CjwTableBounds){(uintptr_t)defs, (uintptr_t)(defs + 1)};
    CJ_MRT_PreInitializePackage((uintptr_t)&package);
    CJ_MRT_PreInitializePackage((uintptr_t)&package);
    packageRoot = Leaf();
    cjw_collect();
    assert(cjw_heap_is_object(packageRoot) && CJ_MCC_IsSubType(leaf, iface));
    CJ_MCC_WasmRegisterExtensionDefs(legacyDefs, 1);
    assert(CJ_MCC_IsSubType(leaf, legacyIface));
    packageRoot = NULL;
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
void suspend_test(void)
{
    cjw_reactor_check_ready();
    Frame f = { __cj_root_top, NULL, 1, Leaf() };
    __cj_root_top = (CjwRootFrame*)&f;
    void* exception = Leaf();
    cjw_context()->inFlightException = exception;
    CjwJspiSuspension rec;
    cjw_jspi_enter_suspend(&rec);
    suspend_callback();
    cjw_jspi_exit_suspend(&rec);
    assert(__cj_root_top == (CjwRootFrame*)&f && cjw_context()->inFlightException == exception);
    assert(cjw_heap_is_object(f.root) && cjw_heap_is_object(exception));
    __cj_root_top = f.prev;
    cjw_context()->inFlightException = NULL;
    cjw_collect();
    assert(!cjw_heap_is_object(f.root) && !cjw_heap_is_object(exception));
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
