// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.

// Per-thread TypeInfoLookupCache (ObjectModel/MClass.h): hit/miss per lookup
// kind and arity, positive and negative subtype answers, and the epoch guard
// that retires every entry when metadata changes. Building the runtime with
// MRT_BROKEN_TYPEINFO_CACHE_EPOCH (hits ignore the epoch) turns the
// *Epoch* tests red.

#include "gc_unittest.hpp"
#include "Cangjie.h"
#include "Interpreter/RuntimeTypes.h"
#include "ObjectModel/MClass.h"
#include "TypeInfoManager.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>

using namespace MapleRuntime;

#if defined(MRT_HAS_TYPEINFO_LOOKUP_CACHE) && defined(MRT_TESTABLE_INTERNALS)
namespace {
using Cache = TypeInfoLookupCache;

struct ScratchBlock {
    ScratchBlock() : block(static_cast<Cache::Block*>(std::calloc(1, sizeof(Cache::Block)))) {}
    ~ScratchBlock() { std::free(block); }
    Cache::Block* block;
};

// Distinct aligned identities. The cache compares keys and never dereferences them.
template <typename T>
T* FakeMeta(uintptr_t n)
{
    return reinterpret_cast<T*>(uintptr_t { 0x7f0000100000 } + n * 0x40);
}

// TypeTemplate is compiler-emitted metadata with a deleted constructor; this
// mirrors its layout for a native product-path call, as test_typeinfo_arena does.
struct TemplateLayout {
    const char* name;
    I8 type;
    I8 flag;
    U16 fieldNum;
    U16 typeArgsNum;
    std::atomic<U16> uuid;
    const GenericFunc* fieldFns;
    GenericFunc superFn;
    FuncRef finalizerMethod;
    ReflectInfo* reflectInfo;
    ExtensionData** vExtensionDataStart;
    U16 validInheritNum;
};
static_assert(sizeof(TemplateLayout) == sizeof(TypeTemplate));

TypeInfo* FirstArgument(TypeInfo** args) { return args[0]; }

TypeTemplate* MakeRawArrayTemplate(void* storage, const char* name, U16 uuid, const GenericFunc* fieldFns)
{
    std::memset(storage, 0, sizeof(TemplateLayout));
    auto* layout = reinterpret_cast<TemplateLayout*>(storage);
    layout->name = name;
    layout->type = TypeKind::TYPE_KIND_RAWARRAY;
    layout->typeArgsNum = 1;
    layout->uuid.store(uuid, std::memory_order_relaxed);
    layout->fieldFns = fieldFns;
    return reinterpret_cast<TypeTemplate*>(storage);
}

void InitScalar(DYN_TypeInfo& type, const char* name, U32 uuid)
{
    type.typeInfoName = name;
    type.type = TypeKind::TYPE_KIND_INT64;
    type.instanceSize = sizeof(int64_t);
    type.align = sizeof(int64_t);
    type.uuid = uuid;
}
} // namespace

