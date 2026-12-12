// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

#include "gc_unittest.hpp"
#include "Cangjie.h"
#include "Interpreter/RuntimeTypes.h"
#include "ObjectModel/ExtensionData.h"
#include "TypeInfoManager.h"

#include <atomic>
#include <thread>

using namespace MapleRuntime;

#if defined(MRT_HAS_TYPEINFO_LOOKUP_CACHE) && defined(MRT_TESTABLE_INTERNALS)
namespace MapleRuntime {
extern "C" FuncPtr* CJ_MCC_GetMTable(TypeInfo*, TypeInfo*);
extern "C" bool CJ_MCC_IsSubType(TypeInfo*, TypeInfo*);
}

namespace {
using Cache = TypeInfoLookupCache;

struct DispatchFixture {
    DYN_TypeInfo receiverImage {};
    DYN_TypeInfo interfaceImage {};
    TypeInfo* receiver = reinterpret_cast<TypeInfo*>(&receiverImage);
    TypeInfo* itf = reinterpret_cast<TypeInfo*>(&interfaceImage);
    FuncPtr first[1] {};
    FuncPtr second[1] {};
    ExtensionData extension {};
    MTableDesc desc {0};

    DispatchFixture()
    {
        receiver->SetType(TypeKind::TYPE_KIND_CLASS);
        receiver->SetUUID(101);
        receiver->SetMTableDesc(&desc);
        itf->SetType(TypeKind::TYPE_KIND_INTERFACE);
        itf->SetUUID(102);
        desc.MarkInnerResolved();
        desc.MarkOuterResolved();
        extension.UpdateFuncTable(1, first);
        extension.SetFuncTableUpdated();
        desc.mTable.emplace(102, InheritFuncTable(&extension, itf, 1));
        desc.PublishStableTable();
    }

    void Replace(FuncPtr* table)
    {
        std::lock_guard<std::recursive_mutex> lock(desc.mTableMutex);
        desc.InvalidateStableTable();
        extension.UpdateFuncTable(1, table);
        desc.PublishStableTable();
    }
};
} // namespace

GC_COMPONENT_TEST(ObjectModelW9, WarmDispatchSurvivesWorkerHandoff)
{
    DispatchFixture f;
    GC_EXPECT_TRUE(CJ_MCC_GetMTable(f.receiver, f.itf) == f.first);
    U64 misses = 0;
    FuncPtr* result = nullptr;
    std::thread worker([&] {
        const auto before = Cache::SlowPathCountForTest(Cache::Path::MTABLE);
        result = CJ_MCC_GetMTable(f.receiver, f.itf);
        misses = Cache::SlowPathCountForTest(Cache::Path::MTABLE) - before;
    });
    worker.join();
    GC_EXPECT_TRUE(result == f.first);
    GC_EXPECT_EQ(misses, 0U);
}

GC_COMPONENT_TEST(ObjectModelW9, WarmSubtypeSurvivesWorkerHandoff)
{
    DispatchFixture f;
    GC_EXPECT_TRUE(CJ_MCC_IsSubType(f.receiver, f.itf));
    U64 misses = 0;
    bool result = false;
    std::thread worker([&] {
        const auto before = Cache::SlowPathCountForTest(Cache::Path::SUBTYPE);
        result = CJ_MCC_IsSubType(f.receiver, f.itf);
        misses = Cache::SlowPathCountForTest(Cache::Path::SUBTYPE) - before;
    });
    worker.join();
    GC_EXPECT_TRUE(result);
    GC_EXPECT_EQ(misses, 0U);
}

