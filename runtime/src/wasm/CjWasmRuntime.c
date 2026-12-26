// Cangjie runtime entry points for wasm32-wasi (M0 subset). See CjWasmRuntime.h.
#define _POSIX_C_SOURCE 200809L // clock_gettime under -std=c11
#include "CjWasmObjectModel.h"
#include "CjWasmSync.h"
#ifdef CJW_WASIP3
#include "CjWasmWasip3.h"
#endif
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <stddef.h>
#include <stdbool.h>
#include <sys/types.h>

// ---------------------------------------------------------------------------
// Shared, allocation-free stderr diagnostics (CjWasmHeap.c).
__attribute__((format(printf, 1, 2), visibility("hidden")))
void cjw_diag(const char* fmt, ...);

#if defined(__clang__)
#define CJW_COLD __attribute__((cold, noinline, minsize))
#define CJW_MINSIZE __attribute__((noinline, minsize))
#else
#define CJW_COLD __attribute__((cold, noinline))
#define CJW_MINSIZE __attribute__((noinline))
#endif

// Unsupported features
#ifndef CJW_SELFHOST_HEAP
CJW_COLD
_Noreturn void cjw_unsupported(const char* feature, int code)
{
    cjw_diag("cangjie wasm32 runtime: %s is not supported on the wasm32-wasi target yet\n", feature);
    // Diagnostics: trap instead of exiting so the host prints the wasm call stack.
    const char* trap = getenv("CJ_WASM_TRAP_ON_UNSUPPORTED");
    if (trap != NULL && trap[0] == '1') { __builtin_trap(); }
    exit(code);
}
#endif

// ---------------------------------------------------------------------------
// Arena (collector boundary): cjw_alloc / cjw_collect / cjw_arena_bytes and
// managed object/array allocation entry points live in CjWasmHeap.c so fast
// cursor allocation inlines directly into CJ_MCC_NewObject / CJ_MCC_NewArray*.

#ifndef CJW_SELFHOST_HEAP
static int8_t TiKind(const void* ti) { return *(const int8_t*)((const uint8_t*)ti + CJW_TI_KIND_OFFSET); }
static uint32_t TiSize(const void* ti) { return *(const uint32_t*)((const uint8_t*)ti + CJW_TI_SIZE_OFFSET); }
#endif

// ---------------------------------------------------------------------------
// The non-moving collector needs no relocation barrier. Atomic reference
// entry points still synchronize concurrent mutators.
#ifndef CJW_SELFHOST_HEAP
void* CJ_MCC_ReadRefField(void* obj, void** field) { (void)obj; return *field; }
void* CJ_MCC_ReadWeakRef(void* obj, void** field) { (void)obj; return *field; }
void CJ_MCC_WriteRefField(void* ref, void* obj, void** field) { (void)obj; *field = ref; }
void CJ_MCC_WriteRefField_Strong(void* ref, void* obj, void** field) { (void)obj; *field = ref; }
void CJ_MCC_WriteRefField_Weak(void* ref, void* obj, void** field) { (void)obj; *field = ref; }
void* CJ_MCC_AtomicReadReference(void* obj, void** field, int32_t order) { (void)obj; (void)order; return __atomic_load_n(field, __ATOMIC_SEQ_CST); }
void CJ_MCC_AtomicWriteReference(void* ref, void* obj, void** field, int32_t order) { (void)obj; (void)order; __atomic_store_n(field, ref, __ATOMIC_SEQ_CST); }
void* CJ_MCC_AtomicSwapReference(void* ref, void* obj, void** field, int32_t order)
{
    (void)obj;
    (void)order;
    return __atomic_exchange_n(field, ref, __ATOMIC_SEQ_CST);
}

