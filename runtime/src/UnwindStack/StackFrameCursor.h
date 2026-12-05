// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#ifndef MRT_STACK_FRAME_CURSOR_H
#define MRT_STACK_FRAME_CURSOR_H

#include <cstddef>
#include <vector>

#include "Base/InlineBuffer.h"
#include "Common/StackType.h"
#include "StackMap/StackMapTypeDef.h"
#include "UnwindStack/StackInfo.h"

namespace MapleRuntime {

class Mutator;
class HeapReferenceMap;

// Persistent frame stream shared by eager drains and watermark iteration.
class StackFrameCursor {
public:
    explicit StackFrameCursor(const UnwindContext& topFrame);

    explicit StackFrameCursor(const std::vector<FrameInfo>& frames) : stream(frames) { stream.Start(); }
    explicit StackFrameCursor(const std::vector<FrameInfo*>& frames) : stream(frames) { stream.Start(); }

    size_t Cursor() const { return index; }
    bool Done() const { return stream.IsDone(); }
    const FrameInfo* CurrentFrame() const
    {
        return Done() ? nullptr : &stream.Current();
    }
    void Advance()
    {
        if (!Done()) {
            stream.Next();
            ++index;
        }
    }
    const RegSlotsMap& RegMap() const { return stream.RegisterMap(); }
    void Rebase(intptr_t offset) { stream.Rebase(offset); }

    // Process exactly one frame (barrier-frame or stub bookkeeping), advance cursor.
    // Returns false when already done.
    //
    // derivedPtrVisitor is optional only because the oracles do not have one. A
    // scan that marks must pass it: stack maps carry base/derived pairs, and ZGC
    // marks both together in the oopmap walk (zMark.cpp:691-692
    // ZUncoloredRoot::mark). Dropping the pair is how introot's hang happened --
    // an array whose only root was RawArray+8 went unmarked and its region was
    // reclaimed under it.
    bool ProcessOne(const RootVisitor& visitor, Mutator& mutator,
                    const DerivedPtrVisitor* derivedPtrVisitor = nullptr, bool young = false,
                    void* const* interpreterState = nullptr);

    // Drain remaining frames.
    void ProcessAll(const RootVisitor& visitor, Mutator& mutator,
                    const DerivedPtrVisitor* derivedPtrVisitor = nullptr, bool young = false,
                    const RootVisitor* interpreterVisitor = nullptr);

    // Resume from a watermark-published frame index (stackwm #1).
    // Replays stub bookkeeping for frames [0, resumeIndex) so RegSlotsMap matches a
    // ProcessOne drain that stopped at resumeIndex; then leaves index at resumeIndex.
    // Returns false if resumeIndex is out of range.
    // Shared per-frame dispatch used by the legacy full-stack loop and this cursor.
    struct ReturnRegisterRoot {
        ObjectRef* slot;
        BaseObject* object;
    };
    using ReturnRegisterRoots = InlineBuffer<ReturnRegisterRoot, 2>;
    // safepoint.cpp:818-824: return oops are named before the request is processed.
    static void CollectReturnRegisterRoots(const FrameInfo& frame, ReturnRegisterRoots& roots);
    static void ProcessManagedFrame(const RootVisitor& visitor, const DerivedPtrVisitor* derivedPtrVisitor,
                                    const RegSlotsMap& regSlotsMap, const FrameInfo& frame, Mutator& mutator);
    static void VisitManagedFrameRoots(HeapReferenceMap& map, const FrameInfo& frame, const RegSlotsMap& registers,
                                       const RootVisitor& visitor, const DerivedPtrVisitor* derivedPtrVisitor);
    static void ProcessFrame(const FrameInfo& frame, const RegSlotsMap& regSlotsMap, const RootVisitor& visitor,
                             Mutator& mutator, const DerivedPtrVisitor* derivedPtrVisitor = nullptr,
                             bool young = false, void* const* interpreterState = nullptr);

private:
    StackFrameStream stream;
    size_t index = 0;
};

} // namespace MapleRuntime

#endif // MRT_STACK_FRAME_CURSOR_H
