#include "CjWasmSync.h"
#include <stdlib.h>
#include <string.h>

// Never move slots. Retire a slot when its last representable generation is
// released so a host retaining an old handle cannot alias a later object.
// Grow the outer slab directory on demand so modules that use no interop
// handles pay zero static BSS pages.
enum { INDEX_BITS = 20, SLAB_SIZE = 256, MAX_SLOTS = 1u << INDEX_BITS, MAX_SLABS = MAX_SLOTS / SLAB_SIZE, MAX_GEN = 4095 };
typedef struct {
    void* object;
    uint64_t kind;
    uint32_t next;
    uint16_t gen;
} Slot;
static Slot** slabs;
static uint32_t slabCap;
static uint32_t used;
static bool disposed;
static uint32_t freeHead = MAX_SLOTS;
static Slot* At(uint32_t index) { return &slabs[index / SLAB_SIZE][index % SLAB_SIZE]; }

// A host can catch a Wasm trap and continue using the instance.
static _Noreturn void InvalidHandle(void)
{
    cjw_heap_unlock();
    __builtin_trap();
}

static Slot* FindSlot(uint32_t index, uint32_t generation, uint64_t kind)
{
    if (index >= used) { return NULL; }
    Slot* s = At(index);
    return s->object && s->gen == generation && s->kind == kind ? s : NULL;
}

static Slot* Resolve(uint32_t handle, uint32_t kind)
{
    Slot* slot = FindSlot(handle & (MAX_SLOTS - 1), handle >> INDEX_BITS, kind);
    if (!slot) { InvalidHandle(); }
    return slot;
}

// The caller holds the heap lock through publication.
static uint32_t AcquireSlot(void* object, uint64_t kind)
{
    if (disposed || !cjw_heap_is_object(object)) { return MAX_SLOTS; }
    uint32_t index = freeHead;
    if (index != MAX_SLOTS) {
        freeHead = At(index)->next;
    } else {
        if (used == MAX_SLOTS) { return MAX_SLOTS; }
        index = used;
        if (!(index % SLAB_SIZE)) {
            uint32_t slabIdx = index / SLAB_SIZE;
            if (slabIdx >= slabCap) {
                uint32_t nextCap = slabCap ? slabCap * 2u : 16u;
                if (nextCap > MAX_SLABS) { nextCap = MAX_SLABS; }
                Slot** nextSlabs = realloc(slabs, (size_t)nextCap * sizeof(*nextSlabs));
                if (!nextSlabs) { return MAX_SLOTS; }
                memset(nextSlabs + slabCap, 0, (size_t)(nextCap - slabCap) * sizeof(*nextSlabs));
                slabs = nextSlabs;
                slabCap = nextCap;
            }
            slabs[slabIdx] = calloc(SLAB_SIZE, sizeof(Slot));
            if (!slabs[slabIdx]) { return MAX_SLOTS; }
        }
        At(index)->gen = 1;
        ++used;
    }
    Slot* s = At(index);
    s->kind = kind;
    s->object = object;
    return index;
}

uint32_t cjw_handle_acquire(void* object, uint32_t kind)
{
    (void)cjw_host_context();
    cjw_heap_lock();
    uint32_t index = AcquireSlot(object, kind);
    if (index == MAX_SLOTS) { InvalidHandle(); }
    uint32_t handle = ((uint32_t)At(index)->gen << INDEX_BITS) | index;
    cjw_heap_unlock();
    return handle;
}

void* cjw_handle_deref(uint32_t handle, uint32_t kind)
{
    (void)cjw_host_context();
    cjw_heap_lock();
    void* object = Resolve(handle, kind)->object;
    cjw_heap_unlock();
    return object;
}

static void ReleaseSlot(Slot* s, uint32_t index)
{
    s->object = NULL;
    if (s->gen < MAX_GEN) {
        ++s->gen;
        s->next = freeHead;
        freeHead = index;
    }
}

void cjw_handle_release(uint32_t handle, uint32_t kind)
{
    (void)cjw_host_context();
    cjw_heap_lock();
    ReleaseSlot(Resolve(handle, kind), handle & (MAX_SLOTS - 1));
    cjw_heap_unlock();
}

// std.interop uses a UInt64 (generation, index) pair. Keep these roots
// distinct from all client-supplied 32-bit host handle kinds.
#define EXPORT_KIND (UINT64_C(1) << 32)

uint64_t CJ_MCC_CreateExportHandle(void* obj)
{
    struct { CjwRootFrame* prev; const CjwFrameRanges* ranges; uint32_t nslots; void* obj; } frame =
        { __cj_root_top, NULL, 1, obj };
    __cj_root_top = (CjwRootFrame*)&frame;
    uint32_t index;
    uint64_t result;
    {
        CJW_HEAP_GUARD();
        index = AcquireSlot(obj, EXPORT_KIND);
        result = index == MAX_SLOTS ? UINT64_MAX : ((uint64_t)At(index)->gen << 32) | index;
    }
    __cj_root_top = frame.prev;
    return result;
}

void* CJ_MCC_GetExportedRef(uint64_t handle)
{
    CJW_HEAP_GUARD();
    Slot* s = FindSlot((uint32_t)handle, handle >> 32, EXPORT_KIND);
    return s ? s->object : NULL;
}

void CJ_MCC_RemoveExportedRef(uint64_t handle)
{
    CJW_HEAP_GUARD();
    uint32_t index = (uint32_t)handle;
    Slot* s = FindSlot(index, handle >> 32, EXPORT_KIND);
    if (s) { ReleaseSlot(s, index); }
}

void CJ_MCC_CrossAccessBarrier(uint64_t handle)
{
    // Every live export is already a strong root in this STW heap.
    (void)handle;
}

void cjw_handles_dispose(void)
{
    CJW_HEAP_GUARD();
    disposed = true;
    for (uint32_t i = 0; i < used; ++i) {
        Slot* s = At(i);
        if (s->object) { ReleaseSlot(s, i); }
    }
}

void cjw_trace_handles(CjwVisitRoot root)
{
    for (uint32_t i = 0; i < used; ++i) {
        Slot* s = At(i);
        if (s->object) { root(s->object, &s->object); }
    }
}
