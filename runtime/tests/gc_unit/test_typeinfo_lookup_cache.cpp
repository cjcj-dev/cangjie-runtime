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
#include "Loader/BinaryFile/CjFile/CjFile.h"
#include "Loader/CjFileLoader/CjFileLoader.h"
#include "LoaderManager.h"
#include "ObjectModel/Flags.h"
#include "ObjectModel/MClass.inline.h"
#include "TypeInfoManager.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <chrono>
#include <cstring>
#include <thread>
#include <future>
#include <initializer_list>

using namespace MapleRuntime;

#if defined(MRT_HAS_TYPEINFO_LOOKUP_CACHE)
namespace MapleRuntime {
class GenericPublicationTestAccess {
public:
    using Desc = TypeInfoManager::GenericTiDesc;
    using Cohort = TypeInfoManager::Cohort;
    using Frame = TypeInfoManager::CreationFrame;
    using Edge = TypeInfoManager::WaitEdge;
    using Kind = TypeInfoManager::WaitKind;
    static constexpr auto initing = TypeInfoManager::TYPEINFO_INITING;

    static void Detect(TypeInfoManager& manager, U64 caller, std::initializer_list<Edge*> edges)
    {
        std::lock_guard<std::mutex> lock(manager.waitGraphMutex);
        for (auto* edge : edges) {
            manager.waitingOn.emplace(edge->stack->desc->owner, edge);
        }
        manager.BreakWaitCycle(caller);
        for (auto* edge : edges) {
            manager.waitingOn.erase(edge->stack->desc->owner);
        }
    }
    static void Finish(TypeInfoManager& manager, Desc& desc) { manager.FinishCreation(&desc); }
    static bool HasWaiter(TypeInfoManager& manager) { return manager.waiterCount.load() != 0; }
    static bool WaitPublished(TypeInfoManager& manager, Desc& desc)
    {
        return manager.WaitOrBreakCycle(&desc, Kind::POINTER_ONLY) == TypeInfoManager::WaitResult::PUBLISHED &&
            desc.IsInited();
    }

    static auto ObserveState(TypeTemplate* tt, TypeInfo** args)
    {
        ElfUnloadQuiescence::ReadScope reader;
        auto* desc = TypeInfoManager::GetTypeInfoManager().GetTypeInfo(tt, 1, args);
        return [desc] { return desc->IsInited(); };
    }
};
} // namespace MapleRuntime
namespace {
#if defined(MRT_TESTABLE_INTERNALS)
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

#endif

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

// Exercise the coordinator with detached descriptors. No compiler callbacks or
// scheduling assumptions are needed to select which edge closes a cycle.
struct GraphType {
    using Access = GenericPublicationTestAccess;
    GraphType(TypeTemplate* tt, const char* name, I8 kind, U64 owner)
        : desc(tt, 0, nullptr), frame {&desc, nullptr}
    {
        image.typeInfoName = name;
        image.type = kind;
        desc.typeInfo = reinterpret_cast<TypeInfo*>(&image);
        desc.pendingUuid = static_cast<U32>(owner);
        desc.owner = owner;
        desc.SetTypeInfoStatus(Access::initing);
    }
    DYN_TypeInfo image {};
    Access::Desc desc;
    Access::Frame frame;
};
} // namespace

GC_TEST(TypeInfoLookupCache, WaitGraphSelectsOnlySafePointerEdges)
{
    using Access = GenericPublicationTestAccess;
    TypeInfoManager manager;
    TemplateLayout layout {};
    layout.uuid.store(1);
    auto* tt = reinterpret_cast<TypeTemplate*>(&layout);
    GraphType ref(tt, "graph:Ref", TypeKind::TYPE_KIND_CLASS, 1);
    GraphType value(tt, "graph:Value", TypeKind::TYPE_KIND_STRUCT, 2);
    GraphType next(tt, "graph:Next", TypeKind::TYPE_KIND_STRUCT, 3);
    GraphType outer(tt, "graph:Outer", TypeKind::TYPE_KIND_CLASS, ref.desc.owner);
    ref.frame.parent = &outer.frame;
    Access::Edge toValue {&value.desc, &ref.frame, Access::Kind::POINTER_ONLY};
    Access::Edge toNext {&next.desc, &value.frame, Access::Kind::POINTER_ONLY};
    Access::Edge toRef {&ref.desc, &next.frame, Access::Kind::UUID};

    Access::Detect(manager, ref.desc.owner, {&toValue, &toNext});
    GC_EXPECT_FALSE(toValue.released || toNext.released);
    Access::Detect(manager, ref.desc.owner, {&toValue, &toNext, &toRef});
    GC_EXPECT_FALSE(toValue.released || toNext.released || toRef.released);
    toRef.kind = Access::Kind::POINTER_ONLY;
    Access::Detect(manager, ref.desc.owner, {&toValue, &toNext, &toRef});
    std::unique_ptr<Access::Cohort> cohort(ref.desc.cohort.load());
    GC_EXPECT_TRUE(cohort && cohort->size() == 4 && outer.desc.cohort.load() == cohort.get());
    GC_EXPECT_TRUE(toRef.released && !toValue.released && !toNext.released);
}

GC_TEST(TypeInfoLookupCache, WaitGraphAcceptsReadyValueLayout)
{
    using Access = GenericPublicationTestAccess;
    TypeInfoManager manager;
    TemplateLayout layout {};
    layout.uuid.store(1);
    auto* tt = reinterpret_cast<TypeTemplate*>(&layout);
    GraphType a(tt, "graph:A", TypeKind::TYPE_KIND_STRUCT, 1);
    GraphType b(tt, "graph:B", TypeKind::TYPE_KIND_STRUCT, 2);
    Access::Edge ab {&b.desc, &a.frame, Access::Kind::POINTER_ONLY};
    Access::Edge ba {&a.desc, &b.frame, Access::Kind::POINTER_ONLY};
    b.desc.layoutDone.store(true, std::memory_order_release);
    Access::Detect(manager, a.desc.owner, {&ab, &ba});
    std::unique_ptr<Access::Cohort> cohort(b.desc.cohort.load());
    GC_EXPECT_TRUE(ab.released && !ba.released);
    GC_EXPECT_FALSE(b.desc.fillDone.load() || b.desc.IsInited());
    GC_EXPECT_TRUE(cohort && cohort.get() == a.desc.cohort.load());
}

