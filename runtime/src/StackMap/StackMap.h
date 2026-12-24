// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#ifndef MRT_STACKMAP_H
#define MRT_STACKMAP_H
#include "Base/InlineBuffer.h"
#include <type_traits>
#include <unordered_set>
#include "StackMap/CompressedStackMap.h"
#include "Loader/ElfUnloadQuiescence.h"
namespace MapleRuntime {
class StackMap {
public:
    explicit StackMap(Uptr base) : isValid(false), stackBase(base) {}
    StackMap(bool valid, uintptr_t base) : isValid(valid), stackBase(base) {}
    StackMap(const StackMap& other) : isValid(other.isValid), stackBase(other.stackBase) {}
    StackMap& operator=(const StackMap& other)
    {
        if (this == &other) {
            return *this;
        }
        this->isValid = other.isValid;
        this->stackBase = other.stackBase;
        return *this;
    }
    StackMap(StackMap&& other) : isValid(other.isValid), stackBase(other.stackBase) {}
    StackMap& operator=(StackMap&& other)
    {
        if (this == &other) {
            return *this;
        }
        this->isValid = other.isValid;
        this->stackBase = other.stackBase;
        return *this;
    }
    virtual ~StackMap() = default;
    bool IsValid() const { return isValid; }

protected:
    bool isValid;
    Uptr stackBase;
};

// Slot bitmaps of one frame, borrowed from its stackmap. The caller keeps its
// metadata read scope open for as long as these rows or a map built on them live.
struct FrameSlotRows {
    StackPtrSlotRow base;
    StackPtrSlotRow oop;
    StackPtrSlotRow stack;
};

class RootMap : public StackMap {
public:
    explicit RootMap(Uptr base) : StackMap(base) {}
    RootMap(Uptr base, const RegRoot& regs) : StackMap(true, base), regRoot(regs) {}
    RootMap(bool valid, Uptr base, const StackMapEntry& entry)
        : StackMap(valid, base), slotRoot(entry.BuildSlotRoot()),
          regRoot(entry.BuildRegRoot()) {}
    ~RootMap() override = default;
    RootMap(RootMap&& other)
        : StackMap(std::move(other)),
          slotRoot(std::move(other.slotRoot)), regRoot(other.regRoot) {}
    RootMap& operator=(RootMap&& other)
    {
        if (this == &other) {
            return *this;
        }
        StackMap::operator=(std::move(other));
        this->slotRoot = std::move(other.slotRoot);
        this->regRoot = other.regRoot;
        return *this;
    }

    // HeapReferenceMap processes derived values before either ordinary-root pass.
    virtual bool VisitRegRoots(const RootVisitor& visitor, const RegDebugVisitor& debugFunc, const RegSlotsMap& regSlotsMap,
                              bool young = false)
    {
        (void)young;
        return regRoot.VisitGCRoots(visitor, debugFunc, regSlotsMap);
    }
    virtual void VisitSlotRoots(const RootVisitor& visitor, const SlotDebugVisitor& debugFunc, bool young = false)
    {
        (void)young;
        slotRoot.VisitGCRoots(visitor, debugFunc, stackBase);
    }

protected:
    SlotRoot slotRoot;
    RegRoot regRoot;
};

class HeapReferenceMap : public RootMap {
public:
    explicit HeapReferenceMap(Uptr base) : RootMap(base) {}
    HeapReferenceMap(bool valid, Uptr base, const StackMapEntry& entry)
        : RootMap(valid, base, entry), derivedPtr(entry.BuildDerivedPtrRoot()),
          oopSlotRoot(entry.BuildOopSlotRoot()), oopRegRoot(entry.BuildOopRegRoot()) {}
    // Walks the slot bitmaps in place, as HotSpot's OopMapStream does
    // (oopMap.cpp:78-92), so no frame copies them into a heap vector.
    HeapReferenceMap(Uptr base, const StackMapEntry& entry, const FrameSlotRows& rows)
        : RootMap(base, entry.BuildRegRoot()), derivedPtr(entry.BuildDerivedPtrRoot()),
          oopRegRoot(entry.BuildOopRegRoot()), baseSlotRow(rows.base), oopSlotRow(rows.oop) {}
    HeapReferenceMap(HeapReferenceMap&& other)
        : RootMap(std::move(other)), derivedPtr(other.derivedPtr),
          oopSlotRoot(std::move(other.oopSlotRoot)), oopRegRoot(other.oopRegRoot),
          baseSlotRow(other.baseSlotRow), oopSlotRow(other.oopSlotRow) {}
    HeapReferenceMap& operator=(HeapReferenceMap&& other)
    {
        if (this == &other) {
            return *this;
        }
        RootMap::operator=(std::move(other));
        this->derivedPtr = other.derivedPtr;
        this->oopSlotRoot = std::move(other.oopSlotRoot);
        this->oopRegRoot = other.oopRegRoot;
        this->baseSlotRow = other.baseSlotRow;
        this->oopSlotRow = other.oopSlotRow;
        return *this;
    }
    ~HeapReferenceMap() override = default;
    bool VisitRegRoots(const RootVisitor& visitor, const RegDebugVisitor& debugFunc, const RegSlotsMap& regSlotsMap,
                       bool young = false) override
    {
        (void)young;
        bool ok = regRoot.VisitGCRoots(visitor, debugFunc, regSlotsMap);
        oopRegRoot.VisitGCRoots(visitor, debugFunc, regSlotsMap);
        return ok;
    }

