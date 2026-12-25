// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
#include "ObjectModel/ExtensionData.h"
#include "TypeInfoManager.h"
#include "gc_unittest.hpp"
#include <atomic>
#include <cstring>
#include <thread>
#include <vector>

using namespace MapleRuntime;

GC_COMPONENT_TEST(Wave1MTable, CachedReaderObservesWriterRetirement)
{
    alignas(TypeInfo) unsigned char receiverBytes[sizeof(TypeInfo)]{};
    alignas(TypeInfo) unsigned char interfaceBytes[sizeof(TypeInfo)]{};
    auto* receiver = reinterpret_cast<TypeInfo*>(receiverBytes);
    auto* interfaceType = reinterpret_cast<TypeInfo*>(interfaceBytes);
    receiver->SetType(TypeKind::TYPE_KIND_CLASS);
    receiver->SetUUID(0x1110);
    interfaceType->SetUUID(0x1111);
    MTableDesc desc(0);
    receiver->SetMTableDesc(&desc);
    desc.MarkInnerResolved();
    desc.MarkOuterResolved();
    FuncPtr before[1]{}, after[1]{};
    ExtensionData entry{};
    entry.UpdateFuncTable(1, before);
    entry.SetFuncTableUpdated();
    desc.mTable.emplace(0x1111, InheritFuncTable(&entry, interfaceType, 1));
    desc.PublishStableTable();
    GC_EXPECT_TRUE(receiver->GetMTable(interfaceType) == before);
    GC_EXPECT_TRUE(receiver->GetMTable(interfaceType) == before);

    // Leave the snapshot detached until the warm reader has queried again.
    // A stale cache would incorrectly return 'before' during this window.
    std::thread writer([&] {
        std::lock_guard<std::recursive_mutex> lock(desc.mTableMutex);
        desc.InvalidateStableTable();
        entry.UpdateFuncTable(1, after);
    });
    writer.join();
    GC_EXPECT_TRUE(receiver->GetMTable(interfaceType) == after);
    desc.PublishStableTable();
    GC_EXPECT_TRUE(receiver->GetMTable(interfaceType) == after);

    // Resizing the outer-type cache keeps the mapping, so only the snapshot goes.
    const U64 epoch = TypeInfoLookupCache::Epoch();
    {
        std::lock_guard<std::recursive_mutex> lock(desc.mTableMutex);
        desc.InvalidateStableTable(MTableDesc::TableChange::OUTER_CACHE_STORAGE);
        GC_EXPECT_TRUE(desc.stableTable.load() == nullptr);
        desc.PublishStableTable();
    }
    GC_EXPECT_EQ(TypeInfoLookupCache::Epoch(), epoch);
    GC_EXPECT_TRUE(receiver->GetMTable(interfaceType) == after);
    {
        std::lock_guard<std::recursive_mutex> lock(desc.mTableMutex);
        desc.InvalidateStableTable();
    }
    GC_EXPECT_EQ(TypeInfoLookupCache::Epoch(), epoch + 1);
}

namespace {
void WriteRawMTableDesc(unsigned char* tiBytes, uintptr_t rawValue)
{
    constexpr size_t kMTableDescOffset = 80;
    static_assert(sizeof(TypeInfo) >= kMTableDescOffset + sizeof(uintptr_t));
    std::memcpy(tiBytes + kMTableDescOffset, &rawValue, sizeof(rawValue));
}
} // namespace

// Deterministic single-thread repro of the GetMTableAndOuterTISlow TOCTOU:
// before the fix, GetMTableAndOuterTISlow loaded mTableDesc (inline short
// bitmap 0x8000000000000007) BEFORE GetUUIDInReadScope() resolved an alias
// TypeInfo and installed the real MTableDesc*, then dereferenced the stale
// tagged value in desc->IsFullyHandled().
GC_COMPONENT_TEST(Wave1MTable, GetMTableAndOuterTIIgnoresStaleShortBitmapTagOnAliasInit)
{
    alignas(TypeInfo) static unsigned char canonicalBytes[sizeof(TypeInfo)]{};
    alignas(TypeInfo) static unsigned char aliasBytes[sizeof(TypeInfo)]{};
    alignas(TypeInfo) static unsigned char interfaceBytes[sizeof(TypeInfo)]{};
    alignas(MTableDesc) static unsigned char descBytes[sizeof(MTableDesc)]{};
    static FuncPtr funcTable[1]{};
    static ExtensionData entry{};

    auto* canonical = reinterpret_cast<TypeInfo*>(canonicalBytes);
    auto* alias = reinterpret_cast<TypeInfo*>(aliasBytes);
    auto* interfaceType = reinterpret_cast<TypeInfo*>(interfaceBytes);

    canonical->SetName("test.wave1_mtable.AliasShortBitmapTarget");
    canonical->SetType(TypeKind::TYPE_KIND_CLASS);
    canonical->SetValidInheritNum(0);

    interfaceType->SetName("test.wave1_mtable.AliasShortBitmapItf");
    interfaceType->SetType(TypeKind::TYPE_KIND_INTERFACE);
    interfaceType->SetUUID(0x2221);

    auto& tim = TypeInfoManager::GetTypeInfoManager();
    tim.AddTypeInfo(canonical);
    const U32 canonicalUUID = canonical->GetUUID();
    GC_EXPECT_TRUE(canonicalUUID != 0);

    MTableDesc* desc = new (descBytes) MTableDesc(0);
    entry.UpdateFuncTable(1, funcTable);
    entry.SetFuncTableUpdated();
    auto inserted = desc->mTable.emplace(0x2221, InheritFuncTable(&entry, interfaceType, 1));
    inserted.first->second.SetCachedTypeInfo(0, canonical);
    desc->MarkInnerResolved();
    desc->MarkOuterResolved();
    desc->PublishStableTable();
    tim.RecordMTableDesc(canonicalUUID, desc);
    canonical->SetMTableDesc(desc);

    // Alias starts unregistered (uuid == 0) with bit-15 uninit flag and a
    // compiler-emitted inline short-bitmap marker (SIGN_BIT | 0x7).
    alias->SetName("test.wave1_mtable.AliasShortBitmapTarget");
    alias->SetType(TypeKind::TYPE_KIND_CLASS);
    alias->SetUUID(0);
    alias->SetValidInheritNum(0); // sets bit 15 = 1
    WriteRawMTableDesc(aliasBytes, static_cast<uintptr_t>(SIGN_BIT | 0x7U));

    TypeInfo* outer = nullptr;
    FuncPtr* got = alias->GetMTableAndOuterTI(interfaceType, 0, &outer);
    GC_EXPECT_TRUE(got == funcTable);
    GC_EXPECT_TRUE(outer == canonical);
    GC_EXPECT_TRUE(alias->GetMTableDesc() == desc);
}

