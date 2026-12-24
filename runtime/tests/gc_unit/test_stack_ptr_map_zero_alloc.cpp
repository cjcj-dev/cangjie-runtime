// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
//
// Verifies Wave 2 Track L2 Runtime ABI invariants:
// 1. Fixed 16-bit colored-pointer shift across all 4 Remapped phases and
//    ZAddressOffsetBits=44 boundary, plus g_cjFixedLoadShift16 / g_cjLoadShift
//    exports (ZGC zAddress_aarch64.inline.hpp:33-35).
// 2. Zero-allocation StackPtrMap::VisitAllStackPointerRegs / VisitAllStackPointerSlots
//    covering both gc*Root and stackPtr*Root without pushing to rootsList, and
//    ZStackWatermark closing distant frames referenced solely via gcRegRoot.

#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <string>
#if defined(__linux__)
#include <malloc.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "Cangjie.h"
#include "CangjieRuntime.h"
#include "Common/BaseObject.h"
#include "Heap/z/zAddress.hpp"
#include "Heap/z/zStackWatermark.hpp"
#include "Loader/ElfUnloadQuiescence.h"
#include "Mutator/Mutator.h"
#include "Mutator/ThreadLocal.h"
#include "ObjectModel/MClass.h"
#include "ObjectModel/RefField.h"
#include "StackMap/StackMap.h"
#include "TypeInfoManager.h"
#include "gc_heap_fixture.hpp"
#include "gc_unittest.hpp"
#include "gc_managed_code_fixture.hpp"
#include "stack_map_config_scope.hpp"

extern "C" void MCC_WriteRefField(MapleRuntime::ObjectPtr, MapleRuntime::ObjectPtr, MapleRuntime::RefField<false>*);
extern "C" MapleRuntime::ObjectPtr CJ_MCC_ReadRefField(MapleRuntime::ObjectPtr, MapleRuntime::RefField<false>*);
extern "C" void CJ_MCC_HandleSafepoint();
#if defined(__linux__) && defined(__x86_64__)
extern "C" uint32_t unwindPCForReturnSafepointHandlerStub;
extern "C" void CJ_MCC_C2NStub(...);
#endif

using namespace MapleRuntime;
using namespace MapleRuntime::GcUnit;

namespace {
thread_local bool g_countWatermarkNew = false;
thread_local size_t g_watermarkTargetSize = 0;
thread_local size_t g_watermarkLastSize = 0;
thread_local size_t g_watermarkNewCalls = 0;
} // namespace

#if defined(__linux__) && defined(__x86_64__)
__attribute__((visibility("default"))) void* operator new(std::size_t size)
{
    if (g_countWatermarkNew) {
        g_watermarkLastSize = size;
        if (g_watermarkTargetSize == 0 || size == g_watermarkTargetSize) {
            ++g_watermarkNewCalls;
        }
    }
    void* ptr = std::malloc(size == 0 ? 1 : size);
    if (ptr == nullptr) {
        throw std::bad_alloc();
    }
    return ptr;
}

__attribute__((visibility("default"))) void operator delete(void* ptr) noexcept
{
    std::free(ptr);
}

__attribute__((visibility("default"))) void operator delete(void* ptr, std::size_t) noexcept
{
    std::free(ptr);
}
#endif

namespace {

// Standalone GC operations have no running mutator rendezvous.
struct ScopedGCThreadType {
    ThreadType saved = ThreadLocal::GetThreadType();
    ScopedGCThreadType() { ThreadLocal::SetThreadType(ThreadType::GC_THREAD); }
    ~ScopedGCThreadType() { ThreadLocal::SetThreadType(saved); }
};

#if defined(__x86_64__)
struct MapBits {
    U8 data[256] {};
    U32 bit = 0;
    void Put(U64 value, U32 width)
    {
        for (U32 i = 0; i < width; ++i, ++bit) {
            data[bit / 8] |= static_cast<U8>(((value >> i) & 1u) << (bit % 8));
        }
    }
    void Var(U32 value)
    {
        if (value <= 11) {
            Put(value, 4);
        } else {
            Put(12, 4);
            Put(value, 8);
        }
    }
};

struct WatermarkDescriptor {
    uint32_t* pc; // synthetic managed start PC (GcUnitManagedCode::LinkSyntheticManagedCode)
    int32_t stackMapOffset;
    uint32_t rest[6];
    uint32_t returnPollFlag;
    uint8_t bits[256];
};

constexpr unsigned kStubSavedGprs[] = {0, 3, 2, 1, 5, 4, 7, 8, 9, 10, 11, 12, 13, 14, 15};

uintptr_t* StubSavedSlot(uintptr_t* fp, unsigned reg)
{
    for (unsigned i = 0; i < 15; ++i) {
        if (kStubSavedGprs[i] == reg) {
            return fp - 1 - i;
        }
    }
    return nullptr;
}

enum class SenderRoot { GcRegister, StackRegister, DerivedSlot, None };

struct GcRegOnlyWatermarkChain {
    ScopedGCThreadType gcThreadScope;
    static WatermarkDescriptor descStorage;
    alignas(16) uintptr_t frames[14][64] {};
    alignas(16) unsigned char scalarTypeStorage[sizeof(TypeInfo)] {};
    GcUnit::StackMapConfigScope mapConfig;
    uint32_t savedEpoch = *ZPointerStoreGoodMaskLowOrderBitsAddr;
    Mutator owner;
    Mutator* savedMutator = ThreadLocal::GetThreadLocalData()->mutator;
    uintptr_t target = 0;

