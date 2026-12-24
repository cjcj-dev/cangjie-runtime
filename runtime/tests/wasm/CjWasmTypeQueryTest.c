// Unit tests for wasm32 runtime type-system queries:
// CJ_MCC_IsSubType (Nothing, tuple, func), CJ_MCC_IsTupleTypeOf (boxed + nested inline),
// TryUpdateExtData (inherited default methods + outer-TI layout), and CJ_MCC_GetMethodOuterTI
// (generic outer TI via a super type).
#include "CjWasmHeap.h"
#include "CjWasmObjectModel.h"
#include "CjWasmRuntime.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

void* CJ_MCC_NewObject(const void* typeInfo, uint32_t size);
void* CJ_MCC_NewWeakRefObject(const void* typeInfo, uint32_t size);
void* CJ_MCC_ReadWeakRef(void* obj, void** field);
void CJ_MCC_WriteRefField_Weak(void* ref, void* obj, void** field);
uint8_t CJ_MCC_IsSubType(const void* typeInfo, const void* superTypeInfo);
uint8_t CJ_MCC_IsTupleTypeOf(const void* obj, const void* typeInfo, const void* targetTypeInfo);
void* CJ_MCC_GetMTable(const void* ti, const void* itf);
void* CJ_MCC_GetMethodOuterTI(const void* ti, const void* itf, uint64_t index);
void CJ_MCC_InvokeGC(bool heavy);
void CJ_MCC_InvokeGCImpl(bool sync);
size_t CJ_MCC_GetGCCount(void);
uint64_t CJ_MCC_GetGCTimeUs(void);
size_t CJ_MCC_GetGCFreedSize(void);
void CJ_MCC_SetGCThreshold(uint64_t threshold);
size_t CJ_MCC_GetMaxHeapSize(void);
size_t CJ_MCC_GetAllocatedHeapSize(void);
ssize_t CJ_MCC_GetRealHeapSize(void);
bool CJ_MCC_IsGCRunning(void);
size_t CJ_MCC_GetCJThreadNumber(void);
size_t CJ_MCC_GetBlockingCJThreadNumber(void);
size_t CJ_MCC_GetNativeThreadNumber(void);
bool CJ_MCC_DumpCJHeapData(int32_t fd);
bool CJ_MCC_StartCpuProfiling(void);
bool CJ_MCC_StopCpuProfiling(int32_t fd);

typedef struct TestTI TestTI;
struct TestTI {
    const char* name;
    int8_t kind;
    uint8_t flag;
    uint16_t fieldsNum;
    uint32_t size;
    const void* gctib;
    uint32_t uuid;
    uint8_t align;
    uint8_t typeArgNum;
    uint16_t inheritedClassNum;
    uint32_t* offsets;
    const void* sourceGeneric;
    TestTI** typeArgs;
    TestTI** fields;
    TestTI* super;
    void** extensionDefPtr;
    void* mtable;
    void* reflection;
};
_Static_assert(sizeof(TestTI) == 56, "TestTI layout");

typedef struct __attribute__((packed, aligned(4))) {
    uint32_t argNum;
    uint8_t isInterfaceTypeInfo;
    uint8_t flag;
    uint16_t funcTableSize;
    const void* target;
    const void* interface;
    void* whereCondFn;
    void** funcTable;
} TestExtData;

typedef struct {
    const char* name;
    int8_t kind;
    uint8_t flag;
    uint16_t fieldsNum;
    uint16_t typeArgsNum;
    void* fieldsFns;
    void* superFn;
    void* finalizer;
    void* reflection;
    void** extensionDefPtr;
    uint16_t inheritedClassNum;
} TestTT;

enum {
    TK_CLASS = -128,
    TK_INTERFACE = -127,
    TK_RAWARRAY = -126,
    TK_FUNC = -125,
    TK_NOTHING = 0,
    TK_INT32 = 8,
    TK_INT64 = 9,
    TK_CPOINTER = 18,
    TK_CFUNC = 19,
    TK_VARRAY = 20,
    TK_TUPLE = 21
};

static int g_fails = 0;

#define CHECK(cond, label) do { \
    if (!(cond)) { \
        printf("FAIL %s (%s:%d)\n", (label), __FILE__, __LINE__); \
        ++g_fails; \
    } \
} while (0)

