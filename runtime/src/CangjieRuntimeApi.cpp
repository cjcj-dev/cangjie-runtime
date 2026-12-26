// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include <condition_variable>
#include <set>
#if defined(_WIN64)
#include <windows.h>
#elif defined(__APPLE__)
#include "sys/sysctl.h"
#else
#include "sys/sysinfo.h"
#endif

#include "Base/Log.h"
#include "Base/LogFile.h"
#include "Base/Semaphore.h"
#include "Cangjie.h"
#include "CjcjSelfhost/CoreApiBridge.h"
#include "Concurrency/CJThreadModel/CJThreadModel.h"
#include "ExceptionManager.inline.h"
#include "Mutator/Mutator.h"
#include "Mutator/MutatorManager.h"
#include "Heap/z/zDriver.hpp"
#include "RuntimeConfig.h"
#include "RuntimeStartup.h"
#include "os/Processor.h"
#include "UnwindStack/MangleNameHelper.h"
#include "Loader/CjFileLoader/CjFileLoader.h"
#include "Loader/ElfUnloadQuiescence.h"
#include "LoaderManager.h"
#include "Interpreter/InterpreterSpecific.h"
#include "Interpreter/RuntimeAPI.h"
#if defined(__OHOS__) && (__OHOS__ == 1)
#include "Inspector/FileStream.h"
#include "Inspector/ProfilerAgentImpl.h"
#endif
#ifndef _WIN64
#include "SignalManager.h"
#endif
#include "schedule.h"
#include "CJThread/src/syscall/include/inner/syscall_impl.h"
#if defined(CANGJIE_SANITIZER_SUPPORT)
#include "Sanitizer/SanitizerInterface.h"
#endif
#include "CpuProfiler/CpuProfiler.h"
#include "Heap/z/zDriverPort.hpp"
#include "Common/ScopedObjectAccess.h"
#include "Common/ColourEncoding.h"
#include "Heap/shared/gcArguments.hpp"
#include "HeapManager.h"
#include "HeapManager.inline.h"

CANGJIE_RT_API_DECLS_BEGIN

#if !defined(CJCJ_SELFHOST_CORE_API)

static std::atomic_bool g_runtimeInited = ATOMIC_VAR_INIT(false);
static std::atomic_bool g_runtimeFinished = ATOMIC_VAR_INIT(false);
static std::condition_variable g_conditionVariable;
static std::mutex g_mtx;
static size_t g_sysmemSize = 1U * MapleRuntime::GB;
static std::set<uintptr_t> futureSet;

static void CheckSysmemSize()
{
#if defined(_WIN64)
    MEMORYSTATUSEX memInfo;
    memInfo.dwLength = sizeof(MEMORYSTATUSEX);
    bool ret = GlobalMemoryStatusEx(&memInfo);
    if (ret) {
        g_sysmemSize = memInfo.ullTotalPhys;
    } else {
        LOG(RTLOG_ERROR, "Get system memory failed.\n");
    }
#elif defined(__APPLE__)
    const int sz = 2;
    int mib[sz];
    size_t length = sizeof(g_sysmemSize);
    mib[0] = CTL_HW;
    mib[1] = HW_MEMSIZE;
    sysctl(mib, sz, &g_sysmemSize, &length, nullptr, 0);
#else
    struct sysinfo memInfo;
    int ret = sysinfo(&memInfo);
    if (ret == 0) {
        g_sysmemSize = memInfo.totalram * memInfo.mem_unit;
    } else {
        LOG(RTLOG_ERROR, "Get system memory failed. msg: %s.\n", strerror(errno));
    }
#endif
}

static bool CheckInitConfig(const struct RuntimeParam& param)
{
    const size_t maxStackSize = 1U * 1024 * 1024; // 1GB
    // Global init func need stack size no less than 64KB.
    if ((param.coParam.coStackSize < 64 || param.coParam.coStackSize > maxStackSize) &&
        param.coParam.coStackSize != 0) {
        LOG(RTLOG_ERROR, "RuntimeParam.coParam.coStackSize must be in range [64KB, 1GB].\n");
        return false;
    }
    // Region size must be in range [system page size, 2048KB].
    const size_t minRegionSize = MapleRuntime::MRT_PAGE_SIZE / MapleRuntime::KB;
    const size_t maxRegionSize = 2048; // 2048KB
    if (param.heapParam.regionSize != 0 &&
        (param.heapParam.regionSize < minRegionSize || param.heapParam.regionSize > maxRegionSize)) {
        LOG(RTLOG_ERROR, "RuntimeParam.heapParam.regionSize must be in range [%zuKB, 2048KB].\n", minRegionSize);
        return false;
    }
    return true;
}

RTErrorCode SetRuntimeInitFlag()
{
    if (g_runtimeFinished.load()) {
        LOG(RTLOG_ERROR, "Cangjie runtime has been finished and don't support init again.");
        return E_FAILED;
    }
    if (g_runtimeInited.load()) {
        LOG(RTLOG_ERROR, "Cangjie runtime has been initialized and don't support init again.");
        return E_FAILED;
    }
    g_runtimeInited.store(true);
    return E_OK;
}

RTErrorCode SetRuntimeFiniFlag()
{
    if (!g_runtimeInited.load()) {
        LOG(RTLOG_ERROR, "Cangjie runtime has not been initialized when executing finish.");
        return E_FAILED;
    }
    if (g_runtimeFinished.load()) {
        LOG(RTLOG_ERROR, "Cangjie runtime has been finished and don't support finish again.");
        return E_FAILED;
    }
    g_runtimeFinished.store(true);
    return E_OK;
}

void NotifyRuntimeSchedulerReady(ScheduleHandle scheduler)
{
    if (scheduler != MapleRuntime::Runtime::Current().GetConcurrencyModel().GetThreadScheduler()) {
        return;
    }
    std::unique_lock<std::mutex> lock(g_mtx);
    g_runtimeInited.store(true);
    g_conditionVariable.notify_all();
}

static void* StartCJRuntime(void* arg)
{
    RuntimeParam* p = static_cast<RuntimeParam*>(arg);
    MapleRuntime::CangjieRuntime::CreateAndInit(*p);
    MapleRuntime::ThreadLocal::SetCJProcessorFlag(true);
    int result = ScheduleStart();
    if (result != 0) {
        LOG(RTLOG_FATAL, "Failed to start runtime scheduler: %d", result);
    }
    return nullptr;
}