    explicit GcRegOnlyWatermarkChain(SenderRoot root = SenderRoot::GcRegister, U32 flags = 1,
                                     StackGrowConfig grow = StackGrowConfig::STACK_GROW_ON)
        : mapConfig(grow)
    {
        std::memset(&descStorage, 0, sizeof(descStorage));
        descStorage.returnPollFlag = flags;
        ThreadLocal::GetThreadLocalData()->SetMutator(&owner);
        descStorage.stackMapOffset = static_cast<int32_t>(
            reinterpret_cast<char*>(descStorage.bits) -
            reinterpret_cast<char*>(&descStorage.stackMapOffset));

        // PC 4 is an ordinary caller with a slot at fp-16. PC 16 is the
        // stub sender. Its null base at fp-16 has a derived word at fp-24.
        MapBits bits;
        bits.Var(0); bits.Var(0); bits.Var(0); // prologue
        bits.Var(2); bits.Var(1); bits.Var(2); bits.Var(0); bits.Var(1);
        if (CangjieRuntime::HasStackPointerMap()) { bits.Var(1); bits.Var(0); }
        bits.Var(0); // padding
        for (U32 pc : {4u, 16u}) {
            bits.Put(pc, 32);
            bits.Put(pc == 16 && root == SenderRoot::GcRegister, 1);
            bits.Put(1, 2);
            bits.Put(pc == 16 && root == SenderRoot::DerivedSlot, 1);
            if (CangjieRuntime::HasStackPointerMap()) {
                bits.Put(pc == 16 && root == SenderRoot::StackRegister, 1);
            }
        }
        const auto reg = root == SenderRoot::StackRegister ? Register::RBX : Register::R13;
        bits.Var(1); bits.Var(16); bits.Put(1u << reg, 16);
        bits.Var(2); bits.Var(8); bits.Var(1);
        bits.Put(0xf0, 8); bits.Put(1, 1);
        bits.Put(0xe8, 8); bits.Put(1, 1);
        bits.Var(0); bits.Var(0); // line table
        bits.Var(1); bits.Put(0, 1); bits.Put(2, 2); // derived slot index 2
        std::memcpy(descStorage.bits, bits.data, sizeof(descStorage.bits));
        descStorage.pc = GcUnitManagedCode::LinkSyntheticManagedCode(&descStorage.stackMapOffset);

        for (unsigned i = 1; i < 14; ++i) {
            frames[i][56] = i + 1 < 14 ? reinterpret_cast<uintptr_t>(&frames[i + 1][56]) : 0;
            // Caller frames sit at PC offset 4 (ordinary call, regIdx=0).
            frames[i][57] = reinterpret_cast<uintptr_t>(descStorage.pc + 1);
        }

        // Place a valid headered stack object with ZERO reference fields at frames[8][54],
        // so VisitHeapRootSlots expands 0 fields and leaves pendingFields empty.
        std::memset(scalarTypeStorage, 0, sizeof(scalarTypeStorage));
        auto* scalarType = reinterpret_cast<TypeInfo*>(scalarTypeStorage);
        scalarType->SetType(TypeKind::TYPE_KIND_CLASS);
        scalarType->SetFlag(0);
        scalarType->SetInstanceSize(sizeof(uintptr_t));
        scalarType->SetGCTib(GCTib { 0 });
        TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(
            reinterpret_cast<uintptr_t>(scalarTypeStorage), sizeof(scalarTypeStorage));
        frames[8][54] = reinterpret_cast<uintptr_t>(scalarType);
        target = reinterpret_cast<uintptr_t>(&frames[8][54]);

        // Default to a full-save safepoint. With no sender root, use the ordinary
        // call at PC 4 instead of the row for the selected root at PC 16.
        const auto* stubBytes = reinterpret_cast<const uint8_t*>(&CJ_MCC_HandleSafepoint);
        const uint32_t* safepointUnwindPC = nullptr;
        for (size_t off = 0; off < 512; ++off) {
            MachineFrame probe;
            probe.SetIP(reinterpret_cast<const uint32_t*>(stubBytes + off));
            if (probe.IsSafepointHandlerStubFrame()) {
                safepointUnwindPC = reinterpret_cast<const uint32_t*>(stubBytes + off);
                break;
            }
        }
        GC_EXPECT_TRUE(safepointUnwindPC != nullptr);

        auto* stub = &frames[0][56];
        stub[0] = reinterpret_cast<uintptr_t>(&frames[1][56]);
        stub[1] = reinterpret_cast<uintptr_t>(root == SenderRoot::None ? descStorage.pc + 1 : descStorage.pc + 4);
        *StubSavedSlot(stub, Register::R10) = reinterpret_cast<uintptr_t>(descStorage.pc);
        *StubSavedSlot(stub, Register::R11) = reinterpret_cast<uintptr_t>(descStorage.pc + 1);
        if (root == SenderRoot::DerivedSlot) {
            frames[1][53] = target;
        } else if (root != SenderRoot::None) {
            *StubSavedSlot(stub, reg) = target;
        }
        auto& context = owner.GetUnwindContext();
        context.frameInfo.mFrame.SetFA(reinterpret_cast<FrameAddress*>(stub));
        context.frameInfo.mFrame.SetIP(safepointUnwindPC);
        context.frameInfo.mFrame.SetSP(reinterpret_cast<uintptr_t>(&frames[0][1]));
        context.SetUnwindContextStatus(UnwindContextStatus::RISKY);
        owner.SetManagedContext(true);
        owner.SetStackTopAddr(reinterpret_cast<uintptr_t>(frames));
        owner.SetStackSize(sizeof(frames));
        // Verify precondition: target is classified as a headered 0-ref stack object so
        // VisitHeapRootSlots emits 0 slots and leaves pendingFields empty.
        RootSlot probeRoot;
        std::memcpy(&probeRoot, &target, sizeof(target));
        size_t expandedSlots = 0;
        owner.VisitHeapRootSlots(probeRoot, [&](ObjectRef&) { ++expandedSlots; });
        GC_EXPECT_EQ(expandedSlots, size_t(0));
        *ZPointerStoreGoodMaskLowOrderBitsAddr = savedEpoch == 7 ? 8 : 7;
    }

    uintptr_t Walk()
    {
        StackWatermarkSet::on_safepoint(owner);
        GC_EXPECT_FALSE(owner.GetStackWatermark().IsDone());
        return owner.GetStackWatermark().last_processed_raw();
    }

    ~GcRegOnlyWatermarkChain()
    {
        TypeInfoManager::GetTypeInfoManager().ForgetTypeInfoImage(
            reinterpret_cast<uintptr_t>(scalarTypeStorage), sizeof(scalarTypeStorage));
        ThreadLocal::GetThreadLocalData()->SetMutator(savedMutator);
        *ZPointerStoreGoodMaskLowOrderBitsAddr = savedEpoch;
    }
};
WatermarkDescriptor GcRegOnlyWatermarkChain::descStorage;
#endif // __x86_64__

struct ZAddressGlobalsGuard {
    size_t offsetBits = ZAddressOffsetBits;
    size_t offsetMax = ZAddressOffsetMax;
    uintptr_t offsetMask = ZAddressOffsetMask;
    uintptr_t heapBaseShift = ZAddressHeapBaseShift;
    uintptr_t heapBase = ZAddressHeapBase;
    uintptr_t loadGood = g_cjLoadGoodMask;
    uintptr_t loadBad = g_cjLoadBadMask;
    uintptr_t markGood = g_cjMarkGoodMask;
    uintptr_t markBad = g_cjMarkBadMask;
    uintptr_t storeGood = g_cjStoreGoodMask;
    uintptr_t storeBad = g_cjStoreBadMask;
    size_t loadShift = g_cjLoadShift;