    void VisitSlotRoots(const RootVisitor& visitor, const SlotDebugVisitor& debugFunc, bool young = false) override
    {
        slotRoot.VisitGCRoots(visitor, debugFunc, stackBase);
        VisitSlotRow(baseSlotRow, visitor, debugFunc);
        (void)young;
        oopSlotRoot.VisitGCRoots(visitor, debugFunc, stackBase);
        VisitSlotRow(oopSlotRow, visitor, debugFunc);
    }

    // oopMap.cpp:413: process every derived value before updating any base.
    void VisitDerivedPtr(const DerivedPtrVisitor& derivedVisitor, const DerivedPtrDebugVisitor debugVisitor,
                         const RegSlotsMap& regSlotsMap)
    {
        if (derivedPtr.IsEmpty()) { return; }
        InlineBuffer<BasePtrType, 16> rootsList;
        RootVisitor capture = [](ObjectRef&) {};
        // oopMap.inline.hpp:57-112 keeps saved locations available to both
        // derived and ordinary roots. Capture base values without consuming
        // the frame's register locations; actual derived roots still consume
        // the original map below.
        RegSlotsMap captureSlotsMap = regSlotsMap;
        regRoot.VisitGCRoots(capture, nullptr, captureSlotsMap, &rootsList);
        oopRegRoot.VisitGCRoots(capture, nullptr, captureSlotsMap, &rootsList);
        const RootVisitor captureRow = [&rootsList](ObjectRef& slot) { rootsList.push_back(slot.LoadPlain()); };
        slotRoot.VisitGCRoots(capture, nullptr, stackBase, &rootsList);
        baseSlotRow.Visit(captureRow, stackBase);
        oopSlotRoot.VisitGCRoots(capture, nullptr, stackBase, &rootsList);
        oopSlotRow.Visit(captureRow, stackBase);
        DerivedPtr derived = derivedPtr;
        for (size_t i = 0; i < rootsList.size(); ++i) {
            if (!derived.VisitDerivedPtr(derivedVisitor, debugVisitor, regSlotsMap, rootsList[i], stackBase)) {
                break;
            }
        }
    }

    // StackPtrMap also visits the ordinary GC locations. Reuse those already
    // materialized for the heap walk and read only the additional stack roots.
    bool VisitStackPointers(const StackMapEntry& entry, const StackPtrVisitor& visitor,
                            const RegSlotsMap& registers, const StackPtrSlotRow& stackSlots) const
    {
        if (!regRoot.VisitGCRoots(visitor, nullptr, registers) ||
            !entry.BuildStackRegRoot().VisitGCRoots(visitor, nullptr, registers)) {
            return false;
        }
        slotRoot.VisitGCRoots(visitor, nullptr, stackBase);
        baseSlotRow.Visit(visitor, stackBase);
        stackSlots.Visit(visitor, stackBase);
        return derivedPtr.VisitAllDerivedSlots(visitor, registers, stackBase);
    }

    bool HasRegisterRoots() const
    {
        return regRoot.CountRootSlots() != 0 || oopRegRoot.CountRootSlots() != 0 ||
            derivedPtr.CountRootSlots().derivedRegs != 0;
    }

    StackMapRootCounts CountRootSlots() const
    {
        StackMapRootCounts counts;
        counts.baseSlots = slotRoot.CountRootSlots();
        const RootVisitor countRow = [&counts](ObjectRef&) { ++counts.baseSlots; };
        baseSlotRow.Visit(countRow, stackBase);
        counts.baseRegs = regRoot.CountRootSlots();
        StackMapRootCounts derivedCounts = derivedPtr.CountRootSlots();
        counts.derivedSlots = derivedCounts.derivedSlots;
        counts.derivedRegs = derivedCounts.derivedRegs;
        return counts;
    }

private:
    void VisitSlotRow(const StackPtrSlotRow& row, const RootVisitor& visitor, const SlotDebugVisitor& debugFunc) const
    {
        if (debugFunc == nullptr) {
            row.Visit(visitor, stackBase);
            return;
        }
        const RootVisitor traced = [this, &visitor, &debugFunc](ObjectRef& slot) {
            debugFunc(static_cast<SlotBias>(reinterpret_cast<Uptr>(&slot) - stackBase), slot.LoadPlain());
            visitor(slot);
        };
        row.Visit(traced, stackBase);
    }