bool CJ_MCC_AtomicCompareAndSwapReference(void* oldRef, void* newRef, void* obj, void** field,
                                         int32_t successOrder, int32_t failureOrder)
{
    (void)obj;
    (void)successOrder;
    (void)failureOrder;
    return __atomic_compare_exchange_n(field, &oldRef, newRef, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}
void CJ_MCC_WriteStructField(void* obj, void* dst, size_t dstLen, const void* src, size_t srcLen, const void* gctib)
{
    (void)obj; (void)gctib;
    memmove(dst, src, srcLen < dstLen ? srcLen : dstLen);
}
void CJ_MCC_ReadStructField(void* dst, void* obj, const void* src, size_t size, const void* gctib)
{
    (void)obj; (void)gctib;
    memmove(dst, src, size);
}
// Generic (boxed) values: the payload follows the object header.
void CJ_MCC_WriteGeneric(void* obj, void* fieldPtr, const void* src, size_t size)
{
    (void)obj;
    if (src != NULL && size != 0) { memmove(fieldPtr, (const uint8_t*)src + CJW_OBJECT_HEADER_SIZE, size); }
}
void CJ_MCC_ReadGeneric(void* dst, void* obj, const void* fieldPtr, size_t size)
{
    (void)obj;
    if (size != 0) { memmove((uint8_t*)dst + CJW_OBJECT_HEADER_SIZE, fieldPtr, size); }
}
// Unlike ReadGeneric/WriteGeneric, one operand here is a native payload
// address. The STW collector scans the resulting slots at the next safepoint.
static void CheckPayloadSize(const void* obj, size_t size)
{
    const uint8_t* ti = cjw_obj_ti(obj);
    size_t limit = TiSize(ti);
    if (TiKind(ti) == CJW_KIND_RAWARRAY) {
        int64_t count = *(const int64_t*)((const uint8_t*)obj + CJW_ARRAY_LENGTH_OFFSET);
        size_t width = cjw_array_elem_bytes(ti);
        if (count < 0 || (width && (uint64_t)count > (SIZE_MAX - CJW_ARRAY_HEADER_SIZE) / width)) {
            cjw_unsupported("invalid array payload length", CJW_RC_UNSUPPORTED);
        }
        limit = CJW_ARRAY_HEADER_SIZE - CJW_OBJECT_HEADER_SIZE + (size_t)count * width;
    }
    if (size > limit) { cjw_unsupported("generic payload exceeds instance size", CJW_RC_UNSUPPORTED); }
}

void CJ_MCC_WriteGenericPayload(void* dst, const void* src, size_t size)
{
    if (!size) { return; }
    CheckPayloadSize(dst, size);
    memmove((uint8_t*)dst + CJW_OBJECT_HEADER_SIZE, src, size);
}

void CJ_MCC_ReadGenericPayload(void* dst, const void* obj, size_t size)
{
    if (!obj || !size) { return; }
    CheckPayloadSize(obj, size);
    memmove(dst, (const uint8_t*)obj + CJW_OBJECT_HEADER_SIZE, size);
}

void* CJ_MCC_StringDedupCanonical(const void* arrayInfo, void* candidate)
{
    (void)arrayInfo;
    return candidate; // No backing-array deduplication table in this collector.
}

// LLVM may retain these markers after lowering on wasm32 (native erases CJ_LLVM_BlackHole in RS4GC).
void SetDebugLocation(void) {}
void* CJ_LLVM_BlackHole(void* p) { return p; }

void CJ_MCC_AssignGeneric(void* dst, const void* src, const void* typeInfo)
{
    if (typeInfo == NULL) { return; }
    size_t n = TiSize(typeInfo);
    if (n != 0) { memmove((uint8_t*)dst + CJW_OBJECT_HEADER_SIZE, (const uint8_t*)src + CJW_OBJECT_HEADER_SIZE, n); }
}
void CJ_MCC_ArrayCopyGeneric(void* dstObj, void* dstField, size_t dstSize, void* srcObj, const void* srcField, size_t srcSize)
{
    (void)dstObj; (void)srcObj;
    memmove(dstField, srcField, srcSize < dstSize ? srcSize : dstSize);
}
// Unsplit struct barriers on 32-bit targets (CJBarrierLowering: dst, size, src, size, gctib) and
// array copies (dstObj, dstField, dstSize, srcObj, srcField, srcSize): plain bounded copies.
void CJ_MCC_ReadStaticStruct(void* dst, size_t dstSize, const void* src, size_t srcSize, const void* gctib)
{
    (void)gctib;
    memmove(dst, src, srcSize < dstSize ? srcSize : dstSize);
}
void CJ_MCC_WriteStaticStruct(void* dst, size_t dstSize, const void* src, size_t srcSize, const void* gctib)
{
    (void)gctib;
    memmove(dst, src, srcSize < dstSize ? srcSize : dstSize);
}
void CJ_MCC_ArrayCopyRef(void* dstObj, void* dstField, size_t dstSize, void* srcObj, const void* srcField, size_t srcSize)
{
    (void)dstObj; (void)srcObj;
    memmove(dstField, srcField, srcSize < dstSize ? srcSize : dstSize);
}
void CJ_MCC_ArrayCopyStruct(void* dstObj, void* dstField, size_t dstSize, void* srcObj, const void* srcField, size_t srcSize)
{
    (void)dstObj; (void)srcObj;
    memmove(dstField, srcField, srcSize < dstSize ? srcSize : dstSize);
}

// Raw data of primitive arrays is addressed in place (no copy, nothing to unpin).
void* CJ_MCC_AcquireRawData(void* array, uint8_t* isCopy)
{
    if (isCopy != NULL) { *isCopy = 0; }
    return (uint8_t*)array + CJW_ARRAY_HEADER_SIZE;
}
void CJ_MCC_ReleaseRawData(void* array, void* rawPtr, int32_t unused) { (void)array; (void)rawPtr; (void)unused; }
#endif

// ---------------------------------------------------------------------------
// TypeInfo / TypeTemplate as emitted by cjcj for 32-bit pointers (%TypeInfo,
// %TypeTemplate; stdlib typetemplate.c structs).
typedef struct CjwTI CjwTI;
typedef CjwTI* (*CjwGenericFn)(int32_t argc, CjwTI** args);
typedef struct {
    const char* name; int8_t kind; uint8_t flag; uint16_t fieldsNum; uint16_t typeArgsNum;
    CjwGenericFn* fieldsFns; CjwGenericFn superFn; void* finalizer; void* reflection;
    void** extensionDefPtr; uint16_t inheritedClassNum;
} CjwTT;
struct CjwTI {
    const char* name; int8_t kind; uint8_t flag; uint16_t fieldsNum; uint32_t size; const void* gctib;
    uint32_t uuid; uint8_t align; uint8_t typeArgNum; uint16_t inheritedClassNum; uint32_t* offsets;
    const void* sourceGeneric; CjwTI** typeArgs; CjwTI** fields; CjwTI* super; void** extensionDefPtr;
    void* mtable; void* reflection;
};
const void* CJ_MCC_GetTypeForAny(const void* obj) { return obj ? cjw_obj_ti(obj) : NULL; }

const void* CJ_MCC_GetObjClass(const void* obj) { return CJ_MCC_GetTypeForAny(obj); }

const char* CJ_MCC_GetTypeName(const void* ti) { return ti ? ((const CjwTI*)ti)->name : NULL; }

bool CJ_MCC_IsWrapperClassForAutoEnv(const void* ti)
{
    const char* name = CJ_MCC_GetTypeName(ti);
    const char* suffix = name ? strchr(name, ':') : NULL;
    return suffix && strncmp(suffix, ":$Cw$", 5) == 0;
}

_Static_assert(sizeof(void*) == 4, "wasm32 layout");
_Static_assert(offsetof(CjwTI, size) == CJW_TI_SIZE_OFFSET, "TypeInfo.size offset");
_Static_assert(offsetof(CjwTI, super) == CJW_TI_SUPER_OFFSET, "TypeInfo.super offset");
_Static_assert(sizeof(CjwTI) == 56, "TypeInfo size");
_Static_assert(offsetof(CjwTI, typeArgNum) == CJW_TI_TYPEARGNUM_OFFSET &&
    offsetof(CjwTI, sourceGeneric) == CJW_TI_SOURCE_GENERIC_OFFSET &&
    offsetof(CjwTT, finalizer) == CJW_TT_FINALIZER_OFFSET, "finalizer layout");
_Static_assert(offsetof(CjwTT, fieldsFns) == 12 && sizeof(CjwTT) == 36, "TypeTemplate layout");

enum {
    K_CLASS = -128, K_INTERFACE = -127, K_RAWARRAY = -126, K_FUNC = -125, K_TEMP_ENUM = -124,
    K_WEAKREF_CLASS = -123, K_FOREIGN_PROXY = -122, K_EXPORTED_REF = -121, K_FINALREF_CLASS = -120,
    K_NOTHING = 0, K_UNIT = 1, K_CSTRING = 17, K_CPOINTER = 18, K_CFUNC = 19, K_VARRAY = 20, K_TUPLE = 21,
    K_STRUCT = 22, K_ENUM = 23, K_MAX = 24
};
#define CJW_FLAG_HAS_REF_FIELD 0x1u
#define CJW_SYNC_FLAGS ((1u << 2) | (1u << 3) | (1u << 4) | (1u << 5)) // future, mutex, monitor, wait queue
#define CJW_SYNC_OBJECT_SIZE 168u // runtime/src/Sync/Sync.h SYNC_OBJECT_SIZE

static int IsClassLike(int8_t k)
{
    return k == K_CLASS || k == K_WEAKREF_CLASS || k == K_FINALREF_CLASS || k == K_FOREIGN_PROXY || k == K_EXPORTED_REF;
}
static uint32_t AlignUp(uint32_t v, uint32_t a) { return a <= 1 ? v : (v + a - 1) / a * a; }

// Two TypeInfos denote the same type if they are the same object or instantiate the same
// TypeTemplate with equal arguments. wasm32 has no static-generic-TI registry, so a runtime
// instantiation and a compiler-emitted one of the same type can be distinct objects.
static int SameType(const CjwTI* a, const CjwTI* b)
{
    if (a == b) { return 1; }
    if (a == NULL || b == NULL || a->typeArgNum == 0 || a->typeArgNum != b->typeArgNum ||
        a->sourceGeneric == NULL || a->sourceGeneric != b->sourceGeneric) { return 0; }
    for (uint32_t i = 0; i < a->typeArgNum; ++i) {
        if (!SameType(a->typeArgs[i], b->typeArgs[i])) { return 0; }
    }
    return 1;
}

// TypeInfoManager::GetTypeSize
static uint32_t TypeSize(const CjwTI* ti)
{
    int8_t k = ti->kind;
    if (k == K_NOTHING || k == K_UNIT) { return 0; }
    if (k < 0) {
        if (k == -1 || k == -2) { cjw_unsupported("size of an unresolved generic TypeInfo", CJW_RC_TYPEQUERY); }
        return sizeof(void*);
    }
    if (k == K_ENUM && ti->fieldsNum == 0) { return ti->size; }
    if (k == K_ENUM || k == K_STRUCT || k == K_TUPLE) {
        uint32_t total = 0;
        for (uint32_t i = 0; i < ti->fieldsNum; ++i) {
            const CjwTI* f = ti->fields[i];
            if (f->kind == K_NOTHING || f->kind == K_UNIT) { continue; }
            total = AlignUp(total, f->kind < 0 ? sizeof(void*) : f->align);
            total += TypeSize(f);
        }
        return AlignUp(total, ti->align);
    }
    if (k == K_VARRAY) { // fieldsNum elements of the component TypeInfo (union with super)
        const CjwTI* c = ti->super;
        if (c == NULL) { cjw_unsupported("VArray TypeInfo without a component", CJW_RC_TYPEQUERY); }
        uint32_t a = c->align, total = 0, csize = TypeSize(c);
        for (uint32_t i = 0; i < ti->fieldsNum; ++i) { total = AlignUp(total, a) + csize; }
        return AlignUp(total, a);
    }
    if (k >= K_MAX) {
        cjw_diag("cangjie wasm32 runtime: TypeInfo %s has kind %d\n", ti->name ? ti->name : "?", (int)k);
        cjw_unsupported("size of a VArray/unknown TypeInfo kind", CJW_RC_TYPEQUERY);
    }
    return ti->size; // primitives, CString, CPointer, CFunc
}

// Cache of runtime instantiations, keyed by (template, args). A compact bucket chain
// gives O(1) exact-pointer hits; misses fall back to structural SameType matching.
typedef struct { const CjwTT* tt; uint32_t argc; CjwTI** args; CjwTI* ti; uint32_t exactHash; uint32_t next1; } CjwInst;
static CjwInst* g_insts = NULL;
static uint32_t g_instCount = 0, g_instCap = 0;
enum { CJW_INST_BUCKETS = 64u };
static uint32_t g_instBuckets[CJW_INST_BUCKETS]; // 1-based head index into g_insts

static uint32_t HashInstExact(const CjwTT* tt, uint32_t argc, CjwTI* const* args)
{
    uint32_t h = (uint32_t)(uintptr_t)tt * 2654435761u ^ argc;
    for (uint32_t i = 0; i < argc; ++i) { h = (h ^ (uint32_t)(uintptr_t)args[i]) * 2246822519u; }
    return h ^ (h >> 16);
}

static CjwTI* FindInst(const CjwTT* tt, uint32_t argc, CjwTI** args, uint32_t hash)
{
    for (uint32_t cur = g_instBuckets[hash & (CJW_INST_BUCKETS - 1u)]; cur != 0; cur = g_insts[cur - 1u].next1) {
        const CjwInst* e = &g_insts[cur - 1u];
        if (e->exactHash != hash || e->tt != tt || e->argc != argc) { continue; }
        uint32_t j = 0;
        while (j < argc && e->args[j] == args[j]) { ++j; }
        if (j == argc) { return e->ti; }
    }
    for (uint32_t i = 0; i < g_instCount; ++i) {
        CjwInst* e = &g_insts[i];
        if (e->tt != tt || e->argc != argc) { continue; }
        uint32_t j = 0;
        while (j < argc && SameType(e->args[j], args[j])) { ++j; }
        if (j == argc) { return e->ti; }
    }
    return NULL;
}

static char* InstName(const CjwTT* tt, uint32_t argc, CjwTI** args)
{
    size_t n = strlen(tt->name) + 3;
    for (uint32_t i = 0; i < argc; ++i) { n += strlen(args[i]->name) + 1; }
    char* s = (char*)malloc(n);
    if (s == NULL) { cjw_unsupported("memory for a TypeInfo name", CJW_RC_UNSUPPORTED); }
    strcpy(s, tt->name);
    strcat(s, "<");
    for (uint32_t i = 0; i < argc; ++i) { if (i) { strcat(s, ","); } strcat(s, args[i]->name); }
    strcat(s, ">");
    return s;
}

// Port of TypeInfoManager::CreatedTypeInfoImpl + FillRemainingField + FillOffsets
// (runtime/src/TypeInfoManager.cpp:870-1300). Not ported: GC tib (no collector),
// interface MTable (AddMTable: interface dispatch traps in GetMTableAndOuterTI) and
// reflection/enum debug info (reflection is disabled for wasm32).
CJW_MINSIZE
void* CJ_MCC_GetOrCreateTypeInfo(const void* typeTemplate, uint32_t argSize, void** typeArgs)
{
    CJW_HEAP_GUARD();
    const CjwTT* tt = (const CjwTT*)typeTemplate;
    CjwTI** args = (CjwTI**)typeArgs;
    uint32_t exactHash = HashInstExact(tt, argSize, args);
    CjwTI* found = FindInst(tt, argSize, args, exactHash);
    if (found != NULL) { return found; } // also the in-progress TypeInfo for a recursive request
    if (tt->kind == K_VARRAY) { cjw_unsupported("instantiating a VArray TypeInfo", CJW_RC_TYPEQUERY); }

    CjwTI* ti = (CjwTI*)calloc(1, sizeof(CjwTI));
    CjwTI** argCopy = (CjwTI**)calloc(argSize ? argSize : 1, sizeof(CjwTI*));
    if (ti == NULL || argCopy == NULL) { cjw_unsupported("memory for a TypeInfo", CJW_RC_UNSUPPORTED); }
    memcpy(argCopy, args, argSize * sizeof(CjwTI*));
    ti->name = InstName(tt, argSize, args);
    ti->kind = tt->kind;
    ti->flag = tt->flag;
    // cjc sets this bit on static TypeInfos only; ~init() of a class instantiated here depends on it too.
    if (tt->finalizer != NULL) { ti->flag |= CJW_FLAG_HAS_FINALIZER_BIT; }
    ti->inheritedClassNum = tt->inheritedClassNum;
    ti->extensionDefPtr = tt->extensionDefPtr;
    ti->sourceGeneric = tt;
    ti->typeArgs = argCopy;
    if (g_instCount == g_instCap) {
        g_instCap = g_instCap ? g_instCap * 2 : 64;
        g_insts = (CjwInst*)realloc(g_insts, g_instCap * sizeof(CjwInst));
        if (g_insts == NULL) { cjw_unsupported("memory for the TypeInfo cache", CJW_RC_UNSUPPORTED); }
    }
    uint32_t bucket = exactHash & (CJW_INST_BUCKETS - 1u);
    g_insts[g_instCount++] = (CjwInst){ tt, argSize, argCopy, ti, exactHash, g_instBuckets[bucket] };
    g_instBuckets[bucket] = g_instCount;

    uint32_t fieldNum = tt->fieldsNum, typeArgNum = tt->typeArgsNum;
    if (tt->kind == K_CFUNC) {
        typeArgNum = argSize;
    } else if (tt->kind == K_TUPLE || tt->kind == K_FUNC || tt->kind == K_RAWARRAY) {
        fieldNum = argSize;
        typeArgNum = argSize;
    }
    ti->fieldsNum = (uint16_t)fieldNum;
    ti->typeArgNum = (uint8_t)typeArgNum;
    if (tt->kind == K_RAWARRAY || tt->kind == K_CPOINTER) {
        ti->super = args[0]; // component TypeInfo (union with super)
        ti->size = sizeof(void*);
        ti->align = sizeof(void*);
        return ti;
    }
    if (tt->kind == K_CFUNC) {
        ti->size = sizeof(void*);
        ti->align = sizeof(void*);
        return ti;
    }
    ti->offsets = (uint32_t*)calloc(fieldNum ? fieldNum : 1, sizeof(uint32_t));
    ti->fields = (CjwTI**)calloc(fieldNum ? fieldNum : 1, sizeof(CjwTI*));
    if (ti->offsets == NULL || ti->fields == NULL) { cjw_unsupported("memory for TypeInfo fields", CJW_RC_UNSUPPORTED); }

    uint32_t offset = 0, align = 1, hasRef = 0;
    int fromArgs = tt->kind == K_TUPLE || tt->kind == K_FUNC;
    for (uint32_t f = 0; f < fieldNum; ++f) {
        CjwTI* fti = fromArgs ? args[f] : tt->fieldsFns[f]((int32_t)argSize, args);
        ti->fields[f] = fti;
        if (fti->kind == K_NOTHING || fti->kind == K_UNIT) { continue; }
        if (fti->kind < 0 || (fti->flag & CJW_FLAG_HAS_REF_FIELD)) { hasRef = 1; }
        uint32_t fa = fti->kind < 0 ? sizeof(void*) : fti->align;
        offset = AlignUp(offset, fa);
        ti->offsets[f] = offset;
        if (fa > align) { align = fa; }
        offset += TypeSize(fti);
    }
    if (hasRef) { ti->flag |= CJW_FLAG_HAS_REF_FIELD; }
    ti->align = (uint8_t)(ti->kind < 0 ? sizeof(void*) : align);
    uint32_t instanceSize = AlignUp(offset, align);
    ti->size = (ti->flag & CJW_SYNC_FLAGS) ? CJW_SYNC_OBJECT_SIZE - 8u : instanceSize;
    ti->super = tt->superFn != NULL ? tt->superFn((int32_t)argSize, args) : NULL;
    return ti;
}

static int ImplementsInterface(const CjwTI* t, const CjwTI* itf); // interface dispatch section below

// TypeInfo::IsSubType (runtime/src/ObjectModel/MClass.cpp:1475-1568): Nothing, tuples, functions,
// class inheritance from the super chain, and interface conformance from ExtensionData tables.
uint8_t CJ_MCC_IsSubType(const void* typeInfo, const void* superTypeInfo)
{
    CJW_HEAP_GUARD();
    const CjwTI* t = (const CjwTI*)typeInfo;
    const CjwTI* sup = (const CjwTI*)superTypeInfo;
    if (SameType(t, sup)) { return 1; }
    if (t == NULL || sup == NULL) { return 0; }
    if (t->kind == K_NOTHING) { return 1; }
    if (sup->kind == K_TUPLE) {
        if (t->kind != K_TUPLE || t->fieldsNum != sup->fieldsNum) { return 0; }
        if (t->fieldsNum > 0 && (t->fields == NULL || sup->fields == NULL)) { return 0; }
        for (uint16_t idx = 0; idx < t->fieldsNum; ++idx) {
            if (!CJ_MCC_IsSubType(t->fields[idx], sup->fields[idx])) { return 0; }
        }
        return 1;
    }
    if (sup->kind == K_FUNC) {
        const CjwTI* tClosure = (t->kind == K_FUNC) ? t : (IsClassLike(t->kind) ? t->super : NULL);
        if (tClosure == NULL || tClosure->kind != K_FUNC) { return 0; }
        if (tClosure->typeArgNum < 1 || sup->typeArgNum < 1 ||
            tClosure->typeArgs == NULL || sup->typeArgs == NULL) {
            return 0;
        }
        const CjwTI* thisFuncType = tClosure->typeArgs[0];
        const CjwTI* thatFuncType = sup->typeArgs[0];
        if (thisFuncType == NULL || thatFuncType == NULL) { return 0; }
        uint8_t typeArgNum = thisFuncType->typeArgNum;
        if (typeArgNum == 0 || typeArgNum != thatFuncType->typeArgNum ||
            thisFuncType->typeArgs == NULL || thatFuncType->typeArgs == NULL) {
            return 0;
        }
        // Return type (index 0) is covariant; parameter types (1..n-1) are contravariant.
        if (!CJ_MCC_IsSubType(thisFuncType->typeArgs[0], thatFuncType->typeArgs[0])) { return 0; }
        for (uint8_t idx = 1; idx < typeArgNum; ++idx) {
            if (!CJ_MCC_IsSubType(thatFuncType->typeArgs[idx], thisFuncType->typeArgs[idx])) { return 0; }
        }
        return 1;
    }
    if (IsClassLike(sup->kind)) {
        if (!IsClassLike(t->kind)) {
            if (t->kind == K_INTERFACE || t->kind == -1 || t->kind == -2 || t->kind >= K_MAX) {
                cjw_unsupported("subtype query from a non-concrete TypeInfo (CJ_MCC_IsSubType)", CJW_RC_TYPEQUERY);
            }
            return 0; // values, arrays, functions and enums never extend a class
        }
        for (const CjwTI* c = t->super; c != NULL; c = IsClassLike(c->kind) ? c->super : NULL) {
            if (SameType(c, sup)) { return 1; }
        }
        return 0;
    }
    if (sup->kind == K_INTERFACE) {
        if (t->kind == K_TEMP_ENUM && t->super != NULL) { return CJ_MCC_IsSubType(t->super, sup); }
        if (sup->name != NULL && strcmp(sup->name, "std.core:Any") == 0) { return 1; }
        if (t->kind == -1 || t->kind == -2 || t->kind >= K_MAX) {
            cjw_unsupported("subtype query from a non-concrete TypeInfo (CJ_MCC_IsSubType)", CJW_RC_TYPEQUERY);
        }
        // Own tables first, then every linked package's extension defs (the registry above), as native
        // TypeInfo::IsSubType does through the loader: a miss in both is a proof of `false`.
        return ImplementsInterface(t, sup) ? 1 : 0;
    }
    if (sup->kind == -1 || sup->kind == -2 || sup->kind >= K_MAX) {
        cjw_unsupported("subtype query against a non-concrete TypeInfo (CJ_MCC_IsSubType)", CJW_RC_TYPEQUERY);
    }
    return 0;
}

// ---------------------------------------------------------------------------
// Interface dispatch, M1 subset: a direct C port of the non-generic path of TypeInfo::GetMTable /
// FindExtensionData / ResolveInnerExtensionDefs / TryUpdateExtensionData (ObjectModel/MClass.cpp,
// ExtensionData.h). Each TypeInfo's vExtensionDataStart lists its class-chain ExtensionDatas
// ([0, validInheritNum)) followed by the ExtensionDatas whose target is the type itself; the super
// chain is searched next. Generic targets, interfaceFn-computed interfaces, where-conditions and
// incremental (default-method) function tables are explicit traps until they are ported.
typedef struct __attribute__((packed, aligned(4))) {
    uint32_t argNum; uint8_t isInterfaceTypeInfo; uint8_t flag; uint16_t funcTableSize;
    const void* target; const void* interface; void* whereCondFn; void** funcTable;
} CjwExtData;
_Static_assert(sizeof(CjwExtData) == 8 + 4 * sizeof(void*), "ExtensionData layout (ATTR_PACKED(4))");
#define CJW_ED_FT_UPDATED 0x06u // ExtensionData flag bits 1&2 = 11: funcTable updated

// ExtensionData type arguments of `resolveTi` (ResolveExtensionData): the component for RawArray /
// CPointer, otherwise the TypeInfo's own type arguments.
static uint32_t EdTypeArgs(const CjwTI* resolveTi, CjwTI*** args)
{
    if (resolveTi->kind == K_RAWARRAY || resolveTi->kind == K_CPOINTER) {
        *args = (CjwTI**)&((CjwTI*)resolveTi)->super;
        return 1;
    }
    *args = resolveTi->typeArgs;
    return resolveTi->typeArgNum;
}

// ResolveExtensionData(needCheckStop): does `ed` (past the class-chain prefix) still belong to `cur`?
static int EdTargetsType(const CjwExtData* ed, const CjwTI* cur)
{
    if (ed->argNum == 0) { return ed->target == (const void*)cur || SameType((const CjwTI*)ed->target, cur); }
    return cur->sourceGeneric != NULL && ed->target == cur->sourceGeneric;
}

// TypeInfo::GetValidInheritNum: bit 15 of validInheritNum is a flag, the count is the low 15 bits.
static uint32_t ValidInheritNum(const CjwTI* ti) { return ti->inheritedClassNum & 0x7FFFu; }

// A TypeInfo's ExtensionData list and class-chain count. Compiler-emitted static instances of generic
// types (linkonce_odr `Foo<Int64>.ti`) carry no list of their own; theirs is the TypeTemplate's, as the
// native outer traversal resolves it through sourceGeneric. sourceGeneric is only meaningful for
// generic instances (it shares storage with the finalizer of non-generic classes).
static CjwExtData** ExtDataList(const CjwTI* ti, uint32_t* classChain)
{
    if (ti->extensionDefPtr != NULL) { *classChain = ValidInheritNum(ti); return (CjwExtData**)ti->extensionDefPtr; }
    if (ti->typeArgNum != 0 && ti->sourceGeneric != NULL) {
        const CjwTT* tt = (const CjwTT*)ti->sourceGeneric;
        *classChain = tt->inheritedClassNum & 0x7FFFu;
        return (CjwExtData**)tt->extensionDefPtr;
    }
    *classChain = 0;
    return NULL;
}

static int EdMatchesWhere(const CjwExtData* ed, const CjwTI* cur)
{
    if (ed->whereCondFn == NULL) { return 1; }
    CjwTI** args = NULL;
    uint32_t argc = EdTypeArgs(cur, &args);
    return (((uintptr_t(*)(int32_t, CjwTI**))ed->whereCondFn)((int32_t)argc, args) & 0x1u) != 0;
}

static const CjwTI* EdInterface(const CjwExtData* ed, uint32_t argc, CjwTI** args)
{
    return ed->isInterfaceTypeInfo ? (const CjwTI*)ed->interface
                                   : ((CjwGenericFn)ed->interface)((int32_t)argc, args);
}

// Does `ed` give `cur` (with type arguments args[0..argc)) the interface `itf`? The loop body of native
// FindExtensionData / VisitExtensionData: where-condition on the type arguments, then the interface is
// either a TypeInfo or computed from the type arguments.
static int EdProvides(const CjwExtData* ed, uint32_t argc, CjwTI** args, const CjwTI* itf)
{
    if (ed->whereCondFn != NULL &&
        (((uintptr_t(*)(int32_t, CjwTI**))ed->whereCondFn)((int32_t)argc, args) & 0x1u) == 0) {
        return 0;
    }
    const CjwTI* edItf = EdInterface(ed, argc, args);
    return edItf == itf || SameType(edItf, itf);
}

// Cross-package extension registry: native TypeInfo::TraverseOuterExtensionDefs walks every package's
// extension defs through the loader. On wasm32 each compiled module hands its "InnerTypeExtensions" arrays
// (@ExternalExtensionDefs / @NonExternalExtensionDefs) to CJ_MCC_WasmRegisterExtensionDefs from a
// constructor (cj-wasm-roots), so the registry holds every linked package's defs before main runs.
// Entries removed by GlobalDCE are null and skipped. Keep a small inline buffer so single-image
// modules neither reserve 32 KiB of static BSS nor call malloc at startup.
typedef struct { CjwExtData** defs; uint32_t count; } CjwExtDefTable;
enum { CJW_INLINE_EXTDEF_TABLES = 4u };
static CjwExtDefTable g_inlineExtDefs[CJW_INLINE_EXTDEF_TABLES];
static CjwExtDefTable* g_extDefTables = g_inlineExtDefs;
static uint32_t g_extDefTableNum = 0;
static uint32_t g_extDefTableCap = CJW_INLINE_EXTDEF_TABLES;

void CJ_MCC_WasmRegisterExtensionDefs(void* defs, uint32_t count)
{
    CJW_HEAP_GUARD();
    if (defs == NULL || count == 0) { return; }
    for (uint32_t i = 0; i < g_extDefTableNum; ++i) {
        if (g_extDefTables[i].defs == defs && g_extDefTables[i].count == count) { return; }
    }
    if (g_extDefTableNum == g_extDefTableCap) {
        uint32_t nextCap = g_extDefTableCap < 32u ? 32u : g_extDefTableCap * 2u;
        CjwExtDefTable* next;
        if (g_extDefTables == g_inlineExtDefs) {
            next = (CjwExtDefTable*)malloc((size_t)nextCap * sizeof(*next));
            if (next != NULL) { memcpy(next, g_inlineExtDefs, sizeof(g_inlineExtDefs)); }
        } else {
            next = (CjwExtDefTable*)realloc(g_extDefTables, (size_t)nextCap * sizeof(*next));
        }
        if (next == NULL) {
            cjw_unsupported("memory for the wasm32 extension def registry", CJW_RC_UNSUPPORTED);
        }
        g_extDefTables = next;
        g_extDefTableCap = nextCap;
    }
    g_extDefTables[g_extDefTableNum].defs = (CjwExtData**)defs;
    g_extDefTables[g_extDefTableNum].count = count;
    ++g_extDefTableNum;
}

// Mirror CJFileLoader::RegisterTypeInfoCreatedByFE (CjFileLoader.cpp:270-273): compiler-emitted
// static generic TypeInfos start with extensionDefPtr == NULL; direct virtual dispatch
// (llvm.cj.get.vtable.func, e.g. inlined Iterator chains at -O2) loads ti->extensionDefPtr
// directly before calling CJ_MCC_UpdateVMT.
void cjw_init_static_generic_tis(void* const* tis, size_t count)
{
    CJW_HEAP_GUARD();
    if (tis == NULL || count == 0) { return; }
    for (size_t i = 0; i < count; ++i) {
        CjwTI* ti = (CjwTI*)tis[i];
        if (ti == NULL || ti->extensionDefPtr != NULL) { continue; }
        int isGeneric = ti->typeArgNum != 0 || ti->kind == K_RAWARRAY || ti->kind == K_VARRAY || ti->kind == K_CPOINTER;
        if (!isGeneric || ti->sourceGeneric == NULL) { continue; }
        const CjwTT* tt = (const CjwTT*)ti->sourceGeneric;
        ti->extensionDefPtr = tt->extensionDefPtr;
    }
}

static CjwExtData* FindOuterExtData(const CjwTI* cur, uint32_t argc, CjwTI** args, const CjwTI* itf)
{
    for (uint32_t t = 0; t < g_extDefTableNum; ++t) {
        CjwExtData** v = g_extDefTables[t].defs;
        for (uint32_t i = 0; i < g_extDefTables[t].count; ++i) {
            CjwExtData* ed = v[i];
            if (ed == NULL || !EdTargetsType(ed, cur)) { continue; }
            if (EdProvides(ed, argc, args, itf)) { return ed; }
        }
    }
    return NULL;
}

static CjwExtData* FindExtData(const CjwTI* ti, const CjwTI* itf)
{
    for (const CjwTI* cur = ti; cur != NULL; cur = IsClassLike(cur->kind) ? cur->super : NULL) {
        uint32_t classChain = 0;
        CjwExtData** v = ExtDataList(cur, &classChain);
        CjwTI** args = NULL;
        uint32_t argc = EdTypeArgs(cur, &args);
        if (v != NULL) {
            for (uint32_t i = 0;; ++i) {
                CjwExtData* ed = v[i];
                if (ed == NULL) { break; }
                if (i >= classChain && !EdTargetsType(ed, cur)) { break; }
                if (EdProvides(ed, argc, args, itf)) { return ed; }
            }
        }
        CjwExtData* outer = FindOuterExtData(cur, argc, args, itf);
        if (outer != NULL) { return outer; }
        if (cur->kind == K_RAWARRAY || cur->kind == K_CPOINTER) { break; }
    }
    return NULL;
}

static int ImplementsInterface(const CjwTI* t, const CjwTI* itf) { return FindExtData(t, itf) != NULL; }

// Port of TypeInfo::TryUpdateExtensionData / UpdateOwnedExtensionData (ObjectModel/MClass.cpp:686-799).
CJW_MINSIZE
static void TryUpdateExtData(const CjwTI* ti, const CjwTI* itf, CjwExtData* ed)
{
    if ((ed->flag & CJW_ED_FT_UPDATED) == CJW_ED_FT_UPDATED || ti == itf) { return; }
    // Inherited entries share their owner's table; update through the owner first (MClass.cpp:697).
    if (!EdTargetsType(ed, ti)) {
        for (const CjwTI* s = IsClassLike(ti->kind) ? ti->super : NULL;
             s != NULL; s = IsClassLike(s->kind) ? s->super : NULL) {
            if (EdTargetsType(ed, s)) {
                TryUpdateExtData(s, itf, ed);
                return;
            }
        }
    }
    uint32_t itfChain = 0;
    CjwExtData** iv = ExtDataList(itf, &itfChain);
    if (iv == NULL || (itf->kind != K_INTERFACE && itfChain == 0)) {
        cjw_unsupported("interface TypeInfo without extension data", CJW_RC_TYPEQUERY);
    }
    const CjwExtData* itfEd = itf->kind == K_INTERFACE ? iv[0] : iv[itfChain - 1];
    if (itfEd == NULL) {
        cjw_unsupported("interface TypeInfo without extension data", CJW_RC_TYPEQUERY);
    }
    uint16_t ftSize = ed->funcTableSize;
    uint16_t itfFtSize = itfEd->funcTableSize;
    if (ftSize > itfFtSize) {
        cjw_unsupported("incompatible interface function table size", CJW_RC_TYPEQUERY);
    }
    if (ftSize < itfFtSize) {
        const CjwExtData* source = itfEd;
        for (const CjwTI* s = IsClassLike(ti->kind) ? ti->super : NULL;
             s != NULL; s = IsClassLike(s->kind) ? s->super : NULL) {
            if (SameType(s, ti) || SameType(s, itf)) { continue; }
            CjwExtData* edOfSuper = FindExtData(s, itf);
            if (edOfSuper == NULL || edOfSuper == ed) { continue; }
            if ((edOfSuper->flag & CJW_ED_FT_UPDATED) != CJW_ED_FT_UPDATED) {
                TryUpdateExtData(s, itf, edOfSuper);
            }
            source = edOfSuper;
            break;
        }
        // Also check direct super-interfaces in ti's ExtensionData list (MClass.cpp:752-769).
        if (source == itfEd) {
            uint32_t classChain = 0;
            CjwExtData** v = ExtDataList(ti, &classChain);
            CjwTI** args = NULL;
            uint32_t argc = EdTypeArgs(ti, &args);
            if (v != NULL) {
                for (uint32_t i = 0; v[i] != NULL; ++i) {
                    CjwExtData* superEd = v[i];
                    if (i >= classChain && !EdTargetsType(superEd, ti)) { break; }
                    if ((superEd->flag & 0x80u) == 0) { continue; } // ExtensionData::IsDirect
                    if (!EdMatchesWhere(superEd, ti)) { continue; }
                    const CjwTI* superTi = EdInterface(superEd, argc, args);
                    if (superTi == NULL || SameType(superTi, ti) || SameType(superTi, itf)) { continue; }
                    CjwExtData* edOfSuper = FindExtData(superTi, itf);
                    if (edOfSuper == NULL || edOfSuper == ed) { continue; }
                    if ((edOfSuper->flag & CJW_ED_FT_UPDATED) != CJW_ED_FT_UPDATED) {
                        TryUpdateExtData(superTi, itf, edOfSuper);
                    }
                    source = edOfSuper;
                    break;
                }
            }
        }
        if (source->funcTableSize < itfFtSize) {
            cjw_unsupported("incomplete super interface function table", CJW_RC_TYPEQUERY);
        }
        int hasOuterTiFast = (ed->flag & 0x1u) != 0;
        size_t tableSlots = hasOuterTiFast ? (size_t)itfFtSize * 2u : (size_t)itfFtSize;
        void** newFt = (void**)calloc(tableSlots ? tableSlots : 1u, sizeof(void*));
        if (newFt == NULL) {
            cjw_unsupported("memory for updated interface function table", CJW_RC_UNSUPPORTED);
        }
        void** oldFt = ed->funcTable;
        if (ftSize > 0) {
            memcpy(newFt, oldFt, (size_t)ftSize * sizeof(void*));
        }
        memcpy(newFt + ftSize, source->funcTable + ftSize, (size_t)(itfFtSize - ftSize) * sizeof(void*));
        if (hasOuterTiFast && ftSize > 0) {
            // OuterTiUnion prefix follows oldFt[0..ftSize); suffix slots stay zeroed by calloc.
            memcpy(newFt + itfFtSize, oldFt + ftSize, (size_t)ftSize * sizeof(void*));
        }
        ed->funcTable = newFt;
        ed->funcTableSize = itfFtSize;
    }
    ed->flag |= CJW_ED_FT_UPDATED;
}

void CJ_MCC_UpdateVMT(void* ti, void* itf, void* extensionData)
{
    CJW_HEAP_GUARD();
    TryUpdateExtData((const CjwTI*)ti, (const CjwTI*)itf, (CjwExtData*)extensionData);
}

CJW_COLD
static _Noreturn void MissingMTable(const CjwTI* t, const CjwTI* i)
{
    uint32_t chain = 0;
    cjw_diag("cangjie wasm32 runtime: CJ_MCC_GetMTable(%s kind=%d typeArgs=%u ownExt=%d, %s kind=%d typeArgs=%u)\n",
        t->name ? t->name : "?", t->kind, t->typeArgNum, ExtDataList(t, &chain) != NULL,
        i->name ? i->name : "?", i->kind, i->typeArgNum);
    uint32_t defs = 0, targeting = 0;
    for (uint32_t tb = 0; tb < g_extDefTableNum; ++tb) {
        for (uint32_t k = 0; k < g_extDefTables[tb].count; ++k) {
            const CjwExtData* d = g_extDefTables[tb].defs[k];
            if (d == NULL) { continue; }
            ++defs;
            if (EdTargetsType(d, t)) {
                ++targeting;
                const CjwTI* di = d->isInterfaceTypeInfo ? (const CjwTI*)d->interface : NULL;
                cjw_diag("  registry def targeting %s: interface %s (computed=%d where=%d)\n",
                    t->name ? t->name : "?", di != NULL && di->name ? di->name : "?",
                    !d->isInterfaceTypeInfo, d->whereCondFn != NULL);
            }
        }
    }
    cjw_diag("  extension registry: %u tables, %u defs, %u targeting the type\n", g_extDefTableNum, defs,
        targeting);
    cjw_unsupported("interface method table lookup: no extension data (CJ_MCC_GetMTable)", CJW_RC_TYPEQUERY);
}

void* CJ_MCC_GetMTable(const void* ti, const void* itf)
{
    CJW_HEAP_GUARD();
    const CjwTI* t = (const CjwTI*)ti;
    if (t->kind == K_TEMP_ENUM && t->super != NULL) { t = t->super; }
    CjwExtData* ed = FindExtData(t, (const CjwTI*)itf);
    if (__builtin_expect(ed == NULL, 0)) { MissingMTable(t, (const CjwTI*)itf); }
    TryUpdateExtData(t, (const CjwTI*)itf, ed);
    return ed->funcTable;
}

// TypeInfo::GetMethodOuterTI, non-generic path: the TypeInfo that defines method `index` of `itf`
// for `ti`. With the codegen fast path (flag bit 0) the concrete outer TypeInfo follows the function
// table (OuterTiUnion array); otherwise walk the supers for the same function pointer, else `ti`.
void* CJ_MCC_GetMethodOuterTI(const void* ti, const void* itf, uint64_t index)
{
    CJW_HEAP_GUARD();
    const CjwTI* t = (const CjwTI*)ti;
    if (ti == itf) { return (void*)ti; }
    if (t->kind == K_TEMP_ENUM && t->super != NULL) { return CJ_MCC_GetMethodOuterTI(t->super, itf, index); }
    CjwExtData* ed = FindExtData(t, (const CjwTI*)itf);
    if (ed == NULL) { cjw_unsupported("interface method outer TypeInfo: no extension data (CJ_MCC_GetMethodOuterTI)", CJW_RC_TYPEQUERY); }
    TryUpdateExtData(t, (const CjwTI*)itf, ed);
    if (index >= ed->funcTableSize) { cjw_unsupported("interface method index out of the function table", CJW_RC_TYPEQUERY); }
    if (ed->flag & 0x1u) { // ExtensionData::GetOuterTi (ObjectModel/ExtensionData.h:80-105)
        const CjwTI* owner = t;
        if (!EdTargetsType(ed, owner)) {
            for (const CjwTI* s = IsClassLike(t->kind) ? t->super : NULL;
                 s != NULL; s = IsClassLike(s->kind) ? s->super : NULL) {
                if (EdTargetsType(ed, s) && EdMatchesWhere(ed, s)) {
                    owner = s;
                    break;
                }
            }
        }
        void* const* outer = (void* const*)(ed->funcTable + ed->funcTableSize);
        if (outer[index] != NULL) {
            if (owner->typeArgNum == 0) { return outer[index]; }
            return ((CjwTI*(*)(const CjwTI*))outer[index])(owner);
        }
    }
    void* fn = ed->funcTable[index];
    for (const CjwTI* s = IsClassLike(t->kind) ? t->super : NULL; s != NULL; s = IsClassLike(s->kind) ? s->super : NULL) {
        CjwExtData* sed = FindExtData(s, (const CjwTI*)itf);
        if (sed != NULL) {
            TryUpdateExtData(s, (const CjwTI*)itf, sed);
            if (index < sed->funcTableSize && sed->funcTable[index] == fn) {
                return CJ_MCC_GetMethodOuterTI(s, itf, index);
            }
        }
    }
    return (void*)ti;
}

// TypeInfo::GetMTableAndOuterTI: outside the native stable-table fast path it is GetMTable followed by
// GetMethodOuterTI.
void* CJ_MCC_GetMTableAndOuterTI(const void* ti, const void* itf, uint64_t index, void** outerTI)
{
    void* funcTable = CJ_MCC_GetMTable(ti, itf);
    *outerTI = CJ_MCC_GetMethodOuterTI(ti, itf, index);
    return funcTable;
}

// Port of IsTupleTypeOf (runtime/src/CompilerCalls.cpp:2296-2361) with plain Wasm memory loads.
static uint8_t IsTupleTypeOfImpl(const void* obj, const CjwTI* typeInfo, const CjwTI* targetTypeInfo)
{
    if (targetTypeInfo->kind != K_TUPLE) { return 0; }
    const CjwTI* ti = typeInfo;
    uint32_t base = 0;
    if (ti == NULL) {
        ti = (const CjwTI*)cjw_obj_ti(obj);
        base = CJW_OBJECT_HEADER_SIZE;
    }
    if (ti == NULL || ti->kind != K_TUPLE) { return 0; }
    if (SameType(ti, targetTypeInfo)) { return 1; }
    uint16_t fieldNum = ti->fieldsNum;
    if (fieldNum != targetTypeInfo->fieldsNum) { return 0; }
    if (fieldNum > 0 && (ti->fields == NULL || targetTypeInfo->fields == NULL || ti->offsets == NULL)) {
        return 0;
    }
    for (uint16_t idx = 0; idx < fieldNum; ++idx) {
        const CjwTI* fieldTypeInfo = ti->fields[idx];
        const CjwTI* fieldTargetTI = targetTypeInfo->fields[idx];
        if (fieldTypeInfo == NULL || fieldTargetTI == NULL) { return 0; }
        uint32_t offset = ti->offsets[idx] + base;
        if (fieldTargetTI->kind < 0) {
            if (!IsClassLike(fieldTypeInfo->kind) && fieldTypeInfo->kind != K_TEMP_ENUM &&
                fieldTypeInfo->kind != K_INTERFACE && fieldTypeInfo->kind != K_FUNC) {
                return 0;
            }
            void* curObj = *(void* const*)((const uint8_t*)obj + offset);
            if (curObj == NULL) { return 0; }
            const CjwTI* curti = (const CjwTI*)cjw_obj_ti(curObj);
            if (!CJ_MCC_IsSubType(curti, fieldTargetTI)) { return 0; }
        } else if (fieldTargetTI->kind == K_TUPLE) {
            if (fieldTypeInfo->kind != K_TUPLE) { return 0; }
            const void* curObj = (const uint8_t*)obj + offset;
            if (!IsTupleTypeOfImpl(curObj, fieldTypeInfo, fieldTargetTI)) { return 0; }
        } else if (!CJ_MCC_IsSubType(fieldTypeInfo, fieldTargetTI)) {
            return 0;
        }
    }
    return 1;
}

uint8_t CJ_MCC_IsTupleTypeOf(const void* obj, const void* typeInfo, const void* targetTypeInfo)
{
    CJW_HEAP_GUARD();
    if (obj == NULL || targetTypeInfo == NULL) { return 0; }
    return IsTupleTypeOfImpl(obj, (const CjwTI*)typeInfo, (const CjwTI*)targetTypeInfo);
}

// ---------------------------------------------------------------------------
void CJ_MRT_Sleep(int64_t ns)
{
    if (ns <= 0) { return; }
#ifdef CJW_WASIP3
    (void)cjw_wasip3_sleep_ns((uint64_t)ns); // clock_nanosleep would block every sibling
#else
    struct timespec ts = { .tv_sec = ns / 1000000000LL, .tv_nsec = ns % 1000000000LL };
    unsigned depth = cjw_park_activity();
    while (clock_nanosleep(CLOCK_MONOTONIC, 0, &ts, &ts) == EINTR) {}
    cjw_restore_activity(depth);
#endif
}

// ---------------------------------------------------------------------------
// Reference processing / finalization: the collector clears WeakRefs and drains finalizers directly;
// there is no background reference thread.
void CJ_MCC_SetReferenceMethods(void* a, void* b, void* c) { (void)a; (void)b; (void)c; }
void CJ_MCC_RegisterImplicitExceptionRaisers(void* raisers) { (void)raisers; }
// An exception from ~init() reaches the caller, as in the native runtime.
void CJ_MCC_ReferenceInvokeFinalize(void* obj) { cjw_finalizer_invoke(obj); }
uint8_t CJ_MCC_ReferenceRuntimeRunning(void) { return 0; }
void* CJ_MCC_ReferenceWaitPending(void) { cjw_unsupported("waiting for reference processing (no collector thread)", CJW_RC_THREADS); }
int64_t CJ_MCC_ReferenceNanoTime(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) { return 0; }
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

// ---------------------------------------------------------------------------
// std.runtime GC, memory, thread, and profiling queries (CompilerCalls.h:59-76, CommonAlias.h:46-58).
#ifndef CJW_SELFHOST_HEAP
void CJ_MCC_InvokeGC(bool heavy)
{
    (void)heavy;
    (void)cjw_gc_collect();
}

void CJ_MCC_InvokeGCImpl(bool sync)
{
    (void)sync;
    (void)cjw_gc_collect();
}
#endif

#ifndef CJW_SELFHOST_HEAP
size_t CJ_MCC_GetGCCount(void)
{
    CjwGcStats stats;
    cjw_gc_get_stats(&stats);
    return (size_t)stats.collections;
}
#endif

uint64_t CJ_MCC_GetGCTimeUs(void)
{
    CjwGcStats stats;
    cjw_gc_get_stats(&stats);
    return stats.gcTimeUs;
}

size_t CJ_MCC_GetGCFreedSize(void)
{
    CjwGcStats stats;
    cjw_gc_get_stats(&stats);
    return stats.freedBytesTotal;
}

#ifndef CJW_SELFHOST_HEAP
void CJ_MCC_SetGCThreshold(uint64_t threshold)
{
    // Native CangjieRuntime::SetGCThreshold accepts kilobytes and ignores 0 (CangjieRuntime.h:43-50).
    if (threshold == 0) { return; }
    size_t bytes = threshold > (uint64_t)(SIZE_MAX / 1024u) ? SIZE_MAX : (size_t)(threshold * 1024u);
    cjw_gc_set_auto_threshold(bytes);
}
#endif

size_t CJ_MCC_GetMaxHeapSize(void)
{
    // Maximum wasm32 linear memory size representable in 32-bit size_t (65535 * 64 KiB pages).
    return (size_t)65535u * 65536u;
}

#ifndef CJW_SELFHOST_HEAP
size_t CJ_MCC_GetAllocatedHeapSize(void)
{
    CjwGcStats stats;
    cjw_gc_get_stats(&stats);
    return stats.liveBytes;
}

ssize_t CJ_MCC_GetRealHeapSize(void)
{
    CjwGcStats stats;
    cjw_gc_get_stats(&stats);
    return (ssize_t)stats.heapBytes;
}
#endif

#ifndef CJW_SELFHOST_HEAP
bool CJ_MCC_IsGCRunning(void) { return cjw_gc_in_progress() != 0; }
#endif

size_t CJ_MCC_GetCJThreadNumber(void)
{
    size_t total = 1;
    cjw_thread_counts(&total, NULL);
    return total;
}

size_t CJ_MCC_GetBlockingCJThreadNumber(void)
{
    size_t blocked = 0;
    cjw_thread_counts(NULL, &blocked);
    return blocked;
}

size_t CJ_MCC_GetNativeThreadNumber(void)
{
    size_t total = 1;
    cjw_thread_counts(&total, NULL);
    return total;
}

bool CJ_MCC_DumpCJHeapData(int32_t fd) { (void)fd; return false; }
bool CJ_MCC_StartCpuProfiling(void) { return false; }
bool CJ_MCC_StopCpuProfiling(int32_t fd) { (void)fd; return false; }

// ---------------------------------------------------------------------------
// Stack traces: no unwinder/stackmaps on wasm32 yet. Exceptions carry no trace.
// The trace is an empty array of the requested array TypeInfo (never NULL).
void* CJ_MCC_FillInStackTrace(void* arrayTypeInfo, void* exception)
{
    (void)exception;
    if (arrayTypeInfo == NULL) { cjw_unsupported("stack traces without an array TypeInfo", CJW_RC_UNSUPPORTED); }
    return CJ_MCC_NewArray8(arrayTypeInfo, 0, 0);
}
void CJ_MCC_DecodeStackTrace(void* out, int64_t pc, int64_t fa, int64_t id, void* ti)
{
    (void)out; (void)pc; (void)fa; (void)id; (void)ti;
    cjw_unsupported("decoding stack traces", CJW_RC_UNSUPPORTED);
}

// ---------------------------------------------------------------------------
// compiler-rt builtin: wasi-sysroot ships no libclang_rt.builtins, and the wasm
// backend lowers 128-bit multiplication (overflow checks) to __multi3.
typedef struct { uint64_t lo; uint64_t hi; } CjwU128;
CjwU128 __multi3_impl(uint64_t alo, uint64_t ahi, uint64_t blo, uint64_t bhi) __asm__("__multi3");
CjwU128 __multi3_impl(uint64_t alo, uint64_t ahi, uint64_t blo, uint64_t bhi)
{
    uint64_t a0 = alo & 0xffffffffu, a1 = alo >> 32, b0 = blo & 0xffffffffu, b1 = blo >> 32;
    uint64_t p00 = a0 * b0, p01 = a0 * b1, p10 = a1 * b0, p11 = a1 * b1;
    uint64_t mid = (p00 >> 32) + (p01 & 0xffffffffu) + (p10 & 0xffffffffu);
    CjwU128 r;
    r.lo = (mid << 32) | (p00 & 0xffffffffu);
    r.hi = p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32) + alo * bhi + ahi * blo;
    return r;
}