    ~ZAddressGlobalsGuard()
    {
        ZAddressOffsetBits = offsetBits;
        ZAddressOffsetMax = offsetMax;
        ZAddressOffsetMask = offsetMask;
        ZAddressHeapBaseShift = heapBaseShift;
        ZAddressHeapBase = heapBase;
        g_cjLoadGoodMask = loadGood;
        g_cjLoadBadMask = loadBad;
        g_cjMarkGoodMask = markGood;
        g_cjMarkBadMask = markBad;
        g_cjStoreGoodMask = storeGood;
        g_cjStoreBadMask = storeBad;
        g_cjLoadShift = loadShift;
    }
};

} // namespace

GC_TEST(FixedLoadShift16ABI, ProductSymbolsAndAllFourRemapPhases)
{
    GC_EXPECT_EQ(g_cjFixedLoadShift16, 16u);
    GC_EXPECT_EQ(g_cjLoadShift, 16u);

    GcHeapFixture fixture;
    ScopedGCThreadType gcThreadScope;
    auto* heapField = &fixture.obj1->GetRefField(sizeof(BaseObject));
    GC_EXPECT_TRUE(Heap::IsHeapAddress(heapField));
    new (heapField) RefField<false>(color_null());
    const uintptr_t expectedAddr = reinterpret_cast<uintptr_t>(fixture.obj0);

    for (int oldPhase = 0; oldPhase < 2; ++oldPhase) {
        for (int youngPhase = 0; youngPhase < 2; ++youngPhase) {
            GC_EXPECT_EQ(g_cjLoadShift, 16u);
            GC_EXPECT_EQ(g_cjFixedLoadShift16, 16u);
            GC_EXPECT_EQ(ZPointer::load_shift_lookup(ZPointerLoadGoodMask), 16);

            // Reuse the slot so the next store processes the previous phase's colour.
            MCC_WriteRefField(fixture.obj0, fixture.obj1, heapField);
            const zpointer written = heapField->GetFieldValue();
            const uintptr_t rawWord = raw(written);
            GC_EXPECT_TRUE(is_valid(written));
            GC_EXPECT_TRUE(ZPointer::is_store_good(written));
            GC_EXPECT_EQ(rawWord >> 16, expectedAddr);
            GC_EXPECT_EQ(rawWord & ~ZPointerAllMetadataMask, expectedAddr << 16);
            GC_EXPECT_TRUE(CJ_MCC_ReadRefField(fixture.obj1, heapField) == fixture.obj0);

            ZGlobalsPointers::flip_young_relocate_start();
            GC_EXPECT_EQ(g_cjLoadShift, 16u);
            GC_EXPECT_TRUE(ZPointer::is_load_bad(written));
            GC_EXPECT_EQ(raw(ZPointer::uncolor_unsafe(written)), expectedAddr);
        }
        ZGlobalsPointers::flip_old_relocate_start();
    }
}

GC_TEST(FixedLoadShift16ABI, OffsetBits44BoundaryAllFourPhases)
{
    ZGlobalsPointers::initialize();
    ZAddressGlobalsGuard guard;

    ZAddressOffsetBits = 44;
    ZAddressOffsetMax = uintptr_t(1) << 44;
    ZAddressOffsetMask = ZAddressOffsetMax - 1;
    ZAddressHeapBaseShift = 44;
    ZAddressHeapBase = uintptr_t(1) << 44;

    const uintptr_t remapPhases[4] = {
        ZPointerRemapped00,
        ZPointerRemapped01,
        ZPointerRemapped10,
        ZPointerRemapped11,
    };
    const uintptr_t offsets[4] = { 0, 8, 0x1000, ZAddressOffsetMax - 8 };

    for (size_t p = 0; p < 4; ++p) {
        const uintptr_t loadGood = ZPointer::remap_bits(remapPhases[p]);
        const uintptr_t storeGood = loadGood | ZPointerMarkedYoung0 | ZPointerMarkedOld0 | ZPointerRemembered0;
        g_cjLoadGoodMask = loadGood;
        g_cjLoadBadMask = loadGood ^ ZPointerLoadMetadataMask;
        g_cjStoreGoodMask = storeGood;
        g_cjStoreBadMask = storeGood ^ ZPointerStoreMetadataMask;

        for (size_t i = 0; i < 4; ++i) {
            const zaddress addr = to_zaddress(ZAddressHeapBase | offsets[i]);
            const zpointer colored = ZAddress::color(addr, storeGood);
            GC_EXPECT_TRUE(is_valid(colored));
            GC_EXPECT_EQ(raw(colored), (raw(addr) << 16) | storeGood);
            GC_EXPECT_EQ(raw(ZPointer::uncolor(colored)), raw(addr));
        }
    }
}

