#include "gc_heap_fixture.hpp"
#include "gc_unittest.hpp"

#define private public
#include "Heap/z/zStoreBarrierBuffer.hpp"
#undef private

#include "Heap/z/zBarrier.inline.hpp"
#include "Heap/z/zThreadLocalAllocBuffer.hpp"
#include "Mutator/Mutator.inline.h"
#include "Mutator/ThreadLocal.h"
#include "ObjectModel/MArray.inline.h"
#include "ObjectModel/RefField.inline.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <vector>

using namespace MapleRuntime;
using namespace MapleRuntime::GcUnit;

extern "C" void CJ_MCC_WriteGeneric(const ObjectPtr obj, void* fieldPtr, const ObjectPtr src, size_t size);
extern "C" void CJ_MCC_ReadGeneric(const ObjectPtr dstPtr, ObjectPtr obj, void* fieldPtr, size_t size);
extern "C" void CJ_MCC_AssignGeneric(ObjectPtr dst, ObjectPtr src, TypeInfo* typeInfo);
extern "C" void CJ_MCC_WriteGenericPayload(ObjectPtr dst, MAddress srcField, size_t srcSize);
extern "C" void CJ_MCC_ReadGenericPayload(void* dstNative, ObjectPtr obj, size_t size);
extern "C" void MCC_WriteStructField(ObjectPtr obj, MAddress dst, size_t dstLen, MAddress src, size_t srcLen,
                                     GCTib gctib);
extern "C" void CJ_MCC_ReadStructField(MAddress dstPtr, ObjectPtr obj, MAddress srcField, size_t size, GCTib gctib);

namespace {

zpointer StoreBadPointer(BaseObject* object)
{
    return to_zpointer(raw(StoreGoodPointer(object)) ^ ZPointerMarkedOldMask);
}

zpointer RemapBadPointer(BaseObject* object, ZGeneration* generation)
{
    const uintptr_t remap = generation->id() == ZGenerationId::young
        ? (ZPointerRemappedOldMask & ~ZPointerRemappedYoungMask)
        : (ZPointerRemappedYoungMask & ~ZPointerRemappedOldMask);
    return ColouredPointer(object, ZPointer::remap_bits(remap));
}

class GenericMutatorScope final {
public:
    GenericMutatorScope()
        : savedBuf(ThreadLocal::GetThreadLocalData()->buffer),
          savedMutator(ThreadLocal::GetMutator())
    {
        ThreadLocal::GetThreadLocalData()->buffer = &alloc;
        ThreadLocal::SetMutator(&mutator);
        mutator.LeaveSaferegion();
    }
    ~GenericMutatorScope()
    {
        ThreadLocal::SetMutator(savedMutator);
        ThreadLocal::GetThreadLocalData()->buffer = savedBuf;
        alloc.ClearRegion();
    }

private:
    AllocBuffer alloc;
    Mutator mutator;
    AllocBuffer* savedBuf;
    Mutator* savedMutator;
};

void ResetStoreBarrierBuffer()
{
    StoreBarrierBuffer* buf = ThreadLocal::GetGCData().storeBarrierBuffer;
    if (buf != nullptr) {
        buf->current = StoreBarrierBuffer::BufferSizeBytes;
    }
}

uint32_t PendingStoreBarriers()
{
    StoreBarrierBuffer* buf = ThreadLocal::GetGCData().storeBarrierBuffer;
    return buf != nullptr ? buf->Pending() : 0u;
}

struct InlineTypeHolder {
    alignas(TypeInfo) unsigned char storage[sizeof(TypeInfo)]{};
    TypeInfo* ti = nullptr;

    InlineTypeHolder(TypeKind kind, uint32_t instanceSize, bool hasRef, uint64_t inlineBits)
    {
        ti = reinterpret_cast<TypeInfo*>(storage);
        ti->SetType(static_cast<I8>(kind));
        ti->SetInstanceSize(instanceSize);
        ti->SetFlag(0);
        GCTib tib{};
        tib.tag = SIGN_BIT | inlineBits;
        ti->SetGCTib(tib);
        if (hasRef) {
            ti->SetFlagHasRefField();
        }
        TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(
            reinterpret_cast<uintptr_t>(storage), sizeof(storage));
    }
};

ObjectPtr InitHeapObj(MAddress addr, TypeInfo* ti, size_t payloadBytes)
{
    auto* obj = reinterpret_cast<ObjectPtr>(addr);
    std::memset(reinterpret_cast<void*>(addr), 0, TYPEINFO_PTR_SIZE + payloadBytes);
    obj->SetClassInfo(ti);
    return obj;
}

} // namespace