// wasi-libc's clock_nanosleep multiplies its timespec with overflow checks.
__attribute__((weak)) __int128 cjw_muloti4(__int128 a, __int128 b, int* overflow) __asm__("__muloti4");
__attribute__((weak)) __int128 cjw_muloti4(__int128 a, __int128 b, int* overflow)
{
    unsigned __int128 ua = a < 0 ? -(unsigned __int128)a : (unsigned __int128)a;
    unsigned __int128 ub = b < 0 ? -(unsigned __int128)b : (unsigned __int128)b;
    uint64_t ah = (uint64_t)(ua >> 64), al = (uint64_t)ua;
    uint64_t bh = (uint64_t)(ub >> 64), bl = (uint64_t)ub;
    // At most one of these products is non-zero unless the result overflows anyway.
    unsigned __int128 cross = (unsigned __int128)ah * bl + (unsigned __int128)bh * al;
    unsigned __int128 low = (unsigned __int128)al * bl;
    unsigned __int128 magnitude = low + (cross << 64);
    unsigned __int128 limit = ((unsigned __int128)1 << 127) - ((a < 0) == (b < 0));
    *overflow = (ah != 0 && bh != 0) || (cross >> 64) != 0 || magnitude < low || magnitude > limit;
    return (__int128)((unsigned __int128)a * (unsigned __int128)b);
}

