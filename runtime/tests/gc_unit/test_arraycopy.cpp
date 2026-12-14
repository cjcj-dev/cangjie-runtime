// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
#include "gc_heap_fixture.hpp"
#include "gc_unittest.hpp"
#include "ObjectModel/MArray.inline.h"
#include "ObjectModel/FieldInfo.h"
#include "Heap/Allocator/LocalObjectAllocator.h"
#include "ObjectModel/MObject.inline.h"
#include "Heap/z/zStoreBarrierBuffer.hpp"
#include "Heap/z/zThreadLocalAllocBuffer.hpp"
#include "Mutator/Mutator.inline.h"
#include <array>

#include "Heap/z/zAccess.hpp"
#include "Heap/z/zArrayCopy.inline.hpp"

using namespace MapleRuntime;
using namespace MapleRuntime::GcUnit;
extern "C" void MCC_WriteStructField(ObjectPtr, MAddress, size_t, MAddress, size_t, GCTib);
extern "C" void CJ_MCC_ArrayCopyRef(ObjectPtr, MAddress, size_t, ObjectPtr, MAddress, size_t);
extern "C" void CJ_MCC_ArrayCopyStruct(ObjectPtr, MAddress, size_t, ObjectPtr, MAddress, size_t);
extern "C" void CJ_MCC_ArrayCopyGeneric(ObjectPtr, MAddress, size_t, ObjectPtr, MAddress, size_t);
extern "C" void MCC_StartLocalRegion(FrameAddress*);
extern "C" void MCC_EndLocalRegion(FrameAddress*);
extern "C" ArrayRef MCC_NewLocalObjArray(const TypeInfo*, MIndex);
extern "C" void CJ_MCC_MaybeLocalWriteRef(ObjectPtr, ObjectPtr, RefField<false>*);
extern "C" ObjectPtr CJ_MCC_ReadRefField(ObjectPtr, RefField<false>*);

namespace {
void CheckOverlap(bool structure, bool backwards, size_t length = 4, bool same = false, bool generic = false, bool emptyDestination = false)
{
    GcHeapFixture heap;
    constexpr size_t count = 5;
    const size_t stride = (structure ? 3 : 1) * sizeof(uintptr_t);
    alignas(TypeInfo) unsigned char componentStorage[sizeof(TypeInfo)]{};
    alignas(TypeInfo) unsigned char arrayStorage[sizeof(TypeInfo)]{};
    auto* component = reinterpret_cast<TypeInfo*>(componentStorage);
    component->SetType(structure ? TypeKind::TYPE_KIND_STRUCT : TypeKind::TYPE_KIND_CLASS);
    component->SetInstanceSize(stride);
    if (structure) {
        component->SetFlagHasRefField();
        GCTib bitmap{};
        bitmap.tag = SIGN_BIT | 2; // primitive, reference, primitive
        component->SetGCTib(bitmap);
    }
    auto* type = reinterpret_cast<TypeInfo*>(arrayStorage);
    type->SetType(TypeKind::TYPE_KIND_RAWARRAY);
    type->SetComponentTypeInfo(component);
    auto* array = reinterpret_cast<MArray*>(heap.heapStart + 256);
    *reinterpret_cast<uintptr_t*>(array) = reinterpret_cast<uintptr_t>(type);
    array->SetLength(count);
    const MAddress content = reinterpret_cast<MAddress>(array->ConvertToCArray());
    const size_t refOffset = structure ? sizeof(uintptr_t) : 0;
    std::array<BaseObject*, count> original{};
    for (size_t i = 0; i < count; ++i) {
        original[i] = heap.PlaceObject(heap.heapStart + 1024 + i * 32);
        if (structure) {
            *reinterpret_cast<uintptr_t*>(content + i * stride) = 100 + i;
            *reinterpret_cast<uintptr_t*>(content + i * stride + 2 * sizeof(uintptr_t)) = 200 + i;
        }
        HeapSlotAt<>(content + i * stride + refOffset).StoreColoured(StoreGoodPointer(original[i]));
    }
    heap.region0()->SetRegionAllocPtr(heap.heapStart + 2048);
    const size_t srcIndex = backwards ? 0 : 1;
    const size_t dstIndex = same ? srcIndex : backwards ? 1 : 0;
    // Diagnostic preconditions must not hide the result assertion below.
    std::fprintf(stderr, "ARRAYCOPY_PRECONDITION heap=%d length=%zu distinct=%d\n",
                 Heap::IsHeapAddress(array), static_cast<size_t>(array->GetLength()), original[0] != original[1]);
    auto copy = generic ? CJ_MCC_ArrayCopyGeneric : structure ? CJ_MCC_ArrayCopyStruct : CJ_MCC_ArrayCopyRef;
    copy(array, content + dstIndex * stride, emptyDestination ? 0 : (count - 1) * stride,
         array, content + srcIndex * stride, length * stride);
    bool referencesMatch = true;
    bool primitivesMatch = true;
    for (size_t i = 0; i < count; ++i) {
        const size_t copied = emptyDestination ? 0 : length;
        const size_t expected = i >= dstIndex && i < dstIndex + copied ? srcIndex + i - dstIndex : i;
        const MAddress destination = content + i * stride;
        BaseObject* actual = HeapAccess<>::oop_load(&(HeapSlotAt<>(destination + refOffset)));
        referencesMatch &= actual == original[expected];
        if (structure) {
            primitivesMatch &= *reinterpret_cast<uintptr_t*>(destination) == 100 + expected;
            primitivesMatch &= *reinterpret_cast<uintptr_t*>(destination + 2 * sizeof(uintptr_t)) == 200 + expected;
        }
    }
    std::fprintf(stderr, "ARRAYCOPY_TARGET_EXECUTED struct=%d backwards=%d refs=%d primitives=%d\n",
                 structure, backwards, referencesMatch, primitivesMatch);
    GC_EXPECT_TRUE(referencesMatch);
    GC_EXPECT_TRUE(primitivesMatch);
}
}
GC_TEST(ArrayCopyOverlap, RefBackward) { CheckOverlap(false, true); }
GC_TEST(ArrayCopyOverlap, RefForward) { CheckOverlap(false, false); }
GC_TEST(ArrayCopyOverlap, StructBackward) { CheckOverlap(true, true); }
GC_TEST(ArrayCopyOverlap, StructForward) { CheckOverlap(true, false); }
GC_TEST(ArrayCopyOverlap, RefSame) { CheckOverlap(false, true, 4, true); }
GC_TEST(ArrayCopyOverlap, StructSame) { CheckOverlap(true, true, 4, true); }
GC_TEST(ArrayCopyOverlap, RefEmpty) { CheckOverlap(false, true, 0); }
GC_TEST(ArrayCopyOverlap, StructEmpty) { CheckOverlap(true, true, 0); }
GC_TEST(ArrayCopyOverlap, RefDisjoint) { CheckOverlap(false, true, 1); }
GC_TEST(ArrayCopyOverlap, StructDisjoint) { CheckOverlap(true, true, 1); }

GC_TEST(ArrayCopyOverlap, GenericRefEmpty) { CheckOverlap(false, true, 0, false, true); }
GC_TEST(ArrayCopyOverlap, GenericStructEmpty) { CheckOverlap(true, true, 0, false, true); }
GC_TEST(ArrayCopyOverlap, GenericRefBackward) { CheckOverlap(false, true, 4, false, true); }
GC_TEST(ArrayCopyOverlap, GenericStructBackward) { CheckOverlap(true, true, 4, false, true); }
GC_TEST(ArrayCopyOverlap, RefBothEmpty) { CheckOverlap(false, true, 0, false, false, true); }
GC_TEST(ArrayCopyOverlap, StructBothEmpty) { CheckOverlap(true, true, 0, false, false, true); }

GC_TEST(ArrayCopyOverlap, RefEmptyDestination) { CheckOverlap(false, true, 4, false, false, true); }
GC_TEST(ArrayCopyOverlap, GenericRefEmptyDestination) { CheckOverlap(false, true, 4, false, true, true); }

namespace {
void CheckHeaderlessCopy(size_t length)
{
    GcHeapFixture heap;
    std::array<unsigned char, 8> bytes = {1, 2, 3, 4, 5, 6, 7, 8};
    auto expected = bytes;
    std::memmove(expected.data() + 1, expected.data(), length);
    CJ_MCC_ArrayCopyStruct(nullptr, reinterpret_cast<MAddress>(bytes.data() + 1), bytes.size() - 1,
                          nullptr, reinterpret_cast<MAddress>(bytes.data()), length);
    const bool matches = bytes == expected;
    std::fprintf(stderr, "ARRAYCOPY_HEADERLESS_TARGET length=%zu matches=%d\n", length, matches);
    GC_EXPECT_TRUE(matches);
}
}
GC_TEST(ArrayCopyOverlap, HeaderlessBackward) { CheckHeaderlessCopy(7); }
GC_TEST(ArrayCopyOverlap, HeaderlessEmpty) { CheckHeaderlessCopy(0); }