GC_TEST(GenericRw, PrimitiveSizesAndSubfield)
{
    GcHeapFixture fx;
    fx.region0()->reset(PageAge::old);
    fx.region1()->reset(PageAge::eden);
    GenericMutatorScope scope;

    const MAddress base0 = fx.region0()->GetRegionStart() + 512;
    const MAddress base1 = fx.region1()->GetRegionStart() + 512;

    for (size_t sz : { size_t(1), size_t(2), size_t(4), size_t(8), size_t(16), size_t(24) }) {
        InlineTypeHolder primTi(TypeKind::TYPE_KIND_STRUCT, static_cast<uint32_t>(sz), false, 0);
        ObjectPtr dst = InitHeapObj(base0, primTi.ti, sz);
        ObjectPtr src = InitHeapObj(base1, primTi.ti, sz);
        std::array<uint8_t, 32> pattern{};
        for (size_t i = 0; i < sz; ++i) {
            pattern[i] = static_cast<uint8_t>(0x30u + sz + i);
        }
        std::memcpy(reinterpret_cast<void*>(reinterpret_cast<MAddress>(src) + TYPEINFO_PTR_SIZE),
                    pattern.data(), sz);

        ResetStoreBarrierBuffer();
        CJ_MCC_AssignGeneric(dst, src, primTi.ti);
        GC_EXPECT_EQ(PendingStoreBarriers(), 0u);
        GC_EXPECT_EQ(std::memcmp(reinterpret_cast<void*>(reinterpret_cast<MAddress>(dst) + TYPEINFO_PTR_SIZE),
                                 pattern.data(), sz), 0);

        std::array<uint8_t, 32> nativeBuf{};
        CJ_MCC_ReadGenericPayload(nativeBuf.data(), dst, sz);
        GC_EXPECT_EQ(std::memcmp(nativeBuf.data(), pattern.data(), sz), 0);

        for (size_t i = 0; i < sz; ++i) {
            pattern[i] ^= 0x5Au;
        }
        CJ_MCC_WriteGenericPayload(dst, reinterpret_cast<MAddress>(pattern.data()), sz);
        GC_EXPECT_EQ(std::memcmp(reinterpret_cast<void*>(reinterpret_cast<MAddress>(dst) + TYPEINFO_PTR_SIZE),
                                 pattern.data(), sz), 0);

        ObjectPtr readDst = InitHeapObj(base0 + 128, primTi.ti, sz);
        CJ_MCC_ReadGeneric(readDst, dst,
                           reinterpret_cast<void*>(reinterpret_cast<MAddress>(dst) + TYPEINFO_PTR_SIZE), sz);
        GC_EXPECT_EQ(std::memcmp(reinterpret_cast<void*>(reinterpret_cast<MAddress>(readDst) + TYPEINFO_PTR_SIZE),
                                 pattern.data(), sz), 0);
        GC_EXPECT_EQ(PendingStoreBarriers(), 0u);
    }

    // Primitive sub-field inside a ref-bearing container: {ref0, prim1, ref2}
    InlineTypeHolder containerTi(TypeKind::TYPE_KIND_CLASS, 24, true, 0b101u);
    InlineTypeHolder prim8Ti(TypeKind::TYPE_KIND_STRUCT, 8, false, 0);
    ObjectPtr container = InitHeapObj(base0 + 256, containerTi.ti, 24);
    ObjectPtr primBox = InitHeapObj(base1 + 256, prim8Ti.ti, 8);
    const MAddress cPayload = reinterpret_cast<MAddress>(container) + TYPEINFO_PTR_SIZE;
    HeapSlotAt<>(cPayload).StoreColoured(StoreBadPointer(fx.obj0));
    HeapSlotAt<>(cPayload + 16).StoreColoured(StoreBadPointer(fx.obj1));
    const uint64_t magic = 0xDEADBEEFCAFEBABEULL;
    *reinterpret_cast<uint64_t*>(reinterpret_cast<MAddress>(primBox) + TYPEINFO_PTR_SIZE) = magic;

    ResetStoreBarrierBuffer();
    CJ_MCC_WriteGeneric(container, reinterpret_cast<void*>(cPayload + 8), primBox, 8);
    GC_EXPECT_EQ(PendingStoreBarriers(), 0u);
    GC_EXPECT_EQ(*reinterpret_cast<uint64_t*>(cPayload + 8), magic);
    GC_EXPECT_EQ(raw(HeapSlotAt<>(cPayload).GetFieldValue()), raw(StoreBadPointer(fx.obj0)));
    GC_EXPECT_EQ(raw(HeapSlotAt<>(cPayload + 16).GetFieldValue()), raw(StoreBadPointer(fx.obj1)));

    // Read primitive sub-field from ref-bearing container into non-ref box
    ObjectPtr readBox = InitHeapObj(base0 + 384, prim8Ti.ti, 8);
    CJ_MCC_ReadGeneric(readBox, container, reinterpret_cast<void*>(cPayload + 8), 8);
    GC_EXPECT_EQ(*reinterpret_cast<uint64_t*>(reinterpret_cast<MAddress>(readBox) + TYPEINFO_PTR_SIZE), magic);
    GC_EXPECT_EQ(PendingStoreBarriers(), 0u);
}

