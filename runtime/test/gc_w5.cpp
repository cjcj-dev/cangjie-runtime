// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

#include <algorithm>
#include <cstring>
#if defined(__linux__)
#include <sys/mman.h>
#include <unistd.h>
#endif

#include "gc_unittest.hpp"
#include "Heap/z/zArrayCopy.inline.hpp"
#include "Heap/z/zDirector.hpp"
#include "Heap/z/zHeap.hpp"
#include "Heap/z/zHeuristics.hpp"
#include "Heap/z/zRelocationSetSelector.hpp"
#include "Heap/z/zThreadLocalAllocBuffer.hpp"
#include "zunittest.hpp"

namespace MapleRuntime::GcUnit {
GC_TEST(Startup, BusyRefillBudgetReachedBeforeFirstSample)
{
    TLABRefillRate rate;
    constexpr uint64_t window = 4000000;
    constexpr size_t budget = 256 * window / 1000;
    rate.Observe(0, 1);
    rate.Observe(budget, window / 4);
    GC_EXPECT_FALSE(rate.IsBusy());
    rate.Observe(8, window / 2);
    GC_EXPECT_TRUE(rate.IsBusy());
    GC_EXPECT_EQ(rate.SmallObjectCap(), 64 * KB);
    // Even a fast partial window does not count towards the 256 KiB tier.
    rate.Observe(4 * window, window + 1);
    GC_EXPECT_EQ(rate.SmallObjectCap(), 64 * KB);
    rate.Observe(0, 6 * window);
    GC_EXPECT_FALSE(rate.IsBusy());
}

GC_TEST(Startup, FirstWarmupLeavesRoomForEden)
{
    SoftMaxHeapSize.store(64 * MB);
    GC_EXPECT_EQ(ZSoftMaxPolicy::warmup_threshold(64 * MB, 256 * MB, 0), 32 * MB);
    GC_EXPECT_EQ(ZSoftMaxPolicy::warmup_threshold(56 * MB, 56 * MB, 0), 8 * MB);
    GC_EXPECT_EQ(ZSoftMaxPolicy::warmup_threshold(16 * MB, 16 * MB, 0), 4 * MB);
    ZSoftMaxExplicitlySet = true;
    GC_EXPECT_EQ(ZSoftMaxPolicy::warmup_threshold(64 * MB, 256 * MB, 0), 64 * MB / 10);
}

GC_TEST(Startup, LargeHeapWarmupScalesWithoutPrimingMorePages)
{
    const size_t maximum = size_t{16} * GB;
    const size_t initial = ZHeuristics::initial_soft_max(maximum);
    SoftMaxHeapSize.store(initial);
    GC_EXPECT_EQ(initial, 512 * MB);
    GC_EXPECT_EQ(ZHeuristics::initial_soft_max(2 * GB), 64 * MB);
    GC_EXPECT_EQ(ZHeuristics::initial_soft_max(64ULL * GB), initial);
    GC_EXPECT_EQ(ZHeuristics::initial_cache_size(maximum), 4 * ZGranuleSize);
    GC_EXPECT_EQ(ZSoftMaxPolicy::warmup_threshold(initial, maximum, 0), 480 * MB);
}

GC_COMPONENT_TEST(Startup, GrowingContiguousCacheLeavesBackingUntouched)
{
    EnsureZAddressDomain();
    ZTestHeapMapping mapping(4 * ZGranuleSize);
    ZMappedCache cache;
    const auto start = mapping.offset();
    auto* bytes = static_cast<unsigned char*>(mapping.base());
    std::memset(bytes, 0xa5, mapping.size());
    cache.insert(ZVirtualMemory(start, 2 * ZGranuleSize));
    cache.insert(ZVirtualMemory(start + 2 * ZGranuleSize, 2 * ZGranuleSize));
    GC_EXPECT_EQ(cache.remove_contiguous(mapping.size()).size(), mapping.size());
    GC_EXPECT_TRUE(std::all_of(bytes, bytes + mapping.size(), [](unsigned char b) { return b == 0xa5; }));
}

#if defined(__linux__)
GC_COMPONENT_TEST(Startup, FirstEdenGranuleStaysSparse)
{
    EnsureZAddressDomain();
    GC_EXPECT_EQ(setenv("cjHeapBacking", "anon", 1), 0);
    unsetenv("cjUseTransparentHugePages");
    SoftMaxHeapSize.store(64 * MB);
    ZTestHeapMapping mapping(64 * MB);
    auto* base = static_cast<volatile unsigned char*>(mapping.base());
    base[0] = 1;
    // A 2 MiB first-touch fault also makes the last base page resident.
    const size_t page = static_cast<size_t>(sysconf(_SC_PAGESIZE));
    auto* last = reinterpret_cast<void*>(mapping.address() + ZGranuleSize - page);
    unsigned char status = 0;
    GC_EXPECT_EQ(mincore(last, page, &status), 0);
    GC_EXPECT_EQ(status & 1, 0);
    GC_EXPECT_EQ(base[0], 1);
}
#endif

GC_TEST(Tenuring, ShrinkingSurvivorsWithExpansionRoom)
{
    SoftMaxHeapSize.store(144 * MB);
    auto& young = Heap::GetHeap().young();
    TenuringInputs in;
    in.softMaxCapacity = 144 * MB;
    in.liveByAge[0] = 26 * MB;
    in.liveByAge[1] = 18 * MB;
    in.youngGarbage = 28 * MB;
    in.youngAllocated = 52 * MB;
    young.SelectTenuringThreshold(in);
    GC_EXPECT_EQ(young.tenuring_threshold(), 2u);
    in.youngGarbage = 0;
    young.SelectTenuringThreshold(in);
    GC_EXPECT_EQ(young.tenuring_threshold(), 1u);
    in.promoteAll = true;
    young.SelectTenuringThreshold(in);
    GC_EXPECT_EQ(young.tenuring_threshold(), 0u);
}

GC_TEST(Tenuring, SparseTailDoesNotPromoteEdenSurvivors)
{
    SoftMaxHeapSize.store(144 * MB);
    TenuringInputs in;
    in.softMaxCapacity = 144 * MB;
    in.liveByAge[0] = 38 * MB;
    in.liveByAge[1] = 6 * MB;
    in.liveByAge[2] = MB;
    in.liveByAge[3] = 242 * KB;
    in.liveByAge[4] = 34 * KB;
    in.liveByAge[5] = 5 * KB;
    in.liveByAge[6] = 50 * KB;
    in.youngGarbage = 32 * MB;
    in.youngAllocated = 48 * MB;
    auto& young = Heap::GetHeap().young();
    young.SelectTenuringThreshold(in);
    GC_EXPECT_EQ(young.tenuring_threshold(), 7u);
    in.youngAllocated = Heap::GetHeap().page_allocator().current_max_capacity();
    young.SelectTenuringThreshold(in);
    GC_EXPECT_EQ(young.tenuring_threshold(), 1u);
}

#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
GC_TEST(ArrayCopyVector, CheckWholeWideBatchBeforePublishing)
{
    const bool wide = __builtin_cpu_supports("avx512f");
    if (!wide && !__builtin_cpu_supports("avx2")) { return; }
    const size_t words = wide ? 64 : 16;
    alignas(64) uintptr_t source[66]{};
    alignas(64) uintptr_t destination[66]{};
    auto* src = source + 1;
    auto* dst = destination + 1;
    for (size_t i = 0; i < words; i += 2) {
        src[i] = UINTPTR_MAX - i;
        src[i + 1] = ZPointerStoreGoodMask | ZPointerReservedMask;
    }
    auto copy = [&] {
        auto* to = reinterpret_cast<std::byte*>(dst);
        auto* from = reinterpret_cast<std::byte*>(src);
        return wide ? ZArrayCopy::Avx512<2, 1>(to, from, words) : ZArrayCopy::Avx2<2, 1>(to, from, words);
    };
    src[words - 1] |= ZPointerLoadBadMask;
    GC_EXPECT_EQ(copy(), words);
    GC_EXPECT_EQ(dst[0], 0u);
    src[words - 1] = ZPointerStoreGoodMask;
    dst[words - 1] = ZPointerStoreBadMask;
    GC_EXPECT_EQ(copy(), words);
    GC_EXPECT_EQ(dst[0], 0u);
    dst[words - 1] = 0;
    GC_EXPECT_EQ(copy(), 0u);
    for (size_t i = 0; i < words; i += 2) {
        GC_EXPECT_EQ(dst[i], src[i]);
        GC_EXPECT_EQ(dst[i + 1], ZPointerStoreGoodMask);
    }
    GC_EXPECT_EQ(destination[0], 0u);
    GC_EXPECT_EQ(destination[words + 1], 0u);
}
#endif
} // namespace MapleRuntime::GcUnit
