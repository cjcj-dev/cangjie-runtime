#include "gc_worker_fixture.hpp"
// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

// Product partial-array chunking must visit each input slot exactly once.
// ZGC zMark.cpp:208-270: follow the leading range and consume local tails.
// ExpectPartition checks the live work partition after each product drain.
// check_partial_array_visits.py also checks actual slot multiplicity (including
// a repeated small follower whose barriers no longer change marking state).

#include <atomic>
#include <cstdint>
#include <csignal>
#include <cstring>
#include <set>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

#include <sstream>
#include <functional>
#include <memory>
#include <mutex>
#include <condition_variable>
#include <unordered_map>
#include <unordered_set>
#include <list>
#define private public
#include "Heap/z/zMark.hpp"
#undef private
#include "Base/Globals.h"
#include "Heap/z/zDriver.hpp"
#include "Heap/z/zBarrier.hpp"
#include "Heap/z/zMarkPartialArray.hpp"
#include "gc_heap_fixture.hpp"
#include "mark_publication_fixture.hpp"
#include "Heap/z/zMark.hpp"
#include "Heap/z/zMarkContext.hpp"
#include "Common/SuspendibleThreadSet.h"
#include "gc_unittest.hpp"
#include "zunittest.hpp"
#include "ObjectModel/MArray.inline.h"
#include "ObjectModel/RefField.inline.h"

#if defined(MRT_PARTIAL_ARRAY_FORCED_INTERNALS)
#undef MRT_TESTABLE_INTERNALS
#endif

using namespace MapleRuntime;
using namespace MapleRuntime::GcUnit;

#if defined(MRT_TESTABLE_INTERNALS)
namespace MapleRuntime {

struct PartialArrayTestAccess {
    static void StartFieldMark(Heap& collector)
    {
        auto& old = (*ZGeneration::old());
        if (old.Workers() == nullptr) MapleRuntime::GcUnit::InitializeGenerationWorkers(old, 1);
        Heap::GetHeap().old().Mark().BindWorkers(Heap::GetHeap().old().Workers());
        Heap::GetHeap().old().Mark().Start();
        old.set_phase(ZGenerationPhase::Mark);
    }

    static void ReadPublished(Heap& collector, std::vector<MarkStackEntry>& result)
    {
        auto& domain = *Heap::GetHeap().old().MarkPtr();
        for (size_t stripe = 0; stripe < domain.Stripes().NStripes(); ++stripe) {
            if (auto* stack = domain.Stacks().StealLocal(domain.Stripes(), domain.Stripes().At(stripe))) {
                while (!stack->IsEmpty()) result.push_back(stack->Pop());
                MarkStripeStack::Destroy(stack);
            }
        }
    }

    static void StoreTarget(const Heap& collector, RefField<>& field, BaseObject* target)
    {
        const RefField<> coloured = ZBarrier::GetAndTryTagRefField(target);
        field.StoreColoured(coloured.GetFieldValue());
    }
};

} // namespace MapleRuntime
#endif

