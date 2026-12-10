// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#ifndef MRT_SCOPED_SAFEREGION_H
#define MRT_SCOPED_SAFEREGION_H

#include "Mutator/Mutator.inline.h"

namespace MapleRuntime {
// HotSpot interfaceSupport.inline.hpp:203-223: release an in-flight lock
// before processing a request while returning from the blocked state.
template<class Preprocess>
class MutatorBlockInVMPreprocess {
public:
    MutatorBlockInVMPreprocess(Mutator& mutator, Preprocess& preprocess)
        : mutator(mutator), preprocess(preprocess)
    {
        // interfaceSupport.inline.hpp:209-211 only transitions a thread that is
        // still in the VM. An outer saferegion stays as it is.
        if (mutator.InSaferegion()) {
            return;
        }
        UnwindContext& context = mutator.GetUnwindContext();
        // Save the top frame only. Stack growth and native transitions own anchorFA and status.
        if (mutator.IsManagedContext() && !context.HasStubAnchor()) {
            mutator.RejectInconsistentUnwindTop();
            savedTop = context.frameInfo;
            mutator.UpdateUnwindContext();
            published = true;
        }
        entered = mutator.EnterSaferegion(false);
    }
    ~MutatorBlockInVMPreprocess()
    {
        // interfaceSupport.inline.hpp:215-220 publishes the active state, then
        // runs the preprocess and the safepoint while the anchor is still the
        // frame captured on entry. Restoring the saved top first lets a new
        // epoch's on_safepoint observe only that saved top.
        if (entered) {
            mutator.DoLeaveSaferegion(preprocess);
        }
        if (published) {
            // An iterator started on this capture must finish before the top
            // changes. Both happen under the watermark lock, so a concurrent
            // start either sees the capture or the restored top.
            mutator.GetStackWatermark().restore_saved_top(savedTop);
        }
    }
    MutatorBlockInVMPreprocess(const MutatorBlockInVMPreprocess&) = delete;
    MutatorBlockInVMPreprocess& operator=(const MutatorBlockInVMPreprocess&) = delete;
private:
    Mutator& mutator;
    Preprocess& preprocess;
    FrameInfo savedTop;
    bool published = false;
    bool entered = false;
};

// Scoped guard for saferegion.
class ScopedEnterSaferegion {
public:
    ScopedEnterSaferegion() = delete;
    explicit ScopedEnterSaferegion(bool onlyForMutator = false) : mutator(Mutator::GetMutator())
    {
        const ThreadType threadType = ThreadLocal::GetThreadType();
        if (mutator == nullptr ||
            (onlyForMutator && (threadType == ThreadType::FP_THREAD || threadType == ThreadType::GC_THREAD ||
                               threadType == ThreadType::VM_THREAD))) {
            return;
        }

        UnwindContext& context = mutator->GetUnwindContext();
        if (!mutator->InSaferegion() && mutator->IsManagedContext() && !context.HasStubAnchor()) {
            mutator->RejectInconsistentUnwindTop();
            savedTop = context.frameInfo;
            mutator->UpdateUnwindContext();
            published = true;
        }
        stateChanged = mutator->EnterSaferegion(false);
    }

    ~ScopedEnterSaferegion()
    {
        if (LIKELY(stateChanged)) {
            (void)mutator->LeaveSaferegion();
        }
        if (published) {
            mutator->GetStackWatermark().restore_saved_top(savedTop);
        }
    }

private:
    Mutator* mutator;
    FrameInfo savedTop;
    bool stateChanged = false;
    bool published = false;
};

class ScopedObjectAccess {
public:
    ScopedObjectAccess() : mutator(Mutator::GetMutator()),
                           leavedSafeRegion(mutator == nullptr ? false : mutator->LeaveSaferegion()) {}

    ~ScopedObjectAccess()
    {
        if (LIKELY(leavedSafeRegion)) {
            // qemu use c++ thread local, it has issue with some cases for ZRT annotation, if reload again
            // fail on O3 and pass on O0 if load mutator again, not figureout why yet
            (void)mutator->EnterSaferegion(false);
        }
    }

private:
    Mutator* mutator{ nullptr };
    bool leavedSafeRegion;
};
} // namespace MapleRuntime

#endif // MRT_SCOPED_SAFEREGION_H