// IEEE-754 binary16 <-> binary32 (Float16), compiler-rt __extendhfsf2/__truncsfhf2 ABI:
// the half value travels in the low 16 bits of an i32.
float cjw_extendhfsf2(uint32_t h) __asm__("__extendhfsf2");
float cjw_extendhfsf2(uint32_t h)
{
    uint32_t sign = (h & 0x8000u) << 16, exp = (h >> 10) & 0x1fu, mant = h & 0x3ffu, bits;
    if (exp == 0) {
        if (mant == 0) { bits = sign; }
        else { // subnormal half -> normal float
            int e = -1;
            do { ++e; mant <<= 1; } while ((mant & 0x400u) == 0);
            bits = sign | ((uint32_t)(127 - 15 - e) << 23) | ((mant & 0x3ffu) << 13);
        }
    } else if (exp == 0x1fu) {
        bits = sign | 0x7f800000u | (mant << 13);
    } else {
        bits = sign | ((exp + 127 - 15) << 23) | (mant << 13);
    }
    float f;
    memcpy(&f, &bits, sizeof f);
    return f;
}
uint32_t cjw_truncsfhf2(float f) __asm__("__truncsfhf2");
uint32_t cjw_truncsfhf2(float f)
{
    uint32_t x;
    memcpy(&x, &f, sizeof x);
    uint32_t sign = (x >> 16) & 0x8000u, absx = x & 0x7fffffffu;
    if (absx >= 0x7f800000u) { // Inf or NaN (keep NaN quiet and non-zero)
        return sign | 0x7c00u | (absx > 0x7f800000u ? (0x200u | ((absx >> 13) & 0x3ffu)) : 0u);
    }
    if (absx >= 0x477ff000u) { return sign | 0x7c00u; } // rounds to >= 65520 -> Inf
    if (absx < 0x38800000u) { // result is subnormal or zero
        if (absx < 0x33000000u) { return sign; }
        uint32_t m = (absx & 0x7fffffu) | 0x800000u;
        uint32_t shift = 126u - (absx >> 23); // 14..24
        uint32_t half = m >> shift, rem = m & ((1u << shift) - 1u), mid = 1u << (shift - 1u);
        if (rem > mid || (rem == mid && (half & 1u))) { ++half; }
        return sign | half;
    }
    uint32_t half = ((absx >> 13) - ((127u - 15u) << 10));
    uint32_t rem = absx & 0x1fffu;
    if (rem > 0x1000u || (rem == 0x1000u && (half & 1u))) { ++half; }
    return sign | half;
}