GC_TEST(TypeInfoLookupCache, GenericHitAndMissPerArity)
{
    ScratchBlock scratch;
    Cache::Block& block = *scratch.block;
    constexpr U64 epoch = 7;
    TypeTemplate* tt = FakeMeta<TypeTemplate>(1);
    TypeInfo* a = FakeMeta<TypeInfo>(2);
    TypeInfo* b = FakeMeta<TypeInfo>(3);
    TypeInfo* c = FakeMeta<TypeInfo>(4);
    TypeInfo* d = FakeMeta<TypeInfo>(5);
    TypeInfo* one[] = { a };
    TypeInfo* two[] = { a, b };
    TypeInfo* three[] = { a, b, c };
    TypeInfo* four[] = { a, b, c, d };
    TypeInfo* swapped[] = { b, a };

    GC_EXPECT_TRUE(Cache::FindGeneric(block, epoch, tt, 1, one) == nullptr);
    Cache::StoreGeneric(block, epoch, tt, 1, one, FakeMeta<TypeInfo>(11));
    GC_EXPECT_TRUE(Cache::FindGeneric(block, epoch, tt, 1, one) == FakeMeta<TypeInfo>(11));
    GC_EXPECT_TRUE(Cache::FindGeneric(block, epoch, tt, 0, one) == nullptr);
    GC_EXPECT_TRUE(Cache::FindGeneric(block, epoch, FakeMeta<TypeTemplate>(9), 1, one) == nullptr);

    Cache::StoreGeneric(block, epoch, tt, 2, two, FakeMeta<TypeInfo>(12));
    GC_EXPECT_TRUE(Cache::FindGeneric(block, epoch, tt, 2, two) == FakeMeta<TypeInfo>(12));
    GC_EXPECT_TRUE(Cache::FindGeneric(block, epoch, tt, 2, swapped) == nullptr);

    Cache::StoreGeneric(block, epoch, tt, 3, three, FakeMeta<TypeInfo>(13));
    GC_EXPECT_TRUE(Cache::FindGeneric(block, epoch, tt, 3, three) == FakeMeta<TypeInfo>(13));
    GC_EXPECT_TRUE(Cache::FindGeneric(block, epoch, tt, 2, three) != FakeMeta<TypeInfo>(13));

    // More than MAX_GENERIC_ARGS arguments is never cached.
    Cache::StoreGeneric(block, epoch, tt, 4, four, FakeMeta<TypeInfo>(14));
    GC_EXPECT_TRUE(Cache::FindGeneric(block, epoch, tt, 4, four) == nullptr);
}

GC_TEST(TypeInfoLookupCache, TableOuterAndSubTypeHitAndMiss)
{
    ScratchBlock scratch;
    Cache::Block& block = *scratch.block;
    constexpr U64 epoch = 7;
    TypeInfo* receiver = FakeMeta<TypeInfo>(21);
    TypeInfo* itf = FakeMeta<TypeInfo>(22);
    TypeInfo* otherItf = FakeMeta<TypeInfo>(23);
    FuncPtr* table = FakeMeta<FuncPtr>(24);

    GC_EXPECT_TRUE(Cache::FindMTable(block, epoch, receiver, itf) == nullptr);
    Cache::StoreMTable(block, epoch, receiver, itf, table);
    GC_EXPECT_TRUE(Cache::FindMTable(block, epoch, receiver, itf) == table);
    GC_EXPECT_TRUE(Cache::FindMTable(block, epoch, receiver, otherItf) == nullptr);
    GC_EXPECT_TRUE(Cache::FindMTable(block, epoch, itf, receiver) == nullptr);

    Cache::StoreOuter(block, epoch, receiver, itf, 3, FakeMeta<TypeInfo>(25));
    GC_EXPECT_TRUE(Cache::FindOuter(block, epoch, receiver, itf, 3) == FakeMeta<TypeInfo>(25));
    GC_EXPECT_TRUE(Cache::FindOuter(block, epoch, receiver, itf, 4) == nullptr);
    GC_EXPECT_TRUE(Cache::FindOuter(block, epoch, receiver, otherItf, 3) == nullptr);

    GC_EXPECT_EQ(Cache::FindSubType(block, epoch, receiver, itf), -1);
    Cache::StoreSubType(block, epoch, receiver, itf, true);
    Cache::StoreSubType(block, epoch, receiver, otherItf, false);
    GC_EXPECT_EQ(Cache::FindSubType(block, epoch, receiver, itf), 1);
    GC_EXPECT_EQ(Cache::FindSubType(block, epoch, receiver, otherItf), 0);
    GC_EXPECT_EQ(Cache::FindSubType(block, epoch, itf, receiver), -1);
}

