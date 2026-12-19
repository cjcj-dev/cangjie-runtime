// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#ifdef _WIN64
#include <windows.h>
#endif

#ifdef __OHOS__
#include <cstring>
#include <dlfcn.h>
#endif

#include <new>

#include "Base/ImmortalWrapper.h"
#include "Interpreter/Options.h"
#include "Loader/ElfUnloadQuiescence.h"
#include "LoaderManager.h"
#include "Interpreter/InterpreterSpecific.h"
#include "TypeInfoManager.h"

namespace MapleRuntime {
extern "C" bool MRT_CheckRuntimeFinished();
bool LoaderManager::isReleased;
LoaderManager* LoaderManager::GetInstance()
{
    // Keep the process-wide singleton alive until process exit. Exit-time static
    // destruction can race with still-running CJ threads that lazily query
    // loader state during shutdown.
    static ImmortalWrapper<LoaderManager> loaderManager;
    return &*loaderManager;
}

LoaderManager::LoaderManager() noexcept
{
    isReleased = false;
    loader = new (std::nothrow) CJFileLoader();
    CHECK_DETAIL(loader != nullptr, "new loader fail");
    loader->Init();
    initStatus.store(false, std::memory_order_relaxed);
}

LoaderManager::~LoaderManager() noexcept
{
    LOG(RTLOG_WARNING, "LoaderManager destructor invoked for %p, loader=%p.", this, loader);
    delete loader;
    loader = nullptr;
    isReleased = true;
}

CJFileLoader* LoaderManager::GetLoader() const
{
    if (UNLIKELY(loader == nullptr)) {
        LOG(RTLOG_ERROR, "LoaderManager::GetLoader returns nullptr, this=%p, isReleased=%d, initStatus=%d.",
            this, static_cast<int>(isReleased), static_cast<int>(GetInitStatus()));
    }
    return loader;
}

TypeInfo* LoaderManager::FindTypeInfoFromLoadedFiles(const char* typeInfoName)
{
    return loader->FindTypeInfoFromLoadedFiles(typeInfoName);
}

TypeTemplate* LoaderManager::FindTypeTemplateFromLoadedFiles(const char* typeTemplateName)
{
    return loader->FindTypeTemplateFromLoadedFiles(typeTemplateName);
}

void LoaderManager::RecordTypeInfo(TypeInfo* ti)
{
    return loader->RecordTypeInfo(ti);
}

PackageInfo* LoaderManager::GetPackageInfoByName(const char* packageName)
{
    return loader->GetPackageInfo(packageName);
}

bool LoaderManager::VisitPackageInfoByPath(
    const char* path, const std::function<void(PackageInfo*)>& visitor)
{
    return loader->VisitPackageInfoByPath(path, visitor);
}

void LoaderManager::RemovePackageInfo(const char* path)
{
    return loader->RemovePackageInfo(path);
}

bool LoaderManager::FileHasLoaded(const char* path)
{
    return loader->FileHasLoaded(path);
}

bool LoaderManager::FileHasMultiPackage(const char* path)
{
    return loader->FileHasMultiPackage(path);
}

void LoaderManager::GetSubPackages(PackageInfo* packageInfo, std::vector<PackageInfo*> &subPackages)
{
    loader->GetSubPackages(packageInfo, subPackages);
}

U32 LoaderManager::GetNumOfInterface(TypeInfo* ti)
{
    return loader->GetNumOfInterface(ti);
}

TypeInfo* LoaderManager::GetInterface(TypeInfo* ti, U32 idx)
{
    return loader->GetInterface(ti, idx);
}

bool LoaderManager::GetInitStatus() const { return initStatus.load(std::memory_order_acquire); }

void LoaderManager::LoadFile(Uptr address)
{
    LoadFileRetainedV1(address, nullptr);
}

void LoaderManager::LoadFileRetainedV1(Uptr address, NativeImageRetainerV1 retainer)
{
#ifdef _WIN64
    // A CRT constructor runs before the native entry point has succeeded.
    // Old producers have no completion cookie; only the process main image
    // can be confirmed later by formal Init. DLLs require the paired entry ABI.
    CHECK_DETAIL(retainer == nullptr, "Windows image registration: ELF callback is invalid");
    BeginNativeImage(address, nullptr);
    return;
#endif
    // Native pinning must not acquire the platform loader lock underneath
    // loadedImgsMtx: the opposite order already exists in native constructors.
    // CreateFileRefFromAddr reuses this retained map when it builds the catalog.
    ElfUnloadQuiescence::LinkImage(address, retainer);
    std::lock_guard<std::mutex> lck(loadedImgsMtx);
    CheckPackageCompatibility(address);
    // MRT_LibraryOnLoad can be invoked before runtime init
    if (GetInitStatus()) {
        RegisterLoadFile(address);
    } else {
        AddPreLoadedImageMetaAddr(address);
    }
}

#ifdef _WIN64
void* LoaderManager::BeginNativeImage(Uptr address, void** cookieSlot)
{
    // No ImageAddressMap, BaseFile, roots, compatibility or TypeInfo registry
    // exists yet. A failed attach may leave retained bytes, never a catalog.
    const Uptr identity = ElfUnloadQuiescence::ResolveImageIdentity(address);
    CHECK_DETAIL(identity != 0, "CJ pending image: no native identity");
    CHECK_DETAIL(cookieSlot == nullptr ||
                     (reinterpret_cast<Uptr>(cookieSlot) % alignof(void*) == 0 &&
                      ElfUnloadQuiescence::ResolveImageIdentity(reinterpret_cast<Uptr>(cookieSlot)) == identity),
                 "CJ pending image: cookie is not image-local");
    ElfUnloadQuiescence::RetainUnpublishedNativeImage(address);
    auto record = std::make_unique<NativeImageRegistration>();
    record->metadata = address;
    record->identity = identity;
    record->cookieSlot = cookieSlot;
    void* cookie = record.get();
    std::lock_guard<std::mutex> lock(nativeImagesMtx);
    nativeImages.push_back(std::move(record));
    if (cookieSlot != nullptr) { *cookieSlot = cookie; }
    return cookie;
}

void LoaderManager::CompleteNativeImage(void* cookie, bool succeeded)
{
    std::lock_guard<std::mutex> lock(nativeImagesMtx);
    for (auto& record : nativeImages) {
        if (record.get() != cookie) { continue; }
        // Rejected/aborted instances are sticky. Completion never registers
        // metadata while under the native loader lock.
        if (record->state == NativeImageState::PENDING) {
            record->state = succeeded ? NativeImageState::READY : NativeImageState::FAILED;
        }
        return;
    }
    CHECK_DETAIL(false, "CJ native attach: unknown instance cookie");
}

void LoaderManager::DetachNativeImage(void* cookie)
{
    std::lock_guard<std::mutex> lock(nativeImagesMtx);
    for (auto& record : nativeImages) {
        if (record.get() != cookie) { continue; }
        if (record->state == NativeImageState::PENDING || record->state == NativeImageState::READY) {
            record->state = NativeImageState::FAILED;
        }
        // Published process-owned storage is retained at normal exit as well.
        return;
    }
    CHECK_DETAIL(false, "CJ native detach: unknown instance cookie");
}

void LoaderManager::CommitReadyNativeImages(bool commitMainExecutable)
{
    // Constructor/entry/fini callbacks never take this lock. Serialize the slow
    // publication transaction without holding nativeImagesMtx across OS calls.
    std::lock_guard<std::mutex> publicationLock(nativePublicationMtx);
    std::vector<NativeImageRegistration*> ready;
    const Uptr mainImage = commitMainExecutable ? reinterpret_cast<Uptr>(GetModuleHandleA(nullptr)) : 0;
    {
        std::lock_guard<std::mutex> lock(nativeImagesMtx);
        for (auto& record : nativeImages) {
            // The main executable has no DLL attach wrapper. Formal runtime
            // Init is its explicit post-native-startup commit boundary.
            if (commitMainExecutable && record->identity == mainImage &&
                record->state == NativeImageState::PENDING) {
                record->state = NativeImageState::READY;
            }
            // Commit all individually confirmed READY images, including CJ DLLs
            // transitively loaded by LoadLibraryA before this commit boundary.
            if (record->state == NativeImageState::READY) { ready.push_back(record.get()); }
        }
    }
    for (auto* record : ready) {
        // Do not acquire the OS loader lock underneath nativeImagesMtx or the
        // catalog lock: constructors/fini enter with the opposite ordering.
        HMODULE module = nullptr;
        const bool retained = GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                   GET_MODULE_HANDLE_EX_FLAG_PIN,
                                   reinterpret_cast<LPCSTR>(record->metadata), &module) != 0 &&
                              reinterpret_cast<Uptr>(module) == record->identity;
        {
            std::lock_guard<std::mutex> nativeLock(nativeImagesMtx);
            if (record->state != NativeImageState::READY) { continue; }
            // After pinning the current mapping, verify the per-construction
            // token rather than trusting a reused base/metadata address.
            MEMORY_BASIC_INFORMATION slotMemory {};
            const bool sameSlot = retained && (record->cookieSlot == nullptr ||
                (VirtualQuery(record->cookieSlot, &slotMemory, sizeof(slotMemory)) != 0 &&
                 slotMemory.State == MEM_COMMIT && slotMemory.AllocationBase == module &&
                 (slotMemory.Protect & (PAGE_NOACCESS | PAGE_GUARD)) == 0 &&
                 reinterpret_cast<Uptr>(record->cookieSlot) - reinterpret_cast<Uptr>(slotMemory.BaseAddress) <=
                     slotMemory.RegionSize - sizeof(void*) && *record->cookieSlot == record));
            if (!retained || !sameSlot) {
                record->state = NativeImageState::FAILED;
                continue;
            }
            record->state = NativeImageState::COMMITTING;
        }
        // Native attach has completed and the exact instance is pinned. Never
        // make a loader API call while holding the constructor's record lock.
        ElfUnloadQuiescence::LinkImage(record->metadata);
        {
            std::lock_guard<std::mutex> catalogLock(loadedImgsMtx);
            CheckPackageCompatibility(record->metadata);
            if (GetInitStatus()) { RegisterLoadFile(record->metadata); }
            else { AddPreLoadedImageMetaAddr(record->metadata); }
        }
        std::lock_guard<std::mutex> nativeLock(nativeImagesMtx);
        record->state = NativeImageState::PUBLISHED;
    }
}