// ---------------------------------------------------------------------------
// Static reference slots are traced while mutators are parked.
void CJ_MCC_WriteStaticRef(void* ref, void** field) { *field = ref; }
void* CJ_MCC_ReadStaticRef(void** field) { return *field; }

// The Wasm engine bounds the native stack. Poll on compiler stack checks.
void CJ_MCC_CheckThreadLocalDataOffset(void) {}
void CJ_MCC_StackCheck(void) { cjw_safepoint(); }

// ---------------------------------------------------------------------------
// Package initialization. Results mirror the native
// PackageInitResult: Execute=0, Ready=1, Failed=2, Reentrant=3.
// Slots live in a small inline table plus non-moving slab pages (ownerToken and
// &slot->state remain address-stable across nested initializers and waiting
// workers), intrusively chained into a 64-bucket hash table for O(1) lookup.
enum { CJW_ST_RUNNING = 1, CJW_ST_DONE = 2, CJW_ST_FAILED = 3 };
typedef struct CjwInitSlot {
    const void* pkg;
    const void* unit;
    uint32_t phase;
    _Atomic uint32_t state;
    CjwExecContext* owner;
    struct CjwInitSlot* hashNext;
} CjwInitSlot;
enum { CJW_INLINE_INIT_SLOTS = 8u, CJW_INIT_SLAB_SLOTS = 64u, CJW_INIT_BUCKETS = 64u };
typedef struct CjwInitSlab {
    struct CjwInitSlab* next;
    CjwInitSlot slots[CJW_INIT_SLAB_SLOTS];
} CjwInitSlab;
static CjwInitSlot g_inlineInitSlots[CJW_INLINE_INIT_SLOTS];
static CjwInitSlab* g_initSlabs = NULL;
static uint32_t g_initSlabUsed = CJW_INIT_SLAB_SLOTS;
static uint32_t g_initSlotCount = 0;
static CjwInitSlot* g_initBuckets[CJW_INIT_BUCKETS];