static TestTI tiNothing = { .name = "Nothing", .kind = TK_NOTHING };
static TestTI tiInt32   = { .name = "Int32",   .kind = TK_INT32, .size = 4, .align = 4 };
static TestTI tiInt64   = { .name = "Int64",   .kind = TK_INT64, .size = 8, .align = 8 };
static TestTI tiBase    = { .name = "Base",    .kind = TK_CLASS, .size = 8, .align = 4 };
static TestTI tiSub     = { .name = "Sub",     .kind = TK_CLASS, .size = 8, .align = 4, .super = &tiBase };
static TestTI tiOther   = { .name = "Other",   .kind = TK_CLASS, .size = 8, .align = 4 };

static void TestIsSubTypeNothingTupleFunc(void)
{
    // Nothing <: everything
    CHECK(CJ_MCC_IsSubType(&tiNothing, &tiBase) == 1, "nothing_sub_class");
    CHECK(CJ_MCC_IsSubType(&tiNothing, &tiInt64) == 1, "nothing_sub_prim");

    // Tuple covariance: (Sub, Int64) <: (Base, Int64)
    static TestTI* fSubI64[2] = { &tiSub, &tiInt64 };
    static TestTI* fBaseI64[2] = { &tiBase, &tiInt64 };
    static TestTI* fBaseI32[2] = { &tiBase, &tiInt32 };
    static TestTI* fBase3[3] = { &tiBase, &tiInt64, &tiInt64 };
    static uint32_t off2[2] = { 0, 8 };
    static uint32_t off3[3] = { 0, 8, 16 };
    static TestTI tSubI64  = { .name = "(Sub,Int64)",       .kind = TK_TUPLE, .fieldsNum = 2, .size = 16, .align = 8, .offsets = off2, .fields = fSubI64 };
    static TestTI tBaseI64 = { .name = "(Base,Int64)",      .kind = TK_TUPLE, .fieldsNum = 2, .size = 16, .align = 8, .offsets = off2, .fields = fBaseI64 };
    static TestTI tBaseI32 = { .name = "(Base,Int32)",      .kind = TK_TUPLE, .fieldsNum = 2, .size = 8,  .align = 4, .offsets = off2, .fields = fBaseI32 };
    static TestTI tBase3   = { .name = "(Base,Int64,Int64)",.kind = TK_TUPLE, .fieldsNum = 3, .size = 24, .align = 8, .offsets = off3, .fields = fBase3 };

    CHECK(CJ_MCC_IsSubType(&tiNothing, &tBaseI64) == 1, "nothing_sub_tuple");
    CHECK(CJ_MCC_IsSubType(&tSubI64, &tBaseI64) == 1, "tuple_covariant_ok");
    CHECK(CJ_MCC_IsSubType(&tBaseI64, &tSubI64) == 0, "tuple_covariant_rev");
    CHECK(CJ_MCC_IsSubType(&tSubI64, &tBaseI32) == 0, "tuple_elem_mismatch");
    CHECK(CJ_MCC_IsSubType(&tSubI64, &tBase3) == 0, "tuple_arity_mismatch");
    CHECK(CJ_MCC_IsSubType(&tiBase, &tBaseI64) == 0, "class_not_tuple");

    // Func variance: (Base) -> Sub <: (Sub) -> Base
    // typeArgs[0] = return type (covariant), typeArgs[1..] = param types (contravariant).
    static TestTI* fnArgsBaseToSub[2] = { &tiSub, &tiBase };
    static TestTI* fnArgsSubToBase[2] = { &tiBase, &tiSub };
    static TestTI* fnArgsSubToSub[2]  = { &tiSub, &tiSub };
    static TestTI* fnArgsBaseToBase[2] = { &tiBase, &tiBase };
    static TestTI fnBaseToSub  = { .name = "(Base)->Sub.Type",  .kind = TK_CFUNC, .typeArgNum = 2, .typeArgs = fnArgsBaseToSub };
    static TestTI fnSubToBase  = { .name = "(Sub)->Base.Type",  .kind = TK_CFUNC, .typeArgNum = 2, .typeArgs = fnArgsSubToBase };
    static TestTI fnSubToSub   = { .name = "(Sub)->Sub.Type",   .kind = TK_CFUNC, .typeArgNum = 2, .typeArgs = fnArgsSubToSub };
    static TestTI fnBaseToBase = { .name = "(Base)->Base.Type", .kind = TK_CFUNC, .typeArgNum = 2, .typeArgs = fnArgsBaseToBase };

    static TestTI* clArgsBaseToSub[1]  = { &fnBaseToSub };
    static TestTI* clArgsSubToBase[1]  = { &fnSubToBase };
    static TestTI* clArgsSubToSub[1]   = { &fnSubToSub };
    static TestTI* clArgsBaseToBase[1] = { &fnBaseToBase };
    static TestTI clBaseToSub  = { .name = "Closure<(Base)->Sub>",  .kind = TK_FUNC, .typeArgNum = 1, .typeArgs = clArgsBaseToSub };
    static TestTI clSubToBase  = { .name = "Closure<(Sub)->Base>",  .kind = TK_FUNC, .typeArgNum = 1, .typeArgs = clArgsSubToBase };
    static TestTI clSubToSub   = { .name = "Closure<(Sub)->Sub>",   .kind = TK_FUNC, .typeArgNum = 1, .typeArgs = clArgsSubToSub };
    static TestTI clBaseToBase = { .name = "Closure<(Base)->Base>", .kind = TK_FUNC, .typeArgNum = 1, .typeArgs = clArgsBaseToBase };

    static TestTI autoEnvBaseToSub  = { .name = "$AutoEnv$1", .kind = TK_CLASS, .super = &clBaseToSub };
    static TestTI autoEnvSubToSub   = { .name = "$AutoEnv$2", .kind = TK_CLASS, .super = &clSubToSub };
    static TestTI autoEnvBaseToBase = { .name = "$AutoEnv$3", .kind = TK_CLASS, .super = &clBaseToBase };

    CHECK(CJ_MCC_IsSubType(&autoEnvBaseToSub, &clSubToBase) == 1, "func_sub_covariant_ret_contra_param");
    CHECK(CJ_MCC_IsSubType(&clBaseToSub, &clSubToBase) == 1, "func_closure_direct_sub");
    CHECK(CJ_MCC_IsSubType(&autoEnvSubToSub, &clBaseToSub) == 0, "func_param_not_covariant");
    CHECK(CJ_MCC_IsSubType(&autoEnvBaseToBase, &clBaseToSub) == 0, "func_ret_not_contravariant");
    CHECK(CJ_MCC_IsSubType(&tiBase, &clSubToBase) == 0, "non_closure_not_func");

    // Non-class types store componentTypeInfo in CjwTI.super (RawArray, CPointer, VArray);
    // they must never match a function target TypeInfo even when their component is K_FUNC.
    static TestTI rawArrayOfFunc = { .name = "RawArray<Closure<(Base)->Sub>>", .kind = TK_RAWARRAY, .super = &clBaseToSub };
    static TestTI cpointerOfFunc = { .name = "CPointer<Closure<(Base)->Sub>>", .kind = TK_CPOINTER, .super = &clBaseToSub };
    static TestTI varrayOfFunc   = { .name = "VArray<Closure<(Base)->Sub>,$2>", .kind = TK_VARRAY, .fieldsNum = 2, .super = &clBaseToSub };
    CHECK(CJ_MCC_IsSubType(&rawArrayOfFunc, &clSubToBase) == 0, "rawarray_of_func_not_func");
    CHECK(CJ_MCC_IsSubType(&cpointerOfFunc, &clSubToBase) == 0, "cpointer_of_func_not_func");
    CHECK(CJ_MCC_IsSubType(&varrayOfFunc, &clSubToBase) == 0, "varray_of_func_not_func");
}

