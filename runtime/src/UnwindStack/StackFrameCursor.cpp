// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#include "UnwindStack/StackFrameCursor.h"

#include "Heap/z/zAddress.inline.hpp"
#include "Heap/z/zMark.hpp"
#include "Interpreter/InterpreterSpecific.h"
#include "Loader/ElfUnloadQuiescence.h"

namespace MapleRuntime {

StackFrameCursor::StackFrameCursor(const UnwindContext& topFrame) : stream(&topFrame)
{
    stream.Start();
}

void StackFrameCursor::ProcessFrame(const FrameInfo& frame, const RegSlotsMap& regSlotsMap, const RootVisitor& visitor,
                                    Mutator& mutator, const DerivedPtrVisitor* derivedPtrVisitor, bool young,
                                    void* const* interpreterState)
{
#ifdef __arm__
    switch (frame.GetFrameType()) {
        case FrameType::MANAGED: {
            (void)young;
            StackFrameCursor::ProcessManagedFrame(visitor, derivedPtrVisitor, regSlotsMap, frame, mutator);
            break;
        }
        case FrameType::STACKGROW:
            LOG(RTLOG_FATAL, "STACKGROW frame is not supported in Process");
            break;
        // safepoint.cpp:794-837: return oops belong to HandleReturnSafepoint.
        // The stream updates saved-register locations; this stub has no roots.
        case FrameType::RETURN_SAFEPOINT:
        case FrameType::SAFEPOINT:
        case FrameType::C2R_STUB:
        case FrameType::C2N_STUB:
        case FrameType::EXSLUSIVE:
        default:
            // Locations are published by StackFrameStream::Next, not by the consumer.
            // oopMap.cpp:504-510 rejects a second update of the same frame.
            break;
    }
#else
    switch (frame.GetFrameType()) {
        case FrameType::MANAGED: {
            (void)young;
            StackFrameCursor::ProcessManagedFrame(visitor, derivedPtrVisitor, regSlotsMap, frame, mutator);
            break;
        }
        // safepoint.cpp:794-837: return oops belong to HandleReturnSafepoint.
        // The stream updates saved-register locations; this stub has no roots.
        case FrameType::RETURN_SAFEPOINT:
        case FrameType::SAFEPOINT:
        case FrameType::STACKGROW:
        case FrameType::C2R_STUB:
        case FrameType::C2N_STUB:
        case FrameType::EXSLUSIVE:
#ifdef INTERPRETER_ENABLED
        case FrameType::INTERPRETER_C2I:
        case FrameType::INTERPRETER_I2I:
        case FrameType::INTERPRETER_I2N:
            break;
        case FrameType::INTERPRETER: {
            // ZGC frame.cpp:1166-1167 dispatches interpreted oop maps from the
            // same per-frame root walk used by ZStackWatermark::process.
            // The current interpreter ABI owns state only during this callback;
            // no visiting state is retained across a lazy watermark return.
            auto visit = [&](DYN_VisitingState state) {
                if (derivedPtrVisitor == nullptr) {
                    VisitInterpreterFrameRootsMarking(state, frame, &visitor);
                } else {
                    VisitInterpreterFrameRootsAdjusting(state, frame, &visitor, derivedPtrVisitor);
                }
            };
            if (interpreterState != nullptr) {
                visit(*interpreterState);
            } else {
                IterateFramesWithState(mutator.interpreterCJThreadData,
                    [](DYN_VisitingState state, void* context) {
                        (*static_cast<decltype(visit)*>(context))(state);
                    }, &visit);
            }
            break;
        }
#endif
        default:
            break;
    }
    (void)mutator;
#endif
}

void StackFrameCursor::CollectReturnRegisterRoots(const FrameInfo& frame, std::vector<ReturnRegisterRoot>& roots)
{
#if defined(__x86_64__) || defined(__aarch64__)
    RegSlotsMap saved;
    RegRoot::RecordStubAllRegister(saved, reinterpret_cast<Uptr>(frame.mFrame.GetFA()));
    saved.allRegistersSaved = false;
#if defined(__x86_64__)
    constexpr RegisterNum startRegister = R10;
    constexpr RegisterNum siteRegister = R11;
#ifdef __APPLE__
    constexpr RegisterNum descRegister = R9;
#endif
#else
    constexpr RegisterNum startRegister = X17;
    constexpr RegisterNum siteRegister = X16;
#ifdef __APPLE__
    constexpr RegisterNum descRegister = X10;
#endif
#endif
    if (saved.addrMap[startRegister] == nullptr || saved.addrMap[siteRegister] == nullptr) {
        return;
    }
    const uintptr_t startPC = *reinterpret_cast<uintptr_t*>(saved.addrMap[startRegister]);
    const uintptr_t sitePC = *reinterpret_cast<uintptr_t*>(saved.addrMap[siteRegister]);
    if (startPC == 0 || sitePC == 0) {
        return;
    }
    ElfUnloadQuiescence::ReadScope metadataReader;
    // safepoint.cpp:818-839 / codeCache.cpp:750-759: the returned frame
    // is gone; resolve its map by PC before protecting the saved return oop.
#ifdef __APPLE__
    // Mach-O lacks COMDAT groups, so ld64 can retain multiple __cjfuncmap
    // descriptors for a coalesced startPC; the return-poll stub carries the
    // surviving function's descriptor address in descRegister to disambiguate.
    const uintptr_t hintDescriptor = saved.addrMap[descRegister] != nullptr
        ? *reinterpret_cast<uintptr_t*>(saved.addrMap[descRegister])
        : 0;
    const auto descriptor = MFuncDesc::GetFuncDesc(startPC, hintDescriptor);
#else
    const auto descriptor = MFuncDesc::GetFuncDesc(startPC);
#endif
    CHECK_DETAIL(descriptor != nullptr, "return frame missing funcdesc startPC=%p ip=%p",
                 reinterpret_cast<const void*>(startPC), reinterpret_cast<const void*>(sitePC));
    StackMapBuilder builder(startPC, sitePC, 0, reinterpret_cast<uint64_t*>(descriptor));
    HeapReferenceMap map = builder.Build<HeapReferenceMap>();
    CHECK_DETAIL(map.IsValid() || builder.GetInvalidReason() == StackMapInvalidReason::ZERO_ROOT_INDICES,
                 "return frame missing stackmap entry startPC=%p ip=%p desc=%p reason=%u",
                 reinterpret_cast<const void*>(startPC), reinterpret_cast<const void*>(sitePC),
                 reinterpret_cast<const void*>(descriptor), static_cast<unsigned>(builder.GetInvalidReason()));
    if (!map.IsValid()) { return; }
    RootVisitor capture = [&roots](RootSlot& slot) {
        BaseObject* object = to_object(safe(slot.LoadPlain()));
        if (object != nullptr) {
            roots.push_back(ReturnRegisterRoot { &slot, object });
        }
    };
    (void)map.VisitRegRoots(capture, nullptr, saved);
#else
    (void)frame;
    (void)roots;
#endif
}

bool StackFrameCursor::ProcessOne(const RootVisitor& visitor, Mutator& mutator,
                                  const DerivedPtrVisitor* derivedPtrVisitor, bool young,
                                  void* const* interpreterState)
{
    if (Done()) {
        return false;
    }

    const FrameInfo frame = *CurrentFrame();
    const bool returning = frame.GetFrameType() == FrameType::RETURN_SAFEPOINT;
    if (returning) { Advance(); }
    ProcessFrame(frame, RegMap(), visitor, mutator, derivedPtrVisitor, young, interpreterState);
    if (!returning) { Advance(); }
    return true;
}

void StackFrameCursor::ProcessAll(const RootVisitor& visitor, Mutator& mutator,
                                  const DerivedPtrVisitor* derivedPtrVisitor, bool young,
                                  const RootVisitor* interpreterVisitor)
{
    while (!Done()) {
#ifdef INTERPRETER_ENABLED
        if (CurrentFrame()->GetFrameType() == FrameType::INTERPRETER) {
            // Preserve the existing eager API's one state for all subsequent
            // interpreted frames, including mixed compiled/interpreted chains.
            auto remaining = [&](DYN_VisitingState state) {
                while (!Done()) {
                    const RootVisitor& roots = CurrentFrame()->GetFrameType() == FrameType::INTERPRETER &&
                        interpreterVisitor != nullptr ? *interpreterVisitor : visitor;
                    ProcessOne(roots, mutator, derivedPtrVisitor, young, &state);
                }
            };
            IterateFramesWithState(mutator.interpreterCJThreadData,
                [](DYN_VisitingState state, void* context) {
                    (*static_cast<decltype(remaining)*>(context))(state);
                }, &remaining);
            return;
        }
#else
        (void)interpreterVisitor;
#endif
        ProcessOne(visitor, mutator, derivedPtrVisitor, young);
    }
}

} // namespace MapleRuntime