GC_COMPONENT_TEST(ObjectModelW9, CollisionsKeepBothKeysAndNegativeAnswers)
{
    DispatchFixture f;
    // Equal first + 2 * second. Only the real pair goes through the runtime
    // walk. The synthetic identities exercise the cache's exact key checks.
    auto* other = reinterpret_cast<TypeInfo*>(reinterpret_cast<Uptr>(f.receiver) + 16);
    auto* otherItf = reinterpret_cast<TypeInfo*>(reinterpret_cast<Uptr>(f.itf) - 8);
    Cache::FillMTable(other, otherItf, f.second, Cache::Epoch());
    Cache::FillSubType(other, otherItf, false, Cache::Epoch());
    GC_EXPECT_TRUE(CJ_MCC_GetMTable(f.receiver, f.itf) == f.first);
    GC_EXPECT_TRUE(CJ_MCC_IsSubType(f.receiver, f.itf));
    const auto tables = Cache::SlowPathCountForTest(Cache::Path::MTABLE);
    const auto subtypes = Cache::SlowPathCountForTest(Cache::Path::SUBTYPE);
    GC_EXPECT_TRUE(Cache::LookupMTable(other, otherItf) == f.second);
    GC_EXPECT_EQ(Cache::LookupSubType(other, otherItf), 0);
    GC_EXPECT_TRUE(CJ_MCC_GetMTable(f.receiver, f.itf) == f.first);
    GC_EXPECT_TRUE(CJ_MCC_IsSubType(f.receiver, f.itf));
    GC_EXPECT_EQ(Cache::SlowPathCountForTest(Cache::Path::MTABLE), tables);
    GC_EXPECT_EQ(Cache::SlowPathCountForTest(Cache::Path::SUBTYPE), subtypes);
    f.Replace(f.second);
    GC_EXPECT_TRUE(CJ_MCC_GetMTable(f.receiver, f.itf) == f.second);
    GC_EXPECT_EQ(Cache::LookupSubType(other, otherItf), -1);
}

GC_COMPONENT_TEST(ObjectModelW9, ConcurrentRetirementRejectsLateFill)
{
    DispatchFixture f;
    const U64 old = Cache::Epoch();
    GC_EXPECT_TRUE(CJ_MCC_GetMTable(f.receiver, f.itf) == f.first);
    std::atomic<bool> stop {false};
    std::atomic<bool> valid {true};
    std::atomic<unsigned> ready {0};
    std::thread readers[4];
    for (auto& reader : readers) {
        reader = std::thread([&] {
            if (CJ_MCC_GetMTable(f.receiver, f.itf) != f.first) {
                valid.store(false);
            }
            ++ready;
            while (!stop.load()) {
                auto* table = CJ_MCC_GetMTable(f.receiver, f.itf);
                if (table != f.first && table != f.second) {
                    valid.store(false);
                }
            }
            if (CJ_MCC_GetMTable(f.receiver, f.itf) != f.second) {
                valid.store(false);
            }
        });
    }
    while (ready.load() != std::size(readers)) {
        std::this_thread::yield();
    }
    for (int i = 0; i < 501; ++i) {
        f.Replace(i % 2 == 0 ? f.second : f.first);
    }
    stop.store(true);
    for (auto& reader : readers) {
        reader.join();
    }
    GC_EXPECT_TRUE(valid.load());
    Cache::FillMTable(f.receiver, f.itf, f.first, old);
    GC_EXPECT_TRUE(CJ_MCC_GetMTable(f.receiver, f.itf) == f.second);
}

GC_RUNTIME_OTHER_VM_TEST(ObjectModelW9, RetainedLibraryCloseAndReopen)
{
    static_assert(ElfUnloadQuiescence::RetainsNativeImages());
    RuntimeParam param {};
    param.coParam.processorNum = 1;
    param.heapParam.heapSize = 32 * 1024;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    DispatchFixture f;
    constexpr auto library = "libm.so.6";
    GC_EXPECT_EQ(LoadCJLibrary(library), E_OK);
    auto* symbol = FindCJSymbol(library, "cos");
    GC_EXPECT_TRUE(symbol != nullptr);
    f.first[0] = reinterpret_cast<FuncPtr>(symbol);
    GC_EXPECT_TRUE(CJ_MCC_GetMTable(f.receiver, f.itf) == f.first);
    int status = E_ARGS;
    std::thread close([&] { status = UnloadCJLibrary(library); });
    close.join();
    GC_EXPECT_EQ(status, E_OK);
    auto* table = CJ_MCC_GetMTable(f.receiver, f.itf);
    GC_EXPECT_TRUE(reinterpret_cast<double (*)(double)>(table[0])(0.0) == 1.0);
    GC_EXPECT_EQ(LoadCJLibrary(library), E_OK);
    GC_EXPECT_TRUE(FindCJSymbol(library, "cos") == symbol);
    GC_EXPECT_EQ(UnloadCJLibrary(library), E_OK);
    TypeInfoManager::GetTypeInfoManager().InvalidateGenericTypeInfoFastMap();
    GC_EXPECT_TRUE(Cache::LookupMTable(f.receiver, f.itf) == nullptr);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}
#endif