GC_TEST(GenericRw, SingleRefAllDirections)
{
    GcHeapFixture fx;
    fx.region0()->reset(PageAge::old);
    fx.region1()->reset(PageAge::eden);
    GenericMutatorScope scope;

    InlineTypeHolder refBoxTi(TypeKind::TYPE_KIND_CLASS, sizeof(zpointer), true, 1u);
    const MAddress base0 = fx.region0()->GetRegionStart() + 512;
    const MAddress base1 = fx.region1()->GetRegionStart() + 512;

    ObjectPtr heapDst = InitHeapObj(base0, refBoxTi.ti, sizeof(zpointer));
    ObjectPtr heapSrc = InitHeapObj(base1, refBoxTi.ti, sizeof(zpointer));
    auto& dstSlot = HeapSlotAt<>(reinterpret_cast<MAddress>(heapDst) + TYPEINFO_PTR_SIZE);
    auto& srcSlot = HeapSlotAt<>(reinterpret_cast<MAddress>(heapSrc) + TYPEINFO_PTR_SIZE);

    // 1) heap -> heap via AssignGeneric
    srcSlot.StoreColoured(StoreGoodPointer(fx.obj1));
    dstSlot.StoreColoured(StoreBadPointer(fx.obj0));
    ResetStoreBarrierBuffer();
    CJ_MCC_AssignGeneric(heapDst, heapSrc, refBoxTi.ti);
    GC_EXPECT_EQ(PendingStoreBarriers(), 1u);
    GC_EXPECT_TRUE(to_object(dstSlot.GetTargetObject()) == fx.obj1);
    GC_EXPECT_TRUE(ZPointer::is_store_good(dstSlot.GetFieldValue()));

    // 2) stack (uncolored) -> heap via WriteGeneric
    alignas(8) uint64_t stackSrcBuf[2] = { reinterpret_cast<uintptr_t>(refBoxTi.ti),
                                           reinterpret_cast<uintptr_t>(fx.obj1) };
    ObjectPtr stackSrc = reinterpret_cast<ObjectPtr>(stackSrcBuf);
    dstSlot.StoreColoured(StoreBadPointer(fx.obj0));
    ResetStoreBarrierBuffer();
    CJ_MCC_WriteGeneric(heapDst, &dstSlot, stackSrc, sizeof(zpointer));
    GC_EXPECT_EQ(PendingStoreBarriers(), 1u);
    GC_EXPECT_TRUE(to_object(dstSlot.GetTargetObject()) == fx.obj1);
    GC_EXPECT_TRUE(ZPointer::is_store_good(dstSlot.GetFieldValue()));

    // 3) heap -> stack (uncolored) via ReadGeneric
    alignas(8) uint64_t stackDstBuf[2] = { reinterpret_cast<uintptr_t>(refBoxTi.ti), 0 };
    ObjectPtr stackDst = reinterpret_cast<ObjectPtr>(stackDstBuf);
    ResetStoreBarrierBuffer();
    CJ_MCC_ReadGeneric(stackDst, heapDst, &dstSlot, sizeof(zpointer));
    GC_EXPECT_EQ(PendingStoreBarriers(), 0u);
    GC_EXPECT_EQ(stackDstBuf[1], reinterpret_cast<uintptr_t>(fx.obj1));

    // 4) heap -> stack via WriteGeneric (dst non-heap, src heap)
    stackDstBuf[1] = 0;
    CJ_MCC_WriteGeneric(stackDst, &stackDstBuf[1], heapSrc, sizeof(zpointer));
    GC_EXPECT_EQ(stackDstBuf[1], reinterpret_cast<uintptr_t>(fx.obj1));

    // 5) stack -> stack via WriteGeneric & ReadGeneric
    alignas(8) uint64_t stackDstBuf2[2] = { reinterpret_cast<uintptr_t>(refBoxTi.ti), 0 };
    ObjectPtr stackDst2 = reinterpret_cast<ObjectPtr>(stackDstBuf2);
    CJ_MCC_WriteGeneric(stackDst2, &stackDstBuf2[1], stackSrc, sizeof(zpointer));
    GC_EXPECT_EQ(stackDstBuf2[1], reinterpret_cast<uintptr_t>(fx.obj1));
    stackDstBuf2[1] = 0;
    CJ_MCC_ReadGeneric(stackDst2, stackSrc, &stackSrcBuf[1], sizeof(zpointer));
    GC_EXPECT_EQ(stackDstBuf2[1], reinterpret_cast<uintptr_t>(fx.obj1));

    // 6) WriteGenericPayload & ReadGenericPayload
    dstSlot.StoreColoured(StoreBadPointer(fx.obj0));
    uintptr_t rawIn = reinterpret_cast<uintptr_t>(fx.obj1);
    ResetStoreBarrierBuffer();
    CJ_MCC_WriteGenericPayload(heapDst, reinterpret_cast<MAddress>(&rawIn), sizeof(zpointer));
    GC_EXPECT_EQ(PendingStoreBarriers(), 1u);
    GC_EXPECT_TRUE(to_object(dstSlot.GetTargetObject()) == fx.obj1);

    uintptr_t rawOut = 0;
    CJ_MCC_ReadGenericPayload(&rawOut, heapDst, sizeof(zpointer));
    GC_EXPECT_EQ(rawOut, reinterpret_cast<uintptr_t>(fx.obj1));
}

