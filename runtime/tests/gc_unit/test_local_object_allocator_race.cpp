// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#include "Heap/Allocator/LocalObjectAllocator.h"
#include "Mutator/Mutator.h"
#include "gc_heap_fixture.hpp"
#include "gc_unittest.hpp"

#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <signal.h>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

extern char** environ;

using namespace MapleRuntime;
using namespace MapleRuntime::GcUnit;

namespace {
// Re-use small glibc tcache bins matching RegionChunk / MutatorData / RegionFrame
// sizes with non-canonical sentinel words. Under proper synchronization no
// concurrent reader ever touches a released node; without synchronization, a
// stale pointer dereference faults immediately and deterministically.
void ChurnFreedSmallBlocks(size_t rounds)
{
    constexpr uint64_t kSentinel = 0xdeadbeef00000001ULL;
    std::array<uint64_t*, 8> blocks40{};
    std::array<uint64_t*, 4> blocks64{};
    for (size_t r = 0; r < rounds; ++r) {
        for (auto*& ptr : blocks40) {
            ptr = new uint64_t[5]; // 40 B (RegionChunk / MutatorData size class)
            for (size_t i = 0; i < 5; ++i) {
                ptr[i] = kSentinel;
            }
        }
        for (auto*& ptr : blocks64) {
            ptr = new uint64_t[12]; // 96 B (RegionFrame size class)
            for (size_t i = 0; i < 12; ++i) {
                ptr[i] = kSentinel;
            }
        }
        for (auto* ptr : blocks40) {
            delete[] ptr;
        }
        for (auto* ptr : blocks64) {
            delete[] ptr;
        }
    }
}

long ParsePositiveEnvMs(const char* name, long defaultMs)
{
    const char* val = std::getenv(name);
    if (val == nullptr || *val == '\0') {
        return defaultMs;
    }
    char* end = nullptr;
    errno = 0;
    const long parsed = std::strtol(val, &end, 10);
    if (errno != 0 || end == val || *end != '\0' || parsed <= 0) {
        return defaultMs;
    }
    return parsed;
}

bool HasEnvPrefix(const char* entry, const char* prefix)
{
    return std::strncmp(entry, prefix, std::strlen(prefix)) == 0;
}
} // namespace

GC_TEST(LocalObjectAllocatorRace, ConcurrentContainsVsAppendAndDetach)
{
    LocalObjectAllocator& allocator = LocalObjectAllocator::Instance();
    Mutator mutator;
    FrameAddress outerFrame{};
    FrameAddress innerFrame{};

    allocator.StartRegion(mutator, &outerFrame);
    const MAddress outerAddr = allocator.Allocate(mutator, 64);
    GC_EXPECT_NE(outerAddr, MAddress{0});
    GC_EXPECT_TRUE(mutator.IsLocalRegionAddress(outerAddr));

    constexpr MAddress kNonLocalAddr = 0x10000ULL;
    std::atomic<bool> stop{false};
    std::atomic<uint64_t> readerCalls{0};
    std::atomic<uint64_t> outerMisses{0};
    std::atomic<uint64_t> falsePositives{0};
    std::atomic<int> readersReady{0};
    constexpr int kReaders = 3;

    std::vector<std::thread> readers;
    readers.reserve(kReaders);
    for (int t = 0; t < kReaders; ++t) {
        readers.emplace_back([&]() {
            readersReady.fetch_add(1, std::memory_order_release);
            while (!stop.load(std::memory_order_acquire)) {
                if (!mutator.IsLocalRegionAddress(outerAddr)) {
                    outerMisses.fetch_add(1, std::memory_order_relaxed);
                }
                if (mutator.IsLocalRegionAddress(kNonLocalAddr)) {
                    falsePositives.fetch_add(1, std::memory_order_relaxed);
                }
                readerCalls.fetch_add(1, std::memory_order_relaxed);
            }
        });
    }

    while (readersReady.load(std::memory_order_acquire) < kReaders) {
        std::this_thread::yield();
    }

    constexpr int kIterations = 3000;
    for (int i = 0; i < kIterations; ++i) {
        allocator.StartRegion(mutator, &innerFrame);
        // Each 5 KiB allocation exceeds DEFAULT_CHUNK_SIZE (4 KiB), forcing
        // AppendActiveChunk on every allocation and DetachActiveSuffix on EndRegion.
        MAddress lastInner = 0;
        for (int c = 0; c < 4; ++c) {
            lastInner = allocator.Allocate(mutator, 5120);
            GC_EXPECT_NE(lastInner, MAddress{0});
        }
        GC_EXPECT_TRUE(mutator.IsLocalRegionAddress(lastInner));
        allocator.EndRegion(mutator, &innerFrame);
        ChurnFreedSmallBlocks(1);
    }

    stop.store(true, std::memory_order_release);
    for (auto& th : readers) {
        th.join();
    }

    allocator.EndRegion(mutator, &outerFrame);
    GC_EXPECT_TRUE(readerCalls.load(std::memory_order_relaxed) > uint64_t{0});
    GC_EXPECT_EQ(outerMisses.load(std::memory_order_relaxed), uint64_t{0});
    GC_EXPECT_EQ(falsePositives.load(std::memory_order_relaxed), uint64_t{0});
    GC_EXPECT_FALSE(mutator.IsLocalRegionAddress(outerAddr));
}