GC_RUNTIME_OTHER_VM_TEST(TypeInfoLookupCache, WaitGraphMergedCohortPublishesAfterLastFill)
{
    using Access = GenericPublicationTestAccess;
    RuntimeParam param {};
    param.coParam.processorNum = 1;
    param.heapParam.heapSize = 32 * 1024;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    auto& manager = TypeInfoManager::GetTypeInfoManager();
    TemplateLayout layout {};
    layout.uuid.store(1);
    auto* tt = reinterpret_cast<TypeTemplate*>(&layout);
    GraphType a(tt, "graph:A", TypeKind::TYPE_KIND_CLASS, 901);
    GraphType b(tt, "graph:B", TypeKind::TYPE_KIND_CLASS, 902);
    GraphType c(tt, "graph:C", TypeKind::TYPE_KIND_CLASS, 903);
    Access::Edge ab {&b.desc, &a.frame, Access::Kind::POINTER_ONLY};
    Access::Edge ba {&a.desc, &b.frame, Access::Kind::POINTER_ONLY};
    Access::Detect(manager, a.desc.owner, {&ab, &ba});
    GC_EXPECT_TRUE(ab.released && !ba.released);
    DYN_TypeInfo alias {};
    alias.type = a.image.type;
    a.desc.pendingAliases = new std::vector<TypeInfo*> {reinterpret_cast<TypeInfo*>(&alias)};
    Access::Finish(manager, a.desc);
    GC_EXPECT_TRUE(a.desc.fillDone.load() && !a.desc.IsInited());

    // C needs the finished A; publication of A still depends on B. B's
    // request for C closes this second cycle after A has left its owner.
    Access::Edge ca {&a.desc, &c.frame, Access::Kind::POINTER_ONLY};
    Access::Edge bc {&c.desc, &b.frame, Access::Kind::UUID};
    Access::Detect(manager, b.desc.owner, {&bc, &ca});
    GC_EXPECT_TRUE(ca.released && !bc.released);
    GC_EXPECT_EQ(a.desc.cohort.load()->size(), 3U);
    Access::Finish(manager, c.desc);
    GC_EXPECT_TRUE(a.image.uuid == 0 && b.image.uuid == 0 && c.image.uuid == 0 && alias.uuid == 0);
    GC_EXPECT_FALSE(a.desc.IsInited() || b.desc.IsInited() || c.desc.IsInited());

    auto observer = std::async(std::launch::async, [&] {
        return Access::WaitPublished(manager, a.desc) &&
            a.image.uuid == 901 && b.image.uuid == 902 && c.image.uuid == 903;
    });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!Access::HasWaiter(manager) && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::yield();
    }
    const bool waiting = Access::HasWaiter(manager);
    Access::Finish(manager, b.desc);
    GC_EXPECT_TRUE(waiting && observer.get());
    GC_EXPECT_EQ(alias.uuid, a.image.uuid);
    GC_EXPECT_TRUE(a.desc.IsInited() && b.desc.IsInited() && c.desc.IsInited());
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

namespace {
#if defined(MRT_TESTABLE_INTERNALS)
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

#endif

void InitScalar(DYN_TypeInfo& type, const char* name, U32 uuid)
{
    type.typeInfoName = name;
    type.type = TypeKind::TYPE_KIND_INT64;
    type.instanceSize = sizeof(int64_t);
    type.align = sizeof(int64_t);
    type.uuid = uuid;
}
} // namespace

#if defined(MRT_TESTABLE_INTERNALS)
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

// A thread that reached an instantiation before its super was
// written may have remembered a subtype answer computed from the empty super
// chain. The reader caches that answer inside a controlled window, the creator
// then runs the production super publication, and the reader's very next
// official IsSubType query must recompute rather than return the old answer.
GC_RUNTIME_OTHER_VM_TEST(TypeInfoLookupCache, SuperPublicationRetiresConcurrentSubTypeAnswer)
{
    RuntimeParam param {};
    param.coParam.processorNum = 1;
    param.heapParam.heapSize = 32 * 1024;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);

    DYN_TypeInfo derivedType {};
    DYN_TypeInfo baseType {};
    InitScalar(derivedType, "lookup:Derived", 501);
    InitScalar(baseType, "lookup:Base", 502);
    TypeInfo* derived = reinterpret_cast<TypeInfo*>(&derivedType);
    TypeInfo* base = reinterpret_cast<TypeInfo*>(&baseType);

    std::atomic<int> phase { 0 };
    bool windowAnswer = true;
    U64 windowRepeatSlow = ~0ULL;
    U64 nextQuerySlow = ~0ULL;
    std::thread reader([&] {
        // Window: super not yet published. The answer is computed and remembered.
        windowAnswer = derived->IsSubType(base);
        const U64 beforeRepeat = Cache::SlowPathCountForTest(Cache::Path::SUBTYPE);
        (void)derived->IsSubType(base);
        windowRepeatSlow = Cache::SlowPathCountForTest(Cache::Path::SUBTYPE) - beforeRepeat;
        phase.store(1, std::memory_order_release);
        while (phase.load(std::memory_order_acquire) != 2) {
            std::this_thread::yield();
        }
        // Creator finished: the very next query must miss the per-thread cache.
        const U64 beforeNext = Cache::SlowPathCountForTest(Cache::Path::SUBTYPE);
        (void)derived->IsSubType(base);
        nextQuerySlow = Cache::SlowPathCountForTest(Cache::Path::SUBTYPE) - beforeNext;
    });
    while (phase.load(std::memory_order_acquire) != 1) {
        std::this_thread::yield();
    }
    TypeInfoManager::PublishSuperTypeInfo(derived, base);
    phase.store(2, std::memory_order_release);
    reader.join();

    GC_EXPECT_FALSE(windowAnswer);
    // The window answer was remembered (second window query was a cache hit) ...
    GC_EXPECT_EQ(windowRepeatSlow, 0U);
    // ... and super publication retired it for the reader's next query.
    GC_EXPECT_EQ(nextQuerySlow, 1U);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

