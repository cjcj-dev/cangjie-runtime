// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#ifndef MRT_LOADER_MANAGER_H
#define MRT_LOADER_MANAGER_H

#include <atomic>
#include <mutex>
#include <map>
#include <memory>
#include "ObjectModel/RefField.h"
#include <vector>

#include "Interpreter/Options.h"
#include "Base/CString.h"
#include "ObjectModel/MClass.h"
#include "Loader/CjFileLoader/CjFileLoader.h"
#include "Loader/NativeImageRetention.h"

namespace MapleRuntime {
class StaticRootTable {
public:
    struct StaticRootArray {
        NativeSlot* content[0];
    };

    StaticRootTable() { totalRootsCount = 0; }
    ~StaticRootTable() = default;
    void RegisterRoots(StaticRootArray* addr, U32 size);
    void UnregisterRoots(StaticRootArray* addr, U32 size);
    void VisitRoots(const NativeSlotVisitor& visitor);


private:
    std::mutex gcRootsLock;                         // lock gcRootsBuckets
    std::map<StaticRootArray*, U32> gcRootsBuckets; // record gc roots entry of CFile
    USize totalRootsCount;
};

class LoaderManager {
public:
    LoaderManager() noexcept;
    ~LoaderManager() noexcept;
    void RegisterStaticRoots(Uptr addr, U32 size);
    void UnregisterStaticRoots(Uptr addr, U32 size);
    void VisitStaticRoots(const NativeSlotVisitor& visitor);
    void Init();
    void Fini();
    void AddPreLoadedImageMetaAddr(Uptr address);
    void RemovePreLoadedImageMetaAddr(Uptr address);
    bool HasImageMetaInRange(Uptr start, Uptr end);
    void LoadPreLoadedImages();

    void RegisterLoadFile(Uptr address) const;
    void UnregisterLoadFile(Uptr address) const;
    void LoadFile(Uptr address);
    void LoadFileRetainedV1(Uptr address, NativeImageRetainerV1 retainer);
    void UnloadFile(Uptr address);
#ifdef _WIN64
    // The cookie belongs to one constructor invocation, not to an address/path.
    void* BeginNativeImage(Uptr address, void** cookieSlot);
    void CompleteNativeImage(void* cookie, bool succeeded);
    void DetachNativeImage(void* cookie);
    bool CommitNativeImageForHandle(void* handle);
#endif
    void* LoadCJLibrary(const char* libName) const;
#ifdef INTERPRETER_ENABLED
    void* LoadInterpreter(const char* libName) const;
#endif
    int UnLoadLibrary(const char* libName) const;
    Uptr FindSymbol(const CString libName, const CString symbolName) const;
    bool LibInit(const char* libName) const;

    CJFileLoader* GetLoader() const;
    static LoaderManager* GetInstance();
    bool GetInitStatus() const;
    static bool GetReleaseStatus() { return isReleased; }

    TypeInfo* FindTypeInfoFromLoadedFiles(const char* typeInfoName);
    TypeTemplate* FindTypeTemplateFromLoadedFiles(const char* typeTemplateName);
    void RecordTypeInfo(TypeInfo* ti);
    PackageInfo* GetPackageInfoByName(const char* packageName);
    bool VisitPackageInfoByPath(const char* path, const std::function<void(PackageInfo*)>& visitor);
    void RemovePackageInfo(const char* path);
    bool FileHasLoaded(const char* path);
    bool FileHasMultiPackage(const char* path);
    void GetSubPackages(PackageInfo* packageInfo, std::vector<PackageInfo*> &subPackages);
    U32 GetNumOfInterface(TypeInfo* ti);
    TypeInfo* GetInterface(TypeInfo* ti, U32 idx);
    bool CheckPackageCompatibility(Uptr fileMetaAddr);
    void PreInitializePackage(Uptr address);

private:
#ifdef __OHOS__
    void RegisterLoadFunc();
#endif
#ifdef _WIN64
    enum class NativeImageState { PENDING, READY, COMMITTING, PUBLISHED, FAILED };
    struct NativeImageRegistration {
        Uptr metadata;
        Uptr identity;
        void** cookieSlot;
        NativeImageState state { NativeImageState::PENDING };
    };
    void CommitReadyNativeImages(bool commitMainExecutable = true);
    // Never free/reuse cookies: an old callback cannot name a later instance.
    std::mutex nativeImagesMtx;
    std::mutex nativePublicationMtx;
    std::vector<std::unique_ptr<NativeImageRegistration>> nativeImages;
#endif
    StaticRootTable _static_roots;
    static bool isReleased;
    CJFileLoader* loader;
    std::atomic<bool> initStatus;
    std::mutex loadedImgsMtx;
    std::vector<Uptr> preLoadedImages;
};
} // namespace MapleRuntime
#endif // MRT_LOADER_MANAGER_H