RTErrorCode InitCJRuntime(const struct RuntimeParam* param)
{
    if (g_runtimeFinished.load()) {
        LOG(RTLOG_ERROR, "Cangjie runtime has been finished and don't support init again.");
        return E_FAILED;
    }
    // Runtime has been initialized, return 0 directly.
    if (g_runtimeInited.load()) {
        LOG(RTLOG_ERROR, "Cangjie runtime has been initialized and don't support init again.");
        return E_OK;
    }
#if defined(GENERAL_ASAN_SUPPORT_INTERFACE)
    MapleRuntime::Sanitizer::AsanRead(param, sizeof(struct RuntimeParam));
#endif
    CheckSysmemSize();
    if (!CheckInitConfig(*param)) {
        return E_ARGS;
    }
#ifdef _WIN64
    size_t defaultStackSize = 128; // default 128KB in windows, measured in KB
#elif defined(__OHOS__) || defined(__ANDROID__)
    size_t defaultStackSize = 1024; // default 1MB in OHOS, measured in KB
#else
    size_t defaultStackSize = 128; // default 128KB, measured in KB
#endif
    MapleRuntime::OS::InitializeProcessorCount();
    const uint32_t defaultProcs = MapleRuntime::OS::InitialActiveProcessorCount();
    size_t initHeapSize = param->heapParam.heapSize == 0 ? 64 * 1024 : param->heapParam.heapSize;
#if defined(__OHOS__)
    // use limited heap size in OHOS devices --
    // (   , 2GB] -- 128MB
    // (2GB, 4GB] -- 256MB
    // (4GB,    ) -- 512MB
    if (g_sysmemSize <= 2U * MapleRuntime::GB) {
        // 128MB
        initHeapSize = 128 * MapleRuntime::MB / MapleRuntime::KB;
    } else if (g_sysmemSize <= 4U * MapleRuntime::GB) {
        // 256MB
        initHeapSize = 256 * MapleRuntime::MB / MapleRuntime::KB;
    } else {
        // 512MB
        initHeapSize = 512 * MapleRuntime::MB / MapleRuntime::KB;
    }
#endif
    RuntimeParam config = {
        .heapParam = {
            // Default value of region size is 64KB.
            .regionSize = param->heapParam.regionSize == 0 ? 64 : param->heapParam.regionSize,
            // Default value of heap size is 64 * 1024KB.
            .heapSize = initHeapSize,
            .heapSizeSet = param->heapParam.heapSizeSet || param->heapParam.heapSize != 0,
            .softHeapSize = param->heapParam.softHeapSize,
            .softHeapSizeSet = param->heapParam.softHeapSizeSet || param->heapParam.softHeapSize != 0,
        },
        .gcParam = {
            // Zero disables timer collections (ZGC z_globals.hpp:62-66).
            .backupGCInterval = param->gcParam.backupGCInterval * MapleRuntime::SECOND_TO_NANO_SECOND,
            .parallelGCThreads = param->gcParam.parallelGCThreads,
            .concGCThreads = param->gcParam.concGCThreads,
            .youngGCThreads = param->gcParam.youngGCThreads,
            .oldGCThreads = param->gcParam.oldGCThreads,
            .parallelGCThreadsSet = param->gcParam.parallelGCThreadsSet,
            .concGCThreadsSet = param->gcParam.concGCThreadsSet,
            .youngGCThreadsSet = param->gcParam.youngGCThreadsSet,
            .oldGCThreadsSet = param->gcParam.oldGCThreadsSet,
            .staticGCThreads = param->gcParam.staticGCThreads,
            .maxTenuringThreshold = param->gcParam.maxTenuringThreshold,
            .zTenuringThreshold = param->gcParam.zTenuringThreshold,
            .maxTenuringThresholdSet = param->gcParam.maxTenuringThresholdSet,
            .zTenuringThresholdSet = param->gcParam.zTenuringThresholdSet,
        },
        .logParam = {
            .logLevel = param->logParam.logLevel,
        },
        .coParam = {
            // Default value of thread stack size is 1 * 1024KB
            .thStackSize = param->coParam.thStackSize == 0 ? 1 * 1024 : param->coParam.thStackSize,
            .coStackSize = param->coParam.coStackSize == 0 ? defaultStackSize : param->coParam.coStackSize,
            .processorNum = param->coParam.processorNum == 0 ? defaultProcs : param->coParam.processorNum,
        }
    };

    if (!MapleRuntime::GCArguments::parse_vm_init_args(config.heapParam)) {
        return E_ARGS;
    }
    if (!MapleRuntime::GCArguments::initialize_heap_flags_and_sizes(config.heapParam)) {
        return E_ARGS;
    }

    pthread_t thread;
    pthread_attr_t attr;
    size_t stackSize = config.coParam.thStackSize * MapleRuntime::KB;
    ScheduleHandle scheduler = NULL;
#if defined(__linux__) || defined(hongmeng) || defined(__APPLE__)
    // PTHREAD_STACK_MIN is not supported in Windows.
    const size_t minStackSize = static_cast<size_t>(PTHREAD_STACK_MIN);
    if (stackSize < minStackSize) {
        stackSize = minStackSize;
    }
#endif
    CHECK_PTHREAD_CALL(pthread_attr_init, (&attr), "init pthread attr");
    CHECK_PTHREAD_CALL(pthread_attr_setdetachstate, (&attr, PTHREAD_CREATE_JOINABLE), "set pthread joinable");
    CHECK_PTHREAD_CALL(pthread_attr_setstacksize, (&attr, stackSize), "set pthread stacksize");
    CHECK_PTHREAD_CALL(pthread_create, (&thread, &attr, StartCJRuntime, &config), "create StartCJRuntime thread");
    CHECK_PTHREAD_CALL(pthread_attr_destroy, (&attr), "destroy pthread attr");

    // Waiting for runtime initialize completely before continue.
    std::unique_lock<std::mutex> lck(g_mtx);
    g_conditionVariable.wait(lck, [] { return g_runtimeInited.load(); });
    scheduler = MapleRuntime::Runtime::Current().GetConcurrencyModel().GetThreadScheduler();
    ScheduleSetToCurrentThread(scheduler);
    lck.unlock();
#ifndef _WIN64
    MapleRuntime::SignalStack::StartDispatcher();
#endif
#if defined(__IOS__)
    auto* loader = MapleRuntime::LoaderManager::GetInstance()->GetLoader();
    MapleRuntime::BaseFile* initFile = nullptr;
    std::unique_ptr<MapleRuntime::ElfUnloadQuiescence::PendingTask> initPending;
    {
        MapleRuntime::ElfUnloadQuiescence::SharedTaskAdmissionScope admission;
        loader->VisitBaseFile([&](MapleRuntime::BaseFile* file) {
            std::vector<MapleRuntime::Uptr> entries;
            file->GetGlobalInitFunc(entries);
            if (!entries.empty()) {
                initPending = std::make_unique<MapleRuntime::ElfUnloadQuiescence::PendingTask>(entries.front(), admission);
                initFile = file;
            }
            return true;
        });
    }
    if (initFile != nullptr) { loader->DoInitImage(initFile); }
#endif
    return E_OK;
}

#ifdef INTERPRETER_ENABLED
RTErrorCode InitCJInterpreter(const struct InterpreterParam* param)
{
    if (g_runtimeFinished.load()) {
        LOG(RTLOG_ERROR, "Interpreter initialization started too late, runtime is already fully initialized.");
        return E_STATE;
    }
    if (MapleRuntime::Runtime::CurrentRef() == nullptr) {
        LOG(RTLOG_ERROR, "Cangjie runtime should be initialized before interpreter initialization.");
        return E_STATE;
    }
    if (param == nullptr) {
        LOG(RTLOG_ERROR, "Interpreter initialization parameter is null.");
        return E_ARGS;
    }
#if defined(GENERAL_ASAN_SUPPORT_INTERFACE)
    MapleRuntime::Sanitizer::AsanRead(param, sizeof(struct InterpreterParam));
#endif
    return MapleRuntime::InitInterpreter(*param);
}
#endif

void* InitUIScheduler()
{
    if (!g_runtimeInited.load()) {
        LOG(RTLOG_ERROR, "Cangjie runtime should be initialized when initialize a sub scheduler.");
        return nullptr;
    }
    auto runtime = reinterpret_cast<MapleRuntime::CangjieRuntime*>(&MapleRuntime::Runtime::Current());
    auto scheduler = runtime->CreateSingleThreadScheduler();
    if (scheduler == nullptr) {
        LOG(RTLOG_ERROR, "Fail to create and init a sub scheduler.");
        return nullptr;
    }
    return scheduler;
}

RTErrorCode RunUIScheduler(unsigned long long timeout)
{
    if (!g_runtimeInited.load()) {
        LOG(RTLOG_ERROR, "Cangjie runtime should be initialized when run a sub scheduler.");
        return E_FAILED;
    }
    auto result = ScheduleStartNoWait(timeout);
    return result == 0 ? E_OK : E_FAILED;
}

RTErrorCode SetCJCommandLineArgs(int argc, const char* argv[])
{
    if (!g_runtimeInited.load()) {
        LOG(RTLOG_ERROR, "Cangjie runtime should be initialized when setting command line args.");
        return E_FAILED;
    }
    if (argc <= 0 || argv == nullptr) {
        LOG(RTLOG_WARNING, "Cangjie command line args are not set.");
        return E_OK;
    }
#if defined(GENERAL_ASAN_SUPPORT_INTERFACE)
    for (int i = 0; i < argc; ++i) {
        // just verify the address is right
        MapleRuntime::Sanitizer::AsanRead(argv[i], 1);
    }
#endif
    reinterpret_cast<MapleRuntime::CangjieRuntime*>(&MapleRuntime::Runtime::Current())->SetCommandLinesArgs(argc, argv);
    return E_OK;
}

// The function will stop scheduler and finish runtime.
RTErrorCode FiniCJRuntime()
{
    if (!g_runtimeInited.load()) {
        LOG(RTLOG_ERROR, "Cangjie runtime has not been initialized when executing finish.");
        return E_FAILED;
    }
    if (!g_runtimeFinished.exchange(true)) {
        // Ensure that sampling thread is stopped before finishing runtime.
        MapleRuntime::CpuProfiler::GetInstance().TryStopSampling();

        MapleRuntime::Mutator* mutator = MapleRuntime::Mutator::GetMutator();
        if (mutator != nullptr) {
            MapleRuntime::MutatorManager::Instance().TransitMutatorToExit();
        }
        ScheduleHandle scheduler = MapleRuntime::Runtime::Current().GetConcurrencyModel().GetThreadScheduler();
#ifndef _WIN64
        MapleRuntime::SignalStack::StopDispatcher();
#endif
        const int stopResult =
        ScheduleStopOutside(scheduler);
        if (stopResult != 0) {
            // A native call has not returned: its termination barrier still owns
            // runtime storage (HotSpot runtime/threads.cpp:996-1000).
            return E_FAILED;
        }
        MapleRuntime::CangjieRuntime::FiniAndDelete();
        return E_OK;
    }
    LOG(RTLOG_ERROR, "Cangjie runtime has been finished and don't support finish again.");
    return E_OK;
}

