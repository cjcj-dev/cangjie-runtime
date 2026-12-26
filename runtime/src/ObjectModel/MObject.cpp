// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include "Base/Log.h"
#include "Heap/shared/threadLocalMemAllocator.hpp"
#include "MObject.inline.h"
#include "Inspector/CjAllocData.h"
#ifdef CJCJ_SELFHOST_LOADER
extern "C" uint32_t _CN9rt_loader14omTypeIsObjectHm(uint64_t typeInfo);
extern "C" uint64_t _CN9rt_loader12omObjectInitHmm(uint64_t object, uint64_t typeInfo);
#endif

namespace MapleRuntime {
MObject* MObject::NewObject(TypeInfo* ti, MSize size, AllocType allocType)
{
    bool alreadyZeroed;
    auto addr = ThreadLocalMemAllocator::AllocateForInitialization(size, allocType, alreadyZeroed);
    if (LIKELY(addr != NULL_ADDRESS)) {
        if (!alreadyZeroed) { ClearMemory(addr, size); }
#ifdef CJCJ_SELFHOST_LOADER
        static_assert(sizeof(StateWord) == 8 && ObjectState::NORMAL == 0 && StateWord::ADDRESS_BIT_COUNT == 48,
            "object header layout of `omObjectInit`");
        (void)_CN9rt_loader12omObjectInitHmm(addr, reinterpret_cast<Uptr>(ti));
#else
        (void)SetClassInfo(addr, ti);
#endif
    } else {
        return nullptr;
    }
#if defined(__OHOS__) && (__OHOS__ == 1)
    if (CjAllocData::GetCjAllocData()->IsRecording()) {
        CjAllocData::GetCjAllocData()->RecordAllocNodes(ti, size);
    }
#endif
    return Cast<MObject>(addr);
}

MObject* MObject::NewPinnedObject(TypeInfo* ti, MSize size)
{
#ifdef CJCJ_SELFHOST_LOADER
    CHECK_DETAIL(_CN9rt_loader14omTypeIsObjectHm(reinterpret_cast<Uptr>(ti)) != 0, "must be object class.");
#else
    CHECK_DETAIL(ti->IsObjectType() == true, "must be object class.");
#endif
    // ZGC zCollectedHeap.cpp:153-155: every heap object uses ordinary allocation.
    return NewObject(ti, size, AllocType::MOVEABLE_OBJECT);
}
} // namespace MapleRuntime
