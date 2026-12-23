// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

#include "Heap/z/zBarrierSet.hpp"
#include "Heap/z/zBarrierSet.inline.hpp"
#include "Heap/z/zAddress.inline.hpp"
#include "Heap/z/zBarrier.inline.hpp"
#include "Heap/z/zHeap.hpp"
#include "Heap/z/zPage.inline.hpp"
#include "Mutator/Mutator.h"
#include "Mutator/ThreadLocal.h"
#include "Common/BaseObject.inline.h"
#include <algorithm>

namespace MapleRuntime {
ZBarrierSet* ZBarrierSet::_barrier_set = nullptr;

void ZBarrierSet::set_barrier_set(ZBarrierSet* barrier_set)
{
    assert(_barrier_set == nullptr && "Already initialized");
    ThreadGCData& bootstrap = ThreadLocal::GetNativeGCData();
    _barrier_set = barrier_set;
    _barrier_set->on_thread_create(bootstrap);
}

void ZBarrierSet::on_thread_create(ThreadGCData& data)
{
    if (data.storeBarrierBuffer != nullptr) { return; }
    data.storeBarrierBuffer = new StoreBarrierBuffer();
}

void ZBarrierSet::on_thread_destroy(ThreadGCData& data)
{
    delete data.storeBarrierBuffer;
    data.storeBarrierBuffer = nullptr;
}

void ZBarrierSet::on_slowpath_allocation_exit(BaseObject* new_obj)
{
    const ZPage* const page = Heap::page(from_object(new_obj));
    if (!page->allows_raw_null()) {
        // ZGC zBarrierSet.cpp:293-301 deoptimizes here. AOT has no deopt;
        // cjcj-llvm#15 only admits allocations that cannot yield after allocation.
        CHECK_DETAIL(false, "allocation exit must allow raw null");
    }
}

ValuePayload::ValuePayload(std::byte* address, size_t size)
    : ValuePayload(address, size, Heap::IsHeapAddress(address) ? Kind::Heap : Kind::Uncolored) {}

ValuePayload::ValuePayload(std::byte* address, size_t size, Kind kind)
    : address(address), size(size), kind(kind) {}

ValuePayload::ValuePayload(std::byte* address, size_t size, GCTib layout, Kind kind)
    : ValuePayload(address, size, kind)
{
    if (size == 0) { return; }
    const uintptr_t start = reinterpret_cast<uintptr_t>(address);
    if (LIKELY(layout.IsGCTibWord())) {
        size_t leadBytes = 0;
        uint64_t mask = ZValueCopy::ExtractInlineTibMask(layout, start, start, size, leadBytes);
        while (mask != 0) {
            const size_t bit = static_cast<size_t>(__builtin_ctzll(mask));
            mask &= mask - 1;
            offsets.push_back(leadBytes + bit * sizeof(zpointer));
        }
        return;
    }
    layout.ForEachBitmapWordInRange(start, [&](RefField<>& slot) {
        offsets.push_back(reinterpret_cast<uintptr_t>(&slot) - start);
    }, start, start + size);
}

ValuePayload::ValuePayload(std::byte* address, size_t size, BaseObject* layout, std::byte* layoutStart)
    : ValuePayload(address, size)
{
    if (layout == nullptr || size == 0) { return; }
    TypeInfo* ti = layout->GetTypeInfo();
    if (!ti->HasRefField()) { return; }
    const uintptr_t start = reinterpret_cast<uintptr_t>(layoutStart);
    if (LIKELY(!ti->IsRawArray())) {
        const GCTib tib = ti->GetGCTib();
        if (LIKELY(tib.IsGCTibWord())) {
            size_t leadBytes = 0;
            uint64_t mask = ZValueCopy::ExtractInlineTibMask(
                tib, reinterpret_cast<uintptr_t>(layout) + TYPEINFO_PTR_SIZE, start, size, leadBytes);
            while (mask != 0) {
                const size_t bit = static_cast<size_t>(__builtin_ctzll(mask));
                mask &= mask - 1;
                offsets.push_back(leadBytes + bit * sizeof(zpointer));
            }
            return;
        }
    }
    layout->ForEachRefInStruct([&](RefField<>& slot) {
        offsets.push_back(reinterpret_cast<uintptr_t>(&slot) - start);
    }, start, start + size);
}

ValuePayload::ValuePayload(std::byte* address, size_t size, std::vector<size_t> offsets, Kind kind)
    : ValuePayload(address, size, kind)
{
    for (size_t offset : offsets) { this->offsets.push_back(offset); }
    std::sort(this->offsets.begin(), this->offsets.end());
    this->offsets.erase(std::unique(this->offsets.begin(), this->offsets.end()), this->offsets.end());
}

void ZBarrierSet::on_thread_attach(ThreadGCData& data, Mutator* owner, ThreadLocalData*)
{
    // Managed attach holds the phase read lock. Every installed mask is
    // determined by storeGood, so a parked owner in the same phase already
    // has the complete tuple (zAddress.cpp:78-94, zBarrierSet.cpp:256-267).
    if (owner == nullptr || data.storeGoodMask == 0 || data.storeGoodMask != ZPointerStoreGoodMask) {
        const auto masks = ThreadGCData::PublishedMasks();
        if (masks.storeGood == 0) { return; } // native pre-heap bootstrap
        data.InstallMasks(masks);
    }
    if (data.storeBarrierBuffer == nullptr) { on_thread_create(data); }
    CHECK(data.storeBarrierBuffer->IsEmpty());
    data.storeBarrierBuffer->owner = owner;
    data.storeBarrierBuffer->Initialize(data.storeGoodMask);
    if (owner != nullptr) {
        owner->GetStackWatermark().Reset();
    }
}

void ZBarrierSet::on_thread_detach(ThreadGCData& data)
{
    if (data.managedOwner && data.storeBarrierBuffer->IsEmpty() &&
        data.markStacks[0].IsEmpty() && data.markStacks[1].IsEmpty()) {
        data.storeBarrierBuffer->OnDetach();
        return;
    }
    Heap::GetHeap().mark_flush(data);
    if (data.storeBarrierBuffer != nullptr) {
        data.storeBarrierBuffer->OnDetach();
    }
}

BaseObject* ZBarrierSetRuntime::load_barrier_on_oop_field_preloaded(BaseObject* o, volatile zpointer* p)
{
    return to_object(ZBarrier::load_barrier_on_oop_field_preloaded(p, to_zpointer(reinterpret_cast<uintptr_t>(o))));
}

BaseObject* ZBarrierSetRuntime::load_barrier_on_weak_oop_field_preloaded(BaseObject* o, volatile zpointer* p)
{
    return to_object(ZBarrier::load_barrier_on_weak_oop_field_preloaded(p, to_zpointer(reinterpret_cast<uintptr_t>(o))));
}

void ZBarrierSetRuntime::store_barrier_on_oop_field_without_healing(volatile zpointer* p)
{
    ZBarrier::store_barrier_on_heap_oop_field(p, false);
}

void ZBarrierSetRuntime::store_barrier_on_oop_field_without_healing_no_keep_alive(volatile zpointer* p)
{
    ZBarrier::no_keep_alive_store_barrier_on_heap_oop_field(p);
}

} // namespace MapleRuntime
