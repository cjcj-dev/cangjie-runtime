// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#pragma once
#include "Heap/z/zMark.hpp"
#include "Common/BaseObject.inline.h"
#include "Heap/z/zAddress.inline.hpp"
#include "Mutator/ThreadLocal.h"


namespace MapleRuntime {
// ZMark::mark_object (zMark.inline.hpp:48-87). Input is already current.
template<bool resurrect, bool gcThread, bool follow, bool finalizable>
inline void ZMark::MarkObject(zaddress address)
{
    MarkObject<resurrect, gcThread, follow, finalizable>(address, Heap::page(address), nullptr);
}

template<bool resurrect, bool gcThread, bool follow, bool finalizable>
inline void ZMark::MarkObject(zaddress address, ZPage* page, MarkThreadLocalStacks* localStacks, MarkLiveCache* cache)
{
    (void)to_object(address);
    if (page->IsAllocating()) {
        return;
    }

#if defined(CJCJ_SELFHOST_ZGC_HEAP)
    if constexpr (gcThread && follow && !finalizable && !resurrect) {
        // Prefetch this object's mark bits and mark the one parked longest instead.
        if (cache != nullptr && cache->DefersMarks()) {
            uint64_t parked = raw(address);
            if (!cache->DeferMark(parked, page, page->livemap_word_address(address))) {
                return;
            }
            address = to_zaddress(parked);
        }
    }
#endif

    const bool markBeforePush = gcThread;
    bool incLive = false;
    if (markBeforePush) {
        if (!page->mark_object(address, finalizable, incLive)) {
            return;
        }
    } else {
        if (page->is_object_marked(address, finalizable)) {
            return;
        }
    }

    if (resurrect) {
        terminate.SetResurrected(true);
    }
    CHECK(page->IsYoungRegion() == (generation == MarkingStacks::MarkingGeneration::YOUNG));
    if constexpr (gcThread && follow && !finalizable && !resurrect) {
        // The array worker already owns the mark bit and a live-byte cache.
        // For a leaf, accounting is the entire remaining MarkAndFollow job.
        if (cache != nullptr) {
            DCHECK_D(page->IsRelocatable(), "mark consumer requires a relocatable page");
            BaseObject* object = to_object(address);
            TypeInfo* klass = object->GetTypeInfoInline();
            if (!klass->HasRefField() && !klass->IsReferenceType()) {
                if (incLive) {
                    cache->IncLive(page, AlignUp(object->GetSize(klass), page->object_alignment()));
                }
                return;
            }
        }
    }
    MarkThreadLocalStacks& stacks = localStacks != nullptr ? *localStacks : Stacks();
    const size_t stripe = stripes.StripeIndexForAddress(raw(address));
    const MarkStackEntry entry(untype(ZAddress::offset(address)), !markBeforePush, incLive, follow, finalizable);
    const bool publish = !gcThread;
    stacks.Push(stripes, stripe, entry, publish);
}
}