static void TestIsTupleTypeOf(void)
{
    static TestTI* fBaseI64[2] = { &tiBase, &tiInt64 };
    static TestTI* fSubI64[2]  = { &tiSub,  &tiInt64 };
    static TestTI* fOtherI64[2] = { &tiOther, &tiInt64 };
    static TestTI* fI64Sub[2]  = { &tiInt64, &tiSub };
    static uint32_t offRefI64[2] = { 0, 8 };
    static uint32_t offI64Ref[2] = { 0, 8 };
    static TestTI tBaseI64  = { .name = "(Base,Int64)",  .kind = TK_TUPLE, .fieldsNum = 2, .size = 16, .align = 8, .offsets = offRefI64, .fields = fBaseI64 };
    static TestTI tSubI64   = { .name = "(Sub,Int64)",   .kind = TK_TUPLE, .fieldsNum = 2, .size = 16, .align = 8, .offsets = offRefI64, .fields = fSubI64 };
    static TestTI tOtherI64 = { .name = "(Other,Int64)", .kind = TK_TUPLE, .fieldsNum = 2, .size = 16, .align = 8, .offsets = offRefI64, .fields = fOtherI64 };
    static TestTI tI64Sub   = { .name = "(Int64,Sub)",   .kind = TK_TUPLE, .fieldsNum = 2, .size = 16, .align = 8, .offsets = offI64Ref, .fields = fI64Sub };

    void* subObj = CJ_MCC_NewObject(&tiSub, 16);
    void* baseObj = CJ_MCC_NewObject(&tiBase, 16);

    // Boxed tuple (typeInfo == NULL) statically typed as (Base, Int64), holding a Sub instance.
    uint8_t* boxed = (uint8_t*)CJ_MCC_NewObject(&tBaseI64, CJW_OBJECT_HEADER_SIZE + 16);
    *(void**)(boxed + CJW_OBJECT_HEADER_SIZE + 0) = subObj;
    *(int64_t*)(boxed + CJW_OBJECT_HEADER_SIZE + 8) = 42;

    CHECK(CJ_MCC_IsTupleTypeOf(boxed, NULL, &tBaseI64) == 1, "boxed_tuple_same");
    CHECK(CJ_MCC_IsTupleTypeOf(boxed, NULL, &tSubI64) == 1, "boxed_tuple_dynamic_sub");
    CHECK(CJ_MCC_IsTupleTypeOf(boxed, NULL, &tOtherI64) == 0, "boxed_tuple_dynamic_mismatch");
    CHECK(CJ_MCC_IsTupleTypeOf(boxed, NULL, &tiBase) == 0, "boxed_tuple_non_tuple_target");
    CHECK(CJ_MCC_IsTupleTypeOf(subObj, NULL, &tBaseI64) == 0, "non_tuple_obj_rejected");

    // Nested inline tuple: ((Base, Int64), Base) with runtime values ((subObj, 7), baseObj).
    static TestTI* fOuterSrc[2] = { &tBaseI64, &tiBase };
    static TestTI* fOuterOk[2]  = { &tSubI64,  &tiBase };
    static TestTI* fOuterBad[2] = { &tSubI64,  &tiSub };
    static uint32_t offOuter[2] = { 0, 16 };
    static TestTI tOuterSrc = { .name = "((Base,Int64),Base)", .kind = TK_TUPLE, .fieldsNum = 2, .size = 24, .align = 8, .offsets = offOuter, .fields = fOuterSrc };
    static TestTI tOuterOk  = { .name = "((Sub,Int64),Base)",  .kind = TK_TUPLE, .fieldsNum = 2, .size = 24, .align = 8, .offsets = offOuter, .fields = fOuterOk };
    static TestTI tOuterBad = { .name = "((Sub,Int64),Sub)",   .kind = TK_TUPLE, .fieldsNum = 2, .size = 24, .align = 8, .offsets = offOuter, .fields = fOuterBad };

    _Alignas(8) uint8_t inlineOuter[24];
    memset(inlineOuter, 0, sizeof(inlineOuter));
    *(void**)(inlineOuter + 0) = subObj;
    *(int64_t*)(inlineOuter + 8) = 7;
    *(void**)(inlineOuter + 16) = baseObj;

    CHECK(CJ_MCC_IsTupleTypeOf(inlineOuter, &tOuterSrc, &tOuterOk) == 1, "nested_tuple_ok");
    CHECK(CJ_MCC_IsTupleTypeOf(inlineOuter, &tOuterSrc, &tOuterBad) == 0, "nested_tuple_second_mismatch");

    // Value field (Int64) vs reference target (Base) must return 0 without dereferencing the integer!
    _Alignas(8) uint8_t valTuple[16];
    *(int64_t*)(valTuple + 0) = 0xDEADBEEF;
    *(void**)(valTuple + 8) = subObj;
    CHECK(CJ_MCC_IsTupleTypeOf(valTuple, &tI64Sub, &tBaseI64) == 0, "tuple_val_vs_ref_safe");
}

