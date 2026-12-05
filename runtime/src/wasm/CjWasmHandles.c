#include "CjWasmSync.h"
#include <stdlib.h>

// Never move slots. Retire a slot when its last representable generation is
// released so a host retaining an old handle cannot alias a later object.
enum { INDEX_BITS = 20, SLAB_SIZE = 256, MAX_SLOTS = 1u << INDEX_BITS, MAX_GEN = 4095 };
typedef struct {
    void* object;
    uint32_t kind;
    uint32_t next;
    uint16_t gen;
} Slot;
static Slot* slabs[MAX_SLOTS / SLAB_SIZE];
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

static Slot* Resolve(uint32_t handle, uint32_t kind)
{
    uint32_t index = handle & (MAX_SLOTS - 1);
    if (index >= used) { InvalidHandle(); }
    Slot* s = At(index);
    if (!s->object || s->gen != handle >> INDEX_BITS || s->kind != kind) { InvalidHandle(); }
    return s;
}

uint32_t cjw_handle_acquire(void* object, uint32_t kind)
{
    (void)cjw_host_context();
    cjw_heap_lock();
    if (disposed || !cjw_heap_is_object(object)) { InvalidHandle(); }
    uint32_t index = freeHead;
    if (index != MAX_SLOTS) {
        freeHead = At(index)->next;
    } else {
        if (used == MAX_SLOTS) { InvalidHandle(); }
        index = used;
        if (!(index % SLAB_SIZE)) {
            slabs[index / SLAB_SIZE] = calloc(SLAB_SIZE, sizeof(Slot));
            if (!slabs[index / SLAB_SIZE]) { InvalidHandle(); }
        }
        At(index)->gen = 1;
        ++used;
    }
    Slot* s = At(index);
    s->kind = kind;
    s->object = object;
    uint32_t handle = ((uint32_t)s->gen << INDEX_BITS) | index;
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
