// Section names are C identifiers so wasm-ld can synthesize their bounds.
#include "CjWasmRuntime.h"
#include "CjWasmSync.h"

#define SECTIONS(X) \
    X(methodinfo) X(globalinitfunc) X(stringpooldict) X(stringpool) X(stackmap) \
    X(gctib) X(gcroots) X(typetemplate) X(typeinfo) X(type_fields) X(mtable) \
    X(innerty_eds) X(outerty_eds) X(static_generic_ti) X(gcflags) \
    X(reflect_pkginfo) X(reflect_gv) X(reflect_generic_ti) X(type_ext)
#define DECLARE(name) \
    extern char __start_cjmetadata_##name[] __attribute__((weak)); \
    extern char __stop_cjmetadata_##name[] __attribute__((weak));
SECTIONS(DECLARE)
#define BOUNDS(name) { (uintptr_t)__start_cjmetadata_##name, (uintptr_t)__stop_cjmetadata_##name },
const CjwMetadataHeader __CJMetadataStart = {
    0x12345678, 0x80000000, 0, sizeof(CjwMetadataHeader), 0, { SECTIONS(BOUNDS) }
};
_Static_assert(CJW_CFILE_MAX == 19 && sizeof(CjwMetadataHeader) == 172, "CFileTable ABI");

typedef struct {
    const CjwMetadataHeader* header;
    void* token;
    CjwRootFrame* top;
} ImageInit;

static bool ValidHeader(const CjwMetadataHeader* h)
{
    uint64_t limit = (uint64_t)__builtin_wasm_memory_size(0) << 16;
    if (((uintptr_t)h & 3) || (uint64_t)(uintptr_t)h + sizeof(*h) > limit ||
        h->magic != __CJMetadataStart.magic || h->version != __CJMetadataStart.version) { return false; }
    for (unsigned i = 0; i < CJW_CFILE_MAX; ++i) {
        CjwTableBounds b = h->tables[i];
        if ((!b.begin && b.end) || b.end < b.begin || b.end > limit) { return false; }
        if (i == CJW_GCROOTS || i == CJW_INNER_EXTENSIONS || i == CJW_OUTER_EXTENSIONS ||
            i == CJW_STATIC_GI || i == CJW_GLOBAL_INIT) {
            if ((b.begin | b.end) & 3u) { return false; }
        }
    }
    CjwTableBounds init = h->tables[CJW_GLOBAL_INIT];
    for (uintptr_t p = init.begin; p < init.end; p += sizeof(void*)) {
        if (!*(void (**)(void))p) { return false; }
    }
    return true;
}

static void RegisterImageTables(const CjwMetadataHeader* h)
{
    CjwTableBounds roots = h->tables[CJW_GCROOTS];
    if (roots.end > roots.begin) {
        cjw_static_root_table_register((void** const*)roots.begin, (roots.end - roots.begin) / sizeof(void*));
    }
    for (unsigned i = CJW_INNER_EXTENSIONS; i <= CJW_OUTER_EXTENSIONS; ++i) {
        CjwTableBounds b = h->tables[i];
        if (b.end > b.begin) {
            CJ_MCC_WasmRegisterExtensionDefs((void*)b.begin, (b.end - b.begin) / sizeof(void*));
        }
    }
    CjwTableBounds sgi = h->tables[CJW_STATIC_GI];
    if (sgi.end > sgi.begin) {
        cjw_init_static_generic_tis((void* const*)sgi.begin, (sgi.end - sgi.begin) / sizeof(void*));
    }
}

static void InitializeImage(void* data)
{
    const CjwMetadataHeader* h = ((ImageInit*)data)->header;
#if defined(CJW_SELFHOST_HEAP) && !defined(CJW_SELFHOST_FREESTANDING)
    // cjw_initialize_image registered the main image while preparing the heap.
    if (h != &__CJMetadataStart)
#endif
    {
        RegisterImageTables(h);
    }
    CjwTableBounds init = h->tables[CJW_GLOBAL_INIT];
    for (uintptr_t p = init.begin; p < init.end; p += sizeof(void*)) {
        (*(void (**)(void))p)();
    }
    if (h == &__CJMetadataStart) { cjw_gc_enable(); }
}

static void FinishImage(void* data, bool unwinding)
{
    ImageInit* image = data;
    if (unwinding) {
        __cj_root_top = image->top;
        CJ_MCC_PackageInitFail(image->token, 0);
    } else {
        CJ_MCC_PackageInitComplete(image->token);
    }
}

void cjw_initialize_image(uint32_t address)
{
    static const char imageUnit;
    ImageInit image = { .header = address ? (void*)(uintptr_t)address : &__CJMetadataStart,
                        .top = __cj_root_top };
    if (!ValidHeader(image.header)) {
        cjw_reactor_fail_initialization();
        __builtin_trap();
    }
#ifdef CJW_SELFHOST_HEAP
    if (cjw_selfhost_prepare()) {
        RegisterImageTables(&__CJMetadataStart);
        return;
    }
#endif
    // The package registry serializes competing callers and remembers failures.
    // Its heap lock is released before any initializer or trap below.
    switch (CJ_MCC_PackageInitBegin(image.header, &imageUnit, 0, &image.token)) {
        case CJW_PI_READY:
        case CJW_PI_REENTRANT: return;
        case CJW_PI_EXECUTE: cjw_call_with_cleanup(InitializeImage, &image, FinishImage); return;
        default: cjw_reactor_fail_initialization(); __builtin_trap();
    }
}

void CJ_MRT_PreInitializePackage(uint32_t address)
{
#ifdef CJW_JS
    if (!address) { cjw_initialize_library(); return; }
#endif
    cjw_initialize_image(address);
}

void CJ_MRT_CjRuntimeInit(void)
{
    (void)cjw_context();
}
