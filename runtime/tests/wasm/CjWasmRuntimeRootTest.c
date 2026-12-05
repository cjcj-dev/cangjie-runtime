// Exercise the current thread and startup metadata roots through the command ABI.
#include "CjWasmSync.h"
#include "CjWasmObjectModel.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void* CJ_MCC_NewObject(const void* typeInfo, uint32_t size);
void CJ_MCC_SetCurrentCJThreadObject(void* thread);

typedef struct { _Alignas(8) uint8_t b[56]; } TestTI;
static TestTI tiLeaf;
static void* metadataRoot;
// Stock wasm-ld needs explicit retention. W1 retains cjmetadata_* sections.
__attribute__((retain, used, section("cjmetadata_gcroots")))
static void** const rootSlot = &metadataRoot;

static unsigned initCount;
static void Init(void) { ++initCount; }
__attribute__((retain, used, section("cjmetadata_globalinitfunc")))
static void (*const initFn)(void) = Init;

static int Entry(void)
{

    memset(&tiLeaf, 0, sizeof tiLeaf);
    *(int8_t*)(tiLeaf.b + CJW_TI_KIND_OFFSET) = (int8_t)-128;   // class without references
    *(uint32_t*)(tiLeaf.b + CJW_TI_SIZE_OFFSET) = 12;
    int fails = 0;
    void* thread = CJ_MCC_NewObject(&tiLeaf, 12);
    void* control = CJ_MCC_NewObject(&tiLeaf, 12);              // only a C local: not a root
    CJ_MCC_SetCurrentCJThreadObject(thread);
    metadataRoot = CJ_MCC_NewObject(&tiLeaf, 12);
    if (initCount != 1 || !cjw_gc_enabled()) { puts("command startup incomplete"); ++fails; }
    CJ_MRT_PreInitializePackage(0);
    if (initCount != 1) { ++fails; }
    if (__CJMetadataStart.tables[CJW_GCROOTS].begin != (uintptr_t)&rootSlot) {
        puts("metadata header is missing the test root slot");
        fails++;
    }

    cjw_collect();
    if (!cjw_heap_is_object(metadataRoot)) { puts("metadata root was freed"); fails++; }
    if (!cjw_heap_is_object(thread)) { puts("check failed: thread object freed while it is the current thread"); fails++; }
    if (cjw_heap_is_object(control)) { puts("check failed: unrooted control object survived"); fails++; }
    CJ_MCC_SetCurrentCJThreadObject(NULL);
    cjw_collect();
    if (cjw_heap_is_object(thread)) { puts("check failed: thread object survived after the slot was cleared"); fails++; }
    printf("THREAD_ROOT_FAILS=%d\n", fails);
    fflush(stdout);
    return fails;
}

extern void CJ_MRT_CjRuntimeStart(int (*entry)(void));
void cjw_root_test_main(int argc, char** argv) __asm__("main");
void cjw_root_test_main(int argc, char** argv)
{
    (void)argc;
    (void)argv;
    CJ_MRT_CjRuntimeInit();
    CJ_MRT_CjRuntimeStart(Entry);
}
