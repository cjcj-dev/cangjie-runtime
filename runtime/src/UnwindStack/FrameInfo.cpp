// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include "Base/Types.h"
#include "Common/Aarch64StubLayout.h"
#include "Common/StackType.h"
#include "Common/TypeDef.h"
#include "os/Loader.h"
#include "StackMap/StackMap.h"
#include "StackMetadataHelper.h"
#include "Exception/EhFrameInfo.h"
#include "Loader/ElfUnloadQuiescence.h"

#ifdef _WIN64
#include "Common/Runtime.h"
#include "UnwindWin.h"
#endif

#ifdef CANGJIE_HWASAN_SUPPORT
#include "Sanitizer/SanitizerInterface.h"
#endif

#include <cstdarg>
#include <cstring>

namespace MapleRuntime {
namespace {
void SigAppend(char* buf, size_t cap, const char* fmt, ...)
{
    size_t len = strnlen(buf, cap);
    CHECK_IN_SIG(len < cap);
    va_list args;
    va_start(args, fmt);
    int n = vsprintf_s(buf + len, cap - len, fmt, args);
    va_end(args);
    CHECK_IN_SIG(n != -1);
}
} // namespace
// The sender SP comes from the frame that is still present, never from a
// guessed frame size at an already dismantled return site.
uintptr_t FrameInfo::CallerSP() const
{
#if !MRT_HAS_RETURN_POLL_CALLER_SP
    return 0;
#elif defined(__x86_64__)
    return reinterpret_cast<uintptr_t>(mFrame.GetFA()) + sizeof(FrameAddress);
#else
    const uintptr_t fp = reinterpret_cast<uintptr_t>(mFrame.GetFA());
    switch (GetFrameType()) {
        case FrameType::RETURN_SAFEPOINT:
        case FrameType::SAFEPOINT:
        case FrameType::STACKGROW: return fp + MRT_AARCH64_STUB_FRAME_BYTES;
        case FrameType::C2R_STUB: return fp + 8 * 14;
        case FrameType::C2N_STUB: return fp + 8 * 32;
        case FrameType::MANAGED: {
            ElfUnloadQuiescence::ReadScope reader;
            FuncDescRef desc = StackMapBuilder::GetFrameDescriptor(*this);
            if (desc == nullptr) { return 0; }
            CHECK_DETAIL(desc->GetStackMap() != nullptr, "managed frame missing stackmap startPC=%p ip=%p",
                         GetStartProc(), mFrame.GetIP());
            const FramePrologue prologue(desc->GetStackMap());
            const size_t saved = prologue.GetSavedRegistersAboveFrameHead();
#if defined(__APPLE__)
            constexpr bool savedBelowRecord = true; // Same caller SP as ManagedFrameEnd().
#else
            constexpr bool savedBelowRecord = false;
#endif
            return AArch64ManagedCallerSP(fp, saved, savedBelowRecord);
        }
        default: return 0;
    }
#endif
}

// The same caller SP the exception unwinder restores before resuming a landing
// pad in this frame's caller (Exception/EhFrameInfo.h RestoreToCallerContext);
// it is not a guessed frame size and does not feed the return-poll SP above.
uintptr_t FrameInfo::ManagedFrameEnd() const
{
    if (GetFrameType() != FrameType::MANAGED || mFrame.GetFA() == nullptr) { return 0; }
#if defined(_WIN64)
    // UnwindWin.cpp GetCallerRsp: FA is the pushed-RBP/return-address pair.
    return GetCallerRsp(Runtime::Current().GetWinModuleManager(), mFrame);
#elif defined(__x86_64__) || (defined(__aarch64__) && defined(__APPLE__))
    // EhFrameInfo.h: rsp = rbp + 16; Apple arm64 keeps its saves below x29
    // (PrologueRegisterClosure::COEF = -8), so sp = x29 + 16 as well.
    return reinterpret_cast<uintptr_t>(mFrame.GetFA()) + sizeof(FrameAddress);
#elif defined(__aarch64__)
    // EhFrameInfo.h: x29 + 16 + even(saves above the frame record) words.
    return CallerSP();
#else
    return 0;
#endif
}

void FrameInfo::ResolveProcInfo(bool isReturnAddress)
{
    ElfUnloadQuiescence::ReadScope metadataReader;
    Uptr pc = reinterpret_cast<Uptr>(mFrame.GetIP());
#if defined(ENABLE_BACKWARD_PTRAUTH_CFI)
    pc = PtrauthStripInstPointer(pc);
#endif
#ifdef CANGJIE_HWASAN_SUPPORT
    pc = Sanitizer::UntagAddr(pc);
#endif
    const auto function = ElfUnloadQuiescence::FindFunctionByPC(pc, isReturnAddress);
#if defined(_WIN64)
    // The Windows unwinder already took the entry from .pdata, which also covers
    // functions that have no managed-code map record.
    if (function.startPC != 0) {
        startProc = reinterpret_cast<const uint32_t*>(function.startPC);
    }
#else
    startProc = reinterpret_cast<const uint32_t*>(function.startPC);
#endif
    funcDesc = reinterpret_cast<FuncDescRef>(function.descriptor);
    if (funcDesc == nullptr) {
        // The frame does not start at a valid function entry (e.g. a corrupted stack
        // while dumping a crash): no exception table can be resolved for it.
        lsdaStart = nullptr;
        return;
    }
    lsdaStart = reinterpret_cast<uint8_t*>(funcDesc->GetEHTable());
}

void FrameInfo::PrintFrameInfo(uint32_t frameIdx) const
{
    if (frameIdx > 0 && fType == FrameType::NATIVE) {
        LOG(RTLOG_ERROR, "      ...");
        return;
    }
    CString methodName;
    CString fileName;
    uint32_t lineNumber = 0;
    CString outputStr(CString::FormatString("  #%d  %p", frameIdx, mFrame.GetIP()));
    if (fType == FrameType::MANAGED) {
        StackMetadataHelper stackMetadataHelper(*this);
        MangleNameHelper* mangleNameHelper = stackMetadataHelper.GetMangleNameHelper();
        mangleNameHelper->Demangle();
        if (mangleNameHelper->IsNeedFilt()) {
            methodName = mangleNameHelper->GetMangleName();
        } else {
            methodName = mangleNameHelper->GetDemangleName();
        }
        fileName = stackMetadataHelper.GetFilePathAndName();
        lineNumber = stackMetadataHelper.GetLineNumber();
        outputStr.Append(CString::FormatString(" in %s", methodName.IsEmpty() ? "?" : methodName.Str()));
        if (!fileName.IsEmpty()) {
            outputStr.Append(CString::FormatString(" at %s", fileName.Str()));
            if (lineNumber != 0) {
                outputStr.Append(CString::FormatString(":%d", lineNumber));
            }
        }
    } else {
        Os::Loader::BinaryInfo binInfo;
        (void)Os::Loader::GetBinaryInfoFromAddress(mFrame.GetIP(), &binInfo);
        fileName = CString(binInfo.filePathName);
        methodName = CString(binInfo.symbolName);
        outputStr.Append(CString::FormatString(" in %s", methodName.IsEmpty() ? "?" : methodName.Str()));
        if (!fileName.IsEmpty()) {
            outputStr.Append(CString::FormatString(" from %s", fileName.Str()));
        }
    }
    LOG(RTLOG_ERROR, "%s", outputStr.Str());
}

#if defined(__IOS__)
CString FrameInfo::GetFrameInfo(uint32_t frameIdx) const
{
    if (frameIdx > 0 && fType == FrameType::NATIVE) {
        return "";
    }
    CString methodName;
    CString fileName;
    uint32_t lineNumber = 0;
    CString outputStr(CString::FormatString("  frame #%d: %p", frameIdx, mFrame.GetIP()));
    if (fType == FrameType::MANAGED) {
        StackMetadataHelper stackMetadataHelper(*this);
        MangleNameHelper* mangleNameHelper = stackMetadataHelper.GetMangleNameHelper();
        mangleNameHelper->Demangle();
        methodName = mangleNameHelper->GetDemangleName();
        Os::Loader::BinaryInfo binInfo;
        (void)Os::Loader::GetBinaryInfoFromAddress(mFrame.GetIP(), &binInfo);
        CString outFileName = CString(binInfo.filePathName);
        outputStr.Append(" ");
        if (!outFileName.IsEmpty()) {
            outFileName = CString::Split(outFileName, '/').back();
            outputStr.Append(CString::FormatString("%s`", outFileName.Str()));
        }
        fileName = stackMetadataHelper.GetFileName();
        lineNumber = stackMetadataHelper.GetLineNumber();
        outputStr.Append(CString::FormatString("%s", methodName.IsEmpty() ? "?" : methodName.Str()));
        if (!fileName.IsEmpty()) {
            outputStr.Append(CString::FormatString(" at %s", fileName.Str()));
            if (lineNumber != 0) {
                outputStr.Append(CString::FormatString(":%d", lineNumber));
            }
        }
    } else {
        Os::Loader::BinaryInfo binInfo;
        (void)Os::Loader::GetBinaryInfoFromAddress(mFrame.GetIP(), &binInfo);
        fileName = CString(binInfo.filePathName);
        methodName = CString(binInfo.symbolName);
        outputStr.Append(" ");
        if (!fileName.IsEmpty()) {
            fileName = CString::Split(fileName, '/').back();
            outputStr.Append(CString::FormatString("%s`", fileName.Str()));
        }
        outputStr.Append(CString::FormatString("%s", methodName.IsEmpty() ? "?" : methodName.Str()));
    }
    outputStr.Append("\n");
    return outputStr;
}
#endif

void SigHandlerFrameinfo::PrintFrameInfo(uint32_t frameIdx) const
{
    ElfUnloadQuiescence::ReadScope metadataReader;
    if (frameIdx > 0 && fType == FrameType::NATIVE) {
        FLOG(RTLOG_ERROR, "      ...");
        return;
    }

    constexpr size_t maxPrcessSize = 1024;
    char methodName[maxPrcessSize];
    char fileName[maxPrcessSize];
    uint32_t lineNumber = 0;
    char outputStr[maxPrcessSize];
    CHECK_IN_SIG(sprintf_s(outputStr, maxPrcessSize, "  #%d  %p", frameIdx, mFrame.GetIP()) != -1);
    if (fType == FrameType::MANAGED) {
        PrintManagedFrame(methodName, fileName, outputStr, lineNumber);
    } else {
        PrintNativeFrame(methodName, fileName, outputStr);
    }
    FLOG(RTLOG_ERROR, "%s", outputStr);
}

void SigHandlerFrameinfo::PrintManagedFrame(char* methodName, char* fileName, char* outputStr,
    uint32_t& lineNumber) const
{
    constexpr size_t maxPrcessSize = 1024;
    FuncDescRef funcDesc = GetFuncDesc();
    if (funcDesc == nullptr) {
        return;
    }
    CHECK_IN_SIG(sprintf_s(methodName, maxPrcessSize, "%s", funcDesc->GetFuncName().Str()) != -1);
    CHECK_IN_SIG(sprintf_s(fileName, maxPrcessSize, "%s", funcDesc->GetFuncDir().Str()) != -1);
    if (*fileName != '\0') {
#ifdef _WIN64
        SigAppend(fileName, maxPrcessSize, "%s", "\\");
        SigAppend(fileName, maxPrcessSize, "%s", funcDesc->GetFuncFilename().Str());
#else
        SigAppend(fileName, maxPrcessSize, "%s", "/");
        SigAppend(fileName, maxPrcessSize, "%s", funcDesc->GetFuncFilename().Str());
#endif
    }
    StackMapBuilder stackMapBuild(reinterpret_cast<uintptr_t>(GetFuncStartPC()),
        reinterpret_cast<uintptr_t>(mFrame.GetIP()), reinterpret_cast<uintptr_t>(mFrame.GetFA()),
        reinterpret_cast<uint64_t*>(funcDesc));
    MethodMap methodMap = stackMapBuild.Build<MethodMap>();
    lineNumber = methodMap.IsValid() ? methodMap.GetLineNum() : 0;
    SigAppend(outputStr, maxPrcessSize, " in %s", *methodName == '\0' ? "?" : methodName);
    if (*fileName != '\0') {
        SigAppend(outputStr, maxPrcessSize, " at %s", fileName);
        if (lineNumber != 0) {
            SigAppend(outputStr, maxPrcessSize, ":%d", lineNumber);
        }
    }
}

void SigHandlerFrameinfo::PrintNativeFrame(char* methodName, char* fileName, char* outputStr) const
{
    constexpr size_t maxPrcessSize = 1024;
    Os::Loader::BinaryInfo binInfo;
    CHECK_IN_SIG(Os::Loader::GetBinaryInfoFromAddress(mFrame.GetIP(), &binInfo) != -1);
    CHECK_IN_SIG(sprintf_s(fileName, maxPrcessSize, "%s", binInfo.filePathName.Str()) != -1);
    CHECK_IN_SIG(sprintf_s(methodName, maxPrcessSize, "%s", binInfo.symbolName.Str()) != -1);
    SigAppend(outputStr, maxPrcessSize, " in %s", *methodName == '\0' ? "?" : methodName);
    if (*fileName != '\0') {
        SigAppend(outputStr, maxPrcessSize, " from %s", fileName);
    }
}

const CString FrameInfo::GetFuncName() const
{
    if (fType == FrameType::MANAGED) {
        StackMetadataHelper stackMetadataHelper(*this);
        stackMetadataHelper.GetMangleNameHelper()->Demangle();
        return stackMetadataHelper.GetDemangleName();
    } else {
        Os::Loader::BinaryInfo binInfo;
        Os::Loader::GetBinaryInfoFromAddress(mFrame.GetIP(), &binInfo);
        return CString(binInfo.symbolName);
    }
}

const CString FrameInfo::GetMethodName() const
{
    if (fType == FrameType::MANAGED) {
        StackMetadataHelper stackMetadataHelper(*this);
        stackMetadataHelper.GetMangleNameHelper()->Demangle();
        return stackMetadataHelper.GetMangleNameHelper()->GetMethodName();
    } else {
        Os::Loader::BinaryInfo binInfo;
        Os::Loader::GetBinaryInfoFromAddress(mFrame.GetIP(), &binInfo);
        return CString(binInfo.symbolName);
    }
}

const CString FrameInfo::GetPackClassName() const
{
    if (fType == FrameType::MANAGED) {
        StackMetadataHelper stackMetadataHelper(*this);
        stackMetadataHelper.GetMangleNameHelper()->Demangle();
        return stackMetadataHelper.GetMangleNameHelper()->GetPackClassName();
    } else {
        return CString();
    }
}

const CString FrameInfo::GetFileName() const
{
    if (fType == FrameType::RUNTIME) {
        Os::Loader::BinaryInfo binInfo;
        Os::Loader::GetBinaryInfoFromAddress(mFrame.GetIP(), &binInfo);
        return CString(binInfo.filePathName);
    } else {
        StackMetadataHelper stackMetadataHelper(*this);
        return stackMetadataHelper.GetFilePathAndName();
    }
}

const CString FrameInfo::GetFileNameForTrace() const
{
    if (fType == FrameType::RUNTIME) {
        return CString("libcangjie-runtime.so");
    } else if (fType == FrameType::MANAGED) {
        StackMetadataHelper stackMetadataHelper(*this);
        return stackMetadataHelper.GetFileName();
    } else {
        Os::Loader::BinaryInfo binInfo;
        Os::Loader::GetBinaryInfoFromAddress(mFrame.GetIP(), &binInfo);
        return CString(binInfo.filePathName);
    }
}

uint32_t FrameInfo::GetFramePc() const
{
    auto pc = mFrame.GetIP();
    if (pc == nullptr) {
        return 0;
    }
    return *pc;
}

uint32_t FrameInfo::GetLineNum() const
{
    if (fType == FrameType::MANAGED) {
        StackMetadataHelper stackMetadataHelper(*this);
        return stackMetadataHelper.GetLineNumber();
    } else {
        return 0;
    }
}
} // namespace MapleRuntime
