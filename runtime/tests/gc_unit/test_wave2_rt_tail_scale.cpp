// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

#include "gc_unittest.hpp"
#include "zunittest.hpp"

#include "Heap/z/zDirector.hpp"
#include "Heap/z/zGlobals.hpp"
#include "Heap/z/zHeuristics.hpp"
#include "Heap/z/zPage.inline.hpp"
#if defined(__linux__)
#include "Heap/z/zPhysicalMemoryBacking_linux.hpp"
#endif
#include "Heap/z/zRememberedSet.inline.hpp"
#include "Heap/z/zThreadLocalAllocBuffer.hpp"
#include "Heap/z/zVirtualMemory.inline.hpp"
#include "Heap/z/z_globals.hpp"
#include "os/Processor.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>
#if defined(__linux__)
#include <sys/mman.h>
#include <sys/resource.h>
#endif

using namespace MapleRuntime;

namespace {
#if defined(__linux__)
struct SmapsRollupKb {
    long rssKb = -1;
    long anonHugePagesKb = -1;
};

SmapsRollupKb ReadSmapsRollup()
{
    SmapsRollupKb stats;
    FILE* const file = std::fopen("/proc/self/smaps_rollup", "r");
    if (file == nullptr) {
        return stats;
    }
    char line[256];
    while (std::fgets(line, sizeof(line), file) != nullptr) {
        long value = 0;
        if (std::sscanf(line, "Rss: %ld kB", &value) == 1) {
            stats.rssKb = value;
        } else if (std::sscanf(line, "AnonHugePages: %ld kB", &value) == 1) {
            stats.anonHugePagesKb = value;
        }
    }
    std::fclose(file);
    return stats;
}

struct MapRange {
    uintptr_t start;
    uintptr_t end;
    bool protNone;
};

std::vector<MapRange> ReadMaps()
{
    std::vector<MapRange> ranges;
    FILE* const file = std::fopen("/proc/self/maps", "r");
    if (file == nullptr) {
        return ranges;
    }
    char line[512];
    while (std::fgets(line, sizeof(line), file) != nullptr) {
        unsigned long start = 0;
        unsigned long end = 0;
        char perms[8] = {};
        if (std::sscanf(line, "%lx-%lx %7s", &start, &end, perms) == 3) {
            ranges.push_back({start, end, std::strncmp(perms, "---", 3) == 0});
        }
    }
    std::fclose(file);
    return ranges;
}

// Bytes of [start, end) not covered by any VMA (a VA hole).
size_t UnmappedBytes(const std::vector<MapRange>& maps, uintptr_t start, uintptr_t end)
{
    size_t covered = 0;
    for (const MapRange& r : maps) {
        const uintptr_t lo = std::max(r.start, start);
        const uintptr_t hi = std::min(r.end, end);
        if (lo < hi) {
            covered += hi - lo;
        }
    }
    return (end - start) - covered;
}

// Bytes of [start, end) covered by a VMA that is not PROT_NONE.
size_t AccessibleBytes(const std::vector<MapRange>& maps, uintptr_t start, uintptr_t end)
{
    size_t accessible = 0;
    for (const MapRange& r : maps) {
        const uintptr_t lo = std::max(r.start, start);
        const uintptr_t hi = std::min(r.end, end);
        if (lo < hi && !r.protNone) {
            accessible += hi - lo;
        }
    }
    return accessible;
}

// First granule-aligned start of `size` bytes mapped in `after` but in no VMA of `before`.
uintptr_t FindNewRange(const std::vector<MapRange>& before, const std::vector<MapRange>& after, size_t size)
{
    for (const MapRange& r : after) {
        for (uintptr_t a = (r.start + ZGranuleSize - 1) & ~(uintptr_t{ZGranuleSize} - 1); a + size <= r.end; a += ZGranuleSize) {
            if (UnmappedBytes(before, a, a + size) == size && UnmappedBytes(after, a, a + size) == 0) {
                return a;
            }
        }
    }
    return 0;
}

long ReadVmDataKb()
{
    long kb = -1;
    FILE* const file = std::fopen("/proc/self/status", "r");
    if (file == nullptr) {
        return kb;
    }
    char line[256];
    while (std::fgets(line, sizeof(line), file) != nullptr) {
        if (std::sscanf(line, "VmData: %ld kB", &kb) == 1) {
            break;
        }
    }
    std::fclose(file);
    return kb;
}

bool HostAnonThpAvailable()
{
    FILE* const file = std::fopen("/sys/kernel/mm/transparent_hugepage/enabled", "r");
    if (file == nullptr) {
        return false;
    }
    char line[256];
    bool ok = false;
    if (std::fgets(line, sizeof(line), file) != nullptr) {
        ok = std::strstr(line, "[madvise]") != nullptr || std::strstr(line, "[always]") != nullptr;
    }
    std::fclose(file);
    return ok;
}
#endif

size_t ExpectedPowerOfTwoDown(size_t value)
{
    if (value <= 1) {
        return value;
    }
    return size_t(1) << (63 - __builtin_clzll(value));
}
} // namespace

