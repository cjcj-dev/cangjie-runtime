// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include "Base/Log.h"
#include "Heap/shared/threadLocalMemAllocator.hpp"
#include "MObject.inline.h"
#include "Inspector/CjAllocData.h"
namespace MapleRuntime {
MObject* MObject::NewObject(TypeInfo* ti, MSize size, AllocType allocType)
{
    bool alreadyZeroed;
    auto addr = ThreadLocalMemAllocator::AllocateForInitialization(size, allocType, alreadyZeroed);
    if (LIKELY(addr != NULL_ADDRESS)) {
        if (!alreadyZeroed) { ClearMemory(addr, size); }
        (void)SetClassInfo(addr, ti);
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
    CHECK_DETAIL(ti->IsObjectType() == true, "must be object class.");
    // ZGC zCollectedHeap.cpp:153-155: every heap object uses ordinary allocation.
    return NewObject(ti, size, AllocType::MOVEABLE_OBJECT);
}
} // namespace MapleRuntime
