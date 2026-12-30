// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include <new>

#include "Heap/z/zAccess.hpp"
#include "Heap/z/zRootsIterator.hpp"
#include "ObjectModel/MClass.h"

#include <iterator>
#include <unordered_set>
#include <utility>
#include <vector>

#include "Base/Globals.h"
#include "Base/Macros.h"
#include "Common/TypeDef.h"
#include "ExceptionManager.inline.h"
#include "Interpreter/Options.h"
#include "LoaderManager.h"
#include "Loader/CjFileLoader/CjFileLoader.h"
#include "Loader/ElfUnloadQuiescence.h"
#include "MClass.inline.h" // module internal header
#include "Mutator/Mutator.h"
#include "ObjectManager.inline.h"
#include "ObjectModel/ExtensionData.h"
#include "RuntimeConfig.h"
#include "TypeInfoManager.h"
#include "Utils/CycleQueue.h" // Common header
#include "Utils/Demangler.h"
#include "Flags.h"

#include <type_traits>

#ifdef INTERPRETER_ENABLED
#include "Interpreter/RuntimeTypes.h"
#if defined(MRT_HAS_TYPEINFO_LOOKUP_CACHE)
#include <pthread.h>
#include <cstdlib>
#endif
#endif

#ifdef CJCJ_SELFHOST_LOADER
extern "C" {
uint32_t _CN9rt_loader14extGenericArgsHmm(uint64_t typeInfo, uint64_t outArgs);
uint32_t _CN9rt_loader18extSameRootPackageHmm(uint64_t lhsName, uint64_t rhsName);
uint64_t _CN9rt_loader11tiNameBuildHmjmm(uint64_t typeTemplate, uint32_t argSize, uint64_t args, uint64_t out);
}
#endif

