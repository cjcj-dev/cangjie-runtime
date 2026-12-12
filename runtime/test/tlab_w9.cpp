// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

#include "Common/MemCommon.h"
#include "Heap/Allocator/LocalObjectAllocator.h"
#include "Mutator/Mutator.h"
#include "gc_unittest.hpp"

#include <cstring>
#include <sys/mman.h>
#include <unistd.h>
#include <vector>

namespace MapleRuntime::GcUnit {
GC_TEST(Wave9TLAB, LargestCachedChunkIsClearedOnReuse)
{
    auto& allocator = LocalObjectAllocator::Instance();
    Mutator owner;
    FrameAddress frame{};
    allocator.StartRegion(owner, &frame);
    auto* first = reinterpret_cast<unsigned char*>(allocator.Allocate(owner, MAX_BYTES));
    GC_EXPECT_TRUE(first != nullptr);
    std::memset(first, 0xab, MAX_BYTES);
    allocator.EndRegion(owner, &frame);

    allocator.StartRegion(owner, &frame);
    auto* next = reinterpret_cast<unsigned char*>(allocator.Allocate(owner, MAX_BYTES));
    GC_EXPECT_TRUE(next != nullptr);
    for (size_t i = 0; i < MAX_BYTES; ++i) {
        GC_EXPECT_EQ(next[i], 0);
    }
    allocator.EndRegion(owner, &frame);
}

GC_TEST(Wave9TLAB, FreshNativeMappingStaysDemandZero)
{
    auto& allocator = LocalObjectAllocator::Instance();
    Mutator owner;
    FrameAddress frame{};
    allocator.StartRegion(owner, &frame);
    constexpr size_t bytes = 2 * MAX_BYTES;
    auto* memory = reinterpret_cast<unsigned char*>(allocator.Allocate(owner, bytes));
    GC_EXPECT_TRUE(memory != nullptr);
    // Sample residency before reading the payload faults in zero pages.
    const size_t page = getpagesize();
    std::vector<unsigned char> resident((bytes + page - 1) / page);
    GC_EXPECT_EQ(mincore(memory, bytes, resident.data()), 0);
    for (size_t i = 0; i < bytes; i += page) {
        GC_EXPECT_EQ(memory[i], 0);
    }
    allocator.EndRegion(owner, &frame);
    for (unsigned char state : resident) {
        GC_EXPECT_EQ(state & 1, 0);
    }
}

GC_TEST(Wave9TLAB, OddSizesRollbackAcrossNativeChunks)
{
    auto& allocator = LocalObjectAllocator::Instance();
    Mutator owner;
    FrameAddress outer{}, inner{};
    allocator.StartRegion(owner, &outer);
    const MAddress first = allocator.Allocate(owner, 9);
    GC_EXPECT_NE(first, MAddress{0});
    allocator.StartRegion(owner, &inner);
    const MAddress second = allocator.Allocate(owner, 17);
    GC_EXPECT_EQ(second, first + 16);
    std::memset(reinterpret_cast<void*>(second), 0xab, 24);
    GC_EXPECT_NE(allocator.Allocate(owner, 4097), MAddress{0});
    allocator.EndRegion(owner, &inner);
    GC_EXPECT_EQ(allocator.Allocate(owner, SIZE_MAX), MAddress{0});
    GC_EXPECT_EQ(allocator.Allocate(owner, 24), second);
    for (size_t i = 0; i < 24; ++i) {
        GC_EXPECT_EQ(reinterpret_cast<unsigned char*>(second)[i], 0);
    }
    allocator.EndRegion(owner, &outer);
}
} // namespace MapleRuntime::GcUnit
