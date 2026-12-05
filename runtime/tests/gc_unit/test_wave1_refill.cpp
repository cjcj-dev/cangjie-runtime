// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
#include "Heap/z/zThreadLocalAllocBuffer.hpp"
#include "Cangjie.h"
#include "Heap/z/concurrentGCBreakpoints.hpp"
#include "Mutator/Handshake.h"
#include "Mutator/Mutator.inline.h"
#include "Mutator/MutatorManager.h"
#include "gc_unittest.hpp"
#include <chrono>
#include <thread>

using namespace MapleRuntime;

// Fill/allocate consume each slice completely, so destruction has no
// outstanding dummy-object tail. No synthetic local heap header is parsed.
GC_TEST(Wave1Refill, QuietBusyLargeAndReset)
{
    AllocBuffer buffer;
    constexpr size_t kb = 1024;
    constexpr size_t maximum = 256 * kb;
    buffer.ResizeTLAB(128 * 1024 * kb, 1.0, maximum);
    GC_EXPECT_EQ(buffer.ComputeTLABSize(16, maximum), 32 * kb);
    GC_EXPECT_TRUE(buffer.InitialRefillWasteLimit() >= size_t{2064});
    alignas(uintptr_t) uintptr_t word = 0;
    for (int i = 0; i < 50; ++i) {
        buffer.FillTLAB(reinterpret_cast<uintptr_t>(&word), sizeof(word));
        GC_EXPECT_EQ(buffer.Allocate(sizeof(word), AllocType::MOVEABLE_OBJECT), reinterpret_cast<uintptr_t>(&word));
    }
    // Busy tier is driven by refillRate (> 256 MB/s), decoupled from refill count.
    GC_EXPECT_EQ(buffer.ComputeTLABSize(16, maximum), 32 * kb);
    GC_EXPECT_EQ(buffer.ComputeTLABSize(72 * kb, maximum), 80 * kb);
    GC_EXPECT_EQ(buffer.ComputeTLABSize(252 * kb, maximum), maximum);
    GC_EXPECT_EQ(buffer.ComputeTLABSize(maximum + 8, maximum), size_t{0});
    TLABStatistics total;
    buffer.AccumulateTLABStatistics(total, 0, maximum);
    GC_EXPECT_EQ(total.refills, size_t{50});
    GC_EXPECT_EQ(buffer.ComputeTLABSize(16, maximum), 32 * kb);
}

GC_TEST(Wave1Refill, SustainedRateAdmitsAndIdleRevokesLargeSlice)
{
    TLABRefillRate rate;
    constexpr uint64_t window = 4000000;
    constexpr size_t busyBytes = 2 * window; // 2 GB/s (> 256 MB/s, < 3 GB/s)
    constexpr size_t fastBytes = 4 * window; // 4 GB/s (> 3 GB/s)
    uint64_t now = 1;
    rate.Observe(0, now);
    GC_EXPECT_EQ(rate.SmallObjectCap(), size_t{32 * 1024});
    rate.Observe(busyBytes, now += window);
    GC_EXPECT_TRUE(rate.IsBusy());
    GC_EXPECT_EQ(rate.SmallObjectCap(), size_t{64 * 1024});
    rate.Observe(fastBytes, now += window);
    GC_EXPECT_EQ(rate.SmallObjectCap(), size_t{64 * 1024});
    rate.Observe(fastBytes, now += window);
    GC_EXPECT_EQ(rate.SmallObjectCap(), size_t{256 * 1024});
    rate.Observe(0, now += 5 * window);
    GC_EXPECT_FALSE(rate.IsBusy());
    GC_EXPECT_EQ(rate.SmallObjectCap(), size_t{32 * 1024});
    rate.Observe(fastBytes, now += window);
    rate.Observe(window / 8, now += window); // 125 MB/s (< 256 MB/s)
    GC_EXPECT_FALSE(rate.IsBusy());
    GC_EXPECT_EQ(rate.SmallObjectCap(false), size_t{32 * 1024});
}