namespace {
class ArrayCopyMutatorScope {
public:
    ArrayCopyMutatorScope()
        : savedMutator(ThreadLocal::GetMutator()), savedBuffer(ThreadLocal::GetThreadLocalData()->buffer)
    {
        ThreadLocal::GetThreadLocalData()->buffer = &alloc;
        ThreadLocal::SetMutator(&mutator);
        mutator.LeaveSaferegion();
    }
    ~ArrayCopyMutatorScope()
    {
        ThreadLocal::SetMutator(savedMutator);
        ThreadLocal::GetThreadLocalData()->buffer = savedBuffer;
        alloc.ClearRegion();
    }
private:
    AllocBuffer alloc;
    Mutator mutator;
    Mutator* savedMutator;
    AllocBuffer* savedBuffer;
};

void CheckBarriers(bool structure, bool checkStore)
{
    GcHeapFixture heap;
    heap.region0()->reset(PageAge::old);
    ArrayCopyMutatorScope scope;
    alignas(TypeInfo) unsigned char componentStorage[sizeof(TypeInfo)]{};
    alignas(TypeInfo) unsigned char arrayStorage[sizeof(TypeInfo)]{};
    auto* component = reinterpret_cast<TypeInfo*>(componentStorage);
    component->SetType(structure ? TypeKind::TYPE_KIND_STRUCT : TypeKind::TYPE_KIND_CLASS);
    component->SetInstanceSize(sizeof(zpointer));
    GCTib bitmap{};
    bitmap.tag = SIGN_BIT | 1;
    component->SetGCTib(bitmap);
    component->SetFlagHasRefField();
    auto* type = reinterpret_cast<TypeInfo*>(arrayStorage);
    type->SetType(TypeKind::TYPE_KIND_RAWARRAY);
    type->SetComponentTypeInfo(component);
    auto* array = reinterpret_cast<MArray*>(heap.heapStart + 256);
    *reinterpret_cast<uintptr_t*>(array) = reinterpret_cast<uintptr_t>(type);
    array->SetLength(2);
    const MAddress content = reinterpret_cast<MAddress>(array->ConvertToCArray());
    auto& source = HeapSlotAt<>(content);
    auto& destination = HeapSlotAt<>(content + sizeof(zpointer));
    const uintptr_t stale = static_cast<uintptr_t>(::g_cjLoadBadMask) & ZPointerRemappedMask;
    const zpointer previousSource = ColouredPointer(heap.obj1, stale & (~stale + 1));
    const zpointer previousDestination = to_zpointer(raw(StoreGoodPointer(heap.obj0)) ^ ZPointerMarkedOldMask);
    source.StoreColoured(previousSource);
    destination.StoreColoured(previousDestination);
    auto copy = structure ? CJ_MCC_ArrayCopyStruct : CJ_MCC_ArrayCopyRef;
    copy(array, content + sizeof(zpointer), sizeof(zpointer), array, content, sizeof(zpointer));
    // Observe product results directly: do not run another load barrier that
    // could heal the source on behalf of the arraycopy under test.
    const bool sourceHealed = raw(source.GetFieldValue()) != raw(previousSource) &&
        ZPointer::is_load_good(source.GetFieldValue());
    const bool storedGood = raw(destination.GetFieldValue()) == raw(StoreGoodPointer(heap.obj1));
    auto* buffer = ThreadLocal::GetGCData().storeBarrierBuffer;
    const bool previousRecorded = buffer != nullptr && buffer->Pending() == 1 &&
        buffer->buffer[buffer->Current()].p == reinterpret_cast<volatile zpointer*>(&destination) &&
        raw(buffer->buffer[buffer->Current()].prev) == raw(previousDestination);
    std::fprintf(stderr, "ARRAYCOPY_BARRIER_TARGET_EXECUTED struct=%d store=%d healed=%d recorded=%d good=%d\n",
                 structure, checkStore, sourceHealed, previousRecorded, storedGood);
    if (checkStore) {
        GC_EXPECT_TRUE(previousRecorded);
    } else {
        GC_EXPECT_TRUE(sourceHealed);
    }
    GC_EXPECT_TRUE(storedGood);
}
}
GC_TEST(ArrayCopyBarrier, RefStorePreservesPrevious) { CheckBarriers(false, true); }
GC_TEST(ArrayCopyBarrier, RefLoadHealsSource) { CheckBarriers(false, false); }
GC_TEST(ArrayCopyBarrier, StructStorePreservesPrevious) { CheckBarriers(true, true); }
GC_TEST(ArrayCopyBarrier, StructLoadHealsSource) { CheckBarriers(true, false); }

namespace {
// Struct-array bulk copy (zBarrierSet.inline.hpp:494-517): every reference word
// of every element takes the store barrier, the load barrier and store-good
// publication; primitive words are copied exactly; direction follows overlap.
struct StructArrayLayout {
    alignas(TypeInfo) unsigned char componentStorage[sizeof(TypeInfo)]{};
    alignas(TypeInfo) unsigned char arrayStorage[sizeof(TypeInfo)]{};
    MArray* array = nullptr;
    MAddress content = 0;
    StructArrayLayout(GcHeapFixture& heap, size_t elementSize, uint64_t refWords, size_t length)
    {
        auto* component = reinterpret_cast<TypeInfo*>(componentStorage);
        component->SetType(TypeKind::TYPE_KIND_STRUCT);
        component->SetInstanceSize(elementSize);
        GCTib bitmap{};
        bitmap.tag = SIGN_BIT | refWords;
        component->SetGCTib(bitmap);
        if (refWords != 0) { component->SetFlagHasRefField(); }
        auto* type = reinterpret_cast<TypeInfo*>(arrayStorage);
        type->SetType(TypeKind::TYPE_KIND_RAWARRAY);
        type->SetComponentTypeInfo(component);
        array = reinterpret_cast<MArray*>(heap.heapStart + 256);
        *reinterpret_cast<uintptr_t*>(array) = reinterpret_cast<uintptr_t>(type);
        array->SetLength(length);
        content = reinterpret_cast<MAddress>(array->ConvertToCArray());
    }
};

bool BufferRecords(StoreBarrierBuffer* buffer, volatile zpointer* slot, zpointer previous)
{
    if (buffer == nullptr) { return false; }
    for (size_t i = buffer->Current(); i < kStoreBarrierBufferLength; ++i) {
        if (buffer->buffer[i].p == slot && raw(buffer->buffer[i].prev) == raw(previous)) { return true; }
    }
    return false;
}
}

// String-like element: reference word at 0, two primitive words after it.
GC_TEST(ArrayCopyStructBulk, RefAndPrimitiveElementsKeepEveryBarrier)
{
    GcHeapFixture heap;
    heap.region0()->reset(PageAge::old);
    ArrayCopyMutatorScope scope;
    constexpr size_t stride = 3 * sizeof(zpointer);
    constexpr size_t count = 2;
    StructArrayLayout layout(heap, stride, 1, 2 * count);
    const uintptr_t stale = static_cast<uintptr_t>(::g_cjLoadBadMask) & ZPointerRemappedMask;
    BaseObject* const targets[count] = {heap.obj1, heap.obj0};
    zpointer previousDestination[count];
    for (size_t i = 0; i < count; ++i) {
        const MAddress src = layout.content + i * stride;
        const MAddress dst = layout.content + (count + i) * stride;
        HeapSlotAt<>(src).StoreColoured(ColouredPointer(targets[i], stale & (~stale + 1)));
        reinterpret_cast<uint64_t*>(src)[1] = 0x1111000000000000ULL + i;
        reinterpret_cast<uint64_t*>(src)[2] = 0x2222000000000000ULL + i;
        previousDestination[i] = to_zpointer(raw(StoreGoodPointer(targets[count - 1 - i])) ^ ZPointerMarkedOldMask);
        HeapSlotAt<>(dst).StoreColoured(previousDestination[i]);
        reinterpret_cast<uint64_t*>(dst)[1] = 0;
        reinterpret_cast<uint64_t*>(dst)[2] = 0;
    }
    CJ_MCC_ArrayCopyStruct(layout.array, layout.content + count * stride, count * stride,
                           layout.array, layout.content, count * stride);
    auto* buffer = ThreadLocal::GetGCData().storeBarrierBuffer;
    size_t good = 0, healed = 0, recorded = 0, primitives = 0;
    for (size_t i = 0; i < count; ++i) {
        const MAddress src = layout.content + i * stride;
        const MAddress dst = layout.content + (count + i) * stride;
        good += raw(HeapSlotAt<>(dst).GetFieldValue()) == raw(StoreGoodPointer(targets[i]));
        healed += ZPointer::is_load_good(HeapSlotAt<>(src).GetFieldValue());
        recorded += BufferRecords(buffer, reinterpret_cast<volatile zpointer*>(dst), previousDestination[i]);
        primitives += reinterpret_cast<uint64_t*>(dst)[1] == 0x1111000000000000ULL + i &&
            reinterpret_cast<uint64_t*>(dst)[2] == 0x2222000000000000ULL + i;
    }
    std::fprintf(stderr, "ARRAYCOPY_STRUCT_BULK good=%zu healed=%zu recorded=%zu primitives=%zu\n",
                 good, healed, recorded, primitives);
    GC_EXPECT_EQ(good, count);
    GC_EXPECT_EQ(healed, count);
    GC_EXPECT_EQ(recorded, count);
    GC_EXPECT_EQ(primitives, count);
}

