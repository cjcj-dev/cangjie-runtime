// ~init() through the compiler's registration entry and TypeInfo layout.
#include "CjWasmSync.h"
#include "CjWasmObjectModel.h"
#include <stdio.h>
#include <string.h>

void* CJ_MCC_NewObject(const void* typeInfo, uint32_t size);
void* CJ_MCC_OnFinalizerCreated(void* object);
void CJ_MCC_ReferenceInvokeFinalize(void* object);
_Noreturn void CJ_MCC_ThrowException(void* exception);
extern void CJ_MRT_CjRuntimeStart(int (*entry)(void));

typedef struct { _Alignas(8) uint8_t b[56]; } TestTI;
typedef struct { _Alignas(8) uint8_t b[36]; } TestTT;
typedef struct Node { const void* ti; uint32_t pad; struct Node* next; uint32_t id; } Node;
typedef struct WeakNode { const void* ti; uint32_t pad; void* referent; } WeakNode;
typedef void (*Finalizer)(void*, const void*);
#define NODES 220

static struct { uint32_t bits; uint8_t bytes[4]; } nodeTib = { 1, { 1 } };   // payload word 0 is a reference
static TestTI tiLeaf, tiBasic, tiRevive, tiAlloc, tiThrow, tiGeneric, tiWeakRef, tiWeakSub;
static TestTT ttGeneric;
static Node* rooted;
static Node* revived;
static Node* strongTarget;
static int weakSubCleared, weakSubKept;
static unsigned runs[NODES];
static unsigned badThis, badType, badField;
static int fails;

static void Check(bool ok, const char* what)
{
    if (!ok) { printf("check failed: %s\n", what); ++fails; }
}

static void InitType(TestTI* ti, Finalizer finalize)
{
    memset(ti, 0, sizeof(*ti));
    *(const char**)ti->b = "test";
    *(int8_t*)(ti->b + CJW_TI_KIND_OFFSET) = (int8_t)-128;
    ti->b[CJW_TI_FLAG_OFFSET] = CJW_FLAG_HAS_REF_FIELD_BIT | (finalize ? 2u : 0u);
    *(uint32_t*)(ti->b + CJW_TI_SIZE_OFFSET) = sizeof(Node) - CJW_OBJECT_HEADER_SIZE;
    *(const void**)(ti->b + CJW_TI_GCTIB_OFFSET) = &nodeTib;
    *(Finalizer*)(ti->b + 28) = finalize;
}

static Node* New(const TestTI* ti, uint32_t id, Node* next)
{
    void* slot = next;
    cjw_add_root(&slot);
    Node* n = CJ_MCC_NewObject(ti, sizeof(Node));
    cjw_remove_root(&slot);
    n->next = next;
    n->id = id;
    return CJ_MCC_OnFinalizerCreated(n);
}

static void Record(Node* n, const void* outer, const TestTI* expected)
{
    if (!cjw_heap_is_object(n) || n->id >= NODES) { ++badThis; return; }
    if (outer != expected || n->ti != expected) { ++badType; }
    if (n->next && (!cjw_heap_is_object(n->next) || n->next->id != n->id + 1)) { ++badField; }
    ++runs[n->id];
}

static void Basic(void* self, const void* outer) { Record(self, outer, &tiBasic); }
static void Generic(void* self, const void* outer) { Record(self, outer, &tiGeneric); }
static void Revive(void* self, const void* outer) { Record(self, outer, &tiRevive); revived = self; }
static void Throw(void* self, const void* outer)
{
    Record(self, outer, &tiThrow);
    CjwRootFrame dead = { __cj_root_top, NULL, 0 };   // left linked by the unwinding
    __cj_root_top = &dead;
    CJ_MCC_ThrowException(self);
}
static void Allocate(void* self, const void* outer)
{
    Record(self, outer, &tiAlloc);
    for (int i = 0; i < 300; ++i) { (void)CJ_MCC_NewObject(&tiLeaf, sizeof(Node)); }
    cjw_collect();
    Record(self, outer, &tiAlloc);   // still rooted after a nested collection
}
static void WeakSubFin(void* self, const void* outer)
{
    Node* n = (Node*)self;
    if (!cjw_heap_is_object(n) || n->id >= NODES) { ++badThis; return; }
    if (outer != &tiWeakSub || n->ti != &tiWeakSub) { ++badType; }
    ++runs[n->id];
    WeakNode* w = (WeakNode*)n->next;
    if (n->id == 202) {
        weakSubCleared = (w && cjw_heap_is_object(w) && w->referent == NULL) ? 1 : -1;
        revived = (Node*)w;   // keep w alive so heap verifier inspects its cleared slot
    } else if (n->id == 203) {
        weakSubKept = (w && cjw_heap_is_object(w) && w->referent == strongTarget) ? 1 : -1;
    }
}

