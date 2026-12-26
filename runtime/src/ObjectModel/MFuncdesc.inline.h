// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#ifndef MRT_MFUNC_DESC_INLINE_H
#define MRT_MFUNC_DESC_INLINE_H

#ifdef CJCJ_SELFHOST_LOADER_EH_LEAF
#include <cstdlib>
#include "Base/Log.h"
#endif
#include "Common/StackType.h"
#include "Loader/ElfUnloadQuiescence.h"
#include "MFuncdesc.h"

#ifdef CJCJ_SELFHOST_LOADER_EH_LEAF
extern "C" int64_t _CN9rt_loader22funcDescDecodeAtOffsetHmjPhl(
    uint64_t desc, uint32_t strRelOff, uint8_t* out, int64_t cap);
#endif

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

#ifdef CJCJ_SELFHOST_LOADER_EH_LEAF
inline CString MFuncDesc::GetStringFromDict(U32 offset) const
{
    char stackBuf[1024];
    const uint64_t descAddr = reinterpret_cast<uint64_t>(this);
    const int64_t len = _CN9rt_loader22funcDescDecodeAtOffsetHmjPhl(
        descAddr, offset, reinterpret_cast<uint8_t*>(stackBuf), static_cast<int64_t>(sizeof(stackBuf)));
    if (len <= 0) {
        return CString();
    }
    if (len < static_cast<int64_t>(sizeof(stackBuf))) {
        return CString(stackBuf);
    }
    const size_t heapCap = static_cast<size_t>(len) + 1;
    char* heapBuf = static_cast<char*>(malloc(heapCap));
    if (heapBuf == nullptr) {
        LOG(RTLOG_FATAL, "string decode: malloc failed! (size: %zu)", heapCap);
        return CString();
    }
    (void)_CN9rt_loader22funcDescDecodeAtOffsetHmjPhl(
        descAddr, offset, reinterpret_cast<uint8_t*>(heapBuf), static_cast<int64_t>(heapCap));
    CString result(heapBuf);
    free(heapBuf);
    return result;
}
#endif

inline CString MFuncDesc::GetFuncName() const { return GetStringFromDict(name); }

inline CString MFuncDesc::GetFuncDir() const { return GetStringFromDict(directory); }

inline CString MFuncDesc::GetFuncFilename() const { return GetStringFromDict(filename); }

inline int8_t MFuncDesc::GetStackTraceFormat() const
{
    Uptr base = reinterpret_cast<Uptr>(this);
    // 1: stack trace format flag size, 1 bytes
    return *(reinterpret_cast<const int8_t*>(dictOffsets + base - 1));
}

inline FuncDescRef MFuncDesc::GetFuncDesc(Uptr startPC, Uptr hintDescriptor)
{
    ElfUnloadQuiescence::ReadScope reader;
    return reinterpret_cast<FuncDescRef>(ElfUnloadQuiescence::FindFunctionDescriptor(startPC, hintDescriptor));
}
} // namespace MapleRuntime
#endif // MRT_MFUNC_DESC_INLINE_H