GC_TEST(LocalObjectAllocatorRace, ConcurrentVisitLocalObjectRefFieldsAndReentrantContains)
{
    GcHeapFixture heap;
    LocalObjectAllocator& allocator = LocalObjectAllocator::Instance();
    Mutator mutator;
    FrameAddress outerFrame{};
    FrameAddress innerFrame{};

    allocator.StartRegion(mutator, &outerFrame);
    const MAddress outerAddr = allocator.Allocate(mutator, 128);
    GC_EXPECT_NE(outerAddr, MAddress{0});
    auto* outerObj = reinterpret_cast<BaseObject*>(outerAddr);
    auto* outerSlot = reinterpret_cast<RootSlot*>(outerAddr + sizeof(uintptr_t));
    StorePlain(*outerSlot, from_object(heap.obj0));
    allocator.AddLocalRoot(mutator, outerObj, outerSlot);

    std::atomic<bool> stop{false};
    std::atomic<uint64_t> visitRounds{0};
    std::atomic<uint64_t> outerSlotMisses{0};
    std::atomic<uint64_t> badValues{0};
    std::atomic<uint64_t> reentrantMisses{0};
    std::atomic<int> readersReady{0};
    constexpr int kReaders = 2;

    std::vector<std::thread> readers;
    readers.reserve(kReaders);
    for (int t = 0; t < kReaders; ++t) {
        readers.emplace_back([&]() {
            readersReady.fetch_add(1, std::memory_order_release);
            while (!stop.load(std::memory_order_acquire)) {
                bool sawOuter = false;
                mutator.VisitLocalRegionRoots([&](RootSlot& slot) {
                    const MAddress val = raw(slot.LoadPlain());
                    if (val != reinterpret_cast<MAddress>(heap.obj0)) {
                        badValues.fetch_add(1, std::memory_order_relaxed);
                    }
                    if (&slot == outerSlot) {
                        sawOuter = true;
                    }
                    // Exercise the same re-entrant path as zVerify/zHeapIterator:
                    // VisitLocalObjectRefFields -> visitor -> VisitHeapRootSlots -> Contains.
                    if (!mutator.IsLocalRegionAddress(outerAddr)) {
                        reentrantMisses.fetch_add(1, std::memory_order_relaxed);
                    }
                });
                if (!sawOuter) {
                    outerSlotMisses.fetch_add(1, std::memory_order_relaxed);
                }
                visitRounds.fetch_add(1, std::memory_order_relaxed);
            }
        });
    }

    while (readersReady.load(std::memory_order_acquire) < kReaders) {
        std::this_thread::yield();
    }

    constexpr int kIterations = 2000;
    for (int i = 0; i < kIterations; ++i) {
        allocator.StartRegion(mutator, &innerFrame);
        const MAddress innerAddr = allocator.Allocate(mutator, 5120);
        GC_EXPECT_NE(innerAddr, MAddress{0});
        auto* innerObj = reinterpret_cast<BaseObject*>(innerAddr);
        // Register 16 slots to force std::vector<LocalRootEntry> reallocation while
        // concurrent visitors scan the frame stack.
        for (size_t s = 1; s <= 16; ++s) {
            auto* slot = reinterpret_cast<RootSlot*>(innerAddr + s * sizeof(RootSlot));
            StorePlain(*slot, from_object(heap.obj0));
            allocator.AddLocalRoot(mutator, innerObj, slot);
        }
        allocator.EndRegion(mutator, &innerFrame);
        ChurnFreedSmallBlocks(1);
    }

    stop.store(true, std::memory_order_release);
    for (auto& th : readers) {
        th.join();
    }

    allocator.EndRegion(mutator, &outerFrame);
    GC_EXPECT_TRUE(visitRounds.load(std::memory_order_relaxed) > uint64_t{0});
    GC_EXPECT_EQ(outerSlotMisses.load(std::memory_order_relaxed), uint64_t{0});
    GC_EXPECT_EQ(badValues.load(std::memory_order_relaxed), uint64_t{0});
    GC_EXPECT_EQ(reentrantMisses.load(std::memory_order_relaxed), uint64_t{0});
}