#endif // MRT_TESTABLE_INTERNALS

namespace {
// Creator-side window of a generic class instantiation: the template's super
// callback runs inside FillRemainingField after the instance is INITING and
// before its super is written.
struct SuperWindow {
    TypeTemplate* tt = nullptr;
    TypeInfo** args = nullptr;
    TypeInfo* base = nullptr;
    bool registerEarly = true;
    std::atomic<TypeInfo*> unpublished { nullptr };
    std::atomic<int> phase { 0 };
    // Optional same-key static alias the creator registers inside its window.
    TypeInfo* ownerAlias = nullptr;
    TypeTemplate* nestedTemplate = nullptr;
    TypeInfo* nested = nullptr;
    U32 ownerResolvedUUID = 0;
    bool ownerAliasInitialInWindow = false;
    MTableDesc* ownerAliasDescInWindow = nullptr;
};
SuperWindow* g_superWindow = nullptr;

extern "C" TypeInfo* CJ_MCC_GetTypeByMangledName(const char*);

void* WindowedSuper(U32, TypeInfo**)
{
    SuperWindow& window = *g_superWindow;
    auto& manager = TypeInfoManager::GetTypeInfoManager();
    // Request the instance under construction. Some tests also register it
    // recursively here; the non-owner registration test needs a zero UUID.
    TypeInfo* self = manager.GetOrCreateTypeInfo(window.tt, 1, window.args);
    if (window.registerEarly) {
        manager.AddTypeInfo(self);
    }
    if (window.ownerAlias != nullptr) {
        manager.AddTypeInfo(window.ownerAlias);
        window.ownerResolvedUUID = manager.ResolveTypeInfoUUID(window.ownerAlias);
        window.ownerAliasInitialInWindow = window.ownerAlias->IsInitialUUID();
        window.ownerAliasDescInWindow = window.ownerAlias->GetMTableDesc();
        window.nested = manager.GetOrCreateTypeInfo(window.nestedTemplate, 1, &window.ownerAlias);
    }
    window.unpublished.store(self, std::memory_order_release);
    window.phase.store(1, std::memory_order_release);
    while (window.phase.load(std::memory_order_acquire) != 2) {
        std::this_thread::yield();
    }
    return window.base;
}
// Each fixture runs in its own runtime process. Keep all metadata alive through
// FiniCJRuntime, and release the creator before checking any assertions.
struct PausedCreation {
    DYN_TypeInfo argument {};
    DYN_TypeInfo base {};
    TypeInfo* args[1] { reinterpret_cast<TypeInfo*>(&argument) };
    TemplateLayout layout {};
    ReflectInfo reflection {};
    SuperWindow window;
    TypeInfo* created = nullptr;
    std::thread creator;

    void Start(bool registerEarly = true)
    {
        InitScalar(argument, "lookup:Argument", 701);
        InitScalar(base, "lookup:Base", 702);
        base.type = TypeKind::TYPE_KIND_CLASS;
        layout.name = "lookup:Paused";
        layout.type = TypeKind::TYPE_KIND_CLASS;
        layout.typeArgsNum = 1;
        layout.uuid.store(703);
        layout.superFn = reinterpret_cast<GenericFunc>(&WindowedSuper);
        layout.reflectInfo = &reflection;
        window.tt = reinterpret_cast<TypeTemplate*>(&layout);
        window.args = args;
        window.base = reinterpret_cast<TypeInfo*>(&base);
        window.registerEarly = registerEarly;
        g_superWindow = &window;
        creator = std::thread([this] {
            created = TypeInfoManager::GetTypeInfoManager().GetOrCreateTypeInfo(window.tt, 1, args);
        });
        while (window.phase.load(std::memory_order_acquire) != 1) {
            std::this_thread::yield();
        }
    }

    void Finish()
    {
        window.phase.store(2, std::memory_order_release);
        creator.join();
        g_superWindow = nullptr;
    }
};

struct StaticRefreshWindow {
    TypeInfo* s1 = nullptr;
    TypeInfo* s2 = nullptr;
    TypeInfo* scalar = nullptr;
    std::atomic<bool> s2CallbackEntered { false };
    std::atomic<bool> s2Release { false };
    std::atomic<bool> s1CallbackEntered { false };
    std::atomic<bool> s1Paused { false };
    std::atomic<bool> s1Release { false };
};
StaticRefreshWindow* g_staticRefreshWindow = nullptr;

TypeInfo* StaticRefreshS2Field(U32, TypeInfo**)
{
    auto& window = *g_staticRefreshWindow;
    window.s2CallbackEntered.store(true, std::memory_order_release);
    while (!window.s2Release.load(std::memory_order_acquire)) {
        std::this_thread::yield();
    }
    return window.scalar;
}

TypeInfo* StaticRefreshS1Field(U32, TypeInfo**)
{
    auto& window = *g_staticRefreshWindow;
    window.s1CallbackEntered.store(true, std::memory_order_release);
    TypeInfoManager::GetTypeInfoManager().AddTypeInfo(window.s2);
    window.s1Paused.store(true, std::memory_order_release);
    while (!window.s1Release.load(std::memory_order_acquire)) {
        std::this_thread::yield();
    }
    return window.s2;
}
} // namespace

