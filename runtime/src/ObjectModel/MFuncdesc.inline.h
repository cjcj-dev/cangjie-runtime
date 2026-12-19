// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#ifndef MRT_MFUNC_DESC_INLINE_H
#define MRT_MFUNC_DESC_INLINE_H

#include "Common/StackType.h"
#include "Loader/ElfUnloadQuiescence.h"
#include "MFuncdesc.h"

namespace MapleRuntime {
inline Uptr* MFuncDesc::GetStackMap() const { return stackMap.GetDataRef(); }

inline U32 MFuncDesc::GetCodeSize() const { return codeSize; }

inline bool MFuncDesc::HasReturnPoll() const
{
#ifdef __APPLE__
    static_assert(offsetof(MFuncDesc, returnPollFlag) == 32, "compiler layout FuncDescReturnPollOffsetMachO");
#else
    static_assert(offsetof(MFuncDesc, returnPollFlag) == 28, "compiler layout FuncDescReturnPollOffsetELF");
#endif
    return (returnPollFlag & FLAG_HAS_RETURN_POLL) != 0;
}

inline bool MFuncDesc::HasPreciseStackPtrMap() const
{
    return (returnPollFlag & FLAG_PRECISE_STACK_PTR_MAP) != 0;
}

inline bool MFuncDesc::MayHoldStackOutPtr() const
{
    return (returnPollFlag & FLAG_MAY_HOLD_STACK_OUT_PTR) != 0;
}

inline Uptr* MFuncDesc::GetEHTable() const
{
#ifdef __APPLE__
    return reinterpret_cast<Uptr*>(ehTable.refOffset);
#else
    return ehTable.GetDataRef();
#endif
}

inline CString MFuncDesc::GetFuncName() const { return GetStringFromDict(name); }

inline CString MFuncDesc::GetFuncDir() const { return GetStringFromDict(directory); }

inline CString MFuncDesc::GetFuncFilename() const { return GetStringFromDict(filename); }

inline int8_t MFuncDesc::GetStackTraceFormat() const
{
    Uptr base = reinterpret_cast<Uptr>(this);
    // 1: stack trace format flag size, 1 bytes
    return *(reinterpret_cast<const int8_t*>(dictOffsets + base - 1));
}

inline FuncDescRef MFuncDesc::GetFuncDesc(FrameAddress* fa)
{
    ElfUnloadQuiescence::ReadScope reader;
    FuncDescRef desc = reinterpret_cast<FuncDescRef>(
        *reinterpret_cast<U64*>(reinterpret_cast<uintptr_t>(fa) - STACK_OFFSET_IN_APPLE));
    return ElfUnloadQuiescence::IsLinkedAddress(reinterpret_cast<Uptr>(desc)) ? desc : nullptr;
}

inline FuncDescRef MFuncDesc::GetFuncDesc(Uptr startPC, Uptr hintDescriptor)
{
    ElfUnloadQuiescence::ReadScope reader;
    if (ElfUnloadQuiescence::IsManagedAddress(startPC)) {
        return reinterpret_cast<FuncDescRef>(ElfUnloadQuiescence::FindFunctionDescriptor(startPC, hintDescriptor));
    }
    if (!ElfUnloadQuiescence::IsLinkedAddress(startPC)) {
        return nullptr;
    }
#ifdef __APPLE__
    return reinterpret_cast<FuncDescRef>(ElfUnloadQuiescence::FindFunctionDescriptor(startPC, hintDescriptor));
#else
    (void)hintDescriptor;
    DataRefOffset32<MFuncDesc>* offset =
        reinterpret_cast<DataRefOffset32<MFuncDesc>*>(startPC - START_PC_OFFSET);
    return offset->GetDataRef();
#endif
}
} // namespace MapleRuntime
#endif // MRT_MFUNC_DESC_INLINE_H
