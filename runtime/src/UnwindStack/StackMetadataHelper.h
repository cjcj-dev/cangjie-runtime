// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#ifndef MRT_STACK_METADATA_H
#define MRT_STACK_METADATA_H

#include <new>

#include "Base/Macros.h"
#include "Base/Types.h"
#include "Common/TypeDef.h"
#ifdef CJCJ_SELFHOST_EH
#include "Common/Runtime.h"
#endif
#include "MangleNameHelper.h"
#include "Loader/ElfUnloadQuiescence.h"
#include "ObjectModel/MFuncdesc.h"

#ifdef CJCJ_SELFHOST_EH
extern "C" uint32_t _CN5rt_eh18ehDecodeLineNumberHPhrrb(
    const uint8_t* stackMapPtr, uintptr_t funcStartPC, uintptr_t framePC, bool hasStackPointerMap);
#endif

namespace MapleRuntime {
// The function of this class is to encapsulate the parsing interface of
// all backstack metadata. All printing information can be obtained directly
// through this class when printing the call stack.
class StackMetadataHelper {
public:
    explicit StackMetadataHelper(const uint32_t* ip, const uint32_t* startPC, uint64_t* savedDescriptor)
        : funcPC(ip), funcStartAddress(reinterpret_cast<uintptr_t>(startPC)), funcDesc(savedDescriptor)
    {
        // Lite traces can be decoded long after their image was unloaded.
        // Revalidate under this helper's reader before dereferencing the saved address.
        if constexpr (!ElfUnloadQuiescence::RetainsNativeImages()) {
            if (ElfUnloadQuiescence::FindFunctionDescriptor(funcStartAddress, reinterpret_cast<Uptr>(funcDesc)) !=
                reinterpret_cast<Uptr>(funcDesc)) {
                funcDesc = nullptr;
            }
        }
        FuncDescRef tmpFuncDesc = reinterpret_cast<FuncDescRef>(funcDesc);
        if (tmpFuncDesc != nullptr) {
            mangleNameHelper =
                new (std::nothrow) MangleNameHelper(tmpFuncDesc->GetFuncName(),
                                                    StackTraceFormatFlag(tmpFuncDesc->GetStackTraceFormat()));
        } else {
            // funcDesc is invalid (e.g. the frame does not start at a valid function entry while
            // dumping a corrupted stack). Use an empty helper so that all getters stay safe.
            mangleNameHelper = new (std::nothrow) MangleNameHelper("");
        }
        CHECK_DETAIL(mangleNameHelper != nullptr, "new mangleNameHelper failed when create StackMetadataHelper.");
    }

    explicit StackMetadataHelper(const FrameInfo& frameInfo)
        : funcPC(frameInfo.mFrame.GetIP()), funcStartAddress(reinterpret_cast<uintptr_t>(frameInfo.GetFuncStartPC())),
          funcDesc(ResolveFuncDesc(frameInfo))
    {
        FuncDescRef tmpFuncDesc = reinterpret_cast<FuncDescRef>(funcDesc);
        if (tmpFuncDesc != nullptr) {
            mangleNameHelper =
                new (std::nothrow) MangleNameHelper(tmpFuncDesc->GetFuncName(),
                                                    StackTraceFormatFlag(tmpFuncDesc->GetStackTraceFormat()));
        } else {
            // funcDesc is invalid (e.g. the frame does not start at a valid function entry while
            // dumping a corrupted stack). Use an empty helper so that all getters stay safe.
            mangleNameHelper = new (std::nothrow) MangleNameHelper("");
        }
        CHECK_DETAIL(mangleNameHelper != nullptr, "new mangleNameHelper failed when create StackMetadataHelper.");
    }

    StackMetadataHelper() = delete;

    ~StackMetadataHelper()
    {
        if (mangleNameHelper != nullptr) {
            delete mangleNameHelper;
            mangleNameHelper = nullptr;
        }
    };

    // Get file level line number.
#ifdef CJCJ_SELFHOST_EH
    uint32_t GetLineNumber() const
    {
        if (funcDesc == nullptr) {
            return 0;
        }
        ElfUnloadQuiescence::ReadScope metadataReader;
        const auto* stackMapPtr = reinterpret_cast<const uint8_t*>(
            reinterpret_cast<FuncDescRef>(funcDesc)->GetStackMap());
        CHECK_DETAIL(stackMapPtr != nullptr, "managed frame missing stackmap startPC=%p ip=%p",
                     reinterpret_cast<const void*>(funcStartAddress), reinterpret_cast<const void*>(funcPC));
        return _CN5rt_eh18ehDecodeLineNumberHPhrrb(
            stackMapPtr, funcStartAddress, reinterpret_cast<uintptr_t>(funcPC), CangjieRuntime::HasStackPointerMap());
    }
#else
    uint32_t GetLineNumber() const;
#endif

    // Get file path information.
    CString GetFilePath() const
    {
        return funcDesc == nullptr ? CString() : reinterpret_cast<FuncDescRef>(funcDesc)->GetFuncDir();
    }

    // Get file name information.
    CString GetFileName() const
    {
        return funcDesc == nullptr ? CString() : reinterpret_cast<FuncDescRef>(funcDesc)->GetFuncFilename();
    }

    // Get file path and file name.
    CString GetFilePathAndName() const
    {
        CString filePath = GetFilePath();
        CString fileName = GetFileName();
#ifdef _WIN64
        CString slash = "\\";
#else
        CString slash = "/";
#endif
        return filePath.IsEmpty() ? fileName : filePath + slash + fileName;
    }

    MangleNameHelper* GetMangleNameHelper() const { return mangleNameHelper; }

    // Return Mangle Infomation.
    CString GetMangleName() const { return mangleNameHelper->GetMangleName(); }

    // Demangle function name.
    CString GetDemangleName() const { return mangleNameHelper->GetDemangleName(); }

    // Demangle function name and get method name from it.
    CString GetDemangleMethodName() const { return mangleNameHelper->GetMethodName(); }

    // Demangle function name and get class name from it.
    CString GetDemangleClassName() const { return mangleNameHelper->GetClassName(); }

    // used for exception backtrace.
    bool IsNeedFiltExceptionCreationLayer() const { return mangleNameHelper->IsNeedFilt(); }

    // Caller holds a metadata read scope when retaining the result for capture.
    static uint64_t* ResolveFuncDesc(const FrameInfo& frameInfo)
    {
        if constexpr (ElfUnloadQuiescence::RetainsNativeImages()) {
            return reinterpret_cast<uint64_t*>(frameInfo.GetFuncDesc());
        }
        return reinterpret_cast<uint64_t*>(
            ElfUnloadQuiescence::FindFunctionDescriptor(reinterpret_cast<Uptr>(frameInfo.GetFuncStartPC())));
    }

private:
    // Keep the image mapped for the complete helper lifetime, not only while
    // ResolveFuncDesc decodes the pointer.
    [[maybe_unused]] ElfUnloadQuiescence::ReadScope metadataReader;

    // function pc address.
    const uint32_t* funcPC;

    // Demangle information helper.
    MangleNameHelper* mangleNameHelper = nullptr;

    // function start address
    uintptr_t funcStartAddress = 0;

    DISABLE_CLASS_COPY_AND_ASSIGN(StackMetadataHelper);

    uint64_t* funcDesc;
};
} // namespace MapleRuntime
#endif // MRT_STACK_METADATA_H
