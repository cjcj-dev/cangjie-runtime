// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#ifndef MRT_ALLOC_BUFFER_H
#define MRT_ALLOC_BUFFER_H

#include <algorithm>
#include <functional>

#include "Common/TypeDef.h"
#include "Heap/z/zAddress.inline.hpp"
#include "Heap/z/zMarkStackEntry.hpp"


#include "Heap/z/zValue.hpp"
#include "Heap/z/zPageFwd.hpp"
#include "Base/Globals.h"

#if defined(CJCJ_SELFHOST_ZGC_HEAP)
extern "C" uintptr_t CJCJ_ZThreadLocalAllocBufferLiveAllocate(uint64_t*, uint64_t, uint64_t);
extern "C" uint64_t CJCJ_ZThreadLocalAllocBufferLiveUsed(uint64_t, uint64_t);
extern "C" uint64_t CJCJ_ZThreadLocalAllocBufferLiveInitialWaste(uint64_t, uint64_t);
#endif

namespace MapleRuntime {
#if defined(CJCJ_SELFHOST_ZGC_ALLOC)
// rt_zgc_cycle/src/z_heap.cj. `tlab` is an AllocBuffer::TLAB.
extern "C" uintptr_t CJCJ_ZTlabAllocate(void* tlab, size_t size);
extern "C" void CJCJ_ZTlabFill(void* tlab, uintptr_t start, size_t size, size_t readySize);
extern "C" uintptr_t CJCJ_ZTlabExtendedEnd(const void* tlab, size_t size, size_t step);
#endif

class TLABAllocationAverage {
public:
    void Sample(double value)
    {
        samples = std::min(samples + 1, 100u);
        const unsigned weight = std::max(35u, 100u / samples);
        average = ((100 - weight) * average + weight * value) / 100.0;
    }
    double Average() const { return average; }
private:
    unsigned samples = 0;
    double average = 0;
};

// ThreadLocalAllocStats (threadLocalAllocBuffer.cpp:346-412), in bytes.
struct TLABStatistics {
    size_t allocatedSize = 0;
    size_t refillWaste = 0;
    size_t gcWaste = 0;
    size_t refills = 0;
    size_t slowAllocations = 0;
    size_t allocatingThreads = 0;

    size_t Used() const { return allocatedSize - refillWaste - gcWaste; }
    void Update(const TLABStatistics& other)
    {
        allocatedSize += other.allocatedSize;
        refillWaste += other.refillWaste;
        gcWaste += other.gcWaste;
        refills += other.refills;
        slowAllocations += other.slowAllocations;
        allocatingThreads += other.allocatingThreads;
    }
};


class Mutator;
class AllocBuffer;
// ZGC zThreadLocalAllocBuffer.hpp:31-46: worker statistics are distinct
// from the active thread's ThreadLocalAllocBuffer and its watermark snapshot.
class ZThreadLocalAllocBuffer {
public:
    static void initialize();
    static void resize(AllocBuffer& buffer);
    static void reset_statistics();
    static void publish_statistics();
    static void retire(Mutator& thread, TLABStatistics& stats);
    static void update_stats(Mutator& thread);
private:
    static TLABAllocationAverage allocatingThreads;
    static TLABAllocationAverage requestedFraction;
    static ZPerWorker<TLABStatistics>* statistics;
};

// Refill-time policy, private to each allocation buffer. Count consumed
// bytes (not requested capacity) in successive monotonic time windows.
class TLABRefillRate {
public:
    void Observe(size_t used, uint64_t now)
    {
        if (start == 0) { start = now; return; }
        bytes += used;
        const uint64_t elapsed = now - start;
        constexpr uint64_t windowNs = 4000000;
        constexpr uint64_t busyBytesPerUs = 256;
        if (elapsed < windowNs) {
            // A whole window's budget already consumed guarantees a busy
            // sample at the boundary. Keep counting for the sustained tier.
            if (bytes > busyBytesPerUs * windowNs / 1000) {
                busyRate = true;
            }
            return;
        }
        // Empty-TLAB probes (used == 0) only decay after genuine idle (> 4 windows);
        // they do not close/promote an in-progress window before real allocation occurs.
        if (used == 0 && elapsed <= 4 * windowNs) { return; }
        // Two full windows above 3 GB/s admit a 256 KiB slice; sustained > 256 MB/s
        // admits a 64 KiB slice. An idle interval (> 4 windows) or slow window drops back.
        if (elapsed <= 4 * windowNs) {
            busyRate = bytes * 1000ULL > busyBytesPerUs * elapsed;
            highWindows = bytes > 3 * elapsed ? std::min(highWindows + 1, 2u) : 0;
        } else {
            busyRate = false;
            highWindows = 0;
        }
        bytes = 0;
        start = now;
    }

    bool HasHistory() const { return start != 0; }
    bool IsBusy() const { return busyRate || highWindows > 0; }