enum FutureFlag : uint8_t {
    FLAG_WAITING,
    FLAG_DONE,
    FLAG_RELEASED,
};

struct FutureImpl {
    const CJTaskFunc fn;
    MapleRuntime::ElfUnloadQuiescence::PendingTask pendingTask;
    void* arg;
    // After publication, res and flag are protected by g_mtx. futureSet's
    // mutex only protects membership; it is not a pin for concurrent use of
    // a handle that its owner is releasing.
    void* res{ nullptr };
    FutureFlag flag{ FLAG_WAITING };
    std::mutex g_mtx;
    std::condition_variable cv;

    explicit FutureImpl(void* arg, const CJTaskFunc fn = nullptr)
        : fn(fn), pendingTask(reinterpret_cast<MapleRuntime::Uptr>(fn)), arg(arg)
    {
    }
};

static void* UserFuncExecutor(void* arg, [[maybe_unused]] unsigned int len)
{
    auto lwtData = static_cast<MapleRuntime::LWTData*>(arg);
    auto fi = static_cast<FutureImpl*>(lwtData->fn);
    uintptr_t threadData = MapleRuntime::MRT_GetThreadLocalData();
    // mutator has been set to a valid pointer before.
    MapleRuntime::Mutator* mutator = reinterpret_cast<MapleRuntime::ThreadLocalData*>(threadData)->mutator;
    MapleRuntime::MRT_PreRunManagedCode(mutator, 0, reinterpret_cast<MapleRuntime::ThreadLocalData*>(threadData));
    void* ptr = MapleRuntime::ExecuteCangjieStub(fi->arg, 0, 0, reinterpret_cast<void*>(fi->fn),
                                                 reinterpret_cast<void*>(threadData), 0);
    {
        MapleRuntime::ElfUnloadQuiescence::PendingTask::CompletionScope taskComplete(fi->pendingTask);
    }
#ifdef CANGJIE_TSAN_SUPPORT
    MapleRuntime::Sanitizer::TsanFinalize();
#endif
    MapleRuntime::ExceptionManager::CheckAndDumpException();
    MapleRuntime::Runtime::Current().GetMutatorManager().TransitMutatorToExit();

    bool needDelete = false;
    // Set the return value and notify possible GetTaskRet to return, or delete the future directly.
    {
        std::lock_guard<std::mutex> lck(fi->g_mtx);
        fi->res = ptr;
        if (fi->flag == FLAG_RELEASED) {
            needDelete = true;
        } else {
            fi->flag = FLAG_DONE;
        }
        fi->cv.notify_all();
    }
    if (needDelete) {
        std::lock_guard<std::mutex> lock(g_mtx);
        auto it = futureSet.find(reinterpret_cast<uintptr_t>(fi));
        futureSet.erase(it);
        delete fi;
    }
    return ptr;
}

bool CheckRuntimeValid(const CJTaskFunc func)
{
    if (func == nullptr) {
        LOG(RTLOG_ERROR, "task func can not be nullptr.\n");
        return false;
    }
    if (!g_runtimeInited.load()) {
        LOG(RTLOG_ERROR, "Cangjie runtime has not been initialized.\n");
        return false;
    }
    if (g_runtimeFinished.load()) {
        LOG(RTLOG_ERROR, "Cangjie runtime has been finished.\n");
        return false;
    }
    return true;
}

extern "C" MRT_EXPORT bool MRT_CheckRuntimeFinished()
{
    return g_runtimeFinished.load();
}

size_t CJ_MCC_ReleaseFreeHeap(size_t keepBytes)
{
    if (!MapleRuntime::ConcurrentGCThread::IsRuntimeInitialized() || g_runtimeFinished.load()) {
        return 0;
    }
    return MapleRuntime::Heap::GetHeap().ReleaseFreeHeap(keepBytes);
}

ScheduleHandle GetScheduler()
{
    ScheduleHandle scheduler = MapleRuntime::Runtime::Current().GetConcurrencyModel().GetThreadScheduler();
    if (scheduler == nullptr) {
        LOG(RTLOG_ERROR, "failed to get scheduler.\n");
        return nullptr;
    }
    return scheduler;
}

CJThreadHandle RunCJTaskImpl(const CJTaskFunc func, void* args, int num = 0, CJThreadSpecificDataInner* data = nullptr,
                             ScheduleHandle schedule = nullptr)
{
    MapleRuntime::ScopedEntryTrace trace("CJRT_INVOKE_CJTASK_ASYNC");
    if (!CheckRuntimeValid(func)) {
        return nullptr;
    }
    ScheduleHandle scheduler = schedule == nullptr ? GetScheduler() : schedule;
    if (scheduler == nullptr) {
        return nullptr;
    }
    auto fi = new FutureImpl(args, func);
    if (UNLIKELY(fi == nullptr)) {
        LOG(RTLOG_ERROR, "new future failed.\n");
        return nullptr;
    }
    {
        std::lock_guard<std::mutex> lck(g_mtx);
        futureSet.insert(reinterpret_cast<uintptr_t>(fi));
    }
    CJThreadAttr attr;
    CJThreadAttrInit(&attr);
    CJThreadAttrNameSet(&attr, "cangjie");
    if (data != nullptr) {
#if defined(GENERAL_ASAN_SUPPORT_INTERFACE)
        MapleRuntime::Sanitizer::AsanRead(data, sizeof(CJThreadSpecificDataInner));
#endif
        if (CJThreadAttrSpecificSet(&attr, num, data) != 0) {
            LOG(RTLOG_ERROR, "failed to set cjthread specific, please check your input num.\n");
            std::lock_guard<std::mutex> lck(g_mtx);
            futureSet.erase(reinterpret_cast<uintptr_t>(fi));
            delete fi;
            return nullptr;
        }
    }

    MapleRuntime::LWTData lwtData {};
    lwtData.fn = fi;
    CJThreadHandle handle = CJThreadNewToSchedule(scheduler, (const struct CJThreadAttr*)(&attr), UserFuncExecutor,
                                                  &lwtData, sizeof(lwtData), CJTHREAD_CREATE_SOURCE_DEFAULT, ZPointerStoreGoodMask);
    if (handle == nullptr) {
        LOG(RTLOG_ERROR, "failed to create cjthread.\n");
        std::lock_guard<std::mutex> lck(g_mtx);
        auto it = futureSet.find(reinterpret_cast<uintptr_t>(fi));
        futureSet.erase(it);
        delete fi;
        return nullptr;
    }
    return fi;
}

// asan read is in RunCJTaskImpl, so no need to intercept here
CJThreadHandle RunCJTask(const CJTaskFunc func, void* args) { return RunCJTaskImpl(func, args); }
CJThreadHandle RunCJTaskToSchedule(const CJTaskFunc func, void* args, ScheduleHandle schedule)
{
    if (schedule == nullptr) {
        LOG(RTLOG_ERROR, "schedule is invalid, failed to create cjthread.\n");
        return nullptr;
    }
    return RunCJTaskImpl(func, args, 0, nullptr, schedule);
}

CJThreadHandle RunCJTaskWithLocal(const CJTaskFunc func, void* args, struct CJThreadSpecificData* data, int num)
{
    CJThreadSpecificDataInner* specificData = (CJThreadSpecificDataInner*)data;
    return RunCJTaskImpl(func, args, num, specificData);
}

static void* UserFuncWrapper(void* arg)
{
    auto fi = static_cast<FutureImpl*>(arg);
    uintptr_t threadData = MapleRuntime::MRT_GetThreadLocalData();
    MapleRuntime::Mutator* mutator = reinterpret_cast<MapleRuntime::ThreadLocalData*>(threadData)->mutator;
    MapleRuntime::MRT_PreRunManagedCode(mutator, 0, reinterpret_cast<MapleRuntime::ThreadLocalData*>(threadData));
    void* ptr = MapleRuntime::ExecuteCangjieStub(fi->arg, 0, 0, reinterpret_cast<void*>(fi->fn),
                                                 reinterpret_cast<void*>(threadData), 0);
    {
        MapleRuntime::ElfUnloadQuiescence::PendingTask::CompletionScope taskComplete(fi->pendingTask);
    }

    MapleRuntime::ExceptionManager::CheckAndDumpException();
    MapleRuntime::Runtime::Current().GetMutatorManager().TransitMutatorToExit();

    delete fi;
    return ptr;
}

