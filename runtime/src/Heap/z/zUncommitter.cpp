// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#include "RuntimeConfig.h"
#include "Heap/z/zUncommitter.hpp"

#include <algorithm>
#include <cstdlib>
#include <chrono>
#include <cmath>
#include <cstdio>

#include "Heap/z/zPageAllocator.hpp"
#include "Heap/z/zHeuristics.hpp"
#include "Base/Globals.h"
#include "Common/ScopedObjectAccess.h"
#include "Mutator/MutatorManager.h"

#include "Base/CString.h"
#include "Base/Log.h"
#include <cstring>
#include "Base/TimeUtils.h"

namespace MapleRuntime {
// The runtime is compiled as gnu++14 (runtime/config.cmake:368). There an
// in-class static constexpr declaration is not a definition, and std::min(const
// T&, const T&) in ChunkLimit odr-uses kMaxUncommitChunk, so the Debug (-O0)
// link reports an undefined reference; -O2 only hides it by constant folding.
// The reference JDK builds HotSpot as -std=c++17 (make/autoconf/flags-cflags.m4:615),
// where such members are implicitly inline and zMappedCache.hpp:87-90 needs no
// out-of-class line. Same idiom as zVirtualMemoryManager.cpp:40 here and
// HotSpot memory/metaspace/blockTree.cpp:37. kDefaultDelayNs is only read by
// value in this TU (no odr-use measured), so it gets no definition.
constexpr size_t Uncommitter::kMaxUncommitChunk;

uint64_t Uncommitter::ParseDelayNs(const char* env)
{
    if (env == nullptr) {
        return kDefaultDelayNs;
    }
    CString raw(env);
    CString s = raw.RemoveBlankSpace();
    if (s.Length() == 0) {
        return kDefaultDelayNs;
    }
    s.ToLowerCase();
    if (s == "0" || s == "0s" || s == "0ms" || s == "0us" || s == "0ns") {
        return 0;
    }
    uint64_t parsed = CString::ParseTimeFromEnv(s);
    if (parsed > 0) {
        return parsed;
    }
    if (CString::IsPosNumber(s)) {
        return std::strtoul(s.Str(), nullptr, 0) * SECOND_TO_NANO_SECOND;
    }
    LOG(RTLOG_ERROR,
        "Unsupported cjUncommitDelay parameter. Use 0 to disable, or a duration with unit (ns/us/ms/s). "
        "Default is 10s.");
    return kDefaultDelayNs;
}

static std::atomic<uint64_t>& UncommitDelayNsStorage()
{
    static std::atomic<uint64_t> delayNs{ Uncommitter::ParseDelayNs(GetRuntimeConfigValue("cjUncommitDelay")) };
    return delayNs;
}

static std::atomic<bool>& UncommitFlagStorage()
{
    static std::atomic<bool> enabled{ [] {
        const char* env = GetRuntimeConfigValue("cjUncommit");
        return env == nullptr || std::strcmp(env, "0") != 0;
    }() };
    return enabled;
}

uint64_t Uncommitter::DelayNs()
{
    return UncommitDelayNsStorage().load(std::memory_order_relaxed);
}

bool Uncommitter::ZUncommit()
{
    return UncommitFlagStorage().load(std::memory_order_relaxed);
}

void Uncommitter::SetZUncommit(bool enabled)
{
    UncommitFlagStorage().store(enabled, std::memory_order_relaxed);
}

size_t Uncommitter::ZUncommitDelay()
{
    return static_cast<size_t>(DelayNs() / SECOND_TO_NANO_SECOND);
}

void Uncommitter::SetZUncommitDelay(size_t seconds)
{
    UncommitDelayNsStorage().store(static_cast<uint64_t>(seconds) * SECOND_TO_NANO_SECOND, std::memory_order_relaxed);
}

size_t Uncommitter::ChunkLimit(size_t maxCapacity)
{
    // zUncommitter.cpp:379-380: chunk limits are whole heap granules.
    const size_t upper = std::max(ZGranuleSize,
        AlignDown(kMaxUncommitChunk / ZPerNUMAStorage::count(), ZGranuleSize));
    return std::min(AlignUp(maxCapacity >> 7, ZGranuleSize), upper);
}

// zUncommitter.cpp:41-56: set_name + create_and_start.
void Uncommitter::Start()
{
    CHECK(!started);
    {
        std::lock_guard<std::mutex> dispatchGuard(partition.regionManager.reserve_dispatch_mutex());
        std::lock_guard<std::mutex> guard(lock);
        reserveRate = 0;
        partition.regionManager.reset_reserve_rate();
        partition.regionManager.clear_reserve_poke_pending();
        partition.regionManager.mark_reserve_epoch_baseline();
        stopped.store(false, std::memory_order_release);
    }
    started = true;
    char name[64];
    std::snprintf(name, sizeof(name), "ZUncommitter#%u", partition.numaId);
    set_name(name);
    create_and_start();
}

// ConcurrentGCThread::stop; the wait for termination runs in a safe region
// because the uncommitter thread participates in safepoints (I17). A set
// that was never started has no thread to stop; only its wait is released.
void Uncommitter::Stop()
{
    if (!started) {
        terminate();
        return;
    }
    started = false;
    ScopedEnterSaferegion safeRegion(false);
    stop();
}

// zUncommitter.cpp:171-175
void Uncommitter::terminate()
{
    std::lock_guard<std::mutex> guard(lock);
    stopped.store(true, std::memory_order_release);
    condition.notify_all();
}

void Uncommitter::RequestReserve(double allocationRate)
{
    std::lock_guard<std::mutex> guard(lock);
    if (!stopped.load(std::memory_order_relaxed)) {
        reserveRate = allocationRate;
        condition.notify_one();
    }
}

// ZGC zUncommitter.cpp:58-94: delay uncommit independently of refill work.
// Partition zero alone services refill requests, including with uncommit off.
bool Uncommitter::Wait(uint64_t timeout)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout);
    std::unique_lock<std::mutex> guard(lock);
    while (!stopped.load(std::memory_order_acquire)) {
        if (Enabled() && std::chrono::steady_clock::now() >= deadline) {
            return true;
        }
        if (reserveRate > 0) {
            const double rate = reserveRate;
            reserveRate = 0;
            partition.regionManager.clear_reserve_poke_pending();
            guard.unlock();
            for (unsigned batch = 0; batch < 12 && !stopped.load(std::memory_order_acquire); ++batch) {
                if (!partition.regionManager.refill_ready_reserve(rate)) {
                    break;
                }
            }
            guard.lock();
        } else if (Enabled()) {
            condition.wait_until(guard, deadline);
        } else {
            condition.wait(guard);
        }
    }
    return false;
}