GC_TEST(TypeInfoLookupCache, StaleEpochNeverHits)
{
    ScratchBlock scratch;
    Cache::Block& block = *scratch.block;
    constexpr U64 filled = 7;
    constexpr U64 later = 8;
    TypeTemplate* tt = FakeMeta<TypeTemplate>(31);
    TypeInfo* receiver = FakeMeta<TypeInfo>(32);
    TypeInfo* itf = FakeMeta<TypeInfo>(33);
    TypeInfo* args[] = { receiver, itf };
    Cache::StoreGeneric(block, filled, tt, 2, args, FakeMeta<TypeInfo>(34));
    Cache::StoreMTable(block, filled, receiver, itf, FakeMeta<FuncPtr>(35));
    Cache::StoreOuter(block, filled, receiver, itf, 1, FakeMeta<TypeInfo>(36));
    Cache::StoreSubType(block, filled, receiver, itf, false);

    GC_EXPECT_TRUE(Cache::FindGeneric(block, filled, tt, 2, args) == FakeMeta<TypeInfo>(34));
    GC_EXPECT_TRUE(Cache::FindMTable(block, filled, receiver, itf) == FakeMeta<FuncPtr>(35));
    GC_EXPECT_TRUE(Cache::FindOuter(block, filled, receiver, itf, 1) == FakeMeta<TypeInfo>(36));
    GC_EXPECT_EQ(Cache::FindSubType(block, filled, receiver, itf), 0);

    GC_EXPECT_TRUE(Cache::FindGeneric(block, later, tt, 2, args) == nullptr);
    GC_EXPECT_TRUE(Cache::FindMTable(block, later, receiver, itf) == nullptr);
    GC_EXPECT_TRUE(Cache::FindOuter(block, later, receiver, itf, 1) == nullptr);
    GC_EXPECT_EQ(Cache::FindSubType(block, later, receiver, itf), -1);
}

GC_TEST(TypeInfoLookupCache, ThreadCacheEpochAdvanceRetiresEntries)
{
    TypeTemplate* tt = FakeMeta<TypeTemplate>(41);
    TypeInfo* receiver = FakeMeta<TypeInfo>(42);
    TypeInfo* itf = FakeMeta<TypeInfo>(43);
    TypeInfo* args[] = { receiver };
    FuncPtr* table = FakeMeta<FuncPtr>(44);
    TypeInfo* outer = FakeMeta<TypeInfo>(45);

    const U64 sampled = Cache::Epoch();
    Cache::FillGeneric(tt, 1, args, outer, sampled);
    Cache::FillMTable(receiver, itf, table, sampled);
    Cache::FillOuter(receiver, itf, 2, outer, sampled);
    Cache::FillSubType(receiver, itf, true, sampled);
    GC_EXPECT_TRUE(Cache::LookupGeneric(tt, 1, args) == outer);
    GC_EXPECT_TRUE(Cache::LookupMTable(receiver, itf) == table);
    GC_EXPECT_TRUE(Cache::LookupOuter(receiver, itf, 2) == outer);
    GC_EXPECT_EQ(Cache::LookupSubType(receiver, itf), 1);

    Cache::Advance();
    GC_EXPECT_TRUE(Cache::LookupGeneric(tt, 1, args) == nullptr);
    GC_EXPECT_TRUE(Cache::LookupMTable(receiver, itf) == nullptr);
    GC_EXPECT_TRUE(Cache::LookupOuter(receiver, itf, 2) == nullptr);
    GC_EXPECT_EQ(Cache::LookupSubType(receiver, itf), -1);

    // A value computed before the advance (filled with the old sample) is rejected.
    Cache::FillMTable(receiver, itf, table, sampled);
    GC_EXPECT_TRUE(Cache::LookupMTable(receiver, itf) == nullptr);
    Cache::FillMTable(receiver, itf, table, Cache::Epoch());
    GC_EXPECT_TRUE(Cache::LookupMTable(receiver, itf) == table);
}

GC_TEST(TypeInfoLookupCache, ConstructionScopeNests)
{
    GC_EXPECT_FALSE(Cache::InConstruction());
    {
        Cache::ConstructionScope outer;
        {
            Cache::ConstructionScope inner;
            GC_EXPECT_TRUE(Cache::InConstruction());
        }
        GC_EXPECT_TRUE(Cache::InConstruction());
    }
    GC_EXPECT_FALSE(Cache::InConstruction());
}

