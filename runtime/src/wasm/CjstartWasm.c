// Section names are C identifiers so wasm-ld can synthesize their bounds.
#include "CjWasmRuntime.h"
#include "CjWasmSync.h"
#include <stdlib.h>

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

typedef struct Image {
    const CjwMetadataHeader* header;
    struct Image* next;
} Image;
static Image* images;

void CJ_MRT_PreInitializePackage(uint32_t address)
{
    CJW_HEAP_GUARD();
    const CjwMetadataHeader* h = address ? (void*)(uintptr_t)address : &__CJMetadataStart;
    for (Image* i = images; i; i = i->next) {
        if (i->header == h) { return; }
    }
    uint64_t limit = (uint64_t)__builtin_wasm_memory_size(0) << 16;
    if (((uintptr_t)h & 3) || (uint64_t)(uintptr_t)h + sizeof(*h) > limit ||
        h->magic != __CJMetadataStart.magic || h->version != __CJMetadataStart.version) { __builtin_trap(); }
    for (unsigned i = 0; i < CJW_CFILE_MAX; ++i) {
        CjwTableBounds b = h->tables[i];
        if ((!b.begin && b.end) || b.end < b.begin || b.end > limit) { __builtin_trap(); }
        if (i == CJW_GCROOTS || i == CJW_INNER_EXTENSIONS || i == CJW_OUTER_EXTENSIONS || i == CJW_GLOBAL_INIT) {
            if ((b.begin | b.end) & 3u) { __builtin_trap(); }
        }
    }
    CjwTableBounds roots = h->tables[CJW_GCROOTS];
    cjw_static_root_table_register((void** const*)roots.begin, (roots.end - roots.begin) / sizeof(void*));
    for (unsigned i = CJW_INNER_EXTENSIONS; i <= CJW_OUTER_EXTENSIONS; ++i) {
        CjwTableBounds b = h->tables[i];
        CJ_MCC_WasmRegisterExtensionDefs((void*)b.begin, (b.end - b.begin) / sizeof(void*));
    }
    Image* image = malloc(sizeof(*image));
    if (!image) { __builtin_trap(); }
    *image = (Image){h, images};
    images = image;
}

void CJ_MRT_CjRuntimeInit(void)
{
    (void)cjw_context();
    CJ_MRT_PreInitializePackage(0);
}