// String layout, two batches and a scalar tail. In one direction mix a
// store-bad destination into a batch that otherwise qualifies for bulk copy.
static void CheckStringCopy(bool backward, bool bad, bool reserved = false)
{
    GcHeapFixture heap;
    heap.region0()->reset(PageAge::old);
    ArrayCopyMutatorScope scope;
    constexpr size_t count = 9;
    constexpr size_t stride = 2 * sizeof(zpointer);
    StructArrayLayout layout(heap, stride, 1, count + 1);
    auto address = [&](size_t i) { return layout.content + i * stride; };
    auto target = [&](size_t i) { return i % 3 == 0 ? nullptr : i % 3 == 1 ? heap.obj1 : heap.obj0; };
    for (size_t i = 0; i <= count; ++i) {
        const zpointer value = target(i) == nullptr ? zpointer::null : StoreGoodPointer(target(i));
        HeapSlotAt<>(address(i)).StoreColoured(reserved && i == 2 ? to_zpointer(raw(value) | ZPointerReserved0) : value);
        reinterpret_cast<uintptr_t*>(address(i))[1] = 700 + i;
    }
    const size_t src = backward ? 0 : 1;
    const size_t dst = backward ? 1 : 0;
    const size_t marked = 5;
    const auto previous = to_zpointer(raw(StoreGoodPointer(target(marked))) ^ ZPointerMarkedOldMask);
    if (bad) { HeapSlotAt<>(address(marked)).StoreColoured(previous); }
    CJ_MCC_ArrayCopyStruct(layout.array, address(dst), count * stride, layout.array, address(src), count * stride);
    for (size_t i = 0; i < count; ++i) {
        GC_EXPECT_EQ(raw(HeapSlotAt<>(address(dst + i)).GetFieldValue()), raw(StoreGoodPointer(target(src + i))));
        GC_EXPECT_EQ(reinterpret_cast<uintptr_t*>(address(dst + i))[1], 700 + src + i);
    }
    if (bad) {
        GC_EXPECT_TRUE(BufferRecords(ThreadLocal::GetGCData().storeBarrierBuffer,
                                     reinterpret_cast<volatile zpointer*>(address(marked)), previous));
    }
}
GC_TEST(ArrayCopyStructBulk, ClearReservedSourceBits) { CheckStringCopy(false, false, true); }
GC_TEST(ArrayCopyStructBulk, DisjointTwoWordRecordsCheckBothReferenceColumns)
{
    GcHeapFixture heap;
    heap.region0()->reset(PageAge::old);
    ArrayCopyMutatorScope scope;
    constexpr size_t count = 9;
    constexpr size_t stride = 2 * sizeof(zpointer);
    const uintptr_t loadBad = ZPointerLoadBadMask & ZPointerRemappedMask;
    for (size_t column : {0u, 1u}) {
        StructArrayLayout layout(heap, stride, 1u << column, 2 * count);
        auto* words = reinterpret_cast<uintptr_t*>(layout.content);
        auto ref = [&](size_t row) { return reinterpret_cast<zpointer*>(&words[2 * row + column]); };
        auto primitive = [&](size_t row) -> uintptr_t& { return words[2 * row + 1 - column]; };
        const zpointer badDestination = to_zpointer(raw(StoreGoodPointer(heap.obj0)) ^ ZPointerMarkedOldMask);
        for (size_t i = 0; i < count; ++i) {
            *ref(i) = i == 0 ? zpointer::null : StoreGoodPointer(heap.obj1);
            *ref(count + i) = StoreGoodPointer(heap.obj0);
            primitive(i) = 100 + i;
            primitive(count + i) = 0;
        }
        *ref(2) = ColouredPointer(heap.obj1, loadBad & (~loadBad + 1));
        *ref(count + 5) = badDestination;
        CJ_MCC_ArrayCopyStruct(layout.array, layout.content + count * stride, count * stride,
                               layout.array, layout.content, count * stride);
        for (size_t i = 0; i < count; ++i) {
            GC_EXPECT_EQ(*ref(count + i), StoreGoodPointer(i == 0 ? nullptr : heap.obj1));
            GC_EXPECT_EQ(primitive(count + i), 100 + i);
        }
        GC_EXPECT_TRUE(ZPointer::is_load_good(*ref(2)));
        GC_EXPECT_TRUE(BufferRecords(ThreadLocal::GetGCData().storeBarrierBuffer, ref(count + 5), badDestination));
    }
}

// Exercise each reference lane in a four-vector batch, plus a clean batch and a tail.
static void CheckDisjointVectorCopy(size_t stride, size_t column, bool dirtyDestination)
{
    GcHeapFixture heap;
    heap.region0()->reset(PageAge::old);
    ArrayCopyMutatorScope scope;
    constexpr size_t count = 65;
    StructArrayLayout layout(heap, stride * sizeof(uintptr_t), 1u << column, 2 * count);
    auto* words = reinterpret_cast<uintptr_t*>(layout.content);
    auto ref = [&](size_t row) { return reinterpret_cast<zpointer*>(words + row * stride + column); };
    const uintptr_t stale = ZPointerLoadBadMask & ZPointerRemappedMask;
    const zpointer previous = to_zpointer(raw(StoreGoodPointer(heap.obj0)) ^ ZPointerMarkedOldMask);
    const auto copy = stride == 2 ? CJ_MCC_ArrayCopyStruct : CJ_MCC_ArrayCopyRef;
    const size_t bytes = count * stride * sizeof(uintptr_t);
    for (size_t lane = 0; lane < 32 / stride; ++lane) {
        for (size_t i = 0; i < count; ++i) {
            *ref(i) = zpointer::null;
            *ref(count + i) = StoreGoodPointer(heap.obj0);
            if (stride == 2) {
                words[2 * i + 1 - column] = (i << 16) | 0xffffu;
                words[2 * (count + i) + 1 - column] = 0;
            }
        }
        if (dirtyDestination) { *ref(count + lane) = previous; }
        else { *ref(lane) = ColouredPointer(heap.obj1, stale & (~stale + 1)); }
        copy(layout.array, layout.content + bytes, bytes, layout.array, layout.content, bytes);
        if (dirtyDestination) {
            GC_EXPECT_TRUE(BufferRecords(ThreadLocal::GetGCData().storeBarrierBuffer, ref(count + lane), previous));
        } else {
            GC_EXPECT_TRUE(ZPointer::is_load_good(*ref(lane)));
        }
        for (size_t i = 0; i < count; ++i) {
            GC_EXPECT_EQ(*ref(count + i), StoreGoodPointer(i == lane && !dirtyDestination ? heap.obj1 : nullptr));
            if (stride == 2) { GC_EXPECT_EQ(words[2 * (count + i) + 1 - column], (i << 16) | 0xffffu); }
        }
    }
}
GC_TEST(ArrayCopyVector, LoadHealing)
{
    CheckDisjointVectorCopy(2, 0, false);
    CheckDisjointVectorCopy(2, 1, false);
    CheckDisjointVectorCopy(1, 0, false);
}
GC_TEST(ArrayCopyVector, StoreBuffering)
{
    CheckDisjointVectorCopy(2, 0, true);
    CheckDisjointVectorCopy(2, 1, true);
    CheckDisjointVectorCopy(1, 0, true);
}

namespace {
constexpr size_t phaseCopyCount = 65; // Two full AVX-512 batches and one element.

void CheckPhaseCopy(GcHeapFixture& heap, size_t refColumn, size_t src, size_t dst, zpointer stale)
{
    constexpr size_t count = phaseCopyCount;
    constexpr size_t stride = 2 * sizeof(uintptr_t);
    StructArrayLayout layout(heap, stride, 1u << refColumn, 2 * count);
    auto* words = reinterpret_cast<uintptr_t*>(layout.content);
    auto slot = [&](size_t i) { return reinterpret_cast<zpointer*>(words + 2 * i + refColumn); };
    auto payload = [&](size_t i) -> uintptr_t& { return words[2 * i + 1 - refColumn]; };
    for (size_t i = 0; i < 2 * count; ++i) {
        *slot(i) = StoreGoodPointer(heap.obj0);
        payload(i) = UINTPTR_MAX - (i % count);
    }
    // Disjoint ranges begin with a matching batch. Equal stale pointers in
    // the next batch still require barriers. Keep the old destination out
    // of the source for each overlap direction.
    const bool disjoint = dst == count;
    const size_t lane = disjoint ? count - 2 : (dst > src ? count - 1 : 0);
    *slot(src + lane) = stale;
    *slot(dst + lane) = stale;
    if (disjoint) {
        payload(dst + count - 1) = 0;
        // A load-bad source can match the destination after recoloring.
        // Even then the copy must heal the original slot.
        *slot(31) = stale;
        *slot(dst + 31) = StoreGoodPointer(heap.obj1);
    }
    ArrayCopyMutatorScope scope;
    CJ_MCC_ArrayCopyStruct(layout.array, layout.content + dst * stride, count * stride,
                           layout.array, layout.content + src * stride, count * stride);
    GC_EXPECT_TRUE(BufferRecords(ThreadLocal::GetGCData().storeBarrierBuffer, slot(dst + lane), stale));
    if (disjoint) {
        GC_EXPECT_TRUE(ZPointer::is_load_good(*slot(31)));
        GC_EXPECT_TRUE(ZPointer::is_load_good(*slot(lane)));
    }
    for (size_t i = 0; i < count; ++i) {
        const bool second = i == lane || (disjoint && i == 31);
        GC_EXPECT_EQ(*slot(dst + i), StoreGoodPointer(second ? heap.obj1 : heap.obj0));
        GC_EXPECT_EQ(payload(dst + i), UINTPTR_MAX - ((src + i) % count));
    }
}

void CheckSingleBatch(GcHeapFixture& heap, zpointer stale)
{
    constexpr size_t count = 32;
    constexpr size_t stride = 2 * sizeof(zpointer);
    constexpr size_t bytes = count * stride;
    StructArrayLayout layout(heap, stride, 1, 2 * count);
    auto* words = reinterpret_cast<uintptr_t*>(layout.content);
    auto slot = [&](size_t i) { return reinterpret_cast<zpointer*>(words + 2 * i); };
    auto copy = [&] {
        CJ_MCC_ArrayCopyStruct(layout.array, layout.content + bytes, bytes, layout.array, layout.content, bytes);
    };
    ArrayCopyMutatorScope scope;
    for (size_t i = 0; i < count; ++i) {
        *slot(i) = StoreGoodPointer(heap.obj1);
        *slot(count + i) = StoreGoodPointer(heap.obj0);
        words[2 * i + 1] = UINTPTR_MAX - i;
        words[2 * (count + i) + 1] = 0;
    }
    copy();
    // Only the last source color differs. Recoloring would hide a stale
    // load even though every destination word already matches.
    *slot(count - 1) = stale;
    copy();
    GC_EXPECT_TRUE(ZPointer::is_load_good(*slot(count - 1)));

    *slot(count) = stale;
    copy();
    GC_EXPECT_TRUE(BufferRecords(ThreadLocal::GetGCData().storeBarrierBuffer, slot(count), stale));
    words[2 * count + 1] = 0;
    copy();
    for (size_t i = 0; i < count; ++i) {
        GC_EXPECT_EQ(*slot(count + i), StoreGoodPointer(heap.obj1));
        GC_EXPECT_EQ(words[2 * (count + i) + 1], UINTPTR_MAX - i);
    }
}

void CheckPhaseCopies(ZGenerationPhase phase)
{
    GcHeapFixture heap;
    heap.region0()->reset(PageAge::old);
    const zpointer stale = StoreGoodPointer(heap.obj1);
    ZGeneration::young()->set_phase(phase);
    if (phase == ZGenerationPhase::Mark) {
        ZGlobalsPointers::flip_young_mark_start();
    } else {
        ZGlobalsPointers::flip_young_relocate_start();
    }
    GC_EXPECT_TRUE(ZPointer::is_store_bad(stale));
    GC_EXPECT_EQ(ZPointer::is_load_bad(stale), phase == ZGenerationPhase::Relocate);
    CheckSingleBatch(heap, stale);
    constexpr size_t count = phaseCopyCount;
    for (size_t column : {0u, 1u}) {
        CheckPhaseCopy(heap, column, 0, count, stale);
        CheckPhaseCopy(heap, column, 0, 1, stale);
        CheckPhaseCopy(heap, column, 1, 0, stale);
    }

    // Primitive payloads may contain arbitrary color bits.
    StructArrayLayout layout(heap, sizeof(uintptr_t), 0, 2 * count);
    layout.array->GetComponentTypeInfo()->SetType(TypeKind::TYPE_KIND_INT64);
    auto* words = reinterpret_cast<uintptr_t*>(layout.content);
    for (size_t dst : {size_t{1}, count}) {
        for (size_t i = 0; i < 2 * count; ++i) { words[i] = UINTPTR_MAX - i; }
        const size_t bytes = count * sizeof(uintptr_t);
        CJ_MCC_ArrayCopyGeneric(layout.array, reinterpret_cast<MAddress>(words + dst), bytes,
                                layout.array, layout.content, bytes);
        for (size_t i = 0; i < count; ++i) { GC_EXPECT_EQ(words[dst + i], UINTPTR_MAX - i); }
    }
}
} // namespace