    DerivedPtr derivedPtr;
    SlotRoot oopSlotRoot;
    RegRoot oopRegRoot;
    // Set only by the borrowing constructor, which leaves the SlotRoots empty.
    StackPtrSlotRow baseSlotRow;
    StackPtrSlotRow oopSlotRow;
};

class MethodMap : public StackMap {
public:
    explicit MethodMap(Uptr base) : StackMap(base) {}
    MethodMap(bool valid, Uptr base, const StackMapEntry& entry)
        : StackMap(valid, base), lineNum(entry.BuildLineNum()) {}
    ~MethodMap() override = default;
    LineNum GetLineNum() const { return lineNum; }

private:
    LineNum lineNum = 0;
};

// StackPtr means pointer to the address on the stack;
class StackPtrMap : public StackMap {
public:
    StackPtrMap(Uptr base, PrologueRegisterClosure&& prologue)
        : StackMap(base), calleeSavedPrologue(std::move(prologue)) {}
    StackPtrMap(bool valid, Uptr base, const StackMapEntry& entry, PrologueRegisterClosure&& prologue)
        : StackMap(valid, base), calleeSavedPrologue(std::move(prologue)),
          gcSlotRoot(entry.BuildSlotRoot()), gcRegRoot(entry.BuildRegRoot()),
          stackPtrSlotRoot(entry.BuildStackSlotRoot()), stackPtrRegRoot(entry.BuildStackRegRoot()),
          derivedPtr(entry.BuildDerivedPtrRoot()) {}

    ~StackPtrMap() override = default;
    StackPtrMap(StackPtrMap&& other)
        : StackMap(std::move(other)), calleeSavedPrologue(std::move(other.calleeSavedPrologue)),
          gcSlotRoot(std::move(other.gcSlotRoot)), gcRegRoot(other.gcRegRoot),
          stackPtrSlotRoot(std::move(other.stackPtrSlotRoot)), stackPtrRegRoot(other.stackPtrRegRoot),
          derivedPtr(other.derivedPtr), rootsList(std::move(other.rootsList)) {}
    StackPtrMap& operator=(StackPtrMap&& other)
    {
        if (this == &other) {
            return *this;
        }
        StackMap::operator=(std::move(other));
        this->calleeSavedPrologue = std::move(other.calleeSavedPrologue);
        this->gcSlotRoot = std::move(other.gcSlotRoot);
        this->gcRegRoot = other.gcRegRoot;
        this->stackPtrSlotRoot = std::move(other.stackPtrSlotRoot);
        this->stackPtrRegRoot = other.stackPtrRegRoot;
        this->derivedPtr = other.derivedPtr;
        this->rootsList = std::move(other.rootsList);
        return *this;
    }

    bool VisitReg(const StackPtrVisitor& traceAndFixPtrVisitor, const StackPtrVisitor& fixPtrVisitor,
                  const RegDebugVisitor& debugFunc, const RegSlotsMap& regSlotsMap)
    {
        // Reuse GC interface
        return gcRegRoot.VisitGCRoots(traceAndFixPtrVisitor, debugFunc, regSlotsMap, &rootsList) &&
            VisitStackPointerRegs(fixPtrVisitor, debugFunc, regSlotsMap);
    }

    bool VisitStackPointerRegs(const StackPtrVisitor& visitor, const RegDebugVisitor& debugFunc,
                               const RegSlotsMap& registers)
    {
        return stackPtrRegRoot.VisitGCRoots(visitor, debugFunc, registers);
    }

    // Zero-allocation traversal for ZStackWatermark (no rootsList push_back):
    // covers both gcRegRoot and stackPtrRegRoot (closes bug0x1 gcRegRoot symmetry gap).
    bool VisitAllStackPointerRegs(const StackPtrVisitor& visitor, const RegSlotsMap& regSlotsMap,
                                  const RegDebugVisitor& debugFunc = nullptr) const
    {
        return gcRegRoot.VisitGCRoots(visitor, debugFunc, regSlotsMap) &&
            stackPtrRegRoot.VisitGCRoots(visitor, debugFunc, regSlotsMap);
    }