bool LoaderManager::CommitNativeImageForHandle(void* handle)
{
    CommitReadyNativeImages(false);
    std::lock_guard<std::mutex> lock(nativeImagesMtx);
    bool hasCJRegistration = false;
    for (const auto& record : nativeImages) {
        if (record->identity != reinterpret_cast<Uptr>(handle)) { continue; }
        hasCJRegistration = true;
        // A new, independently confirmed instance at a reused base does not
        // inherit an old failed cookie's state. Only a committed generation
        // can grant CJ discovery, never the handle by itself.
        if (record->state == NativeImageState::PUBLISHED) { return true; }
    }
    // Preserve loading of non-CJ native libraries: they own no CJ metadata.
    return !hasCJRegistration;
}
#endif

void LoaderManager::UnloadFile(Uptr address)
{
#ifdef _WIN64
    // Legacy failed constructors never acquired publication rights. Do not
    // apply a later generation's fini to a paired cookie at the same address.
    {
        std::lock_guard<std::mutex> lock(nativeImagesMtx);
        bool unpublished = false;
        for (auto& record : nativeImages) {
            if (record->metadata == address && record->cookieSlot == nullptr &&
                record->state != NativeImageState::PUBLISHED) {
                record->state = NativeImageState::FAILED;
                unpublished = true;
            }
        }
        if (unpublished) { return; }
    }
#endif
    std::lock_guard<std::mutex> lck(loadedImgsMtx);
    // NODELETE suppresses native close-time fini/unmap, but process exit still
    // invokes fini, including before Init and while the runtime is live. Keep
    // the registered metadata intact and require this image's verified pin.
    if (ElfUnloadQuiescence::RetainsNativeImages()) {
        const bool postFini = MRT_CheckRuntimeFinished() && !GetInitStatus();
        const auto image = ElfUnloadQuiescence::RegisteredImage(address);
        CHECK_DETAIL(postFini || (image != nullptr && image->retained),
                     "ELF retained-image finalization: image not retained and runtime not finalized");
        return;
    }
    // MRT_LibraryUnLoad can be invoked before runtime init
    if (GetInitStatus()) {
        UnregisterLoadFile(address);
    } else {
        RemovePreLoadedImageMetaAddr(address);
    }
}