__attribute__((noinline))
static CjwInitSlot* AllocInitSlabSlot(void)
{
    if (g_initSlabUsed == CJW_INIT_SLAB_SLOTS) {
        CjwInitSlab* slab = (CjwInitSlab*)calloc(1, sizeof(*slab));
        if (slab == NULL) { cjw_unsupported("memory for package init slots", CJW_RC_PKGINIT); }
        slab->next = g_initSlabs;
        g_initSlabs = slab;
        g_initSlabUsed = 0;
    }
    return &g_initSlabs->slots[g_initSlabUsed++];
}

static CjwInitSlot* FindInitSlot(const void* pkg, const void* unit, uint32_t phase, int create)
{
    uint32_t h = ((uint32_t)(uintptr_t)pkg * 2654435761u) ^ ((uint32_t)(uintptr_t)unit * 2246822519u) ^ phase;
    uint32_t b = (h ^ (h >> 16)) & (CJW_INIT_BUCKETS - 1u);
    for (CjwInitSlot* s = g_initBuckets[b]; s != NULL; s = s->hashNext) {
        if (s->pkg == pkg && s->unit == unit && s->phase == phase) { return s; }
    }
    if (!create) { return NULL; }
    CjwInitSlot* s = g_initSlotCount < CJW_INLINE_INIT_SLOTS
                   ? &g_inlineInitSlots[g_initSlotCount]
                   : AllocInitSlabSlot();
    ++g_initSlotCount;
    s->pkg = pkg;
    s->unit = unit;
    s->phase = phase;
    s->state = 0;
    s->owner = NULL;
    s->hashNext = g_initBuckets[b];
    g_initBuckets[b] = s;
    return s;
}

