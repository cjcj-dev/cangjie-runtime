// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#ifndef MRT_MARK_STRIPE_H
#define MRT_MARK_STRIPE_H

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>
#include "Base/Macros.h"

#include "Heap/z/zGlobals.hpp"
#include "Heap/z/zMarkStackEntry.hpp"
#include "Heap/z/zAttachedArray.hpp"

#include "Heap/z/zMarkingSMR.hpp"

#include "Heap/z/zMarkCache.hpp"

#include "Heap/z/zMarkContext.hpp"
#include "Heap/z/zPageFwd.hpp"

namespace MapleRuntime {

class MarkStripeStack;
#if defined(CJCJ_SELFHOST_ZGC_HEAP)
struct MarkStripeStackLayoutProbe;
#endif

#if defined(CJCJ_SELFHOST_ZGC_HEAP)
extern "C" uint64_t CJCJ_ZMarkStackCreate(bool);
extern "C" uint64_t CJCJ_ZMarkStackDestroy(uint64_t);
extern "C" uint64_t CJCJ_ZMarkStackIsEmpty(uint64_t);
extern "C" uint64_t CJCJ_ZMarkStackIsFull(uint64_t);
extern "C" size_t CJCJ_ZMarkStackSize(uint64_t);
extern "C" size_t CJCJ_ZMarkStackCapacity(uint64_t);
extern "C" uint64_t CJCJ_ZMarkStackPushRaw(uint64_t, uint64_t);
extern "C" uint64_t CJCJ_ZMarkStackPopRaw(uint64_t, uint64_t*);
#endif

class BaseObject;

// ZGC zMarkStack.hpp:35-54. A chunk is single-owner while it is being
// filled/drained and becomes immutable while linked on a shared stripe.
class MarkStripeStack {
public:
    static MarkStripeStack* Create(bool firstStack);
    static void Destroy(MarkStripeStack* stack);

    MarkStripeStack(const MarkStripeStack&) = delete;
    MarkStripeStack& operator=(const MarkStripeStack&) = delete;

    bool IsEmpty() const
    {
#if defined(CJCJ_SELFHOST_ZGC_HEAP)
        return CJCJ_ZMarkStackIsEmpty(reinterpret_cast<uint64_t>(this)) != 0;
#else
        return top == 0;
#endif
    }
    bool IsFull() const
    {
#if defined(CJCJ_SELFHOST_ZGC_HEAP)
        return CJCJ_ZMarkStackIsFull(reinterpret_cast<uint64_t>(this)) != 0;
#else
        return top == entries.length();
#endif
    }
    size_t Size() const;
    size_t Capacity() const;
    void Push(const MarkStackEntry& entry)
    {
#if defined(CJCJ_SELFHOST_ZGC_HEAP)
        // Fails on a full stack, so no separate IsFull() call.
        CHECK_DETAIL(CJCJ_ZMarkStackPushRaw(reinterpret_cast<uint64_t>(this), entry.raw()) != 0,
                     "failed to push mark stack entry");
#else
        CHECK_DETAIL(!IsFull(), "cannot push to a full mark stripe stack");
        entries(this)[top++] = entry;
#endif
    }
    MarkStackEntry Pop();


private:
#if defined(CJCJ_SELFHOST_ZGC_HEAP)
    friend struct MarkStripeStackLayoutProbe;
#endif
    using AttachedArray = ZAttachedArray<MarkStripeStack, MarkStackEntry>;
    explicit MarkStripeStack(size_t capacity);
    ~MarkStripeStack() = default;
    size_t top = 0;
    AttachedArray entries;
};

#if defined(CJCJ_SELFHOST_ZGC_HEAP)
struct MarkStripeStackLayoutProbe {
    static_assert(offsetof(MarkStripeStack, top) == 0, "live mark stack top offset must be zero");
    static_assert(offsetof(MarkStripeStack, entries) == sizeof(size_t),
                  "live mark stack entries offset must follow top");
};
#endif

class MarkStripeStackListNode {
public:
    explicit MarkStripeStackListNode(MarkStripeStack* stack);

    MarkStripeStack* Stack() const;
    MarkStripeStackListNode* Next() const;
    void SetNext(MarkStripeStackListNode* value);

private:
    MarkStripeStack* const stack;
    MarkStripeStackListNode* next = nullptr;
};

// Hazard-pointer safe memory reclamation for the lock-free stack nodes. Each
// worker owns exactly one WorkerState; only hazard scans read remote states.
// Ported from ZGC zMarkingSMR.cpp:34-112.


class alignas(64) MarkStripeStackList {
public:
    MarkStripeStackList() = default;
    MarkStripeStackList(const MarkStripeStackList&) = delete;
    MarkStripeStackList& operator=(const MarkStripeStackList&) = delete;