namespace {

using Slot = std::uintptr_t;

void MarkRange(std::set<size_t>& out, size_t begin, size_t length)
{
    for (size_t i = 0; i < length; ++i) {
        out.insert(begin + i);
    }
}

std::set<size_t> OffSet(size_t length)
{
    std::set<size_t> s;
    MarkRange(s, 0, length);
    return s;
}

// Observe the actual product-owned pending ranges before the next drain.
// ZGC zMark.cpp:234-254 partitions remaining work without overlap. Healed
// fields account for completed work; no synthetic entries are fed downstream.
void ExpectPartition(ZMark& domain, Slot* addr, size_t length,
                     const std::vector<zpointer>& original, size_t step)
{
    const MAddress start = reinterpret_cast<MAddress>(addr);
    auto* fields = reinterpret_cast<RefField<>*>(addr);
    std::vector<size_t> visits(length, 0);
    size_t healed = 0;
    for (size_t i = 0; i < length; ++i) {
        if (fields[i].GetFieldValue() != original[i]) {
            ++visits[i];
            ++healed;
        }
    }
    size_t pending = 0;
    bool inRange = true;
    bool aligned = true;
    auto& local = domain.Stacks();
    std::vector<MarkStripeStack*> chunks(local.stacks, local.stacks + local.stackCount);
    // The fixture has one executing worker, paused between drain calls. Full
    // local chunks may have moved to either product-owned shared list; observe
    // both without popping, relocating or synthesizing their entries.
    for (size_t stripe = 0; stripe < domain.Stripes().NStripes(); ++stripe) {
        auto* owner = domain.Stripes().At(stripe);
        for (auto* list : { &owner->published, &owner->overflowed }) {
            for (auto* node = list->head.load(); node != nullptr; node = node->Next()) {
                chunks.push_back(node->Stack());
            }
        }
    }
    for (auto* stack : chunks) {
        if (stack == nullptr) continue;
        for (size_t i = 0; i < stack->Size(); ++i) {
            const auto entry = stack->entries(stack)[i];
            if (!entry.partial_array()) continue;
            const auto chunk = reinterpret_cast<uintptr_t>(MarkPartialArray::Decode(entry));
            const size_t count = entry.partial_array_length();
            ++pending;
            aligned &= chunk % sizeof(Slot) == 0;
            const bool valid = chunk >= start && chunk <= start + length * sizeof(Slot) &&
                               count <= (start + length * sizeof(Slot) - chunk) / sizeof(Slot);
            inRange &= valid;
            if (!valid || chunk % sizeof(Slot) != 0) continue;
            const size_t begin = (chunk - start) / sizeof(Slot);
            for (size_t j = 0; j < count; ++j) ++visits[begin + j];
        }
    }
    size_t missing = 0;
    size_t repeated = 0;
    for (size_t count : visits) {
        missing += count == 0;
        repeated += count > 1;
    }
    std::fprintf(stderr, "ARRAY_PARTITION step=%zu entries=%zu pending=%zu healed=%zu "
                         "range=%d aligned=%d missing=%zu repeated=%zu\n",
                 step, length, pending, healed, inRange, aligned, missing, repeated);
    GC_EXPECT_TRUE(inRange && aligned && missing == 0 && repeated == 0);
}

std::set<size_t> OnSet(GcHeapFixture& fx, Slot* addr, size_t length)
{
    WorkerFixture worker;
    SuspendibleThreadSetJoiner joiner;
    auto& domain = Heap::GetHeap().old().Mark();
    domain.ResizeWorkers(1);
    auto* fields = reinterpret_cast<RefField<>*>(addr);
    std::vector<BaseObject*> objects;
    std::vector<zpointer> original;
    for (size_t i = 0; i < length; ++i) {
        auto* object = fx.PlaceObject(fx.region0()->GetRegionStart() + i * 64);
        HeapSlotAt<>(reinterpret_cast<MAddress>(object) + TYPEINFO_PTR_SIZE).StoreColoured(zpointer::null);
        objects.push_back(object);
        fields[i].StoreColoured(StoreGoodPointer(object));
        original.push_back(fields[i].GetFieldValue());
    }
    fx.region0()->SetRegionAllocPtr(fx.region0()->GetRegionStart() + (length + 1) * 64);
    RestoreMarkFlips restore;
    ZGlobalsPointers::flip_old_mark_start();
    restore.old = true;
    const auto previous = Heap::GetHeap().old().phase();
    Heap::GetHeap().old().set_phase(ZGenerationPhase::Mark);
    MarkContext context(1, 0, domain.Stripes(), domain.Stacks());
    domain.follow_array_elements(context, reinterpret_cast<zpointer*>(addr), length, false);
    size_t step = 0;
    ExpectPartition(domain, addr, length, original, step);
    while (!domain.Stacks().IsEmpty() || !domain.Stripes().IsEmpty()) {
        // FollowWork steals non-home stripes before entering Drain. Reset the
        // one-worker termination round after the previous aborted step left it.
        // Neither the pending product entries nor their ownership are changed.
        domain.Terminate().Reset(1);
        ZAbort::abort();
        (void)domain.FollowWork(true);
        ExpectPartition(domain, addr, length, original, ++step);
        GC_EXPECT_TRUE(step <= length * 2 + 32);
    }
    context.Cache().Flush();
    Heap::GetHeap().old().set_phase(previous);
    std::set<size_t> observed;
    for (size_t i = 0; i < length; ++i) {
        if (fx.region0()->is_object_strongly_live(from_object(objects[i]))) observed.insert(i);
    }
    std::fprintf(stderr, "ARRAY_COVERAGE entries=%zu marked=%zu live=%u\n",
                 length, observed.size(), fx.region0()->live_objects());
    GC_EXPECT_EQ(fx.region0()->live_objects(), length);
    return observed;
}

std::set<size_t> ExpectSame(GcHeapFixture& fx, Slot* addr, size_t length)
{
    const std::set<size_t> off = OffSet(length);
    const std::set<size_t> on = OnSet(fx, addr, length);
    GC_EXPECT_TRUE(off == on);
    GC_EXPECT_EQ(on.size(), length);
    return on;
}

// Partial-array entries carry ZAddress::offset(chunk) (zMark.cpp:177-183), so
// the slot buffer lives in the heap address domain like every page.
struct SlotBuf {
    Slot* slots = nullptr;