GC_OTHER_VM_TEST(ArrayCopyPhase, Mark) { CheckPhaseCopies(ZGenerationPhase::Mark); }
GC_OTHER_VM_TEST(ArrayCopyPhase, Relocate) { CheckPhaseCopies(ZGenerationPhase::Relocate); }

GC_TEST(ArrayCopyStructBulk, ZeroGCTibCopiesRefFreePayload)
{
    GcHeapFixture heap;
    ArrayCopyMutatorScope scope;
    constexpr size_t stride = 2 * sizeof(uintptr_t);
    StructArrayLayout layout(heap, stride, 0, 2);
    GCTib absent{};
    absent.tag = 0;
    layout.array->GetComponentTypeInfo()->SetGCTib(absent);
    auto* words = reinterpret_cast<uintptr_t*>(layout.content);
    words[0] = 17;
    words[1] = 29;
    CJ_MCC_ArrayCopyStruct(layout.array, layout.content + stride, stride, layout.array, layout.content, stride);
    GC_EXPECT_EQ(words[2], uintptr_t(17));
    GC_EXPECT_EQ(words[3], uintptr_t(29));
}

GC_TEST(ArrayCopyStructBulk, StringOverlapsForward) { CheckStringCopy(false, false); }
GC_TEST(ArrayCopyStructBulk, StringOverlapsBackward) { CheckStringCopy(true, false); }
GC_TEST(ArrayCopyStructBulk, StringMixedDestinationColors) { CheckStringCopy(false, true); }

GC_TEST(ArrayCopyStructBulk, MultipleReferenceColumnsAndPrimitiveGaps)
{
    GcHeapFixture heap;
    heap.region0()->reset(PageAge::old);
    ArrayCopyMutatorScope scope;
    constexpr size_t words = 5;
    constexpr size_t stride = words * sizeof(zpointer);
    constexpr size_t count = 9;
    // Primitive words surround and separate two independent references.
    StructArrayLayout layout(heap, stride, (1 << 1) | (1 << 3), count + 1);
    auto word = [&](size_t row, size_t col) { return layout.content + row * stride + col * sizeof(zpointer); };
    auto target = [&](size_t row, size_t col) { return (row + col) % 3 ? heap.obj1 : heap.obj0; };
    for (bool reverse : {false, true}) {
        for (size_t row = 0; row <= count; ++row) {
            for (size_t col = 0; col < words; ++col) {
                if (col == 1 || col == 3) { HeapSlotAt<>(word(row, col)).StoreColoured(StoreGoodPointer(target(row, col))); }
                else { *reinterpret_cast<uintptr_t*>(word(row, col)) = row * words + col; }
            }
        }
        const size_t src = reverse ? 0 : 1;
        const size_t dst = reverse ? 1 : 0;
        const size_t dirty = reverse ? count : 0; // destination-only row
        const zpointer previous = to_zpointer(raw(StoreGoodPointer(heap.obj0)) ^ ZPointerMarkedOldMask);
        HeapSlotAt<>(word(dirty, 3)).StoreColoured(previous);
        CJ_MCC_ArrayCopyStruct(layout.array, word(dst, 0), count * stride, layout.array, word(src, 0), count * stride);
        for (size_t row = 0; row < count; ++row) {
            for (size_t col = 0; col < words; ++col) {
                if (col == 1 || col == 3) {
                    GC_EXPECT_EQ(raw(HeapSlotAt<>(word(dst + row, col)).GetFieldValue()), raw(StoreGoodPointer(target(src + row, col))));
                } else {
                    GC_EXPECT_EQ(*reinterpret_cast<uintptr_t*>(word(dst + row, col)), (src + row) * words + col);
                }
            }
        }
        GC_EXPECT_TRUE(BufferRecords(ThreadLocal::GetGCData().storeBarrierBuffer,
                                     reinterpret_cast<volatile zpointer*>(word(dirty, 3)), previous));
    }
}

// Reference-free 12-byte element: disjoint and both overlap directions.
GC_TEST(ArrayCopyStructBulk, RefFreeOddStrideHonoursOverlap)
{
    GcHeapFixture heap;
    ArrayCopyMutatorScope scope;
    constexpr size_t stride = 12;
    constexpr size_t length = 6;
    StructArrayLayout layout(heap, stride, 0, length);
    auto* bytes = reinterpret_cast<unsigned char*>(layout.content);
    auto reset = [&] { for (size_t i = 0; i < stride * length; ++i) { bytes[i] = static_cast<unsigned char>(i + 1); } };
    auto element = [&](size_t index, size_t original) {
        for (size_t b = 0; b < stride; ++b) {
            if (bytes[index * stride + b] != static_cast<unsigned char>(original * stride + b + 1)) { return false; }
        }
        return true;
    };
    size_t failures = 0;
    reset();
    CJ_MCC_ArrayCopyStruct(layout.array, layout.content + stride, 4 * stride, layout.array, layout.content, 4 * stride);
    for (size_t i = 0; i < 4; ++i) { failures += !element(i + 1, i); }
    failures += !element(0, 0) + !element(5, 5);
    reset();
    CJ_MCC_ArrayCopyStruct(layout.array, layout.content, 4 * stride, layout.array, layout.content + 2 * stride, 4 * stride);
    for (size_t i = 0; i < 4; ++i) { failures += !element(i, i + 2); }
    reset();
    CJ_MCC_ArrayCopyStruct(layout.array, layout.content + 4 * stride, 2 * stride, layout.array, layout.content, 2 * stride);
    for (size_t i = 0; i < 2; ++i) { failures += !element(i + 4, i) + !element(i, i); }
    std::fprintf(stderr, "ARRAYCOPY_STRUCT_REFFREE failures=%zu\n", failures);
    GC_EXPECT_EQ(failures, size_t(0));
}

// Header-only template arm: the product template itself supplies the slot bits.
GC_TEST(AccessBarrier976, ClearOnePublishesColorNull)
{
    GcHeapFixture fx;
    auto& field = HeapSlotAt<>(reinterpret_cast<MAddress>(fx.obj0) + TYPEINFO_PTR_SIZE);
    field.StoreColoured(StoreGoodPointer(fx.obj1));
    ZBarrierSet::AccessBarrier<IN_HEAP | ON_STRONG_OOP_REF>::oop_clear_one(
        reinterpret_cast<volatile zpointer*>(&field));
    std::fprintf(stderr, "ACCESS976_CLEAR_ASSERT actual=%zx color_null=%zx store_good_null=%zx\n",
        raw(field.GetFieldValue()), raw(color_null()), raw(ZAddress::store_good(zaddress::null)));
    GC_EXPECT_EQ(field.GetFieldValue(), color_null());
    GC_EXPECT_TRUE(color_null() != ZAddress::store_good(zaddress::null));
}