    bool VisitAllDerivedStackPointers(const StackPtrVisitor& visitor, const RegSlotsMap& registers) const
    {
        return derivedPtr.VisitAllDerivedSlots(visitor, registers, stackBase);
    }

    bool HasGCRegisterRoots() const
    {
        return gcRegRoot.CountRootSlots() != 0 || derivedPtr.CountRootSlots().derivedRegs != 0;
    }

    void VisitSlot(const StackPtrVisitor& traceAndFixPtrVisitor, const StackPtrVisitor& fixPtrVisitor,
                   const SlotDebugVisitor& debugFunc)
    {
        // Reuse GC interface
        gcSlotRoot.VisitGCRoots(traceAndFixPtrVisitor, debugFunc, stackBase, &rootsList);
        stackPtrSlotRoot.VisitGCRoots(fixPtrVisitor, debugFunc, stackBase);
    }

    // Zero-allocation traversal for ZStackWatermark (no rootsList push_back):
    // covers both gcSlotRoot and stackPtrSlotRoot.
    void VisitAllStackPointerSlots(const StackPtrVisitor& visitor,
                                   const SlotDebugVisitor& debugFunc = nullptr) const
    {
        gcSlotRoot.VisitGCRoots(visitor, debugFunc, stackBase);
        stackPtrSlotRoot.VisitGCRoots(visitor, debugFunc, stackBase);
    }

    void VisitDerivedPtr(const DerivedPtrVisitor& derivedVisitor, const RegSlotsMap& regSlotsMap)
    {
        for (auto it = rootsList.begin(); it != rootsList.end(); ++it) {
            if (!derivedPtr.VisitDerivedPtrForStackGrow(derivedVisitor, nullptr, regSlotsMap, *it, stackBase)) {
                break;
            }
        }
    }

    void RecordCalleeSaved(RegSlotsMap& regSlotsMap) const
    {
        calleeSavedPrologue.RecordCalleeSaved(regSlotsMap, stackBase);
    }

protected:
    PrologueRegisterClosure calleeSavedPrologue;
    // The gcXxxxRoot table mainly stores pointers to objects abort GC on the heap.
    // Some pointers are assigned to the stack after escape analysis.
    // So we're going to parse nonEscaptedXxxxRoot tables to find the non-escaped pointers.
    SlotRoot gcSlotRoot;
    RegRoot gcRegRoot;
    SlotRoot stackPtrSlotRoot;
    RegRoot stackPtrRegRoot;
    DerivedPtr derivedPtr;
    std::list<BasePtrType> rootsList;
};

class StackMapBuilder {
public:
    StackMapBuilder(uintptr_t start, uintptr_t frame, uintptr_t base)
        : startPC(start), framePC(frame), stackBase(base), funcDesc(nullptr) {}
    StackMapBuilder(uintptr_t start, uintptr_t frame, uintptr_t base, uint64_t *pFuncDesc)
        : startPC(start), framePC(frame), stackBase(base), funcDesc(pFuncDesc) {}
    ~StackMapBuilder() = default;

    // The caller holds its metadata read scope until both map views have been visited.
    static FuncDescRef GetFrameDescriptor(const FrameInfo& frame)
    {
        // A recorded frame can outlive the scope that resolved it. Reacquire
        // its descriptor on loaders that can actually unmap an image.
        if (ElfUnloadQuiescence::RetainsNativeImages() && frame.GetFuncDesc() != nullptr) {
            return frame.GetFuncDesc();
        }
        return MFuncDesc::GetFuncDesc(reinterpret_cast<Uptr>(frame.GetStartProc()));
    }