bool Uncommitter::ShouldContinue()
{
    std::lock_guard<std::mutex> guard(lock);
    return !stopped.load(std::memory_order_acquire);
}

bool Uncommitter::Activate()
{
    RegionManager& regions = partition.regionManager;
    ScopedObjectAccess participation;
    std::lock_guard<std::mutex> guard(regions.pageAllocatorMutex);
    CHECK(CycleIsFinished());
    CHECK(!CycleIsActive());
    if (CycleIsCanceled()) {
        UpdateNextCycleTimeoutOnCancel();
        ResetCycle();
        return false;
    }
    cycleStart = double(TimeUtil::NanoSeconds()) / SECOND_TO_NANO_SECOND;
    // ZGC zUncommitter.cpp:222-242: claim this partition's cache history.
    const size_t uncommitWatermark = partition.cache.min_size_watermark();
    const size_t budget = AlignUp(static_cast<size_t>(double(uncommitWatermark) * 0.9), ZGranuleSize);
    const size_t limit = partition.capacity - partition.minCapacity;
    toUncommit = std::min(limit, budget);
    uncommitted = 0;
    partition.cache.reset_min_size_watermark();
    CHECK(toUncommit % ZGranuleSize == 0);
    return true;
}

size_t Uncommitter::Uncommit()
{
    CHECK(CycleIsActive());
    RegionManager& regions = partition.regionManager;
    std::shared_lock<std::shared_mutex> uncommitGate(regions.uncommitGate, std::defer_lock);
    {
        ScopedEnterSaferegion safe(false);
        uncommitGate.lock();
    }
    ZArray<ZVirtualMemory> flushedVmems;
    size_t flushed = 0;
    {
        // zUncommitter.cpp:367: join before taking the allocation owner.
        // Allocation/cancel and cache claim must not observe separate owners.
        ScopedObjectAccess participation;
        std::lock_guard<std::mutex> guard(regions.pageAllocatorMutex);
        if (CycleIsCanceled()) {
            return 0;
        }
        // ZGC zUncommitter.cpp:383-390: allocations during this cycle can
        // lower the watermark further, even without increasing capacity.
        const size_t allowed = std::max(partition.cache.min_size_watermark(), uncommitted) - uncommitted;
        const size_t remaining = std::min(toUncommit, allowed);
        const size_t retain = std::max(partition.used, partition.minCapacity);
        const size_t release = partition.capacity - retain;
        const size_t flush = std::min({release, remaining, ChunkLimit(partition.currentMaxCapacity)});
        // zUncommitter.cpp:395: flush memory from the mapped cache for uncommit.
        partition.invalidate_primed_zeroed();
        flushed = partition.cache.remove_for_uncommit(flush, &flushedVmems);
        if (flushed == 0) {
            Cancel();
            return 0;
        }
        partition.claimed += flushed;
    }
    return UncommitClaimed(flushedVmems, flushed, true);
}