// Multi-threaded race repro covering GetMTableSlow and GetMTableAndOuterTISlow
// against concurrent SetMTableDesc publication for both short-bitmap tagged
// (bit 63 set) and large-bitmap untagged (bit 15 set in validInheritNum) states.
GC_COMPONENT_TEST(Wave1MTable, ConcurrentMTableDescInitNeverDereferencesUninitTag)
{
    constexpr size_t kIters = 200;
    alignas(TypeInfo) static unsigned char interfaceBytes[sizeof(TypeInfo)]{};
    static FuncPtr funcTable[1]{};
    static ExtensionData entry{};
    alignas(MTableDesc) static unsigned char dummyLargeBitmap[sizeof(MTableDesc)]{};
    struct alignas(MTableDesc) AlignedMTableDesc {
        unsigned char bytes[sizeof(MTableDesc)]{};
    };
    static AlignedMTableDesc descStorage[kIters];

    auto* interfaceType = reinterpret_cast<TypeInfo*>(interfaceBytes);
    interfaceType->SetName("test.wave1_mtable.ConcurrentInitItf");
    interfaceType->SetType(TypeKind::TYPE_KIND_INTERFACE);
    interfaceType->SetUUID(0x2231);

    entry.UpdateFuncTable(1, funcTable);
    entry.SetFuncTableUpdated();

    struct alignas(TypeInfo) AlignedTypeInfo {
        unsigned char bytes[sizeof(TypeInfo)]{};
    };
    auto& tim = TypeInfoManager::GetTypeInfoManager();
    std::vector<AlignedTypeInfo> tiStorage(kIters);

    for (size_t i = 0; i < kIters; ++i) {
        auto* ti = reinterpret_cast<TypeInfo*>(tiStorage[i].bytes);
        std::memset(tiStorage[i].bytes, 0, sizeof(TypeInfo));
        const U32 uuid = static_cast<U32>(0x40000U + i);
        ti->SetType(TypeKind::TYPE_KIND_CLASS);
        ti->SetUUID(uuid);
        ti->SetValidInheritNum(0); // sets bit 15 = 1

        MTableDesc* desc = new (descStorage[i].bytes) MTableDesc(0);
        auto inserted = desc->mTable.emplace(0x2231, InheritFuncTable(&entry, interfaceType, 1));
        inserted.first->second.SetCachedTypeInfo(0, ti);
        desc->MarkInnerResolved();
        desc->MarkOuterResolved();
        desc->PublishStableTable();
        tim.RecordMTableDesc(uuid, desc);

        const uintptr_t rawInit = (i % 2 == 0)
            ? static_cast<uintptr_t>(SIGN_BIT | 0x7U)
            : reinterpret_cast<uintptr_t>(dummyLargeBitmap);
        WriteRawMTableDesc(tiStorage[i].bytes, rawInit);

        std::atomic<bool> go{false};
        std::atomic<int> ready{0};
        FuncPtr* r1Table = nullptr;
        FuncPtr* r2Table = nullptr;
        TypeInfo* r2Outer = nullptr;

        std::thread reader1([&] {
            ready.fetch_add(1, std::memory_order_release);
            while (!go.load(std::memory_order_acquire)) {}
            r1Table = ti->GetMTable(interfaceType);
        });
        std::thread reader2([&] {
            ready.fetch_add(1, std::memory_order_release);
            while (!go.load(std::memory_order_acquire)) {}
            r2Table = ti->GetMTableAndOuterTI(interfaceType, 0, &r2Outer);
        });
        std::thread writer([&] {
            ready.fetch_add(1, std::memory_order_release);
            while (!go.load(std::memory_order_acquire)) {}
            ti->SetMTableDesc(desc);
        });

        while (ready.load(std::memory_order_acquire) < 3) {
            std::this_thread::yield();
        }
        go.store(true, std::memory_order_release);
        reader1.join();
        reader2.join();
        writer.join();

        GC_EXPECT_TRUE(r1Table == funcTable);
        GC_EXPECT_TRUE(r2Table == funcTable);
        GC_EXPECT_TRUE(r2Outer == ti);
    }
}