    bool IsEmpty() const;
    size_t Length() const;
    void Push(MarkStripeStack* stack);
    MarkStripeStack* Pop(MarkingSMR& smr, size_t workerId);

private:
    std::atomic<MarkStripeStackListNode*> head{ nullptr };
    std::atomic<ptrdiff_t> length{ 0 };
};

class MarkTerminate;

class MarkStripe {
public:
    bool IsEmpty() const;
    size_t Population() const;
    void PublishStack(MarkStripeStack* stack, bool publish, MarkTerminate* terminate);
    MarkStripeStack* StealStack(MarkingSMR& smr, size_t workerId);

private:
    // Keep producer-published and worker-overflow stacks separate, like ZGC,
    // so GC workers do not contend on the mutator/root publication head.
    MarkStripeStackList published;
    MarkStripeStackList overflowed;
};

class MarkStripeSet {
public:
    explicit MarkStripeSet(size_t stripeCount);
    MarkStripeSet(const MarkStripeSet&) = delete;
    MarkStripeSet& operator=(const MarkStripeSet&) = delete;

    size_t Count() const { return stripes.size(); }
    size_t NStripes() const;
    size_t NStripesMask() const { return nstripesMask.load(std::memory_order_relaxed); }
    void SetNStripes(size_t value);
    bool TrySetNStripes(size_t oldNStripes, size_t newNStripes);
    size_t CalculateNStripes(size_t nworkers) const;
    bool IsCrowded() const;
    void SetTerminate(MarkTerminate* value) { terminate = value; }
    MarkTerminate* Terminate() const { return terminate; }
    bool IsEmpty() const;
    size_t Population() const;
    size_t FirstNonEmptyStripe() const;
    size_t StripeIndexForAddress(uintptr_t address) const { return (address >> MARK_STRIPE_SHIFT) & NStripesMask(); }
    MarkStripe* StripeForAddress(uintptr_t address);
    MarkStripe* StripeForWorker(size_t workerCount, size_t workerId);
    size_t StripeId(const MarkStripe* stripe) const;
    MarkStripe* Next(MarkStripe* stripe);
    MarkStripe* At(size_t stripeId);
    const MarkStripe* At(size_t stripeId) const;

private:
    size_t capacityMask;
    std::atomic<size_t> nstripesMask;
    MarkTerminate* terminate = nullptr;
    std::vector<MarkStripe> stripes;
};

#if defined(MRT_TESTABLE_INTERNALS)
// Test-only breakpoint storage for SetPushCreatedBreakpoint.
extern std::atomic<void (*)()> pushCreatedBreakpoint;
#endif

class MarkThreadLocalStacks {
public:
    MarkThreadLocalStacks() : MarkThreadLocalStacks(ZMarkStripesMax) {}
    explicit MarkThreadLocalStacks(size_t stripeCount);
    ~MarkThreadLocalStacks();
    MarkThreadLocalStacks(const MarkThreadLocalStacks&) = delete;
    MarkThreadLocalStacks& operator=(const MarkThreadLocalStacks&) = delete;

    bool IsEmpty() const;
    size_t Population() const;
    void Push(MarkStripeSet& stripes, MarkStripe* stripe, const MarkStackEntry& entry, bool publish);
    void Push(MarkStripeSet& stripes, size_t index, const MarkStackEntry& entry, bool publish)
    {
        CHECK_DETAIL(index < stackCount, "invalid local mark stripe=%zu count=%zu", index, stackCount);
        MarkStripeStack* stack = stacks[index];
        if (LIKELY(stack != nullptr && !stack->IsFull())) {
            stack->Push(entry);
        } else {
            PushSlow(stripes, index, entry, publish);
        }
    }
    bool Pop(MarkingSMR& smr, size_t workerId, MarkStripeSet& stripes, MarkStripe* stripe,
             MarkStackEntry& entry);
    MarkStripeStack* StealLocal(MarkStripeSet& stripes, MarkStripe* stripe);
    void Install(MarkStripeSet& stripes, MarkStripe* stripe, MarkStripeStack* stack);
    bool Flush(MarkStripeSet& stripes);
#if defined(MRT_TESTABLE_INTERNALS)
    // Test-only: runs between slot Create() and the first entry push.
    static void SetPushCreatedBreakpoint(void (*callback)());
#endif

private:
    void PushSlow(MarkStripeSet& stripes, size_t index, const MarkStackEntry& entry, bool publish);
    // ZGC zMarkStack.hpp:126-128 stores the stripe slots in the thread data.
    // Explicit oversized stripe sets still use their requested capacity.
    MarkStripeStack* local[ZMarkStripesMax]{};
    uint64_t activeMask = 0;
    void Activate(size_t i) { if (i < 64) { activeMask |= uint64_t{1} << i; } }
    void Deactivate(size_t i) { if (i < 64) { activeMask &= ~(uint64_t{1} << i); } }
    const size_t stackCount;
    MarkStripeStack** const stacks;
};

// ZGC ZMarkCache analogue. Mark-bit claims remain atomic; only the page/region
// live-object and aligned-byte additions are coalesced per worker.

// Per-worker follow-work context: natural stripe + private stacks + live cache.


} // namespace MapleRuntime

#endif // MRT_MARK_STRIPE_H