    SlotBuf(size_t n, MAddress base)
    {
        slots = reinterpret_cast<Slot*>(AlignUp(base, MarkPartialArray::MIN_SIZE));
        for (size_t i = 0; i < n; ++i) {
            slots[i] = i + 1;
        }
    }

};


} // namespace

GC_TEST(PartialArray, EncodeDecodeRoundtrip)
{
    GcHeapFixture fx;
    SlotBuf buf(MarkPartialArray::MIN_LENGTH, fx.heapStart + 2 * ZGranuleSize);
    MarkStackEntry entry = MarkPartialArray::Encode(reinterpret_cast<zpointer*>(buf.slots), MarkPartialArray::MIN_LENGTH);
    GC_EXPECT_TRUE(entry.partial_array());
    // The offset is measured in aligned chunks, the length in elements.
    GC_EXPECT_EQ(entry.partial_array_offset(),
                 untype(ZAddress::offset(to_zaddress(reinterpret_cast<MAddress>(buf.slots)))) >>
                     MarkPartialArray::MIN_SIZE_SHIFT);
    const auto start = reinterpret_cast<uintptr_t>(MarkPartialArray::Decode(entry));
    GC_EXPECT_EQ(start, reinterpret_cast<uintptr_t>(buf.slots));
    GC_EXPECT_EQ(entry.partial_array_length(), MarkPartialArray::MIN_LENGTH);
}

GC_TEST(PartialArray, PageOffsetChunkRoundtrips)
{
    GcHeapFixture fx;
    SlotBuf buf(MarkPartialArray::MIN_LENGTH * 4, fx.heapStart + 2 * ZGranuleSize);
    constexpr size_t offsets[] = { 1, 8, 1776 };
    for (size_t offset : offsets) {
        const MAddress arrayStart = reinterpret_cast<MAddress>(buf.slots) + offset;
        const MAddress chunkStart = AlignUp(arrayStart + sizeof(Slot),
                                            static_cast<MAddress>(MarkPartialArray::MIN_SIZE));
        const MarkStackEntry entry = MarkPartialArray::Encode(
            reinterpret_cast<const zpointer*>(chunkStart), MarkPartialArray::MIN_LENGTH);
        const auto decoded = reinterpret_cast<uintptr_t>(MarkPartialArray::Decode(entry));
        GC_EXPECT_EQ(decoded, chunkStart);
        GC_EXPECT_EQ(entry.partial_array_length(), MarkPartialArray::MIN_LENGTH);
    }
}