GC_TEST(GenericRw, TwoWordShapesAllDirections)
{
    GcHeapFixture fx;
    fx.region0()->reset(PageAge::old);
    fx.region1()->reset(PageAge::eden);
    GenericMutatorScope scope;

    const MAddress base0 = fx.region0()->GetRegionStart() + 512;
    const MAddress base1 = fx.region1()->GetRegionStart() + 512;

    // Test all three 2-word inline shapes: {ref,prim}=1, {prim,ref}=2, {ref,ref}=3
    for (uint64_t shape : { uint64_t(1), uint64_t(2), uint64_t(3) }) {
        const uint32_t expectedBarriers = (shape == 3) ? 2u : 1u;
        InlineTypeHolder pairTi(TypeKind::TYPE_KIND_STRUCT, 16, true, shape);
        ObjectPtr heapDst = InitHeapObj(base0, pairTi.ti, 16);
        ObjectPtr heapSrc = InitHeapObj(base1, pairTi.ti, 16);
        const MAddress dPay = reinterpret_cast<MAddress>(heapDst) + TYPEINFO_PTR_SIZE;
        const MAddress sPay = reinterpret_cast<MAddress>(heapSrc) + TYPEINFO_PTR_SIZE;

        auto setupPair = [&](MAddress addr, bool storeBad, BaseObject* refA, BaseObject* refB, uint64_t primVal) {
            if (shape & 1u) {
                HeapSlotAt<>(addr).StoreColoured(storeBad ? StoreBadPointer(refA) : StoreGoodPointer(refA));
            } else {
                *reinterpret_cast<uint64_t*>(addr) = primVal;
            }
            if (shape & 2u) {
                HeapSlotAt<>(addr + 8).StoreColoured(storeBad ? StoreBadPointer(refB) : StoreGoodPointer(refB));
            } else {
                *reinterpret_cast<uint64_t*>(addr + 8) = primVal;
            }
        };

        const uint64_t primSrc = 0x1122334455667788ULL ^ (shape << 56);
        const uint64_t primOld = 0x9988776655443322ULL;

        // heap -> heap AssignGeneric
        setupPair(sPay, false, fx.obj1, fx.obj0, primSrc);
        setupPair(dPay, true, fx.obj0, fx.obj1, primOld);
        ResetStoreBarrierBuffer();
        CJ_MCC_AssignGeneric(heapDst, heapSrc, pairTi.ti);
        GC_EXPECT_EQ(PendingStoreBarriers(), expectedBarriers);
        if (shape & 1u) {
            GC_EXPECT_TRUE(to_object(HeapSlotAt<>(dPay).GetTargetObject()) == fx.obj1);
            GC_EXPECT_TRUE(ZPointer::is_store_good(HeapSlotAt<>(dPay).GetFieldValue()));
        } else {
            GC_EXPECT_EQ(*reinterpret_cast<uint64_t*>(dPay), primSrc);
        }
        if (shape & 2u) {
            GC_EXPECT_TRUE(to_object(HeapSlotAt<>(dPay + 8).GetTargetObject()) == fx.obj0);
            GC_EXPECT_TRUE(ZPointer::is_store_good(HeapSlotAt<>(dPay + 8).GetFieldValue()));
        } else {
            GC_EXPECT_EQ(*reinterpret_cast<uint64_t*>(dPay + 8), primSrc);
        }

        // heap -> stack ReadGenericPayload
        alignas(8) uint64_t stackBuf[2] = { 0, 0 };
        CJ_MCC_ReadGenericPayload(stackBuf, heapDst, 16);
        GC_EXPECT_EQ(stackBuf[0], (shape & 1u) ? reinterpret_cast<uintptr_t>(fx.obj1) : primSrc);
        GC_EXPECT_EQ(stackBuf[1], (shape & 2u) ? reinterpret_cast<uintptr_t>(fx.obj0) : primSrc);

        // stack -> heap WriteGenericPayload
        setupPair(dPay, true, fx.obj0, fx.obj1, primOld);
        ResetStoreBarrierBuffer();
        CJ_MCC_WriteGenericPayload(heapDst, reinterpret_cast<MAddress>(stackBuf), 16);
        GC_EXPECT_EQ(PendingStoreBarriers(), expectedBarriers);
        if (shape & 1u) {
            GC_EXPECT_TRUE(to_object(HeapSlotAt<>(dPay).GetTargetObject()) == fx.obj1);
        } else {
            GC_EXPECT_EQ(*reinterpret_cast<uint64_t*>(dPay), primSrc);
        }
        if (shape & 2u) {
            GC_EXPECT_TRUE(to_object(HeapSlotAt<>(dPay + 8).GetTargetObject()) == fx.obj0);
        } else {
            GC_EXPECT_EQ(*reinterpret_cast<uint64_t*>(dPay + 8), primSrc);
        }

        // heap -> heap ReadGeneric
        ObjectPtr heapDst2 = InitHeapObj(base0 + 128, pairTi.ti, 16);
        const MAddress dPay2 = reinterpret_cast<MAddress>(heapDst2) + TYPEINFO_PTR_SIZE;
        setupPair(dPay2, true, fx.obj0, fx.obj1, primOld);
        ResetStoreBarrierBuffer();
        CJ_MCC_ReadGeneric(heapDst2, heapDst, reinterpret_cast<void*>(dPay), 16);
        GC_EXPECT_EQ(PendingStoreBarriers(), expectedBarriers);
        if (shape & 1u) {
            GC_EXPECT_TRUE(to_object(HeapSlotAt<>(dPay2).GetTargetObject()) == fx.obj1);
        } else {
            GC_EXPECT_EQ(*reinterpret_cast<uint64_t*>(dPay2), primSrc);
        }
        if (shape & 2u) {
            GC_EXPECT_TRUE(to_object(HeapSlotAt<>(dPay2 + 8).GetTargetObject()) == fx.obj0);
        } else {
            GC_EXPECT_EQ(*reinterpret_cast<uint64_t*>(dPay2 + 8), primSrc);
        }
    }
}

