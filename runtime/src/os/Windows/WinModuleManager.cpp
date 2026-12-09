// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include <new>

#include "WinModuleManager.h"

#include <array>
#include <cstddef>
#include <dbghelp.h>
#include <string>
#include <unordered_set>
#include <vector>
#include <windows.h>
#include <winternl.h>

namespace MapleRuntime {
struct LdrDataTableEntry {
    LIST_ENTRY inLoadOrderLinks;
    LIST_ENTRY inMemoryOrderLinks;
    LIST_ENTRY inInitializationOrderLinks;
    PVOID dllBase;
    PVOID entryPoint;
    DWORD sizeOfImage;
    UNICODE_STRING fullDllName;
    UNICODE_STRING baseDllName;
    DWORD flags;
    WORD loadCount;
    WORD tlsIndex;
    LIST_ENTRY hashLinks;
    PVOID sectionPointer;
    DWORD checkSum;
    DWORD timeDateStamp;
    PVOID loadedImports;
    PVOID entryPointActivationContext;
    PVOID patchInformation;
};

RuntimeFunction* WinModule::GetRuntimeFunction(Uptr pc) const
{
    if (funcTableCount == 0 || funcTable == nullptr || pc < imageBaseStart || pc >= imageBaseEnd) {
        return nullptr;
    }
    uint32_t start = 0;
    uint32_t end = funcTableCount - 1;
    uint32_t mid = 0;
    while (start <= end) {
        mid = (start + end) / 2; // 2: half of (start + end)
        if (IsInRuntimeFunc(mid, pc)) {
            return &(funcTable[mid]);
        } else if (pc - imageBaseStart >= funcTable[mid].endAddress) {
            start = mid + 1;
        } else {
            if (mid == 0) {
                break;
            }
            end = mid - 1;
        }
    }
    return nullptr;
}

WinModule* WinModuleManager::GetWinModuleByPc(Uptr pc) const
{
    std::lock_guard<std::mutex> lock(winModulesMutex);
    for (auto module : winModules) {
        if (module->IsInModule(pc)) {
            return module;
        }
    }
    return nullptr;
}

WinModule* WinModuleManager::GetWinModuleByName(CString name) const
{
    std::lock_guard<std::mutex> lock(winModulesMutex);
    for (auto module : winModules) {
        if (module->GetModuleName() == name) {
            return module;
        }
    }
    return nullptr;
}

void WinModuleManager::Init() { ReadWinModuleAtInit(); }

void WinModuleManager::ReadWinModuleAtInit()
{
    // Enumerate modules through documented Win32 APIs instead of walking the
    // PEB loader list with hardcoded LDR_DATA_TABLE_ENTRY offsets. Recent
    // Windows builds embed some loader nodes in ntdll's static data with a
    // shifted layout, so the legacy baseDllName.Buffer slot holds a
    // {Length, MaximumLength} header (e.g. 0x0000000000620026) instead of a
    // pointer, and std::wstring construction (wcslen) faults at startup
    // (issue #920). EnumProcessModules / GetModuleInformation are stable
    // across Windows versions.
    ReadWinModuleAtRunning();
}

void WinModuleManager::ReadModuleInfo(HMODULE* moduleHandlers, int moduleHandlersCapacity)
{
    for (int i = 0; i < moduleHandlersCapacity; i++) {
        // Get image name
        TCHAR moduleFullName[MAX_PATH] = { 0 };
        DWORD nameLen = GetModuleFileNameA(moduleHandlers[i], moduleFullName, MAX_PATH);
        if (nameLen == 0 || nameLen == MAX_PATH) {
            continue;
        }
        char drive[_MAX_DRIVE] = { 0 };
        char dir[_MAX_DIR] = { 0 };
        char fname[_MAX_FNAME] = { 0 };
        char ext[_MAX_EXT] = { 0 };
        errno_t splitRet =
            _splitpath_s(moduleFullName, drive, _MAX_DRIVE, dir, _MAX_DIR, fname, _MAX_FNAME, ext, _MAX_EXT);
        if (splitRet != 0) {
            continue;
        }
        std::string moduleName = std::string(fname) + std::string(ext);
        if (nativeLibNames.count(moduleName) != 0) {
            continue;
        }
        {
            std::lock_guard<std::mutex> lock(winModulesMutex);
            bool alreadyKnown = false;
            for (const auto* existing : winModules) {
                if (existing->GetModuleName() == moduleName.c_str()) {
                    alreadyKnown = true;
                    break;
                }
            }
            if (alreadyKnown) {
                continue;
            }
        }

        MODULEINFO module;
        // Get image address
        if (!GetModuleInformation(GetCurrentProcess(), moduleHandlers[i], &module, sizeof(module))) {
            continue;
        }
        Uptr imageBaseStart = reinterpret_cast<Uptr>(module.lpBaseOfDll);
        Uptr imageBaseEnd = reinterpret_cast<Uptr>(module.lpBaseOfDll) + module.SizeOfImage;

        ULONG funcTableSize = 0;
        RuntimeFunction* funcTable = reinterpret_cast<RuntimeFunction*>(
            ImageDirectoryEntryToData((PVOID)imageBaseStart, true, IMAGE_DIRECTORY_ENTRY_EXCEPTION, &funcTableSize));
        uint32_t funcTableCount = funcTableSize / sizeof(RuntimeFunction);

        WinModule* winModule =
            new (std::nothrow) WinModule(imageBaseStart, imageBaseEnd, funcTable, funcTableCount, moduleName.c_str());
        if (UNLIKELY(winModule == nullptr)) {
            LOG(RTLOG_FATAL, "new WinModule failed.");
        }
        std::lock_guard<std::mutex> lock(winModulesMutex);
        if (!winModules.emplace(winModule).second) {
            delete winModule;
        }
    }
}

void WinModuleManager::ReadWinModuleAtRunning()
{
    // It is hard to predict how many modules there will be in loading, here we assume 50 modules at the beginning.
    constexpr int moduleHandlerCapacity = 50;
    std::array<HMODULE, moduleHandlerCapacity> moduleHandlers;
    DWORD neededModulesLength;
    HANDLE curProcess = GetCurrentProcess();
    EnumProcessModules(curProcess, moduleHandlers.data(),
                       static_cast<DWORD>(moduleHandlers.size() * sizeof(HMODULE)), &neededModulesLength);
    int moduleNum = neededModulesLength / sizeof(HMODULE);
    if (moduleNum <= moduleHandlerCapacity) {
        ReadModuleInfo(moduleHandlers.data(), moduleNum);
        return;
    }
    // require capacity expansion.
    std::vector<HMODULE> expandedModuleHandlers(static_cast<size_t>(moduleNum));
    EnumProcessModules(curProcess, expandedModuleHandlers.data(),
                       static_cast<DWORD>(expandedModuleHandlers.size() * sizeof(HMODULE)), &neededModulesLength);
    ReadModuleInfo(expandedModuleHandlers.data(), moduleNum);
}

void WinModuleManager::Fini() const
{
    std::lock_guard<std::mutex> lock(winModulesMutex);
    for (auto module : winModules) {
        delete module;
        module = nullptr;
    }
}

} // namespace MapleRuntime