namespace {
enum class BulkAccess976 { Slots, RefArray, Value, ValueArray };
template<bool rawAccess>
void CheckBulkBits976(BulkAccess976 kind)
{
    GcHeapFixture heap;
    alignas(TypeInfo) unsigned char componentStorage[sizeof(TypeInfo)]{};
    alignas(TypeInfo) unsigned char arrayStorage[sizeof(TypeInfo)]{};
    auto* component = reinterpret_cast<TypeInfo*>(componentStorage);
    component->SetType(TypeKind::TYPE_KIND_STRUCT);
    component->SetInstanceSize(sizeof(zpointer));
    GCTib bitmap{};
    bitmap.tag = SIGN_BIT | 1;
    component->SetGCTib(bitmap);
    component->SetFlagHasRefField();
    auto* type = reinterpret_cast<TypeInfo*>(arrayStorage);
    type->SetType(TypeKind::TYPE_KIND_RAWARRAY);
    type->SetComponentTypeInfo(component);
    auto* array = reinterpret_cast<MArray*>(heap.heapStart + 256);
    *reinterpret_cast<uintptr_t*>(array) = reinterpret_cast<uintptr_t>(type);
    array->SetLength(2);
    auto* source = reinterpret_cast<zpointer*>(array->ConvertToCArray());
    auto* destination = source + 1;
    *source = color_null();
    *destination = StoreGoodPointer(heap.obj0);
    using Api = Access<IN_HEAP | (rawAccess ? AS_RAW : DECORATORS_NONE)>;
    switch (kind) {
        case BulkAccess976::Slots:
            Api::oop_arraycopy(source, destination, 1);
            break;
        case BulkAccess976::RefArray:
            Api::oop_arraycopy(array, reinterpret_cast<std::byte*>(source), array, reinterpret_cast<std::byte*>(destination), 1);
            break;
        case BulkAccess976::Value:
            Api::value_copy(ValuePayload(reinterpret_cast<std::byte*>(source), sizeof(zpointer), std::vector<size_t>{0}, ValuePayload::Kind::Heap),
                            ValuePayload(reinterpret_cast<std::byte*>(destination), sizeof(zpointer), ValuePayload::Kind::Heap));
            break;
        case BulkAccess976::ValueArray:
            Api::value_arraycopy(array, reinterpret_cast<std::byte*>(source), reinterpret_cast<std::byte*>(destination), 1);
            break;
    }
    const zpointer expected = rawAccess ? color_null() : ZAddress::store_good(zaddress::null);
    std::fprintf(stderr, "ACCESS976_BULK_ASSERT raw=%d api=%d actual=%zx expected=%zx\n",
                 rawAccess, static_cast<int>(kind), raw(*destination), raw(expected));
    GC_EXPECT_EQ(raw(*destination), raw(expected));
    GC_EXPECT_TRUE(color_null() != ZAddress::store_good(zaddress::null));
}
}
GC_TEST(AccessBarrier976, RawArrayCopyPreservesBits) { CheckBulkBits976<true>(BulkAccess976::Slots); }
GC_TEST(AccessBarrier976, RawRefArrayCopyPreservesBits) { CheckBulkBits976<true>(BulkAccess976::RefArray); }
GC_TEST(AccessBarrier976, RawValueCopyPreservesBits) { CheckBulkBits976<true>(BulkAccess976::Value); }
GC_TEST(AccessBarrier976, RawValueArrayCopyPreservesBits) { CheckBulkBits976<true>(BulkAccess976::ValueArray); }
GC_TEST(AccessBarrier976, NormalArrayCopyColorsControl) { CheckBulkBits976<false>(BulkAccess976::Slots); }
GC_TEST(AccessBarrier976, NormalRefArrayCopyColorsControl) { CheckBulkBits976<false>(BulkAccess976::RefArray); }
GC_TEST(AccessBarrier976, NormalValueCopyColorsControl) { CheckBulkBits976<false>(BulkAccess976::Value); }
GC_TEST(AccessBarrier976, NormalValueArrayCopyColorsControl) { CheckBulkBits976<false>(BulkAccess976::ValueArray); }
GC_TEST(AccessBarrier976, RawScalarPreservesZeroControl)
{
    GcHeapFixture heap;
    zpointer source = to_zpointer(0);
    zpointer destination = color_null();
    RawAccess<>::oop_store(&destination, RawAccess<>::oop_load(&source));
    std::fprintf(stderr, "ACCESS976_SCALAR_ASSERT actual=%zx expected=0\n", raw(destination));
    GC_EXPECT_EQ(raw(destination), uintptr_t(0));
}
GC_TEST(AccessBarrier976, RawArrayCopyOverlapAndEmpty)
{
    for (bool backwards : {false, true}) {
        zpointer slots[] = {to_zpointer(1), to_zpointer(2), to_zpointer(3), to_zpointer(4)};
        RawAccess<>::oop_arraycopy(slots + !backwards, slots + backwards, 3);
        for (size_t i = 0; i < 3; ++i) {
            GC_EXPECT_EQ(raw(slots[i + backwards]), i + 1 + !backwards);
        }
        const auto before = slots[0];
        RawAccess<>::oop_arraycopy(slots, slots + 1, 0);
        RawAccess<>::oop_arraycopy(slots, slots, 4);
        GC_EXPECT_EQ(slots[0], before);
    }
}
GC_TEST(AccessBarrier976, RawValueCopyAlignedSegmentsAndTail)
{
    alignas(8) unsigned char source[32];
    alignas(8) unsigned char destination[32];
    for (size_t offset : {0, 4, 2, 1}) {
        for (size_t i = 0; i < sizeof(source); ++i) { source[i] = i + 1; destination[i] = 0; }
        RawAccess<>::value_copy(ValuePayload(reinterpret_cast<std::byte*>(source + offset), 15, ValuePayload::Kind::Uncolored),
                               ValuePayload(reinterpret_cast<std::byte*>(destination + offset), 15, ValuePayload::Kind::Uncolored));
        GC_EXPECT_EQ(std::memcmp(source + offset, destination + offset, 15), 0);
        GC_EXPECT_EQ(destination[offset + 15], 0);
    }
}

namespace {
// Exercise the compiler ABI; read the payload produced by the product SO.
// These assertions establish copy wiring, not a concurrency/atomicity proof.
void CheckPrimitivePayload976(bool references, bool trailer)
{
    GcHeapFixture heap;
    alignas(8) unsigned char source[32]{};
    const MAddress destination = heap.heapStart + 2048;
    constexpr size_t size = 31; // long/int/short segments and a byte tail
    std::memset(reinterpret_cast<void*>(destination), 0, 32);
    for (size_t i = 0; i < size; ++i) { source[i] = static_cast<unsigned char>(i + 1); }
    GCTib bitmap{};
    bitmap.tag = SIGN_BIT | (references ? 2 : 0); // primitive, reference, primitive
    if (references) {
        *reinterpret_cast<BaseObject**>(source + 8) = heap.obj0;
        HeapSlotAt<>(destination + 8).StoreColoured(StoreGoodPointer(nullptr));
    }
    MCC_WriteStructField(heap.obj0, destination, size,
                         reinterpret_cast<MAddress>(source), size, bitmap);
    const size_t begin = references && trailer ? 16 : 0;
    const size_t end = references && !trailer ? 8 : size;
    const bool payloadMatches = std::memcmp(reinterpret_cast<void*>(destination + begin),
                                             source + begin, end - begin) == 0;
    std::fprintf(stderr, "VALUE976_PAYLOAD_TARGET refs=%d begin=%zu end=%zu matches=%d\n",
                 references, begin, end, payloadMatches);
    GC_EXPECT_TRUE(payloadMatches);
    GC_EXPECT_EQ(*reinterpret_cast<unsigned char*>(destination + size), 0);
    if (references) {
        GC_EXPECT_TRUE(HeapAccess<>::oop_load(&(HeapSlotAt<>(destination + 8))) == heap.obj0);
    }
}
}
GC_TEST(AccessBarrier976, PrimitiveValueNoReferences) { CheckPrimitivePayload976(false, false); }
GC_TEST(AccessBarrier976, PrimitiveValueLeadingGap) { CheckPrimitivePayload976(true, false); }
GC_TEST(AccessBarrier976, PrimitiveValueTrailer) { CheckPrimitivePayload976(true, true); }

// ZGC zBarrierSet.inline.hpp:477-479 obtains the oop layout from the source value.
extern "C" void MCC_SetInstanceFieldValue(InstanceFieldInfo*, TypeInfo*, ObjRef, ObjRef);
namespace {
void CheckReflectionSourceLayout(bool aggregate)
{
    GcHeapFixture heap;
    BaseObject* source = heap.PlaceObject(heap.heapStart + 128);
    alignas(TypeInfo) unsigned char sourceTypeStorage[sizeof(TypeInfo)]{};
    auto* sourceType = reinterpret_cast<TypeInfo*>(sourceTypeStorage);
    sourceType->SetType(aggregate ? TypeKind::TYPE_KIND_STRUCT : TypeKind::TYPE_KIND_CLASS);
    sourceType->SetInstanceSize(sizeof(uintptr_t));
    sourceType->SetFlagHasRefField();
    GCTib sourceLayout{};
    sourceLayout.tag = SIGN_BIT | 1; // source: reference
    sourceType->SetGCTib(sourceLayout);
    *reinterpret_cast<uintptr_t*>(source) = reinterpret_cast<uintptr_t>(sourceType);

    GCTib containerLayout{};
    containerLayout.tag = SIGN_BIT | 2; // container: primitive, reference
    heap.typeInfo->SetGCTib(containerLayout);
    heap.typeInfo->SetInstanceSize(2 * sizeof(uintptr_t));
    TypeInfo* fieldTypes[] = {sourceType};
    U32 offsets[] = {sizeof(uintptr_t)};
    heap.typeInfo->SetFieldNum(1);
    heap.typeInfo->SetFieldAddr(fieldTypes);
    heap.typeInfo->SetOffsets(offsets);
    auto& sourceSlot = HeapSlotAt<>(reinterpret_cast<MAddress>(source) + TYPEINFO_PTR_SIZE);
    auto& destination = HeapSlotAt<>(reinterpret_cast<MAddress>(heap.obj0) + TYPEINFO_PTR_SIZE + sizeof(uintptr_t));
    sourceSlot.StoreColoured(StoreGoodPointer(source));
    destination.StoreColoured(StoreGoodPointer(heap.obj0));
    InstanceFieldInfo field{};
    MCC_SetInstanceFieldValue(&field, heap.typeInfo, static_cast<ObjRef>(heap.obj0), static_cast<ObjRef>(source));
    const zpointer actual = destination.GetFieldValue();
    const zpointer expected = StoreGoodPointer(source);
    std::fprintf(stderr, "REFLECTION_LAYOUT_TARGET aggregate=%d actual=%lx expected=%lx\n",
                 aggregate, raw(actual), raw(expected));
    GC_EXPECT_EQ(actual, expected);
}
}
GC_TEST(AccessBarrier976, ReflectionAggregateSourceLayout) { CheckReflectionSourceLayout(true); }
GC_TEST(AccessBarrier976, ReflectionReferenceLayoutControl) { CheckReflectionSourceLayout(false); }