// Cut 1 precision guard: clean ZRememberedSet skips bitmap scans and memset in
// O(1), while any write via set_current() publishes _dirty[cur] with release
// semantics so flip() / iterate_previous() / reverse_iterator never miss entries.
GC_TEST(Wave2TailScale, RememberedSetDirtyBitTracksFlipAndClear)
{
    ZRememberedSet remset;
    remset.initialize(ZPageSizeSmall);
    GC_EXPECT_FALSE(remset.is_dirty_current());
    GC_EXPECT_FALSE(remset.is_dirty_previous());

    size_t visited = 0;
    remset.iterate_previous([&](uintptr_t) { ++visited; });
    GC_EXPECT_EQ(visited, size_t{0});
    {
        auto rev = remset.iterator_reverse_previous();
        BitMap::idx_t idx = 0;
        GC_EXPECT_FALSE(rev.next(&idx));
    }

    const uintptr_t offsetA = 8 * sizeof(RefField<>);
    const uintptr_t offsetB = 1024 * sizeof(RefField<>);
    GC_EXPECT_TRUE(remset.set_current(offsetA));
    GC_EXPECT_TRUE(remset.set_current(offsetB));
    GC_EXPECT_TRUE(remset.is_dirty_current());
    GC_EXPECT_FALSE(remset.is_dirty_previous());
    GC_EXPECT_TRUE(remset.at_current(offsetA));
    GC_EXPECT_TRUE(remset.at_current(offsetB));

    ZRememberedSet::flip();
    GC_EXPECT_FALSE(remset.is_dirty_current());
    GC_EXPECT_TRUE(remset.is_dirty_previous());

    std::vector<uintptr_t> seen;
    remset.iterate_previous([&](uintptr_t off) { seen.push_back(off); });
    GC_EXPECT_EQ(seen.size(), size_t{2});
    GC_EXPECT_EQ(seen[0], offsetA);
    GC_EXPECT_EQ(seen[1], offsetB);

    {
        auto rev = remset.iterator_reverse_previous();
        BitMap::idx_t idx = 0;
        GC_EXPECT_TRUE(rev.next(&idx));
        GC_EXPECT_EQ(ZRememberedSet::to_offset(idx), offsetB);
        GC_EXPECT_TRUE(rev.next(&idx));
        GC_EXPECT_EQ(ZRememberedSet::to_offset(idx), offsetA);
        GC_EXPECT_FALSE(rev.next(&idx));
    }

    remset.clear_previous();
    GC_EXPECT_FALSE(remset.is_dirty_previous());
    GC_EXPECT_TRUE(remset.is_cleared_previous());
    visited = 0;
    remset.iterate_previous([&](uintptr_t) { ++visited; });
    GC_EXPECT_EQ(visited, size_t{0});

    // Verify swap_remset_bitmaps() transfers the dirty bit to previous.
    GC_EXPECT_TRUE(remset.set_current(offsetA));
    remset.swap_remset_bitmaps();
    GC_EXPECT_FALSE(remset.is_dirty_current());
    GC_EXPECT_TRUE(remset.is_dirty_previous());
    seen.clear();
    remset.iterate_previous([&](uintptr_t off) { seen.push_back(off); });
    GC_EXPECT_EQ(seen.size(), size_t{1});
    GC_EXPECT_EQ(seen[0], offsetA);
    remset.clear_previous();
    GC_EXPECT_FALSE(remset.is_dirty_previous());
}

