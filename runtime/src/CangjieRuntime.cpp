// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include <cinttypes>
#include <new>

#include "Common/PageCache.h"
#include "CangjieRuntime.h"

#include "Base/Log.h"
#include "ExceptionManager.h"
#include "Heap/z/zHeap.hpp"
#include "HeapManager.h"
#include "Heap/z/concurrentGCThread.hpp"
#include "ObjectManager.h"
#include "ObjectModel/MFuncdesc.inline.h"
#include "StackManager.h"
#if defined(__linux__) || defined(hongmeng) || defined(__APPLE__)
#include "SignalManager.h"
#endif
#include "TypeInfoManager.h"
#ifdef _WIN64
#include "WinModuleManager.h"
#endif
#include "Common/ScopedObjectAccess.h"
#include "Concurrency/Concurrency.h"
#include "Heap/z/zReferenceProcessor.hpp"
#include "os/Processor.h"
#include "Heap/z/zHeap.hpp"
#include "LoaderManager.h"
#include "LogManager.h"
#include "Mutator/Mutator.h"
#include "Mutator/MutatorManager.h"
#include "Mutator/VMOperation.h"
#ifdef CANGJIE_GWPASAN_SUPPORT
#include "Sanitizer/SanitizerInterface.h"
#endif
namespace MapleRuntime {
StackGrowConfig CangjieRuntime::stackGrowConfig = StackGrowConfig::UNDEF;
StackPtrMapConfig CangjieRuntime::stackPtrMapConfig = StackPtrMapConfig::UNDEF;
extern "C" MRT_EXPORT void MRT_LibraryOnLoad(uint64_t address, bool enableGC)
{
    (void)enableGC;
    ScopedEntryTrace trace("CJRT_LOAD_LIBRARY");
    if (address == 0) {
        return;
    }
    LoaderManager* loaderManager = LoaderManager::GetInstance();
    loaderManager->LoadFile(address);
}

extern "C" MRT_EXPORT void MRT_PreInitializePackage(uint64_t address)
{
    LoaderManager* loaderManager = LoaderManager::GetInstance();
    loaderManager->PreInitializePackage(address);
}

extern "C" MRT_EXPORT void MRT_LibraryOnLoadRetainedV1(
    uint64_t address, bool enableGC, NativeImageRetainerV1 retainer)
{
    (void)enableGC;
    ScopedEntryTrace trace("CJRT_LOAD_LIBRARY_RETAINED_V1");
    if (address == 0) { return; }
    CHECK_DETAIL(retainer != nullptr, "native image retention v1: missing image-local callback");
    LoaderManager::GetInstance()->LoadFileRetainedV1(address, retainer);
}

#ifdef _WIN64
extern "C" MRT_EXPORT void* MRT_LibraryOnLoadPendingV1(uint64_t address, bool enableGC, void** cookieSlot)
{
    (void)enableGC;
    CHECK_DETAIL(address != 0 && cookieSlot != nullptr, "CJ native pending v1: missing image state");
    return LoaderManager::GetInstance()->BeginNativeImage(address, cookieSlot);
}

extern "C" MRT_EXPORT void MRT_LibraryNativeAttachV1(void* cookie, bool succeeded)
{
    if (cookie != nullptr) { LoaderManager::GetInstance()->CompleteNativeImage(cookie, succeeded); }
}

extern "C" MRT_EXPORT void MRT_LibraryNativeDetachV1(void* cookie)
{
    if (cookie != nullptr) { LoaderManager::GetInstance()->DetachNativeImage(cookie); }
}
#endif

extern "C" MRT_EXPORT void MRT_LibraryUnLoad(uint64_t address)
{
    if (address == 0 || LoaderManager::GetReleaseStatus()) {
        return;
    }
    LoaderManager* loaderManager = LoaderManager::GetInstance();
    loaderManager->UnloadFile(address);
}


#if defined(MRT_DEBUG) && (MRT_DEBUG == 1)
void DumpAllStackTrace0()
{
    LOG(RTLOG_INFO, "---------------------------Dump all cjthread stack trace--------------------------- \n");
    MutatorManager::Instance().VisitAllMutatorsExceptFinalizer([&](Mutator& mutator) {
        LOG(RTLOG_INFO, "cjthread thread:%d mutator:%p :\n", mutator.GetCJThreadId(), &mutator);
        StackManager::PrintStackTrace(&(mutator.GetUnwindContext()));
        LOG(RTLOG_INFO, "\n");
    });
}

// HotSpot vmOperations.hpp:152: the synchronous caller owns the operation.
class VM_PrintThreads final : public VMOperation {
public:
    const char* name() const override { return "dump all stack trace"; }
    void doit() override { DumpAllStackTrace0(); }
};

// dump and print StackTraces of all cjthreads
extern "C" void MRT_DumpAllStackTrace()
{
    VM_PrintThreads operation;
    VMThread::execute(&operation);
}
#ifdef __APPLE__
extern "C" MRT_EXPORT void CJ_MRT_DumpAllStackTrace();
__asm__(".global _CJ_MRT_DumpAllStackTrace\n\t.set _CJ_MRT_DumpAllStackTrace, _MRT_DumpAllStackTrace");
#else
extern "C" MRT_EXPORT void CJ_MRT_DumpAllStackTrace() __attribute__((alias("MRT_DumpAllStackTrace")));
#endif
#endif

// Runtime implementation
Runtime* Runtime::runtime = nullptr;
std::atomic<bool> g_initialized = { false };

void CangjieRuntime::CreateAndInit(const RuntimeParam& runtimeParam)
{
    ScopedEntryTrace trace("CJRT_CreateAndInit");
    if (runtime != nullptr) {
    }
    // need to create runtime
    if (g_initialized.load(std::memory_order_acquire)) {
        return;
    }
    auto cjRuntime = new (std::nothrow) CangjieRuntime(runtimeParam);
    CHECK_DETAIL(cjRuntime != nullptr, "new CangjieRuntime failed");
    Runtime::runtime = cjRuntime;
    cjRuntime->Init();
    VMThread::create();
    g_initialized.store(true, std::memory_order_release);
    ConcurrentGCThread::NotifyRuntimeInitialized();
}

void CangjieRuntime::FiniAndDelete()
{
    ScopedEntryTrace trace("CJRT_FiniAndDelete");
    if (Runtime::runtime == nullptr) {
        LOG(RTLOG_ERROR, "Fini called but Cangjie runtime is not running");
        return;
    }
    auto cjRuntime = reinterpret_cast<CangjieRuntime*>(Runtime::runtime);
    VMThread::wait_for_vm_thread_exit();
    Runtime::runtime = nullptr;
    cjRuntime->Fini();
    delete cjRuntime;
}

CangjieRuntime::CangjieRuntime(const RuntimeParam& runtimeParam) : param(runtimeParam) {}

template<typename T>
inline T* NewAndInit()
{
    T* temp = new (std::nothrow) T();
    CHECK_DETAIL(temp != nullptr, "NewAndInit failed");
    temp->Init();
    return temp;
}

template<typename T, typename A>
inline T* NewAndInit(A arg)
{
    T* temp = new (std::nothrow) T();
    CHECK_DETAIL(temp != nullptr, "NewAndInit failed");
    temp->Init(arg);
    return temp;
}

// LoaderManager must be initialized before ConcurrencyModel because of the reservedStackSize field.
// ConcurrencyModel must be initialized before SignalManager because of the stackGuardCheck field.
// HeapManager must be initialized before HeapManager because of inherited properties of signal handlers.
void CangjieRuntime::Init()
{
    PageCache::GetInstance()->Open();
    OS::InitializeProcessorCount();
#ifdef CANGJIE_GWPASAN_SUPPORT
    // setup gwpasan before heap initialized
    MapleRuntime::Sanitizer::SetupGwpAsanAsNeeded();
#endif
#ifdef _WIN64
    winModuleManager = NewAndInit<WinModuleManager>();
#endif
    stackManager = NewAndInit<StackManager>();
    logManager = NewAndInit<LogManager>();
    mutatorManager = new (std::nothrow) MutatorManager();
    CHECK_DETAIL(mutatorManager != nullptr, "mutator manager allocation failed");
    concurrencyModel = NewAndInit<Concurrency>(param.coParam);
#if defined(__linux__) || defined(hongmeng) || defined(__APPLE__)
    signalManager = NewAndInit<SignalManager>(concurrencyModel->GetStackGuardCheckFlag());
#endif
    heapManager = NewAndInit<HeapManager>(param.heapParam);
    typeInfoManager = &TypeInfoManager::GetTypeInfoManager();
    typeInfoManager->Init();
    loaderManager = LoaderManager::GetInstance();
    loaderManager->Init();
    objectManager = NewAndInit<ObjectManager>();
    exceptionManager = NewAndInit<ExceptionManager>();

    LOG(RTLOG_INFO, "Cangjie runtime started.");
    // Record runtime parameter to report. heap growth value needs to plus 1.
#if not defined(__EULER__)
    VLOG(REPORT,
        "Runtime parameter:\n\tHeap size: %zu(KB)\n\tRegion size: %zu(KB)\n\tExemption threshold: %.2f\n\t"
        "Heap utilization: %.2f\n\tHeap growth: %.2f\n\t"
        "GC Threshold: %zu(KB)\n\tGarbage threshold: %.2f\n\tGC interval: %" PRIu64 "ms\n\tBackup GC interval: %" PRIu64 "s\n\t"
        "Log level: %d\n\tThread stack size: %zu(KB)\n\tCangjie stack size: %zu(KB)\n\t"
        "Processor number: %d", param.heapParam.heapSize, param.heapParam.regionSize,
        param.heapParam.exemptionThreshold, param.heapParam.heapUtilization, 1 + param.heapParam.heapGrowth,
        param.gcParam.gcThreshold / KB, param.gcParam.garbageThreshold,
        param.gcParam.gcInterval / MILLI_SECOND_TO_NANO_SECOND, param.gcParam.backupGCInterval / SECOND_TO_NANO_SECOND,
        static_cast<int>(param.logParam.logLevel), param.coParam.thStackSize,
        param.coParam.coStackSize, param.coParam.processorNum);
#else
    VLOG(REPORT,
        "Runtime parameter:\n\tHeap size: %zu(KB)\n\tRegion size: %zu(KB)\n\tExemption threshold: %.2f\n\t"
        "Heap utilization: %.2f\n\tCache Ratio: %.2f\n\tHeap growth: %.2f\n\t"
        "GC Threshold: %zu(KB)\n\t"
        "Garbage threshold: %.2f\n\tGC interval: %" PRIu64 "ms\n\tBackup GC interval: %" PRIu64 "s\n\t"
        "Log level: %d\n\tThread stack size: %zu(KB)\n\tCangjie stack size: %zu(KB)\n\tProcessor number: %d",
        param.heapParam.heapSize, param.heapParam.regionSize, param.heapParam.exemptionThreshold,
        param.heapParam.heapUtilization, Heap::GetHeap().page_allocator().GetCacheRatio(), 1 + param.heapParam.heapGrowth,
        param.gcParam.gcThreshold / KB, param.gcParam.garbageThreshold,
        param.gcParam.gcInterval / MILLI_SECOND_TO_NANO_SECOND, param.gcParam.backupGCInterval / SECOND_TO_NANO_SECOND,
        static_cast<int>(param.logParam.logLevel), param.coParam.thStackSize,
        param.coParam.coStackSize, param.coParam.processorNum);
#endif
}

void* CangjieRuntime::CreateSubSchedulerAndInit(ScheduleType type)
{
    std::lock_guard<std::mutex> guard(mtx);
    auto concurrency = new (std::nothrow) Concurrency();
    CHECK_DETAIL(concurrency != nullptr, "NewAndInit failed");
    auto defaultParam = CangjieRuntime::GetConcurrencyParam();
    struct ConcurrencyParam coParam = {
        .thStackSize = defaultParam.thStackSize,
        .coStackSize = defaultParam.coStackSize,
        .processorNum = 1,
    };
    concurrency->Init(coParam, type);
    void* scheduler = concurrency->GetThreadScheduler();
    subModelMap.insert({scheduler, concurrency});
    return scheduler;
}

void* CangjieRuntime::CreateSingleThreadScheduler()
{
    auto coParam = CangjieRuntime::GetConcurrencyParam();
    ScheduleAttr attr;

    coParam.processorNum = 1;
    ScheduleAttrInitWithParams(&attr, coParam, false, false);

    ScheduleGetTlsHookRegister((GetTlsHookFunc)MRT_GetThreadLocalData);

    // should not use system page size to calculate reserved stack size,
    // because the page size could be different in different system.
#ifdef _WIN64
    constexpr uint32_t reservedStackSize = 24 * KB;
#else
    constexpr uint32_t reservedStackSize = 8 * KB;
#endif
    CJThreadStackReversedSet(reservedStackSize);
    return ScheduleNew(SCHEDULE_UI_THREAD, &attr);
}

bool CangjieRuntime::CheckSubSchedulerValid(void* scheduler)
{
    // Check scheduler exist.
    auto found = subModelMap.find(scheduler);
    if (found == subModelMap.end()) {
        return false;
    }
    return true;
}

template<typename T>
inline void CheckAndFini(T*& module)
{
    if (module != nullptr) {
        module->Fini();
    }

    delete module;
    module = nullptr;
}

void CangjieRuntime::Fini()
{
    // To avoid foreign thread access finalized runtime.
    ThreadLocal::ThreadLocalFini();
    // since there might be failure during initialization,
    // here we need to check and call fini.
#ifdef _WIN64
    CheckAndFini<WinModuleManager>(winModuleManager);
#endif
    CheckAndFini<ObjectManager>(objectManager);
    CheckAndFini<HeapManager>(heapManager);
    CheckAndFini<ExceptionManager>(exceptionManager);
    CheckAndFini<StackManager>(stackManager);
    loaderManager->Fini();
    typeInfoManager->Fini();
    CheckAndFini<MutatorManager>(mutatorManager);
    CheckAndFini<ConcurrencyModel>(concurrencyModel);
#if defined(__linux__) || defined(hongmeng) || defined(__APPLE__)
    CheckAndFini<SignalManager>(signalManager);
#endif
    CheckAndFini<LogManager>(logManager);
    PageCache::GetInstance()->Close();

    LOG(RTLOG_INFO, "Cangjie runtime shutdown.");
}

bool CangjieRuntime::FiniSubScheduler(void* scheduler)
{
    std::lock_guard<std::mutex> guard(mtx);
    if (!CheckSubSchedulerValid(scheduler)) {
        return false;
    }
    auto concurrency = subModelMap[scheduler];
    CheckAndFini<ConcurrencyModel>(concurrency);
    subModelMap.erase(scheduler);
    return true;
}

extern "C" bool MRT_CJLibInit(const char* libName) { return LoaderManager::GetInstance()->LibInit(libName); }
#ifdef __APPLE__
extern "C" MRT_EXPORT void CJ_MRT_LibraryOnLoad(uint64_t address, bool enableGC);
__asm__(".global _CJ_MRT_LibraryOnLoad\n\t.set _CJ_MRT_LibraryOnLoad, _MRT_LibraryOnLoad");
extern "C" MRT_EXPORT void CJ_MRT_LibraryUnLoad(uint64_t address);
__asm__(".global _CJ_MRT_LibraryUnLoad\n\t.set _CJ_MRT_LibraryUnLoad, _MRT_LibraryUnLoad");
extern "C" MRT_EXPORT void CJ_MRT_PreInitializePackage(uint64_t address);
__asm__(".global _CJ_MRT_PreInitializePackage\n\t.set _CJ_MRT_PreInitializePackage, _MRT_PreInitializePackage");
#else
extern "C" MRT_EXPORT void CJ_MRT_LibraryOnLoadRetainedV1(
    uint64_t address, bool enableGC, NativeImageRetainerV1 retainer)
    __attribute__((alias("MRT_LibraryOnLoadRetainedV1")));
extern "C" MRT_EXPORT void CJ_MRT_LibraryOnLoad(uint64_t address, bool enableGC)
    __attribute__((alias("MRT_LibraryOnLoad")));
extern "C" MRT_EXPORT void CJ_MRT_LibraryUnLoad(uint64_t address) __attribute__((alias("MRT_LibraryUnLoad")));
extern "C" MRT_EXPORT void CJ_MRT_PreInitializePackage(uint64_t address)
    __attribute__((alias("MRT_PreInitializePackage")));
#endif

#if defined(__ANDROID__) && defined(__aarch64__) && defined(__ANDROID_API__) && (__ANDROID_API__ == 23)
// Android 6 initializes the main pthread's Bionic TLS before libc publishes
// the process-wide __stack_chk_guard obtained from AT_RANDOM. Consequently,
// the main pthread can retain a zero canary while later pthreads copy R.
//
// This constructor copies the process-global guard into the current pthread's
// Bionic TLS stack-guard slot. On the investigated Android AArch64 Bionic
// versions, TPIDR_EL0 + 0x28 selects that slot; 0x28 is a byte offset (40
// decimal) from the TPIDR_EL0 base.
//
// Keep this function free of a compiler-generated stack-protector check: it
// changes the TLS value used by such a check. It only updates the pthread
// that executes the constructor.
extern "C" uintptr_t __stack_chk_guard;

static __attribute__((constructor(), no_stack_protector)) void SyncMainThreadStackGuard()
{
    uintptr_t tlsBase = 0;
    __asm__ volatile("mrs %0, tpidr_el0" : "=r"(tlsBase));
    // 0x28 is the 40-byte offset of Bionic's AArch64 TLS stack-guard word
    // from TPIDR_EL0.
    *reinterpret_cast<uintptr_t*>(tlsBase + 0x28) = __stack_chk_guard;
}
#endif
} // namespace MapleRuntime