    static StackMapEntry GetFrameEntry(const FrameInfo& frame, FuncDescRef descriptor,
                                       FrameSlotRows* slotRows = nullptr)
    {
        const auto start = reinterpret_cast<Uptr>(frame.GetStartProc());
        const auto pc = reinterpret_cast<Uptr>(frame.mFrame.GetIP());
        const auto table = descriptor->GetStackMap();
        CHECK_DETAIL(table != nullptr, "managed frame missing stackmap startPC=%p ip=%p",
                     frame.GetStartProc(), frame.mFrame.GetIP());
        return DecodeEntry(FramePrologue(table, false), start, pc, true, slotRows, true);
    }

private:
    static StackMapEntry DecodeEntry(const FramePrologue& prologue, Uptr start, Uptr pc, bool countDerivedRows,
                                     FrameSlotRows* slotRows, bool requireFound = false)
    {
        const U32 format = prologue.GetSlotFormat();
        StackMapTable frames(prologue.GetNextTable(), format);
        const auto found = frames.FindRow(start, pc);
        const auto lookup = found.result;
        if (requireFound) {
            CHECK_DETAIL(lookup == StackMapLookupResult::FOUND,
                         "managed frame missing stackmap entry startPC=%p ip=%p off=0x%zx reason=%u records=%u",
                         reinterpret_cast<const void*>(start), reinterpret_cast<const void*>(pc),
                         static_cast<size_t>(pc - start), static_cast<unsigned>(lookup),
                         static_cast<unsigned>(frames.GetRecordNum()));
        }
        if (lookup != StackMapLookupResult::FOUND) { return StackMapEntry(false); }
        const auto indices = frames.GetIdxSet(found);
        RegTable regs(frames.GetNextTable());
        StackPtrSlotTable slots(regs.GetNextTable(), format);
        LineNumTable lines(slots.GetNextTable());
        DerivedPtrTable derived(lines.GetNextTable(), frames.GetRegBitsLen(), frames.GetSlotBitsLen());
        if (slotRows != nullptr) {
            const auto rowAt = [&slots](U32 idx) { return idx == 0 ? StackPtrSlotRow{} : slots.GetRow(idx - 1); };
            *slotRows = { rowAt(indices.slotIdx), rowAt(indices.oopSlotIdx), rowAt(indices.stackSlotIdx) };
        }
        const U32 rows = countDerivedRows && indices.derivedPtrIdx != 0
            ? frames.GetDerivedPtrRows(indices.derivedPtrIdx, derived.GetRecordNum()) : 0;
        return StackMapEntry(indices, regs, slots, lines, derived, rows, true);
    }

public:
    template<class MapType>
    MapType Build(bool countDerivedRows = std::is_same<MapType, StackPtrMap>::value,
                  bool requireFound = false) const
    {
        ElfUnloadQuiescence::ReadScope metadataReader;
        const auto desc = funcDesc != nullptr ? reinterpret_cast<FuncDescRef>(funcDesc) :
            MFuncDesc::GetFuncDesc(startPC);
        CHECK_DETAIL(desc != nullptr, "managed frame missing funcdesc startPC=%p ip=%p",
                     reinterpret_cast<const void*>(startPC), reinterpret_cast<const void*>(framePC));
        const auto table = desc->GetStackMap();
        CHECK_DETAIL(table != nullptr, "managed frame missing stackmap startPC=%p ip=%p",
                     reinterpret_cast<const void*>(startPC), reinterpret_cast<const void*>(framePC));
        FramePrologue prologue(table);
        auto entry = DecodeEntry(prologue, startPC, framePC, countDerivedRows, nullptr, requireFound);
        auto closure = prologue.TakeRegisters();
        if (!entry.IsValid()) {
            return MapType(stackBase, std::move(closure));
        }
        return MapType(true, stackBase, entry, std::move(closure));
    }

    StackMapInvalidReason GetInvalidReason() const
    {
        ElfUnloadQuiescence::ReadScope metadataReader;
        auto head = CompressedStackMapHead::GetStackMapHead(startPC, funcDesc, framePC);
        return head.GetInvalidReason(startPC, framePC);
    }

protected:
    uintptr_t startPC;
    uintptr_t framePC;
    uintptr_t stackBase;
    uint64_t *funcDesc;
};

// Compiled GC frames do not publish callee-saved locations (HotSpot
// frame_x86.inline.hpp:455-464). Prologues belong only to movable-stack pointers.
template<>
inline HeapReferenceMap StackMapBuilder::Build<HeapReferenceMap>(bool countDerivedRows, bool requireFound) const
{
    ElfUnloadQuiescence::ReadScope metadataReader;
    (void)requireFound;
    auto head = CompressedStackMapHead::GetStackMapHead(startPC, funcDesc, framePC);
    auto entry = head.GetStackMapEntry(startPC, framePC, countDerivedRows);
    return entry.IsValid() ? HeapReferenceMap(true, stackBase, entry) : HeapReferenceMap(stackBase);
}

// specialization for MethodMap which avoids using malloc().
template<>
inline MethodMap StackMapBuilder::Build<MethodMap>(bool countDerivedRows, bool requireFound) const
{
    ElfUnloadQuiescence::ReadScope metadataReader;
    (void)countDerivedRows;
    (void)requireFound;
    auto head = CompressedStackMapHead::GetStackMapHead(startPC, funcDesc, framePC);
    auto entry = head.GetStackMapEntry(startPC, framePC);
    if (!entry.IsValid()) {
        return MethodMap(stackBase);
    }
    return MethodMap(true, stackBase, entry);
}
} // namespace MapleRuntime
#endif // MRT_STACKMAP_H
