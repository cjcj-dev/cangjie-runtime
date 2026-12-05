// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

// ZForwardingTable::get and ZRelocate::relocate_object: a selected forwarding
// answers from its entries; an empty entry does not manufacture a destination.
#include "gc_heap_fixture.hpp"
#include "gc_unittest.hpp"
#include "Heap/z/zMark.hpp"
#include "Heap/z/zRelocate.hpp"

using namespace MapleRuntime;
using namespace MapleRuntime::GcUnit;

namespace {
void InstallReceipt(GcHeapFixture& heap)
{
    ZPage* const page = heap.region0();
    heap.InstallPageOwner(page);
    const zaddress from = from_object(heap.obj0);
    const zaddress to = from_object(heap.obj1);
    auto* const forwarding = ZGeneration::generation(page->generation_id())->forwarding(unsafe(from));
    GC_EXPECT_TRUE(forwarding != nullptr);
    ForwardingCursor cursor;
    GC_EXPECT_EQ(forwarding->find(from, &cursor), zaddress::null);
    GC_EXPECT_EQ(forwarding->insert(from, to, &cursor), to);
}
}

GC_TEST(ForwardingNoGeometry, ArmedMissIsNullNotGeometry)
{
    GcHeapFixture heap;
    heap.InstallPageOwner(heap.region0());
    const zaddress_unsafe from = unsafe(from_object(heap.obj0));
    auto* const generation = ZGeneration::generation(heap.region0()->generation_id());
    auto* const forwarding = generation->forwarding_table().get(from);
    GC_EXPECT_TRUE(forwarding != nullptr);
    GC_EXPECT_EQ(forwarding->find(from), zaddress::null);
}

#if defined(MRT_TESTABLE_INTERNALS)
namespace MapleRuntime {
struct MutatorPublishTestAccess {
    static BaseObject* RelocateInner(BaseObject* object, ZPage* page)
    {
        auto* const generation = ZGeneration::generation(page->generation_id());
        const zaddress_unsafe from = unsafe(from_object(object));
        return to_object(generation->relocate().relocate_object(generation->forwarding(from), from));
    }
    static BaseObject* ForwardImpl(BaseObject* from, ZPage* page)
    {
        ZGeneration::old()->set_phase(ZGenerationPhase::Relocate);
        return RelocateInner(from, page);
    }
};
}

GC_TEST(ForwardingNoGeometry, RelocateObjectFindHitSkipsCopy)
{
    GcHeapFixture heap;
    InstallReceipt(heap);
    GC_EXPECT_TRUE(MutatorPublishTestAccess::RelocateInner(heap.obj0, heap.region0()) == heap.obj1);
    GC_EXPECT_EQ(heap.obj0->GetObjectState().GetStateBits(), ObjectState::NORMAL);
}

GC_TEST(ForwardingNoGeometry, ForwardImplFindHitSkipsCopy)
{
    GcHeapFixture heap;
    InstallReceipt(heap);
    GC_EXPECT_TRUE(MutatorPublishTestAccess::ForwardImpl(heap.obj0, heap.region0()) == heap.obj1);
    GC_EXPECT_EQ(heap.obj0->GetObjectState().GetStateBits(), ObjectState::NORMAL);
}

GC_TEST(ForwardingNoGeometry, GenerationLookupFindHitSkipsCopy)
{
    GcHeapFixture heap;
    InstallReceipt(heap);
    GC_EXPECT_TRUE(to_object(ZGeneration::old()->relocate_or_remap_object(unsafe(from_object(heap.obj0)))) == heap.obj1);
    GC_EXPECT_EQ(heap.obj0->GetObjectState().GetStateBits(), ObjectState::NORMAL);
}
#endif // MRT_TESTABLE_INTERNALS