GC_TEST(LocalObjectAllocatorRace, ConcurrentOnMutatorExitVsContainsAndVisit)
{
    GcHeapFixture heap;
    LocalObjectAllocator& allocator = LocalObjectAllocator::Instance();
    constexpr int kRounds = 500;
    uint64_t totalContainsCalls = 0;
    uint64_t totalVisitCalls = 0;

    for (int round = 0; round < kRounds; ++round) {
        // Keep Mutator alive across the round to model ThreadsListHandle SMR protection
        // while TransitMutatorToExit -> ResetMutator -> OnMutatorExit runs concurrently
        // with GC stack watermark processing.
        Mutator mutator;
        FrameAddress outerFrame{};
        FrameAddress innerFrame{};

        allocator.StartRegion(mutator, &outerFrame);
        const MAddress outerAddr = allocator.Allocate(mutator, 5120);
        GC_EXPECT_NE(outerAddr, MAddress{0});
        auto* outerObj = reinterpret_cast<BaseObject*>(outerAddr);
        auto* outerSlot = reinterpret_cast<RootSlot*>(outerAddr + sizeof(uintptr_t));
        StorePlain(*outerSlot, from_object(heap.obj0));
        allocator.AddLocalRoot(mutator, outerObj, outerSlot);

        allocator.StartRegion(mutator, &innerFrame);
        for (int c = 0; c < 3; ++c) {
            const MAddress chunkObj = allocator.Allocate(mutator, 5120);
            GC_EXPECT_NE(chunkObj, MAddress{0});
        }

        std::atomic<bool> stop{false};
        std::atomic<int> ready{0};
        std::atomic<uint64_t> roundContains{0};
        std::atomic<uint64_t> roundVisits{0};
        std::atomic<uint64_t> badValues{0};

        std::thread containsReader1([&]() {
            ready.fetch_add(1, std::memory_order_release);
            while (!stop.load(std::memory_order_acquire)) {
                (void)mutator.IsLocalRegionAddress(outerAddr);
                (void)mutator.IsLocalRegionAddress(0x10000ULL);
                roundContains.fetch_add(1, std::memory_order_relaxed);
            }
        });
        std::thread containsReader2([&]() {
            ready.fetch_add(1, std::memory_order_release);
            while (!stop.load(std::memory_order_acquire)) {
                (void)mutator.IsLocalRegionAddress(outerAddr + 16);
                roundContains.fetch_add(1, std::memory_order_relaxed);
            }
        });
        std::thread visitReader([&]() {
            ready.fetch_add(1, std::memory_order_release);
            while (!stop.load(std::memory_order_acquire)) {
                mutator.VisitLocalRegionRoots([&](RootSlot& slot) {
                    if (raw(slot.LoadPlain()) != reinterpret_cast<MAddress>(heap.obj0)) {
                        badValues.fetch_add(1, std::memory_order_relaxed);
                    }
                    (void)mutator.IsLocalRegionAddress(outerAddr);
                });
                roundVisits.fetch_add(1, std::memory_order_relaxed);
            }
        });

        while (ready.load(std::memory_order_acquire) < 3) {
            std::this_thread::yield();
        }

        allocator.OnMutatorExit(mutator);
        ChurnFreedSmallBlocks(1);

        stop.store(true, std::memory_order_release);
        containsReader1.join();
        containsReader2.join();
        visitReader.join();

        GC_EXPECT_EQ(badValues.load(std::memory_order_relaxed), uint64_t{0});
        GC_EXPECT_TRUE(mutator.GetLocalObjectAllocatorData() == nullptr);
        GC_EXPECT_FALSE(mutator.IsLocalRegionAddress(outerAddr));
        totalContainsCalls += roundContains.load(std::memory_order_relaxed);
        totalVisitCalls += roundVisits.load(std::memory_order_relaxed);
    }

    GC_EXPECT_TRUE(totalContainsCalls > uint64_t{0});
    GC_EXPECT_TRUE(totalVisitCalls > uint64_t{0});
}