SemiCJThreadHandle CreateCJThread(const CJTaskFunc func, void *arg, struct CJThreadSpecificData* data,
                                  int num)
{
    if (!CheckRuntimeValid(func)) {
        return nullptr;
    }
    ScheduleHandle scheduler = GetScheduler();
    if (scheduler == nullptr) {
        return nullptr;
    }
    auto fi = new FutureImpl(arg, func);
    if (UNLIKELY(fi == nullptr)) {
        LOG(RTLOG_ERROR, "new future failed.\n");
        return nullptr;
    }

    CJThreadAttr attr;
    CJThreadAttrInit(&attr);
    if (data != nullptr && CJThreadAttrSpecificSet(&attr, num, (CJThreadSpecificDataInner*)data) != 0) {
        LOG(RTLOG_ERROR, "failed to set CJThreadSpecificData, check in-arg num.\n");
        delete fi;
        return nullptr;
    }

    CJThreadHandle handle = CJ_CJThreadCreate((const struct CJThreadAttr*)(&attr), UserFuncWrapper, fi);
    if (handle == nullptr) {
        LOG(RTLOG_ERROR, "failed to create cjthread.\n");
        delete fi;
        return nullptr;
    }
    return handle;
}

int SuspendCJThread(void) { return CJ_CJThreadYield(); }

int ResumeCJThread(SemiCJThreadHandle co) { return CJ_CJThreadResume(co); }

int GetCJThreadState(SemiCJThreadHandle co) { return CJ_CJThreadStateGet(co); }

void *GetCJThreadResult(SemiCJThreadHandle co) { return CJ_CJThreadResultGet(co); }

int DestoryCJThread(SemiCJThreadHandle co) { return CJ_CJThreadDestroy(co); }

int SuspendSchedule(void)
{
    int ret = ScheduleSuspend();
    return ret == 0 ? E_OK : E_STATE;
}

int ResumeSchedule(void)
{
    int ret = ScheduleResume();
    return ret == 0 ? E_OK : E_STATE;
}

bool AnyTask(void) { return ScheduleAnyCJThreadOrTimer(); }

// NetPollNotifyAdd and NetPollNotifyDel was used for datacom, not available on Windows for the moment.
#if defined(__linux__) || defined(hongmeng)
void* NetPollNotifyAdd(int fd, int events, NetPollNotifyFunc func, void* arg)
{
    return SchdpollNotifyAdd(fd, events, func, arg);
}

int NetPollNotifyDel(int fd, void* pd) { return SchdpollNotifyDel(fd, pd); }
#endif

// asan read is in GetTaskRetWithTimeout, so no need to intercept here
int GetTaskRet(const CJThreadHandle handle, void** ret) { return GetTaskRetWithTimeout(handle, ret, int64_t(0)); }

// C2N makes the mutator GC-safe, but leaves its processor bound. A native
// future wait must also let the scheduler run the task that completes it.
class TaskResultWaitScope {
public:
    void Enter()
    {
        entered = EnterTaskResultWait();
    }

    ~TaskResultWaitScope()
    {
        if (entered) {
            SyscallExit();
        }
    }

private:
    bool entered = false;
};

int GetTaskRetWithTimeout(const CJThreadHandle handle, void** ret, int64_t timeout)
{
    if (handle == nullptr || ret == nullptr) {
        return E_ARGS;
    }
    auto fi = static_cast<FutureImpl*>(handle);
    {
        std::lock_guard<std::mutex> lock(g_mtx);
        auto it = futureSet.find(reinterpret_cast<uintptr_t>(fi));
        if (it == futureSet.end()) {
            return E_ARGS;
        }
    }
#if defined(GENERAL_ASAN_SUPPORT_INTERFACE)
    MapleRuntime::Sanitizer::AsanRead(fi, sizeof(FutureImpl));
#endif
    // Declare before the lock: success, timeout and early error returns must
    // release the future mutex before SyscallExit can requeue this cjthread.
    // Capture a frame that survives the wait, not TaskResultWaitScope's constructor.
    // SyscallExit must also finish before we restore this unwind top.
    MapleRuntime::ScopedEnterSaferegion safeRegion(false);
    TaskResultWaitScope waitScope;
    std::unique_lock<std::mutex> lck(fi->g_mtx);
    if (fi->flag != FLAG_DONE && fi->flag != FLAG_WAITING) {
        return E_ARGS;
    }
#if defined(GENERAL_ASAN_SUPPORT_INTERFACE)
    MapleRuntime::Sanitizer::AsanWrite(ret, sizeof(fi->res));
#endif
    if (fi->flag == FLAG_DONE) {
        *ret = fi->res;
        return E_OK;
    }
    waitScope.Enter();
    if (timeout <= 0) {
        fi->cv.wait(lck, [fi] { return fi->flag == FLAG_DONE; });
        *ret = fi->res;
        return E_OK;
    }
    bool got = fi->cv.wait_for(lck, std::chrono::nanoseconds(timeout), [fi] { return fi->flag == FLAG_DONE; });
    if (got) {
        *ret = fi->res;
        return E_OK;
    }
    return E_TIMEOUT;
}

void ReleaseHandle(const CJThreadHandle handle)
{
    if (handle == nullptr) {
        return;
    }
    auto fi = static_cast<FutureImpl*>(handle);
    {
        std::lock_guard<std::mutex> lock(g_mtx);
        auto it = futureSet.find(reinterpret_cast<uintptr_t>(fi));
        if (it == futureSet.end()) {
            return;
        }
    }
#if defined(GENERAL_ASAN_SUPPORT_INTERFACE)
    MapleRuntime::Sanitizer::AsanRead(fi, sizeof(FutureImpl));
#endif
    bool needDelete = false;
    {
        std::lock_guard<std::mutex> lck(fi->g_mtx);
        if (fi->flag != FLAG_DONE && fi->flag != FLAG_WAITING) {
            return;
        }
        needDelete = (fi->flag != FLAG_WAITING);
        fi->flag = FLAG_RELEASED;
    }
    // WAITING transfers deletion to the executor; DONE leaves it here. Drop
    // the future lock before taking the membership lock, just as the executor
    // does. The owner must not release concurrently with another handle user.
    if (needDelete) {
        std::lock_guard<std::mutex> lock(g_mtx);
        futureSet.erase(reinterpret_cast<uintptr_t>(fi));
        delete fi;
    }
}

int LoadCJLibrary(const char* libName)
{
    if (libName == nullptr) {
        LOG(RTLOG_ERROR, "libName can NOT be NULL.\n");
        return E_ARGS;
    }
    void* retHandler = MapleRuntime::LoaderManager::GetInstance()->LoadCJLibrary(libName);
    if (retHandler == nullptr) {
        LOG(RTLOG_ERROR, "LoadCJLibrary fail.\n");
        return E_ARGS;
    }
#ifdef _WIN64
    if (g_runtimeInited.load()) {
        MapleRuntime::Runtime::Current().GetWinModuleManager().ReadWinModuleAtRunning();
    }
#endif
    return E_OK;
}

#if defined(__OHOS__) && (__OHOS__ == 1)
void RegisterUncaughtExceptionHandler(const CJUncaughtExceptionInfo& handler)
{
    MapleRuntime::ExceptionManager& exceptionManager = MapleRuntime::Runtime::Current().GetExceptionManager();
    exceptionManager.RegisterUncaughtExceptionHandler(handler);
}

void RegisterEventHandler(const CJEventReportInfo& handler)
{
    MapleRuntime::ExceptionManager& exceptionManager = MapleRuntime::Runtime::Current().GetExceptionManager();
    exceptionManager.RegisterEventHandler(handler);
}
#endif

char* CJ_MRT_DemangleHandle(const char* functionName)
{
    MapleRuntime::MangleNameHelper helper(functionName);
    helper.Demangle();
    MapleRuntime::CString methodname = helper.GetDemangleName();
    int32_t len = strlen(methodname.GetStr());
    // demangleName should be freed by caller.
    char* demangleName = reinterpret_cast<char*>(malloc(len + 1));
    if (demangleName == nullptr) {
        LOG(RTLOG_ERROR, "malloc demangleName failed, size is %d", len + 1);
        return nullptr;
    }
    int32_t ret = strcpy_s(demangleName, len + 1, methodname.GetStr());
    if (ret != EOK) {
        LOG(RTLOG_ERROR, "strcpy_s failed when copy func or file names");
        return nullptr;
    }
    return demangleName;
}