void LoaderManager::Init()
{
    LoadPreLoadedImages();
#ifdef __OHOS__
    RegisterLoadFunc();
#endif
    initStatus.store(true, std::memory_order_relaxed);
}

void LoaderManager::Fini()
{
    loader->Fini();
    initStatus.store(false, std::memory_order_relaxed);
}

void* LoaderManager::LoadCJLibrary(const char* libName) const
{
    return loader->LoadCJLibrary(libName);
}

#ifdef INTERPRETER_ENABLED
void* LoaderManager::LoadInterpreter(const char* libName) const
{
    return loader->LoadInterpreter(libName);
}
#endif

int LoaderManager::UnLoadLibrary(const char* libName) const
{
    return loader->UnloadLibrary(libName);
}

Uptr LoaderManager::FindSymbol(const CString libName, const CString symbolName) const
{
    return loader->FindSymbol(libName, symbolName);
}

bool LoaderManager::LibInit(const char* libName) const
{
    return loader->LibInit(libName);
}

void LoaderManager::LoadPreLoadedImages()
{
#ifdef _WIN64
    CommitReadyNativeImages();
#endif
    std::lock_guard<std::mutex> lck(loadedImgsMtx);
    for (auto it = preLoadedImages.rbegin(); it != preLoadedImages.rend(); it++) {
        RegisterLoadFile(*it);
    }
    preLoadedImages.clear();
}