GC_TEST(LocalObjectAllocatorRace, FastPathBumpRollbackAndRebaseInvariants)
{
    LocalObjectAllocator& allocator = LocalObjectAllocator::Instance();
    Mutator mutator;
    FrameAddress outerFrame{};
    FrameAddress innerFrame{};

    allocator.StartRegion(mutator, &outerFrame);
    const MAddress a1 = allocator.Allocate(mutator, 64);
    const MAddress a2 = allocator.Allocate(mutator, 64);
    GC_EXPECT_NE(a1, MAddress{0});
    // Both 64-byte objects come from the same 4 KiB chunk via bump allocation.
    GC_EXPECT_EQ(a2, a1 + 64);
    GC_EXPECT_TRUE(mutator.IsLocalRegionAddress(a1));
    GC_EXPECT_TRUE(mutator.IsLocalRegionAddress(a2));
    GC_EXPECT_FALSE(mutator.IsLocalRegionAddress(0));
    GC_EXPECT_FALSE(mutator.IsLocalRegionAddress(a2 + 64));

    allocator.StartRegion(mutator, &innerFrame);
    const MAddress inner = allocator.Allocate(mutator, 128);
    GC_EXPECT_EQ(inner, a2 + 64);
    std::memset(reinterpret_cast<void*>(inner), 0x5A, 128);
    GC_EXPECT_TRUE(mutator.IsLocalRegionAddress(inner));

    // Rebase frames by a synthetic stack-grow offset and end inner via EndRegionsForFrame.
    constexpr intptr_t kShift = 0x4000;
    allocator.RebaseFrames(mutator, kShift);
    auto* shiftedInnerFA =
        reinterpret_cast<FrameAddress*>(reinterpret_cast<uintptr_t>(&innerFrame) + kShift);
    auto* shiftedOuterFA =
        reinterpret_cast<FrameAddress*>(reinterpret_cast<uintptr_t>(&outerFrame) + kShift);
    allocator.EndRegionsForFrame(mutator, shiftedInnerFA);

    GC_EXPECT_FALSE(mutator.IsLocalRegionAddress(inner));
    GC_EXPECT_TRUE(mutator.IsLocalRegionAddress(a1));
    GC_EXPECT_TRUE(mutator.IsLocalRegionAddress(a2));

    // Next inner allocation reuses the rolled-back slot, which must be zero-cleared.
    allocator.StartRegion(mutator, shiftedInnerFA);
    const MAddress reused = allocator.Allocate(mutator, 128);
    GC_EXPECT_EQ(reused, inner);
    const auto* bytes = reinterpret_cast<const uint8_t*>(reused);
    bool allZero = true;
    for (size_t i = 0; i < 128; ++i) {
        if (bytes[i] != 0) {
            allZero = false;
            break;
        }
    }
    GC_EXPECT_TRUE(allZero);

    allocator.EndRegion(mutator, shiftedInnerFA);
    allocator.EndRegion(mutator, shiftedOuterFA);
    GC_EXPECT_FALSE(mutator.IsLocalRegionAddress(a1));
}

