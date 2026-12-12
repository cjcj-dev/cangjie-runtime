// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

#include "gc_heap_fixture.hpp"
#include "mark_publication_fixture.hpp"
#include "Heap/z/zArrayCopy.inline.hpp"
#include "Heap/z/zBarrier.inline.hpp"
#include "Heap/z/zHeuristics.hpp"
#include "Heap/z/zMarkContext.hpp"
#include "Heap/z/zResurrection.inline.hpp"
#include "Heap/z/zStoreBarrierBuffer.hpp"
#include "Mutator/VMOperation.h"
#include "ObjectModel/MArray.inline.h"
#include "os/Processor.h"

extern "C" void CJ_MCC_ArrayCopyStruct(MapleRuntime::ObjectPtr, MapleRuntime::MAddress, size_t,
                                       MapleRuntime::ObjectPtr, MapleRuntime::MAddress, size_t);

namespace MapleRuntime::GcUnit {
namespace {
constexpr size_t pairSize = 2 * sizeof(zpointer);

struct PairArray {
    alignas(TypeInfo) unsigned char componentStorage[sizeof(TypeInfo)]{};
    alignas(TypeInfo) unsigned char arrayStorage[sizeof(TypeInfo)]{};
    MArray* array;
    MAddress content;
    size_t ref;

    PairArray(MAddress start, size_t count, size_t column)
        : array(reinterpret_cast<MArray*>(start)), ref(column * sizeof(zpointer))
    {
        auto* component = reinterpret_cast<TypeInfo*>(componentStorage);
        component->SetType(TypeKind::TYPE_KIND_STRUCT);
        component->SetInstanceSize(pairSize);
        component->SetFlagHasRefField();
        GCTib map{};
        map.tag = SIGN_BIT | (uintptr_t{1} << column);
        component->SetGCTib(map);
        auto* type = reinterpret_cast<TypeInfo*>(arrayStorage);
        type->SetType(TypeKind::TYPE_KIND_RAWARRAY);
        type->SetFlagHasRefField();
        type->SetComponentTypeInfo(component);
        *reinterpret_cast<TypeInfo**>(array) = type;
        array->SetLength(count);
        content = reinterpret_cast<MAddress>(array->ConvertToCArray());
    }

    HeapSlot<>& slot(size_t index) const { return HeapSlotAt<>(content + index * pairSize + ref); }
    uintptr_t& scalar(size_t index) const
    {
        return *reinterpret_cast<uintptr_t*>(content + index * pairSize + sizeof(zpointer) - ref);
    }