#if defined(__x86_64__)
// Both tests use only synthetic stack maps. mallinfo2 counts the whole
// process, including TLS allocations by concurrently starting GC threads.
GC_COMPONENT_TEST(StackPtrMapZeroAlloc, VisitAllStackPointerRegsCoversBothAndZeroAlloc)
{
    MapBits regs;
    regs.Var(2); regs.Var(16);
    regs.Put(1u << Register::RBX, 16);
    regs.Put(1u << Register::R12, 16);
    RegTable regTable(regs.data, 0);

    MapBits slots;
    slots.Var(0); slots.Var(0); slots.Var(0);
    SlotTable slotTable(slots.data, 0, 0);

    IdxSet idx;
    idx.regIdx = 1;       // RBX in gcRegRoot
    idx.stackRegIdx = 2;  // R12 in stackPtrRegRoot
    StackMapEntry entry(idx, regTable, slotTable, LineNumTable(), DerivedPtrTable(), 0, true);

    uintptr_t gcRegVal = 0x7fff00001000ULL;
    uintptr_t spRegVal = 0x7fff00002000ULL;
    RegSlotsMap locations;
    locations.Insert(Register::RBX, &RootSlotAt(reinterpret_cast<Uptr>(&gcRegVal)));
    locations.Insert(Register::R12, &RootSlotAt(reinterpret_cast<Uptr>(&spRegVal)));

    StackPtrMap fastMap(true, 0, entry, PrologueRegisterClosure());
    bool sawGcReg = false;
    bool sawStackReg = false;
    size_t visitCount = 0;
    StackPtrVisitor visitor = [&](ObjectRef& slot) {
        ++visitCount;
        const uintptr_t v = raw(slot.LoadPlain());
        if (v == gcRegVal) { sawGcReg = true; }
        if (v == spRegVal) { sawStackReg = true; }
    };

#if defined(__linux__) && defined(__GLIBC__)
    const size_t beforeFast = mallinfo2().uordblks;
#endif
    for (int i = 0; i < 64; ++i) {
        GC_EXPECT_TRUE(fastMap.VisitAllStackPointerRegs(visitor, locations));
    }
#if defined(__linux__) && defined(__GLIBC__)
    const size_t afterFast = mallinfo2().uordblks;
#endif
    GC_EXPECT_TRUE(sawGcReg);
    GC_EXPECT_TRUE(sawStackReg);
    GC_EXPECT_EQ(visitCount, size_t(128));
#if defined(__linux__) && defined(__GLIBC__)
    // Zero heap allocation on VisitAllStackPointerRegs.
    GC_EXPECT_EQ(afterFast, beforeFast);

    // Positive control: legacy VisitReg pushes gcRegRoot into std::list rootsList and allocates.
    StackPtrMap legacyMap(true, 0, entry, PrologueRegisterClosure());
    const size_t beforeLegacy = mallinfo2().uordblks;
    for (int i = 0; i < 64; ++i) {
        GC_EXPECT_TRUE(legacyMap.VisitReg(visitor, visitor, nullptr, locations));
    }
    const size_t afterLegacy = mallinfo2().uordblks;
    GC_EXPECT_TRUE(afterLegacy > beforeLegacy);
#endif

    // Missing gcRegRoot or stackPtrRegRoot must return false.
    RegSlotsMap missingGc;
    missingGc.Insert(Register::R12, &RootSlotAt(reinterpret_cast<Uptr>(&spRegVal)));
    GC_EXPECT_FALSE(fastMap.VisitAllStackPointerRegs(visitor, missingGc));

    RegSlotsMap missingSp;
    missingSp.Insert(Register::RBX, &RootSlotAt(reinterpret_cast<Uptr>(&gcRegVal)));
    GC_EXPECT_FALSE(fastMap.VisitAllStackPointerRegs(visitor, missingSp));
}

GC_COMPONENT_TEST(StackPtrMapZeroAlloc, VisitAllStackPointerSlotsCoversBothAndZeroAlloc)
{
    MapBits regs;
    regs.Var(0); regs.Var(0);
    RegTable regTable(regs.data, 0);

    MapBits slots;
    slots.Var(2); slots.Var(8); slots.Var(2);
    slots.Put(248, 8); slots.Put(1, 2); // entry 1: fp-8  (gcSlotRoot)
    slots.Put(240, 8); slots.Put(1, 2); // entry 2: fp-16 (stackPtrSlotRoot)
    SlotTable slotTable(slots.data, 0, 0);

    IdxSet idx;
    idx.slotIdx = 1;
    idx.stackSlotIdx = 2;
    StackMapEntry entry(idx, regTable, slotTable, LineNumTable(), DerivedPtrTable(), 0, true);

    uintptr_t frame[4] = { 0x7fff00004000ULL, 0x7fff00003000ULL, 0, 0 };
    // fp = &frame[2], so fp-8 = &frame[1] (0x7fff00003000), fp-16 = &frame[0] (0x7fff00004000).
    StackPtrMap fastMap(true, reinterpret_cast<Uptr>(&frame[2]), entry, PrologueRegisterClosure());

    bool sawGcSlot = false;
    bool sawStackSlot = false;
    size_t visitCount = 0;
    StackPtrVisitor visitor = [&](ObjectRef& slot) {
        ++visitCount;
        const uintptr_t v = raw(slot.LoadPlain());
        if (v == frame[1]) { sawGcSlot = true; }
        if (v == frame[0]) { sawStackSlot = true; }
    };

#if defined(__linux__) && defined(__GLIBC__)
    const size_t beforeFast = mallinfo2().uordblks;
#endif
    for (int i = 0; i < 64; ++i) {
        fastMap.VisitAllStackPointerSlots(visitor);
    }
#if defined(__linux__) && defined(__GLIBC__)
    const size_t afterFast = mallinfo2().uordblks;
#endif
    GC_EXPECT_TRUE(sawGcSlot);
    GC_EXPECT_TRUE(sawStackSlot);
    GC_EXPECT_EQ(visitCount, size_t(128));
#if defined(__linux__) && defined(__GLIBC__)
    // Zero heap allocation on VisitAllStackPointerSlots.
    GC_EXPECT_EQ(afterFast, beforeFast);

    // Positive control: legacy VisitSlot pushes gcSlotRoot into std::list rootsList and allocates.
    StackPtrMap legacyMap(true, reinterpret_cast<Uptr>(&frame[2]), entry, PrologueRegisterClosure());
    const size_t beforeLegacy = mallinfo2().uordblks;
    for (int i = 0; i < 64; ++i) {
        legacyMap.VisitSlot(visitor, visitor, nullptr);
    }
    const size_t afterLegacy = mallinfo2().uordblks;
    GC_EXPECT_TRUE(afterLegacy > beforeLegacy);
#endif
}

GC_TEST(StackPtrMapZeroAlloc, WatermarkClosesDistantFrameFromGcRegRoot)
{
    GcRegOnlyWatermarkChain chain;
    StackWatermarkSet::on_safepoint(chain.owner);
    const uintptr_t frontier = chain.owner.GetStackWatermark().last_processed_raw();
    const bool bounded = !chain.owner.GetStackWatermark().IsDone();
    std::fprintf(stderr, "GC_REG_WATERMARK_TARGET frontier=%p target=%p bounded=%d\n",
                 reinterpret_cast<void*>(frontier), reinterpret_cast<void*>(chain.target), bounded);
    GC_EXPECT_TRUE(frontier > chain.target);
    GC_EXPECT_TRUE(bounded);
}

#if defined(__x86_64__)
namespace {
#if defined(MRT_TESTABLE_INTERNALS)
// Red arm for the whole binary: GC_UNIT_RED_NO_RAW_SCAN=1 turns the raw
// out-pointer scan in StackWatermarkFramesIterator off. The hook exists only in
// a MRT_TESTABLE_INTERNALS product; a plain Release product always scans.
const bool g_rawScanRedArm = [] {
    if (std::getenv("GC_UNIT_RED_NO_RAW_SCAN") != nullptr) { StackWatermark::SetRawStackScanDisabledForTest(true); }
    return true;
}();
int RawScanDisabled() { return StackWatermark::rawStackScanDisabledForTest ? 1 : 0; }
#else
int RawScanDisabled() { return 0; }
#endif

// Crash C shape (LookupExprHandler$g: mov %rax,(%rbx)): the sender of the safepoint
// holds a raw addrspace(0) out-pointer into frame 8 in RBX. RBX is not in the stack
// map, R13 (the only gcRegRoot) is null, so only the raw scan can name frame 8.
void MakeRawOutPointerChain(GcRegOnlyWatermarkChain& chain, uintptr_t rbx)
{
    auto* stub = &chain.frames[0][56];
    *StubSavedSlot(stub, Register::R13) = 0;
    *StubSavedSlot(stub, Register::RBX) = rbx;
}
} // namespace

