// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#ifndef MRT_DERIVED_PTR_ROOT_H
#define MRT_DERIVED_PTR_ROOT_H
#include "StackMap/SlotRoot.h"
#include "StackMap/StackMapTable.h"
#ifdef __aarch64__
#include "StackMap/StackMapAarch64.h"
#elif defined (__arm__)
#include "StackMap/StackMapArm.h"
#else
#include "StackMap/StackMapX86.h"
#endif
namespace MapleRuntime {
// A borrowed slot-table row. Walk plain and word-aligned hybrid (WAH) bits
// in place so that finding stack targets never materializes a bitmap vector.
struct StackPtrSlotRow {
    BitsManager bitmap;
    U32 width = 0;
    SlotBias offset = 0;
    bool compressed = false;

    void Visit(const StackPtrVisitor& visitor, Uptr fp) const
    {
        BitsManager bits = bitmap;
        Uptr slot = fp + offset;
        U32 remaining = width;
        while (remaining != 0) {
            if (compressed) {
                const bool literal = bits.GetBits(1) != 0;
                bits = bits.GetNext(1);
                --remaining;
                if (!literal) {
                    if (remaining < 1 + VarInt::TAG_LEN) { break; } // padding
                    const bool ones = bits.GetBits(1) != 0;
                    const auto run = VarInt(bits.GetNext(1)).GetValue();
                    if (run.first == 0) { break; }
                    const Uptr count = static_cast<Uptr>(run.first) * 31;
                    if (ones) {
                        for (Uptr i = 0; i < count; ++i) { visitor(RootSlotAt(slot - i * sizeof(Uptr))); }
                    }
                    slot -= count * sizeof(Uptr);
                    bits = bits.GetNext(1 + run.second);
                    remaining -= 1 + run.second;
                    continue;
                }
            }
            const U32 length = std::min(remaining, compressed ? 31u : 32u);
            for (U32 i = 0, mask = bits.GetBits(length); mask != 0; ++i, mask >>= 1) {
                if (mask & 1u) { visitor(RootSlotAt(slot - i * sizeof(Uptr))); }
            }
            slot -= length * sizeof(Uptr);
            bits = bits.GetNext(length);
            remaining -= length;
        }
    }
};

class StackPtrSlotTable : public SlotTable {
public:
    using SlotTable::SlotTable;
    explicit StackPtrSlotTable(const SlotTable& table) : SlotTable(table) {}

    StackPtrSlotRow GetRow(U32 row) const
    {
        // SlotTable header fields are record count, offset width and bitmap width.
        const auto recordCount = VarInt(tableBits).GetValue();
        const U32 offsetWidth = VarInt(tableBits.GetNext(recordCount.second)).GetValue().first;
        return { data.GetNext(row * rowBitsLen + offsetWidth), rowBitsLen - offsetWidth,
                 GetBaseOffset(row), StackMapIsCompressed(slotFormat) };
    }
};

class DerivedPtr {
public:
    DerivedPtr() = default;
    DerivedPtr(const DerivedPtrTable& derivePtr, const RegTable& reg, const SlotTable& slot, U32 startIdx, U32 rows)
        : derivePtrTable(derivePtr), regTable(reg), slotTable(slot), derivedPtrIdx(startIdx), derivedPtrRows(rows) {}
    bool IsEmpty() const { return derivedPtrIdx == 0; }
    ~DerivedPtr() = default;
    bool VisitDerivedPtr(const DerivedPtrVisitor& visitor, const DerivedPtrDebugVisitor debugVisitor,
                         const RegSlotsMap& regSlotsMap, BasePtrType basePtr, Uptr fp)
    {
        if (LIKELY(derivedPtrIdx == 0)) {
            return false;
        }
        DerivedPtrPair idxPair = derivePtrTable.GetDerivePair(derivedPtrIdx - 1);
        U32 regIdx = idxPair.first;
        U32 slotIdx = idxPair.second;
        if (!is_null(basePtr)) {
            if (regIdx != 0) {
                VisitRegDerivedPtr(visitor, debugVisitor, regSlotsMap, basePtr, regIdx - 1);
            }
            if (slotIdx != 0) {
                VisitSlotDerivedPtr(visitor, debugVisitor, basePtr, fp, slotIdx - 1);
            }
        }
        derivedPtrIdx++;
        return true;
    }
    bool VisitDerivedPtrForStackGrow(const DerivedPtrVisitor& visitor, const DerivedPtrDebugVisitor debugVisitor,
                                     const RegSlotsMap& regSlotsMap, BasePtrType basePtr, Uptr fp)
    {
        if (LIKELY(derivedPtrIdx == 0)) {
            return false;
        }
        DerivedPtrPair idxPair = derivePtrTable.GetDerivePair(derivedPtrIdx - 1);
        U32 regIdx = idxPair.first;
        U32 slotIdx = idxPair.second;
        if (regIdx != 0) {
            VisitRegDerivedPtr(visitor, debugVisitor, regSlotsMap, basePtr, regIdx - 1);
        }
        if (slotIdx != 0) {
            VisitSlotDerivedPtr(visitor, debugVisitor, basePtr, fp, slotIdx - 1);
        }
        derivedPtrIdx++;
        return true;
    }