size_t Uncommitter::ReleaseChunk(size_t keepBytes, size_t budget)
{
    RegionManager& regions = partition.regionManager;
    ZArray<ZVirtualMemory> vmems;
    size_t flushed;
    {
        ScopedObjectAccess participation;
        std::lock_guard<std::mutex> guard(regions.pageAllocatorMutex);
        if (regions.stallClosed || !regions.stalled.is_empty()) {
            return 0;
        }
        size_t committed = 0;
        size_t used = 0;
        for (const auto& candidate : regions.partitions) {
            committed += candidate->capacity.load() - candidate->claimed.load() - candidate->pendingIncrease;
            used += candidate->used;
        }
        const size_t soft = regions.soft_max_capacity();
        const size_t headroom = ZHeuristics::relocation_headroom(soft, regions.largest_medium_page_size());
        const auto rate = regions.lastReserveRateBytesPerSec.load(std::memory_order_relaxed);
        const size_t reserve = regions.ready_reserve_target_locked(soft, rate);
        const size_t retain = std::max(keepBytes, used + headroom + reserve);
        const size_t excess = committed - std::min(committed, retain);
        const size_t localCommitted = partition.capacity.load() - partition.claimed.load() - partition.pendingIncrease;
        const size_t localRetain = std::max(partition.minCapacity, partition.used);
        const size_t localExcess = localCommitted - std::min(localCommitted, localRetain);
        const size_t flush = AlignDown(std::min({excess, localExcess, budget,
                                                ChunkLimit(partition.currentMaxCapacity)}), ZGranuleSize);
        if (flush == 0) {
            return 0;
        }
        partition.invalidate_primed_zeroed();
        flushed = partition.cache.remove_for_uncommit(flush, &vmems);
        partition.claimed += flushed;
    }
    return flushed == 0 ? 0 : UncommitClaimed(vmems, flushed, false);
}

size_t Uncommitter::UncommitClaimed(const ZArray<ZVirtualMemory>& flushedVmems, size_t flushed, bool background)
{
    RegionManager& regions = partition.regionManager;

    // zUncommitter.cpp:405-411: unmap and uncommit flushed memory outside the
    // allocator owner and safepoint participation; the claimed extents are not
    // allocatable.
    // Only the prefix actually released by uncommit_physical() leaves capacity
    // and returns to the free physical/virtual registries; a still-backed tail
    // is re-mapped and re-cached so it stays accounted under capacity.
    size_t uncommittedTotal = 0;
    ZArray<ZVirtualMemory> retainedVmems;
    for (const ZVirtualMemory vmem : flushedVmems) {
        partition.unmap_virtual(vmem);
        const size_t uncommitted = partition.uncommit_physical(vmem);
        CHECK(uncommitted <= vmem.size());
        CHECK(uncommitted % ZGranuleSize == 0);
        if (uncommitted > 0) {
            const ZVirtualMemory released = vmem.first_part(uncommitted);
            partition.free_physical(released);
            partition.free_virtual(released);
        }
        if (uncommitted < vmem.size()) {
            const ZVirtualMemory retained = vmem.last_part(uncommitted);
            partition.map_virtual(retained);
            retainedVmems.append(retained);
        }
        uncommittedTotal += uncommitted;
    }

    {
        // zUncommitter.cpp:413-420: rejoin, adjust claimed and capacity.
        ScopedObjectAccess participation;
        std::lock_guard<std::mutex> guard(regions.pageAllocatorMutex);
        for (const ZVirtualMemory retained : retainedVmems) {
            partition.invalidate_primed_zeroed();
            partition.cache.insert(retained);
        }
        partition.claimed -= flushed;
        if (uncommittedTotal != 0) {
            partition.decrease_capacity(uncommittedTotal, false);
            if (background) {
                RegisterUncommit(uncommittedTotal);
            }
        }
        // Releasing the claim restores availability even after a full uncommit.
        if (flushed > 0) {
            regions.SatisfyStalledAllocations();
        }
        if (background && uncommittedTotal == 0) {
            Cancel();
        }
        return uncommittedTotal;
    }
}