#if defined(__linux__)
GC_TEST(StackPtrMapZeroAlloc, DerivedRowsAndStackSlotsStreamPlainAndCompressedBitmaps)
{
    // Both encodings name slots 0, 62..92 and 94 below fp-8.
    for (bool compressed : {false, true}) {
        MapBits bits;
        bits.Var(1); bits.Var(8); bits.Var(compressed ? 50 : 95);
        bits.Put(0xf8, 8);
        if (compressed) {
            bits.Put(1, 1); bits.Put(1, 31); // literal
            bits.Put(0, 2); bits.Var(1); // 31 zeros
            bits.Put(2, 2); bits.Var(1); // 31 ones
            bits.Put(1, 1); bits.Put(2, 5); // partial final literal
        } else {
            bits.Put(1, 32); bits.Put(3u << 30, 32); bits.Put(0x5fffffff, 31);
        }
        StackPtrSlotTable slots(bits.data, 0, compressed ? STACKMAP_COMPRESSED_BIT : 0);
        MapBits regBits;
        regBits.Var(1); regBits.Var(16); regBits.Put(1u << Register::RBX, 16);
        RegTable regs(regBits.data, 0);
        MapBits pairs;
        pairs.Var(3);
        pairs.Put(3, 2); // belongs to a different PC
        pairs.Put(1, 2); // derived register
        pairs.Put(2, 2); // derived slots
        DerivedPtrTable derived(BitsManager(pairs.data, 0), 1, 1);
        IdxSet indices;
        indices.derivedPtrIdx = 2;
        indices.stackSlotIdx = 1;
        StackMapEntry entry(indices, regs, slots, LineNumTable(), derived, 2, true);
        uintptr_t frame[96] {};
        const auto fp = reinterpret_cast<Uptr>(frame + 96);
        RegSlotsMap locations;
        uintptr_t saved = 0;
        locations.Insert(Register::RBX, &RootSlotAt(reinterpret_cast<Uptr>(&saved)));
        HeapReferenceMap heapMap(true, fp, entry);
        StackPtrMap ptrMap(true, fp, entry, PrologueRegisterClosure());
        std::vector<Uptr> expectedSlots{fp - sizeof(Uptr)};
        for (size_t i = 62; i <= 92; ++i) { expectedSlots.push_back(fp - (i + 1) * sizeof(Uptr)); }
        expectedSlots.push_back(fp - 95 * sizeof(Uptr));
        std::vector<Uptr> expected{reinterpret_cast<Uptr>(&saved)};
        expected.insert(expected.end(), expectedSlots.begin(), expectedSlots.end());
        std::vector<Uptr> observed;
        observed.reserve(2 * expected.size());
        StackPtrVisitor record = [&](ObjectRef& slot) { observed.push_back(reinterpret_cast<Uptr>(&slot)); };

        g_watermarkTargetSize = 0;
        g_watermarkNewCalls = 0;
        g_countWatermarkNew = true;
        const bool ptrOk = ptrMap.VisitAllDerivedStackPointers(record, locations);
        g_countWatermarkNew = false;
        GC_EXPECT_TRUE(ptrOk && observed == expected);
        observed.clear();
        g_countWatermarkNew = true;
        const bool heapOk = heapMap.VisitStackPointers(entry, record, locations, slots.GetRow(0));
        g_countWatermarkNew = false;
        expected.insert(expected.begin(), expectedSlots.begin(), expectedSlots.end());
        GC_EXPECT_TRUE(heapOk && observed == expected);
        GC_EXPECT_EQ(g_watermarkNewCalls, size_t(0));
    }
}
#endif

GC_TEST(StackWatermarkPrecise, StackRegisterClosesFrameEightAndIgnoresDeadWords)
{
    GcRegOnlyWatermarkChain chain(SenderRoot::StackRegister, 1 | 2 | 4);
    const auto dead = reinterpret_cast<uintptr_t>(&chain.frames[12][54]);
    chain.frames[0][2] = dead; // stub spill area
    chain.frames[1][48] = dead; // sender local outside the map
    const auto frontier = chain.Walk();
    GC_EXPECT_TRUE(frontier > chain.target);
    GC_EXPECT_TRUE(frontier < dead);
    // The first segment closes frame 8, then the two guard steps process 9 and 10.
    GC_EXPECT_EQ(frontier, reinterpret_cast<Uptr>(&chain.frames[9][58]));
}

GC_TEST(StackWatermarkPrecise, DerivedSlotWithNullBaseClosesFrameEight)
{
    GcRegOnlyWatermarkChain chain(SenderRoot::DerivedSlot, 1 | 2 | 4);
    GC_EXPECT_EQ(chain.frames[1][54], uintptr_t(0));
    GC_EXPECT_EQ(chain.frames[1][53], chain.target);
    const auto start = reinterpret_cast<Uptr>(chain.descStorage.pc);
    const auto fp = reinterpret_cast<Uptr>(&chain.frames[1][56]);
    const auto map = StackMapBuilder(start, start + 16, fp).Build<StackPtrMap>();
    size_t visits = 0;
    GC_EXPECT_TRUE(map.VisitAllDerivedStackPointers([&](ObjectRef& slot) {
        GC_EXPECT_EQ(reinterpret_cast<Uptr>(&slot), reinterpret_cast<Uptr>(&chain.frames[1][53]));
        ++visits;
    }, RegSlotsMap{}));
    GC_EXPECT_EQ(visits, size_t(1));
    const auto dead = reinterpret_cast<uintptr_t>(&chain.frames[12][54]);
    chain.frames[1][48] = dead;
    const auto frontier = chain.Walk();
    GC_EXPECT_TRUE(frontier > chain.target);
    GC_EXPECT_TRUE(frontier < dead);
}

GC_TEST(StackWatermarkPrecise, NoOutPointersSkipsMappedRegisterAndRawWords)
{
    // A deliberately stale RBX entry makes an accidental map visit observable.
    GcRegOnlyWatermarkChain chain(SenderRoot::StackRegister, 1 | 2);
    chain.frames[1][48] = reinterpret_cast<uintptr_t>(&chain.frames[12][54]);
    GC_EXPECT_TRUE(chain.Walk() < chain.target);
}