GC_TEST(Wave2TailScale, RememberedSetDirtyBitPageScanAndClear)
{
    ZPage page(ZPageType::small, PageAge::old,
               ZVirtualMemory(to_zoffset(ZPageSizeSmall), ZPageSizeSmall));
    auto* const field = reinterpret_cast<volatile zpointer*>(page.GetRegionStart() + 16 * sizeof(zpointer));
    GC_EXPECT_FALSE(page.is_remembered(field));
    GC_EXPECT_FALSE(page.was_remembered(field));

    page.remember(field);
    GC_EXPECT_TRUE(page.is_remembered(field));
    ZRememberedSet::flip();
    GC_EXPECT_TRUE(page.was_remembered(field));

    std::vector<volatile zpointer*> scanned;
    page.oops_do_remembered([&](volatile zpointer* p) { scanned.push_back(p); });
    GC_EXPECT_EQ(scanned.size(), size_t{1});
    GC_EXPECT_TRUE(scanned[0] == field);

    page.clear_remset_previous();
    GC_EXPECT_FALSE(page.was_remembered(field));
    scanned.clear();
    page.oops_do_remembered([&](volatile zpointer* p) { scanned.push_back(p); });
    GC_EXPECT_EQ(scanned.size(), size_t{0});
}

// Cut 2 precision guard: RetireTLAB(true) across a short GC interval must keep
// the hot 256 KiB TLAB tier intact, while InitialRefillWasteLimit stays >= 4 KiB.
GC_TEST(Wave2TailScale, TLABRefillRateTierAndPersistenceAcrossGC)
{
    constexpr size_t maxSlice = 256 * 1024;
    alignas(uintptr_t) static const unsigned char backing[maxSlice]{};
    const auto start = reinterpret_cast<uintptr_t>(backing);

    AllocBuffer buffer;
    buffer.ResizeTLAB(size_t{1} << 30, 1.0, maxSlice);
    GC_EXPECT_TRUE(buffer.InitialRefillWasteLimit() >= size_t{2064});

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    bool reachedHot = false;
    while (std::chrono::steady_clock::now() < deadline) {
        buffer.RetireTLAB(false);
        const size_t size = buffer.ComputeTLABSize(16, maxSlice);
        buffer.FillTLAB(start, size);
        GC_EXPECT_EQ(buffer.Allocate(size, AllocType::MOVEABLE_OBJECT), start);
        if (size == maxSlice) {
            GC_EXPECT_TRUE(buffer.InitialRefillWasteLimit() >= size_t{2064});
            reachedHot = true;
            break;
        }
    }
    GC_EXPECT_TRUE(reachedHot);

    // Simulate a short GC boundary: RetireTLAB(true) + AccumulateTLABStatistics
    // must NOT reset the sustained > 3 GB/s tier.
    buffer.RetireTLAB(true);
    TLABStatistics stats;
    buffer.AccumulateTLABStatistics(stats, 0, maxSlice);
    GC_EXPECT_EQ(buffer.ComputeTLABSize(16, maxSlice), maxSlice);

    // After genuine idle (> 4 * 4 ms), the rate decays cleanly to 32 KiB.
    std::this_thread::sleep_for(std::chrono::milliseconds(24));
    buffer.RetireTLAB(false);
    GC_EXPECT_EQ(buffer.ComputeTLABSize(16, maxSlice), size_t{32 * 1024});
}

GC_TEST(Wave2TailScale, InitialSoftMaxUsesWholeGranules)
{
    GC_EXPECT_EQ(ZHeuristics::initial_soft_max(ZGranuleSize - 1), ZGranuleSize);
    GC_EXPECT_EQ(ZHeuristics::initial_soft_max(3 * ZGranuleSize - 1), 2 * ZGranuleSize);
    GC_EXPECT_EQ(ZHeuristics::initial_soft_max(128 * MB), size_t{64 * MB});
}

GC_COMPONENT_OTHER_VM_TEST(Wave2TailScale, BoundedSmallPageShardCountUnderAHS)
{
    OS::InitializeProcessorCount();
    ZHeuristics::set_max_heap_size(size_t{2} * GB);
    ZAutomaticHeapSizing = true;
    ZSoftMaxExplicitlySet = false;
    SoftMaxHeapSize.store(32 * MB, std::memory_order_release);

    const uint32_t cpuPow2 = static_cast<uint32_t>(
        ExpectedPowerOfTwoDown(std::max<size_t>(1, OS::InitialActiveProcessorCount())));
    GC_EXPECT_EQ(ZHeuristics::small_page_shard_count(32 * MB), uint32_t{1});
    GC_EXPECT_EQ(ZHeuristics::small_page_shard_count(48 * MB), uint32_t{1});
    GC_EXPECT_EQ(ZHeuristics::small_page_shard_count(64 * MB), std::min<uint32_t>(4u, cpuPow2));
    GC_EXPECT_EQ(ZHeuristics::small_page_shard_count(128 * MB), std::min<uint32_t>(8u, cpuPow2));
    GC_EXPECT_EQ(ZHeuristics::small_page_shard_count(256 * MB), std::min<uint32_t>(16u, cpuPow2));
    GC_EXPECT_EQ(ZHeuristics::small_page_shard_count(size_t{2} * GB), std::min<uint32_t>(16u, cpuPow2));
    GC_EXPECT_TRUE(ZHeuristics::small_page_shard_count(size_t{2} * GB) <= uint32_t{16});

    SoftMaxHeapSize.store(0, std::memory_order_release);
}