// ZGC zBarrierSet.inline.hpp:494-513 visits oops in ascending map order. The
// layout payload keeps that order both in its inline offsets and after spill.
namespace {
void CheckLayoutPayloadOffsets(size_t references)
{
    GcHeapFixture heap;
    constexpr size_t maxWords = 40;
    const size_t words = 2 * references; // primitive, reference, ...
    GC_EXPECT_TRUE(words <= maxWords);
    BaseObject* layout = heap.PlaceObject(heap.heapStart + 1024);
    GCTib bitmap{};
    bitmap.tag = SIGN_BIT;
    for (size_t i = 0; i < references; ++i) { bitmap.tag |= 1ULL << (2 * i + 1); }
    heap.typeInfo->SetGCTib(bitmap);
    heap.typeInfo->SetInstanceSize(words * sizeof(zpointer));
    const MAddress start = reinterpret_cast<MAddress>(layout) + TYPEINFO_PTR_SIZE;
    const size_t size = words * sizeof(zpointer);
    for (size_t i = 0; i < references; ++i) {
        *reinterpret_cast<uintptr_t*>(start + 2 * i * sizeof(zpointer)) = 0x5a00 + i;
        HeapSlotAt<>(start + (2 * i + 1) * sizeof(zpointer))
            .StoreColoured(StoreGoodPointer(i % 2 == 0 ? heap.obj0 : heap.obj1));
    }
    ValuePayload built(reinterpret_cast<std::byte*>(start), size, layout, reinterpret_cast<std::byte*>(start));
    ValuePayload copied = built;
    ValuePayload source = std::move(copied);
    bool ordered = built.offsets.size() == references && source.offsets.size() == references;
    for (size_t i = 0; ordered && i < references; ++i) {
        ordered = built.offsets[i] == (2 * i + 1) * sizeof(zpointer) && source.offsets[i] == built.offsets[i];
    }
    alignas(8) uintptr_t local[maxWords]{};
    HeapAccess<>::value_copy(source, ValuePayload(reinterpret_cast<std::byte*>(local), size));
    bool copiedValues = true;
    for (size_t i = 0; i < references; ++i) {
        copiedValues = copiedValues && local[2 * i] == 0x5a00 + i &&
            local[2 * i + 1] == reinterpret_cast<uintptr_t>(i % 2 == 0 ? heap.obj0 : heap.obj1);
    }
    std::fprintf(stderr, "VALUE_PAYLOAD_OFFSETS_TARGET refs=%zu inline=%zu ordered=%d copied=%d\n",
                 references, ValuePayload::OffsetList::INLINE_CAPACITY, ordered, copiedValues);
    GC_EXPECT_TRUE(ordered);
    GC_EXPECT_TRUE(copiedValues);
}
}
GC_TEST(ValuePayloadOffsets, InlineLayoutOrder) { CheckLayoutPayloadOffsets(ValuePayload::OffsetList::INLINE_CAPACITY); }
GC_TEST(ValuePayloadOffsets, SpillLayoutOrder) { CheckLayoutPayloadOffsets(ValuePayload::OffsetList::INLINE_CAPACITY + 4); }

// Controlled native fixture: it exercises the product local array/copy/store
// and slot registry. Compiler-generated region boundaries need a separate SDK test.
GC_TEST(LocalRegionArrayCopy, KeepsOuterRootsAcrossInnerEnd)
{
    GcHeapFixture heap;
    ArrayCopyMutatorScope binding;
    Mutator& mutator = *ThreadLocal::GetMutator();
    alignas(TypeInfo) unsigned char componentStorage[sizeof(TypeInfo)]{};
    alignas(TypeInfo) unsigned char arrayStorage[sizeof(TypeInfo)]{};
    auto* component = reinterpret_cast<TypeInfo*>(componentStorage);
    component->SetType(TypeKind::TYPE_KIND_CLASS);
    auto* arrayType = reinterpret_cast<TypeInfo*>(arrayStorage);
    arrayType->SetType(TypeKind::TYPE_KIND_RAWARRAY);
    arrayType->SetComponentTypeInfo(component);
    FrameAddress outerFrame{};
    FrameAddress innerFrame{};
    MCC_StartLocalRegion(&outerFrame);
    auto* outer = MCC_NewLocalObjArray(arrayType, 2);
    MCC_StartLocalRegion(&innerFrame);
    auto* inner = MCC_NewLocalObjArray(arrayType, 1);
    if (outer == nullptr || inner == nullptr) {
        GC_EXPECT_TRUE(outer != nullptr && inner != nullptr);
        MCC_EndLocalRegion(&innerFrame);
        MCC_EndLocalRegion(&outerFrame);
        return;
    }
    auto* outerFields = reinterpret_cast<RefField<false>*>(outer->ConvertToCArray());
    auto* innerField = reinterpret_cast<RefField<false>*>(inner->ConvertToCArray());
    const MAddress innerAddress = reinterpret_cast<MAddress>(inner);
    CJ_MCC_MaybeLocalWriteRef(heap.obj0, inner, innerField);
    CJ_MCC_ArrayCopyRef(outer, reinterpret_cast<MAddress>(outerFields), sizeof(RootSlot),
                        inner, reinterpret_cast<MAddress>(innerField), sizeof(RootSlot));
    CJ_MCC_MaybeLocalWriteRef(outer, outer, outerFields + 1);
    MCC_EndLocalRegion(&innerFrame);

    size_t count = 0;
    bool updatedOuterSlot = false;
    mutator.VisitLocalRegionRoots([&](RootSlot& slot) {
        ++count;
        if (&slot == &RootSlotAt(static_cast<void*>(outerFields))) {
            updatedOuterSlot = true;
            GC_EXPECT_EQ(raw(slot.LoadPlain()), reinterpret_cast<MAddress>(heap.obj0));
            StorePlain(slot, from_object(heap.obj1));
        }
    });
    std::fprintf(stderr, "LOCAL_ARRAYCOPY_TARGET visited=%zu updated=%d\n", count, updatedOuterSlot);
    GC_EXPECT_EQ(count, 1u);
    GC_EXPECT_TRUE(updatedOuterSlot);
    GC_EXPECT_FALSE(mutator.IsLocalRegionAddress(innerAddress));
    GC_EXPECT_TRUE(CJ_MCC_ReadRefField(outer, outerFields) == heap.obj1);
    GC_EXPECT_TRUE(CJ_MCC_ReadRefField(outer, outerFields + 1) == outer);
    const MAddress outerAddress = reinterpret_cast<MAddress>(outer);
    MCC_EndLocalRegion(&outerFrame);
    GC_EXPECT_FALSE(mutator.IsLocalRegionAddress(outerAddress));
}

#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
GC_TEST(ArrayCopyVector, MatchingPrefixStillChecksEveryReference)
{
    if (!__builtin_cpu_supports("avx512f")) { return; }
    GcHeapFixture heap;
    constexpr size_t batch = ZArrayCopy::WideBatchBytes / sizeof(uintptr_t);
    constexpr size_t words = 3 * batch;
    alignas(64) uintptr_t src[words];
    alignas(64) uintptr_t dst[words];
    const uintptr_t good = raw(StoreGoodPointer(heap.obj1));
    for (size_t i = 0; i < words; i += 2) {
        src[i] = dst[i] = good;
        src[i + 1] = dst[i + 1] = UINTPTR_MAX - i;
    }
    auto run = [&] {
        return ZArrayCopy::Avx512<2, 0>(reinterpret_cast<std::byte*>(dst),
                                        reinterpret_cast<std::byte*>(src), words);
    };
    for (size_t i = batch; i < words; i += 2) {
        // Recoloring alone would make this bad source appear to match.
        src[i] |= ZPointerLoadBadMask;
        GC_EXPECT_EQ(run(), words - i / batch * batch);
        src[i] = good;
        dst[i] |= ZPointerStoreBadMask;
        GC_EXPECT_EQ(run(), words - i / batch * batch);
        GC_EXPECT_EQ(dst[i], good | ZPointerStoreBadMask);
        dst[i] = good;
    }
    dst[words - 1] = 0;
    GC_EXPECT_EQ(run(), 0u);
    GC_EXPECT_EQ(std::memcmp(dst, src, sizeof(src)), 0);
}

GC_TEST(ArrayCopyVector, WordAlignedSecondReferenceLane)
{
    GcHeapFixture heap;
    // Both kernels run the four-vector loop and the single-vector tail.
    constexpr size_t words = 40;
    alignas(64) uintptr_t source[words + 2]{};
    alignas(64) uintptr_t destination[words + 2]{};
    auto* src = source + 1;
    auto* dst = destination + 1;
    auto check = [&](auto copy, size_t lanes) {
        for (size_t i = 0; i < words; i += 2) {
            src[i] = UINTPTR_MAX - i;
            src[i + 1] = raw(StoreGoodPointer(heap.obj1));
            dst[i] = UINTPTR_MAX;
            dst[i + 1] = raw(StoreGoodPointer(heap.obj0));
        }
        auto run = [&] {
            return copy(reinterpret_cast<std::byte*>(dst), reinterpret_cast<std::byte*>(src), words);
        };
        GC_EXPECT_EQ(run(), 0u);
        GC_EXPECT_EQ(std::memcmp(dst, src, words * sizeof(uintptr_t)), 0);
        src[1] |= ZPointerLoadBadMask;
        dst[1] = raw(StoreGoodPointer(heap.obj0));
        GC_EXPECT_EQ(run(), words);
        GC_EXPECT_EQ(dst[1], raw(StoreGoodPointer(heap.obj0)));
        src[1] = raw(StoreGoodPointer(heap.obj1));
        dst[words - 1] |= ZPointerStoreBadMask;
        const uintptr_t previous = dst[words - 1];
        GC_EXPECT_EQ(run(), lanes);
        GC_EXPECT_EQ(dst[words - 1], previous);
        GC_EXPECT_EQ(destination[0], 0u);
        GC_EXPECT_EQ(destination[words + 1], 0u);
    };
    if (__builtin_cpu_supports("avx2")) { check(ZArrayCopy::Avx2<2, 1>, 4); }
    if (__builtin_cpu_supports("avx512f")) { check(ZArrayCopy::Avx512<2, 1>, 8); }
}

GC_TEST(ArrayCopyVector, ShortCleanVectorUsesCapturedLanes)
{
    if (!__builtin_cpu_supports("avx2") && !__builtin_cpu_supports("avx512f")) { return; }
    GcHeapFixture heap;
    constexpr size_t words = 8;
    alignas(64) uintptr_t source[words];
    alignas(64) uintptr_t destination[words]{};
    for (size_t i = 0; i < words; i += 2) {
        source[i] = raw(StoreGoodPointer(heap.obj1));
        source[i + 1] = UINTPTR_MAX - i;
        destination[i] = raw(StoreGoodPointer(heap.obj0));
    }
    static unsigned scalarCalls;
    scalarCalls = 0;
    ZArrayCopy::Disjoint<2, 0>(reinterpret_cast<std::byte*>(destination), reinterpret_cast<std::byte*>(source),
        words, [](volatile zpointer* to, volatile zpointer* from) {
            ++scalarCalls;
            *to = *from;
        });
    GC_EXPECT_EQ(std::memcmp(destination, source, sizeof(source)), 0);
    GC_EXPECT_EQ(scalarCalls, 0u);
}