static void FnItf0(void) {}
static void FnItf1(void) {}
static void FnItf2(void) {}
static void FnBase0(void) {}
static void FnBase1(void) {}
static void FnSub0(void) {}

static void TestTryUpdateExtData(void)
{
    static void* itfFt[3] = { (void*)FnItf0, (void*)FnItf1, (void*)FnItf2 };
    static TestTI tiItf;
    static TestExtData edItf = {
        .argNum = 0, .isInterfaceTypeInfo = 1, .flag = 0x06, .funcTableSize = 3,
        .target = &tiItf, .interface = &tiItf, .funcTable = itfFt
    };
    static void* itfExtList[2] = { &edItf, NULL };
    tiItf = (TestTI){ .name = "Iface", .kind = TK_INTERFACE, .extensionDefPtr = itfExtList };

    // Base implements Iface with 2 slots (inherits slot 2 from Iface).
    static void* baseFt[2] = { (void*)FnBase0, (void*)FnBase1 };
    static TestTI tiDefBase;
    static TestExtData edBase = {
        .argNum = 0, .isInterfaceTypeInfo = 1, .flag = 0x00, .funcTableSize = 2,
        .target = &tiDefBase, .interface = &tiItf, .funcTable = baseFt
    };
    static void* baseExtList[2] = { &edBase, NULL };
    tiDefBase = (TestTI){ .name = "DefBase", .kind = TK_CLASS, .extensionDefPtr = baseExtList };

    // Sub extends Base and implements Iface with 1 slot + outer-TI fast path (flag bit 0 = 1).
    static TestTI tiDefSub;
    static void* subFtAndOuter[2] = { (void*)FnSub0, &tiDefSub };
    static TestExtData edSub = {
        .argNum = 0, .isInterfaceTypeInfo = 1, .flag = 0x01, .funcTableSize = 1,
        .target = &tiDefSub, .interface = &tiItf, .funcTable = subFtAndOuter
    };
    static void* subExtList[2] = { &edSub, NULL };
    tiDefSub = (TestTI){ .name = "DefSub", .kind = TK_CLASS, .super = &tiDefBase, .extensionDefPtr = subExtList };

    void** mt = (void**)CJ_MCC_GetMTable(&tiDefSub, &tiItf);
    CHECK(mt != NULL, "update_vmt_nonnull");
    CHECK(edSub.funcTableSize == 3, "update_vmt_size");
    CHECK((edSub.flag & 0x06u) == 0x06u, "update_vmt_flag");
    CHECK(mt[0] == (void*)FnSub0, "update_vmt_slot0_sub");
    CHECK(mt[1] == (void*)FnBase1, "update_vmt_slot1_base");
    CHECK(mt[2] == (void*)FnItf2, "update_vmt_slot2_itf");
    // Outer-TI fast path: slot 0 preserved, slots 1..2 zeroed so GetMethodOuterTI falls back to super chain.
    CHECK(mt[3] == &tiDefSub, "update_vmt_outer0_preserved");
    CHECK(mt[4] == NULL && mt[5] == NULL, "update_vmt_outer_suffix_zeroed");
    CHECK(CJ_MCC_GetMethodOuterTI(&tiDefSub, &tiItf, 0) == &tiDefSub, "outer_slot0_fast");
    CHECK(CJ_MCC_GetMethodOuterTI(&tiDefSub, &tiItf, 1) == &tiDefBase, "outer_slot1_inherited_base");
}