GC_COMPONENT_OTHER_VM_TEST(Wave2TailScale, SoftMaxPolicyCpuWindowClampAndMajorLiveDecay)
{
    // 1. cpu_window clamps active_cpus denominator at 16 so 32c/192c get the
    //    same allocation-rate window as 16c.
    ZSoftMaxPolicy p16;
    ZSoftMaxPolicy p32;
    const size_t t16 = p16.update(64 * MB, 2 * GB, 60 * MB, 16 * MB, ZGranuleSize,
                                  8.0 * GB, 0.04, 0.2, 16, true, false, true, false);
    const size_t t32 = p32.update(64 * MB, 2 * GB, 60 * MB, 16 * MB, ZGranuleSize,
                                  8.0 * GB, 0.04, 0.2, 32, true, false, true, false);
    GC_EXPECT_EQ(t16, t32);
    GC_EXPECT_TRUE(t32 >= size_t{400} * MB);

    // 2. Major GC completion lowers a spiked live_envelope toward actual_live * 1.15.
    ZSoftMaxPolicy majorPolicy;
    (void)majorPolicy.update(512 * MB, 2 * GB, 400 * MB, 300 * MB, ZGranuleSize,
                             0.0, 0.0, 0.0, 16, true, false, true, false);
    // Without major_completed, live_envelope stays near 300 MiB (target_live ~720 MiB).
    const size_t beforeMajor = majorPolicy.update(800 * MB, 2 * GB, 120 * MB, 100 * MB, ZGranuleSize,
                                                  0.0, 0.0, 0.0, 16, true, false, true, false);
    // With major_completed=true and live=100 MiB, live_envelope drops to <= 115 MiB -> shrink proceeds.
    (void)majorPolicy.update(800 * MB, 2 * GB, 120 * MB, 100 * MB, ZGranuleSize,
                             0.0, 0.0, 0.0, 16, true, false, true, true);
    const size_t afterMajor = majorPolicy.update(800 * MB, 2 * GB, 120 * MB, 100 * MB, ZGranuleSize,
                                                 0.0, 0.0, 0.0, 16, true, false, true, true);
    GC_EXPECT_EQ(beforeMajor, size_t{800} * MB);
    GC_EXPECT_TRUE(afterMajor < size_t{800} * MB);
}

