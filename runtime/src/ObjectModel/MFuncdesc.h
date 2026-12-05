// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#ifndef MRT_MFUNC_DESC_H
#define MRT_MFUNC_DESC_H

#include "Common/Dataref.h"
#include "Common/StackType.h"

namespace MapleRuntime {
class MFuncDesc {
public:
    inline Uptr* GetStackMap() const;
    inline U32 GetCodeSize() const;
    static constexpr U32 FLAG_HAS_RETURN_POLL = 1u << 0;
    static constexpr U32 FLAG_PRECISE_STACK_PTR_MAP = 1u << 1;
    static constexpr U32 FLAG_MAY_HOLD_STACK_OUT_PTR = 1u << 2;
    inline bool HasPreciseStackPtrMap() const;
    inline bool MayHoldStackOutPtr() const;
    inline bool HasReturnPoll() const;
    inline Uptr* GetEHTable() const;
    inline CString GetFuncName() const;
    inline CString GetFuncDir() const;
    inline CString GetFuncFilename() const;
    inline int8_t GetStackTraceFormat() const;
    CString GetStringFromDict(U32 offset) const;

    static FuncDescRef GetFuncDesc(FrameAddress *fa);
    static FuncDescRef GetFuncDesc(Uptr startPC, Uptr hintDescriptor = 0);

private:
    DataRefOffset32<Uptr> stackMap;
    U32 codeSize;
    U32 name;
    U32 directory;
    U32 filename;
    U32 dictOffsets;
#ifdef __APPLE__
    DataRefOffset64<Uptr> ehTable;
#else
    DataRefOffset32<Uptr> ehTable;
#endif

    U32 returnPollFlag;

    DISABLE_CLASS_IMPLICIT_CONSTRUCTORS(MFuncDesc);
    DISABLE_CLASS_IMPLICIT_DESTRUCTION(MFuncDesc);

    static constexpr U32 STACK_OFFSET_IN_APPLE = 16u;
    static constexpr uint32_t START_PC_OFFSET = 4u;
};
} // namespace MapleRuntime
#endif // MRT_MFUNC_DESC_H