// Recursive registration inside generic construction must not publish INITED
// before super is written. A non-owner subtype lookup waits for that super.
GC_RUNTIME_OTHER_VM_TEST(TypeInfoLookupCache, GenericCreationPublishesInitedOnlyAfterSuper)
{
    RuntimeParam param {};
    param.coParam.processorNum = 1;
    param.heapParam.heapSize = 32 * 1024;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);

    DYN_TypeInfo argument {};
    InitScalar(argument, "std.core:Int64", 1);
    TypeInfo* args[] = { reinterpret_cast<TypeInfo*>(&argument) };
    DYN_TypeInfo baseType {};
    InitScalar(baseType, "lookup:WindowBase", 601);
    baseType.type = TypeKind::TYPE_KIND_CLASS;
    TypeInfo* base = reinterpret_cast<TypeInfo*>(&baseType);

    alignas(TypeTemplate) std::byte storage[sizeof(TypeTemplate)];
    std::memset(storage, 0, sizeof(TemplateLayout));
    auto* layout = reinterpret_cast<TemplateLayout*>(storage);
    layout->name = "lookup:WindowDerived";
    layout->type = TypeKind::TYPE_KIND_CLASS;
    layout->typeArgsNum = 1;
    layout->uuid.store(602, std::memory_order_relaxed);
    layout->superFn = reinterpret_cast<GenericFunc>(&WindowedSuper);
    TypeTemplate* tt = reinterpret_cast<TypeTemplate*>(storage);

    auto& manager = TypeInfoManager::GetTypeInfoManager();
    // Class-to-class subtype queries consult the Object TypeInfo.
    DYN_TypeInfo objectType {};
    InitScalar(objectType, "std.core:Object", 0);
    objectType.type = TypeKind::TYPE_KIND_CLASS;
    manager.AddTypeInfo(reinterpret_cast<TypeInfo*>(&objectType));
    manager.InitAnyAndObjectType();
    GC_EXPECT_TRUE(manager.GetObjectTypeInfo() != nullptr);

    SuperWindow window;
    window.tt = tt;
    window.args = args;
    window.base = base;
    g_superWindow = &window;

    TypeInfo* created = nullptr;
    std::thread creator([&] { created = manager.GetOrCreateTypeInfo(tt, 1, args); });
    while (window.phase.load(std::memory_order_acquire) != 1) {
        std::this_thread::yield();
    }
    TypeInfo* early = window.unpublished.load(std::memory_order_acquire);

    std::promise<void> subtypeStarted;
    auto reader = std::async(std::launch::async, [&] {
        subtypeStarted.set_value();
        bool first = early->IsSubType(base);
        return std::make_pair(first, early->IsSubType(base));
    });
    subtypeStarted.get_future().wait();
    const auto subtypeInWindow = reader.wait_for(std::chrono::milliseconds(200));

    // Official entry from another thread while the creator is paused: it must
    // keep waiting for INITED instead of returning the instance without super.
    std::atomic<bool> probeReturned { false };
    TypeInfo* probeResult = nullptr;
    std::thread probe([&] {
        probeResult = manager.GetOrCreateTypeInfo(tt, 1, args);
        probeReturned.store(true, std::memory_order_release);
    });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    while (!probeReturned.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::yield();
    }
    const bool probeReturnedInWindow = probeReturned.load(std::memory_order_acquire);

    window.phase.store(2, std::memory_order_release);
    creator.join();
    probe.join();
    auto [firstAnswer, nextAnswer] = reader.get();
    g_superWindow = nullptr;

    GC_EXPECT_TRUE(subtypeInWindow == std::future_status::timeout);
    GC_EXPECT_TRUE(firstAnswer);
    GC_EXPECT_FALSE(probeReturnedInWindow);
    GC_EXPECT_TRUE(created == early);
    GC_EXPECT_TRUE(probeResult == early);
    // The reader's very next official query after creator completion.
    GC_EXPECT_TRUE(nextAnswer);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_RUNTIME_OTHER_VM_TEST(TypeInfoLookupCache, NonOwnerAddTypeInfoDoesNotPublishInitingGeneric)
{
    RuntimeParam param {};
    param.coParam.processorNum = 1;
    param.heapParam.heapSize = 32 * 1024;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    PausedCreation fixture;
    fixture.Start(false);
    auto& manager = TypeInfoManager::GetTypeInfoManager();
    auto* canonical = fixture.window.unpublished.load();
    MTableDesc originalDesc(0);
    DYN_TypeInfo image {};
    auto* duplicate = reinterpret_cast<TypeInfo*>(&image);
    duplicate->SetName(canonical->GetName());
    duplicate->SetType(TypeKind::TYPE_KIND_CLASS);
    duplicate->SetTypeArgNum(1);
    duplicate->SetSourceGeneric(fixture.window.tt);
    duplicate->SetGenericArgs(fixture.args);
    duplicate->SetMTableDesc(&originalDesc);
    auto registration = std::async(std::launch::async, [&] {
        std::lock_guard<std::recursive_mutex> tableLock(originalDesc.mTableMutex);
        manager.AddTypeInfo(duplicate);
        return CJ_MCC_GetTypeByMangledName(duplicate->GetName());
    });

    // ContainsTypeInfo takes tiMutex; seeing the insertion proves that the
    // worker reached registration and released the mutex while A is paused.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    bool registered = false;
    do {
        registered = manager.ContainsTypeInfo(duplicate);
        std::this_thread::yield();
    } while (!registered && std::chrono::steady_clock::now() < deadline);

    std::promise<void> starting;
    auto probe = std::async(std::launch::async, [&] {
        starting.set_value();
        auto* result = manager.GetOrCreateTypeInfo(fixture.window.tt, 1, fixture.args);
        return std::make_pair(result, CJ_MCC_GetTypeByMangledName(duplicate->GetName()));
    });
    starting.get_future().wait();
    auto lookupInWindow = probe.wait_for(std::chrono::seconds(1));
    auto registrationInWindow = registration.wait_for(std::chrono::seconds(0));
    const bool canonicalUUIDUnassigned = registered && canonical->IsInitialUUID();
    const bool descUnchanged = duplicate->GetMTableDesc() == &originalDesc;

    auto uuidProbe = std::async(std::launch::async, [&] {
        ElfUnloadQuiescence::ReadScope reader;
        return canonical->GetUUIDInReadScope();
    });
    auto mTableProbe = std::async(std::launch::async, [&] {
        canonical->TryInitMTable();
        return canonical->GetMTableDesc();
    });
    const auto uuidProbeInWindow = uuidProbe.wait_for(std::chrono::seconds(1));
    const auto mTableProbeInWindow = mTableProbe.wait_for(std::chrono::seconds(1));
    fixture.Finish();
    auto* registeredByName = registration.get();
    auto [result, lookupByName] = probe.get();
    const U32 uuidAfterProbe = uuidProbe.get();
    auto* mTableAfterProbe = mTableProbe.get();
    GC_EXPECT_TRUE(registered);
    GC_EXPECT_TRUE(registrationInWindow == std::future_status::timeout);
    GC_EXPECT_TRUE(canonicalUUIDUnassigned);
    GC_EXPECT_TRUE(descUnchanged);
    GC_EXPECT_TRUE(lookupInWindow == std::future_status::timeout);
    GC_EXPECT_TRUE(uuidProbeInWindow == std::future_status::timeout);
    GC_EXPECT_TRUE(mTableProbeInWindow == std::future_status::timeout);
    GC_EXPECT_TRUE(result == canonical && result == fixture.created);
    GC_EXPECT_TRUE(registeredByName == canonical && lookupByName == canonical);
    GC_EXPECT_TRUE(result->GetSuperTypeInfo() == fixture.window.base);
    GC_EXPECT_FALSE(canonical->IsInitialUUID());
    GC_EXPECT_EQ(image.uuid, canonical->GetUUID());
    GC_EXPECT_TRUE(canonical->GetMTableDesc() != nullptr && canonical->GetMTableDesc() != &originalDesc);
    GC_EXPECT_TRUE(duplicate->GetMTableDesc() == canonical->GetMTableDesc());
    GC_EXPECT_TRUE(canonical->GetReflectInfo() == &fixture.reflection);
    GC_EXPECT_TRUE(duplicate->GetReflectInfo() == canonical->GetReflectInfo());
    GC_EXPECT_EQ(uuidAfterProbe, canonical->GetUUID());
    GC_EXPECT_TRUE(mTableAfterProbe == canonical->GetMTableDesc());
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_RUNTIME_OTHER_VM_TEST(TypeInfoLookupCache, FillOffsetsCallbackDoesNotHoldTiMutexWhileWaiting)
{
    RuntimeParam param {};
    param.coParam.processorNum = 1;
    param.heapParam.heapSize = 32 * 1024;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);

    DYN_TypeInfo argument {};
    DYN_TypeInfo scalar {};
    InitScalar(argument, "lookup:StaticArgument", 801);
    InitScalar(scalar, "lookup:StaticScalar", 802);
    TypeInfo* args[] = { reinterpret_cast<TypeInfo*>(&argument) };

    TemplateLayout s1Layout {};
    TemplateLayout s2Layout {};
    GenericFunc s1Fields[] = { reinterpret_cast<GenericFunc>(&StaticRefreshS1Field) };
    GenericFunc s2Fields[] = { reinterpret_cast<GenericFunc>(&StaticRefreshS2Field) };
    s1Layout.name = "lookup:StaticS1";
    s1Layout.type = TypeKind::TYPE_KIND_CLASS;
    s1Layout.fieldNum = 1;
    s1Layout.typeArgsNum = 1;
    s1Layout.uuid.store(803, std::memory_order_relaxed);
    s1Layout.fieldFns = s1Fields;
    s2Layout.name = "lookup:StaticS2";
    s2Layout.type = TypeKind::TYPE_KIND_CLASS;
    s2Layout.fieldNum = 1;
    s2Layout.typeArgsNum = 1;
    s2Layout.uuid.store(804, std::memory_order_relaxed);
    s2Layout.fieldFns = s2Fields;

    DYN_TypeInfo s1Image {};
    DYN_TypeInfo s2Image {};
    auto* s1 = reinterpret_cast<TypeInfo*>(&s1Image);
    auto* s2 = reinterpret_cast<TypeInfo*>(&s2Image);
    s1->SetName(s1Layout.name);
    s1->SetType(TypeKind::TYPE_KIND_CLASS);
    s1->SetTypeArgNum(1);
    s1->SetSourceGeneric(reinterpret_cast<TypeTemplate*>(&s1Layout));
    s1->SetGenericArgs(args);
    s2->SetName(s2Layout.name);
    s2->SetType(TypeKind::TYPE_KIND_CLASS);
    s2->SetTypeArgNum(1);
    s2->SetSourceGeneric(reinterpret_cast<TypeTemplate*>(&s2Layout));
    s2->SetGenericArgs(args);

    StaticRefreshWindow window;
    window.s1 = s1;
    window.s2 = s2;
    window.scalar = reinterpret_cast<TypeInfo*>(&scalar);
    g_staticRefreshWindow = &window;
    auto& manager = TypeInfoManager::GetTypeInfoManager();

    auto threadA = std::async(std::launch::async, [&] {
        manager.AddTypeInfo(s2);
        return s2;
    });
    const auto oneSecond = std::chrono::seconds(1);
    const auto s2Deadline = std::chrono::steady_clock::now() + oneSecond;
    while (!window.s2CallbackEntered.load(std::memory_order_acquire) &&
           std::chrono::steady_clock::now() < s2Deadline) {
        std::this_thread::yield();
    }

    auto threadB = std::async(std::launch::async, [&] {
        manager.AddTypeInfo(s1);
        return s1;
    });
    const auto s1CallbackDeadline = std::chrono::steady_clock::now() + oneSecond;
    while (!window.s1CallbackEntered.load(std::memory_order_acquire) &&
           std::chrono::steady_clock::now() < s1CallbackDeadline) {
        std::this_thread::yield();
    }
    const auto threadBInCallback = threadB.wait_for(std::chrono::milliseconds(100));
    const bool s1EnteredBeforeS2Release = window.s1CallbackEntered.load(std::memory_order_acquire);

    window.s2Release.store(true, std::memory_order_release);
    const auto s1PauseDeadline = std::chrono::steady_clock::now() + oneSecond;
    while (!window.s1Paused.load(std::memory_order_acquire) &&
           std::chrono::steady_clock::now() < s1PauseDeadline) {
        std::this_thread::yield();
    }

    auto threadC = std::async(std::launch::async, [&] {
        manager.AddTypeInfo(s1);
        return s1;
    });
    const auto threadCInWindow = threadC.wait_for(std::chrono::milliseconds(100));
    const bool s1UUIDUnpublished = s1->IsInitialUUID();

    window.s1Release.store(true, std::memory_order_release);
    auto* completedS2 = threadA.get();
    auto* completedS1 = threadB.get();
    auto* completedS1ByC = threadC.get();
    g_staticRefreshWindow = nullptr;

    GC_EXPECT_TRUE(window.s2CallbackEntered.load(std::memory_order_acquire));
    GC_EXPECT_TRUE(window.s1CallbackEntered.load(std::memory_order_acquire));
    GC_EXPECT_TRUE(s1EnteredBeforeS2Release);
    GC_EXPECT_TRUE(threadBInCallback == std::future_status::timeout);
    GC_EXPECT_TRUE(window.s1Paused.load(std::memory_order_acquire));
    GC_EXPECT_TRUE(threadCInWindow == std::future_status::timeout);
    GC_EXPECT_TRUE(s1UUIDUnpublished);
    GC_EXPECT_TRUE(completedS1 == s1 && completedS1ByC == s1);
    GC_EXPECT_TRUE(completedS2 == s2);
    GC_EXPECT_FALSE(s1->IsInitialUUID());
    GC_EXPECT_FALSE(s2->IsInitialUUID());
    GC_EXPECT_TRUE(s1->GetFieldType(0) == s2);
    GC_EXPECT_TRUE(s2->GetFieldType(0) == reinterpret_cast<TypeInfo*>(&scalar));
    GC_EXPECT_TRUE(s1->GetFieldOffsets() != nullptr);
    GC_EXPECT_TRUE(s2->GetFieldOffsets() != nullptr);
    GC_EXPECT_TRUE(s1->GetMTableDesc() != nullptr);
    GC_EXPECT_TRUE(s2->GetMTableDesc() != nullptr);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_RUNTIME_OTHER_VM_TEST(TypeInfoLookupCache, MangledNameLookupDoesNotExposeInitingGeneric)
{
    RuntimeParam param {};
    param.coParam.processorNum = 1;
    param.heapParam.heapSize = 32 * 1024;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    PausedCreation fixture;
    fixture.Start();
    const char* name = fixture.window.unpublished.load()->GetName();
    TypeInfo* before = CJ_MCC_GetTypeByMangledName(name);
    fixture.Finish();
    TypeInfo* after = CJ_MCC_GetTypeByMangledName(name);
    GC_EXPECT_TRUE(before == nullptr);
    GC_EXPECT_TRUE(after != nullptr && after == fixture.created);
    GC_EXPECT_TRUE(after->GetSuperTypeInfo() == fixture.window.base);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

// The creator meets a same-key static alias while its key is INITING. It may
// resolve the canonical UUID, but must not publish the alias UUID or table:
// a non-owner holding the alias address must still wait for INITED.
GC_RUNTIME_OTHER_VM_TEST(TypeInfoLookupCache, OwnerStaticAliasDuringInitingDoesNotBypassNonOwnerWait)
{
    RuntimeParam param {};
    param.coParam.processorNum = 1;
    param.heapParam.heapSize = 32 * 1024;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    auto& manager = TypeInfoManager::GetTypeInfoManager();
    PausedCreation fixture;
    GenericFunc fieldFns[] = { reinterpret_cast<GenericFunc>(+[](U32, TypeInfo** args) { return args[0]; }) };
    fixture.layout.fieldFns = fieldFns;
    fixture.layout.fieldNum = 1;
    TemplateLayout aliasTemplate {};
    aliasTemplate.name = "lookup:Paused";
    aliasTemplate.typeArgsNum = 1;
    aliasTemplate.type = TypeKind::TYPE_KIND_CLASS;
    aliasTemplate.uuid.store(703); // Same template identity as PausedCreation, different image.
    aliasTemplate.fieldNum = 1;
    TypeInfo* aliasArgs[] = { fixture.args[0] };
    ReflectInfo originalReflection {};
    MTableDesc originalDesc(0);
    DYN_TypeInfo image {};
    auto* alias = reinterpret_cast<TypeInfo*>(&image);
    alias->SetName("lookup:PausedAlias");
    alias->SetType(TypeKind::TYPE_KIND_CLASS);
    alias->SetTypeArgNum(1);
    alias->SetSourceGeneric(reinterpret_cast<TypeTemplate*>(&aliasTemplate));
    alias->SetGenericArgs(aliasArgs);
    alias->SetValidInheritNum(3);
    alias->SetReflectInfo(&originalReflection);
    alias->SetMTableDesc(&originalDesc);
    TemplateLayout nested {};
    nested.name = "lookup:Pointer";
    nested.type = TypeKind::TYPE_KIND_CPOINTER;
    nested.typeArgsNum = 1;
    fixture.window.nestedTemplate = reinterpret_cast<TypeTemplate*>(&nested);
    fixture.window.ownerAlias = alias;
    fixture.Start(false);
    auto* canonical = fixture.window.unpublished.load();

    auto isInited = GenericPublicationTestAccess::ObserveState(fixture.window.tt, fixture.args);
    const bool initiallyInited = isInited();
    // A different argument address misses both pointer caches. Its UUID matches
    // the still-unpublished argument of the descriptor inserted by the owner.
    DYN_TypeInfo equivalent {};
    InitScalar(equivalent, "lookup:Equivalent", fixture.window.ownerResolvedUUID);
    TypeInfo* argument = reinterpret_cast<TypeInfo*>(&equivalent);
    auto nestedLookup = std::async(std::launch::async, [&] {
        return manager.GetOrCreateTypeInfo(fixture.window.nestedTemplate, 1, &argument);
    });
    std::promise<void> registrationStarted, uuidStarted, tableStarted;
    auto registration = std::async(std::launch::async, [&] {
        registrationStarted.set_value();
        manager.AddTypeInfo(alias);
        return isInited() && alias->GetMTableDesc() == canonical->GetMTableDesc();
    });
    auto uuidProbe = std::async(std::launch::async, [&] {
        ElfUnloadQuiescence::ReadScope reader;
        uuidStarted.set_value();
        const U32 uuid = alias->GetUUIDInReadScope();
        return std::make_pair(uuid, isInited() && alias->GetReflectInfo() == &fixture.reflection &&
                                    alias->GetMTableDesc() == canonical->GetMTableDesc());
    });
    auto tableProbe = std::async(std::launch::async, [&] {
        tableStarted.set_value();
        alias->TryInitMTable();
        return isInited() && !alias->IsInitialUUID() && alias->GetReflectInfo() == &fixture.reflection &&
               alias->GetMTableDesc() == canonical->GetMTableDesc();
    });
    registrationStarted.get_future().wait();
    uuidStarted.get_future().wait();
    tableStarted.get_future().wait();
    auto nestedInWindow = nestedLookup.wait_for(std::chrono::seconds(1));
    auto uuidInWindow = uuidProbe.wait_for(std::chrono::milliseconds(200));
    auto tableInWindow = tableProbe.wait_for(std::chrono::milliseconds(200));
    auto registrationInWindow = registration.wait_for(std::chrono::milliseconds(0));
    const bool aliasUnpublished = alias->IsInitialUUID();
    const bool descUnchanged = alias->GetMTableDesc() == &originalDesc;
    const bool reflectionUnchanged = alias->GetReflectInfo() == &originalReflection;
    fixture.Finish();
    auto [uuidAfter, uuidSawPublication] = uuidProbe.get();
    GC_EXPECT_FALSE(initiallyInited);
    GC_EXPECT_TRUE(nestedInWindow == std::future_status::ready);
    GC_EXPECT_TRUE(nestedLookup.get() == fixture.window.nested);
    GC_EXPECT_TRUE(uuidInWindow == std::future_status::timeout);
    GC_EXPECT_TRUE(tableInWindow == std::future_status::timeout);
    GC_EXPECT_TRUE(registrationInWindow == std::future_status::timeout);
    GC_EXPECT_TRUE(registration.get());
    GC_EXPECT_TRUE(uuidSawPublication);
    GC_EXPECT_TRUE(tableProbe.get());
    GC_EXPECT_TRUE(fixture.window.ownerAliasInitialInWindow);
    GC_EXPECT_TRUE(fixture.window.ownerAliasDescInWindow == &originalDesc);
    GC_EXPECT_TRUE(aliasUnpublished);
    GC_EXPECT_TRUE(descUnchanged);
    GC_EXPECT_TRUE(reflectionUnchanged);
    GC_EXPECT_TRUE(canonical == fixture.created);
    GC_EXPECT_FALSE(canonical->IsInitialUUID());
    GC_EXPECT_EQ(fixture.window.ownerResolvedUUID, canonical->GetUUID());
    GC_EXPECT_EQ(uuidAfter, canonical->GetUUID());
    GC_EXPECT_TRUE(alias->GetMTableDesc() == canonical->GetMTableDesc() && alias->GetMTableDesc() != &originalDesc);
    GC_EXPECT_TRUE(canonical->GetReflectInfo() == &fixture.reflection);
    GC_EXPECT_TRUE(alias->GetReflectInfo() == canonical->GetReflectInfo());
    GC_EXPECT_TRUE(alias->GetSourceGeneric() == reinterpret_cast<TypeTemplate*>(&aliasTemplate));
    GC_EXPECT_TRUE(alias->GetTypeArgs() == aliasArgs);
    GC_EXPECT_EQ(alias->GetValidInheritNum(), 3U);
    GC_EXPECT_TRUE(std::strcmp(alias->GetName(), "lookup:PausedAlias") == 0);
    GC_EXPECT_EQ(alias->GetFieldNum(), 1U);
    GC_EXPECT_TRUE(alias->GetFieldTypes() == canonical->GetFieldTypes());
    GC_EXPECT_TRUE(alias->GetFieldOffsets() == canonical->GetFieldOffsets());
    GC_EXPECT_TRUE(alias->GetSuperTypeInfo() == fixture.window.base);
    GC_EXPECT_EQ(alias->GetInstanceSize(), canonical->GetInstanceSize());
    GC_EXPECT_EQ(alias->GetAlign(), canonical->GetAlign());
    GC_EXPECT_EQ(alias->GetGCTib().tag, canonical->GetGCTib().tag);
    GC_EXPECT_EQ(alias->GetFlags(), canonical->GetFlags());
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

namespace {
void InitStaticClass(TypeInfo* ti, TemplateLayout& layout, TypeInfo** args)
{
    ti->SetName(layout.name);
    ti->SetType(TypeKind::TYPE_KIND_CLASS);
    ti->SetTypeArgNum(1);
    ti->SetSourceGeneric(reinterpret_cast<TypeTemplate*>(&layout));
    ti->SetGenericArgs(args);
}

TypeInfo* refreshAlias;
bool aliasWasPending;
TypeInfo* RegisterStaticAlias(U32, TypeInfo** args)
{
    TypeInfoManager::GetTypeInfoManager().AddTypeInfo(refreshAlias);
    aliasWasPending = refreshAlias->IsInitialUUID() && refreshAlias->ReflectInfoIsNull();
    return args[0];
}
} // namespace

GC_RUNTIME_OTHER_VM_TEST(TypeInfoLookupCache, StaticNeedRefreshPublishesReflectInfoBeforeInited)
{
    RuntimeParam param {};
    param.coParam.processorNum = 1;
    param.heapParam.heapSize = 32 * 1024;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);

    DYN_TypeInfo argument {}, base {}, canonicalImage {}, aliasImage {};
    InitScalar(argument, "lookup:R7Argument", 971);
    InitScalar(base, "lookup:R7Base", 972);
    base.type = TypeKind::TYPE_KIND_CLASS;
    TypeInfo* args[] = {reinterpret_cast<TypeInfo*>(&argument)};
    auto* canonical = reinterpret_cast<TypeInfo*>(&canonicalImage);
    auto* alias = reinterpret_cast<TypeInfo*>(&aliasImage);
    TemplateLayout layout {};
    ReflectInfo reflection {};
    GenericFunc fields[] = {reinterpret_cast<GenericFunc>(&RegisterStaticAlias)};
    layout.name = "lookup:R7Static";
    layout.type = TypeKind::TYPE_KIND_CLASS;
    layout.typeArgsNum = 1;
    layout.fieldNum = 1;
    layout.fieldFns = fields;
    layout.flag = FLAG_REFLECTION;
    layout.reflectInfo = &reflection;
    InitStaticClass(canonical, layout, args);
    InitStaticClass(alias, layout, args);
    canonical->SetSuperTypeInfo(reinterpret_cast<TypeInfo*>(&base));
    refreshAlias = alias;
    aliasWasPending = false;
    auto inited = GenericPublicationTestAccess::ObserveState(canonical->GetSourceGeneric(), args);
    GC_EXPECT_TRUE(canonical->NeedRefresh() && canonical->ReflectInfoIsNull() && !inited());
    TypeInfoManager::GetTypeInfoManager().AddTypeInfo(canonical);
    GC_EXPECT_TRUE(aliasWasPending && inited());
    GC_EXPECT_TRUE(!alias->IsInitialUUID() && alias->GetUUID() == canonical->GetUUID());
    GC_EXPECT_TRUE(canonical->GetSuperTypeInfo() == reinterpret_cast<TypeInfo*>(&base));
    GC_EXPECT_TRUE(alias->GetSuperTypeInfo() == canonical->GetSuperTypeInfo());
    GC_EXPECT_TRUE(canonical->GetReflectInfo() != nullptr && canonical->GetReflectInfo() != &reflection);
    GC_EXPECT_TRUE(alias->GetReflectInfo() == canonical->GetReflectInfo());
    refreshAlias = nullptr;
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

namespace {
struct OuterWindow {
    MTableDesc* target;
    std::promise<TypeInfo*> creating;
    std::promise<void> selected;
    std::promise<void> attemptLock;
    TypeInfo* interfaceTi;
    TypeTemplate* interfaceTemplate;
    bool acquired = false;
};
OuterWindow* outerWindow;

TypeInfo* OuterInterfaceSuper(U32 count, TypeInfo** args)
{
    auto& window = *outerWindow;
    auto* itf = TypeInfoManager::GetTypeInfoManager().GetOrCreateTypeInfo(window.interfaceTemplate, count, args);
    window.creating.set_value(itf);
    if (window.attemptLock.get_future().wait_for(std::chrono::seconds(5)) == std::future_status::ready) {
        // Always let the creator finish, even if the lookup retained the lock.
        std::unique_lock<std::recursive_mutex> lock(window.target->mTableMutex, std::try_to_lock);
        window.acquired = lock.owns_lock();
    }
    return nullptr;
}

TypeInfo* SelectOuterInterface(U32, TypeInfo**)
{
    outerWindow->selected.set_value();
    return outerWindow->interfaceTi;
}
} // namespace

GC_RUNTIME_OTHER_VM_TEST(TypeInfoLookupCache, OuterExtensionResolutionDoesNotHoldMTableMutexWhileWaiting)
{
    RuntimeParam param {};
    param.coParam.processorNum = 1;
    param.heapParam.heapSize = 32 * 1024;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    DYN_TypeInfo argument {}, targetImage {};
    InitScalar(argument, "lookup:R7OuterArgument", 973);
    TypeInfo* args[] = {reinterpret_cast<TypeInfo*>(&argument)};
    TemplateLayout targetTemplate {}, interfaceTemplate {};
    targetTemplate.name = "lookup:R7Outer";
    targetTemplate.type = TypeKind::TYPE_KIND_CLASS;
    targetTemplate.typeArgsNum = 1;
    auto* target = reinterpret_cast<TypeInfo*>(&targetImage);
    InitStaticClass(target, targetTemplate, args);
    auto& manager = TypeInfoManager::GetTypeInfoManager();
    manager.AddTypeInfo(target);

    // Register the compiler's relative outer-extension record through the real loader.
    struct Image {
        CJFileHeader header {};
        CJGCFlagsTable flags {1, 1, 0};
        I32 ref = offsetof(Image, extension) - offsetof(Image, ref);
        DYN_ExtensionData extension {};
    };
    static Image image;
    image.header.cJFileSize = sizeof(image);
    image.header.tables[GC_FLAGS_TABLE] = {offsetof(Image, flags), sizeof(image.flags)};
    image.header.tables[OUTER_TYPE_EXTENSIONS_TABLE] = {offsetof(Image, ref), sizeof(image.ref)};
    image.extension.argNum = 1;
    image.extension.tt = &targetTemplate;
    image.extension.interfaceFn = reinterpret_cast<void*>(&SelectOuterInterface);
    auto* loader = static_cast<CJFileLoader*>(LoaderManager::GetInstance()->GetLoader());
    auto address = reinterpret_cast<Uptr>(&image);
    loader->AddLoadedFiles(new CJFile(CString("lookup-r7-outer"), address));
    loader->RegisterLoadFile(address);

    interfaceTemplate.name = "lookup:R7OuterInterface";
    interfaceTemplate.type = TypeKind::TYPE_KIND_INTERFACE;
    interfaceTemplate.typeArgsNum = 1;
    interfaceTemplate.superFn = reinterpret_cast<GenericFunc>(&OuterInterfaceSuper);
    OuterWindow window {};
    window.target = target->GetMTableDesc();
    window.interfaceTemplate = reinterpret_cast<TypeTemplate*>(&interfaceTemplate);
    outerWindow = &window;
    const auto timeout = std::chrono::seconds(5);
    auto creating = window.creating.get_future();
    auto owner = std::async(std::launch::async, [&] {
        return manager.GetOrCreateTypeInfo(window.interfaceTemplate, 1, args);
    });
    GC_EXPECT_TRUE(creating.wait_for(timeout) == std::future_status::ready);
    window.interfaceTi = creating.get();
    const bool initiallyUnpublished = window.interfaceTi->IsInitialUUID();
    auto lookup = std::async(std::launch::async, [&] {
        std::vector<TypeInfo*> interfaces;
        target->GetInterfaces(interfaces);
        return interfaces == std::vector<TypeInfo*>{window.interfaceTi};
    });
    auto selected = window.selected.get_future().wait_for(timeout);
    auto waiting = lookup.wait_for(std::chrono::milliseconds(100));
    window.attemptLock.set_value();
    GC_EXPECT_TRUE(owner.wait_for(timeout) == std::future_status::ready);
    GC_EXPECT_TRUE(lookup.wait_for(timeout) == std::future_status::ready);
    GC_EXPECT_TRUE(owner.get() == window.interfaceTi && lookup.get());
    GC_EXPECT_TRUE(initiallyUnpublished && selected == std::future_status::ready);
    GC_EXPECT_TRUE(waiting == std::future_status::timeout);
    GC_EXPECT_TRUE(window.acquired);
    outerWindow = nullptr;
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}
#endif // MRT_HAS_TYPEINFO_LOOKUP_CACHE