GC_TEST(LocalObjectAllocatorRace, VisitorReleasesLeafLockWhileBlockedInRelocation)
{
    GcHeapFixture heap;
    LocalObjectAllocator& allocator = LocalObjectAllocator::Instance();
    Mutator mutator;
    FrameAddress outerFrame{};
    FrameAddress innerFrame{};
    FrameAddress innerFrame2{};

    allocator.StartRegion(mutator, &outerFrame);
    const MAddress outerAddr = allocator.Allocate(mutator, 64);
    GC_EXPECT_NE(outerAddr, MAddress{0});

    allocator.StartRegion(mutator, &innerFrame);
    // Allocate one slot in the same 4 KiB chunk as outerAddr (exercises tail-sealing)
    // and one slot in a second >4 KiB chunk (exercises deferred retiredChunks release).
    const MAddress sameChunkAddr = allocator.Allocate(mutator, 64);
    GC_EXPECT_EQ(sameChunkAddr, outerAddr + 64);
    auto* sameChunkObj = reinterpret_cast<BaseObject*>(sameChunkAddr);
    auto* sameChunkSlot = reinterpret_cast<RootSlot*>(sameChunkAddr + sizeof(uintptr_t));
    StorePlain(*sameChunkSlot, from_object(heap.obj0));
    allocator.AddLocalRoot(mutator, sameChunkObj, sameChunkSlot);

    const MAddress extraChunkAddr = allocator.Allocate(mutator, 5120);
    GC_EXPECT_NE(extraChunkAddr, MAddress{0});
    auto* extraChunkObj = reinterpret_cast<BaseObject*>(extraChunkAddr);
    auto* extraChunkSlot = reinterpret_cast<RootSlot*>(extraChunkAddr + sizeof(uintptr_t));
    StorePlain(*extraChunkSlot, from_object(heap.obj0));
    allocator.AddLocalRoot(mutator, extraChunkObj, extraChunkSlot);

    std::mutex syncMtx;
    std::condition_variable syncCv;
    bool visitorEntered = false;
    bool peerDone = false;

    std::atomic<bool> peerCompletedWhileVisitorBlocked{false};
    std::atomic<bool> peerSawOuter{false};
    std::atomic<bool> peerSawInnerAfterEnd{true};
    std::atomic<bool> freshAllocDidNotOverlapPinnedTail{false};
    std::atomic<MAddress> sameChunkBefore{0};
    std::atomic<MAddress> sameChunkAfter{0};
    std::atomic<MAddress> extraChunkBefore{0};
    std::atomic<MAddress> extraChunkAfter{0};
    std::atomic<size_t> visitedCount{0};

    std::thread visitorThread([&]() {
        bool blockedOnce = false;
        mutator.VisitLocalRegionRoots([&](RootSlot& slot) {
            if (!blockedOnce) {
                blockedOnce = true;
                // Model ZStackWatermark::process_head -> HealOnce -> ZRelocateQueue::add_and_wait:
                // hold the visitor blocked until an independent peer thread completes real
                // Contains + EndRegion + Allocate + OnMutatorExit without contending on the lock.
                // Never call try_lock() on the same thread (C++17 §33.4.3.2 non-recursive mutex
                // precondition); peer thread progress is the exact deadlock-freedom invariant.
                std::unique_lock<std::mutex> lk(syncMtx);
                visitorEntered = true;
                syncCv.notify_all();
                const bool woke = syncCv.wait_for(lk, std::chrono::milliseconds(400),
                                                  [&]() { return peerDone; });
                peerCompletedWhileVisitorBlocked.store(woke && peerDone, std::memory_order_release);
            }

            const MAddress before = raw(slot.LoadPlain());
            StorePlain(slot, from_object(heap.obj1));
            const MAddress after = raw(slot.LoadPlain());
            if (&slot == sameChunkSlot) {
                sameChunkBefore.store(before, std::memory_order_release);
                sameChunkAfter.store(after, std::memory_order_release);
            } else if (&slot == extraChunkSlot) {
                extraChunkBefore.store(before, std::memory_order_release);
                extraChunkAfter.store(after, std::memory_order_release);
            }
            visitedCount.fetch_add(1, std::memory_order_relaxed);
        });
    });

    {
        std::unique_lock<std::mutex> lk(syncMtx);
        syncCv.wait_for(lk, std::chrono::milliseconds(1500), [&]() { return visitorEntered; });
    }

    std::thread peerThread([&]() {
        peerSawOuter.store(mutator.IsLocalRegionAddress(outerAddr), std::memory_order_release);
        allocator.EndRegion(mutator, &innerFrame);
        peerSawInnerAfterEnd.store(
            mutator.IsLocalRegionAddress(sameChunkAddr) || mutator.IsLocalRegionAddress(extraChunkAddr),
            std::memory_order_release);

        // Subsequent inner allocation must NOT reuse the sealed tail while activeVisitors > 0.
        allocator.StartRegion(mutator, &innerFrame2);
        const MAddress freshAddr = allocator.Allocate(mutator, 64);
        freshAllocDidNotOverlapPinnedTail.store(freshAddr != 0 && freshAddr != sameChunkAddr,
                                                std::memory_order_release);
        allocator.EndRegion(mutator, &innerFrame2);

        // Exit teardown while visitor is still blocked must not block and must defer
        // chunk + MutatorData reclamation until visitor returns.
        allocator.OnMutatorExit(mutator);
        ChurnFreedSmallBlocks(2);

        std::lock_guard<std::mutex> lk(syncMtx);
        peerDone = true;
        syncCv.notify_all();
    });

    visitorThread.join();
    peerThread.join();

    std::fprintf(stderr,
                 "LOCAL_ALLOC_LEAF_LOCK_TARGET peer_progressed=%d saw_outer=%d "
                 "inner_after_end=%d no_overlap=%d visited=%zu same_before=%#zx same_after=%#zx "
                 "extra_before=%#zx extra_after=%#zx\n",
                 peerCompletedWhileVisitorBlocked.load(),
                 peerSawOuter.load(), peerSawInnerAfterEnd.load(),
                 freshAllocDidNotOverlapPinnedTail.load(), visitedCount.load(),
                 sameChunkBefore.load(), sameChunkAfter.load(),
                 extraChunkBefore.load(), extraChunkAfter.load());

    GC_EXPECT_TRUE(peerCompletedWhileVisitorBlocked.load());
    GC_EXPECT_TRUE(peerSawOuter.load());
    GC_EXPECT_FALSE(peerSawInnerAfterEnd.load());
    GC_EXPECT_TRUE(freshAllocDidNotOverlapPinnedTail.load());
    GC_EXPECT_EQ(visitedCount.load(), size_t{2});
    GC_EXPECT_EQ(sameChunkBefore.load(), reinterpret_cast<MAddress>(heap.obj0));
    GC_EXPECT_EQ(sameChunkAfter.load(), reinterpret_cast<MAddress>(heap.obj1));
    GC_EXPECT_EQ(extraChunkBefore.load(), reinterpret_cast<MAddress>(heap.obj0));
    GC_EXPECT_EQ(extraChunkAfter.load(), reinterpret_cast<MAddress>(heap.obj1));
    GC_EXPECT_TRUE(mutator.GetLocalObjectAllocatorData() == nullptr);
}