#ifdef MRT_TESTABLE_INTERNALS
namespace {
void FollowPairArray(bool young, bool finalizable, size_t column)
{
    GcHeapFixture fx;
    const PageAge age = young ? PageAge::eden : PageAge::old;
    fx.region0()->reset(age);
    fx.region1()->reset(age);
    HeapSlotAt<>(reinterpret_cast<MAddress>(fx.obj0) + TYPEINFO_PTR_SIZE).StoreColoured(zpointer::null);
    HeapSlotAt<>(reinterpret_cast<MAddress>(fx.obj1) + TYPEINFO_PTR_SIZE).StoreColoured(zpointer::null);
    const auto first = StoreGoodPointer(fx.obj0);
    const auto last = StoreGoodPointer(fx.obj1);
    MarkPublicationFixture marking(MarkPublicationFixture::AtSafepoint{});
    RestoreMarkFlips restore;
    if (young) {
        ZGlobalsPointers::flip_young_mark_start();
        restore.young = true;
    } else {
        ZGlobalsPointers::flip_old_mark_start();
        restore.old = true;
    }
    GC_EXPECT_TRUE(ZPointer::is_store_bad(first));
    GC_EXPECT_TRUE(ZPointer::is_mark_bad(first));

    alignas(TypeInfo) unsigned char componentStorage[sizeof(TypeInfo)]{};
    alignas(TypeInfo) unsigned char arrayStorage[sizeof(TypeInfo)]{};
    auto* component = reinterpret_cast<TypeInfo*>(componentStorage);
    component->SetType(TypeKind::TYPE_KIND_STRUCT);
    component->SetInstanceSize(2 * sizeof(zpointer));
    component->SetFlagHasRefField();
    GCTib map{};
    map.tag = SIGN_BIT | (uintptr_t(1) << column);
    component->SetGCTib(map);
    auto* type = reinterpret_cast<TypeInfo*>(arrayStorage);
    type->SetType(TypeKind::TYPE_KIND_RAWARRAY);
    type->SetFlagHasRefField();
    type->SetComponentTypeInfo(component);

    constexpr size_t count = 3 * MarkPartialArray::MIN_LENGTH + 19;
    const MAddress address = fx.heapStart + 264;
    auto* array = reinterpret_cast<MArray*>(address);
    *reinterpret_cast<TypeInfo**>(array) = type;
    array->SetLength(count);
    auto* words = reinterpret_cast<zpointer*>(array->ConvertToCArray());
    for (size_t i = 0; i < count; ++i) {
        HeapSlotAt(words + 2 * i + column).StoreColoured(i + 1 == count ? last : first);
        HeapSlotAt(words + 2 * i + (1 - column)).StoreColoured(zpointer::null);
    }
    fx.region0()->SetRegionAllocPtr(reinterpret_cast<MAddress>(words + 2 * count));

    WorkerFixture worker;
    SuspendibleThreadSetJoiner joiner;
    ZMark& domain = young ? Heap::GetHeap().young().Mark() : Heap::GetHeap().old().Mark();
    MarkContext context(1, 0, domain.Stripes(), domain.Stacks());
    domain.MarkAndFollow(context, MarkStackEntry(untype(ZAddress::offset(from_object(array))),
                                                 false, false, true, finalizable));
    // The unique trailing target is reachable only via a continuation.
    GC_EXPECT_FALSE(fx.region1()->is_object_marked_live(from_object(fx.obj1)));
    size_t chunks = 0;
    MarkStackEntry entry;
    for (size_t stripe = 0; stripe < domain.Stripes().Count(); ++stripe) {
        while (domain.Stacks().Pop(domain.Smr(), 0, domain.Stripes(), domain.Stripes().At(stripe), entry)) {
            if (entry.partial_array()) {
                ++chunks;
                GC_EXPECT_EQ(entry.finalizable(), finalizable);
            }
            domain.MarkAndFollow(context, entry);
        }
    }
    context.Cache().Flush();
    GC_EXPECT_TRUE(chunks > 0);
    for (size_t i = 0; i < count; ++i) {
        const zpointer healed = HeapSlotAt(words + 2 * i + column).GetFieldValue();
        GC_EXPECT_TRUE(ZPointer::is_load_good(healed));
        GC_EXPECT_EQ(raw(ZPointer::uncolor(healed)), reinterpret_cast<uintptr_t>(i + 1 == count ? fx.obj1 : fx.obj0));
        GC_EXPECT_TRUE(young ? ZPointer::is_store_good(healed) :
                       finalizable ? ZPointer::is_marked_finalizable(healed) : ZPointer::is_mark_good(healed));
        GC_EXPECT_EQ(raw(HeapSlotAt(words + 2 * i + (1 - column)).GetFieldValue()), 0u);
    }
    GC_EXPECT_TRUE(fx.region1()->is_object_marked_live(from_object(fx.obj1)));
    GC_EXPECT_EQ(fx.region1()->is_object_marked_strong(from_object(fx.obj1)), !finalizable);
}
}