#if defined(__OHOS__) && (__OHOS__ == 1)
using SendMsgCB = std::function<void(const std::string& message)>;
void ProfilerAgent(const std::string& message, SendMsgCB sendMsg)
{
    MapleRuntime::ProfilerAgentImpl(message, sendMsg);
}
#endif

int LoadCJLibraryWithInit(const char* libName)
{
    if (LoadCJLibrary(libName) != E_OK) {
        LOG(RTLOG_ERROR, "LoadCJLibrary fail.\n");
        return E_ARGS;
    }
    int ret = InitCJLibrary(libName);
    if (ret != 0) {
        LOG(RTLOG_ERROR, "LoadCJLibrary fail. as InitCJLibrary return false\n");
        MapleRuntime::LoaderManager::GetInstance()->UnLoadLibrary(libName);
        return E_ARGS;
    }
    return E_OK;
}

int InitCJLibrary(const char* libName)
{
    if (!g_runtimeInited.load()) {
        LOG(RTLOG_ERROR, "runtime has NOT been initialized.\n");
        return E_ARGS;
    }

    if (libName == nullptr) {
        return E_ARGS;
    }
#if defined(__OHOS__)
    bool ret = MapleRuntime::MRT_CJLibInit(const_cast<char*>(libName));
    return ret ? E_OK : E_ARGS;
#else
    // run cj func should execute within cjthread environment,
    CJThreadHandle future =
        RunCJTask(reinterpret_cast<CJTaskFunc>(MapleRuntime::MRT_CJLibInit), const_cast<char*>(libName));
    if (future == nullptr) {
        LOG(RTLOG_ERROR, "InitCJLibrary fail. as RunCJTask return null\n");
        return E_ARGS;
    }
    union {
        bool asBool;
        void* asPtr;
    } ret = {};
    ret.asPtr = nullptr;
    GetTaskRet(future, &ret.asPtr);
    ReleaseHandle(future);
    return ret.asBool ? E_OK : E_ARGS;
#endif
}

void* FindCJSymbol(const char* libName, const char* symbolName)
{
    if (libName == nullptr || symbolName == nullptr) {
        return nullptr;
    }

    MapleRuntime::Uptr symbol = MapleRuntime::LoaderManager::GetInstance()->FindSymbol(libName, symbolName);
    return reinterpret_cast<void*>(symbol);
}

int UnloadCJLibrary(const char* libName)
{
    // Runtime has not been initialized, report error and return.
    if (libName == nullptr) {
        return E_ARGS;
    }
    if (MapleRuntime::LoaderManager::GetInstance()->UnLoadLibrary(libName) == 0) {
        return E_OK;
    }
    return E_ARGS;
}

void RegisterStackInfoCallbacks(UpdateStackInfoFunc uFunc)
{
    CJRegisterStackInfoCallbacks(uFunc);
}

void RegisterArkVMInRuntime(unsigned long long vm)
{
    CJRegisterArkVMInRuntime(vm);
}

int CJThreadKeyCreate(CJThreadKey* key, DestructorFunc destructor)
{
#if defined(GENERAL_ASAN_SUPPORT_INTERFACE)
    MapleRuntime::Sanitizer::AsanRead(key, sizeof(CJThreadKey));
#endif
    return CJThreadKeyCreateInner(key, destructor);
}

int CJThreadSetspecific(CJThreadKey key, void* value) { return CJThreadSetspecificInner(key, value); }

#ifndef _WIN64
void AddHandlerToSignalStack(int signal, SignalAction* sa)
{
    MapleRuntime::SignalManager::AddHandlerToSignalStack(signal, sa);
}

void RemoveHandlerFromSignalStack(int signal, bool (*fn)(int, siginfo_t*, void*))
{
    MapleRuntime::SignalManager::RemoveHandlerFromSignalStack(signal, fn);
}
#endif

#if (defined(_WIN64))
void CJ_MCC_RegisterLogHandle(MapleRuntime::LogHandle handle) { MapleRuntime::Logger::RegisterLogHandle(handle); }
#endif

void* CJThreadGetspecific(CJThreadKey key) { return CJThreadGetspecificInner(key); }

void CJ_MRT_DumpHeapSnapshot(int fd)
{
#if defined(__OHOS__) && (__OHOS__ == 1)
    // Fork child process to perform heap dump asynchronously
    // Parent process does not wait, returns immediately
    LOG(RTLOG_INFO, "start child process for heap dump from hidumper");
    pid_t childPid = MapleRuntime::CjHeapData::ForkAndDumpHeap(fd, false);
    if (childPid < 0) {
        LOG(RTLOG_ERROR, "Failed to start child process for heap dump");
    }
#else
    MapleRuntime::ScopedEnterSaferegion enterSaferegion(false);
    MapleRuntime::CjHeapData cjHeapData;
    cjHeapData.DumpHeap(fd);
#endif
}

void CJ_MRT_ForceFullGC() { MapleRuntime::HeapManager::RequestGC(MapleRuntime::GC_REASON_USER); }

// Native stdlib blocking syscalls (e.g. std.process pipe I/O and waits) run
// inside a C2N saferegion, which makes the mutator GC-safe while leaving the
// CJThread processor bound. Detaching the processor across the blocking call
// prevents processor starvation and pipe-buffer deadlocks when concurrent tasks
// block in kernel I/O while peer tasks sit in local run queues.
MRT_EXPORT bool CJ_MRT_EnterBlockingSyscall(void)
{
    MapleRuntime::Mutator* mutator = MapleRuntime::Mutator::GetMutator();
    if (mutator != nullptr && !mutator->InSaferegion()) {
        return false;
    }
    return EnterTaskResultWait();
}

MRT_EXPORT void CJ_MRT_ExitBlockingSyscall(void) { ExitTaskResultWait(); }

#else  // CJCJ_SELFHOST_CORE_API

// All lifecycle, command-line args, futex-backed task-handle pool, UI/scheduler
// wrappers, signal leaves, GC threshold, and MRT_DumpLog logic live in pure-Cangjie
// `cjcj-runtime/packages/rt_api/src/{rt_base_os.cj,rt_live_api.cj}`.
// This translation unit retains only the C++ subsystem hook table (`g_apiHooks`)
// and `UserFuncExecutorLive` / `UserFuncWrapperLive` trampolines for sibling C++
// subsystems (ZGC, CJThread, Loader, Signal, CpuProfiler).

static void* StartCJRuntimeLive(void* arg)
{
    RuntimeParam* p = static_cast<RuntimeParam*>(arg);
    MapleRuntime::CangjieRuntime::CreateAndInit(*p);
    MapleRuntime::ThreadLocal::SetCJProcessorFlag(true);
    int result = ScheduleStart();
    if (result != 0) {
        LOG(RTLOG_FATAL, "Failed to start runtime scheduler: %d", result);
    }
    return nullptr;
}

static void* UserFuncExecutorLive(void* arg, [[maybe_unused]] unsigned int len)
{
    auto lwtData = static_cast<MapleRuntime::LWTData*>(arg);
    uint64_t slot = reinterpret_cast<uint64_t>(lwtData->fn);
    auto fn = reinterpret_cast<CJTaskFunc>(_CN6rt_api18rtApiTaskSlotGetFnHm(slot));
    void* fnArg = reinterpret_cast<void*>(_CN6rt_api19rtApiTaskSlotGetArgHm(slot));
    auto* pending = reinterpret_cast<MapleRuntime::ElfUnloadQuiescence::PendingTask*>(
        _CN6rt_api23rtApiTaskSlotGetPendingHm(slot));
    uintptr_t threadData = MapleRuntime::MRT_GetThreadLocalData();
    MapleRuntime::Mutator* mutator = reinterpret_cast<MapleRuntime::ThreadLocalData*>(threadData)->mutator;
    MapleRuntime::MRT_PreRunManagedCode(mutator, 0, reinterpret_cast<MapleRuntime::ThreadLocalData*>(threadData));
    void* ptr = MapleRuntime::ExecuteCangjieStub(fnArg, 0, 0, reinterpret_cast<void*>(fn),
                                                 reinterpret_cast<void*>(threadData), 0);
    if (pending != nullptr) {
        MapleRuntime::ElfUnloadQuiescence::PendingTask::CompletionScope taskComplete(*pending);
    }
#ifdef CANGJIE_TSAN_SUPPORT
    MapleRuntime::Sanitizer::TsanFinalize();
#endif
    MapleRuntime::ExceptionManager::CheckAndDumpException();
    MapleRuntime::Runtime::Current().GetMutatorManager().TransitMutatorToExit();
    (void)_CN6rt_api21rtApiTaskSlotCompleteHmm(slot, reinterpret_cast<uint64_t>(ptr));
    return ptr;
}

