// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include "Heap/z/zPageAllocator.hpp"
#include "Base/TimeUtils.h"
#include "Heap/z/zCollectedHeap.hpp"
#include "Heap/shared/collectedHeap.hpp"
#include "Mutator/Mutator.h"
#include "Heap/z/zValue.inline.hpp"
namespace MapleRuntime {
ZPerWorker<TLABStatistics>* ZThreadLocalAllocBuffer::statistics = nullptr;

static std::mutex sizingHistoryLock;
static std::atomic<uint64_t> sizingGeneration{1};
// Snapshot of requestedFraction / allocatingThreads, published under
// sizingHistoryLock and read lock-free by every thread-private TLAB resize.
static std::atomic<double> fallbackFractionPerThread{0.1};
TLABAllocationAverage ZThreadLocalAllocBuffer::allocatingThreads;
TLABAllocationAverage ZThreadLocalAllocBuffer::requestedFraction;

void ZThreadLocalAllocBuffer::initialize()
{
    allocatingThreads = {};
    requestedFraction = {};
    allocatingThreads.Sample(1);
    requestedFraction.Sample(0.1);
    fallbackFractionPerThread.store(0.1, std::memory_order_relaxed);
    sizingGeneration.fetch_add(1, std::memory_order_release);
    delete statistics;
    statistics = new ZPerWorker<TLABStatistics>();
    reset_statistics();
}

void ZThreadLocalAllocBuffer::resize(AllocBuffer& buffer)
{
    // The buffer is thread-private; only the shared history needs the lock,
    // and publish_statistics() snapshots it into an atomic.
    buffer.ResizeTLAB(Heap::GetHeap().tlab_capacity(), fallbackFractionPerThread.load(std::memory_order_relaxed),
                      ZObjectSizeLimitSmall);
}

void ZThreadLocalAllocBuffer::reset_statistics()
{
    statistics->set_all(TLABStatistics{});
}

void ZThreadLocalAllocBuffer::publish_statistics()
{
    TLABStatistics total;
    ZPerWorkerIterator<TLABStatistics> iter(statistics);
    for (TLABStatistics* stats; iter.next(&stats);) { total.Update(*stats); }
    const size_t capacity = Heap::GetHeap().tlab_capacity();
    if (total.Used() != 0) {
        std::lock_guard<std::mutex> lock(sizingHistoryLock);
        allocatingThreads.Sample(total.allocatingThreads);
        if (Heap::GetHeap().tlab_used() > 0.5 * capacity) {
            requestedFraction.Sample(std::min(static_cast<double>(total.Used()) /
                                                 std::max(capacity, size_t{1}), 1.0));
        }
        const size_t threads = std::max(static_cast<size_t>(allocatingThreads.Average() + 0.5), size_t{1});
        fallbackFractionPerThread.store(requestedFraction.Average() / threads, std::memory_order_relaxed);
    }
    sizingGeneration.fetch_add(1, std::memory_order_release);
    VLOG(REPORT, "TLAB totals: used=%zu capacity=%zu allocated=%zu refills=%zu refill-waste=%zu gc-waste=%zu threads=%zu slow-allocations=%zu",
         Heap::GetHeap().tlab_used(), capacity, total.allocatedSize, total.refills, total.refillWaste, total.gcWaste,
         total.allocatingThreads, total.slowAllocations);
}

void ZThreadLocalAllocBuffer::retire(Mutator& thread, TLABStatistics& stats)
{
    stats = TLABStatistics{};
    AllocBuffer& buffer = *thread.tlab();
    buffer.RetireTLAB(true);
    buffer.AccumulateTLABStatistics(stats, Heap::GetHeap().tlab_used(), Heap::GetHeap().tlab_capacity());
    resize(buffer);
}

void ZThreadLocalAllocBuffer::update_stats(Mutator& thread)
{
    statistics->addr()->Update(thread.GetStackWatermark().stats());
}

void AllocBuffer::AccumulateTLABStatistics(TLABStatistics& total, size_t used, size_t capacity)
{
    initSizingGeneration = 0; // the per-owner allocation fraction may change
    const size_t requested = tlabStatistics.Used();
    if (requested != 0) {
        if (used > 0.5 * capacity) {
            tlabAllocationFraction.Sample(std::min(static_cast<double>(requested) /
                                                   std::max(capacity, size_t{1}), 1.0));
        }
        tlabStatistics.allocatingThreads = 1;
    }
    total.Update(tlabStatistics);
    tlabStatistics = TLABStatistics{};
}


constexpr size_t AllocBuffer::MinTLABSize;

AllocBuffer* AllocBuffer::GetAllocBuffer()
{
    Mutator* owner = ThreadLocal::GetMutator();
    return owner != nullptr ? owner->tlab() : nullptr;
}

AllocBuffer::~AllocBuffer()
{
    FlushRegion();
}

void AllocBuffer::Init()
{
    if (initialized) { return; }
    initialized = true;
    tlabStatistics = {};
    tlabAllocationFraction = {};
    refillRate = {};
    static_assert(offsetof(AllocBuffer, tlab) == 0, "compiler TLAB inline ABI");
    static_assert(offsetof(TLAB, top) == 0, "compiler TLAB top ABI");
    static_assert(offsetof(TLAB, end) == 8, "compiler TLAB end ABI");
    static_assert(offsetof(TLAB, start) == 16 && offsetof(TLAB, hardEnd) == 24 && sizeof(TLAB) == 32,
                  "compiler TLAB bounds ABI");
    tlab = TLAB{};
    ThreadLocal::InitializeCleaner();
    const auto generation = sizingGeneration.load(std::memory_order_acquire);
    if (initSizingGeneration != generation) {
        ZThreadLocalAllocBuffer::resize(*this);
        initSizingGeneration = generation;
    } else {
        refillWasteLimit = InitialRefillWasteLimit();
    }
}

void AllocBuffer::Fini()
{
    if (!initialized) { return; }
    initialized = false;
    const size_t used = tlab.top - tlab.start;
    initialSliceBytes = used != 0 && used <= MinTLABSize && tlabStatistics.refills == 1
        ? static_cast<uint16_t>(AlignUp(used, size_t{64})) : 0;
    // Mark stacks and store buffers are flushed by on_thread_detach.
    FlushRegion();
    // JavaThread::exit calls retire_tlab() without a statistics destination
    // (javaThread.cpp:831). Only root workers contribute watermark snapshots
    // to the cycle totals; exiting threads do not write a shared accumulator.
}

// ThreadLocalAllocBuffer::fill (threadLocalAllocBuffer.cpp:201).
void AllocBuffer::FillTLAB(uintptr_t start, size_t size)
{
    FillTLAB(start, size, size, false);
}

void AllocBuffer::FillTLAB(uintptr_t start, size_t size, size_t readySize, bool precleared)
{
    CHECK(readySize <= size && (precleared || readySize == size));
    initialSliceBytes = 0;
    tlabPrecleared = precleared;
#if defined(CJCJ_SELFHOST_ZGC_ALLOC)
    CJCJ_ZTlabFill(&tlab, start, size, readySize);
#else
    tlab.start = start;
    tlab.top = start;
    tlab.end = start + readySize;
    tlab.hardEnd = start + size;
#endif
    // The same owner records both values until the watermark takes its snapshot.
    tlabStatistics.allocatedSize += size;
    ++tlabStatistics.refills;
    refillWasteLimit = InitialRefillWasteLimit();
}

// memAllocator.cpp:311-313 clears the whole TLAB on refill. Clear it in steps
// instead, and move end only over cleared bytes. The slow path that finds end
// below the real end follows memAllocator.cpp:257-272.
void AllocBuffer::ExtendTLAB(size_t size)
{
    CHECK(tlabPrecleared && size <= TLABFree());
#if defined(CJCJ_SELFHOST_ZGC_ALLOC)
    const uintptr_t newEnd = CJCJ_ZTlabExtendedEnd(&tlab, size, ZeroingStep);
    if (newEnd == 0) { return; }
#else
    const size_t spare = TLABFree() - size;
    // Do not leave a short last step.
    const size_t ahead = spare < ZeroingStep + ZeroingStep / 2 ? spare : ZeroingStep;
    const uintptr_t newEnd = tlab.top + size + ahead;
    if (newEnd <= tlab.end) { return; }
#endif
    std::memset(reinterpret_cast<void*>(tlab.end), 0, newEnd - tlab.end);
    tlab.end = newEnd;
}

void AllocBuffer::PassTail(AllocBuffer& next)
{
    next.FillTLAB(tlab.top, TLABFree(), tlab.end - tlab.top, tlabPrecleared);
    // The donor accounts the tail as used and retires with no filler to write.
    tlab.top = tlab.hardEnd;
    tlab.end = tlab.hardEnd;
}

ZPage* AllocBuffer::GetRegion() const
{
    return tlab.start == 0 ? nullptr : Heap::page(to_zaddress_unsafe(tlab.start));
}

#if !defined(CJCJ_SELFHOST_ZGC_ALLOC)
uintptr_t AllocBuffer::AllocateInTLAB(size_t size)
{
#if defined(CJCJ_SELFHOST_ZGC_HEAP)
    static_assert(sizeof(uintptr_t) == sizeof(uint64_t), "live TLAB requires LP64 pointers");
    return CJCJ_ZThreadLocalAllocBufferLiveAllocate(reinterpret_cast<uint64_t*>(&tlab.top), tlab.end, size);
#else
    if (size > tlab.end - tlab.top) { return 0; }
    const uintptr_t result = tlab.top;
    tlab.top += size;
    return result;
#endif
}
#endif

void AllocBuffer::RetireTLAB(bool gcWaste)
{
    // A live owner keeps its rate across GC. Empty probes only need the
    // clock to decay an existing window after a long idle interval.
    const size_t used =
#if defined(CJCJ_SELFHOST_ZGC_HEAP)
        CJCJ_ZThreadLocalAllocBufferLiveUsed(tlab.top, tlab.start);
#else
        tlab.top - tlab.start;
#endif
    if (used != 0 || refillRate.HasHistory()) {
        refillRate.Observe(used, TimeUtil::NanoSeconds());
    }
    RetireSlice(gcWaste);
}

// threadLocalAllocBuffer.cpp:130-158: make the unused tail parsable before retirement.
void AllocBuffer::RetireSlice(bool gcWaste)
{
    if (tlab.start == 0) { return; }
    // A donor that passed its tail to the next task has no filler to write.
    if (tlab.top < tlab.hardEnd) {
        const size_t waste = tlab.hardEnd - tlab.top;
        // The filler is a byte array, so its uncleared payload is never traced.
        // Only debug builds zap it.
#ifndef NDEBUG
        CollectedHeap::fill_with_dummy_object(tlab.top, tlab.hardEnd, true);
#else
        CollectedHeap::fill_with_dummy_object(tlab.top, tlab.hardEnd, false);
#endif
        if (gcWaste) { tlabStatistics.gcWaste += waste; }
        else { tlabStatistics.refillWaste += waste; }
    }
    tlab = TLAB{};
}

void AllocBuffer::ClearRegion() { RetireTLAB(true); }

void AllocBuffer::FlushRegion()
{
    // Fini and destruction have no next refill. Init resets the rate on reuse.
    RetireSlice(true);
}

// threadLocalAllocBuffer.inline.hpp:57-91, byte units in this runtime.
size_t AllocBuffer::ComputeTLABSize(size_t objectSize, size_t maxSize) const
{
    maxSize = AlignDown(maxSize, size_t{8});
    if (objectSize > maxSize || maxSize < MinTLABSize) { return 0; }
    // Reused carriers frequently need a single small allocation followed by
    // exit. Size only their first refill using the last single-slice execution.
    if (initialSliceBytes != 0 && objectSize <= MinTLABSize) {
        return AlignUp(std::max<size_t>(objectSize, initialSliceBytes), size_t{8});
    }
    constexpr size_t largeThreshold = 64 * 1024;
    constexpr size_t largeSlack = 8 * 1024;
    const bool busy = refillRate.IsBusy();
    const size_t smallCap = refillRate.SmallObjectCap(busy);
    const size_t cap = objectSize > largeThreshold ? maxSize :
        std::min(maxSize, std::max(objectSize, smallCap));
    const size_t spare = objectSize > largeThreshold ? largeSlack :
        (busy ? smallCap : desiredTLABSize.load(std::memory_order_relaxed));
    return AlignUp(objectSize + std::min(spare, cap - objectSize), size_t{8});
}

void AllocBuffer::ResizeTLAB(size_t capacity, double fallbackFraction, size_t maxSize)
{
    constexpr size_t targetRefills = 50;
    double fraction = tlabAllocationFraction.Average();
    if (std::fpclassify(fraction) == FP_ZERO) { fraction = fallbackFraction; }
    const size_t allocation = static_cast<size_t>(fraction * capacity);
    const size_t desired = std::min(std::max(allocation / targetRefills, MinTLABSize),
                                    std::min(maxSize, size_t{32 * 1024}));
    desiredTLABSize.store(AlignUp(desired, size_t{8}), std::memory_order_relaxed);
    refillWasteLimit = InitialRefillWasteLimit();
}

// HotSpot threadLocalAllocBuffer.cpp:62-68. This runtime stores byte sizes.
// Scale with desiredTLABSize (1/12 = 2,728 B on 32 KiB TLABs, vs 512 B before)
// so 2 KiB-class objects (e.g. lru 2,064 B) refill cleanly without spilling to
// mem_allocate_outside_tlab(), while tiny fresh-thread TLABs (2 KiB) and 3 KiB
// retain-tail probes still preserve a usable retainable tail.
size_t AllocBuffer::InitialRefillWasteLimit() const
{
#if defined(CJCJ_SELFHOST_ZGC_HEAP)
    return CJCJ_ZThreadLocalAllocBufferLiveInitialWaste(
        desiredTLABSize.load(std::memory_order_relaxed), MinTLABSize);
#else
    const size_t desired = desiredTLABSize.load(std::memory_order_relaxed);
    const size_t cap = std::max(desired, MinTLABSize);
    return AlignDown(cap / 12, sizeof(uintptr_t));
#endif
}

// HotSpot threadLocalAllocBuffer.cpp:68; convert HeapWords to byte units.
size_t AllocBuffer::RefillWasteLimitIncrement()
{
    return 4 * sizeof(uintptr_t);
}

// HotSpot threadLocalAllocBuffer.inline.hpp:90-97.
void AllocBuffer::RecordSlowAllocation(size_t objectSize)
{
    (void)objectSize;
    refillWasteLimit += RefillWasteLimitIncrement();
    ++tlabStatistics.slowAllocations;
}

MAddress AllocBuffer::Allocate(size_t totalSize, AllocType allocType)
{
    (void)allocType;
    return AllocateInTLAB(totalSize);
}
} // namespace MapleRuntime