static const TestTI* g_lastOuterOwner = NULL;
static void* GenericOuterFn(const void* owner)
{
    const TestTI* ti = (const TestTI*)owner;
    g_lastOuterOwner = ti;
    return ti->typeArgNum > 0 ? (void*)ti->typeArgs[0] : NULL;
}

static void TestGenericOuterTiViaSuper(void)
{
    static void* genItfFt[1] = { (void*)FnItf0 };
    static TestTI tiGenItf;
    static TestExtData edGenItf = {
        .argNum = 0, .isInterfaceTypeInfo = 1, .flag = 0x06, .funcTableSize = 1,
        .target = &tiGenItf, .interface = &tiGenItf, .funcTable = genItfFt
    };
    static void* genItfExt[2] = { &edGenItf, NULL };
    tiGenItf = (TestTI){ .name = "GenIface", .kind = TK_INTERFACE, .extensionDefPtr = genItfExt };

    // Generic base template + instantiation GenBase<Int64> with outer-TI fast path function.
    static void* genBaseFtAndOuter[2] = { (void*)FnBase0, (void*)GenericOuterFn };
    static TestTT ttGenBase;
    static TestExtData edGenBase = {
        .argNum = 1, .isInterfaceTypeInfo = 1, .flag = 0x07, .funcTableSize = 1,
        .target = &ttGenBase, .interface = &tiGenItf, .funcTable = genBaseFtAndOuter
    };
    static void* genBaseExt[2] = { &edGenBase, NULL };
    ttGenBase = (TestTT){ .name = "GenBase", .kind = TK_CLASS, .typeArgsNum = 1, .extensionDefPtr = genBaseExt };

    static TestTI* genBaseArgs[1] = { &tiInt64 };
    static TestTI tiGenBaseI64 = {
        .name = "GenBase<Int64>", .kind = TK_CLASS, .typeArgNum = 1,
        .sourceGeneric = &ttGenBase, .typeArgs = genBaseArgs
    };

    // Generic subclass GenSub<Int32> <: GenBase<Int64>
    static TestTT ttGenSub = { .name = "GenSub", .kind = TK_CLASS, .typeArgsNum = 1 };
    static TestTI* genSubArgs[1] = { &tiInt32 };
    static TestTI tiGenSubI32 = {
        .name = "GenSub<Int32>", .kind = TK_CLASS, .typeArgNum = 1,
        .sourceGeneric = &ttGenSub, .typeArgs = genSubArgs, .super = &tiGenBaseI64
    };

    // Non-generic subclass ConcreteSub <: GenBase<Int64>
    static TestTI tiConcreteSub = {
        .name = "ConcreteSub", .kind = TK_CLASS, .typeArgNum = 0, .super = &tiGenBaseI64
    };

    g_lastOuterOwner = NULL;
    void* o1 = CJ_MCC_GetMethodOuterTI(&tiGenSubI32, &tiGenItf, 0);
    CHECK(o1 == &tiInt64 && g_lastOuterOwner == &tiGenBaseI64, "generic_sub_outer_via_super");

    g_lastOuterOwner = NULL;
    void* o2 = CJ_MCC_GetMethodOuterTI(&tiConcreteSub, &tiGenItf, 0);
    CHECK(o2 == &tiInt64 && g_lastOuterOwner == &tiGenBaseI64, "concrete_sub_outer_via_generic_super");
}