GC_OTHER_VM_TEST(PartialArray, YoungPairContinuationsHealEverySlot)
{
    FollowPairArray(true, false, 0);
}

GC_OTHER_VM_TEST(PartialArray, OldPairContinuationsPreserveReferenceColumn)
{
    FollowPairArray(false, false, 1);
}

GC_OTHER_VM_TEST(PartialArray, FinalizablePairContinuationsPreserveMarkKind)
{
    FollowPairArray(false, true, 0);
}

// Product ZMark::MarkAndFollow consumes the encoded heap offset through its
// partial-array branch (ZGC zMark.cpp:393-401); the sole non-null slot is reached.
GC_OTHER_VM_TEST(PartialArray, ProductPushFollowRoundtrips)
{
    GcHeapFixture fx;
    ZAddress::OnHeapCreated(fx.heapStart);
    ZAddress::OnHeapExtended(fx.heapStart + GcHeapFixture::kUnits * ZGranuleSize);
    SlotBuf buf(MarkPartialArray::MIN_LENGTH, fx.heapStart + 2 * ZGranuleSize);
    Heap& collector = Heap::GetHeap();
    std::vector<MarkStackEntry> workStack;
    RefField<>* const chunk = reinterpret_cast<RefField<>*>(buf.slots);
    for (size_t i = 0; i < MarkPartialArray::MIN_LENGTH; ++i) {
        chunk[i].StoreColoured(zpointer::null);
    }
    PartialArrayTestAccess::StoreTarget(collector, chunk[0], fx.obj0);

    const MarkStackEntry partial = MarkPartialArray::Encode(chunk->AsZPointer(), MarkPartialArray::MIN_LENGTH);
    GC_EXPECT_TRUE(partial.partial_array());

    // #607 fields publish into the generation mark domain, as ZMark's
    // barrier does; the old caller-owned staging stack is not that consumer.
    PartialArrayTestAccess::StartFieldMark(collector);
    ZGlobalsPointers::flip_old_mark_start();
    auto& domain = *Heap::GetHeap().old().MarkPtr();
    MarkContext context(1, 0, domain.Stripes(), domain.Stacks());
    domain.MarkAndFollow(context, partial);
    PartialArrayTestAccess::ReadPublished(collector, workStack);
    GC_EXPECT_FALSE(workStack.empty());
    const MarkStackEntry reached = workStack.back();
    workStack.pop_back();
    GC_EXPECT_FALSE(reached.partial_array());
    GC_EXPECT_TRUE(to_object(ZOffset::address(to_zoffset(reached.object_address()))) == fx.obj0);
}
#endif // MRT_TESTABLE_INTERNALS

GC_OTHER_VM_TEST(PartialArray, EmptyAndSingle)
{
    GcHeapFixture fx;
    SlotBuf buf(8, fx.heapStart + 2 * ZGranuleSize);
    ExpectSame(fx, buf.slots, 0);
    ExpectSame(fx, buf.slots, 1);
}

GC_OTHER_VM_TEST(PartialArray, ThresholdExact)
{
    GcHeapFixture fx;
    const size_t n = MarkPartialArray::MIN_LENGTH;
    SlotBuf buf(n, fx.heapStart + 2 * ZGranuleSize);
    ExpectSame(fx, buf.slots, n);
}

GC_OTHER_VM_TEST(PartialArray, ThresholdMinusOne)
{
    GcHeapFixture fx;
    const size_t n = MarkPartialArray::MIN_LENGTH - 1;
    SlotBuf buf(n, fx.heapStart + 2 * ZGranuleSize);
    ExpectSame(fx, buf.slots, n);
}