GC_TEST(ArrayCopyVector, BackwardDirtyGroupRecovery)
{
    const bool wide = __builtin_cpu_supports("avx512f");
    const bool avx2 = __builtin_cpu_supports("avx2");
    if (!wide && !avx2) { return; }
    constexpr size_t words = 64;
    constexpr size_t shift = 2; // 1-pair backward overlap (dst = buf + 2, src = buf + 0)
    alignas(64) uintptr_t buf[words + shift + 2]{};
    auto checkPair = [&](size_t refCol, auto copyFn, size_t expectedScalarCalls) {
        const uintptr_t loadGoodStoreBad = (uintptr_t{1} << ZPointerFixedAddressShift) | ZPointerLoadGoodMask |
            (ZPointerStoreBadMask & ZPointerRememberedMask);
        const uintptr_t storeGood = (uintptr_t{1} << ZPointerFixedAddressShift) | ZPointerStoreGoodMask;
        for (size_t i = 0; i < words + shift; i += 2) {
            buf[i + refCol] = loadGoodStoreBad;
            buf[i + 1 - refCol] = 0x10000ULL + i;
        }
        // Make destination clean except for one store-bad slot inside a vector group.
        for (size_t i = 0; i < words; i += 2) {
            buf[shift + i + refCol] = (i == 18) ? loadGoodStoreBad : storeGood;
        }
        // Re-seed source slots below shift so source elements are distinct and load-good.
        std::vector<uintptr_t> expected(words + shift, 0);
        for (size_t i = 0; i < words + shift; i += 2) {
            const uintptr_t addr = ((uintptr_t{1} + i) << ZPointerFixedAddressShift);
            buf[i + refCol] = (i == shift + 18) ? (addr | ZPointerLoadGoodMask | (ZPointerStoreBadMask & ZPointerRememberedMask))
                                                : (addr | ZPointerStoreGoodMask);
            buf[i + 1 - refCol] = 0x50000ULL + i;
            expected[i + refCol] = addr | ZPointerStoreGoodMask;
            expected[i + 1 - refCol] = 0x50000ULL + i;
        }
        static thread_local size_t scalarCalls;
        scalarCalls = 0;
        auto scalar = +[](volatile zpointer* dst, volatile zpointer* src) {
            ++scalarCalls;
            const uintptr_t value = raw(HeapSlotAt(src).GetFieldValue());
            HeapSlotAt(dst).StoreColoured(to_zpointer(
                (value & ~(ZPointerAllMetadataMask | ZPointerReservedMask)) | ZPointerStoreGoodMask));
        };
        copyFn(reinterpret_cast<std::byte*>(buf + shift), reinterpret_cast<std::byte*>(buf), words, scalar);
        GC_EXPECT_EQ(scalarCalls, expectedScalarCalls);
        for (size_t i = 0; i < words; i += 2) {
            GC_EXPECT_EQ(buf[shift + i + refCol], expected[i + refCol]);
            GC_EXPECT_EQ(buf[shift + i + 1 - refCol], expected[i + 1 - refCol]);
        }
    };
    if (wide) {
        checkPair(0, ZArrayCopy::Backward<2, 0>, 4u);
        checkPair(1, ZArrayCopy::Backward<2, 1>, 4u);
    } else if (avx2) {
        checkPair(0, ZArrayCopy::Backward<2, 0>, 2u);
        checkPair(1, ZArrayCopy::Backward<2, 1>, 2u);
    }
}
#endif

namespace {
struct FastPairArrayFixture {
    alignas(TypeInfo) unsigned char componentStorage[sizeof(TypeInfo)]{};
    alignas(TypeInfo) unsigned char arrayStorage[sizeof(TypeInfo)]{};
    MArray* array = nullptr;
    MAddress content = 0;
    size_t refOffset = 0;
    size_t primOffset = 0;

    FastPairArrayFixture(MAddress addr, size_t count, size_t refCol)
        : array(reinterpret_cast<MArray*>(addr)),
          refOffset(refCol * sizeof(zpointer)),
          primOffset((1u - refCol) * sizeof(zpointer))
    {
        auto* component = reinterpret_cast<TypeInfo*>(componentStorage);
        component->SetType(TypeKind::TYPE_KIND_STRUCT);
        component->SetInstanceSize(2 * sizeof(zpointer));
        component->SetFlagHasRefField();
        GCTib map{};
        map.tag = SIGN_BIT | (uintptr_t{1} << refCol);
        component->SetGCTib(map);
        auto* type = reinterpret_cast<TypeInfo*>(arrayStorage);
        type->SetType(TypeKind::TYPE_KIND_RAWARRAY);
        type->SetFlagHasRefField();
        type->SetComponentTypeInfo(component);
        *reinterpret_cast<TypeInfo**>(array) = type;
        array->SetLength(count);
        content = reinterpret_cast<MAddress>(array->ConvertToCArray());
    }

    HeapSlot<>& refSlot(size_t i) const { return HeapSlotAt<>(content + i * 2 * sizeof(zpointer) + refOffset); }
    uintptr_t& primSlot(size_t i) const { return *reinterpret_cast<uintptr_t*>(content + i * 2 * sizeof(zpointer) + primOffset); }
};

struct FastRefArrayFixture {
    alignas(TypeInfo) unsigned char componentStorage[sizeof(TypeInfo)]{};
    alignas(TypeInfo) unsigned char arrayStorage[sizeof(TypeInfo)]{};
    MArray* array = nullptr;
    MAddress content = 0;

    FastRefArrayFixture(MAddress addr, size_t count) : array(reinterpret_cast<MArray*>(addr))
    {
        auto* component = reinterpret_cast<TypeInfo*>(componentStorage);
        component->SetType(TypeKind::TYPE_KIND_CLASS);
        auto* type = reinterpret_cast<TypeInfo*>(arrayStorage);
        type->SetType(TypeKind::TYPE_KIND_RAWARRAY);
        type->SetFlagHasRefField();
        type->SetComponentTypeInfo(component);
        *reinterpret_cast<TypeInfo**>(array) = type;
        array->SetLength(count);
        content = reinterpret_cast<MAddress>(array->ConvertToCArray());
    }

    HeapSlot<>& refSlot(size_t i) const { return HeapSlotAt<>(content + i * sizeof(zpointer)); }
};
} // namespace

GC_TEST(ArrayCopyFastPath, PairOddSizesAndAllAlignments)
{
    GcHeapFixture heap;
    const size_t lengths[] = {0, 1, 2, 3, 4, 7, 8, 15, 16, 31, 32, 33, 64, 1025};
    const size_t pairSize = 2 * sizeof(zpointer);
    const zpointer p0 = StoreGoodPointer(heap.obj0);
    const zpointer p1 = StoreGoodPointer(heap.obj1);
    const zpointer sentinel = StoreGoodPointer(heap.obj0);

    for (size_t refCol : {0u, 1u}) {
        for (size_t alignBytes : {0u, 8u, 16u, 24u, 32u, 40u, 48u, 56u}) {
            // Ensure src and dst headers sit at all 8-byte offsets mod 64 (small-page MArray alignment).
            const MAddress srcBase = ((heap.heapStart + 4096) & ~uintptr_t{63}) + alignBytes;
            const MAddress dstBase = ((heap.heapStart + 65536) & ~uintptr_t{63}) + alignBytes;
            constexpr size_t cap = 1030;
            FastPairArrayFixture srcArr(srcBase, cap, refCol);
            FastPairArrayFixture dstArr(dstBase, cap, refCol);
            for (size_t n : lengths) {
                for (size_t i = 0; i < n + 4; ++i) {
                    srcArr.refSlot(i).StoreColoured((i & 1u) ? p1 : p0);
                    srcArr.primSlot(i) = 0xAA000000ULL + i;
                    dstArr.refSlot(i).StoreColoured(sentinel);
                    dstArr.primSlot(i) = 0xBB000000ULL + i;
                }
                CJ_MCC_ArrayCopyStruct(dstArr.array, dstArr.content + pairSize, n * pairSize,
                                       srcArr.array, srcArr.content + pairSize, n * pairSize);
                // Leading and trailing sentinels must stay untouched.
                GC_EXPECT_EQ(dstArr.refSlot(0).GetFieldValue(), sentinel);
                GC_EXPECT_EQ(dstArr.primSlot(0), 0xBB000000ULL);
                for (size_t i = 0; i < n; ++i) {
                    const size_t idx = i + 1;
                    GC_EXPECT_EQ(dstArr.refSlot(idx).GetFieldValue(), (idx & 1u) ? p1 : p0);
                    GC_EXPECT_EQ(dstArr.primSlot(idx), 0xAA000000ULL + idx);
                }
                GC_EXPECT_EQ(dstArr.refSlot(n + 1).GetFieldValue(), sentinel);
                GC_EXPECT_EQ(dstArr.primSlot(n + 1), 0xBB000000ULL + n + 1);
            }
        }
    }
}

GC_TEST(ArrayCopyFastPath, RefOddSizesAndAllAlignments)
{
    GcHeapFixture heap;
    const size_t lengths[] = {0, 1, 2, 3, 4, 7, 8, 15, 16, 31, 32, 33, 64, 1025};
    const zpointer p0 = StoreGoodPointer(heap.obj0);
    const zpointer p1 = StoreGoodPointer(heap.obj1);
    const zpointer sentinel = StoreGoodPointer(heap.obj0);

    for (size_t dstWordOffset : {1u, 2u, 3u, 4u, 6u}) {
        const MAddress srcBase = (heap.heapStart + 4096) & ~uintptr_t{63};
        const MAddress dstBase = (heap.heapStart + 65536) & ~uintptr_t{63};
        constexpr size_t cap = 1040;
        FastRefArrayFixture srcArr(srcBase, cap);
        FastRefArrayFixture dstArr(dstBase, cap);
        for (size_t n : lengths) {
            for (size_t i = 0; i < n + dstWordOffset + 2; ++i) {
                srcArr.refSlot(i).StoreColoured((i % 3 == 0) ? p1 : p0);
                dstArr.refSlot(i).StoreColoured(sentinel);
            }
            CJ_MCC_ArrayCopyRef(dstArr.array, dstArr.content + dstWordOffset * sizeof(zpointer), n * sizeof(zpointer),
                                srcArr.array, srcArr.content + sizeof(zpointer), n * sizeof(zpointer));
            GC_EXPECT_EQ(dstArr.refSlot(dstWordOffset - 1).GetFieldValue(), sentinel);
            for (size_t i = 0; i < n; ++i) {
                GC_EXPECT_EQ(dstArr.refSlot(dstWordOffset + i).GetFieldValue(), ((i + 1) % 3 == 0) ? p1 : p0);
            }
            GC_EXPECT_EQ(dstArr.refSlot(dstWordOffset + n).GetFieldValue(), sentinel);
        }
    }
}