static void TestRuntimeStatsAndGc(void)
{
    static const struct { uint32_t nBytes; uint8_t bits[4]; } kWeakTib = { 1, { 0x01 } };
    static TestTI tiWeak = {
        .name = "WeakRef<Base>", .kind = CJW_KIND_WEAKREF, .flag = CJW_FLAG_HAS_REF_FIELD_BIT,
        .size = CJW_OBJECT_HEADER_SIZE + 8, .gctib = &kWeakTib
    };
    static void* weakRoot = NULL;
    cjw_add_root(&weakRoot);

    CJ_MCC_InvokeGC(false);
    size_t count0 = CJ_MCC_GetGCCount();
    size_t freed0 = CJ_MCC_GetGCFreedSize();
    uint64_t time0 = CJ_MCC_GetGCTimeUs();
    size_t live0 = CJ_MCC_GetAllocatedHeapSize();

    // Allocate unrooted garbage + a rooted WeakRef pointing to unrooted garbage.
    weakRoot = CJ_MCC_NewWeakRefObject(&tiWeak, CJW_OBJECT_HEADER_SIZE + 8);
    void* garbage = CJ_MCC_NewObject(&tiBase, 1024);
    void** weakSlot = (void**)((uint8_t*)weakRoot + CJW_OBJECT_HEADER_SIZE);
    CJ_MCC_WriteRefField_Weak(garbage, weakRoot, weakSlot);
    CHECK(CJ_MCC_ReadWeakRef(weakRoot, weakSlot) == garbage, "weakref_read_before_gc");

    for (int i = 0; i < 64; ++i) {
        (void)CJ_MCC_NewObject(&tiBase, 1024);
    }
    size_t live1 = CJ_MCC_GetAllocatedHeapSize();
    ssize_t real1 = CJ_MCC_GetRealHeapSize();
    size_t max1 = CJ_MCC_GetMaxHeapSize();
    CHECK(live1 > live0 + 60000u, "allocated_heap_grew");
    CHECK(real1 >= (ssize_t)live1 && real1 > 0, "real_heap_covers_allocated");
    CHECK(max1 >= (size_t)real1, "max_heap_covers_real");

    CJ_MCC_InvokeGCImpl(true);
    CHECK(CJ_MCC_GetGCCount() == count0 + 1, "gc_count_incremented");
    CHECK(CJ_MCC_GetGCFreedSize() > freed0 + 60000u, "gc_freed_size_grew");
    CHECK(CJ_MCC_GetAllocatedHeapSize() < live1, "allocated_heap_dropped");
    CHECK(CJ_MCC_GetGCTimeUs() >= time0, "gc_time_monotonic");
    CHECK(CJ_MCC_ReadWeakRef(weakRoot, weakSlot) == NULL, "weakref_cleared_by_invoke_gc");

    // Threshold in KB (32 KiB) should trigger automatic collection when allocating > 64 KiB.
    CJ_MCC_SetGCThreshold(32);
    size_t countBeforeThresh = CJ_MCC_GetGCCount();
    for (int i = 0; i < 80; ++i) {
        (void)CJ_MCC_NewObject(&tiBase, 1024);
    }
    CHECK(CJ_MCC_GetGCCount() > countBeforeThresh, "set_gc_threshold_triggers_gc");

    CHECK(CJ_MCC_IsGCRunning() == false, "gc_not_running_outside_stw");
    CHECK(CJ_MCC_GetCJThreadNumber() >= 1, "cj_thread_number");
    CHECK(CJ_MCC_GetNativeThreadNumber() >= 1, "native_thread_number");
    CHECK(CJ_MCC_GetBlockingCJThreadNumber() == 0, "blocking_thread_number");
    CHECK(CJ_MCC_DumpCJHeapData(1) == false, "dump_heap_returns_false");
    CHECK(CJ_MCC_StartCpuProfiling() == false, "start_cpu_prof_returns_false");
    CHECK(CJ_MCC_StopCpuProfiling(1) == false, "stop_cpu_prof_returns_false");

    weakRoot = NULL;
    cjw_remove_root(&weakRoot);
}

