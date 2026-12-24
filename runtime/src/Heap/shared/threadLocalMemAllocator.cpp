// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
#include "Heap/shared/threadLocalMemAllocator.hpp"
#include "Heap/z/zHeap.hpp"
#include "Heap/z/zCollectedHeap.hpp"
#include "Mutator/Mutator.inline.h"
#include "schedule_rename.h"
#if defined(CANGJIE_TSAN_SUPPORT)
#include "Sanitizer/SanitizerInterface.h"
#endif
namespace MapleRuntime {
// gc/shared/memAllocator.cpp:255-325: the refill schedule (retain, retire,
// compute_size, allocate_new_tlab, clear, fill) belongs to this function.
// gc/shared/threadLocalAllocBuffer.hpp:142,152,167,170 only provides the
// basic operations it calls; the TLAB class has no allocation dispatch.
MAddress ThreadLocalMemAllocator::mem_allocate_inside_tlab_slow(AllocBuffer* tlab) const
{
    // memAllocator.cpp:257-272: end can be below the real end. Then the TLAB is
    // not full; move end and retry before the retain/retire decision.
    if (_size <= tlab->TLABFree()) {
        tlab->ExtendTLAB(_size);
        return tlab->Allocate(_size, _type);
    }
    // Retain the tlab and allocate the object outside it when the free amount
    // is too large to discard.
    if (tlab->TLABFree() > tlab->RefillWasteLimit()) {
        tlab->RecordSlowAllocation(_size);
        return 0;
    }
    // Discard the tlab and allocate a new one.
    tlab->RetireTLAB(false);
    const size_t tlabSize = tlab->ComputeTLABSize(_size, Heap::GetHeap().unsafe_max_tlab_alloc());
    if (tlabSize == 0) { return 0; }
    // Cangjie tasks can migrate while page allocation enters a saferegion.
    CJThreadPreemptOffCntAdd();
    size_t actualSize = 0;
    const uintptr_t start = ZCollectedHeap::heap()->allocate_new_tlab(_size, tlabSize, &actualSize);
    CJThreadPreemptOffCntSub();
    if (start == 0) { return 0; }
    // Clear only the first step of the new TLAB. The rest is cleared on demand,
    // so an early retirement does not pay for the unused tail.
    const bool zeroed = Heap::page(to_zaddress_unsafe(start))->has_zeroed_tail();
    tlab->FillTLAB(start, actualSize, zeroed ? actualSize : 0, true);
    tlab->ExtendTLAB(_size);
    return tlab->Allocate(_size, _type);
}
MAddress ThreadLocalMemAllocator::mem_allocate_outside_tlab() const
{
    return Heap::GetHeap().Allocate(_size, _type);
}
MAddress ThreadLocalMemAllocator::mem_allocate(bool& alreadyZeroed) const
{
    // Native callers without a mutator have no TLAB; that is the only
    // adaptation, gc/shared/memAllocator.cpp:327-350 only splits on UseTLAB.
    if (auto* mutator = ThreadLocal::GetMutator()) {
        // The buffer belongs to the logical mutator even if refill migrates it.
        auto* tlab = mutator->tlab();
        alreadyZeroed = tlab->IsTLABPrecleared();
        const MAddress addr = tlab->Allocate(_size, _type);
        if (addr != 0) { return addr; }
        const MAddress refilled = mem_allocate_inside_tlab_slow(tlab);
        if (refilled != 0) { alreadyZeroed = true; return refilled; }
    }
    const MAddress addr = mem_allocate_outside_tlab();
    alreadyZeroed = addr != 0 && Heap::page(to_zaddress_unsafe(addr))->has_zeroed_tail();
    return addr;
}
MAddress ThreadLocalMemAllocator::allocate() const
{
    bool alreadyZeroed;
    return allocate(alreadyZeroed);
}

MAddress ThreadLocalMemAllocator::AllocateForInitialization(size_t bytes, AllocType type, bool& alreadyZeroed)
{
    return ThreadLocalMemAllocator(RoundUp<size_t>(bytes, 8), type).allocate(alreadyZeroed);
}

MAddress ThreadLocalMemAllocator::allocate(bool& alreadyZeroed) const
{
    const MAddress addr = mem_allocate(alreadyZeroed);
#if defined(CANGJIE_TSAN_SUPPORT)
    if (addr != 0) { Sanitizer::TsanAllocObject(reinterpret_cast<void*>(addr), _size); }
#endif
    return addr;
}
}