GC_TEST(LocalObjectAllocatorRace, AlignedDetachAndContainsExitsCleanlyInChild)
{
    const char* childEnv = std::getenv("CJ_LOCAL_ALLOC_DETACH_CHILD");
    if (childEnv != nullptr && std::strcmp(childEnv, "1") == 0) {
        const long holdMs = ParsePositiveEnvMs("CJ_LOCAL_ALLOC_CHILD_HOLD_MS", 0);
        if (holdMs > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(holdMs));
        }

        LocalObjectAllocator& allocator = LocalObjectAllocator::Instance();
        Mutator mutator;
        FrameAddress outerFrame{};
        FrameAddress innerFrame{};

        allocator.StartRegion(mutator, &outerFrame);
        const MAddress outerAddr = allocator.Allocate(mutator, 64);
        GC_EXPECT_NE(outerAddr, MAddress{0});
        GC_EXPECT_TRUE(mutator.IsLocalRegionAddress(outerAddr));

        constexpr int kReaders = 3;
        constexpr uint64_t kEpochs = 1200;
        std::atomic<uint64_t> activeEpoch{0};
        std::atomic<int> readersCompletedInEpoch{0};
        std::atomic<bool> stop{false};
        std::atomic<uint64_t> outerMisses{0};
        std::atomic<uint64_t> falsePositives{0};
        std::atomic<uint64_t> readerCalls{0};

        std::vector<std::thread> readers;
        readers.reserve(kReaders);
        for (int t = 0; t < kReaders; ++t) {
            readers.emplace_back([&]() {
                uint64_t lastReported = 0;
                while (!stop.load(std::memory_order_acquire)) {
                    const uint64_t cur = activeEpoch.load(std::memory_order_acquire);
                    const bool sawOuter = mutator.IsLocalRegionAddress(outerAddr);
                    const bool sawNonLocal = mutator.IsLocalRegionAddress(0x10000ULL);
                    if (!sawOuter) {
                        outerMisses.fetch_add(1, std::memory_order_relaxed);
                    }
                    if (sawNonLocal) {
                        falsePositives.fetch_add(1, std::memory_order_relaxed);
                    }
                    readerCalls.fetch_add(1, std::memory_order_relaxed);
                    // Only report entry into this epoch after completing real Contains() calls.
                    if (cur != 0 && cur != lastReported) {
                        lastReported = cur;
                        readersCompletedInEpoch.fetch_add(1, std::memory_order_release);
                    }
                }
            });
        }

        for (uint64_t epoch = 1; epoch <= kEpochs; ++epoch) {
            allocator.StartRegion(mutator, &innerFrame);
            for (int c = 0; c < 4; ++c) {
                GC_EXPECT_NE(allocator.Allocate(mutator, 5120), MAddress{0});
            }
            readersCompletedInEpoch.store(0, std::memory_order_relaxed);
            activeEpoch.store(epoch, std::memory_order_release);
            while (readersCompletedInEpoch.load(std::memory_order_acquire) < kReaders) {
                std::this_thread::yield();
            }
            allocator.EndRegion(mutator, &innerFrame);
            ChurnFreedSmallBlocks(1);
        }

        stop.store(true, std::memory_order_release);
        for (auto& th : readers) {
            th.join();
        }
        allocator.EndRegion(mutator, &outerFrame);

        GC_EXPECT_TRUE(readerCalls.load(std::memory_order_relaxed) > uint64_t{0});
        GC_EXPECT_EQ(outerMisses.load(std::memory_order_relaxed), uint64_t{0});
        GC_EXPECT_EQ(falsePositives.load(std::memory_order_relaxed), uint64_t{0});
        GC_EXPECT_FALSE(mutator.IsLocalRegionAddress(outerAddr));
        return;
    }

    // Prepare child execve arguments and environment BEFORE fork() so the child
    // executes only async-signal-safe calls before execve() into a fresh image.
    constexpr char kChildFlag[] = "CJ_LOCAL_ALLOC_DETACH_CHILD=1";
    constexpr char kFilterArg[] =
        "--gtest_filter=LocalObjectAllocatorRace.AlignedDetachAndContainsExitsCleanlyInChild";
    std::vector<std::string> envStrings;
    if (environ != nullptr) {
        for (char** p = environ; *p != nullptr; ++p) {
            if (HasEnvPrefix(*p, "CJ_LOCAL_ALLOC_DETACH_CHILD=") ||
                HasEnvPrefix(*p, "GC_UNIT_TALLY_FILE=") ||
                HasEnvPrefix(*p, "GC_UNIT_LIST_TESTS=") ||
                HasEnvPrefix(*p, "GC_UNIT_ABORT_BEFORE=") ||
                HasEnvPrefix(*p, "GC_UNIT_FILTER=")) {
                continue;
            }
            envStrings.emplace_back(*p);
        }
    }
    envStrings.emplace_back(kChildFlag);
    std::vector<char*> childEnvp;
    childEnvp.reserve(envStrings.size() + 1);
    for (std::string& entry : envStrings) {
        childEnvp.push_back(entry.data());
    }
    childEnvp.push_back(nullptr);

    char exePath[] = "/proc/self/exe";
    char filterBuf[sizeof(kFilterArg)];
    std::memcpy(filterBuf, kFilterArg, sizeof(kFilterArg));
    char* childArgv[] = { exePath, filterBuf, nullptr };

    const long waitTimeoutMs = ParsePositiveEnvMs("CJ_LOCAL_ALLOC_WAIT_TIMEOUT_MS", 15000);
    const int devNullFd = ::open("/dev/null", O_WRONLY);
    std::fflush(nullptr);
    const pid_t pid = ::fork();
    if (pid == 0) {
        if (devNullFd >= 0) {
            (void)::dup2(devNullFd, STDOUT_FILENO);
            (void)::close(devNullFd);
        }
        ::execve(exePath, childArgv, childEnvp.data());
        ::_exit(127);
    }
    if (devNullFd >= 0) {
        (void)::close(devNullFd);
    }
    GC_EXPECT_TRUE(pid >= 0);

    int status = 0;
    pid_t waited = 0;
    bool timedOut = false;
    int killRc = 0;
    int killErrno = 0;
    bool reapedAfterTimeout = false;
    const auto waitStart = std::chrono::steady_clock::now();
    const auto deadline = waitStart + std::chrono::milliseconds(waitTimeoutMs);
    while (true) {
        errno = 0;
        waited = ::waitpid(pid, &status, WNOHANG);
        if (waited == pid || (waited < 0 && errno != EINTR)) {
            break;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            timedOut = true;
            errno = 0;
            killRc = ::kill(pid, SIGKILL);
            killErrno = (killRc == 0) ? 0 : errno;
            const auto reapDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
            while (true) {
                errno = 0;
                waited = ::waitpid(pid, &status, WNOHANG);
                if (waited == pid) {
                    reapedAfterTimeout = true;
                    break;
                }
                if (waited < 0 && errno != EINTR) {
                    break;
                }
                if (std::chrono::steady_clock::now() >= reapDeadline) {
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - waitStart).count();

    const bool exited = !timedOut && (waited == pid) && WIFEXITED(status);
    const int exitCode = exited ? WEXITSTATUS(status) : -1;
    const bool signaled = (waited == pid) && WIFSIGNALED(status);
    const int termSig = signaled ? WTERMSIG(status) : 0;
    std::fprintf(stderr,
                 "LOCAL_ALLOC_DETACH_TARGET timed_out=%d wait_timeout_ms=%ld elapsed_ms=%lld "
                 "kill_rc=%d kill_errno=%d reaped_after_timeout=%d waited=%d exited=%d "
                 "exit_code=%d signaled=%d signal=%d\n",
                 timedOut, waitTimeoutMs, static_cast<long long>(elapsedMs),
                 killRc, killErrno, reapedAfterTimeout, static_cast<int>(waited == pid),
                 exited, exitCode, signaled, termSig);
    GC_EXPECT_FALSE(timedOut);
    GC_EXPECT_EQ(waited, pid);
    GC_EXPECT_TRUE(exited);
    GC_EXPECT_EQ(exitCode, 0);
}