void LoaderManager::RegisterLoadFile(Uptr address) const
{
    loader->RegisterLoadFile(address);
}

void LoaderManager::UnregisterLoadFile(Uptr address) const
{
    TypeInfoManager::GetTypeInfoManager().InvalidateGenericTypeInfoFastMap();
    loader->UnregisterLoadFile(address);
}

void LoaderManager::AddPreLoadedImageMetaAddr(Uptr address)
{
    preLoadedImages.push_back(address);
}

void LoaderManager::RemovePreLoadedImageMetaAddr(Uptr address)
{
    for (auto it = preLoadedImages.begin(); it != preLoadedImages.end();) {
        if (*it == address) {
            it = preLoadedImages.erase(it);
        } else {
            ++it;
        }
    }
}

bool LoaderManager::HasImageMetaInRange(Uptr start, Uptr end)
{
    if (start >= end) {
        return false;
    }
    {
        std::lock_guard<std::mutex> lck(loadedImgsMtx);
        for (Uptr addr : preLoadedImages) {
            if (start <= addr && addr < end) {
                return true;
            }
        }
    }
    bool found = false;
    if (loader != nullptr) {
        loader->VisitBaseFile([&](BaseFile* file) {
            if (file != nullptr) {
                const Uptr addr = file->GetFileMetaAddr();
                if (start <= addr && addr < end) {
                    found = true;
                    return true;
                }
            }
            return false;
        });
    }
    return found;
}

bool LoaderManager::CheckPackageCompatibility(Uptr address)
{
    return loader->CheckPackageCompatibility(loader->CreateFileRefFromAddr(address));
};