GC_TEST(StackWatermarkPrecise, LegacyFrameScansUnmappedLocal)
{
    GcRegOnlyWatermarkChain chain(SenderRoot::GcRegister, 1);
    MakeRawOutPointerChain(chain, 0);
    chain.frames[1][48] = chain.target;
    GC_EXPECT_TRUE(chain.Walk() > chain.target);
}

GC_TEST(StackWatermarkPrecise, GrowOffScansUnmappedLocal)
{
    GcRegOnlyWatermarkChain chain(SenderRoot::GcRegister, 1 | 2 | 4, StackGrowConfig::STACK_GROW_OFF);
    MakeRawOutPointerChain(chain, 0);
    chain.frames[1][48] = chain.target;
    GC_EXPECT_TRUE(chain.Walk() > chain.target);
}

#if defined(__linux__)
GC_TEST(StackWatermarkPrecise, MissingSenderEntryAbortsFailClosed)
{
    int output[2];
    GC_EXPECT_EQ(pipe(output), 0);
    const pid_t child = fork();
    GC_EXPECT_TRUE(child >= 0);
    if (child == 0) {
        close(output[0]);
        if (dup2(output[1], STDERR_FILENO) < 0) { _exit(126); }
        close(output[1]);
        signal(SIGABRT, SIG_DFL);
        GcRegOnlyWatermarkChain chain(SenderRoot::GcRegister, 1 | 2 | 4);
        MakeRawOutPointerChain(chain, 0);
        chain.frames[0][57] = reinterpret_cast<uintptr_t>(chain.descStorage.pc + 3); // no row at PC 12
        chain.frames[1][48] = chain.target;
        (void)chain.Walk();
        _exit(0);
    }
    close(output[1]);
    std::string transcript;
    char buffer[512];
    ssize_t count;
    while ((count = read(output[0], buffer, sizeof(buffer))) > 0) { transcript.append(buffer, count); }
    close(output[0]);
    int status = 0;
    GC_EXPECT_EQ(waitpid(child, &status, 0), child);
    const bool aborted = WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT &&
        transcript.find("managed frame missing stackmap entry") != std::string::npos &&
        transcript.find("off=0xc reason=2 records=2") != std::string::npos;
    GC_EXPECT_TRUE(aborted);
}
#endif

#if defined(__linux__)
GC_TEST(StackWatermarkPrecise, ReturnSafepointSavedRaxClosesFrameEight)
{
    GcRegOnlyWatermarkChain chain(SenderRoot::None, 1 | 2 | 4);
    auto& stub = chain.owner.GetUnwindContext().frameInfo.mFrame;
    stub.SetIP(&unwindPCForReturnSafepointHandlerStub);
    // The return stub publishes PC and FA. With no SP, the watermark must
    // read the saved RAX through the register map published by cursor advance.
    stub.SetSP(0);
    *StubSavedSlot(&chain.frames[0][56], Register::RAX) = chain.target;

    const auto frontier = chain.Walk();
    GC_EXPECT_EQ(frontier, reinterpret_cast<uintptr_t>(&chain.frames[9][58]));
}

GC_TEST(StackWatermarkPrecise, C2NReturnSpillClosesFrameEight)
{
    GcRegOnlyWatermarkChain chain(SenderRoot::None, 1 | 2 | 4);
    auto& stub = chain.owner.GetUnwindContext().frameInfo.mFrame;
    // The C2N unwind PC is local to the runtime SO.
    const auto* stubBytes = reinterpret_cast<const uint8_t*>(&CJ_MCC_C2NStub);
    for (size_t off = 0; off < 512; ++off) {
        stub.SetIP(reinterpret_cast<const uint32_t*>(stubBytes + off));
        if (stub.IsC2NStubFrame()) { break; }
    }
    GC_EXPECT_TRUE(stub.IsC2NStubFrame());
    // C2NStub.S saves the RAX result at rbp-56 across MRT_C2N_Leave.
    auto* fp = &chain.frames[0][56];
    stub.SetSP(reinterpret_cast<uintptr_t>(fp - 30));
    fp[-7] = chain.target;

    const auto frontier = chain.Walk();
    GC_EXPECT_EQ(frontier, reinterpret_cast<uintptr_t>(&chain.frames[9][58]));
}
#endif

GC_TEST(StackWatermarkRawOutPointer, SafepointClosesFrameNamedOnlyByRawRegister)
{
    GcRegOnlyWatermarkChain chain;
    MakeRawOutPointerChain(chain, chain.target);
    StackWatermarkSet::on_safepoint(chain.owner);
    const uintptr_t frontier = chain.owner.GetStackWatermark().last_processed_raw();
    const bool bounded = !chain.owner.GetStackWatermark().IsDone();
    std::fprintf(stderr, "RAW_OUT_POINTER_TARGET frontier=%p target=%p bounded=%d disabled=%d\n",
                 reinterpret_cast<void*>(frontier), reinterpret_cast<void*>(chain.target), bounded,
                 RawScanDisabled());
    // The frame owning the out-slot is processed before the callee can store into it.
    GC_EXPECT_TRUE(frontier > chain.target);
    // Closing stops above frame 8: the remaining caller frames stay lazy.
    GC_EXPECT_TRUE(bounded);
}

