// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
#include "ObjectModel/ExtensionData.h"
#include "gc_unittest.hpp"
#include <thread>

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