GC_OTHER_VM_TEST(PartialArray, ThresholdPlusOne)
{
    GcHeapFixture fx;
    const size_t n = MarkPartialArray::MIN_LENGTH + 1;
    SlotBuf buf(n, fx.heapStart + 2 * ZGranuleSize);
    ExpectSame(fx, buf.slots, n);
}

GC_OTHER_VM_TEST(PartialArray, MultiChunk)
{
    GcHeapFixture fx;
    const size_t n = MarkPartialArray::MIN_LENGTH * 8 + 17;
    SlotBuf buf(n, fx.heapStart + 2 * ZGranuleSize);
    ExpectSame(fx, buf.slots, n);
}

GC_OTHER_VM_TEST(PartialArray, BoundaryRefs)
{
    GcHeapFixture fx;
    const size_t n = MarkPartialArray::MIN_LENGTH * 3;
    SlotBuf buf(n, fx.heapStart + 2 * ZGranuleSize);
    const std::set<size_t> on = ExpectSame(fx, buf.slots, n);
    GC_EXPECT_TRUE(on.count(0) == 1);
    GC_EXPECT_TRUE(on.count(MarkPartialArray::MIN_LENGTH - 1) == 1);
    GC_EXPECT_TRUE(on.count(MarkPartialArray::MIN_LENGTH) == 1);
    GC_EXPECT_TRUE(on.count(n - 1) == 1);
}

GC_OTHER_VM_TEST(PartialArray, UnalignedStart)
{
    GcHeapFixture fx;
    const size_t n = MarkPartialArray::MIN_LENGTH * 4 + 3;
    SlotBuf buf(n + 16, fx.heapStart + 2 * ZGranuleSize);
    ExpectSame(fx, buf.slots + 3, n);
}

// ZGC zMark.cpp:185-196, 471-489. Stop after the first real drain entry
// using the existing abort state, then inspect the product-owned continuations.
GC_OTHER_VM_TEST(MarkConsumer1328, CrossStripePartialStaysLocalAndOverflowed)
{
    GcHeapFixture fx;
    WorkerFixture worker;
    ZMark domain(4, MarkingStacks::MarkingGeneration::MAJOR);
    domain.ResizeWorkers(4);
    auto& stripes = domain.Stripes();
    MarkThreadLocalStacks stacks(4);
    MarkContext context(4, 0, stripes, stacks);
    MAddress start = AlignUp(fx.heapStart + 2 * ZGranuleSize, MarkPartialArray::MIN_SIZE);
    while (stripes.StripeForAddress(start) == context.Stripe()) start += MarkPartialArray::MIN_SIZE;
    constexpr size_t length = 3 * MarkPartialArray::MIN_LENGTH + 17;
    std::memset(reinterpret_cast<void*>(start), 0, length * sizeof(MAddress));
    auto* target = stripes.StripeForAddress(start + MarkPartialArray::MIN_SIZE);
    GC_EXPECT_TRUE(target != context.Stripe());
    auto* full = MarkStripeStack::Create(true);
    const size_t capacity = full->Capacity();
    const auto empty = MarkPartialArray::Encode(reinterpret_cast<zpointer*>(start), 0);
    while (!full->IsFull()) full->Push(empty);
    stacks.Install(stripes, target, full);
    stacks.Push(stripes, context.Stripe(), MarkPartialArray::Encode(reinterpret_cast<zpointer*>(start), length), false);
    ZAbort::abort();
    const bool drained = domain.Drain(context, 0);
    auto* local = stacks.StealLocal(stripes, target);
    const size_t localCount = local == nullptr ? 0 : local->Size();
    const size_t published = target->published.Length();
    const size_t overflowed = target->overflowed.Length();
    std::fprintf(stderr, "PARTIAL1328_TARGET entries=1 capacity=%zu local=%zu published=%zu overflowed=%zu wake=%u\n",
                 capacity, localCount, published, overflowed, domain.Terminate().awakening.load(std::memory_order_relaxed));
    if (local != nullptr) MarkStripeStack::Destroy(local);
    while (auto* stack = target->StealStack(domain.Smr(), 0)) MarkStripeStack::Destroy(stack);
    // One target verdict includes placement and wake state, before diagnostics.
    GC_EXPECT_TRUE(localCount > 0 && published == 0 && overflowed == 1 && domain.Terminate().awakening.load(std::memory_order_relaxed) == 0);
    GC_EXPECT_FALSE(drained);
}