GC_TEST(StackWatermarkRawOutPointer, ControlWithoutOutPointerStaysLazy)
{
    GcRegOnlyWatermarkChain chain;
    MakeRawOutPointerChain(chain, 0);
    StackWatermarkSet::on_safepoint(chain.owner);
    const uintptr_t frontier = chain.owner.GetStackWatermark().last_processed_raw();
    const bool bounded = !chain.owner.GetStackWatermark().IsDone();
    std::fprintf(stderr, "RAW_OUT_POINTER_CONTROL frontier=%p target=%p bounded=%d\n",
                 reinterpret_cast<void*>(frontier), reinterpret_cast<void*>(chain.target), bounded);
    GC_EXPECT_TRUE(frontier < chain.target);
    GC_EXPECT_TRUE(bounded);
}
// Crash C end to end. The callee holds a raw out-pointer to frame 8's GC slot
// in RBX, reaches the safepoint, stores a fresh heap object through RBX after
// the safepoint, then returns frame by frame (after_unwind per return,
// stackWatermark.inline.hpp:109-124). Frame 8 must already be processed when
// the store happens; otherwise its later lazy turn heals the fresh value with
// the frame's previous colour. The fixture object has no forwarding, so that
// heal is an identity here: the frontier at the store carries the red arm, the
// slot comparison checks that no turn after the store rewrote the value.
GC_TEST(StackWatermarkRawOutPointer, StoreThroughRawRegisterSurvivesCalleeReturn)
{
    GcHeapFixture fx;
    GcRegOnlyWatermarkChain chain;
    chain.frames[8][54] = 0;
    MakeRawOutPointerChain(chain, chain.target);
    StackWatermarkSet::on_safepoint(chain.owner);
    const uintptr_t frontierAtStore = chain.owner.GetStackWatermark().last_processed_raw();
    auto* slot = reinterpret_cast<uintptr_t*>(chain.target);
    const uintptr_t fresh = reinterpret_cast<uintptr_t>(fx.obj0);
    *slot = fresh;
    auto& context = chain.owner.GetUnwindContext();
    for (unsigned k = 1; k <= 8; ++k) {
        context.frameInfo.mFrame.SetFA(reinterpret_cast<FrameAddress*>(&chain.frames[k][56]));
        // Each exposed sender sits at an ordinary call (row 0): no register roots.
        context.frameInfo.mFrame.SetIP(GcRegOnlyWatermarkChain::descStorage.pc + 1);
        context.frameInfo.mFrame.SetSP(reinterpret_cast<uintptr_t>(&chain.frames[k - 1][58]));
        StackWatermarkSet::after_unwind(chain.owner);
    }
    const uintptr_t after = *slot;
    std::fprintf(stderr, "RAW_OUT_POINTER_STORE_UNWIND frontier_at_store=%p target=%p fresh=%p slot=%p disabled=%d\n",
                 reinterpret_cast<void*>(frontierAtStore), reinterpret_cast<void*>(chain.target),
                 reinterpret_cast<void*>(fresh), reinterpret_cast<void*>(after), RawScanDisabled());
    GC_EXPECT_TRUE(frontierAtStore > chain.target);
    GC_EXPECT_TRUE(fresh != 0);
    GC_EXPECT_TRUE(after == fresh);
}

#if defined(MRT_TESTABLE_INTERNALS)
// The StackPtrMap gcRegRoot closure alone (raw scan off) still closes frame 8;
// the R13 fixture leaves RBX empty, so this isolates the older mechanism.
GC_TEST(StackPtrMapZeroAlloc, WatermarkClosesDistantFrameFromGcRegRootWithoutRawScan)
{
    const bool previous = StackWatermark::rawStackScanDisabledForTest;
    StackWatermark::SetRawStackScanDisabledForTest(true);
    uintptr_t frontier = 0;
    uintptr_t target = 0;
    bool bounded = false;
    {
        GcRegOnlyWatermarkChain chain;
        StackWatermarkSet::on_safepoint(chain.owner);
        frontier = chain.owner.GetStackWatermark().last_processed_raw();
        bounded = !chain.owner.GetStackWatermark().IsDone();
        target = chain.target;
    }
    StackWatermark::SetRawStackScanDisabledForTest(previous);
    std::fprintf(stderr, "GC_REG_WATERMARK_NO_RAW frontier=%p target=%p bounded=%d\n",
                 reinterpret_cast<void*>(frontier), reinterpret_cast<void*>(target), bounded);
    GC_EXPECT_TRUE(frontier > target);
    GC_EXPECT_TRUE(bounded);
}
#endif
#endif

#if defined(__linux__)
namespace {
struct SlotWatermarkChain {
    ScopedGCThreadType gcThreadScope;
    static WatermarkDescriptor descStorage;
    alignas(16) uintptr_t frames[14][64] {};
    GcUnit::StackMapConfigScope mapConfig;
    uint32_t savedEpoch = *ZPointerStoreGoodMaskLowOrderBitsAddr;
    Mutator owner;
    Mutator* savedMutator = ThreadLocal::GetThreadLocalData()->mutator;

    explicit SlotWatermarkChain(uint16_t slotMask, bool saveRegister = false)
        : mapConfig(StackGrowConfig::STACK_GROW_ON)
    {
        std::memset(&descStorage, 0, sizeof(descStorage));
        descStorage.returnPollFlag = 1;
        ThreadLocal::GetThreadLocalData()->SetMutator(&owner);
        descStorage.stackMapOffset = static_cast<int32_t>(
            reinterpret_cast<char*>(descStorage.bits) -
            reinterpret_cast<char*>(&descStorage.stackMapOffset));

        // FramePrologue: frameSize=0, format=0, optionally save RBX at fp-24.
        // StackMapTable (with stack-pointer columns): RECORD_NUM=1, REG_BITS=0, SLOT_BITS=1,
        // LINE_BITS=0, DERIVE_BITS=0, STACK_REG_BITS=0, STACK_SLOT_BITS=0, PAD=0.
        // Row 0 (PC=4): slotIdx=1.
        // SlotTable: 1 entry, baseOffset=-16 (0xf0, fp-16 down to fp-136), 16-bit mask=slotMask.
        MapBits bits;
        bits.Var(0); bits.Var(0); bits.Var(saveRegister ? 1 : 0);
        if (saveRegister) { bits.Var(3); }
        bits.Var(1); bits.Var(0); bits.Var(1); bits.Var(0); bits.Var(0); bits.Var(0); bits.Var(0); bits.Var(0);
        bits.Put(4, 32); bits.Put(1, 1);
        bits.Var(0); bits.Var(0); // empty RegTable
        bits.Var(1); bits.Var(8); bits.Var(16); bits.Put(0xf0, 8); bits.Put(slotMask, 16);
        bits.Var(0); bits.Var(0); bits.Var(0); // empty LineNumTable & DerivedPtrTable
        std::memcpy(descStorage.bits, bits.data, sizeof(descStorage.bits));
        descStorage.pc = GcUnitManagedCode::LinkSyntheticManagedCode(&descStorage.stackMapOffset);

        for (unsigned i = 1; i < 14; ++i) {
            frames[i][56] = i + 1 < 14 ? reinterpret_cast<uintptr_t>(&frames[i + 1][56]) : 0;
            frames[i][57] = reinterpret_cast<uintptr_t>(descStorage.pc + 1);
        }

        auto& context = owner.GetUnwindContext();
        context.frameInfo.mFrame.SetFA(reinterpret_cast<FrameAddress*>(&frames[1][56]));
        context.frameInfo.mFrame.SetIP(descStorage.pc + 1);
        // The stack's lower bound is exclusive; leave one word below the managed SP.
        context.frameInfo.mFrame.SetSP(reinterpret_cast<uintptr_t>(&frames[0][1]));
        context.SetUnwindContextStatus(UnwindContextStatus::RISKY);
        owner.SetManagedContext(true);
        owner.SetStackTopAddr(reinterpret_cast<uintptr_t>(frames));
        owner.SetStackSize(sizeof(frames));
        *ZPointerStoreGoodMaskLowOrderBitsAddr = savedEpoch == 7 ? 8 : 7;
    }