GC_RUNTIME_OTHER_VM_TEST(TypeInfoLookupCache, GenericInstantiationEpochFollowsFastMapInvalidation)
{
    RuntimeParam param {};
    param.coParam.processorNum = 1;
    param.heapParam.heapSize = 32 * 1024;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);

    DYN_TypeInfo argument {};
    InitScalar(argument, "std.core:Int64", 1);
    TypeInfo* args[] = { reinterpret_cast<TypeInfo*>(&argument) };
    alignas(TypeTemplate) std::byte storage[sizeof(TypeTemplate)];
    const GenericFunc fieldFns[] = { FirstArgument };
    TypeTemplate* tt = MakeRawArrayTemplate(storage, "lookup:Generic", 301, fieldFns);
    auto& manager = TypeInfoManager::GetTypeInfoManager();
    const U64 base = Cache::SlowPathCountForTest(Cache::Path::GENERIC);

    TypeInfo* created = manager.GetOrCreateTypeInfo(tt, 1, args);
    GC_EXPECT_TRUE(created != nullptr);
    GC_EXPECT_EQ(Cache::SlowPathCountForTest(Cache::Path::GENERIC) - base, 1U);
    // Repeated instantiation is served by the calling thread's cache.
    GC_EXPECT_TRUE(manager.GetOrCreateTypeInfo(tt, 1, args) == created);
    GC_EXPECT_EQ(Cache::SlowPathCountForTest(Cache::Path::GENERIC) - base, 1U);

    // The image-unload invalidation retires the per-thread entry too.
    manager.InvalidateGenericTypeInfoFastMap();
    GC_EXPECT_TRUE(manager.GetOrCreateTypeInfo(tt, 1, args) == created);
    GC_EXPECT_EQ(Cache::SlowPathCountForTest(Cache::Path::GENERIC) - base, 2U);
    GC_EXPECT_TRUE(manager.GetOrCreateTypeInfo(tt, 1, args) == created);
    GC_EXPECT_EQ(Cache::SlowPathCountForTest(Cache::Path::GENERIC) - base, 2U);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_RUNTIME_OTHER_VM_TEST(TypeInfoLookupCache, SubTypeAnswerEpochFollowsMetadataChange)
{
    RuntimeParam param {};
    param.coParam.processorNum = 1;
    param.heapParam.heapSize = 32 * 1024;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);

    DYN_TypeInfo subType {};
    DYN_TypeInfo otherType {};
    InitScalar(subType, "lookup:Sub", 401);
    InitScalar(otherType, "lookup:Other", 402);
    TypeInfo* sub = reinterpret_cast<TypeInfo*>(&subType);
    TypeInfo* other = reinterpret_cast<TypeInfo*>(&otherType);
    const U64 base = Cache::SlowPathCountForTest(Cache::Path::SUBTYPE);

    // Negative answer: computed once, then served from the cache.
    GC_EXPECT_FALSE(sub->IsSubType(other));
    GC_EXPECT_FALSE(sub->IsSubType(other));
    GC_EXPECT_EQ(Cache::SlowPathCountForTest(Cache::Path::SUBTYPE) - base, 1U);
    // Positive answer.
    GC_EXPECT_TRUE(sub->IsSubType(sub));
    GC_EXPECT_TRUE(sub->IsSubType(sub));
    GC_EXPECT_EQ(Cache::SlowPathCountForTest(Cache::Path::SUBTYPE) - base, 2U);

    // Same address, new identity (what an unload and reload at the same address
    // looks like). The unload path's invalidation must retire the old answer.
    otherType.uuid = subType.uuid;
    TypeInfoManager::GetTypeInfoManager().InvalidateGenericTypeInfoFastMap();
    GC_EXPECT_TRUE(sub->IsSubType(other));
    GC_EXPECT_EQ(Cache::SlowPathCountForTest(Cache::Path::SUBTYPE) - base, 3U);

    // Answers computed inside a construction scope are returned, not remembered.
    otherType.uuid = 403;
    TypeInfoManager::GetTypeInfoManager().InvalidateGenericTypeInfoFastMap();
    {
        Cache::ConstructionScope construction;
        GC_EXPECT_FALSE(sub->IsSubType(other));
    }
    GC_EXPECT_EQ(Cache::LookupSubType(sub, other), -1);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}
#endif