namespace MapleRuntime {
#ifdef CJCJ_SELFHOST_LOADER
extern "C" U32 _CN9rt_loader23loaderTypeInfoIsSubTypeHmm(U64, U64);
extern "C" U64 _CN9rt_loader23loaderTypeInfoGetMTableHmm(U64, U64);
extern "C" U64 _CN9rt_loader30loaderTypeInfoGetMethodOuterTIHmmm(U64, U64, U64);
extern "C" U64 _CN9rt_loader33loaderTypeInfoGetMTableAndOuterTIHmmmm(U64, U64, U64, U64);
// `rt_loader/src/extension_meta.cj` uses these kinds and offsets by value.
static_assert(static_cast<U8>(TypeKind::TYPE_KIND_BOOL) == 2 && static_cast<U8>(TypeKind::TYPE_KIND_CPOINTER) == 18 &&
    static_cast<U8>(TypeKind::TYPE_KIND_CFUNC) == 19 && static_cast<U8>(TypeKind::TYPE_KIND_VARRAY) == 20 &&
    static_cast<U8>(TypeKind::TYPE_KIND_RAWARRAY) == 130, "TypeKind values");
static_assert(MODIFIER_ENUM_KIND0 == 0x2000 && MODIFIER_ENUM_KIND1 == 0x4000 && MODIFIER_ENUM_KIND2 == 0x8000, "enum kind modifiers");
static_assert(sizeof(TypeInfo) == 96 && sizeof(EnumCtorInfo) == 16, "TypeInfo and EnumCtorInfo sizes");
struct RtLoaderLayoutCheck {
    static_assert(offsetof(TypeTemplate, name) == 0 && offsetof(TypeTemplate, type) == 8, "TypeTemplate offsets");
    static_assert(offsetof(EnumInfo, enumDebugInfo) == 0 && offsetof(EnumDebugInfo, enumCtorInfos) == 0 &&
        offsetof(EnumDebugInfo, modifier) == 8 && offsetof(EnumDebugInfo, enumCtorInfoCnt) == 12, "EnumInfo offsets");
    static_assert(offsetof(EnumCtorInfo, typeInfo) == 8, "EnumCtorInfo::typeInfo offset");
};

namespace {
// Arguments the extensions of `type` are resolved with.
U16 ExtensionTypeArgs(TypeInfo* type, TypeInfo**& typeArgs)
{
    return static_cast<U16>(_CN9rt_loader14extGenericArgsHmm(
        reinterpret_cast<uint64_t>(type), reinterpret_cast<uint64_t>(&typeArgs)));
}
} // namespace
#endif
#if defined(MRT_STABLE_HIT_TEST_HOOK)
// Test-only rendezvous.  The production build does not compile this hook;
// the harness supplies the weak symbol from its executable when validating
// the guard-held writer interleave.
extern "C" __attribute__((weak)) void MRT_TestStableHitPause(U32 api);
extern "C" __attribute__((weak)) void MRT_TestStableMutationAttempt();
static inline void StableHitTestPause(U32 api)
{
    if (MRT_TestStableHitPause != nullptr) {
        MRT_TestStableHitPause(api);
    }
}
static inline void StableMutationTestObserve()
{
    if (MRT_TestStableMutationAttempt != nullptr) {
        MRT_TestStableMutationAttempt();
    }
}
#endif

#ifdef __arm__
const size_t TYPEINFO_PTR_SIZE = sizeof(TypeInfo*) + 4;
#else
const size_t TYPEINFO_PTR_SIZE = sizeof(TypeInfo*);
#endif

typedef void *(*GenericiFn)(U32 size, TypeInfo* args[]);

#ifdef CJCJ_SELFHOST_LOADER
thread_local U32 g_genericCallbackDepth = 0;
#endif

TypeInfo* ExtensionData::GetInterfaceTypeInfo(U32 argsNum, TypeInfo** args) const
{
    if (isInterfaceTypeInfo) {
        return interfaceTypeInfo;
    }
    void* iFn = reinterpret_cast<void*>(interfaceFn);
    TypeInfo* itf = reinterpret_cast<TypeInfo*>(TypeTemplate::ExecuteGenericFunc(iFn, argsNum, args));
    return itf;
}

CString TypeTemplate::GetTypeInfoName(U32 argSize, TypeInfo *args[])
{
#ifdef CJCJ_SELFHOST_LOADER
    const auto tt = reinterpret_cast<uint64_t>(this);
    const auto argv = reinterpret_cast<uint64_t>(args);
    CString typeInfoName(_CN9rt_loader11tiNameBuildHmjmm(tt, argSize, argv, 0), ' ');
    (void)_CN9rt_loader11tiNameBuildHmjmm(tt, argSize, argv, reinterpret_cast<uint64_t>(typeInfoName.Str()));
    return typeInfoName;
#else
    U32 startIter;
    CString argsName;
    CString suffix;
    if (IsCFunc()) {
        startIter = 1U;
        argsName.Append("(");
        suffix.Append(CString(")->") + args[0]->GetName());
    } else {
        startIter = 0U;
        argsName.Append(CString(GetName()) + "<");
        suffix.Append(">");
    }

    if (IsVArray()) {
        TypeInfo* componentTi = args[0];
        argsName.Append(componentTi->GetName());
        argsName.Append(",");
        argsName.Append(CString(argSize));
    } else {
        for (U32 idx = startIter; idx < argSize; ++idx) {
            const char* argName = args[idx]->GetName();
            argsName.Append(argName);
            if (idx < (argSize - 1U)) {
                argsName.Append(",");
            }
        }
    }
    argsName.Append(suffix);
    return argsName;
#endif
}

void* TypeTemplate::ExecuteGenericFunc(void* genericFunc, U32 argSize, TypeInfo* args[])
{
#ifdef CJCJ_SELFHOST_LOADER
    ++g_genericCallbackDepth;
    void* result = ((GenericiFn)genericFunc)(argSize, args);
    --g_genericCallbackDepth;
    return result;
#else
    return ((GenericiFn)genericFunc)(argSize, args);
#endif
}

#ifndef CJCJ_SELFHOST_LOADER
ReflectInfo* TypeInfo::GetReflectInfo() const
{
    return reflectInfo;
}

U8 TypeInfo::GetReflectionVersion() const
{
    if (!ReflectIsEnable()) {
        return 0;
    }
    if (IsEnum() || IsTempEnum()) {
        EnumInfo* enumInfo = GetEnumInfo();
        if (enumInfo != nullptr) {
            return enumInfo->GetReflectVersion();
        }
    } else {
        ReflectInfo* reflectInfo = GetReflectInfo();
        if (reflectInfo != nullptr) {
            return reflectInfo->GetReflectVersion();
        }
    }
    return 0;
}
#endif

TypeInfo* TypeTemplate::GetFieldType(U16 fieldIdx, U32 argSize, TypeInfo* args[])
{
    GenericFunc genericFunc = GetFieldGenericFunc(fieldIdx);
    void* ret = ExecuteGenericFunc(reinterpret_cast<void*>(genericFunc), argSize, args);
    TypeInfo* fieldType = reinterpret_cast<TypeInfo*>(ret);
    return fieldType;
}

TypeInfo* TypeTemplate::GetSuperTypeInfo(U32 argSize, TypeInfo* args[])
{
    GenericFunc genericFunc = GetSuperGenericFunc();
    if (genericFunc == 0) {
        return nullptr;
    }
    void* ret = ExecuteGenericFunc(reinterpret_cast<void*>(genericFunc), argSize, args);
    TypeInfo* super = reinterpret_cast<TypeInfo*>(ret);
    return super;
}

#ifndef CJCJ_SELFHOST_LOADER
void TypeInfo::SetFlagHasRefField() { this->flag |= FLAG_HAS_REF_FIELD; }
#endif

void TypeInfo::SetGCTib(GCTib gctib)
{
    if (gctib.IsGCTibWord()) {
        this->gctib.tag = gctib.tag;
    } else {
        this->gctib.gctib = gctib.gctib;
    }
}

void TypeInfo::SetMTableDesc(MTableDesc* desc)
{
    // Publish the desc first so a reader that observes the cleared uninit bit
    // also observes a real MTableDesc (release/acquire with validInheritNum).
    __atomic_store_n(&this->mTableDesc, desc, __ATOMIC_RELEASE);
    U16 inherit = __atomic_load_n(&validInheritNum, __ATOMIC_RELAXED);
    inherit = static_cast<U16>(inherit & ((1U << 15) - 1));
    __atomic_store_n(&validInheritNum, inherit, __ATOMIC_RELEASE);
}

#ifndef CJCJ_SELFHOST_LOADER
void TypeInfo::SetEnumDebugInfo(EnumDebugInfo* enumDebugInfo)
{
    this->enumDebugInfo = enumDebugInfo;
}
#endif

ATTR_NO_INLINE U32 TypeInfo::InitializeUUIDInReadScope()
{
    // Keep first-use registration, its recursive lock and diagnostics out of
    // already-registered metadata lookups. The enclosing ReadScope and the
    // under-lock recheck are the same as in GetUUIDInReadScope's inline body.
    // A same-key static alias seen by the creator of its own key stays
    // unpublished until INITED; the creator resolves the canonical UUID.
    U32 id = TypeInfoManager::GetTypeInfoManager().ResolveTypeInfoUUID(this);
    CHECK(id != 0);
    return id;
}

void TypeInfo::TryInitMTable()
{
    ElfUnloadQuiescence::ReadScope reader;
    if (!IsInitialUUID() && !IsMTableDescUnInitialized()) {
        return;
    }
    // Resolve before locking: this can wait for another key's creator.
    const U32 id = GetUUIDInReadScope();
    std::lock_guard<std::recursive_mutex> lock(TypeInfoManager::GetTypeInfoManager().tiMutex);
    if (!IsInitialUUID()) {
        TryInitMTableNoLock(id);
    }
}

MTableDesc::StableReaderStripe MTableDesc::stableReaderStripes[MTableDesc::STABLE_READER_STRIPES];
#if defined(MRT_HAS_FUSED_LOOKUP_CACHE)
std::atomic<U64> MTableDesc::stableGeneration { 1 };

namespace {
// Process-wide direct-mapped cache of GetMTableAndOuterTI stable hits, keyed by
// (receiver TypeInfo, interface TypeInfo, method index). An entry is written
// only with values just read from a published stable snapshot, tagged with the
// stable generation sampled before that snapshot was loaded, and is used only
// while the generation is unchanged. It holds no reference into the snapshot,
// the map entry or its cached-TypeInfo array: the values are the same func
// table and outer TypeInfo pointers the stable hit itself returns. Probes run
// inside the caller's ElfUnloadQuiescence::ReadScope like every other read.
// No thread-local storage: one shared static array, seqlock per entry.
struct alignas(64) FusedLookupEntry {
    std::atomic<U64> seq { 0 };
    std::atomic<U64> generation { 0 };
    std::atomic<TypeInfo*> receiver { nullptr };
    std::atomic<TypeInfo*> itf { nullptr };
    std::atomic<U64> index { 0 };
    std::atomic<FuncPtr*> funcTable { nullptr };
    std::atomic<TypeInfo*> outer { nullptr };
};
constexpr U32 FUSED_LOOKUP_CACHE_BITS = 8;
FusedLookupEntry g_fusedLookupCache[size_t { 1 } << FUSED_LOOKUP_CACHE_BITS];

inline FusedLookupEntry& FusedLookupSlot(const TypeInfo* receiver, const TypeInfo* itf, U64 index)
{
    U64 key = static_cast<U64>(reinterpret_cast<uintptr_t>(receiver)) >> 3;
    key ^= (static_cast<U64>(reinterpret_cast<uintptr_t>(itf)) >> 3) * 0xC2B2AE3D27D4EB4FULL;
    key ^= index * 0x165667B19E3779F9ULL;
    return g_fusedLookupCache[(key * 0x9E3779B97F4A7C15ULL) >> (64 - FUSED_LOOKUP_CACHE_BITS)];
}

inline bool FusedLookupFind(TypeInfo* receiver, TypeInfo* itf, U64 index, FuncPtr*& funcTable, TypeInfo*& outer)
{
    FusedLookupEntry& e = FusedLookupSlot(receiver, itf, index);
    const U64 s1 = e.seq.load(std::memory_order_acquire);
    if ((s1 & 1) != 0) {
        return false;
    }
    const U64 generation = e.generation.load(std::memory_order_relaxed);
    TypeInfo* r = e.receiver.load(std::memory_order_relaxed);
    TypeInfo* i = e.itf.load(std::memory_order_relaxed);
    const U64 idx = e.index.load(std::memory_order_relaxed);
    FuncPtr* ft = e.funcTable.load(std::memory_order_relaxed);
    TypeInfo* o = e.outer.load(std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_acquire);
    if (e.seq.load(std::memory_order_relaxed) != s1) {
        return false;
    }
    if (r != receiver || i != itf || idx != index || ft == nullptr || o == nullptr) {
        return false;
    }
    if (generation != MTableDesc::LoadStableGeneration()) {
        return false;
    }
    funcTable = ft;
    outer = o;
    return true;
}

inline void FusedLookupFill(TypeInfo* receiver, TypeInfo* itf, U64 index, FuncPtr* funcTable, TypeInfo* outer,
                            U64 generation)
{
    FusedLookupEntry& e = FusedLookupSlot(receiver, itf, index);
    U64 s = e.seq.load(std::memory_order_relaxed);
    if ((s & 1) != 0 || !e.seq.compare_exchange_strong(s, s + 1, std::memory_order_acquire,
                                                       std::memory_order_relaxed)) {
        return; // Another filler owns the slot; skipping a fill is always safe.
    }
    std::atomic_thread_fence(std::memory_order_release);
    e.generation.store(generation, std::memory_order_relaxed);
    e.receiver.store(receiver, std::memory_order_relaxed);
    e.itf.store(itf, std::memory_order_relaxed);
    e.index.store(index, std::memory_order_relaxed);
    e.funcTable.store(funcTable, std::memory_order_relaxed);
    e.outer.store(outer, std::memory_order_relaxed);
    e.seq.store(s + 2, std::memory_order_release);
}
} // namespace
#endif

namespace {
// A new publication gets a process-unique identity, even if a descriptor
// address is reused. Entries contain only the API result, never map storage.
std::atomic<U64> nextTablePublication{1};
struct TableLookupEntry {
    U64 publication;
    U32 interfaceId;
    FuncPtr* result;
};
// Never initial-exec: 768 B of per-thread cache is not a hot single word, and
// on a MRT_STARTUP_LOADED_TLS product it would still sit in static TLS (Macros.h).
thread_local TableLookupEntry tableCache[32]{};

inline TableLookupEntry& TableLookupSlot(const MTableDesc* desc, U32 interfaceId)
{
    const uintptr_t address = reinterpret_cast<uintptr_t>(desc);
    return tableCache[((address >> 4) ^ (address >> 9) ^ interfaceId) & 31];
}
} // namespace

std::atomic<U64> TypeInfoLookupCache::epoch { 1 };

#if defined(MRT_HAS_TYPEINFO_LOOKUP_CACHE)
// One pointer of TLS per thread; the block is heap memory owned
// by the thread and released by a pthread key destructor at thread exit.
__thread TypeInfoLookupCache::Block* typeInfoLookupBlock MRT_TLS_INITIAL_EXEC = nullptr;

static_assert(ElfUnloadQuiescence::RetainsNativeImages());
TypeInfoLookupCache::SharedPair<FuncPtr*> TypeInfoLookupCache::sharedTables[1U << SHARED_BITS];
TypeInfoLookupCache::SharedPair<int> TypeInfoLookupCache::sharedSubTypes[1U << SHARED_BITS];

template <class Result>
bool TypeInfoLookupCache::SharedPair<Result>::Publish(TypeInfo* a, TypeInfo* b, Result result, U64 sampled)
{
    // One publication per slot per epoch. Never evict a peer in the same
    // epoch or let a delayed fill restore an older stamp. Contending writers
    // fall back to their own blocks without spinning or bouncing the line.
    U64 previous = stamp.load(std::memory_order_relaxed);
    if (previous >= sampled ||
        !stamp.compare_exchange_strong(previous, UINT64_MAX, std::memory_order_acquire, std::memory_order_relaxed)) {
        return false;
    }
    std::atomic_thread_fence(std::memory_order_release);
    first.store(a, std::memory_order_relaxed);
    second.store(b, std::memory_order_relaxed);
    value.store(result, std::memory_order_relaxed);
    stamp.store(sampled, std::memory_order_release);
    return true;
}

// Keep the compiler entry points leaf calls on hits. Native TypeInfo callers
// probe the shared slots too, then check the thread-local collision cache.
static FuncPtr* LookupMTableWithFallback(TypeInfo* receiver, TypeInfo* itf)
{
    using Cache = TypeInfoLookupCache;
    if (auto* table = Cache::LookupMTable(receiver, itf)) {
        return table;
    }
    const auto* block = typeInfoLookupBlock;
    return block != nullptr ? Cache::FindMTable(*block, Cache::Epoch(), receiver, itf) : nullptr;
}

static int LookupSubTypeWithFallback(TypeInfo* sub, TypeInfo* super)
{
    using Cache = TypeInfoLookupCache;
    const int result = Cache::LookupSubType(sub, super);
    if (result >= 0) {
        return result;
    }
    const auto* block = typeInfoLookupBlock;
    return block != nullptr ? Cache::FindSubType(*block, Cache::Epoch(), sub, super) : -1;
}
#endif

namespace {
thread_local U32 lookupConstructionDepth MRT_TLS_INITIAL_EXEC = 0;
#if defined(MRT_HAS_TYPEINFO_LOOKUP_CACHE)
pthread_key_t lookupBlockKey;

void ReleaseLookupBlock(void* block)
{
    // Key destructors run on the exiting thread, so this clears its pointer.
    typeInfoLookupBlock = nullptr;
    std::free(block);
}

TypeInfoLookupCache::Block* AcquireLookupBlock()
{
    if (LIKELY(typeInfoLookupBlock != nullptr)) {
        return typeInfoLookupBlock;
    }
    static const bool keyReady = pthread_key_create(&lookupBlockKey, ReleaseLookupBlock) == 0;
    if (!keyReady) {
        return nullptr;
    }
    // Zeroed entries carry epoch 0, which never matches the live epoch (>= 1).
    void* memory = std::calloc(1, sizeof(TypeInfoLookupCache::Block));
    if (memory == nullptr) {
        return nullptr;
    }
    if (pthread_setspecific(lookupBlockKey, memory) != 0) {
        std::free(memory);
        return nullptr;
    }
    typeInfoLookupBlock = static_cast<TypeInfoLookupCache::Block*>(memory);
    return typeInfoLookupBlock;
}
#endif

#if defined(MRT_TESTABLE_INTERNALS)
// Per thread, so runtime service threads cannot perturb a test's counts.
thread_local U64 lookupSlowPaths[static_cast<size_t>(TypeInfoLookupCache::Path::COUNT)] {};
#endif
} // namespace

// The epoch is cleared first and published last, so a slot never matches while
// its key and value are being replaced.
void TypeInfoLookupCache::StoreGeneric(Block& block, U64 sampled, TypeTemplate* tt, U32 argSize, TypeInfo* args[],
                                       TypeInfo* result)
{
    TypeInfo* key[MAX_GENERIC_ARGS];
    if (result == nullptr || !TypeInfoLookupDetail::GenericKey(argSize, args, key)) {
        return;
    }
    GenericEntry& entry = block.generic[TypeInfoLookupDetail::GenericSlot(tt, argSize, key)];
    entry.epoch = 0;
    std::atomic_signal_fence(std::memory_order_seq_cst);
    entry.tt = tt;
    entry.argSize = argSize;
    for (U32 idx = 0; idx < MAX_GENERIC_ARGS; ++idx) {
        entry.args[idx] = key[idx];
    }
    entry.result = result;
    std::atomic_signal_fence(std::memory_order_seq_cst);
    entry.epoch = sampled;
}

void TypeInfoLookupCache::StoreMTable(Block& block, U64 sampled, TypeInfo* receiver, TypeInfo* itf, FuncPtr* result)
{
    if (result == nullptr) {
        return;
    }
    MTableEntry& entry =
        block.mtable[TypeInfoLookupDetail::Slot<MTABLE_BITS>(TypeInfoLookupDetail::PairMix(receiver, itf, 0))];
    entry.epoch = 0;
    std::atomic_signal_fence(std::memory_order_seq_cst);
    entry.receiver = receiver;
    entry.itf = itf;
    entry.result = result;
    std::atomic_signal_fence(std::memory_order_seq_cst);
    entry.epoch = sampled;
}

void TypeInfoLookupCache::StoreOuter(Block& block, U64 sampled, TypeInfo* receiver, TypeInfo* itf, U64 index,
                                     TypeInfo* result)
{
    if (result == nullptr) {
        return;
    }
    OuterEntry& entry =
        block.outer[TypeInfoLookupDetail::Slot<OUTER_BITS>(TypeInfoLookupDetail::PairMix(receiver, itf, index + 1))];
    entry.epoch = 0;
    std::atomic_signal_fence(std::memory_order_seq_cst);
    entry.receiver = receiver;
    entry.itf = itf;
    entry.index = index;
    entry.result = result;
    std::atomic_signal_fence(std::memory_order_seq_cst);
    entry.epoch = sampled;
}

void TypeInfoLookupCache::StoreSubType(Block& block, U64 sampled, TypeInfo* sub, TypeInfo* super, bool result)
{
    SubTypeEntry& entry =
        block.subtype[TypeInfoLookupDetail::Slot<SUBTYPE_BITS>(TypeInfoLookupDetail::PairMix(sub, super, 0))];
    entry.epoch = 0;
    std::atomic_signal_fence(std::memory_order_seq_cst);
    entry.sub = sub;
    entry.super = super;
    entry.result = result ? 1 : 0;
    std::atomic_signal_fence(std::memory_order_seq_cst);
    entry.epoch = sampled;
}

#if defined(MRT_HAS_TYPEINFO_LOOKUP_CACHE)
void TypeInfoLookupCache::FillGeneric(TypeTemplate* tt, U32 argSize, TypeInfo* args[], TypeInfo* result, U64 sampled)
{
    if (Block* block = AcquireLookupBlock()) {
        StoreGeneric(*block, sampled, tt, argSize, args, result);
    }
}

void TypeInfoLookupCache::FillMTable(TypeInfo* receiver, TypeInfo* itf, FuncPtr* result, U64 sampled)
{
    if (result == nullptr || sharedTables[SharedSlot(receiver, itf)].Publish(receiver, itf, result, sampled)) {
        return;
    }
    if (Block* block = AcquireLookupBlock()) {
        StoreMTable(*block, sampled, receiver, itf, result);
    }
}

void TypeInfoLookupCache::FillOuter(TypeInfo* receiver, TypeInfo* itf, U64 index, TypeInfo* result, U64 sampled)
{
    if (Block* block = AcquireLookupBlock()) {
        StoreOuter(*block, sampled, receiver, itf, index, result);
    }
}

void TypeInfoLookupCache::FillSubType(TypeInfo* sub, TypeInfo* super, bool result, U64 sampled)
{
    if (sharedSubTypes[SharedSlot(sub, super)].Publish(sub, super, result, sampled)) {
        return;
    }
    if (Block* block = AcquireLookupBlock()) {
        StoreSubType(*block, sampled, sub, super, result);
    }
}
#else
void TypeInfoLookupCache::FillGeneric(TypeTemplate*, U32, TypeInfo*[], TypeInfo*, U64) {}
void TypeInfoLookupCache::FillMTable(TypeInfo*, TypeInfo*, FuncPtr*, U64) {}
void TypeInfoLookupCache::FillOuter(TypeInfo*, TypeInfo*, U64, TypeInfo*, U64) {}
void TypeInfoLookupCache::FillSubType(TypeInfo*, TypeInfo*, bool, U64) {}
#endif

TypeInfoLookupCache::ConstructionScope::ConstructionScope() { ++lookupConstructionDepth; }

TypeInfoLookupCache::ConstructionScope::~ConstructionScope() { --lookupConstructionDepth; }

bool TypeInfoLookupCache::InConstruction() { return lookupConstructionDepth != 0; }

#if defined(MRT_TESTABLE_INTERNALS)
U64 TypeInfoLookupCache::SlowPathCountForTest(Path path) { return lookupSlowPaths[static_cast<size_t>(path)]; }

void TypeInfoLookupCache::CountSlowPath(Path path) { ++lookupSlowPaths[static_cast<size_t>(path)]; }
#endif


MTableDesc::MTableDesc(ArchUInt bitmap_)
{
    mTableBitmap.tag = bitmap_;
}

std::vector<std::pair<TypeInfo*, ExtensionData*>> MTableDesc::SnapshotSupers()
{
    std::lock_guard<std::recursive_mutex> lock(mTableMutex);
    std::vector<std::pair<TypeInfo*, ExtensionData*>> supers;
    supers.reserve(mTable.size());
    for (const auto& entry : mTable) {
        supers.emplace_back(entry.second.GetSuperTi(), entry.second.GetExtensionData());
    }
    return supers;
}

void MTableDesc::PublishStableTable()
{
    // Copy entries under the same lock that protects insertion and rehash.
    std::lock_guard<std::recursive_mutex> tableLock(mTableMutex);
    if (!IsFullyHandled()) {
        return;
    }
    auto* stable = new (std::nothrow) StableTable();
    CHECK_DETAIL(stable != nullptr, "fail to allocate stable MTable snapshot");
    stable->reserve(mTable.size());
    for (const auto& entry : mTable) {
        stable->emplace(entry.first, &entry.second);
    }
    StableTable* candidate = stable;
    StableTable* expected = nullptr;
    if (!stableTable.compare_exchange_strong(expected, candidate,
                                             std::memory_order_release, std::memory_order_acquire)) {
        delete candidate;
    } else if (ElfUnloadQuiescence::RetainsNativeImages()) {
        tablePublication.store(nextTablePublication.fetch_add(1, std::memory_order_relaxed),
                               std::memory_order_release);
    }
}

void TypeInfo::TryInitMTableNoLock(U32 tiUUID)
{
    if (IsMTableDescUnInitialized()) {
        auto& tim = TypeInfoManager::GetTypeInfoManager();
        auto desc = tim.GetMTableDesc(tiUUID);
        if (desc == nullptr) {
            ArchUInt bitmap = GetResolveBitmapFromMTableDesc();
            // Built in the TypeInfoManager arena, so the pointer stays untagged (see AllocateMTableDesc).
            desc = tim.AllocateMTableDesc(bitmap);
            tim.RecordMTableDesc(tiUUID, desc);
        }
        SetMTableDesc(desc);
    }
}

namespace {
inline bool IsSameRootPackage(TypeInfo* itf1, TypeInfo* itf2)
{
#ifdef CJCJ_SELFHOST_LOADER
    return _CN9rt_loader18extSameRootPackageHmm(
        reinterpret_cast<uint64_t>(itf1->GetName()), reinterpret_cast<uint64_t>(itf2->GetName())) != 0;
#else
    auto name1 = itf1->GetName();
    auto name2 = itf2->GetName();
    U32 pos = 0U;
    char ch = name1[pos];
    // Stop at NUL: equal names with no '.' / ':' are not a shared root
    // package, and reading past the terminator is OOB (SUSPECT-02).
    while (ch != '\0' && ch == name2[pos]) {
        if (ch == '.' || ch == ':') {
            return true;
        }
        ++pos;
        ch = name1[pos];
        if ((ch == ':' && name2[pos] == '.') || (ch == '.' && name2[pos] == ':')) {
            return true;
        }
    }
    return false;
#endif
}
} // namespace

TypeInfo* TypeInfo::FindExtensionDataOwner(ExtensionData* extensionData, U32 selfUUID, U32 itfUUID)
{
    if (extensionData->TargetIsTypeInfo()) {
        auto* owner = static_cast<TypeInfo*>(extensionData->GetTargetType());
        if (owner != nullptr && owner != this) {
            const U32 ownerUUID = owner->GetUUIDInReadScope();
            if (ownerUUID != selfUUID && ownerUUID != itfUUID) {
                return owner;
            }
        }
        return nullptr;
    }
    if (extensionData->IsTargetHasSameSourceWith(this)) {
        return nullptr;
    }

    auto isOwner = [extensionData, selfUUID, itfUUID](TypeInfo* type) {
        if (!extensionData->IsTargetHasSameSourceWith(type)) {
            return false;
        }
        const U32 uuid = type->GetUUIDInReadScope();
        return uuid != selfUUID && uuid != itfUUID && extensionData->MatchesWhereCondition(type);
    };
    std::unordered_set<TypeInfo*> visited { this };
    for (auto* owner = GetSuperTypeInfo(); owner != nullptr && visited.insert(owner).second;
         owner = owner->GetSuperTypeInfo()) {
        if (isOwner(owner)) {
            return owner;
        }
    }

    TryInitMTable();
    TraverseInnerExtensionDefs();
    TraverseOuterExtensionDefs();
    for (const auto& [superTi, superEd] : GetMTableDesc()->SnapshotSupers()) {
        if (visited.insert(superTi).second && isOwner(superTi)) {
            return superTi;
        }
    }
    return nullptr;
}

/**
 * Since adding a virtual method at the end of the virtual function table of an interface/class
 * is ABI compatible, the runtime needs to update the funcTable field of ExtensionData. For
 * TypeInfo and the ExtensionData of its interface TypeInfo, it is updated by the ExtensionData
 * of the interface TypeInfo itself.
 *
 * for example,
 *
 * ** Initially, **
 *
 * `I1` is an interface defined in pkgA, and has 1 virtual method `foo`, its self's ExtensionData:
 *    { ..., .ti = I1, .interfaceTi = I1, .funcTableSize = 1, ..., .funcTablePtr = &[foo] }
 *
 * `CA` is a class defined in pkgB, and implements `I1`, ExtensionData of `CA` and `I1`:
 *    { ..., .ti = CA, .interfaceTi = I1, .funcTableSize = 1, ..., .funcTablePtr = &[foo] }
 *
 * ** Then **
 *
 * a virtual method `goo` is added to `I1`, `I1`'s ExtensionData in binary becomes:
 *    { ..., .ti = I1, .interfaceTi = I1, .funcTableSize = 2, ..., .funcTablePtr = &[foo, goo] }
 *
 * But pkgB will not be recompiled. So ExtensionData of `CA` and `I1` will be refreshed at runtime
 * as:
 *    { ..., .ti = CA, .interfaceTi = I1, .funcTableSize = 2, ..., .funcTablePtr = &[foo, goo] }
 *
 */
void TypeInfo::TryUpdateExtensionData(TypeInfo* itf, ExtensionData* extensionData)
{
    ElfUnloadQuiescence::ReadScope reader;
    const U32 itfUUID = itf->GetUUIDInReadScope();
    const U32 selfUUID = GetUUIDInReadScope();
    if (selfUUID == itfUUID) {
        return;
    }

    if (!extensionData->IsFuncTableUpdated()) {
        // Inherited entries share their owner's table and update lock.
        if (auto* owner = FindExtensionDataOwner(extensionData, selfUUID, itfUUID)) {
            owner->TryUpdateExtensionData(itf, extensionData);
        } else {
            UpdateOwnedExtensionData(itf, extensionData);
        }
    }

    // Each receiver has its own outer-type cache, even when it shares the table.
    MTableDesc* desc = GetInitializedMTableDesc();
    if (desc == nullptr) {
        return;
    }
    std::lock_guard<std::recursive_mutex> tableLock(desc->mTableMutex);
    auto entry = desc->mTable.find(itfUUID);
    const auto ftSize = extensionData->GetFuncTableSize();
    if (entry != desc->mTable.end() && entry->second.GetExtensionData() == extensionData &&
        entry->second.GetCachedTypeInfoSize() < ftSize) {
        desc->InvalidateStableTable(MTableDesc::TableChange::OUTER_CACHE_STORAGE);
        entry->second.ResetAtomicInfoArray(ftSize);
        desc->PublishStableTable();
    }
}

void TypeInfo::UpdateOwnedExtensionData(TypeInfo* itf, ExtensionData* extensionData)
{
    auto itfVExtensionDataStart = itf->GetvExtensionDataStart();
    CHECK_DETAIL(itfVExtensionDataStart != nullptr, "itfVExtensionDataStart is nullptr, ti: %s, itf: %s",
                 GetName(), itf->GetName());
    auto* itfExtData = itf->IsInterface() ? *itfVExtensionDataStart
                                         : *(itfVExtensionDataStart + itf->GetValidInheritNum() - 1);
    const auto itfFtSize = itfExtData->GetFuncTableSize();
    if (extensionData->GetFuncTableSize() < itfFtSize) {
        TryInitMTable();
        TraverseInnerExtensionDefs();
        TraverseOuterExtensionDefs();
    }

    while (!extensionData->IsFuncTableUpdated()) {
        if (!extensionData->TryLockFuncTable()) {
            std::this_thread::yield();
            continue;
        }

        const auto ftSize = extensionData->GetFuncTableSize();
        CHECK_DETAIL(itfFtSize >= ftSize, "An incompatible module is imported.");
        if (ftSize < itfFtSize) {
            MTableDesc* desc = GetMTableDesc();
            CHECK(desc != nullptr);
            // A direct implementation can take its appended slots from the interface definition.
            auto* source = itfExtData;
            const U32 selfUUID = GetUUIDInReadScope();
            const U32 itfUUID = itf->GetUUIDInReadScope();
            for (const auto& [superTi, superEd] : desc->SnapshotSupers()) {
                if (!superEd->IsDirect()) {
                    continue;
                }
                const U32 superUUID = superTi->GetUUIDInReadScope();
                if (superUUID == selfUUID || superUUID == itfUUID) {
                    continue;
                }
                auto* edOfSuper = superTi->FindExtensionData(itf);
                if (edOfSuper == nullptr || edOfSuper == extensionData) {
                    continue;
                }
                if (!edOfSuper->IsFuncTableUpdated()) {
                    superTi->TryUpdateExtensionData(itf, edOfSuper);
                }
                source = edOfSuper;
                break;
            }
            CHECK(source->GetFuncTableSize() >= itfFtSize);

            static_assert(sizeof(FuncPtr) == sizeof(OuterTiUnion) && sizeof(FuncPtr) == sizeof(void*));
            const bool hasOuterTiFast = extensionData->HasOuterTiFastPath();
            const size_t tableBytes = itfFtSize * sizeof(FuncPtr);
            const size_t newFtSize = hasOuterTiFast ? tableBytes * 2 : tableBytes;
            auto* newFt = reinterpret_cast<FuncPtr*>(TypeInfoManager::GetTypeInfoManager().Allocate(newFtSize));
            auto* oldFt = extensionData->GetFuncTable();
            const size_t prefixBytes = ftSize * sizeof(FuncPtr);
            const size_t suffixBytes = tableBytes - prefixBytes;
            if (ftSize > 0) {
                CHECK(memcpy_s(newFt, prefixBytes, oldFt, prefixBytes) == EOK);
            }
            CHECK(memcpy_s(newFt + ftSize, suffixBytes, source->GetFuncTable() + ftSize, suffixBytes) == EOK);
            if (hasOuterTiFast) {
                auto* newOuter = reinterpret_cast<OuterTiUnion*>(newFt + itfFtSize);
                const size_t prefixOuterBytes = ftSize * sizeof(OuterTiUnion);
                const size_t suffixOuterBytes = (itfFtSize - ftSize) * sizeof(OuterTiUnion);
                if (ftSize > 0) {
                    CHECK(memcpy_s(newOuter, prefixOuterBytes, oldFt + ftSize, prefixOuterBytes) == EOK);
                }
                CHECK(memset_s(newOuter + ftSize, suffixOuterBytes, 0, suffixOuterBytes) == EOK);
            }
            std::lock_guard<std::recursive_mutex> tableLock(desc->mTableMutex);
            extensionData->UpdateFuncTable(itfFtSize, newFt);
        }
        extensionData->SetFuncTableUpdated();
        return;
    }
}

void TypeInfo::AddMTable(TypeInfo* itf, ExtensionData* extensionData)
{
    ElfUnloadQuiescence::ReadScope reader;
#if defined(MRT_STABLE_HIT_TEST_HOOK)
    StableMutationTestObserve();
#endif
    TryInitMTable();
    U32 itfUUID = itf->GetUUID();
    CHECK(itfUUID != 0);
    MTableDesc* desc = GetMTableDesc();
    CHECK(desc != nullptr);
    std::lock_guard<std::recursive_mutex> tableLock(desc->mTableMutex);
    AddResolvedMTable(itf, itfUUID, extensionData);
}

// Caller holds this descriptor's table lock; the key is already resolved.
void TypeInfo::AddResolvedMTable(TypeInfo* itf, U32 itfUUID, ExtensionData* extensionData)
{
    MTableDesc* desc = GetMTableDesc();
    // Resolve/initialize before catalog acquisition. The existing table lock
    // precedes catalog (outer resolution already uses this order). Commit the
    // persistent entry only while its image and TI dependencies remain linked.
    auto* loader = LoaderManager::GetInstance()->GetLoader();
    std::lock_guard<std::recursive_mutex> catalogLock(loader->catalogMutex);
    if (!loader->CanPublishAddress(extensionData) || !loader->CanPublishTypeInfo(this) ||
        !loader->CanPublishTypeInfo(itf)) { return; }
    auto& mTable = desc->mTable;
    auto it = mTable.find(itfUUID);
    if (it == mTable.end()) {
        desc->InvalidateStableTable();
        mTable.emplace(itfUUID, InheritFuncTable(extensionData, itf, extensionData->GetFuncTableSize()));
        if (desc->IsFullyHandled()) {
            desc->PublishStableTable();
        }
    }
}

static bool ResolveExtensionData(
    TypeInfo* ti, TypeInfo* resolveTi, ExtensionData* extensionData, bool needCheckStop = false,
    const std::function<void(TypeInfo*)> getInterface = nullptr)
{
#ifdef CJCJ_SELFHOST_LOADER
    TypeInfo** typeArgs = nullptr;
    const U16 typeArgNum = ExtensionTypeArgs(resolveTi, typeArgs);
#else
    U16 typeArgNum = resolveTi->GetTypeArgNum();
    TypeInfo** typeArgs = nullptr;
    TypeInfo* componentTypeInfo = resolveTi->GetComponentTypeInfo();
    if (resolveTi->IsCPointer() || resolveTi->IsArrayType()) {
        typeArgNum = 1;
        typeArgs = &componentTypeInfo;
    } else {
        typeArgs = resolveTi->GetTypeArgs();
    }
#endif
    U32 thisID = resolveTi->GetUUID();
    if (needCheckStop) {
        if (extensionData == nullptr) {
            return false;
        }
        void* targetType = extensionData->GetTargetType();
        // We've traversed all related EDs.
        auto& manager = TypeInfoManager::GetTypeInfoManager();
        auto rSourceGeneric = resolveTi->GetSourceGeneric();
        if (extensionData->TargetIsTypeInfo()) {
            auto tSourceGeneric = reinterpret_cast<TypeInfo*>(targetType)->GetSourceGeneric();
            if (tSourceGeneric == nullptr && reinterpret_cast<TypeInfo*>(targetType)->GetUUID() != thisID) {
                return false;
            }
            if (tSourceGeneric != nullptr) {
                if (rSourceGeneric == nullptr) {
                    return false;
                } else if (manager.GetTypeTemplateUUID(tSourceGeneric) !=
                           manager.GetTypeTemplateUUID(rSourceGeneric)) {
                    return false;
                } else if (reinterpret_cast<TypeInfo*>(targetType)->GetUUID() != thisID) {
                    return true;
                }
            }
        } else {
            if (rSourceGeneric == nullptr ||
                manager.GetTypeTemplateUUID(reinterpret_cast<TypeTemplate*>(targetType)) !=
                manager.GetTypeTemplateUUID(rSourceGeneric)) {
                return false;
            }
        }
    }

    // Check whether where condition matched.
    void* whereCondFn = reinterpret_cast<void*>(extensionData->GetWhereCondFn());
    // &0x1: The compiler returns the lower byte of rax, but the runtime must accept it using 64 bits.
    bool whereCondFnMatch = whereCondFn == nullptr ||
        reinterpret_cast<uintptr_t>(TypeTemplate::ExecuteGenericFunc(whereCondFn, typeArgNum, typeArgs)) & 0x1;
    if (whereCondFnMatch) {
        // Check whether target interface matched.
        TypeInfo* extItf = extensionData->GetInterfaceTypeInfo(typeArgNum, typeArgs);
        if (getInterface != nullptr) {
            getInterface(extItf);
        }
        ti->AddMTable(extItf, extensionData);
    }
    return true;
}

static void MergeMTableSnapshot(TypeInfo* dest, TypeInfo* src)
{
    MTableDesc* destDesc = dest->GetMTableDesc();
    MTableDesc* srcDesc = src->GetMTableDesc();
    CHECK(destDesc != nullptr && srcDesc != nullptr);
    if (destDesc == srcDesc) {
        return;
    }
    std::vector<std::pair<U32, InheritFuncTable>> snapshot;
    {
        std::lock_guard<std::recursive_mutex> srcLock(srcDesc->mTableMutex);
        snapshot.reserve(srcDesc->mTable.size());
        for (const auto& pair : srcDesc->mTable) {
            snapshot.emplace_back(pair.first, pair.second);
        }
    }
    std::lock_guard<std::recursive_mutex> destLock(destDesc->mTableMutex);
    destDesc->InvalidateStableTable();
    destDesc->mTable.insert(std::make_move_iterator(snapshot.begin()), std::make_move_iterator(snapshot.end()));
    if (destDesc->IsFullyHandled()) {
        destDesc->PublishStableTable();
    }
}

static void ResolveInnerExtensionDefs(
    TypeInfo* ti, TypeInfo* resolveTi, const std::function<void(TypeInfo*)> getInterface)
{
    // Normally, after all ExtensionDefs of the class are loaded, the branch should not enter again.
    // ExtensionDatas = [A_A, B_A, B_B, B_I1, B_I2, ..., C_A, C_B, C_C, C_I1, ...]. If this is C, and itf is I1,
    // then vExtensionDataStart is pointed to C_A, and validInheritNum is 2. Therefore, to get C_I1, we need to add
    // the offset value of ptrSize*validInheritNum.
    resolveTi->TryInitMTable();
    // The MTable of `resolveTi` has been completed already, and can be merged into MTable of `ti`.
    if (!resolveTi->GetMTableDesc()->NeedResolveInner()) {
        if (ti == resolveTi) {
            return;
        }
        MergeMTableSnapshot(ti, resolveTi);
        return;
    }
    if (ti != resolveTi) {
        MergeMTableSnapshot(ti, resolveTi);
    }

    ExtensionData** vExtensionPtr = resolveTi->GetvExtensionDataStart();
    if (vExtensionPtr == nullptr) {
        return;
    }
    U16 initIndex = resolveTi->GetValidInheritNum();
    if (ti == resolveTi) {
        // update mtable
        U16 cnt = 0;
        while (cnt < initIndex) {
            ResolveExtensionData(ti, resolveTi, *vExtensionPtr, true, getInterface);
            ++vExtensionPtr;
            ++cnt;
        }
    } else {
        vExtensionPtr += initIndex;
    }
    MTableBitmap& bitmap = resolveTi->GetMTableDesc()->mTableBitmap;
    if (bitmap.tag != 0) {
        bitmap.ForEachBit(
            [ti, resolveTi, getInterface](ExtensionData* extensionData) {
                ResolveExtensionData(ti, resolveTi, extensionData, false, getInterface);
            }, vExtensionPtr);
        return;
    }
    while (true) {
        auto res = ResolveExtensionData(ti, resolveTi, *vExtensionPtr, true, getInterface);
        if (!res) {
            break;
        }
        ++vExtensionPtr;
    }
}

namespace {
// Recursive where conditions may inspect entries already installed on this thread.
// A different thread must finish its own traversal before treating a miss as final.
struct PendingResolution {
    explicit PendingResolution(MTableDesc* desc) : desc(desc), previous(current) { current = this; }
    ~PendingResolution() { current = previous; }
    static bool Contains(MTableDesc* desc)
    {
        for (auto* p = current; p != nullptr; p = p->previous) {
            if (p->desc == desc) { return true; }
        }
        return false;
    }
    MTableDesc* desc;
    PendingResolution* previous;
    static thread_local PendingResolution* current;
};
thread_local PendingResolution* PendingResolution::current = nullptr;
} // namespace

void TypeInfo::TraverseInnerExtensionDefs(const std::function<void(TypeInfo*)> getInterface)
{
    MTableDesc* desc = GetMTableDesc();
    CHECK(desc != nullptr);
    if (!desc->NeedResolveInner() || PendingResolution::Contains(desc)) {
        return;
    }
    TypeInfoLookupCache::ConstructionScope construction;
    TypeInfo* curType = this;
    {
        std::lock_guard<std::recursive_mutex> lock(desc->mTableMutex);
        if (!desc->NeedResolveInner()) { return; }
        desc->pending.store(true, std::memory_order_release);
    }
    PendingResolution pending(desc);
    while (curType) {
        ResolveInnerExtensionDefs(this, curType, getInterface);
        if (curType->IsRawArray() || curType->IsVArray() || curType->IsCPointer()) {
            break;
        }
        curType = curType->GetSuperTypeInfo();
    }
    std::lock_guard<std::recursive_mutex> lock(desc->mTableMutex);
    if (!desc->NeedResolveInner()) { return; }
    desc->MarkInnerResolved();
    desc->pending.store(false, std::memory_order_release);
    desc->PublishStableTable();
}

void TypeInfo::TraverseOuterExtensionDefs(const std::function<void(TypeInfo*)> getInterface)
{
    MTableDesc* desc = GetMTableDesc();
    CHECK(desc != nullptr);
    if (!desc->NeedResolveOuter() || PendingResolution::Contains(desc)) {
        return;
    }
    PendingResolution pending(desc);
    struct Match {
        TypeInfo* itf;
        U32 uuid;
        ExtensionData* data;
    };
    std::vector<Match> matches;
    TypeInfoLookupCache::ConstructionScope construction;
#ifdef CJCJ_SELFHOST_LOADER
    TypeInfo** typeArgs = nullptr;
    const U16 typeArgNum = ExtensionTypeArgs(this, typeArgs);
#else
    U16 typeArgNum = GetTypeArgNum();
    TypeInfo** typeArgs = nullptr;
    TypeInfo* componentTypeInfo = GetComponentTypeInfo();
    if (IsCPointer() || IsArrayType()) {
        // the generic types, includes CPointer and Array.
        // the generic parameter is used as componentTypeInfo.
        typeArgNum = 1;
        typeArgs = &componentTypeInfo;
    } else {
        typeArgs = GetTypeArgs();
    }
#endif
    LoaderManager::GetInstance()->GetLoader()->VisitExtensionData(this,
        [typeArgNum, typeArgs, &matches, &getInterface](ExtensionData* extensionData) {
            uintptr_t matched = false;
            void* whereCondFn = reinterpret_cast<void*>(extensionData->GetWhereCondFn());
            if (whereCondFn == nullptr) {
                matched = true;
            } else {
                // &0x1: The compiler returns the lower byte of rax, but the runtime must accept it using 64 bits.
                matched =
                    reinterpret_cast<uintptr_t>(TypeTemplate::ExecuteGenericFunc(whereCondFn, typeArgNum, typeArgs)) &
                    0x1;
            }
            if (matched) {
                TypeInfo* extItf = extensionData->GetInterfaceTypeInfo(typeArgNum, typeArgs);
                if (getInterface != nullptr) {
                    getInterface(extItf);
                }
                TypeInfoManager::GetTypeInfoManager().AddTypeInfo(extItf);
                matches.push_back({extItf, extItf->GetUUID(), extensionData});
            }
            return false;
        },
        sourceGeneric);
    std::lock_guard<std::recursive_mutex> lock(desc->mTableMutex);
    if (!desc->NeedResolveOuter()) { return; }
    for (const auto& match : matches) {
        AddResolvedMTable(match.itf, match.uuid, match.data);
    }
    desc->MarkOuterResolved();
    desc->PublishStableTable();
}

void TypeInfo::GetInterfaces(std::vector<TypeInfo*> &itfs)
{
    ElfUnloadQuiescence::ReadScope reader;
    TryInitMTable();
    MTableDesc* desc = GetMTableDesc();
    CHECK(desc != nullptr);
    TraverseInnerExtensionDefs();
    if (IsGenericTypeInfo()) {
        TraverseOuterExtensionDefs();
    }
    U32 selfUUID = GetUUID();
    std::lock_guard<std::recursive_mutex> tableLock(desc->mTableMutex);
    for (const auto& pair : desc->mTable) {
        auto super = pair.second.GetSuperTi();
        if (super == this || pair.first == selfUUID) {
            continue;
        }
        if (super->IsInterface()) {
            itfs.emplace_back(super);
        }
    }
}

bool TypeInfo::IsGenericConstraintSatisfied(TypeInfo* upperBound)
{
    if (upperBound == nullptr || !IsSubType(upperBound)) {
        return false;
    }
    if (!IsNothing() || (!upperBound->IsClass() && !upperBound->IsInterface())) {
        return true;
    }

    // Nothing is a subtype of every type, but it cannot supply static members.
    std::vector<TypeInfo*> bounds{upperBound};
    std::unordered_set<TypeInfo*> visited;
    while (!bounds.empty()) {
        TypeInfo* bound = bounds.back();
        bounds.pop_back();
        if (!visited.insert(bound).second) {
            continue;
        }
        // A missing reflection table cannot establish that the bound has no static methods.
        if (bound->ReflectInfoIsNull() || !bound->ReflectIsEnable() ||
            (bound->IsGenericTypeInfo() && !bound->GetSourceGeneric()->ReflectIsEnable()) ||
            bound->GetNumOfStaticMethodInfos() != 0) {
            return false;
        }
        if (auto* super = bound->GetSuperTypeInfo()) {
            bounds.push_back(super);
        }
        bound->GetInterfaces(bounds);
    }
    return true;
}

ExtensionData* TypeInfo::FindExtensionDataRecursively(TypeInfo* itf)
{
    const U32 selfUUID = GetUUID();
    const U32 itfUUID = itf->GetUUID();
    if (selfUUID == itfUUID || IsSameRootPackage(this, itf)) {
        return nullptr;
    }

    MTableDesc* desc = GetMTableDesc();
#if defined(MRT_STABLE_HIT_TEST_HOOK)
    StableMutationTestObserve();
#endif
    CHECK(desc != nullptr);
    for (auto [super, extension] : desc->SnapshotSupers()) {
        if (super == this || super->GetUUID() == selfUUID) { continue; }
        auto found = super->FindExtensionData(itf, true);
        if (found) {
            std::lock_guard<std::recursive_mutex> lock(desc->mTableMutex);
            auto existing = desc->mTable.find(itfUUID);
            if (existing != desc->mTable.end()) { return existing->second.GetExtensionData(); }
            desc->InvalidateStableTable();
            desc->mTable.emplace(itfUUID, InheritFuncTable(found, itf, found->GetFuncTableSize()));
            if (desc->IsFullyHandled()) {
                desc->PublishStableTable();
            }
            return found;
        }
    }
    return nullptr;
}

ExtensionData* TypeInfo::FindExtensionData(TypeInfo* itf, bool searchRecursively)
{
    ElfUnloadQuiescence::ReadScope reader;
    TryInitMTable();
    auto itfUUID = itf->GetUUID();
    MTableDesc* desc = GetMTableDesc();
    CHECK(desc != nullptr);
    // A where condition may query the table currently being assembled by this
    // thread. Other threads resolve independently; they cannot return a partial miss.
    if (!desc->IsFullyHandled() &&
        !(desc->pending.load(std::memory_order_acquire) && PendingResolution::Contains(desc))) {
        TraverseInnerExtensionDefs();
        TraverseOuterExtensionDefs();
    }
    {
        std::lock_guard<std::recursive_mutex> lock(desc->mTableMutex);
        auto it = desc->mTable.find(itfUUID);
        if (it != desc->mTable.end()) {
            return it->second.GetExtensionData();
        }
    }
    return itf->IsInterface() && searchRecursively ? FindExtensionDataRecursively(itf) : nullptr;
}

FuncPtr* TypeInfo::GetMTable(TypeInfo* itf)
{
#ifdef CJCJ_SELFHOST_LOADER
    // Concrete instantiations such as HashSet<String> carry callback-backed
    // ExtensionData while reporting typeArgsNum == 0. The C++ resolver is the
    // OFF implementation that can execute those callbacks and where clauses.
    return GetMTableSlow(itf);
#else
#if defined(MRT_HAS_TYPEINFO_LOOKUP_CACHE)
    FuncPtr* cached = LookupMTableWithFallback(this, itf);
    if (LIKELY(cached != nullptr)) {
        return cached;
    }
#endif
    return GetMTableSlow(itf);
#endif
}

ATTR_NO_INLINE FuncPtr* TypeInfo::GetMTableSlow(TypeInfo* itf)
{
    MRT_TYPEINFO_LOOKUP_SLOW_PATH(MTABLE);
#if defined(MRT_HAS_TYPEINFO_LOOKUP_CACHE)
    // Sampled before any table state is read; see TypeInfoLookupCache.
    const U64 lookupEpoch = TypeInfoLookupCache::Epoch();
#endif
    ElfUnloadQuiescence::ReadScope reader;
    if (GetUUIDInReadScope() == 0) {
        TypeInfoManager::GetTypeInfoManager().AddTypeInfo(this);
    }
    if (UNLIKELY(IsTempEnum() && GetSuperTypeInfo())) {
        return GetSuperTypeInfo()->GetMTable(itf);
    }
    // Fast path: flags published (acquire) then locked find. The map is never
    // immutable — FindExtensionDataRecursively can still emplace — so every
    // find holds mTableMutex. The flags only skip the initial resolve.
    MTableDesc* desc = GetInitializedMTableDesc();
    if (LIKELY(desc != nullptr && desc->IsFullyHandled())) {
        const U32 itfUUID = itf->GetUUIDInReadScope();
        // Unloadable images keep the counted read path. On retained images,
        // a hit copies the same independently live pointer the API returns;
        // only a miss dereferences the snapshot and therefore needs its guard.
        const U64 publication = ElfUnloadQuiescence::RetainsNativeImages()
            ? desc->tablePublication.load(std::memory_order_acquire) : 0;
        if (publication != 0) {
            const auto& slot = TableLookupSlot(desc, itfUUID);
            if (slot.publication == publication && slot.interfaceId == itfUUID) {
#if defined(MRT_HAS_TYPEINFO_LOOKUP_CACHE)
                TypeInfoLookupCache::FillMTable(this, itf, slot.result, lookupEpoch);
#endif
                return slot.result;
            }
        }
        {
            MTableDesc::StableReadGuard stableRead(*desc);
            if (auto stable = stableRead.Get()) {
                auto stableIt = stable->find(itfUUID);
                if (stableIt != stable->end()) {
                    ExtensionData* ed = stableIt->second->GetExtensionData();
                    if (LIKELY(ed->IsFuncTableUpdated())) {
#if defined(MRT_STABLE_HIT_TEST_HOOK)
                        StableHitTestPause(0);
#endif
                        FuncPtr* const result = ed->GetFuncTable();
#if defined(MRT_HAS_TYPEINFO_LOOKUP_CACHE)
                        TypeInfoLookupCache::FillMTable(this, itf, result, lookupEpoch);
#endif
                        if (publication != 0) {
                            TableLookupSlot(desc, itfUUID) = {publication, itfUUID, result};
                        }
                        return result;
                    }
                }
            }
        }
        std::lock_guard<std::recursive_mutex> tableLock(desc->mTableMutex);
        auto it = desc->mTable.find(itfUUID);
        if (it != desc->mTable.end()) {
            ExtensionData* ed = it->second.GetExtensionData();
            if (LIKELY(ed->IsFuncTableUpdated())) {
                return ed->GetFuncTable();
            }
        }
    }
    auto extensionData = FindExtensionData(itf, true);
    if (UNLIKELY(extensionData == nullptr)) {
        LOG(RTLOG_FATAL, "extensionData is nullptr, ti: %s, itf: %s", GetName(), itf->GetName());
    }
    if (UNLIKELY(!extensionData->IsFuncTableUpdated())) {
        TryUpdateExtensionData(itf, extensionData);
    }
    FuncPtr* funcTable = extensionData->GetFuncTable();
    CHECK(funcTable);
    return funcTable;
}

FuncPtr* TypeInfo::GetMTableSlowForLoader(TypeInfo* itf)
{
    return GetMTableSlow(itf);
}

TypeInfo* TypeInfo::GetMethodOuterTI(TypeInfo* itf, U64 index)
{
#ifdef CJCJ_SELFHOST_LOADER
    return GetMethodOuterTISlow(itf, index);
#else
#if defined(MRT_HAS_TYPEINFO_LOOKUP_CACHE)
    TypeInfo* cached = TypeInfoLookupCache::LookupOuter(this, itf, index);
    if (LIKELY(cached != nullptr)) {
        return cached;
    }
#endif
    return GetMethodOuterTISlow(itf, index);
#endif
}

ATTR_NO_INLINE TypeInfo* TypeInfo::GetMethodOuterTISlow(TypeInfo* itf, U64 index)
{
    MRT_TYPEINFO_LOOKUP_SLOW_PATH(OUTER);
#if defined(MRT_HAS_TYPEINFO_LOOKUP_CACHE)
    const U64 lookupEpoch = TypeInfoLookupCache::Epoch();
#endif
    ElfUnloadQuiescence::ReadScope reader;
    U32 itfUUID = itf->GetUUIDInReadScope();
    if (this == itf || this->GetUUIDInReadScope() == itfUUID) {
        return this;
    }
    TypeInfo* superTi = GetSuperTypeInfo();
    if (UNLIKELY(IsTempEnum() && superTi != nullptr)) {
        return superTi->GetMethodOuterTI(itf, index);
    }
    MTableDesc* desc = GetInitializedMTableDesc();
    if (UNLIKELY(desc == nullptr || !desc->IsFullyHandled())) {
        (void)FindExtensionData(itf, true);
        desc = GetInitializedMTableDesc();
    }
    CHECK(desc != nullptr);
    {
        MTableDesc::StableReadGuard stableRead(*desc);
        if (auto stable = stableRead.Get()) {
            auto stableIt = stable->find(itfUUID);
            if (stableIt != stable->end()) {
                auto* stableEntry = stableIt->second;
                auto* outerTi = stableEntry->GetCachedTypeInfo(index);
                if (LIKELY(outerTi != nullptr)) {
#if defined(MRT_HAS_TYPEINFO_LOOKUP_CACHE)
                    TypeInfoLookupCache::FillOuter(this, itf, index, outerTi, lookupEpoch);
#endif
#if defined(MRT_STABLE_HIT_TEST_HOOK)
                    StableHitTestPause(1);
#endif
                    return outerTi;
                }
            }
        }
    }
    ExtensionData* ed;
    {
        std::lock_guard<std::recursive_mutex> lock(desc->mTableMutex);
        auto it = desc->mTable.find(itfUUID);
        CHECK_DETAIL(it != desc->mTable.end(), "expected interface %s in class %s", itf->GetName(), GetName());
        if (auto* cached = it->second.GetCachedTypeInfo(index)) { return cached; }
        ed = it->second.GetExtensionData();
        CHECK(ed != nullptr);
    }
    if (UNLIKELY(!ed->IsFuncTableUpdated())) {
        TryUpdateExtensionData(itf, ed);
    }
    auto* sampledTable = ed->GetFuncTable();
    CHECK_DETAIL(index < ed->GetFuncTableSize(), "invalid method index for interface %s", itf->GetName());
    // Keep the image read scope, but never an iterator or a table lock, across callbacks.
    auto cache = [&](TypeInfo* value) {
        std::lock_guard<std::recursive_mutex> lock(desc->mTableMutex);
        auto it = desc->mTable.find(itfUUID);
        if (it != desc->mTable.end() && it->second.GetExtensionData() == ed && ed->GetFuncTable() == sampledTable) {
            const auto ftSize = ed->GetFuncTableSize();
            if (it->second.GetCachedTypeInfoSize() <= index && index < ftSize) {
                desc->InvalidateStableTable(MTableDesc::TableChange::OUTER_CACHE_STORAGE);
                it->second.ResetAtomicInfoArray(ftSize);
                desc->PublishStableTable();
            }
            it->second.SetCachedTypeInfo(index, value);
        }
        return value;
    };
    if (auto* outer = ed->GetOuterTi(this, index)) {
        return cache(outer);
    }
    for (auto [superTi, thisEdSuper] : desc->SnapshotSupers()) {
        if (!thisEdSuper->IsTargetHasSameSourceWith(this)) {
            continue;
        }
        if (superTi == this || superTi->GetUUIDInReadScope() == GetUUIDInReadScope()) {
            continue;
        }
        auto* superEdItf = superTi->FindExtensionData(itf);
        if (superEdItf == nullptr) {
            continue;
        }
        if (!superEdItf->IsFuncTableUpdated()) {
            superTi->TryUpdateExtensionData(itf, superEdItf);
        }
        if (index >= superEdItf->GetFuncTableSize()) {
            continue;
        }
        FuncPtr funcPtrInSuper = superEdItf->GetFuncTable()[index];
        if (funcPtrInSuper == nullptr) {
            continue;
        }
        if (funcPtrInSuper == sampledTable[index]) {
            TypeInfo* res = superTi->GetMethodOuterTI(itf, index);
            return cache(res);
        }
        if (thisEdSuper->IsDirect()) {
            break;
        }
    }
    return cache(this);
}

TypeInfo* TypeInfo::GetMethodOuterTISlowForLoader(TypeInfo* itf, U64 index)
{
    return GetMethodOuterTISlow(itf, index);
}

FuncPtr* TypeInfo::GetMTableAndOuterTI(TypeInfo* itf, U64 index, TypeInfo** outerTI)
{
#ifdef CJCJ_SELFHOST_LOADER
    return GetMTableAndOuterTISlow(itf, index, outerTI);
#else
#if defined(MRT_HAS_TYPEINFO_LOOKUP_CACHE)
    FuncPtr* cachedTable = LookupMTableWithFallback(this, itf);
    if (LIKELY(cachedTable != nullptr)) {
        TypeInfo* cachedOuter = TypeInfoLookupCache::LookupOuter(this, itf, index);
        if (LIKELY(cachedOuter != nullptr)) {
            *outerTI = cachedOuter;
            return cachedTable;
        }
    }
#endif
    return GetMTableAndOuterTISlow(itf, index, outerTI);
#endif
}

ATTR_NO_INLINE FuncPtr* TypeInfo::GetMTableAndOuterTISlow(TypeInfo* itf, U64 index, TypeInfo** outerTI)
{
    // Stable-table hit for both results under one read admission and one
    // StableReadGuard/find. Every other case runs the unchanged GetMTable and
    // GetMethodOuterTI in their original order, each with its own admission.
    // The guard and read scope end before that fallback, so no fallback that
    // registers, resolves or updates tables runs while this call still holds
    // a stable-table reader. Nothing is returned from inside the guard.
    //
    // In the paired build a repeated cache hit skips the guard. The cache
    // contains only values with lifetime independent of the snapshot. Sample
    // the generation before loading the snapshot so a fill from a snapshot
    // being retired cannot be accepted under the new generation.
    FuncPtr* funcTable = nullptr;
    TypeInfo* outer = nullptr;
#if defined(MRT_HAS_TYPEINFO_LOOKUP_CACHE)
    const U64 lookupEpoch = TypeInfoLookupCache::Epoch();
#endif
    {
        ElfUnloadQuiescence::ReadScope reader;
#if defined(MRT_HAS_FUSED_LOOKUP_CACHE)
        if (LIKELY(FusedLookupFind(this, itf, index, funcTable, outer))) {
#if defined(MRT_HAS_TYPEINFO_LOOKUP_CACHE)
            TypeInfoLookupCache::FillMTable(this, itf, funcTable, lookupEpoch);
            TypeInfoLookupCache::FillOuter(this, itf, index, outer, lookupEpoch);
#endif
            *outerTI = outer;
            return funcTable;
        }
        const U64 generation = MTableDesc::LoadStableGeneration();
#endif
        MTableDesc* desc = nullptr;
        if (LIKELY(this != itf && GetUUIDInReadScope() != 0 && !(IsTempEnum() && GetSuperTypeInfo() != nullptr) &&
                   (desc = GetInitializedMTableDesc()) != nullptr && desc->IsFullyHandled())) {
            const U32 itfUUID = itf->GetUUIDInReadScope();
            if (LIKELY(GetUUIDInReadScope() != itfUUID)) {
                MTableDesc::StableReadGuard stableRead(*desc);
                if (auto stable = stableRead.Get()) {
                    auto stableIt = stable->find(itfUUID);
                    if (stableIt != stable->end()) {
                        ExtensionData* ed = stableIt->second->GetExtensionData();
                        if (LIKELY(ed->IsFuncTableUpdated())) {
                            if (auto* cachedOuter = stableIt->second->GetCachedTypeInfo(index)) {
#if defined(MRT_STABLE_HIT_TEST_HOOK)
                                StableHitTestPause(2);
#endif
                                funcTable = ed->GetFuncTable();
                                outer = cachedOuter;
                            }
                        }
                    }
                }
            }
        }
#if defined(MRT_HAS_FUSED_LOOKUP_CACHE)
        if (LIKELY(funcTable != nullptr)) {
            FusedLookupFill(this, itf, index, funcTable, outer, generation);
        }
#endif
#if defined(MRT_HAS_TYPEINFO_LOOKUP_CACHE)
        if (LIKELY(funcTable != nullptr)) {
            TypeInfoLookupCache::FillMTable(this, itf, funcTable, lookupEpoch);
            TypeInfoLookupCache::FillOuter(this, itf, index, outer, lookupEpoch);
        }
#endif
    }
    if (LIKELY(funcTable != nullptr)) {
        *outerTI = outer;
        return funcTable;
    }
    funcTable = GetMTable(itf);
    *outerTI = GetMethodOuterTI(itf, index);
    return funcTable;
}

FuncPtr* TypeInfo::GetMTableAndOuterTISlowForLoader(TypeInfo* itf, U64 index, TypeInfo** outerTI)
{
    FuncPtr* table = GetMTableSlow(itf);
    *outerTI = GetMethodOuterTISlow(itf, index);
    return table;
}

static bool IsVariantSubType(TypeInfo* source, TypeInfo* target)
{
    // Tuple elements and function signatures cannot rely on boxing a value as an interface.
    if (target->IsInterface() && !source->IsClass() && !source->IsInterface()) {
        return false;
    }
    return source->IsSubType(target);
}

static bool IsFunctionSubType(TypeInfo* source, TypeInfo* target)
{
    // A closure instance stores its function type in its super type.
    TypeInfo* sourceFunc = source->IsFunc() ? source : source->GetSuperTypeInfo();
    if (sourceFunc == nullptr || !sourceFunc->IsFunc()) {
        return false;
    }
    // The first type argument of the function type holds the signature.
    TypeInfo* sourceSignature = sourceFunc->GetTypeArgs()[0];
    TypeInfo* targetSignature = target->GetTypeArgs()[0];
    U16 typeArgNum = sourceSignature->GetTypeArgNum();
    if (typeArgNum != targetSignature->GetTypeArgNum()) {
        return false;
    }
    // The return type is covariant, and the parameters are contravariant.
    constexpr U16 returnTypeIdx = 0;
    if (!IsVariantSubType(sourceSignature->GetTypeArgs()[returnTypeIdx],
                          targetSignature->GetTypeArgs()[returnTypeIdx])) {
        return false;
    }
    for (U16 idx = returnTypeIdx + 1; idx < typeArgNum; ++idx) {
        if (!IsVariantSubType(targetSignature->GetTypeArgs()[idx], sourceSignature->GetTypeArgs()[idx])) {
            return false;
        }
    }
    return true;
}

namespace {
bool IsOpenGenericInterfaceSubType(GenericTypeInfo* source, TypeInfo* target)
{
    if (!target->IsInterface()) {
        return false;
    }
    TypeTemplate* typeTemplate = source->GetSourceGeneric();
    if (typeTemplate == nullptr) {
        return false;
    }
    auto* extensions = typeTemplate->GetvExtensionDataStart();
    if (extensions == nullptr) {
        return false;
    }

    // Scan the template's own records. The table can also contain records owned by other types.
    for (auto** entry = extensions; *entry != nullptr; ++entry) {
        auto* extension = *entry;
        if (extension->TargetIsTypeInfo() || extension->GetTargetType() != typeTemplate) {
            break;
        }
        // Open arguments cannot be passed to where-clause functions or interface factories.
        if (extension->GetWhereCondFn() != nullptr) {
            continue;
        }
        auto* interfaceType = extension->GetFixedInterfaceTypeInfo();
        if (interfaceType != nullptr && interfaceType->IsSubType(target)) {
            return true;
        }
    }
    return false;
}

bool IsOpenGenericSubType(GenericTypeInfo* source, TypeInfo* target)
{
    if (target == TypeInfoManager::GetTypeInfoManager().GetAnyTypeInfo()) {
        return true;
    }
    if (source->IsGenericCustom()) {
        return IsOpenGenericInterfaceSubType(source, target);
    }
    // Only a formal type parameter stores declared upper bounds here.
    for (U32 idx = 0; idx < source->GetGenericConstraintNum(); ++idx) {
        TypeInfo* constraint = source->GetGenericConstraint(idx);
        if (constraint != nullptr && constraint->IsSubType(target)) {
            return true;
        }
    }
    return false;
}
} // namespace

bool TypeInfo::IsSubType(TypeInfo* typeInfo)
{
    if (UNLIKELY(typeInfo == nullptr)) {
        return false;
    }
#ifdef CJCJ_SELFHOST_LOADER
    const bool result = _CN9rt_loader23loaderTypeInfoIsSubTypeHmm(
        reinterpret_cast<U64>(this), reinterpret_cast<U64>(typeInfo)) != 0;
    // The loader leaf only sees already-published fixed ExtensionData. A
    // false result can still mean that the C++ resolver has to materialize an
    // extension-backed interface (for example Random <: RandomSource) or walk
    // an inherited interface chain. Keep the pure leaf as the hit fast path,
    // but do not turn an unresolved miss into a false subtype answer.
    if (!result || g_genericCallbackDepth != 0 || IsGenericTypeInfo() || typeInfo->IsGenericTypeInfo()) {
        return IsSubTypeSlow(typeInfo);
    }
    return result;
#else
#if defined(MRT_HAS_TYPEINFO_LOOKUP_CACHE)
    const int cached = LookupSubTypeWithFallback(this, typeInfo);
    if (LIKELY(cached >= 0)) {
        return cached != 0;
    }
    const U64 lookupEpoch = TypeInfoLookupCache::Epoch();
    const bool result = IsSubTypeSlow(typeInfo);
    // An answer computed while this thread resolves MTable state or creates a
    // generic TypeInfo can be partial; it is returned but not remembered.
    if (!TypeInfoLookupCache::InConstruction()) {
        TypeInfoLookupCache::FillSubType(this, typeInfo, result, lookupEpoch);
    }
    return result;
#else
    return IsSubTypeSlow(typeInfo);
#endif
#endif
}

ATTR_NO_INLINE bool TypeInfo::IsSubTypeSlow(TypeInfo* typeInfo)
{
    MRT_TYPEINFO_LOOKUP_SLOW_PATH(SUBTYPE);
    // Keep the metadata graph walk under one admission scope.  GetUUID and
    // recursive IsSubType calls are already guarded individually, but their
    // thread-local nesting makes those inner scopes cheap once this outer
    // scope protects the complete traversal.
    //
    // The same TypeInfo is trivially a subtype of itself, so the identity test
    // needs no UUID. A non-zero uuid is written once, under tiMutex, by
    // TypeInfoManager::AddTypeInfo and never changes afterwards, so the target
    // UUID is read (and lazily assigned) once and reused by the superclass walk
    // below instead of being reloaded and zero-tested at every level.
    if (this == typeInfo) {
        return true;
    }
    ElfUnloadQuiescence::ReadScope reader;
    // Open generic descriptors do not have the concrete TypeInfo layout.
    if (IsGeneric()) {
        return IsOpenGenericSubType(reinterpret_cast<GenericTypeInfo*>(this), typeInfo);
    }
    // An open generic target has no concrete UUID. Nothing is still a subtype of it.
    if (typeInfo->IsGeneric()) {
        return IsNothing();
    }
    const U32 targetUUID = typeInfo->GetUUIDInReadScope();
    // Acquires this type's UUID before any read of its super (IsSuperReady).
    // The superclass walk below does the same at every level.
    if (GetUUIDInReadScope() == targetUUID || IsNothing()) {
        return true;
    }
    if ((IsTuple() && typeInfo->IsTuple()) && (GetFieldNum() == typeInfo->GetFieldNum())) {
        for (U16 idx = 0; idx < GetFieldNum(); ++idx) {
            if (!IsVariantSubType(GetFieldType(idx), typeInfo->GetFieldType(idx))) {
                return false;
            }
        }
        return true;
    } else if (typeInfo->IsFunc()) {
        return IsFunctionSubType(this, typeInfo);
    } else if (IsClass() && typeInfo->IsClass()) {
        TypeInfo* super = GetSuperTypeInfo();
        // closure instance's super class store the func type,
        // means super class is func type, then this is func type too.
        if (super != nullptr && super->IsFunc()) {
            return false;
        }
        TypeInfo* objectTi = TypeInfoManager::GetTypeInfoManager().GetObjectTypeInfo();
        CHECK(objectTi != nullptr);
        if (typeInfo == objectTi) {
            // Reference-backed enums still follow enum subtyping rules.
            return !IsTempEnum();
        }
        while (super != nullptr) {
            if (super->GetUUIDInReadScope() == targetUUID) {
                return true;
            }
            super = super->GetSuperTypeInfo();
        }
        return false;
    } else if (typeInfo->IsInterface()) {
        if (IsTempEnum() && GetSuperTypeInfo()) {
            return GetSuperTypeInfo()->IsSubType(typeInfo);
        }
        // All types are subtypes of the Any type.
        if (typeInfo == TypeInfoManager::GetTypeInfoManager().GetAnyTypeInfo()) {
            return true;
        }
        bool isSubType = FindExtensionData(typeInfo, true) != nullptr;
        return isSubType;
    }
    return false;
}

bool TypeInfo::IsSubTypeSlowForLoader(TypeInfo* typeInfo)
{
    return IsSubTypeSlow(typeInfo);
}

#ifndef CJCJ_SELFHOST_LOADER
void ReflectInfo::SetFieldNames(FieldNames* fieldNames)
{
    fieldNamesOffset.refOffset = reinterpret_cast<Uptr>(fieldNames) - reinterpret_cast<Uptr>(&fieldNamesOffset);
}

void ReflectInfo::SetInstanceMethodInfo(U32 idx, MethodInfo* methodInfo)
{
    Uptr baseAddr = GetBaseAddr();
    baseAddr += instanceFieldInfoCnt * sizeof(DataRefOffset64<InstanceFieldInfo>);
    baseAddr += staticFieldInfoCnt * sizeof(DataRefOffset64<StaticFieldInfo>);
    baseAddr += idx * sizeof(DataRefOffset64<MethodInfo>);
    I64* addr = reinterpret_cast<I64*>(baseAddr);
    *addr = reinterpret_cast<Uptr>(methodInfo) - reinterpret_cast<Uptr>(addr);
}

void ReflectInfo::SetStaticMethodInfo(U32 idx, MethodInfo* methodInfo)
{
    Uptr baseAddr = GetBaseAddr();
    baseAddr += instanceFieldInfoCnt * sizeof(DataRefOffset64<InstanceFieldInfo>);
    baseAddr += staticFieldInfoCnt * sizeof(DataRefOffset64<StaticFieldInfo>);
    baseAddr += instanceMethodCnt * sizeof(DataRefOffset64<MethodInfo>);
    baseAddr += idx * sizeof(DataRefOffset64<MethodInfo>);
    I64* addr = reinterpret_cast<I64*>(baseAddr);
    *addr = reinterpret_cast<Uptr>(methodInfo) - reinterpret_cast<Uptr>(addr);
}

char* ReflectInfo::GetFieldName(U32 idx) const
{
    FieldNames* fieldNames = fieldNamesOffset.GetDataRef();
    Uptr baseAddr = reinterpret_cast<Uptr>(fieldNames) + sizeof(void*) * idx;
    I64 offset = fieldNames->fieldNameOffset[idx];
    Uptr fieldNameAddr = baseAddr + offset;
    return reinterpret_cast<char*>(fieldNameAddr);
}

StaticFieldInfo* ReflectInfo::GetStaticFieldInfo(U32 index)
{
    Uptr baseAddr = GetBaseAddr();
    baseAddr += instanceFieldInfoCnt * sizeof(DataRefOffset64<InstanceFieldInfo>);
    baseAddr += index * sizeof(DataRefOffset64<StaticFieldInfo>);
    return reinterpret_cast<DataRefOffset64<StaticFieldInfo>*>(baseAddr)->GetDataRef();
}

MethodInfo* ReflectInfo::GetInstanceMethodInfo(U32 index) const
{
    Uptr baseAddr = GetBaseAddr();
    baseAddr += instanceFieldInfoCnt * sizeof(DataRefOffset64<InstanceFieldInfo>);
    baseAddr += staticFieldInfoCnt * sizeof(DataRefOffset64<StaticFieldInfo>);
    baseAddr += index * sizeof(DataRefOffset64<MethodInfo>);
    return reinterpret_cast<DataRefOffset64<MethodInfo>*>(baseAddr)->GetDataRef();
}

MethodInfo* ReflectInfo::GetStaticMethodInfo(U32 index)
{
    Uptr baseAddr = GetBaseAddr();
    baseAddr += instanceFieldInfoCnt * sizeof(DataRefOffset64<InstanceFieldInfo>);
    baseAddr += staticFieldInfoCnt * sizeof(DataRefOffset64<StaticFieldInfo>);
    baseAddr += instanceMethodCnt * sizeof(DataRefOffset64<MethodInfo>);
    baseAddr += index * sizeof(DataRefOffset64<MethodInfo>);
    return reinterpret_cast<DataRefOffset64<MethodInfo>*>(baseAddr)->GetDataRef();
}

static U8 GetReflectVersionFromModifier(U32 modifier)
{
    U8 version = 0;
    if (modifier & MODIFIER_REFLECT_VER_BIT1) {
        version |= 1;
    }
    if (modifier & MODIFIER_REFLECT_VER_BIT2) {
        version |= 2;
    }
    if (modifier & MODIFIER_REFLECT_VER_BIT3) {
        version |= 4;
    }
    return version;
}

U8 ReflectInfo::GetReflectVersion() const
{
    return GetReflectVersionFromModifier(GetModifier());
}

U8 EnumInfo::GetReflectVersion() const
{
    return GetReflectVersionFromModifier(GetModifier());
}
#endif

static void* GetAnnotations(Uptr annotationMethod, TypeInfo* arrayTi)
{
    HandleMark handleMark(*Mutator::GetMutator());
    CHECK_DETAIL(arrayTi != nullptr, "arrayTi is nullptr");
    U32 size = arrayTi->GetInstanceSize();
    MSize objSize = MRT_ALIGN(size + TYPEINFO_PTR_SIZE, TYPEINFO_PTR_SIZE);
    MObject* obj = ObjectManager::NewObject(arrayTi, objSize, AllocType::MOVEABLE_OBJECT);
    if (obj == nullptr) {
        ExceptionManager::OutOfMemory();
        return nullptr;
    }
    if (annotationMethod == 0) {
        return obj;
    }
    Handle objectHandle(Mutator::GetMutator(), obj);
    ArgValue values;
    uintptr_t structRet[ARRAY_STRUCT_SIZE];
    values.AddReference(as_abi_ref_slot(structRet));
    uintptr_t threadData = MapleRuntime::MRT_GetThreadLocalData();
#if defined(__aarch64__)
    ApplyCangjieMethodStub(values.GetData(), reinterpret_cast<void*>(values.GetStackSize()),
        reinterpret_cast<void*>(annotationMethod), reinterpret_cast<void*>(threadData), structRet);
#else
    ApplyCangjieMethodStub(values.GetData(), values.GetStackSize(), annotationMethod, threadData);
#endif
    obj = static_cast<MObject*>(objectHandle());
    HeapAccess<>::value_copy(ValuePayload(reinterpret_cast<std::byte*>(structRet), size),
        ValuePayload(reinterpret_cast<std::byte*>(obj) + TYPEINFO_PTR_SIZE, size, obj, reinterpret_cast<std::byte*>(obj) + TYPEINFO_PTR_SIZE));
    return obj;
}

#ifndef CJCJ_SELFHOST_LOADER
bool TypeInfo::ReflectIsEnable() const { return static_cast<bool>(flag & FLAG_REFLECTION); }

bool TypeTemplate::ReflectIsEnable() const { return static_cast<bool>(flag & FLAG_REFLECTION); }

bool TypeTemplate::IsEnumCtor() const
{
    if (!IsEnum() && !IsTempEnum()) {
        return false;
    }
    // Reflection-disabled enum constructors omit Reflection metadata (enumInfo == nullptr),
    // while reflection-enabled enum constructors with EnumCtorReflectInfo set MODIFIER_ENUM_CTOR.
    return enumInfo == nullptr || static_cast<bool>(enumInfo->GetModifier() & MODIFIER_ENUM_CTOR);
}
#endif

void* ReflectInfo::GetAnnotations(TypeInfo* arrayTi)
{
    return MapleRuntime::GetAnnotations(annotationMethod, arrayTi);
}

#ifndef CJCJ_SELFHOST_LOADER
U32 TypeInfo::GetModifier() const
{
    // Open generic descriptors do not contain the fields read below.
    if (IsGeneric()) {
        return MODIFIER_INVALID;
    }
    if ((IsGenericTypeInfo() && !GetSourceGeneric()->ReflectIsEnable()) || !ReflectIsEnable()) {
        return MODIFIER_INVALID;
    }
    if (IsEnum()) {
        return enumInfo != nullptr ? enumInfo->GetModifier() : MODIFIER_INVALID;
    } else {
        ReflectInfo* reflectInfo = GetReflectInfo();
        return reflectInfo != nullptr ? reflectInfo->GetModifier() : MODIFIER_INVALID;
    }
}
bool TypeInfo::IsEnumCtor() const
{
    if (!IsEnum() && !IsTempEnum()) {
        return false;
    }
    if (GetSuperTypeInfo() == nullptr) {
        return false;
    }
    // Reflection-disabled enum constructors omit Reflection metadata (enumInfo == nullptr),
    // while reflection-enabled enum constructors with EnumCtorReflectInfo set MODIFIER_ENUM_CTOR.
    return enumInfo == nullptr || static_cast<bool>(enumInfo->GetModifier() & MODIFIER_ENUM_CTOR);
}
#endif

#ifndef CJCJ_SELFHOST_LOADER
bool TypeInfo::IsOptionLikeRefEnum()
{
    if (!IsEnum() && !IsTempEnum()) {
        return false;
    }
    EnumInfo* enumInfo = GetEnumInfo();
    if (IsEnumCtor()) {
        TypeInfo* super = GetSuperTypeInfo();
        enumInfo = super != nullptr ? super->GetEnumInfo() : nullptr;
    }
    if (enumInfo == nullptr || !enumInfo->IsEnumKind2()) {
        return false;
    }
    TypeInfo* firstField = GetFieldType(0);
    if (firstField != nullptr && !firstField->IsBool()) {
        return true;
    }
    return false;
}

bool TypeInfo::IsZeroSizedEnum()
{
    if (!IsEnum() && !IsTempEnum()) {
        return false;
    }
    if (IsEnumCtor()) {
        return GetInstanceSize() == 0;
    }
    EnumInfo* enumInfo = GetEnumInfo();
    if (enumInfo == nullptr || !enumInfo->IsEnumKind0()) {
        return false;
    }
    U32 ctorNum = enumInfo->GetNumOfEnumCtor();
    if (ctorNum != 1) {
        return false;
    }
    TypeInfo* ctorTypeInfo = enumInfo->GetCtorTypeInfo(0);
    if (ctorTypeInfo != nullptr && ctorTypeInfo->GetInstanceSize() == 0) {
        return true;
    }
    return false;
}
#endif

bool TypeInfo::IsOptionLikeUnassociatedCtor()
{
    if (!IsEnumCtor()) {
        return false;
    }
    TypeInfo* super = GetSuperTypeInfo();
    EnumInfo* enumInfo = super != nullptr ? super->GetEnumInfo() : nullptr;
    if (enumInfo == nullptr || !enumInfo->IsEnumKind2()) {
        return false;
    }
    U32 num = enumInfo->GetNumOfEnumCtor();
    bool isBareNone = false;
    bool hasPrefixedUnassociatedCtor = false;
    for (U32 idx = 0; idx < num; idx++) {
        TypeInfo* ctorTi = enumInfo->GetCtorTypeInfo(idx);
        EnumCtorInfo* ctor = enumInfo->GetEnumCtor(idx);
        if (ctorTi == nullptr || ctor == nullptr || ctor->GetName() == nullptr) {
            continue;
        }
        CString ctorName = CString(ctor->GetName());
        if (ctorTi->GetUUID() == GetUUID()) {
            // N$_ explicitly marks an unassociated constructor.
            if (ctorName.StartWith("N$_")) {
                return true;
            }
            isBareNone = ctorName == CString("None");
        } else if (ctorName.StartWith("N$_")) {
            hasPrefixedUnassociatedCtor = true;
        }
    }
    // Core Option uses a bare None for both reference and value payloads.
    // Other option-like enums mark their unassociated constructor with N$_,
    // so a bare None alongside that marker must be an associated constructor.
    return isBareNone && !hasPrefixedUnassociatedCtor;
}

bool TypeInfo::IsEnumKind0()
{
    if (!IsEnum() && !IsTempEnum()) {
        return false;
    }
    EnumInfo* enumInfo = nullptr;
    if (IsEnumCtor()) {
        TypeInfo* super = GetSuperTypeInfo();
        enumInfo = super != nullptr ? super->GetEnumInfo() : nullptr;
    } else {
        enumInfo = GetEnumInfo();
    }
    if (enumInfo == nullptr) {
        return false;
    }
    return enumInfo->IsEnumKind0();
}

bool TypeInfo::IsEnumKind1()
{
    if (!IsEnum() && !IsTempEnum()) {
        return false;
    }
    EnumInfo* enumInfo = nullptr;
    if (IsEnumCtor()) {
        TypeInfo* super = GetSuperTypeInfo();
        enumInfo = super != nullptr ? super->GetEnumInfo() : nullptr;
    } else {
        enumInfo = GetEnumInfo();
    }
    if (enumInfo == nullptr) {
        return false;
    }
    return enumInfo->IsEnumKind1();
}

#ifndef CJCJ_SELFHOST_LOADER
U32 TypeInfo::GetNumOfInstanceFieldInfos()
{
    if ((IsGenericTypeInfo() && !GetSourceGeneric()->ReflectIsEnable()) || !ReflectIsEnable()) {
        return 0;
    }
    if (IsGenericTypeInfo()) {
        return GetSourceGeneric()->GetReflectInfo()->GetNumOfInstanceFieldInfos();
    }
    return GetReflectInfo()->GetNumOfInstanceFieldInfos();
}

InstanceFieldInfo* TypeInfo::GetInstanceFieldInfo(U32 index)
{
    if (IsGenericTypeInfo()) {
        return GetSourceGeneric()->GetReflectInfo()->GetInstanceFieldInfo(index);
    }
    return GetReflectInfo()->GetInstanceFieldInfo(index);
}

U32 TypeInfo::GetNumOfStaticFieldInfos()
{
    if ((IsGenericTypeInfo() && !GetSourceGeneric()->ReflectIsEnable()) || !ReflectIsEnable()) {
        return 0;
    }
    if (IsGenericTypeInfo()) {
        return GetSourceGeneric()->GetReflectInfo()->GetNumOfStaticFieldInfos();
    }
    return GetReflectInfo()->GetNumOfStaticFieldInfos();
}

U32 TypeInfo::GetNumOfInstanceMethodInfos()
{
    if ((IsGenericTypeInfo() && !GetSourceGeneric()->ReflectIsEnable()) || !ReflectIsEnable()) {
        return 0;
    }
    if (IsEnum() || IsTempEnum()) {
        return GetEnumInfo()->GetNumOfInstanceMethodInfos();
    }
    return GetReflectInfo()->GetNumOfInstanceMethodInfos();
}

U32 TypeInfo::GetNumOfStaticMethodInfos()
{
    if ((IsGenericTypeInfo() && !GetSourceGeneric()->ReflectIsEnable()) || !ReflectIsEnable()) {
        return 0;
    }
    if (IsEnum() || IsTempEnum()) {
        return GetEnumInfo()->GetNumOfStaticMethodInfos();
    }
    return GetReflectInfo()->GetNumOfStaticMethodInfos();
}

InstanceFieldInfo* ReflectInfo::GetInstanceFieldInfo(U32 index)
{
    Uptr baseAddr = GetBaseAddr();
    baseAddr += index * sizeof(DataRefOffset64<InstanceFieldInfo>);
    return reinterpret_cast<DataRefOffset64<InstanceFieldInfo>*>(baseAddr)->GetDataRef();
}

StaticFieldInfo* TypeInfo::GetStaticFieldInfo(U32 index)
{
    if (IsGenericTypeInfo()) {
        return GetSourceGeneric()->GetReflectInfo()->GetStaticFieldInfo(index);
    }
    return GetReflectInfo()->GetStaticFieldInfo(index);
}

MethodInfo* TypeInfo::GetInstanceMethodInfo(U32 index)
{
    if (IsEnum() || IsTempEnum()) {
        return GetEnumInfo()->GetInstanceMethodInfo(index);
    }
    return GetReflectInfo()->GetInstanceMethodInfo(index);
}

MethodInfo* TypeInfo::GetStaticMethodInfo(U32 index)
{
    if (IsEnum() || IsTempEnum()) {
        return GetEnumInfo()->GetStaticMethodInfo(index);
    }
    return GetReflectInfo()->GetStaticMethodInfo(index);
}
#endif

U32 TypeInfo::GetNumOfEnumCtor()
{
    CHECK_DETAIL(IsEnum() || IsTempEnum(), "To get the number of constructors, but the type is not Enum.");
    if ((IsGenericTypeInfo() && !GetSourceGeneric()->ReflectIsEnable()) || !ReflectIsEnable()) {
        return 0;
    }
    EnumInfo* ei = GetEnumInfo();
    return ei != nullptr ? ei->GetNumOfEnumCtor() : 0;
}

EnumCtorInfo* TypeInfo::GetEnumCtor(U32 idx)
{
    CHECK_DETAIL(IsEnum() || IsTempEnum(), "To get the Enum's constructor, but the type is not Enum.");
    EnumInfo* ei = GetEnumInfo();
    return ei != nullptr ? ei->GetEnumCtor(idx) : nullptr;
}

void* TypeInfo::GetAnnotations(TypeInfo* arrayTi)
{
    if ((IsGenericTypeInfo() && !GetSourceGeneric()->ReflectIsEnable()) || !ReflectIsEnable()) {
        // reflect is not enabled, return empty array.
        return MapleRuntime::GetAnnotations(0, arrayTi);
    }
    if (IsEnum() || IsTempEnum()) {
        if (!IsEnumCtor()) {
            EnumInfo* ei = GetEnumInfo();
            return ei != nullptr ? ei->GetAnnotations(arrayTi) : MapleRuntime::GetAnnotations(0, arrayTi);
        }
        TypeInfo* super = GetSuperTypeInfo();
        EnumInfo* ei = super != nullptr ? super->GetEnumInfo() : nullptr;
        if (ei == nullptr) {
            return MapleRuntime::GetAnnotations(0, arrayTi);
        }
        if (ei->GetReflectVersion() < 2) {
            // Versions earlier than 2 do not support getting enum constructor's annotations.
            return MapleRuntime::GetAnnotations(0, arrayTi);
        }
        U32 num = ei->GetNumOfEnumCtor();
        if (IsGenericTypeInfo()) {
            TypeTemplate* sourceGeneric = super->GetSourceGeneric();
            EnumInfo* sourceEi = sourceGeneric != nullptr ? sourceGeneric->GetEnumInfo() : nullptr;
            if (sourceEi == nullptr) {
                return MapleRuntime::GetAnnotations(0, arrayTi);
            }
            for (U32 idx = 0; idx < num; idx++) {
                TypeInfo* ctorTi = ei->GetCtorTypeInfo(idx);
                if (ctorTi != nullptr && ctorTi->GetUUID() == GetUUID()) {
                    return sourceEi->GetCtorAnnotations(idx, arrayTi);
                }
            }
            return MapleRuntime::GetAnnotations(0, arrayTi);
        }
        for (U32 idx = 0; idx < num; idx++) {
            TypeInfo* ctorTi = ei->GetCtorTypeInfo(idx);
            if (ctorTi != nullptr && ctorTi->GetUUID() == GetUUID()) {
                return ei->GetCtorAnnotations(idx, arrayTi);
            }
        }
        return MapleRuntime::GetAnnotations(0, arrayTi);
    }
    return GetReflectInfo()->GetAnnotations(arrayTi);
}

#ifndef CJCJ_SELFHOST_LOADER
FuncRef TypeInfo::GetFinalizeMethod() const
{
    if (GetTypeArgNum() == 0) {
        return finalizerMethod;
    } else {
        return GetSourceGeneric()->GetFinalizeMethod();
    }
}
#endif

bool TypeInfo::NeedRefresh()
{
    // TypeInfo refresh is exclusively required for classes with type arguments.
    if (type != TypeKind::TYPE_KIND_CLASS || typeArgsNum == 0) {
        return false;
    }

    // For class:
    // 1) if this TypeInfo has the same number of fields with its TypeTemplate, it means no
    // need to be refreshed.
    if (GetFieldNum() == GetSourceGeneric()->GetFieldNum()) {
        return false;
    }
    // 2) if its TypeInfo does not set extension part bit, it may be compiled by previous SDK,
    // so always refresh the TypeInfo for correctness.
    if (!HasExtPart()) {
        return true;
    }
    // 3) if this TypeInfo does not have extension part, refresh the TypeInfo.
    auto typeExt = LoaderManager::GetInstance()->GetLoader()->GetTypeExt(this);
    if (typeExt == nullptr) {
        return true;
    }
    // 4) if its TypeInfo has extension part, but the first byte of content is `0`, it means the
    // TypeInfo needs to be refreshed.
    if (*reinterpret_cast<uint8_t*>(typeExt->content) == 0) {
        return true;
    }
    return false;
}

EnumCtorInfo* EnumInfo::GetEnumCtor(U32 idx) const
{
    CHECK(idx < GetNumOfEnumCtor());
    EnumCtorInfo* enumCtorInfo = enumDebugInfo.enumCtorInfos.GetDataRef();
    return enumCtorInfo + idx;
}

TypeInfo* EnumInfo::GetCtorTypeInfo(U32 idx) const
{
    CHECK(idx < GetNumOfEnumCtor());
    EnumCtorInfo* enumCtorInfo = GetEnumCtor(idx);
    return enumCtorInfo->GetTypeInfo();
}

EnumCtorInfo* EnumDebugInfo::GetEnumCtor(U32 idx) const
{
    CHECK(idx < enumCtorInfoCnt);
    EnumCtorInfo* enumCtorInfo = enumCtorInfos.GetDataRef();
    return enumCtorInfo + idx;
}

#ifndef CJCJ_SELFHOST_LOADER
void EnumDebugInfo::SetEnumCtors(void* ctors)
{
    enumCtorInfos.refOffset = reinterpret_cast<Uptr>(ctors) - reinterpret_cast<Uptr>(this);
}
#endif

void* EnumInfo::GetAnnotations(TypeInfo* arrayTi)
{
    return MapleRuntime::GetAnnotations(annotationMethod, arrayTi);
}

void* EnumInfo::GetCtorAnnotations(U32 idx, TypeInfo* arrayTi)
{
    return MapleRuntime::GetAnnotations(GetCtorAnnotationMethod(idx), arrayTi);
}

#ifndef CJCJ_SELFHOST_LOADER
MethodInfo* EnumInfo::GetInstanceMethodInfo(U32 index) const
{
    Uptr baseAddr = GetBaseAddr();
    baseAddr += index * sizeof(DataRefOffset64<MethodInfo>);
    return reinterpret_cast<DataRefOffset64<MethodInfo>*>(baseAddr)->GetDataRef();
}
MethodInfo* EnumInfo::GetStaticMethodInfo(U32 index)
{
    Uptr baseAddr = GetBaseAddr();
    baseAddr += instanceMethodCnt * sizeof(DataRefOffset64<MethodInfo>);
    baseAddr += index * sizeof(DataRefOffset64<MethodInfo>);
    return reinterpret_cast<DataRefOffset64<MethodInfo>*>(baseAddr)->GetDataRef();
}
#endif

Uptr EnumInfo::GetCtorAnnotationMethod(U32 index) const
{
    CHECK(index < GetNumOfEnumCtor());
    Uptr baseAddr = GetBaseAddr();
    baseAddr += instanceMethodCnt * sizeof(DataRefOffset64<MethodInfo>);
    baseAddr += staticMethodCnt * sizeof(DataRefOffset64<MethodInfo>);
    baseAddr += index * sizeof(Uptr);
    return *reinterpret_cast<Uptr*>(baseAddr);
}

#ifndef CJCJ_SELFHOST_LOADER
void EnumInfo::SetInstanceMethodInfo(U32 idx, MethodInfo* methodInfo)
{
    Uptr baseAddr = GetBaseAddr();
    baseAddr += idx * sizeof(DataRefOffset64<MethodInfo>);
    I64* addr = reinterpret_cast<I64*>(baseAddr);
    *addr = reinterpret_cast<Uptr>(methodInfo) - reinterpret_cast<Uptr>(addr);
}

void EnumInfo::SetStaticMethodInfo(U32 idx, MethodInfo* methodInfo)
{
    Uptr baseAddr = GetBaseAddr();
    baseAddr += instanceMethodCnt * sizeof(DataRefOffset64<MethodInfo>);
    baseAddr += idx * sizeof(DataRefOffset64<MethodInfo>);
    I64* addr = reinterpret_cast<I64*>(baseAddr);
    *addr = reinterpret_cast<Uptr>(methodInfo) - reinterpret_cast<Uptr>(addr);
}
#endif
void EnumCtorInfo::SetName(const char* pName)
{
    name.refOffset = reinterpret_cast<Uptr>(pName) - reinterpret_cast<Uptr>(this);
}

#ifdef INTERPRETER_ENABLED
struct GCTibLayoutCheck {
    // GCTib and DYN_GCTib are binary mirrors. Keep both standard-layout so
    // every named union member below can be checked with offsetof.
    static void CheckInterpreterMirror()
    {
        static_assert(std::is_standard_layout<GCTib>::value,
            "GCTib must remain standard-layout for mirror offset checks");
        static_assert(std::is_standard_layout<DYN_GCTib>::value,
            "DYN_GCTib must remain standard-layout for mirror offset checks");
        static_assert(sizeof(DYN_GCTib) == sizeof(GCTib), "DYN_GCTib size must match GCTib");
        static_assert(alignof(DYN_GCTib) == alignof(GCTib), "DYN_GCTib alignment must match GCTib");
        static_assert(__builtin_offsetof(DYN_GCTib, raw) == __builtin_offsetof(GCTib, tag),
            "raw/tag offset mismatch");
        static_assert(__builtin_offsetof(DYN_GCTib, raw) == __builtin_offsetof(GCTib, bitmap),
            "raw/bitmap offset mismatch");
        static_assert(__builtin_offsetof(DYN_GCTib, ptr) == __builtin_offsetof(GCTib, gctib),
            "ptr/gctib offset mismatch");
    }
};
#endif

struct ExtensionDataLayoutCheck {
    // ExtensionData is consumed by the pure-Cangjie rt_loader leaf. Keep its
    // packed ABI explicit even in non-interpreter production builds.
#if UINTPTR_MAX == UINT64_MAX
    static_assert(std::is_standard_layout<ExtensionData>::value,
        "ExtensionData must remain standard-layout for loader offset checks");
    static_assert(alignof(ExtensionData) == 4, "loader ExtensionData alignment");
    static_assert(offsetof(ExtensionData, argNum) == 0, "loader ExtensionData argNum");
    static_assert(offsetof(ExtensionData, isInterfaceTypeInfo) == 4,
        "loader ExtensionData isInterfaceTypeInfo");
    static_assert(offsetof(ExtensionData, flag) == 5, "loader ExtensionData flag");
    static_assert(offsetof(ExtensionData, funcTableSize) == 6, "loader ExtensionData funcTableSize");
    static_assert(offsetof(ExtensionData, tt) == 8, "loader ExtensionData target");
    static_assert(offsetof(ExtensionData, interfaceTypeInfo) == 16,
        "loader ExtensionData interfaceTypeInfo");
    static_assert(offsetof(ExtensionData, whereCondFn) == 24, "loader ExtensionData whereCondFn");
    static_assert(offsetof(ExtensionData, funcTable) == 32, "loader ExtensionData funcTable");
    static_assert(sizeof(ExtensionData) == 40, "loader ExtensionData size");
#endif

#ifdef INTERPRETER_ENABLED
    // ExtensionData and DYN_ExtensionData are binary mirrors. Keep both
    // standard-layout so every named field below can be checked with offsetof.
    static void CheckInterpreterMirror()
    {
        static_assert(std::is_standard_layout<ExtensionData>::value,
            "ExtensionData must remain standard-layout for mirror offset checks");
        static_assert(std::is_standard_layout<DYN_ExtensionData>::value,
            "DYN_ExtensionData must remain standard-layout for mirror offset checks");
        static_assert(sizeof(DYN_ExtensionData) == sizeof(ExtensionData),
            "DYN_ExtensionData size must match ExtensionData");
        static_assert(alignof(DYN_ExtensionData) == alignof(ExtensionData),
            "DYN_ExtensionData alignment must match ExtensionData");
        static_assert(__builtin_offsetof(DYN_ExtensionData, argNum) ==
                __builtin_offsetof(ExtensionData, argNum),
            "argNum offset mismatch");
        static_assert(__builtin_offsetof(DYN_ExtensionData, isInterfaceTypeInfo) ==
                __builtin_offsetof(ExtensionData, isInterfaceTypeInfo),
            "isInterfaceTypeInfo offset mismatch");
        static_assert(__builtin_offsetof(DYN_ExtensionData, flag) == __builtin_offsetof(ExtensionData, flag),
            "flag offset mismatch");
        static_assert(__builtin_offsetof(DYN_ExtensionData, funcTableSize) ==
                __builtin_offsetof(ExtensionData, funcTableSize),
            "funcTableSize offset mismatch");
        static_assert(__builtin_offsetof(DYN_ExtensionData, tt) == __builtin_offsetof(ExtensionData, tt),
            "tt offset mismatch");
        static_assert(__builtin_offsetof(DYN_ExtensionData, ti) == __builtin_offsetof(ExtensionData, ti),
            "ti offset mismatch");
        static_assert(__builtin_offsetof(DYN_ExtensionData, interfaceFn) ==
                __builtin_offsetof(ExtensionData, interfaceFn),
            "interfaceFn offset mismatch");
        static_assert(__builtin_offsetof(DYN_ExtensionData, interfaceTypeInfo) ==
                __builtin_offsetof(ExtensionData, interfaceTypeInfo),
            "interfaceTypeInfo offset mismatch");
        static_assert(__builtin_offsetof(DYN_ExtensionData, whereCondFn) ==
                __builtin_offsetof(ExtensionData, whereCondFn),
            "whereCondFn offset mismatch");
        static_assert(__builtin_offsetof(DYN_ExtensionData, funcTable) ==
                __builtin_offsetof(ExtensionData, funcTable),
            "funcTable offset mismatch");
    }
#endif
};

struct TypeInfoLayoutCheck {
    // AOT metadata producers use the order below. The runtime compiler checks the
    // physical layout; generate-runtime-layout.py derives both indices and offsets.
    // This is the 64-bit compiler ABI; ARM32 has a distinct pointer layout.
#if UINTPTR_MAX == UINT64_MAX
    static_assert(std::is_standard_layout<TypeInfo>::value,
        "TypeInfo must remain standard-layout for loader offset checks");
    static_assert(alignof(TypeInfo) == 8, "loader TypeInfo alignment");
    static_assert(offsetof(TypeInfo, typeInfoName) == 0, "compiler TypeInfo field typeInfoName");
    static_assert(offsetof(TypeInfo, type) == 8, "compiler TypeInfo field type");
    static_assert(offsetof(TypeInfo, flag) == 9, "compiler TypeInfo field flag");
    static_assert(offsetof(TypeInfo, fieldNum) == 10, "compiler TypeInfo field fieldNum");
    static_assert(offsetof(TypeInfo, instanceSize) == 12, "compiler TypeInfo field instanceSize");
    static_assert(offsetof(TypeInfo, gctib) == 16, "compiler TypeInfo field gctib");
    static_assert(offsetof(TypeInfo, uuid) == 24, "compiler TypeInfo field uuid");
    static_assert(offsetof(TypeInfo, align) == 28, "compiler TypeInfo field align");
    static_assert(offsetof(TypeInfo, typeArgsNum) == 29, "compiler TypeInfo field typeArgsNum");
    static_assert(offsetof(TypeInfo, validInheritNum) == 30, "compiler TypeInfo field validInheritNum");
    static_assert(offsetof(TypeInfo, fieldOffsets) == 32, "compiler TypeInfo field fieldOffsets");
    static_assert(offsetof(TypeInfo, sourceGeneric) == 40, "compiler TypeInfo field sourceGeneric");
    static_assert(offsetof(TypeInfo, typeArgs) == 48, "compiler TypeInfo field typeArgs");
    static_assert(offsetof(TypeInfo, fields) == 56, "compiler TypeInfo field fields");
    static_assert(offsetof(TypeInfo, superTypeInfo) == 64, "compiler TypeInfo field superTypeInfo");
    static_assert(offsetof(TypeInfo, vExtensionDataStart) == 72, "compiler TypeInfo field vExtensionDataStart");
    static_assert(offsetof(TypeInfo, mTableDesc) == 80, "compiler TypeInfo field mTableDesc");
    static_assert(offsetof(TypeInfo, reflectInfo) == 88, "compiler TypeInfo field reflectInfo");
    static_assert(sizeof(TypeInfo) == 96, "compiler layout TypeInfoSize");
#endif

#ifdef INTERPRETER_ENABLED
    // Static layout checks: DYN_TypeInfo is a binary mirror of TypeInfo.
    static void CheckInterpreterMirror()
    {
        static_assert(sizeof(DYN_TypeInfo) == sizeof(TypeInfo), "DYN_TypeInfo size must match TypeInfo");
        // Alignment was the one property of the mirror nothing here checked, and
        // it is declared in two files that must move together: TypeInfo carries
        // ATTR_PACKED in MClass.h, DYN_TypeInfo carries TYPE_INFO_ATTRS in the
        // public header Interpreter/RuntimeTypes.h. Raising one alone leaves
        // sizeof and every offset identical, so the checks below all pass while
        // the two structs disagree about where they may be placed.
        static_assert(alignof(DYN_TypeInfo) == alignof(TypeInfo),
            "DYN_TypeInfo alignment must match TypeInfo -- raise ATTR_PACKED in MClass.h and "
            "TYPE_INFO_ATTRS in include/Interpreter/RuntimeTypes.h together");
        // The collector treats a tip that is not 8-byte aligned as not-a-TypeInfo
        // (StateWord::ADDRESS_ALIGN_MASK, consumed at the colored-slot remapping path
        // and asserted fatally at Mutator.cpp:597 and :754). Declaring less than
        // that is what let the arena hand out addresses the collector rejects.
        static_assert(alignof(TypeInfo) >= StateWord::ADDRESS_ALIGN_MASK + 1,
            "TypeInfo declares weaker alignment than the collector requires of a tip");
        static_assert(__builtin_offsetof(DYN_TypeInfo, typeInfoName) == __builtin_offsetof(TypeInfo, typeInfoName),
            "typeInfoName offset mismatch");
        static_assert(
            __builtin_offsetof(DYN_TypeInfo, type) == __builtin_offsetof(TypeInfo, type), "type offset mismatch");
        static_assert(
            __builtin_offsetof(DYN_TypeInfo, flag) == __builtin_offsetof(TypeInfo, flag), "flag offset mismatch");
        static_assert(__builtin_offsetof(DYN_TypeInfo, fieldNum) == __builtin_offsetof(TypeInfo, fieldNum),
            "fieldNum offset mismatch");
        static_assert(__builtin_offsetof(DYN_TypeInfo, instanceSize) == __builtin_offsetof(TypeInfo, instanceSize),
            "instanceSize offset mismatch");
        static_assert(
            __builtin_offsetof(DYN_TypeInfo, gctib) == __builtin_offsetof(TypeInfo, gctib), "gctib offset mismatch");
        static_assert(
            __builtin_offsetof(DYN_TypeInfo, uuid) == __builtin_offsetof(TypeInfo, uuid), "uuid offset mismatch");
        static_assert(
            __builtin_offsetof(DYN_TypeInfo, align) == __builtin_offsetof(TypeInfo, align), "align offset mismatch");
        static_assert(__builtin_offsetof(DYN_TypeInfo, typeArgsNum) == __builtin_offsetof(TypeInfo, typeArgsNum),
            "typeArgsNum offset mismatch");
        static_assert(
            __builtin_offsetof(DYN_TypeInfo, validInheritNum) == __builtin_offsetof(TypeInfo, validInheritNum),
            "validInheritNum offset mismatch");
        static_assert(__builtin_offsetof(DYN_TypeInfo, fieldOffsets) == __builtin_offsetof(TypeInfo, fieldOffsets),
            "fieldOffsets offset mismatch");
        static_assert(
            __builtin_offsetof(DYN_TypeInfo, finalizerMethod) == __builtin_offsetof(TypeInfo, finalizerMethod),
            "finalizerMethod offset mismatch");
        static_assert(__builtin_offsetof(DYN_TypeInfo, typeArgs) == __builtin_offsetof(TypeInfo, typeArgs),
            "typeArgs offset mismatch");
        static_assert(
            __builtin_offsetof(DYN_TypeInfo, fields) == __builtin_offsetof(TypeInfo, fields), "fields offset mismatch");
        static_assert(__builtin_offsetof(DYN_TypeInfo, superTypeInfo) == __builtin_offsetof(TypeInfo, superTypeInfo),
            "superTypeInfo offset mismatch");
        static_assert(
            __builtin_offsetof(DYN_TypeInfo, vExtensionDataStart) == __builtin_offsetof(TypeInfo, vExtensionDataStart),
            "vExtensionDataStart offset mismatch");
        static_assert(__builtin_offsetof(DYN_TypeInfo, mTableDesc) == __builtin_offsetof(TypeInfo, mTableDesc),
            "mTableDesc offset mismatch");
        static_assert(__builtin_offsetof(DYN_TypeInfo, reflectOrDebugInfo) == __builtin_offsetof(TypeInfo, reflectInfo),
            "reflectInfo offset mismatch");
    }
#endif
};

} // namespace MapleRuntime