uint32_t CJ_MCC_PackageInitBegin(const void* pkg, const void* unit, uint32_t phase, void** ownerToken)
{
    *ownerToken = NULL;
    CjwExecContext* ctx = cjw_context();
    CjwInitSlot* slot;
    {
        CJW_HEAP_GUARD();
        slot = FindInitSlot(pkg, unit, phase, 1);
        switch (atomic_load(&slot->state)) {
            case CJW_ST_DONE: return CJW_PI_READY;
            case CJW_ST_FAILED: return CJW_PI_FAILED;
            case CJW_ST_RUNNING: break;
            default:
                slot->owner = ctx;
                atomic_store(&slot->state, CJW_ST_RUNNING);
                *ownerToken = slot;
                return CJW_PI_EXECUTE;
        }
#ifdef __wasm_atomics__
        for (CjwExecContext* c = slot->owner; c; c = c->waitingForInit ? c->waitingForInit->owner : NULL) {
            if (c == ctx) { return CJW_PI_REENTRANT; }
        }
        ctx->waitingForInit = slot;
#else
        return CJW_PI_REENTRANT;
#endif
    }
    while (atomic_load(&slot->state) == CJW_ST_RUNNING) {
        cjw_wait_word(&slot->state, CJW_ST_RUNNING, -1);
    }
    CJW_HEAP_GUARD();
    ctx->waitingForInit = NULL;
    return atomic_load(&slot->state) == CJW_ST_DONE ? CJW_PI_READY : CJW_PI_FAILED;
}