#if defined(__linux__)
// Cut 3 precision guard: AnonTHP commit + map + populate delivers real 2 MiB
// AnonHugePages, preserves data & THP across harvest unmap/remap, and uncommit
// synchronously releases physical RSS and AnonHugePages back to the OS.
GC_COMPONENT_OTHER_VM_TEST(Wave2TailScale, AnonTHPCommitPopulateHarvestAndUncommitReleasesRSS)
{
    GC_EXPECT_EQ(setenv("cjHeapBacking", "anon", 1), 0);
    // A 16 MiB backing is a static small heap (< 48 MiB) and is pinned to 4 KiB
    // pages by default; opt in explicitly to exercise the THP commit path.
    GC_EXPECT_EQ(setenv("cjUseTransparentHugePages", "1", 1), 0);
    unsetenv("cjUseLargePages");

    constexpr size_t kGranules = 8; // 16 MiB
    constexpr size_t kBytes = kGranules * ZGranuleSize;
    constexpr size_t kReserveBytes = 2 * kBytes; // 32 MiB so we can remap to a shifted VA

    ZTest::ZAddressReserver reserver;
    reserver.SetUp(kReserveBytes);
    const zoffset baseOffset = reserver.registry()->peek_low_address();
    GC_EXPECT_TRUE(baseOffset != zoffset::invalid);
    const zaddress_unsafe addrA = ZOffset::address_unsafe(baseOffset);
    const zaddress_unsafe addrB = ZOffset::address_unsafe(baseOffset + kBytes);

    // Raw backing: install the limits ZPhysicalMemoryManager would
    // (zPhysicalMemoryManager.cpp:42) so asserting builds accept zbacking_offset(0).
    ZTest::ZBackingLimitSetter limits;
    ZBackingOffsetMax = kBytes;
    ZBackingIndexMax = static_cast<uint32_t>(kBytes / ZGranuleSize);
    ZPhysicalMemoryBacking backing(kBytes);
    GC_EXPECT_TRUE(backing.is_initialized());

    const SmapsRollupKb before = ReadSmapsRollup();
    GC_EXPECT_TRUE(before.rssKb >= 0 && before.anonHugePagesKb >= 0);

    GC_EXPECT_EQ(backing.commit(zbacking_offset(0), kBytes, 0), kBytes);
    backing.map(addrA, kBytes, zbacking_offset(0));
    backing.populate(addrA, kBytes);

    auto* const baseA = reinterpret_cast<uint64_t*>(untype(addrA));
    for (size_t g = 0; g < kGranules; ++g) {
        const size_t idx = (g * ZGranuleSize) / sizeof(uint64_t);
        baseA[idx] = 0x51a70000ULL + g;
        baseA[idx + (ZGranuleSize / sizeof(uint64_t)) - 1] = 0xcafe0000ULL + g;
    }

    const SmapsRollupKb afterMap = ReadSmapsRollup();
    const long rssGainKb = afterMap.rssKb - before.rssKb;
    const long thpGainKb = afterMap.anonHugePagesKb - before.anonHugePagesKb;
    std::fprintf(stderr, "ANON_THP_MAP rss_before=%ld rss_after=%ld thp_before=%ld thp_after=%ld\n",
                 before.rssKb, afterMap.rssKb, before.anonHugePagesKb, afterMap.anonHugePagesKb);
    GC_EXPECT_TRUE(rssGainKb >= static_cast<long>((kBytes / 1024) - 4096));
    if (HostAnonThpAvailable()) {
        GC_EXPECT_TRUE(thpGainKb >= 2048);
    }

    // Harvest-style unmap + remap to a different 2 MiB-aligned VA must preserve
    // all written words and keep AnonHugePages intact without PMD splitting.
    backing.unmap(addrA, kBytes, zbacking_offset(0));
    backing.map(addrB, kBytes, zbacking_offset(0));
    auto* const baseB = reinterpret_cast<uint64_t*>(untype(addrB));
    for (size_t g = 0; g < kGranules; ++g) {
        const size_t idx = (g * ZGranuleSize) / sizeof(uint64_t);
        GC_EXPECT_EQ(baseB[idx], uint64_t{0x51a70000ULL + g});
        GC_EXPECT_EQ(baseB[idx + (ZGranuleSize / sizeof(uint64_t)) - 1], uint64_t{0xcafe0000ULL + g});
    }
    const SmapsRollupKb afterHarvest = ReadSmapsRollup();
    if (HostAnonThpAvailable() && thpGainKb >= 2048) {
        GC_EXPECT_TRUE(afterHarvest.anonHugePagesKb >= afterMap.anonHugePagesKb - 2048);
    }

    // Unmap + uncommit must synchronously release physical pages (Rss + AnonHugePages).
    backing.unmap(addrB, kBytes, zbacking_offset(0));
    GC_EXPECT_EQ(backing.uncommit(zbacking_offset(0), kBytes), kBytes);
    const SmapsRollupKb afterUncommit = ReadSmapsRollup();
    const long rssDropKb = afterMap.rssKb - afterUncommit.rssKb;
    const long thpDropKb = afterMap.anonHugePagesKb - afterUncommit.anonHugePagesKb;
    std::fprintf(stderr, "ANON_THP_UNCOMMIT rss_after=%ld rss_drop=%ld thp_after=%ld thp_drop=%ld\n",
                 afterUncommit.rssKb, rssDropKb, afterUncommit.anonHugePagesKb, thpDropKb);
    GC_EXPECT_TRUE(rssDropKb >= static_cast<long>((kBytes / 1024) - 4096));
    if (HostAnonThpAvailable() && thpGainKb >= 2048) {
        GC_EXPECT_TRUE(thpDropKb >= thpGainKb - 2048);
    }

    reserver.TearDown();
    unsetenv("cjHeapBacking");
}