namespace {
constexpr size_t MaxSlice = 256 * 1024;
constexpr size_t QuietSlice = 32 * 1024;

// Follow the allocator's retire/compute/fill sequence. An oversized object
// then takes the outside path, leaving both the bounds empty and the rate hot.
void LeaveHotBufferEmpty(AllocBuffer& buffer)
{
    alignas(uintptr_t) static const unsigned char backing[MaxSlice]{};
    const auto start = reinterpret_cast<uintptr_t>(backing);
    buffer.ResizeTLAB(1U << 30, 1.0, MaxSlice);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    do {
        buffer.RetireTLAB(false);
        const size_t size = buffer.ComputeTLABSize(16, MaxSlice);
        buffer.FillTLAB(start, size);
        GC_EXPECT_EQ(buffer.Allocate(size, AllocType::MOVEABLE_OBJECT), start);
        if (size == MaxSlice) {
            buffer.RetireTLAB(false);
            GC_EXPECT_EQ(buffer.ComputeTLABSize(MaxSlice + 8, MaxSlice), size_t{0});
            GC_EXPECT_EQ(buffer.TLABSize(), size_t{0});
            GC_EXPECT_EQ(buffer.ComputeTLABSize(16, MaxSlice), MaxSlice);
            return;
        }
    } while (std::chrono::steady_clock::now() < deadline);
    GC_EXPECT_TRUE(false && "could not establish two hot refill windows");
}
} // namespace

GC_TEST(Wave1Refill, GCRetirementPreservesHotSliceAcrossShortCycle)
{
    AllocBuffer buffer;
    LeaveHotBufferEmpty(buffer);
    buffer.RetireTLAB(true);
    GC_EXPECT_EQ(buffer.ComputeTLABSize(16, MaxSlice), MaxSlice);
}

GC_TEST(Wave1Refill, FirstRefillAfterEmptyIdleRevokesHotSlice)
{
    AllocBuffer buffer;
    LeaveHotBufferEmpty(buffer);
    std::this_thread::sleep_for(std::chrono::milliseconds(24));
    // The first small object's slow path, with no intervening fill or GC.
    buffer.RetireTLAB(false);
    GC_EXPECT_EQ(buffer.ComputeTLABSize(16, MaxSlice), QuietSlice);
}

namespace {
void* CheckCpuSampleHandshake(void* argument)
{
    auto& manager = MutatorManager::Instance();
    auto* owner = Mutator::GetMutator();
    owner->SetManagedContext(true);
    auto previous = manager.GetMainThreadHandle();
    manager.SetMainThreadHandle(nullptr);
    manager.SampleMainThread();
    const bool idle = !owner->GetHandshakeState().has_operation();
    manager.SetMainThreadHandle(owner->GetCjthreadPtr());
    owner->LeaveSaferegion();
    std::thread sampler([&] { manager.SampleMainThread(); });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (!owner->GetHandshakeState().has_operation() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::yield();
    }
    const bool queued = owner->GetHandshakeState().has_operation();
    const bool local = HasPendingSafepoint(ThreadLocal::GetThreadLocalData()) && !GlobalPoll();
    owner->EnterSaferegion(true);
    sampler.join();

    // Keep the owner parked across mark start so the next sample must start
    // watermark processing on behalf of a managed thread.
    ConcurrentGCBreakpoints::AcquireControl();
    const bool marking = ConcurrentGCBreakpoints::RunTo("AFTER MARKING STARTED");
    auto& watermark = owner->GetStackWatermark();
    const bool stale = !watermark.processing_started();
    std::thread parkedSampler([&] { manager.SampleMainThread(); });
    parkedSampler.join();
    const bool processed = watermark.processing_started();
    ConcurrentGCBreakpoints::RunToIdle();
    ConcurrentGCBreakpoints::ReleaseControl();
    manager.SetMainThreadHandle(previous);
    *static_cast<bool*>(argument) = idle && queued && local && marking && stale && processed &&
        !owner->GetHandshakeState().has_operation();
    owner->LeaveSaferegion();
    return nullptr;
}
}

GC_RUNTIME_OTHER_VM_TEST(Wave1Handshake, CpuSampleWaitsForMainThreadHandshake)
{
    RuntimeParam param{};
    param.heapParam.heapSize = 512 * 1024;
    param.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    bool delivered = false;
    auto task = RunCJTask(CheckCpuSampleHandshake, &delivered);
    GC_EXPECT_TRUE(task != nullptr);
    void* result = nullptr;
    GC_EXPECT_EQ(GetTaskRet(task, &result), E_OK);
    ReleaseHandle(task);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
    GC_EXPECT_TRUE(delivered);
}