void Uncommitter::RegisterUncommit(size_t size)
{
    CHECK(CycleIsActive());
    CHECK(size > 0);
    CHECK(size <= toUncommit);
    CHECK(size % ZGranuleSize == 0);
    toUncommit -= size;
    uncommitted += size;
    if (CycleIsCanceled()) {
        return;
    }
    if (CycleIsFinished()) {
        return;
    }
    const double now = double(TimeUtil::NanoSeconds()) / SECOND_TO_NANO_SECOND;
    const double elapsed = now - cycleStart;
    if (elapsed == 0.0) {
        nextUncommitTimeout = 0;
        return;
    }
    const double rate = double(uncommitted) / elapsed;
    const double timeToComplete = double(toUncommit) / rate;
    const double left = double(DelayNs()) / SECOND_TO_NANO_SECOND - elapsed;
    if (left < timeToComplete) {
        nextUncommitTimeout = 0;
        return;
    }
    const size_t remaining = toUncommit / size + 1;
    const uint64_t millisLeft = ToMillis(left);
    if (remaining < millisLeft) {
        nextUncommitTimeout = millisLeft / remaining;
        return;
    }
    const double extra = left - timeToComplete;
    const double random = static_cast<double>(std::rand()) / RAND_MAX;
    nextUncommitTimeout = random < extra / left ? 1 : 0;
}

// ZGC zUncommitter.cpp:177-203.
void Uncommitter::ResetCycle()
{
    toUncommit = 0;
    uncommitted = 0;
    cycleStart = 0.0;
    cancelTime = 0.0;
    CHECK(CycleIsFinished());
    CHECK(!CycleIsCanceled());
    CHECK(!CycleIsActive());
}

void Uncommitter::Deactivate()
{
    ScopedObjectAccess participation;
    std::lock_guard<std::mutex> guard(partition.regionManager.pageAllocatorMutex);
    CHECK(CycleIsActive());
    CHECK(CycleIsFinished() || CycleIsCanceled());
    if (CycleIsCanceled()) {
        UpdateNextCycleTimeoutOnCancel();
    } else {
        UpdateNextCycleTimeoutOnFinish();
    }
    ResetCycle();
}

// ZGC zUncommitter.cpp:250-284.
uint64_t Uncommitter::ToMillis(double seconds) const
{
    return uint64_t(std::floor(seconds * 1000.0));
}

void Uncommitter::UpdateNextCycleTimeout(double fromTime)
{
    const double now = double(TimeUtil::NanoSeconds()) / SECOND_TO_NANO_SECOND;
    const double delay = double(DelayNs()) / SECOND_TO_NANO_SECOND;
    if (now < fromTime + delay) {
        nextCycleTimeout = ToMillis(delay) - ToMillis(now - fromTime);
    } else {
        nextCycleTimeout = 0;
    }
}

void Uncommitter::UpdateNextCycleTimeoutOnCancel()
{
    CHECK(CycleIsCanceled());
    UpdateNextCycleTimeout(cancelTime);
}

void Uncommitter::UpdateNextCycleTimeoutOnFinish()
{
    CHECK(CycleIsActive());
    CHECK(CycleIsFinished());
    UpdateNextCycleTimeout(cycleStart);
}

bool Uncommitter::CycleIsFinished() const { return toUncommit == 0; }
bool Uncommitter::CycleIsActive() const { return cycleStart != 0.0; }
bool Uncommitter::CycleIsCanceled() const { return cancelTime != 0.0; }

// ZGC zUncommitter.cpp:109-169.
void Uncommitter::run_thread()
{
    MutatorManager& mutators = MutatorManager::Instance();
    mutators.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    nextCycleTimeout = ToMillis(double(DelayNs()) / SECOND_TO_NANO_SECOND);
    while (Wait(nextCycleTimeout)) {
        if (!Activate()) {
            continue;
        }
        while (ShouldContinue()) {
            const size_t released = Uncommit();
            if (released == 0 || CycleIsFinished()) {
                break;
            }
            if (nextUncommitTimeout != 0) {
                Wait(nextUncommitTimeout);
            }
        }
        if (!ShouldContinue()) {
            break;
        }
        Deactivate();
    }
    mutators.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
}

void Uncommitter::Cancel()
{
    // Both product callers own the allocator/cache serialization.
    // ZGC zUncommitter.cpp:286-290: begin cache history at cancellation.
    partition.cache.reset_min_size_watermark();
    cancelTime = double(TimeUtil::NanoSeconds()) / SECOND_TO_NANO_SECOND;
}

} // namespace MapleRuntime

namespace MapleRuntime {
Uncommitter::Uncommitter(ZPartition& partition) : partition(partition) {}
}