GC_TEST(ArrayCopyFastPath, PairAndRefOverlapsForwardAndBackward)
{
    GcHeapFixture heap;
    const size_t lengths[] = {1, 2, 3, 7, 8, 15, 16, 31, 32, 33, 64, 1025};
    const size_t shifts[] = {1, 3, 7, 16, 31};
    const size_t pairSize = 2 * sizeof(zpointer);
    const zpointer p0 = StoreGoodPointer(heap.obj0);
    const zpointer p1 = StoreGoodPointer(heap.obj1);
    const MAddress base = (heap.heapStart + 4096) & ~uintptr_t{63};
    constexpr size_t cap = 1100;

    for (size_t refCol : {0u, 1u}) {
        FastPairArrayFixture arr(base, cap, refCol);
        for (size_t n : lengths) {
            for (size_t shift : shifts) {
                for (bool backward : {false, true}) {
                    std::vector<zpointer> initRef(n + shift + 2);
                    std::vector<uintptr_t> initPrim(n + shift + 2);
                    for (size_t i = 0; i < n + shift + 2; ++i) {
                        initRef[i] = ((i * 7 + 1) & 1u) ? p1 : p0;
                        initPrim[i] = 0xCC000000ULL + i;
                        arr.refSlot(i).StoreColoured(initRef[i]);
                        arr.primSlot(i) = initPrim[i];
                    }
                    const size_t srcIdx = backward ? 1u : (1u + shift);
                    const size_t dstIdx = backward ? (1u + shift) : 1u;
                    CJ_MCC_ArrayCopyStruct(arr.array, arr.content + dstIdx * pairSize, n * pairSize,
                                           arr.array, arr.content + srcIdx * pairSize, n * pairSize);
                    for (size_t i = 0; i < n; ++i) {
                        GC_EXPECT_EQ(arr.refSlot(dstIdx + i).GetFieldValue(), initRef[srcIdx + i]);
                        GC_EXPECT_EQ(arr.primSlot(dstIdx + i), initPrim[srcIdx + i]);
                    }
                }
            }
        }
    }

    FastRefArrayFixture refArr(base + 32768, cap);
    for (size_t n : lengths) {
        for (size_t shift : shifts) {
            for (bool backward : {false, true}) {
                std::vector<zpointer> initRef(n + shift + 2);
                for (size_t i = 0; i < n + shift + 2; ++i) {
                    initRef[i] = ((i % 5) < 2) ? p1 : p0;
                    refArr.refSlot(i).StoreColoured(initRef[i]);
                }
                const size_t srcIdx = backward ? 1u : (1u + shift);
                const size_t dstIdx = backward ? (1u + shift) : 1u;
                CJ_MCC_ArrayCopyRef(refArr.array, refArr.content + dstIdx * sizeof(zpointer), n * sizeof(zpointer),
                                    refArr.array, refArr.content + srcIdx * sizeof(zpointer), n * sizeof(zpointer));
                for (size_t i = 0; i < n; ++i) {
                    GC_EXPECT_EQ(refArr.refSlot(dstIdx + i).GetFieldValue(), initRef[srcIdx + i]);
                }
            }
        }
    }
}

GC_OTHER_VM_TEST(ArrayCopyFastPath, BadColorAndForwardingAcrossPeelMainTailAndBackward)
{
    GcHeapFixture heap;
    heap.region0()->reset(PageAge::old);
    heap.InstallPageOwner(heap.region1());
    auto* generation = heap.region1()->generation();
    auto* forwarding = generation->forwarding(to_zaddress_unsafe(reinterpret_cast<MAddress>(heap.obj1)));
    GC_EXPECT_TRUE(forwarding != nullptr);
    const auto from = from_object(heap.obj1);
    const auto to = from_object(heap.obj0);
    ForwardingCursor cursor = 0;
    forwarding->find(to_zaddress_unsafe(untype(from)), &cursor);
    GC_EXPECT_EQ(forwarding->insert(from, to, &cursor), to);
    const zpointer staleLoadBad = StoreGoodPointer(heap.obj1);
    if (generation->id() == ZGenerationId::young) {
        ZGlobalsPointers::flip_young_relocate_start();
    } else {
        ZGlobalsPointers::flip_old_relocate_start();
    }
    GC_EXPECT_TRUE(ZPointer::is_load_bad(staleLoadBad));

    ArrayCopyMutatorScope scope;
    const zpointer storeBadDst = to_zpointer(raw(StoreGoodPointer(heap.obj0)) ^ ZPointerMarkedOldMask);
    GC_EXPECT_TRUE(ZPointer::is_store_bad(storeBadDst));
    const zpointer cleanNull = StoreGoodPointer(nullptr);
    const size_t pairSize = 2 * sizeof(zpointer);

    // Place array so content starts at +16 mod 64 (triggers head 16B peel!).
    const MAddress base = ((heap.heapStart + 4096) & ~uintptr_t{63});
    constexpr size_t n = 67; // exercises head peel, 4-vec batch, 1-vec, YMM tail, GPR tail
    FastPairArrayFixture arr(base, 2 * n + 10, 0);
    const size_t dirtyPositions[] = {0, 1, 17, 33, n - 1};

    for (size_t dirtyIdx : dirtyPositions) {
        for (bool backward : {false, true}) {
            auto* buf = ThreadLocal::GetGCData().storeBarrierBuffer;
            buf->Flush();
            const size_t srcBase = 0;
            const size_t dstBase = backward ? 3 : n + 2;
            for (size_t i = 0; i < 2 * n + 10; ++i) {
                arr.refSlot(i).StoreColoured(cleanNull);
                arr.primSlot(i) = 0x77000000ULL + i;
            }
            // Seed a load-bad forwarded source at dirtyIdx and store-bad dest at (dirtyIdx ^ 1) % n.
            const size_t storeBadIdx = (dirtyIdx == 0) ? 1 : (dirtyIdx - 1);
            arr.refSlot(srcBase + dirtyIdx).StoreColoured(staleLoadBad);
            if (!backward || (dstBase + storeBadIdx != srcBase + dirtyIdx)) {
                arr.refSlot(dstBase + storeBadIdx).StoreColoured(storeBadDst);
            }
            CJ_MCC_ArrayCopyStruct(arr.array, arr.content + dstBase * pairSize, n * pairSize,
                                   arr.array, arr.content + srcBase * pairSize, n * pairSize);
            // Forwarded reference must arrive as obj0 (store-good) and primitive column must stay intact.
            GC_EXPECT_EQ(arr.refSlot(dstBase + dirtyIdx).GetFieldValue(), StoreGoodPointer(heap.obj0));
            GC_EXPECT_EQ(arr.primSlot(dstBase + dirtyIdx), 0x77000000ULL + srcBase + dirtyIdx);
            if (!backward || (dstBase + storeBadIdx != srcBase + dirtyIdx)) {
                GC_EXPECT_TRUE(buf->Pending() >= 1u);
            }
            buf->Flush();
        }
    }
}

GC_TEST(ArrayCopyFastPath, MultiReservationFallbackCopiesPairsAndRefs)
{
    GcHeapFixture heap;
    const uintptr_t savedCount = g_cjHeapRangeCount;
    const uintptr_t savedStart1 = g_cjHeapRangeStart[1];
    const uintptr_t savedEnd1 = g_cjHeapRangeEnd[1];
    // Simulate a second virtual reservation so fast-path g_cjHeapRangeCount == 1 yields to slow path.
    g_cjHeapRangeStart[1] = g_cjHeapRangeEnd[0] + 0x1000000ULL;
    g_cjHeapRangeEnd[1] = g_cjHeapRangeStart[1] + 0x200000ULL;
    g_cjHeapRangeCount = 2;

    const size_t pairSize = 2 * sizeof(zpointer);
    const MAddress base = (heap.heapStart + 4096) & ~uintptr_t{63};
    FastPairArrayFixture pairArr(base, 40, 0);
    FastRefArrayFixture refArr(base + 8192, 40);
    const zpointer p0 = StoreGoodPointer(heap.obj0);
    const zpointer p1 = StoreGoodPointer(heap.obj1);
    for (size_t i = 0; i < 40; ++i) {
        pairArr.refSlot(i).StoreColoured(i < 17 ? p1 : p0);
        pairArr.primSlot(i) = 0xDD00ULL + i;
        refArr.refSlot(i).StoreColoured(i < 17 ? p1 : p0);
    }
    CJ_MCC_ArrayCopyStruct(pairArr.array, pairArr.content + 17 * pairSize, 17 * pairSize,
                           pairArr.array, pairArr.content, 17 * pairSize);
    CJ_MCC_ArrayCopyRef(refArr.array, refArr.content + 17 * sizeof(zpointer), 17 * sizeof(zpointer),
                        refArr.array, refArr.content, 17 * sizeof(zpointer));

    g_cjHeapRangeCount = savedCount;
    g_cjHeapRangeStart[1] = savedStart1;
    g_cjHeapRangeEnd[1] = savedEnd1;

    for (size_t i = 0; i < 17; ++i) {
        GC_EXPECT_EQ(pairArr.refSlot(17 + i).GetFieldValue(), p1);
        GC_EXPECT_EQ(pairArr.primSlot(17 + i), 0xDD00ULL + i);
        GC_EXPECT_EQ(refArr.refSlot(17 + i).GetFieldValue(), p1);
    }
}
