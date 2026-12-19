// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#ifndef MRT_CJFILELOADER_H
#define MRT_CJFILELOADER_H
#include <functional>
#include <list>
#include <mutex>
#include <unordered_set>

#include "Interpreter/Options.h"
#include "Base/HashUtils.h"
#include "Base/Types.h"
#include "Base/CString.h"
#include "Common/TypeDef.h"
#include "ObjectModel/ExtensionData.h"
#include "ObjectModel/TypeExt.h"
#include "Loader/BinaryFile/BaseFile.h"
#include "os/Loader.h"
#include "Loader/CjSemanticVersion/CjSemanticVersion.h"
#include "RuntimeConfig.h"
namespace MapleRuntime {
class CJFileLoader {
    friend class CJFileLoaderTest;
    friend class TypeInfo;
public:
    CJFileLoader()
    {
        binLoadApi.binLoad = &Os::Loader::LoadBinaryFile;
        binLoadApi.binUnload = &Os::Loader::UnloadBinaryFile;
        binLoadApi.getBinaryInfoFromAddress = &Os::Loader::GetBinaryInfoFromAddress;
        binLoadApi.findSymbol = &Os::Loader::FindSymbol;
    }
    ~CJFileLoader()
    {
        binLoadApi.binLoad = nullptr;
        binLoadApi.binUnload = nullptr;
        binLoadApi.getBinaryInfoFromAddress = nullptr;
        binLoadApi.findSymbol = nullptr;
    }

    void Init() {}
    void Fini();

    void RegisterLoadFile(Uptr address);
    void UnregisterLoadFile(Uptr address);
    void AddLoadedFiles(BaseFile* baseFile);
    void AddPackageInfos(BaseFile* baseFile);
    void RemoveLoadedFiles(BaseFile* baseFile);
    void ClearLoadedFiles();
    void VisitBaseFile(const std::function<bool(BaseFile*)>& f) const;
    bool LibInit(const char* libName);
    void* LoadCJLibrary(const char* libName);
#ifdef INTERPRETER_ENABLED
    void* LoadInterpreter(const char* libName);
#endif
    int UnloadLibrary(const char* libName);
    Uptr FindSymbol(const CString libName, const CString symName) const;
    bool DoInitImage(BaseFile* baseFile);
    BaseFile* GetBaseFile(CString fileName) const;
    auto GetBinaryInfoFromAddressFunc() const { return binLoadApi.getBinaryInfoFromAddress; }
    TypeInfo* FindTypeInfoFromLoadedFiles(const char* className);
    TypeTemplate* FindTypeTemplateFromLoadedFiles(const char* className);
    void RecordTypeInfo(TypeInfo* ti);
    PackageInfo* GetPackageInfo(const char* packageName) const;
    bool VisitPackageInfoByPath(
        const char* path, const std::function<void(PackageInfo*)>& visitor);
    void RemovePackageInfo(const char* path);
    bool FileHasLoaded(const char* path);
    bool FileHasMultiPackage(const char* path);
    void GetSubPackages(PackageInfo* packageInfo, std::vector<PackageInfo*> &subPackages);
    void VisitExtensionData(
        TypeInfo* ti, const std::function<bool(ExtensionData* ed)>& f, TypeTemplate* tt) const;
    bool CheckPackageCompatibility(BaseFile* file);
    void TryThrowException(Uptr fileMetaAddr);
    BaseFile* GetBaseFileByMetaAddr(Uptr fileMetaAddr);
    BaseFile* CreateFileRefFromAddr(Uptr address);
    U32 GetNumOfInterface(TypeInfo* typeInfo);
    TypeInfo* GetInterface(TypeInfo* typeInfo, U32 idx);
    TypeExt* GetTypeExt(void* type);
    void RegisterTypeExt(BaseFile* baseFile);
#ifdef __OHOS__
    void RegisterLoadFunc(void* loadFunc, void* loadLibraryFunc);
#endif

protected:
    struct BinLoadApi binLoadApi;

private:
    bool HasActiveImageFrames(BaseFile* baseFile) const;
    void PurgeLoadedFile(BaseFile* baseFile);
    void UnlinkLoadedFile(BaseFile* baseFile);
    void RemovePackageInfo(BaseFile* baseFile);
    void MarkImageFailed(BaseFile* baseFile);
    void ParseEnumCtor(TypeInfo* ti);
    void RegisterTypeInfoCreatedByFE(BaseFile* baseFile);
    void RegisterOuterTypeExtensions(BaseFile* baseFile);
    int InitCJFile(const char* libName);
    struct LibNameToHandler {
        CString baseName;
        void* handler;
        U64 generation { 0 };
        bool closing { false };
    };
    mutable std::mutex libCjsoHandlersMutex;
    mutable std::recursive_mutex catalogMutex;
    // Caller holds catalogMutex and a metadata ReadScope.
    bool CanPublishTypeInfo(TypeInfo* ti) const;
    bool CanPublishAddress(const void* address) const;
    std::list<LibNameToHandler> cjLibHandlers;
    std::list<BaseFile*> loadedFiles;
    std::unordered_map<const char*, PackageInfo*, HashString, EqualString> packageInfos;
    std::unordered_map<const char*, TypeInfo*, HashString, EqualString> typeInfoCache;
    std::unordered_map<const char*, TypeTemplate*, HashString, EqualString> typeTemplateCache;
    std::unordered_map<PackageInfo*, std::vector<PackageInfo*>> subPackageMap;
    // fileName: packages
    std::unordered_map<const char*, std::vector<PackageInfo*>, HashString, EqualString> filePackageMap;
    // typeTemplate : extensionData1
    //              : ExtensionData2
    //              : ...
    std::unordered_map<BaseFile*, std::unordered_multimap<TypeTemplate*, ExtensionData*>> extensionDatas;
    std::unordered_map<void*, TypeExt*> typeExts;
    // These mutexes are used for lazy initialization.
    std::unordered_set<U32> lazyInitStaticGIs;
    std::mutex lazyStaticGIMutex;
    std::vector<TypeInfo*> staticGIs;
    CjSemanticVersion compatibility;
    // Serialize image registration/unlink, not type instantiation. Never take
    // this lock from a TypeInfo or extension lookup. Catalog lock only protects
    // the maps; it must not enclose TI initialization or extension callbacks.
    std::recursive_mutex registrationMutex;
};
} // namespace MapleRuntime
#endif // MRT_CJ_FILE_LOADER_H