    ~SlotWatermarkChain()
    {
        ThreadLocal::GetThreadLocalData()->SetMutator(savedMutator);
        *ZPointerStoreGoodMaskLowOrderBitsAddr = savedEpoch;
    }

    size_t MeasureSafepointListNodeAllocs(size_t listNodeSize, size_t& framesProcessed)
    {
        g_watermarkTargetSize = listNodeSize;
        g_watermarkNewCalls = 0;
        g_countWatermarkNew = true;
        StackWatermarkSet::on_safepoint(owner);
        g_countWatermarkNew = false;
        g_watermarkTargetSize = 0;
        const size_t calls = g_watermarkNewCalls;
        const uintptr_t frontier = owner.GetStackWatermark().last_processed_raw();
        const uintptr_t firstFp = reinterpret_cast<uintptr_t>(&frames[1][56]);
        // StackWatermark exposes 3 frames (callee + caller + frame3) and publishes calleeSP (frame2).
        framesProcessed = frontier >= firstFp ? ((frontier - firstFp) / sizeof(frames[0])) + 2 : 0;
        return calls;
    }
};
WatermarkDescriptor SlotWatermarkChain::descStorage;
} // namespace

GC_TEST(StackWatermark, FrameEntryDecodeAllocatesNothing)
{
    SlotWatermarkChain chain(0x0005, true);
    FrameInfo frame(SlotWatermarkChain::descStorage.pc);
    frame.mFrame = chain.owner.GetUnwindContext().frameInfo.mFrame;
    ElfUnloadQuiescence::ReadScope reader;
    const auto descriptor = StackMapBuilder::GetFrameDescriptor(frame);
    GC_EXPECT_TRUE(descriptor != nullptr);

    g_watermarkTargetSize = 0;
    g_watermarkNewCalls = 0;
    g_countWatermarkNew = true;
    const auto entry = StackMapBuilder::GetFrameEntry(frame, descriptor);
    g_countWatermarkNew = false;
    GC_EXPECT_TRUE(entry.IsValid());
    GC_EXPECT_EQ(g_watermarkNewCalls, size_t(0));

    // The full prologue materializes the saved register and its offset.
    g_countWatermarkNew = true;
    const FramePrologue prologue(descriptor->GetStackMap());
    g_countWatermarkNew = false;
    GC_EXPECT_EQ(prologue.GetSavedRegisterCount(), size_t(1));
    GC_EXPECT_TRUE(g_watermarkNewCalls > 0);
}

GC_TEST(StackWatermark, VisitsExactSlotsAcrossLazySegments)
{
    SlotWatermarkChain chain(0x0005); // bits 0 and 2 name fp-16 and fp-32.
    static std::vector<zaddress_unsafe*> visits;
    visits.clear();
    auto record = +[](zaddress_unsafe* slot, uintptr_t) { visits.push_back(slot); };
    StackWatermarkSet::finish_processing(chain.owner, reinterpret_cast<void*>(record));

    std::vector<zaddress_unsafe*> frameVisits;
    for (auto* slot : visits) {
        if (chain.owner.IsStackAddr(reinterpret_cast<uintptr_t>(slot))) { frameVisits.push_back(slot); }
    }
    std::vector<zaddress_unsafe*> expected;
    for (size_t i = 1; i < 14; ++i) {
        expected.push_back(reinterpret_cast<zaddress_unsafe*>(&chain.frames[i][54]));
        expected.push_back(reinterpret_cast<zaddress_unsafe*>(&chain.frames[i][52]));
    }
    GC_EXPECT_TRUE(chain.owner.GetStackWatermark().IsDone());
    GC_EXPECT_EQ(frameVisits.size(), expected.size());
    GC_EXPECT_TRUE(frameVisits == expected);
}

GC_TEST(StackWatermarkRawOutPointer, UnverifiedSpWithOwnerFaFallsBackToWholeStack)
{
    SlotWatermarkChain chain(0x0001u);
    auto& frame = chain.owner.GetUnwindContext().frameInfo.mFrame;
    const uintptr_t sp = chain.owner.GetStackTopAddr();
    const uintptr_t fa = reinterpret_cast<uintptr_t>(frame.GetFA());
    frame.SetSP(sp);
    GC_EXPECT_TRUE(sp != 0 && sp < fa && fa - sp <= (uintptr_t(1) << 20));
    GC_EXPECT_TRUE(chain.owner.IsStackAddr(fa));
    GC_EXPECT_FALSE(chain.owner.IsStackAddr(sp));

    StackWatermarkSet::on_safepoint(chain.owner);
    GC_EXPECT_TRUE(chain.owner.GetStackWatermark().IsDone());
}

// Additional base slots must not allocate list nodes on a frame without derived pointers.
GC_TEST(StackPtrMapZeroAlloc, WatermarkSlotScanZeroRootsListAlloc)
{
    // Discover exact std::list<BasePtrType> node allocation size dynamically.
    size_t listNodeSize = 0;
    {
        std::list<BasePtrType> probe;
        g_watermarkTargetSize = 0;
        g_watermarkLastSize = 0;
        g_watermarkNewCalls = 0;
        g_countWatermarkNew = true;
        probe.push_back(zaddress_unsafe::null);
        g_countWatermarkNew = false;
        listNodeSize = g_watermarkLastSize;
    }
    GC_EXPECT_TRUE(listNodeSize >= sizeof(void*) * 3);

    size_t frames1 = 0;
    size_t calls1 = 0;
    {
        SlotWatermarkChain oneSlot(0x0001u);
        calls1 = oneSlot.MeasureSafepointListNodeAllocs(listNodeSize, frames1);
    }
    size_t frames16 = 0;
    size_t calls16 = 0;
    {
        SlotWatermarkChain sixteenSlots(0xffffu);
        calls16 = sixteenSlots.MeasureSafepointListNodeAllocs(listNodeSize, frames16);
    }
    std::fprintf(stderr, "WATERMARK_SLOT_ALLOC_TARGET node_size=%zu frames=%zu calls1=%zu calls16=%zu\n",
                 listNodeSize, frames16, calls1, calls16);
    GC_EXPECT_EQ(frames1, size_t(3));
    GC_EXPECT_EQ(frames16, frames1);
    GC_EXPECT_EQ(calls16, calls1);
}
#endif // __linux__
#endif // __x86_64__