namespace MapleRuntime {

// HotSpot frame::oops_do_internal (frame.cpp:1166-1177) dispatches the
// managed frame map. Cangjie uses StackMapBuilder and a RegSlotsMap instead.
void StackFrameCursor::ProcessManagedFrame(const RootVisitor& visitor,
                                         const DerivedPtrVisitor* derivedPtrVisitor,
                                         const RegSlotsMap& regSlotsMap, const FrameInfo& frame, Mutator& mutator)
{
    ElfUnloadQuiescence::ReadScope metadataReader;
    uintptr_t startIP = reinterpret_cast<uintptr_t>(frame.GetStartProc());
#ifdef __APPLE__
    if (MFuncDesc::GetFuncDesc(frame.mFrame.GetFA()) == nullptr) {
#else
    if (MFuncDesc::GetFuncDesc(startIP) == nullptr) {
#endif
        return;
    }
    uintptr_t frameIP = reinterpret_cast<uintptr_t>(frame.mFrame.GetIP());
    uintptr_t frameAddress = reinterpret_cast<uintptr_t>(frame.mFrame.GetFA());
    StackMapBuilder builder = StackMapBuilder(startIP, frameIP, frameAddress);
    HeapReferenceMap heapMap = builder.Build<HeapReferenceMap>(true);
    SlotDebugVisitor slotDebugFunc = nullptr;
    RegDebugVisitor regDebugFunc = nullptr;
    DerivedPtrVisitor derived =
        derivedPtrVisitor != nullptr ? *derivedPtrVisitor : Mutator::MakeDerivedRootVisitor(visitor);
    if (heapMap.IsValid()) {
        heapMap.VisitDerivedPtr(derived, nullptr, regSlotsMap);
        heapMap.VisitSlotRoots(visitor, slotDebugFunc);
        if (!heapMap.VisitRegRoots(visitor, regDebugFunc, regSlotsMap)) {
            LOG(RTLOG_FATAL, "wrong reg info, start ip: %p frame pc: %p", reinterpret_cast<void*>(startIP),
                reinterpret_cast<void*>(frameIP));
        }
    }
}
}