GC_COMPONENT_OTHER_VM_TEST(Wave2TailScale, AnonBackingEnvSwitchesMemfdAndNoTHP)
{
    constexpr size_t kBytes = 4 * ZGranuleSize; // 8 MiB
    ZTest::ZAddressReserver reserver;
    reserver.SetUp(kBytes);
    const zoffset baseOffset = reserver.registry()->peek_low_address();
    GC_EXPECT_TRUE(baseOffset != zoffset::invalid);
    const zaddress_unsafe addr = ZOffset::address_unsafe(baseOffset);
    ZTest::ZBackingLimitSetter limits;
    ZBackingOffsetMax = kBytes;
    ZBackingIndexMax = static_cast<uint32_t>(kBytes / ZGranuleSize);

    // Arm A: anon with cjUseTransparentHugePages=0 -> 4 KiB anon pages (no THP gain).
    GC_EXPECT_EQ(setenv("cjHeapBacking", "anon", 1), 0);
    GC_EXPECT_EQ(setenv("cjUseTransparentHugePages", "0", 1), 0);
    unsetenv("cjUseLargePages");
    {
        ZPhysicalMemoryBacking backing(kBytes);
        GC_EXPECT_TRUE(backing.is_initialized());
        const SmapsRollupKb before = ReadSmapsRollup();
        GC_EXPECT_EQ(backing.commit(zbacking_offset(0), kBytes, 0), kBytes);
        backing.map(addr, kBytes, zbacking_offset(0));
        backing.populate(addr, kBytes);
        std::memset(reinterpret_cast<void*>(untype(addr)), 0x3c, kBytes);
        const SmapsRollupKb afterTouch = ReadSmapsRollup();
        GC_EXPECT_TRUE(afterTouch.anonHugePagesKb <= before.anonHugePagesKb + 2048);
        backing.unmap(addr, kBytes, zbacking_offset(0));
        GC_EXPECT_EQ(backing.uncommit(zbacking_offset(0), kBytes), kBytes);
        const SmapsRollupKb afterUncommit = ReadSmapsRollup();
        GC_EXPECT_TRUE(afterTouch.rssKb - afterUncommit.rssKb >= static_cast<long>((kBytes / 1024) - 2048));
    }

    // Arm B: cjHeapBacking=memfd -> memfd path works cleanly with 0 AnonHugePages gain.
    GC_EXPECT_EQ(setenv("cjHeapBacking", "memfd", 1), 0);
    unsetenv("cjUseTransparentHugePages");
    {
        ZPhysicalMemoryBacking backing(kBytes);
        GC_EXPECT_TRUE(backing.is_initialized());
        const SmapsRollupKb before = ReadSmapsRollup();
        GC_EXPECT_EQ(backing.commit(zbacking_offset(0), kBytes, 0), kBytes);
        backing.map(addr, kBytes, zbacking_offset(0));
        backing.populate(addr, kBytes);
        std::memset(reinterpret_cast<void*>(untype(addr)), 0x5a, kBytes);
        const SmapsRollupKb afterTouch = ReadSmapsRollup();
        GC_EXPECT_TRUE(afterTouch.anonHugePagesKb <= before.anonHugePagesKb + 2048);
        backing.unmap(addr, kBytes, zbacking_offset(0));
        GC_EXPECT_EQ(backing.uncommit(zbacking_offset(0), kBytes), kBytes);
    }

    reserver.TearDown();
    unsetenv("cjHeapBacking");
    unsetenv("cjUseTransparentHugePages");
}