GC_TEST(GenericRw, MultiWordInlineGCTibFullAndSubfield)
{
    GcHeapFixture fx;
    fx.region0()->reset(PageAge::old);
    fx.region1()->reset(PageAge::eden);
    GenericMutatorScope scope;

    // 8 words (64 bytes), refs at words 0, 2, 5, 7 -> mask 0b10100101 = 0xA5
    constexpr uint64_t kMask = 0xA5u;
    constexpr size_t kSize = 64;
    InlineTypeHolder bigTi(TypeKind::TYPE_KIND_STRUCT, kSize, true, kMask);

    const MAddress base0 = fx.region0()->GetRegionStart() + 1024;
    const MAddress base1 = fx.region1()->GetRegionStart() + 1024;
    ObjectPtr dst = InitHeapObj(base0, bigTi.ti, kSize);
    ObjectPtr src = InitHeapObj(base1, bigTi.ti, kSize);
    const MAddress dPay = reinterpret_cast<MAddress>(dst) + TYPEINFO_PTR_SIZE;
    const MAddress sPay = reinterpret_cast<MAddress>(src) + TYPEINFO_PTR_SIZE;

    for (size_t w = 0; w < 8; ++w) {
        if ((kMask >> w) & 1u) {
            HeapSlotAt<>(sPay + w * 8).StoreColoured(StoreGoodPointer((w & 1u) ? fx.obj1 : fx.obj0));
            HeapSlotAt<>(dPay + w * 8).StoreColoured(StoreBadPointer(fx.obj0));
        } else {
            *reinterpret_cast<uint64_t*>(sPay + w * 8) = 0xAA000000ULL + w;
            *reinterpret_cast<uint64_t*>(dPay + w * 8) = 0xBB000000ULL + w;
        }
    }

    ResetStoreBarrierBuffer();
    CJ_MCC_AssignGeneric(dst, src, bigTi.ti);
    GC_EXPECT_EQ(PendingStoreBarriers(), 4u);
    for (size_t w = 0; w < 8; ++w) {
        if ((kMask >> w) & 1u) {
            BaseObject* expected = (w & 1u) ? fx.obj1 : fx.obj0;
            GC_EXPECT_TRUE(to_object(HeapSlotAt<>(dPay + w * 8).GetTargetObject()) == expected);
            GC_EXPECT_TRUE(ZPointer::is_store_good(HeapSlotAt<>(dPay + w * 8).GetFieldValue()));
        } else {
            GC_EXPECT_EQ(*reinterpret_cast<uint64_t*>(dPay + w * 8), 0xAA000000ULL + w);
        }
    }

    // Sub-range WriteGeneric at word offset 2..5 (bytes 16..48, size 32 -> shifted mask 0b1001 = words 2 and 5)
    InlineTypeHolder subTi(TypeKind::TYPE_KIND_STRUCT, 32, true, 0b1001u);
    ObjectPtr subSrc = InitHeapObj(base1 + 256, subTi.ti, 32);
    const MAddress subPay = reinterpret_cast<MAddress>(subSrc) + TYPEINFO_PTR_SIZE;
    HeapSlotAt<>(subPay + 0).StoreColoured(StoreGoodPointer(fx.obj1));
    *reinterpret_cast<uint64_t*>(subPay + 8) = 0xCC01ULL;
    *reinterpret_cast<uint64_t*>(subPay + 16) = 0xCC02ULL;
    HeapSlotAt<>(subPay + 24).StoreColoured(StoreGoodPointer(fx.obj0));

    HeapSlotAt<>(dPay + 16).StoreColoured(StoreBadPointer(fx.obj0));
    HeapSlotAt<>(dPay + 40).StoreColoured(StoreBadPointer(fx.obj1));
    ResetStoreBarrierBuffer();
    CJ_MCC_WriteGeneric(dst, reinterpret_cast<void*>(dPay + 16), subSrc, 32);
    GC_EXPECT_EQ(PendingStoreBarriers(), 2u);
    GC_EXPECT_TRUE(to_object(HeapSlotAt<>(dPay + 16).GetTargetObject()) == fx.obj1);
    GC_EXPECT_EQ(*reinterpret_cast<uint64_t*>(dPay + 24), 0xCC01ULL);
    GC_EXPECT_EQ(*reinterpret_cast<uint64_t*>(dPay + 32), 0xCC02ULL);
    GC_EXPECT_TRUE(to_object(HeapSlotAt<>(dPay + 40).GetTargetObject()) == fx.obj0);
}

GC_TEST(GenericRw, LargeStdGCTibFallback)
{
    GcHeapFixture fx;
    fx.region0()->reset(PageAge::old);
    fx.region1()->reset(PageAge::eden);
    GenericMutatorScope scope;

    // 66 words = 528 bytes (> 63 words inline limit), uses StdGCTib*
    constexpr size_t kWords = 66;
    constexpr size_t kSize = kWords * 8;
    constexpr uint32_t kBitmapBytes = 9; // 72 bits >= 66 words
    std::vector<uint8_t> stdTibBuf(sizeof(StdGCTib) + kBitmapBytes, 0);
    auto* stdTib = reinterpret_cast<StdGCTib*>(stdTibBuf.data());
    stdTib->nBitmapWords = kBitmapBytes;
    // Set refs at words 0, 10, 64, 65
    stdTib->bitmapWords[0] = 0x01u; // word 0
    stdTib->bitmapWords[1] = 0x04u; // word 10
    stdTib->bitmapWords[8] = 0x03u; // words 64 and 65

    alignas(TypeInfo) unsigned char tiStorage[sizeof(TypeInfo)]{};
    auto* largeTi = reinterpret_cast<TypeInfo*>(tiStorage);
    largeTi->SetType(static_cast<I8>(TypeKind::TYPE_KIND_STRUCT));
    largeTi->SetInstanceSize(kSize);
    largeTi->SetFlag(0);
    GCTib tib{};
    tib.gctib = stdTib;
    GC_EXPECT_TRUE(!tib.IsGCTibWord());
    largeTi->SetGCTib(tib);
    largeTi->SetFlagHasRefField();
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(
        reinterpret_cast<uintptr_t>(tiStorage), sizeof(tiStorage));

    const MAddress base0 = fx.region0()->GetRegionStart() + 2048;
    const MAddress base1 = fx.region1()->GetRegionStart() + 2048;
    ObjectPtr dst = InitHeapObj(base0, largeTi, kSize);
    ObjectPtr src = InitHeapObj(base1, largeTi, kSize);
    const MAddress dPay = reinterpret_cast<MAddress>(dst) + TYPEINFO_PTR_SIZE;
    const MAddress sPay = reinterpret_cast<MAddress>(src) + TYPEINFO_PTR_SIZE;

    auto isRefWord = [](size_t w) { return w == 0 || w == 10 || w == 64 || w == 65; };
    for (size_t w = 0; w < kWords; ++w) {
        if (isRefWord(w)) {
            HeapSlotAt<>(sPay + w * 8).StoreColoured(StoreGoodPointer((w >= 64) ? fx.obj1 : fx.obj0));
            HeapSlotAt<>(dPay + w * 8).StoreColoured(StoreBadPointer(fx.obj0));
        } else {
            *reinterpret_cast<uint64_t*>(sPay + w * 8) = 0x55000000ULL + w;
        }
    }

    ResetStoreBarrierBuffer();
    CJ_MCC_AssignGeneric(dst, src, largeTi);
    GC_EXPECT_EQ(PendingStoreBarriers(), 4u);
    for (size_t w = 0; w < kWords; ++w) {
        if (isRefWord(w)) {
            BaseObject* expected = (w >= 64) ? fx.obj1 : fx.obj0;
            GC_EXPECT_TRUE(to_object(HeapSlotAt<>(dPay + w * 8).GetTargetObject()) == expected);
            GC_EXPECT_TRUE(ZPointer::is_store_good(HeapSlotAt<>(dPay + w * 8).GetFieldValue()));
        } else {
            GC_EXPECT_EQ(*reinterpret_cast<uint64_t*>(dPay + w * 8), 0x55000000ULL + w);
        }
    }

    std::array<uint64_t, kWords> nativeOut{};
    CJ_MCC_ReadGenericPayload(nativeOut.data(), dst, kSize);
    GC_EXPECT_EQ(nativeOut[0], reinterpret_cast<uintptr_t>(fx.obj0));
    GC_EXPECT_EQ(nativeOut[10], reinterpret_cast<uintptr_t>(fx.obj0));
    GC_EXPECT_EQ(nativeOut[64], reinterpret_cast<uintptr_t>(fx.obj1));
    GC_EXPECT_EQ(nativeOut[65], reinterpret_cast<uintptr_t>(fx.obj1));
    GC_EXPECT_EQ(nativeOut[33], 0x55000000ULL + 33u);
}