#ifdef __OHOS__
struct CJEnvMethods {
    void (*initCJAppNS)(void* path) = nullptr;
    void (*initCJSDKNS)(void* path) = nullptr;
    void (*initCJSysNS)(void* path) = nullptr;
    void (*initCJChipSDKNS)(void* path) = nullptr;
    bool (*startRuntime)() = nullptr;
    bool (*startUIScheduler)() = nullptr;
    void* (*loadCJModule)(const char* dllName) = nullptr;
    void* (*loadLibrary)(uint32_t kind, const char* dllName) = nullptr;
    void* (*getSymbol)(void* handle, const char* symbol) = nullptr;
    void* (*loadCJLibrary)(const char* dllName) = nullptr;
    bool (*startDebugger)() = nullptr;
    void (*registerCJUncaughtExceptionHandler)(void* uncaughtExceptionInfo) = nullptr;
    void (*setSanitizerKindRuntimeVersion)(void* kind) = nullptr;
    bool (*checkLoadCJLibrary)() = nullptr;
    void (*registerArkVMInRuntime)(unsigned long long arkVM) = nullptr;
    void (*registerStackInfoCallbacks)(void* uFunc) = nullptr;
    void (*setAppVersion)(void* version) = nullptr;
    void (*dumpHeapSnapshot)(int fd) = nullptr;
    void (*forceFullGC)() = nullptr;
};

bool IsCJRomSdkNamespace()
{
    using DlnsGet = int (*)(const char*, Dl_namespace*);
    auto dlnsGet = reinterpret_cast<DlnsGet>(dlsym(RTLD_DEFAULT, "dlns_get"));
    if (dlnsGet == nullptr) {
        return false;
    }
    Dl_namespace dlns {};
    if (dlnsGet(nullptr, &dlns) != 0) {
        return false;
    }
    return strcmp(dlns.name, "cj_rom_sdk") == 0;
}

const char* GetCJEnvFile()
{
#ifdef __arm__
    return "/system/lib/platformsdk/libcj_environment.z.so";
#else
    return "/system/lib64/platformsdk/libcj_environment.z.so";
#endif
}

void* OpenCJEnvFile(const char* cjEnvFile)
{
    void* handle = dlopen(cjEnvFile, RTLD_NOW);
    if (handle == nullptr) {
        const char* error = dlerror();
        LOG(RTLOG_ERROR, "LoaderManager::RegisterLoadFunc: dlopen %s failed: %s",
            cjEnvFile, error != nullptr ? error : "no dynamic loader error");
    }
    return handle;
}

CJEnvMethods* CreateCJEnvMethods(void* handle)
{
    using GenEnvFunc = CJEnvMethods* (*)();
    const char* createEnvFuncMangledName = "_ZN4OHOS13CJEnvironment16CreateEnvMethodsEv";
    // This lookup owns its error report; discard errors from earlier lookups.
    (void)dlerror();
    void* getEnvFunc = dlsym(handle, createEnvFuncMangledName);
    if (getEnvFunc == nullptr) {
        const char* error = dlerror();
        LOG(RTLOG_ERROR, "LoaderManager::RegisterLoadFunc: dlsym %s failed: %s",
            createEnvFuncMangledName, error != nullptr ? error : "no dynamic loader error");
        return nullptr;
    }

    CJEnvMethods* envFuncs = reinterpret_cast<GenEnvFunc>(getEnvFunc)();
    if (envFuncs == nullptr) {
        LOG(RTLOG_ERROR, "LoaderManager::RegisterLoadFunc: envFuncs is nullptr\n");
    }
    return envFuncs;
}

bool TryGetLoadFunctions(CJEnvMethods* envFuncs, void*& loadCJLibraryFunc, void*& loadLibraryFunc)
{
    loadCJLibraryFunc = reinterpret_cast<void*>(envFuncs->loadCJLibrary);
    if (loadCJLibraryFunc == nullptr) {
        LOG(RTLOG_ERROR, "LoaderManager::RegisterLoadFunc: get loadCJLibraryFunc fail\n");
        return false;
    }

#ifdef INTERPRETER_ENABLED
    loadLibraryFunc = reinterpret_cast<void*>(envFuncs->loadLibrary);
    if (loadLibraryFunc == nullptr) {
        LOG(RTLOG_ERROR, "LoaderManager::RegisterLoadFunc: get loadLibraryFunc fail\n");
        return false;
    }
#else
    loadLibraryFunc = nullptr;
#endif
    return true;
}