static void TestInitStaticGenericTIs(void)
{
    static void* fakeExtList[2] = { NULL, NULL };
    TestTT tt = { .name = "GenericBox", .kind = TK_CLASS, .typeArgsNum = 1, .extensionDefPtr = fakeExtList };
    TestTI staticGeneric = {
        .name = "GenericBox<Int64>", .kind = TK_CLASS, .typeArgNum = 1,
        .sourceGeneric = &tt, .extensionDefPtr = NULL
    };
    TestTI nonGenericWithFinalizer = {
        .name = "PlainFinalizer", .kind = TK_CLASS, .typeArgNum = 0,
        .sourceGeneric = (const void*)(uintptr_t)0x1234, .extensionDefPtr = NULL
    };
    void* const list[2] = { &staticGeneric, &nonGenericWithFinalizer };
    cjw_init_static_generic_tis(list, 2);
    CHECK(staticGeneric.extensionDefPtr == fakeExtList, "static_generic_ti_extdef");
    CHECK(nonGenericWithFinalizer.extensionDefPtr == NULL, "nongeneric_ti_finalizer_untouched");
}

static int Entry(void)
{
    TestIsSubTypeNothingTupleFunc();
    TestIsTupleTypeOf();
    TestTryUpdateExtData();
    TestGenericOuterTiViaSuper();
    TestRuntimeStatsAndGc();
    TestInitStaticGenericTIs();
    printf("TYPE_QUERY_FAILS=%d\n", g_fails);
    fflush(stdout);
    return g_fails;
}

extern void CJ_MRT_CjRuntimeStart(int (*entry)(void));
void cjw_typequery_test_main(int argc, char** argv) __asm__("main");
void cjw_typequery_test_main(int argc, char** argv)
{
    (void)argc;
    (void)argv;
    CJ_MRT_CjRuntimeInit();
    CJ_MRT_CjRuntimeStart(Entry);
}