GC_TEST(MarkConsumer1328, PartialDoesNotWakeWithoutFullStack)
{
    GcHeapFixture fx;
    WorkerFixture worker;
    SuspendibleThreadSetJoiner joiner;
    ZMark domain(4, MarkingStacks::MarkingGeneration::MAJOR);
    domain.ResizeWorkers(4);
    auto& stripes = domain.Stripes();
    MarkThreadLocalStacks stacks(4);
    MarkContext context(4, 0, stripes, stacks);
    MAddress start = AlignUp(fx.heapStart + 2 * ZGranuleSize, MarkPartialArray::MIN_SIZE);
    while (stripes.StripeForAddress(start) == context.Stripe()) start += MarkPartialArray::MIN_SIZE;
    constexpr size_t length = 3 * MarkPartialArray::MIN_LENGTH + 17;
    std::memset(reinterpret_cast<void*>(start), 0, length * sizeof(MAddress));
    const auto partial = MarkPartialArray::Encode(reinterpret_cast<zpointer*>(start), length);
    domain.Terminate().Leave();
    domain.MarkAndFollow(context, partial);
    auto* target = stripes.StripeForAddress(start + MarkPartialArray::MIN_SIZE);
    auto* local = stacks.StealLocal(stripes, target);
    const size_t count = local == nullptr ? 0 : local->Size();
    const size_t wake = domain.Terminate().awakening.load(std::memory_order_relaxed);
    std::fprintf(stderr, "PARTIAL1328_WAKE entries=1 local=%zu wake=%zu\n", count, wake);
    GC_EXPECT_TRUE(count > 0 && target->IsEmpty() && wake == 0);

    // ZGC zMarkStack.inline.hpp:119-145. Repeat the split with a full
    // target stack so publication, not a direct test call, wakes the worker.
    while (!local->IsFull()) {
        local->Push(partial);
    }
    stacks.Install(stripes, target, local);
    domain.MarkAndFollow(context, partial);
    GC_EXPECT_TRUE(target->published.IsEmpty());
    auto* overflow = target->overflowed.Pop(domain.Smr(), 0);
    GC_EXPECT_TRUE(overflow == local);
    MarkStripeStack::Destroy(overflow);
    GC_EXPECT_EQ(domain.Terminate().awakening.load(std::memory_order_relaxed), 1u);
}

GC_TEST(MarkConsumer1328, YoungDrainRejectsAllocatingOldPage)
{
    const char* childFlag = "GC_UNIT_1328_INVALID_PAGE";
    if (std::getenv(childFlag) != nullptr) {
        signal(SIGABRT, SIG_DFL);
        GcHeapFixture fx;
        WorkerFixture worker;
        // ZGC zPage.inline.hpp:184-186: allocating, irrespective of generation.
        fx.region0()->reset(PageAge::old);
        ZMark domain(1, MarkingStacks::MarkingGeneration::YOUNG);
        domain.ResizeWorkers(1);
        MarkThreadLocalStacks stacks(1);
        MarkContext ctx(1, 0, domain.Stripes(), stacks);
        stacks.Push(domain.Stripes(), ctx.Stripe(),
            MarkStackEntry(untype(ZAddress::offset(from_object(fx.obj0))), true, false, false, false), false);
        std::fprintf(stderr, "INVALID_PAGE1328_INPUT entries=1 old=%d relocatable=%d\n",
                     !fx.region0()->IsYoungRegion(), fx.region0()->IsRelocatable());
        domain.Drain(ctx, 0);
        return;
    }
    GC_EXPECT_EQ(setenv(childFlag, "1", 1), 0);
    try {
        RunInOtherVm("MarkConsumer1328.YoungDrainRejectsAllocatingOldPage",
                     "mark consumer requires a relocatable page");
    } catch (...) {
        unsetenv(childFlag);
        throw;
    }
    unsetenv(childFlag);
    std::fprintf(stderr, "INVALID_PAGE1328_TARGET entries=1 matched_page_assert=1\n");
}
