// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
#include "Heap/z/zThreadLocalData.hpp"
#include "Heap/z/zMark.hpp"
#include "Mutator/ThreadLocal.h"
#include "Mutator/ThreadSMR.h"
#include "Mutator/Mutator.h"
#include <mutex>

#if defined(CJCJ_SELFHOST_ZGC_CYCLE)
// Pure-Cangjie rt_zgc_cycle. No entry returns void: a Cangjie Unit result takes a hidden sret pointer.
extern "C" uint64_t CJCJ_ZRootsInstallMasks(void* data, const void* masks);
#endif

namespace MapleRuntime {
namespace {
std::mutex masksMutex;
ThreadGCData::Masks publishedMasks{};
}

void ThreadGCData::PublishMasks(const Masks& masks)
{
    std::lock_guard<std::mutex> lock(masksMutex);
    publishedMasks = masks;
}

ThreadGCData::Masks ThreadGCData::PublishedMasks()
{
    std::lock_guard<std::mutex> lock(masksMutex);
    return publishedMasks;
}

void ThreadGCData::InstallMasks(const Masks& masks)
{
#if defined(CJCJ_SELFHOST_ZGC_CYCLE)
    // HotSpot zThreadLocalData.hpp:73-91.
    static_assert(sizeof(Masks) == 40 && offsetof(Masks, loadGood) == 0 && offsetof(Masks, loadBad) == 8 &&
                  offsetof(Masks, markBad) == 16 && offsetof(Masks, storeGood) == 24 && offsetof(Masks, storeBad) == 32,
                  "ThreadGCData::Masks layout is shared with rt_zgc_cycle");
    static_assert(ThreadGCDataABI::LoadBadMask == ThreadGCDataABI::LoadGoodMask + 8 &&
                  ThreadGCDataABI::MarkBadMask == ThreadGCDataABI::LoadGoodMask + 16 &&
                  ThreadGCDataABI::StoreGoodMask == ThreadGCDataABI::LoadGoodMask + 24 &&
                  ThreadGCDataABI::StoreBadMask == ThreadGCDataABI::LoadGoodMask + 32,
                  "ThreadGCData mask words are shared with rt_zgc_cycle");
    CJCJ_ZRootsInstallMasks(&loadGoodMask, &masks);
#else
    loadGoodMask = masks.loadGood;
    loadBadMask = masks.loadBad;
    markBadMask = masks.markBad;
    storeGoodMask = masks.storeGood;
    storeBadMask = masks.storeBad;
#endif
}

bool ThreadGCData::FlushMarkStacks(ZMark& domain)
{
    const size_t index = domain.Generation() == MarkingStacks::MarkingGeneration::YOUNG ? 0 : 1;
    return markStacks[index].Flush(domain.Stripes());
}

void ThreadGCData::VisitOwners(
    const std::function<void(ThreadGCData&, Mutator*, ThreadLocalData*)>& visitor)
{
    // HotSpot runtime/threads.cpp:238-262: distinct Java and non-Java lists.
    {
        ThreadsListHandle threads;
        for (size_t i = 0; i < threads.length(); ++i) {
            Mutator* owner = threads.thread_at(i);
            auto lock = owner->LockLifecycle();
            if (!owner->IsGCDetached()) { visitor(owner->GetGCData(), owner, nullptr); }
        }
    }
    VisitNativeOwners([&](ThreadGCData& data, ThreadLocalData* tls) { visitor(data, nullptr, tls); });
}

void ThreadGCData::VisitNativeOwners(const std::function<void(ThreadGCData&, ThreadLocalData*)>& visitor)
{
    for (CleanThreadLocalData::Iterator it; !it.End(); it.Step()) {
        auto* owner = it.Current();
        visitor(owner->nativeData, owner->NativeTLS());
    }
}
} // namespace MapleRuntime