static WeakNode* NewWeak(void* referent)
{
    void* slot = referent;
    cjw_add_root(&slot);
    WeakNode* w = CJ_MCC_NewObject(&tiWeakRef, sizeof(WeakNode));
    cjw_remove_root(&slot);
    w->referent = referent;
    return w;
}

static unsigned Sum(unsigned from, unsigned to)
{
    unsigned n = 0;
    for (unsigned i = from; i < to; ++i) { n += runs[i]; }
    return n;
}

static int Entry(void)
{
    InitType(&tiLeaf, NULL);
    InitType(&tiBasic, Basic);
    InitType(&tiRevive, Revive);
    InitType(&tiAlloc, Allocate);
    InitType(&tiThrow, Throw);
    InitType(&tiGeneric, NULL);
    tiGeneric.b[CJW_TI_FLAG_OFFSET] |= 2u;
    tiGeneric.b[21] = 1;                                        // typeArgNum: the slot holds the TypeTemplate
    *(const void**)(tiGeneric.b + 28) = &ttGeneric;
    *(Finalizer*)(ttGeneric.b + 20) = Generic;
    InitType(&tiWeakSub, WeakSubFin);
    memset(&tiWeakRef, 0, sizeof(tiWeakRef));
    *(const char**)tiWeakRef.b = "WeakRef";
    *(int8_t*)(tiWeakRef.b + CJW_TI_KIND_OFFSET) = CJW_KIND_WEAKREF;
    tiWeakRef.b[CJW_TI_FLAG_OFFSET] = CJW_FLAG_HAS_REF_FIELD_BIT;
    *(uint32_t*)(tiWeakRef.b + CJW_TI_SIZE_OFFSET) = sizeof(WeakNode) - CJW_OBJECT_HEADER_SIZE;
    *(const void**)(tiWeakRef.b + CJW_TI_GCTIB_OFFSET) = &nodeTib;
    cjw_add_root((void**)&rooted);
    cjw_add_root((void**)&revived);
    cjw_add_root((void**)&strongTarget);

    // Reachable objects wait. The dead pair is finalized with its field intact, although both are garbage.
    rooted = New(&tiBasic, 0, NULL);
    (void)New(&tiBasic, 1, New(&tiBasic, 2, NULL));
    (void)New(&tiLeaf, 3, NULL);
    cjw_collect();
    Check(runs[0] == 0, "a reachable object was finalized");
    Check(runs[1] == 1 && runs[2] == 1, "unreachable objects finalized once");
    rooted = NULL;
    cjw_collect();
    cjw_collect();
    Check(runs[0] == 1 && Sum(1, 3) == 2, "finalized after its root was cleared, others not repeated");

    // Resurrection keeps the subgraph and does not register the object again.
    (void)New(&tiRevive, 10, New(&tiLeaf, 11, NULL));
    cjw_collect();
    cjw_collect();
    Check(runs[10] == 1 && revived && cjw_heap_is_object(revived) && revived->next && revived->next->id == 11,
          "resurrected object and its field survive");
    void* old = revived;
    revived = NULL;
    cjw_collect();
    cjw_collect();
    Check(runs[10] == 1, "a resurrected object is not finalized again");
    Check(old && !cjw_heap_is_object(old), "a resurrected object is reclaimed later");

    // Nested collections run while other entries are pending, and a new object may be registered meanwhile.
    for (unsigned i = 20; i < 40; ++i) { (void)New(i & 1 ? &tiAlloc : &tiBasic, i, NULL); }
    cjw_collect();
    for (unsigned i = 20; i < 40; ++i) { Check(runs[i] == (i & 1 ? 2 : 1), "nested collection loses or repeats an entry"); }

    // An exception ends one finalizer only and leaves the interrupted context as it was.
    CjwRootFrame* top = __cj_root_top;
    void* inFlight = New(&tiLeaf, 41, NULL);
    cjw_context()->inFlightException = inFlight;
    for (unsigned i = 42; i < 50; ++i) { (void)New(i & 1 ? &tiBasic : &tiThrow, i, NULL); }
    cjw_collect();
    Check(Sum(42, 50) == 8, "finalizers after a throwing one still run");
    Check(__cj_root_top == top, "root chain restored after a swallowed exception");
    Check(cjw_context()->inFlightException == inFlight && cjw_heap_is_object(inFlight), "exception in flight preserved");
    cjw_context()->inFlightException = NULL;

    (void)New(&tiGeneric, 60, NULL);
    cjw_collect();
    Check(runs[60] == 1, "generic instance uses the TypeTemplate finalizer");

    // The registry grows, and a collection started by an allocation drains too.
    for (unsigned i = 70; i < 200; ++i) { (void)New(&tiBasic, i, NULL); }
    for (int i = 0; i < 400000 && Sum(70, 200) < 200 - 70; ++i) { (void)CJ_MCC_NewObject(&tiLeaf, sizeof(Node)); }
    Check(Sum(70, 200) == 200 - 70, "allocation-triggered collection runs finalizers");
    for (unsigned i = 70; i < 200; ++i) { Check(runs[i] == 1, "finalized exactly once"); }

    Node* direct = New(&tiBasic, 61, NULL);
    CJ_MCC_ReferenceInvokeFinalize(direct);
    Check(runs[61] == 1, "ReferenceInvokeFinalize runs the finalizer");

    // WeakRef/Finalizer ordering (ZGC ReferenceProcessor):
    // (a) Strongly-reachable WeakRefs to an unreachable finalizable A and to B (reachable only via A)
    //     are cleared in the same GC that schedules A's finalizer, while A still sees valid B.
    struct { CjwRootFrame* prev; const CjwFrameRanges* ranges; uint32_t nslots; void* s[6]; } wf =
        { __cj_root_top, NULL, 6, { NULL, NULL, NULL, NULL, NULL, NULL } };
    __cj_root_top = (CjwRootFrame*)&wf;
    wf.s[0] = New(&tiLeaf, 201, NULL);                   // B
    wf.s[1] = New(&tiBasic, 200, (Node*)wf.s[0]);        // A -> B
    wf.s[2] = NewWeak(wf.s[1]);                          // wA -> A
    wf.s[3] = NewWeak(wf.s[0]);                          // wB -> B
    wf.s[0] = NULL;
    wf.s[1] = NULL;
    cjw_collect();
    Check(runs[200] == 1, "finalizable A runs once with valid B");
    Check(((WeakNode*)wf.s[2])->referent == NULL, "WeakRef to unreachable finalizable A cleared in same GC");
    Check(((WeakNode*)wf.s[3])->referent == NULL, "WeakRef to B (reachable only via finalizer A) cleared in same GC");
    wf.s[2] = NULL;
    wf.s[3] = NULL;

    // (b) A WeakRef reachable only from A2's finalizer subgraph pointing to truly dead C is cleared before Sweep(),
    //     while one pointing to strongly-reachable strongTarget is kept.
    strongTarget = New(&tiLeaf, 205, NULL);
    wf.s[0] = New(&tiLeaf, 204, NULL);                   // C (will die)
    uintptr_t deadCAddr = (uintptr_t)wf.s[0];
    wf.s[1] = NewWeak(wf.s[0]);                          // wSub -> C
    wf.s[2] = New(&tiWeakSub, 202, (Node*)wf.s[1]);      // A2 -> wSub
    wf.s[3] = NewWeak(strongTarget);                     // wSubLive -> strongTarget
    wf.s[4] = New(&tiWeakSub, 203, (Node*)wf.s[3]);      // A3 -> wSubLive
    wf.s[0] = wf.s[1] = wf.s[2] = wf.s[3] = wf.s[4] = NULL;
    cjw_collect();
    Check(runs[202] == 1 && weakSubCleared == 1, "WeakRef inside resurrected finalizer subgraph to dead C cleared before sweep");
    Check(!cjw_heap_is_object((void*)deadCAddr), "dead C reclaimed in same GC");
    Check(runs[203] == 1 && weakSubKept == 1, "WeakRef inside resurrected finalizer subgraph to live target kept");
    CjwHeapVerifyStats v;
    cjw_gc_verify_heap(&v);
    Check(!v.untraceable, "heap verify clean with resurrected WeakRef");
    revived = NULL;
    strongTarget = NULL;

    // Polish: cjw_finalizer_of(NULL) == NULL and duplicate registration deduplicates.
    Check(cjw_finalizer_of(NULL) == NULL, "cjw_finalizer_of(NULL) returns NULL");
    wf.s[0] = New(&tiBasic, 206, NULL);
    CJ_MCC_OnFinalizerCreated(wf.s[0]);
    wf.s[0] = NULL;
    cjw_collect();
    cjw_collect();
    Check(runs[206] == 1, "duplicate finalizer registration finalizes once");
    __cj_root_top = wf.prev;

    Check(!badThis && !badType && !badField, "this, outerTI and fields");
    printf("FINALIZER_FAILS=%d\n", fails);
    fflush(stdout);
    return fails;
}

void cjw_finalizer_test_main(int argc, char** argv) __asm__("main");
void cjw_finalizer_test_main(int argc, char** argv)
{
    (void)argc;
    (void)argv;
    CJ_MRT_CjRuntimeInit();
    CJ_MRT_CjRuntimeStart(Entry);
}
