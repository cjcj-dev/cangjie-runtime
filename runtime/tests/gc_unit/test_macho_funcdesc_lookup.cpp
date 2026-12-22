// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

// Mach-O lacks COMDAT groups: when ld64 coalesces linkonce_odr functions, it
// retains duplicate __CJ_METADATA,__cjfuncmap {startPC, descriptor} records for
// the same startPC. CodeCache::find_blob (codeCache.cpp:750-759) resolves the
// surviving function's metadata; ImageAddressMap::LookupFunctionDescriptor must
// disambiguate duplicate startPC records using the caller-provided descriptor
// hint while falling back deterministically when no hint matches.

#include <vector>

#include "Loader/ElfUnloadQuiescence.h"
#include "gc_unittest.hpp"

using namespace MapleRuntime;

namespace {
using Function = ElfUnloadQuiescence::ImageAddressMap::Function;

std::vector<Function> BuildSortedDuplicateTable()
{
    std::vector<Function> entries {
        { 0x3000, 0x30000 },
        { 0x2000, 0x20030 }, // descC
        { 0x1000, 0x10000 },
        { 0x2000, 0x20010 }, // descA
        { 0x2000, 0x20020 }, // descB
    };
    ElfUnloadQuiescence::ImageAddressMap::SortFunctionDescriptors(entries);
    return entries;
}
} // namespace

GC_TEST(MachOFuncDescLookup, DeterministicSortByPcThenDescriptor)
{
    const auto entries = BuildSortedDuplicateTable();
    GC_EXPECT_EQ(entries.size(), 5U);
    GC_EXPECT_EQ(entries[0].startPC, static_cast<Uptr>(0x1000));
    GC_EXPECT_EQ(entries[0].descriptor, static_cast<Uptr>(0x10000));
    GC_EXPECT_EQ(entries[1].startPC, static_cast<Uptr>(0x2000));
    GC_EXPECT_EQ(entries[1].descriptor, static_cast<Uptr>(0x20010));
    GC_EXPECT_EQ(entries[2].startPC, static_cast<Uptr>(0x2000));
    GC_EXPECT_EQ(entries[2].descriptor, static_cast<Uptr>(0x20020));
    GC_EXPECT_EQ(entries[3].startPC, static_cast<Uptr>(0x2000));
    GC_EXPECT_EQ(entries[3].descriptor, static_cast<Uptr>(0x20030));
    GC_EXPECT_EQ(entries[4].startPC, static_cast<Uptr>(0x3000));
    GC_EXPECT_EQ(entries[4].descriptor, static_cast<Uptr>(0x30000));
}

GC_TEST(MachOFuncDescLookup, DisambiguatesDuplicateStartPcWithHint)
{
    const auto entries = BuildSortedDuplicateTable();
    constexpr Uptr pc = 0x2000;
    constexpr Uptr descA = 0x20010;
    constexpr Uptr descB = 0x20020;
    constexpr Uptr descC = 0x20030;

    GC_EXPECT_EQ(ElfUnloadQuiescence::ImageAddressMap::LookupFunctionDescriptor(entries, pc, descA), descA);
    GC_EXPECT_EQ(ElfUnloadQuiescence::ImageAddressMap::LookupFunctionDescriptor(entries, pc, descB), descB);
    GC_EXPECT_EQ(ElfUnloadQuiescence::ImageAddressMap::LookupFunctionDescriptor(entries, pc, descC), descC);
}

GC_TEST(MachOFuncDescLookup, FallsBackToFirstAndRejectsForeignOrMissingHints)
{
    const auto entries = BuildSortedDuplicateTable();
    constexpr Uptr pc = 0x2000;
    constexpr Uptr descA = 0x20010;
    constexpr Uptr descB = 0x20020;
    constexpr Uptr descBefore = 0x10000;
    constexpr Uptr descAfter = 0x30000;
    constexpr Uptr unregisteredDesc = 0x29999;

    // Backward compatibility: zero / omitted hint returns the first sorted record.
    GC_EXPECT_EQ(ElfUnloadQuiescence::ImageAddressMap::LookupFunctionDescriptor(entries, pc), descA);
    GC_EXPECT_EQ(ElfUnloadQuiescence::ImageAddressMap::LookupFunctionDescriptor(entries, pc, 0), descA);
    // Safety: an unregistered hint or a descriptor owned by another startPC is
    // never returned; lookup falls back to the first registered entry for pc.
    GC_EXPECT_EQ(ElfUnloadQuiescence::ImageAddressMap::LookupFunctionDescriptor(entries, pc, unregisteredDesc), descA);
    GC_EXPECT_EQ(ElfUnloadQuiescence::ImageAddressMap::LookupFunctionDescriptor(entries, pc, descBefore), descA);
    GC_EXPECT_EQ(ElfUnloadQuiescence::ImageAddressMap::LookupFunctionDescriptor(entries, pc, descAfter), descA);

    // Missing startPC or empty table always returns 0, even with a non-zero hint.
    GC_EXPECT_EQ(ElfUnloadQuiescence::ImageAddressMap::LookupFunctionDescriptor(entries, 0x2500, descB),
                 static_cast<Uptr>(0));
    const std::vector<Function> empty;
    GC_EXPECT_EQ(ElfUnloadQuiescence::ImageAddressMap::LookupFunctionDescriptor(empty, pc, descB),
                 static_cast<Uptr>(0));

    // Unique startPC entries still resolve cleanly with or without a matching hint.
    GC_EXPECT_EQ(ElfUnloadQuiescence::ImageAddressMap::LookupFunctionDescriptor(entries, 0x1000, 0), descBefore);
    GC_EXPECT_EQ(ElfUnloadQuiescence::ImageAddressMap::LookupFunctionDescriptor(entries, 0x1000, descBefore),
                 descBefore);
    GC_EXPECT_EQ(ElfUnloadQuiescence::ImageAddressMap::LookupFunctionDescriptor(entries, 0x1000, descB), descBefore);
}

GC_TEST(MachOFuncDescLookup, ImageAddressMapFindFunctionDescriptorDelegatesHint)
{
    ElfUnloadQuiescence::ImageAddressMap map;
    for (const auto& entry : BuildSortedDuplicateTable()) {
        map.functionRanges.push_back({ entry.startPC, entry.startPC + 16, entry.descriptor });
    }
    map.maxPC = map.functionRanges.back().endPC;
    GC_EXPECT_EQ(map.FindFunctionDescriptor(0x2000, 0x20020), static_cast<Uptr>(0x20020));
    GC_EXPECT_EQ(map.FindFunctionDescriptor(0x2000, 0x20030), static_cast<Uptr>(0x20030));
    GC_EXPECT_EQ(map.FindFunctionDescriptor(0x2000, 0), static_cast<Uptr>(0x20010));
    GC_EXPECT_EQ(map.FindFunctionDescriptor(0x2000, 0xdeadbeef), static_cast<Uptr>(0x20010));
    GC_EXPECT_EQ(map.FindFunctionDescriptor(0x9999, 0x20020), static_cast<Uptr>(0));
}