struct SemiTaskCtxLive {
    const CJTaskFunc fn;
    MapleRuntime::ElfUnloadQuiescence::PendingTask pendingTask;
    void* arg;
    SemiTaskCtxLive(void* a, const CJTaskFunc f)
        : fn(f), pendingTask(reinterpret_cast<MapleRuntime::Uptr>(f)), arg(a) {}
};

static void* UserFuncWrapperLive(void* arg)
{
    auto* ctx = static_cast<SemiTaskCtxLive*>(arg);
    uintptr_t threadData = MapleRuntime::MRT_GetThreadLocalData();
    MapleRuntime::Mutator* mutator = reinterpret_cast<MapleRuntime::ThreadLocalData*>(threadData)->mutator;
    MapleRuntime::MRT_PreRunManagedCode(mutator, 0, reinterpret_cast<MapleRuntime::ThreadLocalData*>(threadData));
    void* ptr = MapleRuntime::ExecuteCangjieStub(ctx->arg, 0, 0, reinterpret_cast<void*>(ctx->fn),
                                                 reinterpret_cast<void*>(threadData), 0);
    {
        MapleRuntime::ElfUnloadQuiescence::PendingTask::CompletionScope taskComplete(ctx->pendingTask);
    }
    MapleRuntime::ExceptionManager::CheckAndDumpException();
    MapleRuntime::Runtime::Current().GetMutatorManager().TransitMutatorToExit();
    delete ctx;
    return ptr;
}

using CoreApiHook = uint64_t (*)(uint64_t, uint64_t, uint64_t, uint64_t);

static uint64_t ApiHookLogError(uint64_t code, uint64_t arg0, uint64_t, uint64_t)
{
    switch (code) {
        case 1: LOG(RTLOG_ERROR, "Cangjie runtime has been finished and don't support init again."); break;
        case 2: LOG(RTLOG_ERROR, "Cangjie runtime has been initialized and don't support init again."); break;
        case 3: LOG(RTLOG_ERROR, "Cangjie runtime has not been initialized when executing finish."); break;
        case 4: LOG(RTLOG_ERROR, "Cangjie runtime has been finished and don't support finish again."); break;
        case 5: LOG(RTLOG_ERROR, "RuntimeParam.coParam.coStackSize must be in range [64KB, 1GB].\n"); break;
        case 6: LOG(RTLOG_ERROR, "RuntimeParam.heapParam.regionSize must be in range [%zuKB, 2048KB].\n",
                    static_cast<size_t>(arg0)); break;
        case 7: LOG(RTLOG_ERROR, "Cangjie runtime should be initialized when initialize a sub scheduler."); break;
        case 8: LOG(RTLOG_ERROR, "Fail to create and init a sub scheduler."); break;
        case 9: LOG(RTLOG_ERROR, "Cangjie runtime should be initialized when run a sub scheduler."); break;
        case 10: LOG(RTLOG_ERROR, "Cangjie runtime should be initialized when setting command line args."); break;
        case 11: LOG(RTLOG_WARNING, "Cangjie command line args are not set."); break;
        case 12: LOG(RTLOG_ERROR, "task func can not be nullptr.\n"); break;
        case 13: LOG(RTLOG_ERROR, "Cangjie runtime has not been initialized.\n"); break;
        case 14: LOG(RTLOG_ERROR, "Cangjie runtime has been finished.\n"); break;
        case 15: LOG(RTLOG_ERROR, "schedule is invalid, failed to create cjthread.\n"); break;
        case 16: LOG(RTLOG_ERROR, "new future failed.\n"); break;
        case 17: LOG(RTLOG_ERROR, "libName can NOT be NULL.\n"); break;
        case 18: LOG(RTLOG_ERROR, "LoadCJLibrary fail.\n"); break;
        case 19: LOG(RTLOG_ERROR, "runtime has NOT been initialized.\n"); break;
        case 20: LOG(RTLOG_ERROR, "InitCJLibrary fail. as RunCJTask return null\n"); break;
        case 21: LOG(RTLOG_ERROR, "The threshold must be greater than 0.\n"); break;
        default: break;
    }
    return 0;
}

static uint64_t ApiHookInitStart(uint64_t configPtr, uint64_t, uint64_t, uint64_t)
{
    auto* config = reinterpret_cast<RuntimeParam*>(configPtr);
    if (!MapleRuntime::GCArguments::parse_vm_init_args(config->heapParam)) {
        return static_cast<uint64_t>(static_cast<int64_t>(E_ARGS));
    }
    if (!MapleRuntime::GCArguments::initialize_heap_flags_and_sizes(config->heapParam)) {
        return static_cast<uint64_t>(static_cast<int64_t>(E_ARGS));
    }
    pthread_t thread;
    pthread_attr_t attr;
    size_t stackSize = config->coParam.thStackSize * MapleRuntime::KB;
    const size_t minStackSize = static_cast<size_t>(PTHREAD_STACK_MIN);
    if (stackSize < minStackSize) {
        stackSize = minStackSize;
    }
    CHECK_PTHREAD_CALL(pthread_attr_init, (&attr), "init pthread attr");
    CHECK_PTHREAD_CALL(pthread_attr_setdetachstate, (&attr, PTHREAD_CREATE_JOINABLE), "set pthread joinable");
    CHECK_PTHREAD_CALL(pthread_attr_setstacksize, (&attr, stackSize), "set pthread stacksize");
    CHECK_PTHREAD_CALL(pthread_create, (&thread, &attr, StartCJRuntimeLive, config), "create StartCJRuntime thread");
    CHECK_PTHREAD_CALL(pthread_attr_destroy, (&attr), "destroy pthread attr");
    return static_cast<uint64_t>(E_OK);
}

static uint64_t ApiHookInitFinish(uint64_t, uint64_t, uint64_t, uint64_t)
{
    ScheduleHandle scheduler = MapleRuntime::Runtime::Current().GetConcurrencyModel().GetThreadScheduler();
    ScheduleSetToCurrentThread(scheduler);
#ifndef _WIN64
    MapleRuntime::SignalStack::StartDispatcher();
#endif
    return 0;
}

static uint64_t ApiHookFiniRun(uint64_t, uint64_t, uint64_t, uint64_t)
{
    MapleRuntime::CpuProfiler::GetInstance().TryStopSampling();
    MapleRuntime::Mutator* mutator = MapleRuntime::Mutator::GetMutator();
    if (mutator != nullptr) {
        MapleRuntime::MutatorManager::Instance().TransitMutatorToExit();
    }
    ScheduleHandle scheduler = MapleRuntime::Runtime::Current().GetConcurrencyModel().GetThreadScheduler();
#ifndef _WIN64
    MapleRuntime::SignalStack::StopDispatcher();
#endif
    const int stopResult = ScheduleStopOutside(scheduler);
    if (stopResult != 0) {
        return static_cast<uint64_t>(static_cast<int64_t>(E_FAILED));
    }
    MapleRuntime::CangjieRuntime::FiniAndDelete();
    return static_cast<uint64_t>(E_OK);
}

static uint64_t ApiHookIsCurrSched(uint64_t sched, uint64_t, uint64_t, uint64_t)
{
    return reinterpret_cast<ScheduleHandle>(sched) ==
        MapleRuntime::Runtime::Current().GetConcurrencyModel().GetThreadScheduler() ? 1u : 0u;
}

static uint64_t ApiHookInitUISched(uint64_t, uint64_t, uint64_t, uint64_t)
{
    auto runtime = reinterpret_cast<MapleRuntime::CangjieRuntime*>(&MapleRuntime::Runtime::Current());
    return reinterpret_cast<uint64_t>(runtime->CreateSingleThreadScheduler());
}

static uint64_t ApiHookRunUISched(uint64_t timeout, uint64_t, uint64_t, uint64_t)
{
    return static_cast<uint64_t>(ScheduleStartNoWait(timeout));
}

static uint64_t ApiHookGetScheduler(uint64_t, uint64_t, uint64_t, uint64_t)
{
    ScheduleHandle scheduler = MapleRuntime::Runtime::Current().GetConcurrencyModel().GetThreadScheduler();
    if (scheduler == nullptr) {
        LOG(RTLOG_ERROR, "failed to get scheduler.\n");
        return 0;
    }
    return reinterpret_cast<uint64_t>(scheduler);
}