    size_t SmallObjectCap(bool busy = false) const
    {
        if (highWindows == 2) { return 256 * 1024; }
        return ((busy || busyRate) ? 64 : 32) * 1024;
    }

private:
    uint64_t start = 0;
    uint64_t bytes = 0;
    unsigned highWindows = 0;
    bool busyRate = false;
};

// HotSpot gcUtil.cpp:29-56, TLABAllocationWeight=35. Startup samples
// use 1/n until the configured weight dominates.
class AllocBuffer {
public:
    AllocBuffer() = default;
    ~AllocBuffer();
    void Init();
    void Fini();
    static AllocBuffer* GetAllocBuffer();

    MAddress Allocate(size_t size, AllocType allocType);
    ZPage* GetRegion() const;
    size_t TLABSize() const { return tlab.hardEnd - tlab.start; }
    // gc/shared/threadLocalAllocBuffer.hpp:141 free(), up to the real end.
    size_t TLABFree() const { return tlab.hardEnd - tlab.top; }
    // Leading part of the TLAB that allocation can use without the slow path.
    size_t TLABReadySize() const { return tlab.end - tlab.start; }
    void FillTLAB(uintptr_t start, size_t size);
    void ClearRegion();
    // Move the unused tail, including its uncleared part, to an empty buffer.
    void PassTail(AllocBuffer& next);

    size_t RefillWasteLimit() const { return refillWasteLimit; }
    size_t InitialRefillWasteLimit() const;
    static size_t RefillWasteLimitIncrement();
    void RecordSlowAllocation(size_t objectSize);

    size_t ComputeTLABSize(size_t objectSize, size_t maxSize) const;
    void AccumulateTLABStatistics(TLABStatistics& total, size_t used, size_t capacity);
    void ResizeTLAB(size_t capacity, double fallbackFraction, size_t maxSize);



    void FlushRegion();
    void RetireTLAB(bool gcWaste);

private:
    friend class AllocBufferTest;

    // Ordinary callers can install an uninitialized slice. Only the allocator
    // that cleared the owned extent can publish precleared=true.
    friend class ThreadLocalMemAllocator;
    // readySize bytes at start are allocatable now; the rest needs ExtendTLAB.
    void FillTLAB(uintptr_t start, size_t size, size_t readySize, bool precleared);
    // Clear past end, so that size more bytes fit. Requires size <= TLABFree().
    void ExtendTLAB(size_t size);
    static constexpr size_t ZeroingStep = 8 * 1024;
    void RetireSlice(bool gcWaste);
    bool IsTLABPrecleared() const { return tlabPrecleared; }

    // Inline TLAB bounds, as in HotSpot ThreadLocalAllocBuffer.
    // Compiler offsets are checked by check-cangjie-tlab-layout.py.
    // Compiled code bumps top up to end and never clears the object, so a
    // precleared TLAB keeps [top, end) zero. hardEnd is the real end, as
    // _allocation_end is behind a lowered _end in
    // gc/shared/threadLocalAllocBuffer.hpp:40-52; [end, hardEnd) is uncleared.
    // A TLAB that is not precleared has end == hardEnd.
    struct TLAB {
        uintptr_t top = 0;
        uintptr_t end = 0;
        uintptr_t start = 0;
        uintptr_t hardEnd = 0;
    };
    TLAB tlab;
    // Offsets used by zTlabLive* in rt_zgc_cycle/src/z_heap.cj.
    static void CheckSelfhostLayout()
    {
        static_assert(sizeof(TLAB) == 32 && sizeof(uintptr_t) == 8);
        static_assert(offsetof(TLAB, top) == 0 && offsetof(TLAB, end) == 8);
        static_assert(offsetof(TLAB, start) == 16 && offsetof(TLAB, hardEnd) == 24);
    }
    bool initialized = false;
    bool tlabPrecleared = false;
    // Only a byte count crosses executions. The previous slice is retired.
    uint16_t initialSliceBytes = 0;
    static constexpr size_t MinTLABSize = 2 * 1024;
#if defined(CJCJ_SELFHOST_ZGC_ALLOC)
    uintptr_t AllocateInTLAB(size_t size) { return CJCJ_ZTlabAllocate(&tlab, size); }
#else
    uintptr_t AllocateInTLAB(size_t size);
#endif

    // HotSpot ThreadLocalAllocBuffer: thread-owned statistics survive refills
    // and reset only at a young-cycle boundary.
    uint64_t initSizingGeneration = 0;
    size_t refillWasteLimit = 0;
    TLABStatistics tlabStatistics;
    TLABAllocationAverage tlabAllocationFraction;
    TLABRefillRate refillRate;
    std::atomic<size_t> desiredTLABSize{ MinTLABSize };
};
} // namespace MapleRuntime
#endif // MRT_ALLOC_BUFFER_H