// Due to the namespace isolation mechanism of ohos, the runtime has no
// permission to directly open the dynamic library on the application side.
// The runtime opens the dynamic library on the application side by using
// the dynamic loading interface on the default namespace.
void LoaderManager::RegisterLoadFunc()
{
    if (!IsCJRomSdkNamespace()) {
        return;
    }

    void* handle = OpenCJEnvFile(GetCJEnvFile());
    if (handle == nullptr) {
        return;
    }

    CJEnvMethods* envFuncs = CreateCJEnvMethods(handle);
    if (envFuncs == nullptr) {
        dlclose(handle);
        return;
    }

    void* loadCJLibraryFunc = nullptr;
    void* loadLibraryFunc = nullptr;
    if (!TryGetLoadFunctions(envFuncs, loadCJLibraryFunc, loadLibraryFunc)) {
        dlclose(handle);
        return;
    }

    loader->RegisterLoadFunc(loadCJLibraryFunc, loadLibraryFunc);
    dlclose(handle);
}
#endif

void LoaderManager::PreInitializePackage(Uptr address) { loader->TryThrowException(address); };
} // namespace MapleRuntime

namespace MapleRuntime {
void LoaderManager::RegisterStaticRoots(Uptr addr, U32 size)
{
    _static_roots.RegisterRoots(reinterpret_cast<StaticRootTable::StaticRootArray*>(addr), size);
}

void LoaderManager::UnregisterStaticRoots(Uptr addr, U32 size)
{
    _static_roots.UnregisterRoots(reinterpret_cast<StaticRootTable::StaticRootArray*>(addr), size);
}

void LoaderManager::VisitStaticRoots(const NativeSlotVisitor& visitor)
{
    _static_roots.VisitRoots(visitor);
#ifdef INTERPRETER_ENABLED
    VisitInterpreterGlobalRoots(&visitor);
#endif
}

}

namespace MapleRuntime {
void StaticRootTable::RegisterRoots(StaticRootArray* addr, U32 size)
{
    std::lock_guard<std::mutex> lock(gcRootsLock);
    // L741: map::insert keeps first value; must not inflate totalRootsCount on dup key.
    auto result = gcRootsBuckets.insert(std::pair<StaticRootArray*, U32>(addr, size));
    if (!result.second) {
        LOG(RTLOG_ERROR,
            "StaticRootTable::RegisterRoots duplicate key %p size %u (kept size %u); totalRootsCount not increased",
            addr, size, result.first->second);
        return;
    }
    totalRootsCount += size;
}

void StaticRootTable::UnregisterRoots(StaticRootArray* addr, U32 size)
{
    std::lock_guard<std::mutex> lock(gcRootsLock);
    auto iter = gcRootsBuckets.find(addr);
    if (iter == gcRootsBuckets.end()) {
        LOG(RTLOG_ERROR, "StaticRootTable::UnregisterRoots missing key %p size %u", addr, size);
        return;
    }
    if (iter->second != size) {
        LOG(RTLOG_ERROR,
            "StaticRootTable::UnregisterRoots size mismatch key %p caller %u registered %u; using registered",
            addr, size, iter->second);
        totalRootsCount -= iter->second;
    } else {
        totalRootsCount -= size;
    }
    gcRootsBuckets.erase(iter);
}

void StaticRootTable::VisitRoots(const NativeSlotVisitor& visitor)
{
    std::lock_guard<std::mutex> lock(gcRootsLock);
    for (auto iter = gcRootsBuckets.begin(); iter != gcRootsBuckets.end(); iter++) {
        U32 gcRootsSize = iter->second;
        StaticRootArray* array = iter->first;
        for (USize i = 0; i < gcRootsSize; i++) {
            visitor(*array->content[i]);
        }
    }
}
}
