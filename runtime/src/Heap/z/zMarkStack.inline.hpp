// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#pragma once
#include "Heap/z/zMarkStack.hpp"
#include "Heap/z/zMark.hpp"
#include "Heap/z/zAddress.inline.hpp"
namespace MapleRuntime {
size_t MarkStripeStack::Size() const
{
#if defined(CJCJ_SELFHOST_ZGC_HEAP)
    return CJCJ_ZMarkStackSize(reinterpret_cast<uint64_t>(this));
#else
    return top;
#endif
}
size_t MarkStripeStack::Capacity() const
{
#if defined(CJCJ_SELFHOST_ZGC_HEAP)
    return CJCJ_ZMarkStackCapacity(reinterpret_cast<uint64_t>(this));
#else
    return entries.length();
#endif
}
bool MarkStripe::IsEmpty() const { return published.IsEmpty() && overflowed.IsEmpty(); }
size_t MarkStripeSet::StripeId(const MarkStripe* stripe) const
{
    const size_t index = (reinterpret_cast<uintptr_t>(stripe) -
                          reinterpret_cast<uintptr_t>(stripes.data())) / sizeof(MarkStripe);
    CHECK_DETAIL(index < stripes.size(), "invalid mark stripe index=%zu", index);
    return index;
}
MarkStripe* MarkStripeSet::Next(MarkStripe* stripe) { return At((StripeId(stripe) + 1) & capacityMask); }
MarkStripe* MarkStripeSet::At(size_t stripeId)
{
    CHECK_DETAIL(stripeId < stripes.size(), "invalid mark stripe index=%zu", stripeId);
    return &stripes[stripeId];
}
const MarkStripe* MarkStripeSet::At(size_t stripeId) const
{
    CHECK_DETAIL(stripeId < stripes.size(), "invalid mark stripe index=%zu", stripeId);
    return &stripes[stripeId];
}






MarkStackEntry MarkStripeStack::Pop()
{
#if !defined(CJCJ_SELFHOST_ZGC_HEAP)
    CHECK_DETAIL(!IsEmpty(), "cannot pop from an empty mark stripe stack");
#endif
    constexpr size_t lookahead = 2;
    if (top > lookahead) {
        const auto& next = entries(this)[top - 1 - lookahead];
        if (!next.partial_array()) {
            const auto address = ZOffset::address_unsafe(to_zoffset(next.object_address()));
            __builtin_prefetch(reinterpret_cast<const void*>(untype(address)));
        }
    }
#if defined(CJCJ_SELFHOST_ZGC_HEAP)
    uint64_t raw = 0;
    // Fails on an empty stack, so no separate IsEmpty() call.
    CHECK_DETAIL(CJCJ_ZMarkStackPopRaw(reinterpret_cast<uint64_t>(this), &raw) != 0,
                 "failed to pop mark stack entry");
    return MarkStackEntry::FromRaw(raw);
#else
    return entries(this)[--top];
#endif
}







void MarkStripe::PublishStack(MarkStripeStack* stack, bool publish, MarkTerminate* terminate)
{
    CHECK_DETAIL(!stack->IsEmpty(), "never publish an empty mark stripe stack");
    if (publish) {
        published.Push(stack);
    } else {
        overflowed.Push(stack);
    }
    terminate->Wake();
}



















MarkStripe* MarkStripeSet::StripeForAddress(uintptr_t address)
{
    return At(StripeIndexForAddress(address));
}











void MarkThreadLocalStacks::Push(MarkStripeSet& stripes, MarkStripe* stripe, const MarkStackEntry& entry,
                                 bool publish)
{
    Push(stripes, stripes.StripeId(stripe), entry, publish);
}

void MarkThreadLocalStacks::PushSlow(MarkStripeSet& stripes, size_t stripeId, const MarkStackEntry& entry, bool publish)
{
    MarkStripeStack*& slot = stacks[stripeId];
    MarkStripeStack* const previous = slot;
    if (previous != nullptr) {
        stripes.At(stripeId)->PublishStack(previous, publish, stripes.Terminate());
        slot = nullptr;
    }

    slot = MarkStripeStack::Create(previous == nullptr);
    Activate(stripeId);
    CHECK_DETAIL(slot != nullptr, "failed to allocate local mark stripe stack");
#if defined(MRT_TESTABLE_INTERNALS)
    if (auto breakpoint = pushCreatedBreakpoint.load(std::memory_order_acquire)) { breakpoint(); }
#endif
    slot->Push(entry);
}

bool MarkThreadLocalStacks::Pop(MarkingSMR& smr, size_t workerId, MarkStripeSet& stripes, MarkStripe* stripe,
                                MarkStackEntry& entry)
{
    const size_t stripeId = stripes.StripeId(stripe);
    CHECK_DETAIL(stripeId < stackCount, "invalid pop mark stripe=%zu count=%zu", stripeId, stackCount);
    MarkStripeStack*& slot = stacks[stripeId];
    if (slot == nullptr) {
        slot = stripe->StealStack(smr, workerId);
        if (slot == nullptr) {
            return false;
        }
        Activate(stripeId);
    }
    entry = slot->Pop();
    if (slot->IsEmpty()) {
        Deactivate(stripeId);
        MarkStripeStack::Destroy(slot);
        slot = nullptr;
    }
    return true;
}

MarkStripeStack* MarkThreadLocalStacks::StealLocal(MarkStripeSet& stripes, MarkStripe* stripe)
{
    const size_t stripeId = stripes.StripeId(stripe);
    CHECK_DETAIL(stripeId < stackCount, "invalid steal-local stripe=%zu count=%zu", stripeId, stackCount);
    MarkStripeStack* const result = stacks[stripeId];
    stacks[stripeId] = nullptr;
    Deactivate(stripeId);
    return result;
}

void MarkThreadLocalStacks::Install(MarkStripeSet& stripes, MarkStripe* stripe, MarkStripeStack* stack)
{
    const size_t stripeId = stripes.StripeId(stripe);
    CHECK_DETAIL(stripeId < stackCount, "invalid install stripe=%zu count=%zu", stripeId, stackCount);
    CHECK_DETAIL(stacks[stripeId] == nullptr, "install target stripe=%zu is not empty", stripeId);
    stacks[stripeId] = stack;
    if (stack != nullptr) { Activate(stripeId); }
}



}