    bool VisitAllDerivedSlots(const StackPtrVisitor& visitor, const RegSlotsMap& regSlotsMap, Uptr fp) const
    {
        if (IsEmpty()) { return true; }
        for (U32 i = 0, row = derivedPtrIdx - 1; i < derivedPtrRows; ++i, ++row) {
            const auto pair = derivePtrTable.GetDerivePair(row);
            if (pair.first != 0) {
                RegRoot regs(regTable.GetActiveRegBits(pair.first - 1));
                if (!regs.VisitGCRoots(visitor, nullptr, regSlotsMap)) { return false; }
            }
            if (pair.second != 0) { slotTable.GetRow(pair.second - 1).Visit(visitor, fp); }
        }
        return true;
    }

    StackMapRootCounts CountRootSlots() const
    {
        StackMapRootCounts counts;
        if (derivedPtrIdx == 0) {
            return counts;
        }
        U32 row = derivedPtrIdx - 1;
        for (U32 i = 0; i < derivedPtrRows; ++i, ++row) {
            DerivedPtrPair idxPair = derivePtrTable.GetDerivePair(row);
            if (idxPair.first != 0) {
                RegRoot regRoot(regTable.GetActiveRegBits(idxPair.first - 1));
                counts.derivedRegs += regRoot.CountRootSlots();
            }
            if (idxPair.second != 0) {
                SlotRoot slotRoot(slotTable.GetBaseOffset(idxPair.second - 1),
                                  slotTable.GetSlotBitMap(idxPair.second - 1), slotTable.slotFormat);
                counts.derivedSlots += slotRoot.CountRootSlots();
            }
        }
        return counts;
    }

private:
    inline void VisitRegDerivedPtr(const DerivedPtrVisitor& visitor, const DerivedPtrDebugVisitor debugVisitor,
                                   const RegSlotsMap& regSlotsMap, BasePtrType basePtr, U32 regIdx) const
    {
        RegRoot regRoot(regTable.GetActiveRegBits(regIdx));
        RootVisitor rootVisitor = [&visitor, basePtr](RootSlot& derivedRoot) {
            visitor(basePtr, DerivedSlotAt(
                static_cast<void*>(&derivedRoot))); // Stack-map metadata classifies this root word as derived.
        };
        RegDebugVisitor regDebug = nullptr;
        (void)debugVisitor;
        regRoot.VisitGCRoots(rootVisitor, regDebug, regSlotsMap);
    }
    inline void VisitSlotDerivedPtr(const DerivedPtrVisitor& visitor, const DerivedPtrDebugVisitor debugVisitor,
                                    BasePtrType basePtr, Uptr fp, U32 slotIdx) const
    {
        SlotRoot slotRoot(slotTable.GetBaseOffset(slotIdx), slotTable.GetSlotBitMap(slotIdx), slotTable.slotFormat);
        RootVisitor rootVisitor = [&visitor, basePtr](RootSlot& derivedRoot) {
            visitor(basePtr, DerivedSlotAt(
                static_cast<void*>(&derivedRoot))); // Stack-map metadata classifies this root word as derived.
        };
        SlotDebugVisitor slotDebug = nullptr;
        (void)debugVisitor;
        slotRoot.VisitGCRoots(rootVisitor, slotDebug, fp);
    }
    DerivedPtrTable derivePtrTable;
    RegTable regTable;
    StackPtrSlotTable slotTable;
    U32 derivedPtrIdx = 0;
    U32 derivedPtrRows = 0;
};
} // namespace MapleRuntime
#endif // ~MRT_DERIVED_PTR_ROOT_H