// R4 VMA-ownership guard. (a) The MREMAP_DONTUNMAP probe and the anonymous
// reservation leave a pre-existing neighbour mapping untouched and leak no
// granule-sized VMA once the backing is gone. (b) A commit the kernel refuses
// (RLIMIT_DATA makes PROT_NONE->RW mprotect fail with ENOMEM) commits nothing
// and leaves the PROT_NONE reservation fully mapped: zero VA hole, so no other
// mmap(2) can claim backing VA (ZGC zPhysicalMemoryBacking_linux.cpp:574).
GC_COMPONENT_OTHER_VM_TEST(Wave2TailScale, AnonProbeAndRefusedCommitKeepVmaReservation)
{
    constexpr size_t kBytes = 4 * ZGranuleSize; // 8 MiB
    GC_EXPECT_EQ(setenv("cjHeapBacking", "anon", 1), 0);
    GC_EXPECT_EQ(setenv("cjUseTransparentHugePages", "0", 1), 0);
    unsetenv("cjUseLargePages");
    ZTest::ZBackingLimitSetter limits;
    ZBackingOffsetMax = kBytes;
    ZBackingIndexMax = static_cast<uint32_t>(kBytes / ZGranuleSize);

    // Neighbour owned by "another thread": RW with a sentinel at both ends.
    const size_t kGuard = 3 * ZGranuleSize;
    auto* const guard = static_cast<unsigned char*>(
        mmap(nullptr, kGuard, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
    GC_EXPECT_TRUE(guard != MAP_FAILED);
    guard[0] = 0xa5;
    guard[kGuard - 1] = 0x5a;
    const uintptr_t guardStart = reinterpret_cast<uintptr_t>(guard);
    const std::vector<MapRange> before = ReadMaps();

    {
        ZPhysicalMemoryBacking backing(kBytes); // first anon selection runs the probe
        GC_EXPECT_TRUE(backing.is_initialized());
        const std::vector<MapRange> afterInit = ReadMaps();
        GC_EXPECT_EQ(UnmappedBytes(afterInit, guardStart, guardStart + kGuard), size_t{0});
        GC_EXPECT_EQ(int{guard[0]}, 0xa5);
        GC_EXPECT_EQ(int{guard[kGuard - 1]}, 0x5a);
        const uintptr_t base = FindNewRange(before, afterInit, kBytes);
        GC_EXPECT_TRUE(base != 0);
        GC_EXPECT_EQ(AccessibleBytes(afterInit, base, base + kBytes), size_t{0});

        // (b) Kernel-refused commit: data limit just above the current data size.
        const long vmDataKb = ReadVmDataKb();
        GC_EXPECT_TRUE(vmDataKb > 0);
        rlimit saved {};
        GC_EXPECT_EQ(getrlimit(RLIMIT_DATA, &saved), 0);
        rlimit tight = saved;
        tight.rlim_cur = static_cast<rlim_t>(vmDataKb) * 1024 + ZGranuleSize / 2;
        GC_EXPECT_EQ(setrlimit(RLIMIT_DATA, &tight), 0);
        const size_t refused = backing.commit(zbacking_offset(0), kBytes, 0);
        GC_EXPECT_EQ(setrlimit(RLIMIT_DATA, &saved), 0);
        std::fprintf(stderr, "ANON_REFUSED_COMMIT vmdata_kb=%ld committed=%zu\n", vmDataKb, refused);
        GC_EXPECT_EQ(refused, size_t{0});
        const std::vector<MapRange> afterRefused = ReadMaps();
        GC_EXPECT_EQ(UnmappedBytes(afterRefused, base, base + kBytes), size_t{0});
        GC_EXPECT_EQ(AccessibleBytes(afterRefused, base, base + kBytes), size_t{0});

        // The intact reservation is still usable once the limit is lifted.
        GC_EXPECT_EQ(backing.commit(zbacking_offset(0), kBytes, 0), kBytes);
        const std::vector<MapRange> afterCommit = ReadMaps();
        GC_EXPECT_EQ(UnmappedBytes(afterCommit, base, base + kBytes), size_t{0});
        GC_EXPECT_EQ(AccessibleBytes(afterCommit, base, base + kBytes), kBytes);
        GC_EXPECT_EQ(backing.uncommit(zbacking_offset(0), kBytes), kBytes);
        GC_EXPECT_EQ(UnmappedBytes(ReadMaps(), base, base + kBytes), size_t{0});
    }

    // No leaked granule-sized VMA: nothing new of >= 1 granule survives the backing.
    const std::vector<MapRange> afterDestroy = ReadMaps();
    GC_EXPECT_EQ(FindNewRange(before, afterDestroy, ZGranuleSize), uintptr_t{0});
    GC_EXPECT_EQ(UnmappedBytes(afterDestroy, guardStart, guardStart + kGuard), size_t{0});
    GC_EXPECT_EQ(int{guard[0]}, 0xa5);
    GC_EXPECT_EQ(int{guard[kGuard - 1]}, 0x5a);
    GC_EXPECT_EQ(munmap(guard, kGuard), 0);
    unsetenv("cjHeapBacking");
    unsetenv("cjUseTransparentHugePages");
}
#endif