static uint64_t ApiHookSubmitTask(uint64_t slotPtr, uint64_t schedPtr, uint64_t dataPtr, uint64_t num)
{
    MapleRuntime::ScopedEntryTrace trace("CJRT_INVOKE_CJTASK_ASYNC");
    uint64_t fnAddr = _CN6rt_api18rtApiTaskSlotGetFnHm(slotPtr);
    auto* pending = new (std::nothrow) MapleRuntime::ElfUnloadQuiescence::PendingTask(
        static_cast<MapleRuntime::Uptr>(fnAddr));
    if (pending == nullptr) {
        return 0;
    }
    (void)_CN6rt_api23rtApiTaskSlotSetPendingHmm(slotPtr, reinterpret_cast<uint64_t>(pending));

    CJThreadAttr attr;
    CJThreadAttrInit(&attr);
    CJThreadAttrNameSet(&attr, "cangjie");
    if (dataPtr != 0) {
        auto* data = reinterpret_cast<CJThreadSpecificDataInner*>(dataPtr);
        if (CJThreadAttrSpecificSet(&attr, static_cast<int>(num), data) != 0) {
            LOG(RTLOG_ERROR, "failed to set cjthread specific, please check your input num.\n");
            return 0;
        }
    }
    MapleRuntime::LWTData lwtData{};
    lwtData.fn = reinterpret_cast<void*>(slotPtr);
    CJThreadHandle handle = CJThreadNewToSchedule(
        reinterpret_cast<ScheduleHandle>(schedPtr), (const struct CJThreadAttr*)(&attr),
        UserFuncExecutorLive, &lwtData, sizeof(lwtData), CJTHREAD_CREATE_SOURCE_DEFAULT, ZPointerStoreGoodMask);
    if (handle == nullptr) {
        LOG(RTLOG_ERROR, "failed to create cjthread.\n");
        return 0;
    }
    return 1;
}

static uint64_t ApiHookTaskWaitEnter(uint64_t, uint64_t, uint64_t, uint64_t)
{
    uint64_t tok = 0;
    MapleRuntime::Mutator* mutator = MapleRuntime::Mutator::GetMutator();
    if (mutator != nullptr && !mutator->InSaferegion()) {
        if (mutator->EnterSaferegion(false)) {
            tok |= 1u;
        }
    }
    if (EnterTaskResultWait()) {
        tok |= 2u;
    }
    return tok;
}

static uint64_t ApiHookTaskWaitExit(uint64_t tok, uint64_t, uint64_t, uint64_t)
{
    if ((tok & 2u) != 0) {
        SyscallExit();
    }
    if ((tok & 1u) != 0) {
        MapleRuntime::Mutator* mutator = MapleRuntime::Mutator::GetMutator();
        if (mutator != nullptr) {
            mutator->LeaveSaferegion();
        }
    }
    return 0;
}

static uint64_t ApiHookTaskFreePending(uint64_t pendingObj, uint64_t, uint64_t, uint64_t)
{
    delete reinterpret_cast<MapleRuntime::ElfUnloadQuiescence::PendingTask*>(pendingObj);
    return 0;
}

static uint64_t ApiHookCreateCJThread(uint64_t funcPtr, uint64_t argPtr, uint64_t dataPtr, uint64_t num)
{
    ScheduleHandle scheduler = MapleRuntime::Runtime::Current().GetConcurrencyModel().GetThreadScheduler();
    if (scheduler == nullptr) {
        LOG(RTLOG_ERROR, "failed to get scheduler.\n");
        return 0;
    }
    auto* ctx = new (std::nothrow) SemiTaskCtxLive(
        reinterpret_cast<void*>(argPtr), reinterpret_cast<CJTaskFunc>(funcPtr));
    if (ctx == nullptr) {
        LOG(RTLOG_ERROR, "new future failed.\n");
        return 0;
    }
    CJThreadAttr attr;
    CJThreadAttrInit(&attr);
    if (dataPtr != 0 &&
        CJThreadAttrSpecificSet(&attr, static_cast<int>(num),
                                reinterpret_cast<CJThreadSpecificDataInner*>(dataPtr)) != 0) {
        LOG(RTLOG_ERROR, "failed to set CJThreadSpecificData, check in-arg num.\n");
        delete ctx;
        return 0;
    }
    CJThreadHandle handle = CJ_CJThreadCreate((const struct CJThreadAttr*)(&attr), UserFuncWrapperLive, ctx);
    if (handle == nullptr) {
        LOG(RTLOG_ERROR, "failed to create cjthread.\n");
        delete ctx;
        return 0;
    }
    return reinterpret_cast<uint64_t>(handle);
}

static uint64_t ApiHookCJThreadOp(uint64_t subOp, uint64_t co, uint64_t, uint64_t)
{
    auto h = reinterpret_cast<SemiCJThreadHandle>(co);
    switch (subOp) {
        case 0: return static_cast<uint64_t>(static_cast<int64_t>(CJ_CJThreadYield()));
        case 1: return static_cast<uint64_t>(static_cast<int64_t>(CJ_CJThreadResume(h)));
        case 2: return static_cast<uint64_t>(static_cast<int64_t>(CJ_CJThreadStateGet(h)));
        case 3: return reinterpret_cast<uint64_t>(CJ_CJThreadResultGet(h));
        case 4: return static_cast<uint64_t>(static_cast<int64_t>(CJ_CJThreadDestroy(h)));
        default: return 0;
    }
}

static uint64_t ApiHookSchedCtrl(uint64_t subOp, uint64_t, uint64_t, uint64_t)
{
    switch (subOp) {
        case 0: return static_cast<uint64_t>(static_cast<int64_t>(ScheduleSuspend()));
        case 1: return static_cast<uint64_t>(static_cast<int64_t>(ScheduleResume()));
        case 2: return ScheduleAnyCJThreadOrTimer() ? 1u : 0u;
        default: return 0;
    }
}

static uint64_t ApiHookNetPollAdd(uint64_t fd, uint64_t events, uint64_t funcPtr, uint64_t argPtr)
{
    return reinterpret_cast<uint64_t>(SchdpollNotifyAdd(
        static_cast<int>(fd), static_cast<int>(events),
        reinterpret_cast<NetPollNotifyFunc>(funcPtr), reinterpret_cast<void*>(argPtr)));
}

static uint64_t ApiHookNetPollDel(uint64_t fd, uint64_t pd, uint64_t, uint64_t)
{
    return static_cast<uint64_t>(static_cast<int64_t>(
        SchdpollNotifyDel(static_cast<int>(fd), reinterpret_cast<void*>(pd))));
}

static uint64_t ApiHookLoaderOp(uint64_t subOp, uint64_t a0, uint64_t a1, uint64_t)
{
    auto* lm = MapleRuntime::LoaderManager::GetInstance();
    switch (subOp) {
        case 0: return reinterpret_cast<uint64_t>(lm->LoadCJLibrary(reinterpret_cast<const char*>(a0)));
        case 1: return static_cast<uint64_t>(lm->FindSymbol(
            reinterpret_cast<const char*>(a0), reinterpret_cast<const char*>(a1)));
        case 2: return static_cast<uint64_t>(static_cast<int64_t>(
            lm->UnLoadLibrary(reinterpret_cast<const char*>(a0))));
        default: return 0;
    }
}

static uint64_t ApiHookRegStackCb(uint64_t uFunc, uint64_t, uint64_t, uint64_t)
{
    CJRegisterStackInfoCallbacks(reinterpret_cast<UpdateStackInfoFunc>(uFunc));
    return 0;
}

static uint64_t ApiHookRegArkVM(uint64_t vm, uint64_t, uint64_t, uint64_t)
{
    CJRegisterArkVMInRuntime(static_cast<unsigned long long>(vm));
    return 0;
}

static uint64_t ApiHookTsdOp(uint64_t subOp, uint64_t a0, uint64_t a1, uint64_t)
{
    switch (subOp) {
        case 0: return static_cast<uint64_t>(static_cast<int64_t>(CJThreadKeyCreateInner(
            reinterpret_cast<CJThreadKey*>(a0), reinterpret_cast<DestructorFunc>(a1))));
        case 1: return static_cast<uint64_t>(static_cast<int64_t>(CJThreadSetspecificInner(
            static_cast<CJThreadKey>(a0), reinterpret_cast<void*>(a1))));
        case 2: return reinterpret_cast<uint64_t>(CJThreadGetspecificInner(static_cast<CJThreadKey>(a0)));
        default: return 0;
    }
}

static uint64_t ApiHookSignalStackOp(uint64_t subOp, uint64_t sig, uint64_t ptr, uint64_t)
{
    if (subOp == 0) {
        MapleRuntime::SignalManager::AddHandlerToSignalStack(
            static_cast<int>(sig), reinterpret_cast<SignalAction*>(ptr));
    } else {
        MapleRuntime::SignalManager::RemoveHandlerFromSignalStack(
            static_cast<int>(sig), reinterpret_cast<bool (*)(int, siginfo_t*, void*)>(ptr));
    }
    return 0;
}

