// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include "ObjectModel/MArray.inline.h"

#include <algorithm>
#include <cstddef>

#include "Heap/z/zAddress.hpp"
#include "Heap/z/zFlatArray.inline.hpp"
#include "Heap/z/zUtils.hpp"
#include "Common/ScopedObjectAccess.h"
#include "Heap/z/zCollectedHeap.hpp"
#include "Heap/z/zHeap.hpp"
#include "Heap/z/zMark.hpp"
#include "Mutator/Mutator.h"

#include "Heap/z/zObjArrayAllocator.hpp"
namespace MapleRuntime {
void ZObjArrayAllocator::yield_for_safepoint() const
{
    ScopedEnterSaferegion yield(true);
}
// A segment may start or end inside an element, including one larger than
// a segment. Only the current invisible-root address is valid after a yield.
static void color_flat_segment(MArray* array, size_t processed, size_t bytes, uintptr_t color)
{
    const size_t stride = array->GetElementSize();
    const GCTib tib = array->GetComponentTypeInfo()->GetGCTib();
    auto* const payload = reinterpret_cast<std::byte*>(array->ConvertToCArray());
    auto* const begin = payload + processed;
    auto* const end = payload + std::min(processed + bytes, static_cast<size_t>(array->GetContentSize()));
    auto store = [color](RefField<>& slot) { slot.StoreColoured(to_zpointer(color), std::memory_order_relaxed); };
    for (std::byte* element = begin - processed % stride; element < end; element += stride) {
        if (element >= begin && element + stride <= end) {
            tib.ForEachBitmapWord(reinterpret_cast<uintptr_t>(element), store);
        } else {
            tib.ForEachBitmapWordInRange(reinterpret_cast<uintptr_t>(element), store,
                reinterpret_cast<uintptr_t>(std::max(element, begin)),
                reinterpret_cast<uintptr_t>(std::min(element + stride, end)));
        }
    }
}

// Large-array segment boundaries are whole pairs and the array is invisible.
#if defined(CJCJ_SELFHOST_ZGC_ALLOC)
// rt_zgc_cycle/src/z_heap.cj.
extern "C" void CJCJ_ZObjArrayFillPairs(std::byte* start, size_t bytes, size_t ref, uintptr_t color);
#else
static void fill_flat_pairs(std::byte* start, size_t bytes, size_t ref, uintptr_t color)
{
    auto* words = reinterpret_cast<uintptr_t*>(start);
    const size_t column = ref / sizeof(uintptr_t);
    const size_t count = bytes / sizeof(uintptr_t);
    for (size_t i = 0; i < count; i += 2) {
        words[i + column] = color;
        words[i + (1 - column)] = 0;
    }
}
#endif

MArray* ZObjArrayAllocator::initialize(MAddress address) const
{
    // ZGC zObjArrayAllocator.cpp:46-77: all specialization decisions are here.
    if (!doZero) {
        return ObjArrayAllocator::initialize(address);
    }
    if (arraySize <= MArray::LARGE_ARRAY_INIT_SEGMENT_SIZE) {
        return ObjArrayAllocator::initialize(address);
    }
    // Our compact header combines klass and state. Publish both in one release
    // store, like ZGC's compact-header branch (zObjArrayAllocator.cpp:94-95).
    MArray* array = reinterpret_cast<MArray*>(BaseObject::SetClassInfo(address, &arrayClass, true));
    array->SetLength(nElems);

    Mutator* mutator = Mutator::GetMutator();
    CHECK_DETAIL(mutator != nullptr, "large array initialization requires a mutator");
    zaddress_unsafe mem = to_zaddress_unsafe(reinterpret_cast<uintptr_t>(array));
    mutator->GetGCData().set_invisible_root(&mem);

    const size_t contentOffset = MArray::GetContentOffset();
    CHECK_DETAIL(arraySize >= contentOffset, "large array size is smaller than its header");
    // Clear through the aligned object end, including tail padding. The allocator
    // deliberately leaves a reused extent dirty for this path.
    const size_t contentSize = MRT_ALIGN(static_cast<size_t>(arraySize), sizeof(uintptr_t)) - contentOffset;
    TypeInfo* component = arrayClass.GetComponentTypeInfo();
    const bool isRefArray = component->IsRef();
    const bool flatRefs = !isRefArray && component->HasRefField();
    const size_t pairRef = flatRefs ? ZFlatArray::PairReferenceOffset(component) : ZFlatArray::NoReference;
    static_assert(MArray::LARGE_ARRAY_INIT_SEGMENT_SIZE % ZFlatArray::PairSize == 0);
    const bool flatPairs = pairRef != ZFlatArray::NoReference && contentSize % ZFlatArray::PairSize == 0;
    // zObjArrayAllocator.cpp:132-141: a safepoint may change either
    // generation sequence before its collection has completed.
    const uint64_t youngSequenceBefore = (*ZGeneration::young()).seqnum();
    const uint64_t oldSequenceBefore = (*ZGeneration::old()).seqnum();
    const uintptr_t colorBefore = ::g_cjStoreGoodMask;
    bool seenGcSafepoint = false;
    // ZObjArrayAllocator::initialize (zObjArrayAllocator.cpp:140-200):
    // only the first pass can request a restart. Primitive payloads never do.
    auto initializeMemory = [&]() {
        for (size_t processed = 0; processed < contentSize;) {
            MArray* current = static_cast<MArray*>(to_object(safe(mem)));
            CHECK_DETAIL(current != nullptr, "large array lost its invisible root");
            const size_t segment = std::min(contentSize - processed,
                                            static_cast<size_t>(MArray::LARGE_ARRAY_INIT_SEGMENT_SIZE));
            auto* const start = reinterpret_cast<std::byte*>(current->ConvertToCArray()) + processed;
            // Invisible roots are hidden from marking. After a GC safepoint,
            // both remembered bits force subsequent stores through the barrier.
            // ZGC zObjArrayAllocator.cpp:146-161.
            const uintptr_t coloredNull = seenGcSafepoint ? (::g_cjStoreGoodMask | ZPointerRememberedMask)
                                                         : ::g_cjStoreGoodMask;
            const uintptr_t fillValue = isRefArray ? coloredNull : 0;
            if (flatPairs) {
#if defined(CJCJ_SELFHOST_ZGC_ALLOC)
                CJCJ_ZObjArrayFillPairs(start, segment, pairRef, coloredNull);
#else
                fill_flat_pairs(start, segment, pairRef, coloredNull);
#endif
            } else if (flatRefs) {
                // Zero and colour each L1-sized sub-chunk back to back so the
                // colouring pass hits lines the zero fill just wrote, instead
                // of re-walking the whole 64 KiB segment from L2.
                constexpr size_t flatChunk = 4096;
                for (size_t off = 0; off < segment; off += flatChunk) {
                    const size_t bytes = std::min(segment - off, flatChunk);
                    ZUtils::fill(reinterpret_cast<uintptr_t*>(start + off), bytes / sizeof(uintptr_t), 0);
                    color_flat_segment(current, processed + off, bytes, coloredNull);
                }
            } else {
                ZUtils::fill(reinterpret_cast<uintptr_t*>(start), segment / sizeof(uintptr_t), fillValue);
            }

            yield_for_safepoint();

            if ((isRefArray || flatRefs) && !seenGcSafepoint &&
                ((*ZGeneration::young()).seqnum() != youngSequenceBefore ||
                 (*ZGeneration::old()).seqnum() != oldSequenceBefore ||
                 static_cast<uintptr_t>(::g_cjStoreGoodMask) != colorBefore)) {
                seenGcSafepoint = true;
                return false;
            }
            processed += segment;
        }
        return true;
    };

    if (!initializeMemory()) {
        // Refill the whole array with both remembered bits after a GC safepoint.
        // ZGC zObjArrayAllocator.cpp:179-182.
        const bool complete = initializeMemory();
        CHECK_DETAIL(complete, "array initialization must complete on the second pass");
    }

    mutator->GetGCData().clear_invisible_root();
    MArray* complete = static_cast<MArray*>(to_object(safe(mem)));
    complete->SetInvisibleObject(false);
    return complete;
}


}
