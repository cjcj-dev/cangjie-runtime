// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include "StackMetadataHelper.h"

#include "StackMap/StackMap.h"

#ifdef CJCJ_SELFHOST_LOADER_EH_LEAF
extern "C" uint32_t _CN6rt_obj23rtStackMapDecodeLineNumHPhrrb(
    const uint8_t* stackMapPtr, uintptr_t funcStartPC, uintptr_t framePC, bool hasStackPointerMap);
#endif

namespace MapleRuntime {
// Normally, the file-level line number information will be returned.
// If it returns 0, it means that the file-level line number information
// cannot be found.
uint32_t StackMetadataHelper::GetLineNumber() const
{
    if (funcDesc == nullptr) {
        // No valid function descriptor for this frame: no line number information.
        return 0;
    }
#ifdef CJCJ_SELFHOST_LOADER_EH_LEAF
    ElfUnloadQuiescence::ReadScope metadataReader;
    const auto* stackMapPtr = reinterpret_cast<const uint8_t*>(reinterpret_cast<FuncDescRef>(funcDesc)->GetStackMap());
    CHECK_DETAIL(stackMapPtr != nullptr, "managed frame missing stackmap startPC=%p ip=%p",
                 reinterpret_cast<const void*>(funcStartAddress), reinterpret_cast<const void*>(funcPC));
    return _CN6rt_obj23rtStackMapDecodeLineNumHPhrrb(
        stackMapPtr, funcStartAddress, reinterpret_cast<uintptr_t>(funcPC), CangjieRuntime::HasStackPointerMap());
#else
    StackMapBuilder stackMapBuild(funcStartAddress, reinterpret_cast<uintptr_t>(funcPC), 0, funcDesc);

    MethodMap methodMap = stackMapBuild.Build<MethodMap>();
    // If the matching stackmap information is not found by pc,
    // the line number is 0
    return methodMap.IsValid() ? methodMap.GetLineNum() : 0;
#endif
}
} // namespace MapleRuntime