GC_TEST(GenericRw, RawArrayStructElementReadWrite)
{
    GcHeapFixture fx;
    fx.region0()->reset(PageAge::old);
    fx.region1()->reset(PageAge::eden);
    GenericMutatorScope scope;

    InlineTypeHolder elemTi(TypeKind::TYPE_KIND_STRUCT, 16, true, 1u); // {ref, prim}
    alignas(TypeInfo) unsigned char arrTiStorage[sizeof(TypeInfo)]{};
    auto* arrTi = reinterpret_cast<TypeInfo*>(arrTiStorage);
    arrTi->SetType(static_cast<I8>(TypeKind::TYPE_KIND_RAWARRAY));
    arrTi->SetComponentTypeInfo(elemTi.ti);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(
        reinterpret_cast<uintptr_t>(arrTiStorage), sizeof(arrTiStorage));

    const MAddress arrAddr = fx.region0()->GetRegionStart() + 1024;
    auto* arr = reinterpret_cast<MArray*>(arrAddr);
    arr->SetClassInfo(arrTi);
    arr->SetLength(3);
    const MAddress content = arrAddr + MArray::GetContentOffset();

    // Initialize all 3 elements
    for (size_t i = 0; i < 3; ++i) {
        HeapSlotAt<>(content + i * 16).StoreColoured(StoreBadPointer(fx.obj0));
        *reinterpret_cast<uint64_t*>(content + i * 16 + 8) = 0x100u + i;
    }

    ObjectPtr srcBox = InitHeapObj(fx.region1()->GetRegionStart() + 1024, elemTi.ti, 16);
    const MAddress srcPay = reinterpret_cast<MAddress>(srcBox) + TYPEINFO_PTR_SIZE;
    HeapSlotAt<>(srcPay).StoreColoured(StoreGoodPointer(fx.obj1));
    *reinterpret_cast<uint64_t*>(srcPay + 8) = 0x9999ULL;

    // Write element 1 via CJ_MCC_WriteGeneric
    ResetStoreBarrierBuffer();
    CJ_MCC_WriteGeneric(arr, reinterpret_cast<void*>(content + 16), srcBox, 16);
    GC_EXPECT_EQ(PendingStoreBarriers(), 1u);
    GC_EXPECT_TRUE(to_object(HeapSlotAt<>(content + 16).GetTargetObject()) == fx.obj1);
    GC_EXPECT_EQ(*reinterpret_cast<uint64_t*>(content + 24), 0x9999ULL);
    // Neighbors untouched
    GC_EXPECT_EQ(raw(HeapSlotAt<>(content).GetFieldValue()), raw(StoreBadPointer(fx.obj0)));
    GC_EXPECT_EQ(*reinterpret_cast<uint64_t*>(content + 8), 0x100u);
    GC_EXPECT_EQ(raw(HeapSlotAt<>(content + 32).GetFieldValue()), raw(StoreBadPointer(fx.obj0)));
    GC_EXPECT_EQ(*reinterpret_cast<uint64_t*>(content + 40), 0x102u);

    // Read element 1 into stack box via CJ_MCC_ReadGeneric
    alignas(8) uint64_t stackOut[3] = { reinterpret_cast<uintptr_t>(elemTi.ti), 0, 0 };
    CJ_MCC_ReadGeneric(reinterpret_cast<ObjectPtr>(stackOut), arr, reinterpret_cast<void*>(content + 16), 16);
    GC_EXPECT_EQ(stackOut[1], reinterpret_cast<uintptr_t>(fx.obj1));
    GC_EXPECT_EQ(stackOut[2], 0x9999ULL);
}