static void FinishPackageInit(CjwInitSlot* slot, uint32_t state)
{
    CJW_HEAP_GUARD();
    slot->owner = NULL;
    atomic_store(&slot->state, state);
    cjw_notify_word(&slot->state, INT32_MAX);
}
void CJ_MCC_PackageInitComplete(void* token) { FinishPackageInit(token, CJW_ST_DONE); }
void CJ_MCC_PackageInitFail(void* token, uint32_t code) { (void)code; FinishPackageInit(token, CJW_ST_FAILED); }
CJW_COLD
_Noreturn void CJ_MCC_PackageInitAbort(const void* pkg, const void* unit, uint32_t phase, uint32_t result)
{
    (void)pkg; (void)unit;
    cjw_diag("cangjie wasm32 runtime: package initialization aborted (phase %u, result %u)\n", phase, result);
    exit(CJW_RC_PKGINIT);
}

// ---------------------------------------------------------------------------
// Exceptions (wasm exception handling, M1). Every Cangjie exception is thrown with the one wasm tag
// at index 0 (`__cpp_exception`). Pre-LLVM 22 backends emitted it weakly in each throwing object;
// LLVM 22+ moved the canonical definition to libunwind (`libunwind/src/Unwind-wasm.c:72-85`), which
// freestanding Cangjie wasm modules do not link. Define it weak+hidden here so standalone links
// resolve without exporting it in reactor (`--export-dynamic`) mode, while still yielding to a
// strong `.globl __cpp_exception` if libunwind is linked. Cangjie handlers are catch_all funclets
// (llvm WebAssemblyCJLowerLandingPads), so the payload is never read back from the wasm exception.
// The active context roots it throughout unwinding.
void* cjw_inflight_exception(void) { return cjw_context()->inFlightException; }

#if defined(__wasm__) && (!defined(__clang_major__) || __clang_major__ >= 22)
__asm__(".weak __cpp_exception\n"
        ".hidden __cpp_exception\n"
#if defined(__wasm64__)
        ".tagtype __cpp_exception i64\n"
#else
        ".tagtype __cpp_exception i32\n"
#endif
        "__cpp_exception:\n");
#endif

_Noreturn void CJ_MCC_ThrowException(void* exception)
{
    cjw_context()->inFlightException = exception;
    __builtin_wasm_throw(0, exception);
    __builtin_unreachable();
}
// `resume` of a cleanup landingpad: propagate the exception that is still in flight.
_Noreturn void CJ_MCC_WasmRethrow(void)
{
    __builtin_wasm_throw(0, cjw_context()->inFlightException);
    __builtin_unreachable();
}
// landingpad body: wrapper -> exception object (CJ_MCC_PostThrowException).
void* CJ_MCC_GetExceptionWrapper(void) { return &cjw_context()->inFlightException; }
void* CJ_MCC_PostThrowException(void* wrapper) { return *(void**)wrapper; }
void* CJ_MCC_BeginCatch(void* wrapper) { return CJ_MCC_PostThrowException(wrapper); }
void CJ_MCC_EndCatch(void) { cjw_context()->inFlightException = NULL; }

// ---------------------------------------------------------------------------
// Process entry. wasi-libc crt1-command.o: _start -> __main_argc_argv(argc, argv).
// cjcj emits `void main(i32, i8**)` which calls CJ_MRT_CjRuntimeInit,
// CJ_MRT_SetCommandLineArgs and CJ_MRT_CjRuntimeStart(cj_entry$).
static int g_argc = 0;
static const char** g_argv = NULL;

void CJ_MRT_SetCommandLineArgs(int argc, const char** argv) { g_argc = argc; g_argv = argv; }
int cjw_argc(void) { return g_argc; }
const char** cjw_argv(void) { return g_argv; }
// std.core getCommandLineArgs / std.process: the NULL-terminated argv wasi-libc built from args_get.
const char** CJ_MRT_GetCommandLineArgs(void) { return g_argv; }


void CJ_MRT_CjRuntimeStart(int (*entry)(void))
{
    cjw_initialize_image(0);
    int rc = entry();
    // wasi-libc exit() invokes weak __stdio_exit(), flushing all open FILE* streams
    // whenever stdio is linked without pulling stdio/preopens into pure modules.
#ifdef CJW_WASIP3
    fflush(stdout);
    fflush(stderr);
    if (cjw_wasip3_finish_main(rc)) { return; }
#endif
    exit(rc);
}

extern void cjw_cangjie_main(int argc, char** argv) __asm__("main")
#ifdef CJW_WASIP3
    __attribute__((weak)) // a reactor has no main, but --export-dynamic keeps cjw_wasip3_run
#endif
    ;
int __main_argc_argv(int argc, char** argv)
{
#ifdef CJW_WASIP3
    if (!cjw_cangjie_main) { cjw_unsupported("running a library without main", CJW_RC_UNSUPPORTED); }
#endif
    cjw_cangjie_main(argc, argv);
    return 0;
}

// compiler-rt's __truncdfhf2 (Float64 -> Float16, round to nearest even). LLVM lowers the Float16
// conversions of std.core to this libcall on wasm32, and neither wasi-libc nor the SDK link line provides
// compiler-rt builtins. The extension registry keeps the Float16 conformance tables live, which made the
// reference reachable. Returns the binary16 bits, as the uint16_t compiler-rt ABI does.
uint16_t __truncdfhf2(double a)
{
    uint64_t b;
    memcpy(&b, &a, sizeof(b));
    const uint16_t sign = (uint16_t)((b >> 48) & 0x8000u);
    const int32_t exp = (int32_t)((b >> 52) & 0x7FF);
    uint64_t mant = b & 0xFFFFFFFFFFFFFull;
    if (exp == 0x7FF) { // infinity, or NaN kept quiet with its top payload bits
        return mant != 0 ? (uint16_t)(sign | 0x7E00u | (uint16_t)((mant >> 42) & 0x1FFu)) : (uint16_t)(sign | 0x7C00u);
    }
    const int32_t e = exp - 1023 + 15;
    if (e >= 0x1F) { return (uint16_t)(sign | 0x7C00u); }
    uint64_t half;
    uint64_t rem;
    uint64_t mid;
    if (e <= 0) { // binary16 subnormal (or zero): value = mant' * 2^(e - 43) in units of 2^-24
        if (e < -10) { return sign; }
        mant |= 1ull << 52;
        const int shift = 43 - e;
        half = mant >> shift;
        rem = mant & ((1ull << shift) - 1);
        mid = 1ull << (shift - 1);
    } else {
        half = ((uint64_t)e << 10) | (mant >> 42);
        rem = mant & ((1ull << 42) - 1);
        mid = 1ull << 41;
    }
    if (rem > mid || (rem == mid && (half & 1u))) { ++half; } // a carry into the exponent is still exact
    return (uint16_t)(sign | (uint16_t)half);
}