static uint64_t ApiHookReleaseFreeHeap(uint64_t keepBytes, uint64_t, uint64_t, uint64_t)
{
    if (!MapleRuntime::ConcurrentGCThread::IsRuntimeInitialized()) {
        return 0;
    }
    return static_cast<uint64_t>(MapleRuntime::Heap::GetHeap().ReleaseFreeHeap(static_cast<size_t>(keepBytes)));
}

static uint64_t ApiHookDemangle(uint64_t funcNamePtr, uint64_t, uint64_t, uint64_t)
{
    MapleRuntime::MangleNameHelper helper(reinterpret_cast<const char*>(funcNamePtr));
    helper.Demangle();
    MapleRuntime::CString methodname = helper.GetDemangleName();
    int32_t len = static_cast<int32_t>(strlen(methodname.GetStr()));
    char* demangleName = reinterpret_cast<char*>(malloc(static_cast<size_t>(len + 1)));
    if (demangleName == nullptr) {
        LOG(RTLOG_ERROR, "malloc demangleName failed, size is %d", len + 1);
        return 0;
    }
    int32_t ret = strcpy_s(demangleName, static_cast<size_t>(len + 1), methodname.GetStr());
    if (ret != EOK) {
        LOG(RTLOG_ERROR, "strcpy_s failed when copy func or file names");
        free(demangleName);
        return 0;
    }
    return reinterpret_cast<uint64_t>(demangleName);
}

static uint64_t ApiHookDumpHeap(uint64_t fd, uint64_t, uint64_t, uint64_t)
{
    MapleRuntime::ScopedEnterSaferegion enterSaferegion(false);
    MapleRuntime::CjHeapData cjHeapData;
    cjHeapData.DumpHeap(static_cast<int>(fd));
    return 0;
}

static uint64_t ApiHookForceGC(uint64_t, uint64_t, uint64_t, uint64_t)
{
    MapleRuntime::HeapManager::RequestGC(MapleRuntime::GC_REASON_USER);
    return 0;
}

static uint64_t ApiHookBlockingSyscall(uint64_t isEnter, uint64_t, uint64_t, uint64_t)
{
    if (isEnter != 0) {
        MapleRuntime::Mutator* mutator = MapleRuntime::Mutator::GetMutator();
        if (mutator != nullptr && !mutator->InSaferegion()) {
            return 0;
        }
        return EnterTaskResultWait() ? 1u : 0u;
    }
    ExitTaskResultWait();
    return 0;
}

static uint64_t ApiHookSetGCThreshold(uint64_t thresholdKB, uint64_t, uint64_t, uint64_t)
{
    if (MapleRuntime::Runtime::CurrentRef() != nullptr) {
        MapleRuntime::Runtime::Current().SetGCThreshold(thresholdKB);
    }
    return 0;
}

static uint64_t ApiHookCpuProf(uint64_t isStop, uint64_t fd, uint64_t, uint64_t)
{
    if (isStop == 0) {
        return MapleRuntime::CpuProfiler::GetInstance().StartCpuProfilerForFile() ? 1u : 0u;
    }
    return MapleRuntime::CpuProfiler::GetInstance().StopCpuProfilerForFile(static_cast<int>(fd)) ? 1u : 0u;
}

static uint64_t ApiHookDumpLog(uint64_t msgPtr, uint64_t, uint64_t, uint64_t)
{
    MapleRuntime::WriteLog(true, MapleRuntime::CJTHREAD, "%s", reinterpret_cast<const char*>(msgPtr));
    return 0;
}

static uint64_t ApiHookSignalCOp(uint64_t subOp, uint64_t a0, uint64_t a1, uint64_t a2)
{
    switch (subOp) {
        case 0:
            return reinterpret_cast<uint64_t>(signal(static_cast<int>(a0), reinterpret_cast<sighandler_t>(a1)));
        case 1:
            return static_cast<uint64_t>(static_cast<int64_t>(sigprocmask(
                static_cast<int>(a0), reinterpret_cast<const sigset_t*>(a1), reinterpret_cast<sigset_t*>(a2))));
        case 2: {
            int sig = static_cast<int>(a0);
            if (sig == SIGPIPE) {
                sigset_t set;
                CHECK_SIGNAL_CALL(sigemptyset, (&set), "sigemptyset failed in AddHandlerToSignalStack");
                CHECK_SIGNAL_CALL(sigaddset, (&set, SIGPIPE), "sigaddset failed in AddHandlerToSignalStack");
                CHECK_SIGNAL_CALL(pthread_sigmask, (SIG_UNBLOCK, &set, nullptr),
                                  "pthread_sigmask failed in AddHandlerToSignalStack");
            }
            MapleRuntime::SignalManager::AddHandlerToSignalStack(sig, reinterpret_cast<SignalAction*>(a1));
            return 0;
        }
        case 3:
            MapleRuntime::SignalManager::RemoveHandlerFromSignalStack(
                static_cast<int>(a0), reinterpret_cast<bool (*)(int, siginfo_t*, void*)>(a1));
            return 0;
        default:
            return 0;
    }
}

static uint64_t ApiHookSemWait(uint64_t semPtr, uint64_t, uint64_t, uint64_t)
{
    reinterpret_cast<MapleRuntime::Semaphore*>(semPtr)->wait();
    return 0;
}

static uint64_t ApiHookSemTryWait(uint64_t semPtr, uint64_t, uint64_t, uint64_t)
{
    return reinterpret_cast<MapleRuntime::Semaphore*>(semPtr)->trywait() ? 1u : 0u;
}

static uint64_t ApiHookInitCJLibFn(uint64_t, uint64_t, uint64_t, uint64_t)
{
    return reinterpret_cast<uint64_t>(&MapleRuntime::MRT_CJLibInit);
}

static uint64_t ApiHookInitInterpreter(uint64_t paramPtr, uint64_t, uint64_t, uint64_t)
{
#ifdef INTERPRETER_ENABLED
    if (MapleRuntime::Runtime::CurrentRef() == nullptr) {
        LOG(RTLOG_ERROR, "Cangjie runtime should be initialized before interpreter initialization.");
        return static_cast<uint64_t>(static_cast<int64_t>(E_STATE));
    }
    const auto* param = reinterpret_cast<const struct InterpreterParam*>(paramPtr);
#if defined(GENERAL_ASAN_SUPPORT_INTERFACE)
    MapleRuntime::Sanitizer::AsanRead(param, sizeof(struct InterpreterParam));
#endif
    return static_cast<uint64_t>(static_cast<int64_t>(MapleRuntime::InitInterpreter(*param)));
#else
    (void)paramPtr;
    return static_cast<uint64_t>(static_cast<int64_t>(E_FAILED));
#endif
}

// Same order as `API_HOOK_*` constants in `packages/rt_api/src/rt_live_api.cj`.
static const CoreApiHook g_apiHooks[] = {
    ApiHookLogError,        ApiHookInitStart,       ApiHookInitFinish,     ApiHookFiniRun,
    ApiHookIsCurrSched,     ApiHookInitUISched,     ApiHookRunUISched,     ApiHookGetScheduler,
    ApiHookSubmitTask,      ApiHookTaskWaitEnter,   ApiHookTaskWaitExit,   ApiHookTaskFreePending,
    ApiHookCreateCJThread,  ApiHookCJThreadOp,      ApiHookSchedCtrl,      ApiHookNetPollAdd,
    ApiHookNetPollDel,      ApiHookLoaderOp,        ApiHookRegStackCb,     ApiHookRegArkVM,
    ApiHookTsdOp,           ApiHookSignalStackOp,   ApiHookReleaseFreeHeap,ApiHookDemangle,
    ApiHookDumpHeap,        ApiHookForceGC,         ApiHookBlockingSyscall,ApiHookSetGCThreshold,
    ApiHookCpuProf,         ApiHookDumpLog,         ApiHookSignalCOp,      ApiHookSemWait,
    ApiHookSemTryWait,      ApiHookInitCJLibFn,     ApiHookInitInterpreter,
};
static_assert(sizeof(g_apiHooks) / sizeof(g_apiHooks[0]) == 35, "keep in step with rt_live_api.cj");

__attribute__((constructor)) static void InstallCoreApiHooks()
{
    cj_api_set_hooks(g_apiHooks);
}

#endif // !CJCJ_SELFHOST_CORE_API

CANGJIE_RT_API_DECLS_END