GC_TEST(GenericRw, OverlappingAndSelfAssign)
{
    GcHeapFixture fx;
    fx.region0()->reset(PageAge::old);
    GenericMutatorScope scope;

    // 4-word all-ref object so overlapping shifts of 3-word slices (24B) are valid ref slots
    InlineTypeHolder fourRefTi(TypeKind::TYPE_KIND_STRUCT, 32, true, 0b1111u);
    const MAddress base0 = fx.region0()->GetRegionStart() + 1024;
    ObjectPtr obj = InitHeapObj(base0, fourRefTi.ti, 32);
    const MAddress pay = reinterpret_cast<MAddress>(obj) + TYPEINFO_PTR_SIZE;

    // Self-assign is safe no-op
    HeapSlotAt<>(pay + 0).StoreColoured(StoreGoodPointer(fx.obj0));
    HeapSlotAt<>(pay + 8).StoreColoured(StoreGoodPointer(fx.obj1));
    HeapSlotAt<>(pay + 16).StoreColoured(StoreGoodPointer(fx.obj0));
    HeapSlotAt<>(pay + 24).StoreColoured(StoreGoodPointer(fx.obj1));
    CJ_MCC_AssignGeneric(obj, obj, fourRefTi.ti);
    GC_EXPECT_TRUE(to_object(HeapSlotAt<>(pay + 0).GetTargetObject()) == fx.obj0);
    GC_EXPECT_TRUE(to_object(HeapSlotAt<>(pay + 8).GetTargetObject()) == fx.obj1);
    GC_EXPECT_TRUE(to_object(HeapSlotAt<>(pay + 16).GetTargetObject()) == fx.obj0);
    GC_EXPECT_TRUE(to_object(HeapSlotAt<>(pay + 24).GetTargetObject()) == fx.obj1);

    // Overlapping right shift: copy words [0, 1, 2] -> [1, 2, 3] (src < dst, overlap = 16B)
    // Put distinct pattern: [obj0, obj1, nullptr, obj0] -> after right shift: [obj0, obj0, obj1, nullptr]
    HeapSlotAt<>(pay + 0).StoreColoured(StoreGoodPointer(fx.obj0));
    HeapSlotAt<>(pay + 8).StoreColoured(StoreGoodPointer(fx.obj1));
    HeapSlotAt<>(pay + 16).StoreColoured(ZAddress::store_good(zaddress::null));
    HeapSlotAt<>(pay + 24).StoreColoured(StoreBadPointer(fx.obj0));
    ResetStoreBarrierBuffer();
    CJ_MCC_WriteGeneric(obj, reinterpret_cast<void*>(pay + 8), obj, 24);
    GC_EXPECT_EQ(PendingStoreBarriers(), 1u);
    GC_EXPECT_TRUE(to_object(HeapSlotAt<>(pay + 0).GetTargetObject()) == fx.obj0);
    GC_EXPECT_TRUE(to_object(HeapSlotAt<>(pay + 8).GetTargetObject()) == fx.obj0);
    GC_EXPECT_TRUE(to_object(HeapSlotAt<>(pay + 16).GetTargetObject()) == fx.obj1);
    GC_EXPECT_TRUE(to_object(HeapSlotAt<>(pay + 24).GetTargetObject()) == nullptr);

    // Overlapping left shift via copy_inline_bitmap: copy words [1, 2, 3] -> [0, 1, 2]
    // Before: [obj0, obj0, obj1, nullptr] -> after: [obj0, obj1, nullptr, nullptr]
    ZValueCopy::copy_inline_bitmap<ValuePayload::Kind::Heap, ValuePayload::Kind::Heap>(
        reinterpret_cast<std::byte*>(pay), reinterpret_cast<std::byte*>(pay + 8), 24, 0b111u, 0);
    GC_EXPECT_TRUE(to_object(HeapSlotAt<>(pay + 0).GetTargetObject()) == fx.obj0);
    GC_EXPECT_TRUE(to_object(HeapSlotAt<>(pay + 8).GetTargetObject()) == fx.obj1);
    GC_EXPECT_TRUE(to_object(HeapSlotAt<>(pay + 16).GetTargetObject()) == nullptr);
}