    void copy(size_t dst, size_t src, size_t count) const
    {
        CJ_MCC_ArrayCopyStruct(array, content + dst * pairSize, count * pairSize,
                              array, content + src * pairSize, count * pairSize);
    }
};
} // namespace

#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
template<typename Copy>
static void CheckDirtyGroup(Copy copy, size_t expectedScalarCalls)
{
    constexpr size_t words = 64;
    alignas(64) uintptr_t source[words + 1]{};
    alignas(64) uintptr_t destination[words + 1]{};
    auto* from = source + 1;
    auto* to = destination + 1;
    for (size_t i = 0; i < words; i += 2) {
        from[i] = (uintptr_t{1} << ZPointerFixedAddressShift) | ZPointerLoadGoodMask |
            (ZPointerStoreBadMask & ZPointerRememberedMask);
        from[i + 1] = UINTPTR_MAX - i;
        to[i] = ZPointerStoreGoodMask;
    }
    to[4] |= ZPointerStoreBadMask & ZPointerRememberedMask;
    static thread_local size_t scalarCalls;
    scalarCalls = 0;
    auto scalar = +[](volatile zpointer* dst, volatile zpointer* src) {
        ++scalarCalls;
        const uintptr_t value = raw(HeapSlotAt(src).GetFieldValue());
        HeapSlotAt(dst).StoreColoured(to_zpointer(
            (value & ~(ZPointerAllMetadataMask | ZPointerReservedMask)) | ZPointerStoreGoodMask));
    };
    copy(reinterpret_cast<std::byte*>(to), reinterpret_cast<std::byte*>(from), words, scalar);
    GC_EXPECT_EQ(scalarCalls, expectedScalarCalls);
    for (size_t i = 0; i < words; i += 2) {
        GC_EXPECT_EQ(to[i], (uintptr_t{1} << ZPointerFixedAddressShift) | ZPointerStoreGoodMask);
        GC_EXPECT_EQ(to[i + 1], from[i + 1]);
    }
}

GC_TEST(Wave7ArrayCopy, DirtyGroupLeavesCleanGroupsOnVectorPath)
{
    const bool wide = __builtin_cpu_supports("avx512f");
    if (!wide && !__builtin_cpu_supports("avx2")) { return; }
    CheckDirtyGroup(ZArrayCopy::Disjoint<2, 0>, wide ? 4u : 2u);
}

GC_TEST(Wave7ArrayCopy, Avx2RecoversOnlyDirtyVector)
{
    if (!__builtin_cpu_supports("avx2")) { return; }
    const auto kernel = ZArrayCopy::Avx2<2, 0>;
    CheckDirtyGroup([kernel](std::byte* to, std::byte* from, size_t words, ZArrayCopy::CopyRef scalar) {
        const size_t remaining = kernel(to, from, words);
        GC_EXPECT_EQ(remaining, words);
        ZArrayCopy::CopyRemainder<2, 0>(to, from, remaining, scalar, kernel, 4, 16);
    }, 2);
}
#endif

GC_TEST(Wave7ArrayCopy, OldSnapshotAndYoungRememberedSlot)
{
    GcHeapFixture heap;
    heap.region0()->reset(PageAge::old);
    heap.region1()->reset(PageAge::eden);
    RestoreMarkFlips flips;
    const zpointer old = CaptureStoreGoodThenFlipMark(heap.obj0, flips, false, true);
    MarkPublicationFixture marking(MarkPublicationFixture::AtSafepoint{});
    Mutator mutator;
    UnregisteredMutatorScope scope(mutator);
    constexpr size_t count = 32;
    constexpr size_t dirty = 27;
    PairArray array(heap.heapStart + 264, 2 * count, 0);
    const zpointer young = StoreGoodPointer(heap.obj1);
    const zpointer source = to_zpointer(raw(young) | (ZPointerStoreBadMask & ZPointerRememberedMask));
    GC_EXPECT_TRUE(ZPointer::is_load_good(source));
    GC_EXPECT_TRUE(ZPointer::is_store_bad(source));
    GC_EXPECT_TRUE(ZPointer::is_store_bad(old));
    GC_EXPECT_TRUE(array.content % 32 != 0);
    for (size_t i = 0; i < count; ++i) {
        array.slot(i).StoreColoured(source);
        array.scalar(i) = UINTPTR_MAX - i;
        array.slot(i + count).StoreColoured(i == dirty ? old : StoreGoodPointer(nullptr));
        if (i != dirty) { HeapTestRemset().Record(reinterpret_cast<MAddress>(&array.slot(i + count))); }
    }
    auto* const dirtySlot = &array.slot(count + dirty);
    GC_EXPECT_FALSE(SlotPageRemembered(reinterpret_cast<MAddress>(dirtySlot)));
    array.copy(count, 0, count);
    auto* buffer = ThreadLocal::GetGCData().storeBarrierBuffer;
    GC_EXPECT_EQ(buffer->Pending(), 1u);
    GC_EXPECT_TRUE(buffer->buffer[buffer->Current()].p == dirtySlot->AsZPointer());
    GC_EXPECT_EQ(buffer->buffer[buffer->Current()].prev, old);
    buffer->Flush();
    bool retained = false;
    marking.DrainOld([&](BaseObject* object, bool) { retained |= object == heap.obj0; });
    GC_EXPECT_TRUE(retained);
    for (size_t i = 0; i < count; ++i) {
        GC_EXPECT_TRUE(SlotPageRemembered(reinterpret_cast<MAddress>(&array.slot(i + count))));
        GC_EXPECT_EQ(array.slot(i + count).GetFieldValue(), young);
        GC_EXPECT_EQ(array.scalar(i + count), UINTPTR_MAX - i);
    }
}

GC_OTHER_VM_TEST(Wave7ArrayCopy, LoadBadFromRelocateStartAndOverlap)
{
    GcHeapFixture heap;
    heap.InstallPageOwner(heap.region1());
    auto* generation = heap.region1()->generation();
    auto* forwarding = generation->forwarding(to_zaddress_unsafe(reinterpret_cast<MAddress>(heap.obj1)));
    GC_EXPECT_TRUE(forwarding != nullptr);
    const auto from = from_object(heap.obj1);
    const auto to = from_object(heap.obj0);
    ForwardingCursor cursor = 0;
    forwarding->find(to_zaddress_unsafe(untype(from)), &cursor);
    GC_EXPECT_EQ(forwarding->insert(from, to, &cursor), to);
    const auto stale = StoreGoodPointer(heap.obj1);
    if (generation->id() == ZGenerationId::young) {
        ZGlobalsPointers::flip_young_relocate_start();
    } else {
        ZGlobalsPointers::flip_old_relocate_start();
    }
    GC_EXPECT_TRUE(ZPointer::is_load_bad(stale));
    constexpr size_t count = 65;
    constexpr size_t moved = 45;
    PairArray array(heap.heapStart + 264, 2 * count + 1, 1);
    for (size_t i = 0; i < 2 * count + 1; ++i) {
        array.slot(i).StoreColoured(i == moved ? stale : StoreGoodPointer(nullptr));
        array.scalar(i) = UINTPTR_MAX - i;
    }
    array.copy(count, 0, count);
    GC_EXPECT_TRUE(ZPointer::is_load_good(array.slot(moved).GetFieldValue()));
    GC_EXPECT_EQ(array.slot(count + moved).GetFieldValue(), StoreGoodPointer(heap.obj0));
    array.copy(count + 1, count, count);
    for (size_t i = 0; i < count; ++i) {
        GC_EXPECT_EQ(array.slot(count + 1 + i).GetFieldValue(),
                     StoreGoodPointer(i == moved ? heap.obj0 : nullptr));
        GC_EXPECT_EQ(array.scalar(count + 1 + i), UINTPTR_MAX - i);
    }
}

GC_TEST(Wave7ArrayCopy, PrimitiveColumnDoesNotResurrectOldReferent)
{
    GcHeapFixture heap;
    heap.region0()->reset(PageAge::old);
    MarkPublicationFixture marking(MarkPublicationFixture::AtSafepoint{});
    RestoreMarkFlips flips;
    const auto weak = CaptureStoreGoodThenFlipMark(heap.obj0, flips, false, true);
    const auto good = StoreGoodPointer(heap.obj1);
    const auto source = to_zpointer(raw(good) ^ ZPointerRememberedMask);
    GC_EXPECT_TRUE(ZPointer::is_load_good(source));
    GC_EXPECT_TRUE(ZPointer::is_store_bad(source));
    constexpr size_t count = 32;
    PairArray array(heap.heapStart + 264, 2 * count, 1);
    for (size_t i = 0; i < count; ++i) {
        array.slot(i).StoreColoured(source);
        array.scalar(i) = raw(weak);
        array.slot(count + i).StoreColoured(StoreGoodPointer(nullptr));
    }
    marking.CompleteOldMarkForAdmissionTest();
    GC_EXPECT_FALSE(heap.region0()->is_object_strongly_live(from_object(heap.obj0)));
    struct Unblock {
        ~Unblock() { ZResurrection::unblock(); }
    } unblock;
    {
        ScopedStopTheWorld stopped("Block resurrection for arraycopy test");
        ZResurrection::block();
    }
    array.copy(count, 0, count);
    for (size_t i = 0; i < count; ++i) {
        GC_EXPECT_EQ(array.slot(count + i).GetFieldValue(), good);
        GC_EXPECT_EQ(array.scalar(count + i), raw(weak));
    }
    GC_EXPECT_TRUE(is_null(ZBarrier::load_barrier_on_weak_oop_field_preloaded(nullptr, weak)));
}

GC_TEST(Wave7Mark, VisitsOnlyReferenceColumnOfTwoWordStructs)
{
    GcHeapFixture heap;
    MarkPublicationFixture marking(MarkPublicationFixture::AtSafepoint{});
    auto& mark = Heap::GetHeap().young().Mark();
    MarkContext context(1, 0, mark.Stripes(), mark.Stacks());
    constexpr size_t count = 65;
    for (size_t column : {0u, 1u}) {
        PairArray array(heap.heapStart + 264, count, column);
        const zpointer good = StoreGoodPointer(heap.obj1);
        const zpointer bad = to_zpointer(raw(good) | (ZPointerStoreBadMask & ZPointerRememberedMask));
        GC_EXPECT_TRUE(ZPointer::is_store_bad(bad));
        for (size_t i = 0; i < count; ++i) {
            array.slot(i).StoreColoured(i % 2 == 0 ? bad : zpointer::null);
            array.scalar(i) = UINTPTR_MAX - i;
        }
        heap.region0()->SetRegionAllocPtr(array.content + pairSize * count);
        const auto offset = ZAddress::offset(from_object(array.array));
        mark.MarkAndFollow(context, MarkStackEntry(untype(offset), false, false, true, false));
        for (size_t i = 0; i < count; ++i) {
            GC_EXPECT_EQ(array.slot(i).GetFieldValue(), i % 2 == 0 ? good : zpointer::null);
            GC_EXPECT_EQ(array.scalar(i), UINTPTR_MAX - i);
        }
    }
}

GC_COMPONENT_OTHER_VM_TEST(Wave7Allocator, EpochRetirementWidensOnlyEdenShards)
{
    OS::InitializeProcessorCount();
    if (OS::InitialActiveProcessorCount() < 8 || ZCPU::count() < 8) { return; }
    ZHeuristics::set_max_heap_size(size_t{2} * GB);
    ZAutomaticHeapSizing = true;
    ZSoftMaxExplicitlySet = false;
    SoftMaxHeapSize.store(64 * MB);
    B09RuntimeFixture runtime;
    auto& allocator = Heap::GetHeap().object_allocator();
    auto* eden = allocator.allocator(PageAge::eden);
    auto* survivor = allocator.allocator(PageAge::survivor1);
    eden->update_small_page_sharding(64 * MB);
    survivor->update_small_page_sharding(64 * MB);
    GC_EXPECT_EQ(eden->smallPageShardCount, 4u);
    GC_EXPECT_EQ(survivor->smallPageShardCount, 4u);
    SoftMaxHeapSize.store(64 * MB);
    {
        ScopedStopTheWorld stopped("Eden shard retirement");
        allocator.retire_pages(kPageAgeRangeYoung);
    }
    GC_EXPECT_EQ(eden->smallPageShardCount, 8u);
    GC_EXPECT_EQ(survivor->smallPageShardCount, 4u);
    const uintptr_t allocation = allocator.alloc_for_relocation(16, PageAge::eden);
    GC_EXPECT_TRUE(allocation != 0);
    GC_EXPECT_TRUE(*eden->shared_small_page_addr() == Heap::page(to_zaddress_unsafe(allocation)));
}
} // namespace MapleRuntime::GcUnit