GC_TEST(GenericRw, BadColorRelocationHealing)
{
    GcHeapFixture fx;
    fx.region0()->reset(PageAge::old);
    fx.region1()->reset(PageAge::eden);
    GenericMutatorScope scope;

    // Install real forwarding table entry on region0: fx.obj0 -> relocatedTarget (fx.obj1)
    fx.InstallPageOwner(fx.region0());
    ZGeneration* generation = fx.region0()->generation();
    ZForwarding* forwarding = generation->forwarding(to_zaddress_unsafe(fx.region0()->GetRegionStart()));
    GC_EXPECT_TRUE(forwarding != nullptr);
    const MAddress relocatedTarget = reinterpret_cast<MAddress>(fx.obj1);
    ForwardingCursor cursor = 0;
    (void)forwarding->find(to_zaddress_unsafe(reinterpret_cast<MAddress>(fx.obj0)), &cursor);
    GC_EXPECT_EQ(
        untype(forwarding->insert(to_zaddress(reinterpret_cast<MAddress>(fx.obj0)),
                                  to_zaddress(relocatedTarget), &cursor)),
        relocatedTarget);

    const zpointer badRef = RemapBadPointer(fx.obj0, generation);
    GC_EXPECT_TRUE(!ZPointer::is_load_good_or_null(badRef));

    const MAddress base1 = fx.region1()->GetRegionStart() + 1024;

    // Test healing across 1-word {ref}, 2-word {ref, prim}, 2-word {prim, ref}, and 4-word inline struct
    for (uint64_t mask : { uint64_t(1), uint64_t(2), uint64_t(3), uint64_t(0b1010u) }) {
        const size_t sz = (mask == 0b1010u) ? 32 : (mask == 1 ? 8 : 16);
        InlineTypeHolder shapeTi(TypeKind::TYPE_KIND_STRUCT, static_cast<uint32_t>(sz), true, mask);
        ObjectPtr src = InitHeapObj(base1, shapeTi.ti, sz);
        ObjectPtr dst = InitHeapObj(base1 + 128, shapeTi.ti, sz);
        const MAddress sPay = reinterpret_cast<MAddress>(src) + TYPEINFO_PTR_SIZE;
        const MAddress dPay = reinterpret_cast<MAddress>(dst) + TYPEINFO_PTR_SIZE;

        for (size_t w = 0; w < sz / 8; ++w) {
            if ((mask >> w) & 1u) {
                HeapSlotAt<>(sPay + w * 8).StoreColoured(badRef);
                HeapSlotAt<>(dPay + w * 8).StoreColoured(ZAddress::store_good(zaddress::null));
            } else {
                *reinterpret_cast<uint64_t*>(sPay + w * 8) = 0x7770u + w;
            }
        }

        CJ_MCC_AssignGeneric(dst, src, shapeTi.ti);
        for (size_t w = 0; w < sz / 8; ++w) {
            if ((mask >> w) & 1u) {
                // Destination has relocated target with store-good color
                GC_EXPECT_TRUE(to_object(HeapSlotAt<>(dPay + w * 8).GetTargetObject()) == fx.obj1);
                GC_EXPECT_TRUE(ZPointer::is_store_good(HeapSlotAt<>(dPay + w * 8).GetFieldValue()));
                // Source slot was self-healed to load-good pointing at relocated target
                const zpointer healedSrc = HeapSlotAt<>(sPay + w * 8).GetFieldValue();
                GC_EXPECT_TRUE(ZPointer::is_load_good_or_null(healedSrc));
                GC_EXPECT_TRUE(to_object(HeapSlotAt<>(sPay + w * 8).GetTargetObject()) == fx.obj1);
            } else {
                GC_EXPECT_EQ(*reinterpret_cast<uint64_t*>(dPay + w * 8), 0x7770u + w);
            }
        }

        // Also test ReadGenericPayload healing into uncolored stack buffer
        for (size_t w = 0; w < sz / 8; ++w) {
            if ((mask >> w) & 1u) {
                HeapSlotAt<>(sPay + w * 8).StoreColoured(badRef);
            }
        }
        alignas(8) uint64_t stackOut[4] = {};
        CJ_MCC_ReadGenericPayload(stackOut, src, sz);
        for (size_t w = 0; w < sz / 8; ++w) {
            if ((mask >> w) & 1u) {
                GC_EXPECT_EQ(stackOut[w], relocatedTarget);
                GC_EXPECT_TRUE(ZPointer::is_load_good_or_null(HeapSlotAt<>(sPay + w * 8).GetFieldValue()));
            } else {
                GC_EXPECT_EQ(stackOut[w], 0x7770u + w);
            }
        }
    }
}

GC_TEST(GenericRw, StructFieldAndGlobalReadWrite)
{
    GcHeapFixture fx;
    fx.region0()->reset(PageAge::old);
    GenericMutatorScope scope;

    // 2-word {ref, prim} struct via MCC_WriteStructField & CJ_MCC_ReadStructField
    GCTib pairTib{};
    pairTib.tag = SIGN_BIT | 1u;
    const MAddress heapField = fx.region0()->GetRegionStart() + 1536;
    HeapSlotAt<>(heapField).StoreColoured(StoreBadPointer(fx.obj0));
    *reinterpret_cast<uint64_t*>(heapField + 8) = 0;

    alignas(8) uint64_t srcLocal[2] = { reinterpret_cast<uintptr_t>(fx.obj1), 0x123456789ABCDEF0ULL };
    ResetStoreBarrierBuffer();
    MCC_WriteStructField(fx.obj0, heapField, 16, reinterpret_cast<MAddress>(srcLocal), 16, pairTib);
    GC_EXPECT_EQ(PendingStoreBarriers(), 1u);
    GC_EXPECT_TRUE(to_object(HeapSlotAt<>(heapField).GetTargetObject()) == fx.obj1);
    GC_EXPECT_EQ(*reinterpret_cast<uint64_t*>(heapField + 8), 0x123456789ABCDEF0ULL);

    alignas(8) uint64_t dstLocal[2] = { 0, 0 };
    CJ_MCC_ReadStructField(reinterpret_cast<MAddress>(dstLocal), fx.obj0, heapField, 16, pairTib);
    GC_EXPECT_EQ(dstLocal[0], reinterpret_cast<uintptr_t>(fx.obj1));
    GC_EXPECT_EQ(dstLocal[1], 0x123456789ABCDEF0ULL);

#if !defined(__aarch64__) || defined(__ANDROID__)
    // Global struct read via CJ_MCC_ReadGeneric (basePtr bit 0 = 1 marks global struct)
    alignas(8) uint64_t globalStorage[2] = { raw(StoreGoodPointer(fx.obj1)), 0xFEDCBA9876543210ULL };
    InlineTypeHolder pairTi(TypeKind::TYPE_KIND_STRUCT, 16, true, 1u);
    ObjectPtr heapDst = InitHeapObj(fx.region0()->GetRegionStart() + 1600, pairTi.ti, 16);
    const MAddress dPay = reinterpret_cast<MAddress>(heapDst) + TYPEINFO_PTR_SIZE;
    HeapSlotAt<>(dPay).StoreColoured(StoreBadPointer(fx.obj0));

    ResetStoreBarrierBuffer();
    CJ_MCC_ReadGeneric(heapDst, reinterpret_cast<ObjectPtr>(uintptr_t(1)), globalStorage, 16);
    GC_EXPECT_EQ(PendingStoreBarriers(), 1u);
    GC_EXPECT_TRUE(to_object(HeapSlotAt<>(dPay).GetTargetObject()) == fx.obj1);
    GC_EXPECT_EQ(*reinterpret_cast<uint64_t*>(dPay + 8), 0xFEDCBA9876543210ULL);
#endif
}
