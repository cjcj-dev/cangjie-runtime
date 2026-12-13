// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#include "CjScheduler.h"

#include <cstdlib>
#include <cstring>
#if defined(_WIN64)
#include <windows.h>
#elif defined(__APPLE__)
#include "sys/sysctl.h"
#else
#include "sys/sysinfo.h"
#endif

#include "Base/LogFile.h"
#include "Base/CString.h"
#include "Sync/Sync.h"
#include "Base/Panic.h"
#include "Cangjie.h"
#include "CangjieRuntime.h"
#include "Mutator/MutatorManager.h"
#include "RuntimeConfig.h"
#include "os/Processor.h"
#include "Heap/shared/gcArguments.hpp"
#include "Heap/z/zHeap.hpp"
#include "schedule.h"
#include "Concurrency/ConcurrencyModel.h"
#include "ExceptionManager.h"
#include "ExceptionManager.inline.h"
#include "Mutator/Mutator.inline.h"
#include "ThreadCreatorInfo.h"
#ifdef _WIN64
#include "UnwindWin.h"
#endif
#if defined(CANGJIE_SANITIZER_SUPPORT)
#include "Sanitizer/SanitizerInterface.h"
#endif
#include "CpuProfiler/CpuProfiler.h"
#ifndef _WIN64
#include "Signal/SignalStack.h"
#endif
namespace MapleRuntime {
#ifdef __cplusplus
extern "C" {
#endif

static size_t g_initStackSize = 0;
static size_t g_sysmemSize = 1 * GB;
static const RuntimeConfigEntryV1* g_runtimeConfigEntries = nullptr;
static size_t g_runtimeConfigEntryCount = 0;

const char* GetRuntimeConfigValue(const char* name)
{
    const char* env = std::getenv(name);
    if (env != nullptr) {
        return env;
    }
    for (size_t i = 0; i < g_runtimeConfigEntryCount; ++i) {
        if (strcmp(g_runtimeConfigEntries[i].name, name) == 0) {
            return g_runtimeConfigEntries[i].value;
        }
    }
    return nullptr;
}

static void SetRuntimeConfigEntries(const RuntimeConfigEntryV1* entries, size_t count)
{
    CHECK_DETAIL(entries != nullptr || count == 0, "runtime config entries are null");
    for (size_t i = 0; i < count; ++i) {
        CHECK_DETAIL(entries[i].name != nullptr, "runtime config name is null");
        CHECK_DETAIL(entries[i].value != nullptr, "runtime config value is null");
        for (size_t j = 0; j < i; ++j) {
            CHECK_DETAIL(strcmp(entries[i].name, entries[j].name) != 0,
                "duplicate runtime config: %s", entries[i].name);
        }
    }
    g_runtimeConfigEntries = entries;
    g_runtimeConfigEntryCount = count;
}

enum TimeUnit : uint32_t {
    SECOND = 0,
    MILLI_SECOND = 1,
    MICRO_SECOND = 2,
    NANO_SECOND = 3,
};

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

static size_t InitRegionSize(size_t defaultParam)
{
    auto env = GetRuntimeConfigValue("cjRegionSize");
    if (env == nullptr) {
        return defaultParam;
    }
    size_t size = CString::ParseSizeFromEnv(env);
    // The minimum region size is system page size, measured in KB.
    size_t minSize = MapleRuntime::MRT_PAGE_SIZE / KB;
    // 64UL: The maximum region size, measured in KB, the value is 2048 KB.
    size_t maxSize = 2 * 1024UL;
    if (size >= minSize && size <= maxSize) {
        return size;
    } else {
        LOG(RTLOG_ERROR, "Unsupported cjRegionSize parameter. The unit must be added "
            "when configuring with positive integer value. "
            "Valid cjRegionSize range is [%zuKB, 2048KB].\n", minSize);
    }
    return defaultParam;
}

static double InitPercentParameterIncl(const char* name, double minSize, double maxSize, double defaultParam)
{
    auto env = GetRuntimeConfigValue(name);
    if (env == nullptr) {
        return defaultParam;
    }
    double size = CString::ParseValidFromEnv(env);
    if (size - minSize >= 0 && maxSize - size >= 0) {
        return size;
    } else {
        LOG(RTLOG_ERROR, "Unsupported %s parameter. The value must be a positive decimal. "
                "Valid %s range is [%f, %f].\n", name, name, minSize, maxSize);
    }
    return defaultParam;
}

static double InitPercentParameter(const char* name, double minSize, double maxSize, double defaultParam)
{
    auto env = GetRuntimeConfigValue(name);
    if (env != nullptr) {
        double parameter = CString::ParsePosDecFromEnv(env);
        if (parameter - minSize > 0 && maxSize - parameter >= 0) {
            return parameter;
        } else {
            LOG(RTLOG_ERROR, "Unsupported %s parameter. The value must be a positive decimal. "
                "Valid %s range is (%f, %f].\n", name, name, minSize, maxSize);
        }
    }
    return defaultParam;
}

static size_t InitSizeParameter(const char* name, size_t minSize, size_t defaultParam)
{
    auto env = GetRuntimeConfigValue(name);
    if (env != nullptr) {
        size_t parameter = CString::ParseSizeFromEnv(env);
        if (parameter > minSize) {
            return parameter;
        } else {
            LOG(RTLOG_ERROR, "Unsupported %s parameter. The unit must be added "
                "when configuring with positive integer value. "
                "Valid %s range must be greater than %zuKB.\n",
                name, name, minSize);
        }
    }
    return defaultParam;
}

static uint64_t InitTimeParameter(const char* name, uint64_t minSize, uint64_t defaultParam)
{
    auto env = GetRuntimeConfigValue(name);
    if (env != nullptr) {
        uint64_t parameter = CString::ParseTimeFromEnv(env);
        if (parameter > minSize) {
            return parameter;
        } else {
            LOG(RTLOG_ERROR, "Unsupported %s parameter. The unit must be added "
                "when configuring with positive integer value. "
                "Valid %s range must be greater than %lluns.\n", name, name,
                static_cast<unsigned long long>(minSize));
        }
    }
    return defaultParam;
}

static double InitDecParameter(const char* name, double minSize, double defaultParam)
{
    auto env = GetRuntimeConfigValue(name);
    if (env != nullptr) {
        double parameter = CString::ParsePosDecFromEnv(env);
        if (parameter - minSize > 0) {
            return parameter;
        } else {
            LOG(RTLOG_ERROR, "Unsupported %s parameter. The value must be a positive decimal. "
                "Valid %s range must be greater than %f.\n", name, name,
                minSize);
        }
    }
    return defaultParam;
}

/**
 * Init light-weight-thread stack size from environment variable.
 * The unit must be added when configuring "cjStackSize", it supports "kb", "mb", "gb".
 * Valid stack size range is [64KB, 1GB].
 * for example:
 *     export cjStackSize = 100kb
 */
static size_t InitCoStackSize()
{
#ifdef _WIN64
    size_t defaultStackSize = 128; // default 128KB in windows, measured in KB
#elif defined(CANGJIE_SANITIZER_SUPPORT)
    // cus sanitizer calls tons of instrumentation, which use more stack memory than normal does
    size_t defaultStackSize = 2048; // default 2MB in sanitizer version, measured in KB
#elif defined(__OHOS__) || defined(__ANDROID__) || defined(__APPLE__)
    size_t defaultStackSize = 1024; // default 1MB in OHOS/ANDROID/MACOS, measured in KB
#else
    size_t defaultStackSize = 128; // default 128KB, measured in KB
#endif
    size_t stackSize = 0;
    auto env = GetRuntimeConfigValue("cjStackSize");
    if (env == nullptr) {
        return defaultStackSize;
    }
    stackSize = CString::ParseSizeFromEnv(env);
#ifdef _WIN64
    const size_t minStackSize = 128; // min: 128KB.
#else
    const size_t minStackSize = 64; // min: 64KB.
#endif
    const size_t maxStackSize = 1UL * MB; // max: 1GB.
    if (stackSize >= minStackSize && stackSize <= maxStackSize) {
        return stackSize;
    } else {
        LOG(RTLOG_ERROR,
            "Unsupported cjStackSize parameter. The unit must be added when configuring with positive integer value, "
            "it supports 'KB', 'MB', 'GB'. "
            "Valid cjStackSize range is [128KB, 1GB] in Windows or [64KB, 1GB] in other systems.\n");
    }
    return defaultStackSize;
}

/**
 * Determine the max concurrency processors of cangjie program.
 * If the environment variable `cjProcessorNum` is set, check whether it is in range (0, CPU_CORE * 2], use it if yes.
 * Otherwise check whether the value of CPU_CORE is 0, use it if not.
 * Otherwise use the default value 8.
 */
// Worker counts use the existing runtime environment configuration entry.
static uint32_t InitGCWorkerCount(const char* name)
{
    const char* value = GetRuntimeConfigValue(name);
    if (value == nullptr) {
        return 0;
    }
    char* end = nullptr;
    const unsigned long count = std::strtoul(value, &end, 10);
    CHECK_DETAIL(value[0] >= '0' && value[0] <= '9' && end != value && *end == '\0' &&
                 count > 0 && count <= UINT32_MAX, "GC worker count must be a positive uint32");
    return static_cast<uint32_t>(count);
}

// ZGC z_globals.hpp: ZTenuringThreshold accepts -1 for automatic selection.
static int32_t InitTenuringThreshold(const char* name, int32_t minimum, int32_t maximum, int32_t fallback)
{
    const char* value = GetRuntimeConfigValue(name);
    if (value == nullptr) {
        return fallback;
    }
    char* end = nullptr;
    const long threshold = std::strtol(value, &end, 10);
    CHECK_DETAIL(end != value && *end == '\0' && threshold >= minimum && threshold <= maximum,
                 "Tenuring threshold outside supported range");
    return static_cast<int32_t>(threshold);
}

static bool InitStaticGCThreads()
{
    const char* value = GetRuntimeConfigValue("cjUseDynamicNumberOfGCThreads");
    if (value == nullptr) {
        return false;
    }
    CHECK_DETAIL((value[0] == '0' || value[0] == '1') && value[1] == '\0',
                 "cjUseDynamicNumberOfGCThreads must be 0 or 1");
    return value[0] == '0';
}

static uint32_t InitProcessorNum()
{
    OS::InitializeProcessorCount();
    const uint32_t defaultProcs = OS::InitialActiveProcessorCount();
    auto env = CString(GetRuntimeConfigValue("cjProcessorNum"));
    // ⛔ IsEmpty(), not Str() == nullptr: CString(nullptr) allocates an empty buffer, so
    // Str() is never null (CString.cpp:27-35). The old guard never fired; the fall-through
    // happened to give the same answer here because IsPosNumber("") is false.
    if (env.IsEmpty()) {
        return defaultProcs;
    }
    CString s = env.RemoveBlankSpace();
    if (CString::IsPosNumber(s)) {
        uint32_t custom = std::strtol(s.Str(), nullptr, 0);
        const unsigned int maxMultiple = 2;
        if (custom > 0 && custom <= (defaultProcs * maxMultiple)) {
            return custom;
        } else {
            LOG(RTLOG_ERROR,
                "Unsupported cjProcessorNum parameter. The value must be a positive integer. "
                "Valid cjProcessorNum range is (0, 2 * available processors].\n");
        }
    }
    return defaultProcs;
}

void* StartMainTask(void* arg, unsigned int len)
{
    ScheduleHandle scheduler = MapleRuntime::Runtime::Current().GetConcurrencyModel().GetThreadScheduler();
    ASSERT(arg != nullptr);
    auto lwtData = static_cast<LWTData*>(arg);
    auto execute = lwtData->fn;
    Mutator* mutator = MutatorManager::Instance().CreateMutator();
    uintptr_t threadData = MRT_GetThreadLocalData();
    MRT_PreRunManagedCode(mutator, 0, reinterpret_cast<ThreadLocalData*>(threadData));
    reinterpret_cast<ThreadLocalData*>(threadData)->isCJProcessor = true;
    int32_t res = static_cast<int32_t>(
        reinterpret_cast<uintptr_t>(ExecuteCangjieStub(0, 0, 0, execute, reinterpret_cast<void*>(threadData), 0)));
#ifdef CANGJIE_TSAN_SUPPORT
    MapleRuntime::Sanitizer::TsanFinalize();
#endif
#ifdef __OHOS__
    TRACE_FINISH_ASYNC(TRACE_CJTHREAD_EXEC, CJThreadId());
    TRACE_START_ASYNC(TRACE_CJTHREAD_EXIT, CJThreadId());
#elif defined(__ANDROID__)
    TRACE_FINISH();
    MapleRuntime::CString traceInfo = MapleRuntime::TraceInfoFormat(TRACE_CJTHREAD_EXIT, CJThreadId());
    TRACE_START(traceInfo.Str());
#endif
    CpuProfiler::GetInstance().TryStopSampling();
    RTErrorCode rtCode = SetRuntimeFiniFlag();
    if (rtCode != E_OK) {
        LOG(RTLOG_FATAL, "Finish cj runtime failed for %d\n", rtCode);
    }
#ifndef _WIN64
    // Join while this cjthread still has a mutator. TransitMutatorToExit
    // clears it, and a later schedule resume calls PreparedToRun on that
    // pointer (processor.cpp:798).
    SignalStack::StopDispatcher();
#endif
    MutatorManager::Instance().TransitMutatorToExit();
    ScheduleStop(scheduler);
    CangjieRuntime::FiniAndDelete();
#ifdef __OHOS__
    TRACE_FINISH_ASYNC(TRACE_CJTHREAD_EXIT, CJThreadId());
#elif defined(__ANDROID__)
    TRACE_FINISH();
#endif
    // If the return value is 0, func may not be successful.
    // If the value of res is a wild value (cj exception), -1 is returned.
    constexpr uint8_t errRet = 255;
    if (res > errRet || res < 0) {
        res = -1;
    }
    exit(res);
}

// The following functions are used to create threads with futures.
#if defined(__APPLE__) && defined(__aarch64__)
using FutureFunc = UnitType (*)(void*, void*, void*);
#else
using FutureFunc = UnitType (*)(...);
#endif
static UnitType g_ut;

void* WrapperTask(void* arg, unsigned int len)
{
    ASSERT(arg != nullptr);
    auto lwtData = static_cast<LWTData*>(arg);
    auto execute = lwtData->fn;
    uintptr_t threadData = MRT_GetThreadLocalData();
    // mutator has been set to a valid pointer before.
    Mutator* mutator = reinterpret_cast<ThreadLocalData*>(threadData)->mutator;
    MRT_PreRunManagedCode(mutator, 0, reinterpret_cast<ThreadLocalData*>(threadData));
    // zBarrierSetNMethod.cpp:45-91: entry barrier before consuming group roots.
    CJThreadRootEntryBarrier(mutator->GetCjthreadPtr());
    BaseObject* future = to_object(safe(RootSlotAt(&lwtData->obj).LoadPlain()));
    TypeInfo* typeInfo = future->GetTypeInfo();
#if defined(__aarch64__)
    ExecuteCangjieStub(future, typeInfo, 0, execute, reinterpret_cast<void*>(threadData), &g_ut);
#elif defined(__arm__)
    ExecuteCangjieStub(&g_ut, future, typeInfo, execute, threadData);
#elif defined(__x86_64__)
    ExecuteCangjieStub(&g_ut, future, typeInfo, execute, threadData);
#endif
    MutatorManager::Instance().TransitMutatorToExit();
    return nullptr;
}

// Sample the MCC entry itself. Inlining also leaves the bounded fallback's
// original stack depth and unwind budget intact.
static inline __attribute__((always_inline)) CreatorFrameInfo CaptureSpawnCreator()
{
    CreatorFrameInfo creator {};
#ifdef _WIN64
    Uptr pc = 0;
    Uptr sp = 0;
    GetContextWin64(&pc, &sp);
    bool done = TryCaptureCreator(pc, sp, creator);
#else
    bool done = TryCaptureCreator(static_cast<FrameAddress*>(__builtin_frame_address(0)), creator);
#endif
    return done ? creator : CaptureCreator();
}

void* MCC_NewCJThread(void* execute, void* future, void* scheduler)
{
#if defined(CANGJIE_TSAN_SUPPORT)
    void* pc = __builtin_return_address(0);
    MapleRuntime::Sanitizer::TsanFuncEntry(pc);
#endif
    LWTData data {};
    data.execute = nullptr;
    data.fn = execute;
    data.threadObject = nullptr;
    data.obj = nullptr;
    StorePlain(RootSlotAt(&data.obj), from_object(from_native_ref(future)));
    if (!scheduler) {
        scheduler = MapleRuntime::Runtime::Current().GetConcurrencyModel().GetThreadScheduler();
    }
    const auto creator = CaptureSpawnCreator();
    CJThreadHandle handle = CJThreadNewWithCreator(scheduler, nullptr, WrapperTask, &data, sizeof(LWTData),
            CJTHREAD_CREATE_SOURCE_DEFAULT, ZPointerStoreGoodMask, creator);
    if (handle == nullptr) {
#if defined(CANGJIE_TSAN_SUPPORT)
        MapleRuntime::Sanitizer::TsanFuncExit();
#endif
        return nullptr;
    }
#if defined(CANGJIE_TSAN_SUPPORT)
    MapleRuntime::Sanitizer::TsanFuncExit();
#endif
    return handle;
}

bool MRT_NewForeignCJThread()
{
    if (ThreadLocal::IsCJProcessor() || ThreadLocal::GetMutator() != nullptr) {
        return false;
    }
    TRACE_START("CJRT_INVOKE_CJTASK");
    ScheduleHandle scheduler = nullptr;
    if (ThreadLocal::GetForeignCJThread() == nullptr) {
        auto runtime = reinterpret_cast<MapleRuntime::CangjieRuntime*>(&MapleRuntime::Runtime::Current());
        scheduler = runtime->CreateSubSchedulerAndInit(SCHEDULE_FOREIGN_THREAD);
        CHECK_DETAIL(scheduler != nullptr, "failed to create foreign scheduler");
        CJThreadAttr attr;
        CJThreadAttrInit(&attr);
        CJThreadAttrNameSet(&attr, "cangjie");
        LWTData data = {};
        CJThreadHandle cjthread =
            CJThreadNewToSchedule(scheduler, (const struct CJThreadAttr*)(&attr), WrapperTask, &data, sizeof(LWTData),
            CJTHREAD_CREATE_SOURCE_DEFAULT, ZPointerStoreGoodMask);
        if (cjthread == nullptr) {
            // CJThreadNew already retires a constructed identity if queue
            // publication fails. Release the otherwise unused scheduler too;
            // false is reserved for nested entry, never an attach failure.
            (void)runtime->FiniSubScheduler(scheduler);
            LOG(RTLOG_FATAL, "failed to create foreign cjthread");
        }
        MutatorManager::Instance().SetMainThreadHandle(cjthread);
        CJThreadPreemptOffCntAdd();
        RebindCJThread(cjthread);
        ThreadLocal::SetForeignCJThread(cjthread);
        ThreadLocal::SetSchedule(scheduler);
        ThreadLocal::SetProtectAddr(nullptr);
        ScheduleNetpollInit(); // Initializes netpool only on the first execution.
    } else {
        // EndForeign retires the logical Mutator, but the OS thread retains
        // its scheduling carrier until TLS destruction. Re-entry must create
        // a new identity, not bind the retired one or skip managed setup.
        // Active/nested entries returned above and never reach this branch.
        MutatorManager::ConstructMutator(ThreadLocal::GetForeignCJThread());
    }

    void* cjthread = ThreadLocal::GetForeignCJThread();
    ThreadLocal::SetCJThread(cjthread);
    Mutator* mutator = reinterpret_cast<Mutator*>(CJThreadGetMutator());
    // Register under management R-lock (CreateMutator / CreateRuntimeMutator). Do not hold the
    // lock across LeaveSaferegion: managed-entry may block on STW/phase.
    // Anchors: MutatorManager.cpp:115-128,181-198; UnwindCApi.cpp:136-141; gcr_stw ESCAPE 1.
    auto& mutatorManager = MutatorManager::Instance();
    mutatorManager.MutatorManagementRLock();
    mutatorManager.BindMutator(*mutator);
    if (scheduler == nullptr) {
        scheduler = GetCJThreadScheduler();
        ThreadLocal::SetSchedule(scheduler);
        ThreadLocal::SetProtectAddr(nullptr);
    }
    mutator->InitForeignCJThread();
    mutatorManager.MutatorManagementRUnlock();
    // N2C stubs call MRT_LeaveSaferegion next (all N2CStub.S); mirror MRT_PreRunManagedCode.
    if (UNLIKELY(mutatorManager.SyncTriggered())) {
        mutator->SetSuspensionFlag(Mutator::SuspensionType::SUSPENSION_FOR_SYNC);
    }
    // 1: state is SCHEDULE_RUNNING
    SetSchedulerState(1);
#ifdef __OHOS__
    TRACE_START_ASYNC(TRACE_CJTHREAD_EXEC, CJThreadGetId(cjthread));
#elif defined(__ANDROID__)
    MapleRuntime::CString traceInfo = MapleRuntime::TraceInfoFormat(TRACE_CJTHREAD_EXEC, CJThreadGetId(cjthread));
    TRACE_START(traceInfo.Str());
#endif
    return true;
}

bool MRT_EndForeignCJThread()
{
    if (ThreadLocal::IsCJProcessor()) {
        return false;
    }
#if defined(__OHOS__)
    unsigned long long cjthreadId = CJThreadGetId(ThreadLocal::GetForeignCJThread());
    TRACE_FINISH_ASYNC(TRACE_CJTHREAD_EXEC, cjthreadId);
#elif defined(__ANDROID__)
    TRACE_FINISH();
#endif
    MapleRuntime::ExceptionManager::CheckAndDumpException();
    MapleRuntime::Runtime::Current().GetMutatorManager().TransitMutatorToExit();
    ThreadLocal::SetCJThread(nullptr);
    // 0: state is SCHEDULE_INIT
    SetSchedulerState(0);
    TRACE_FINISH();
    return true;
}

static void* WrapperExclusiveClosure(void* arg, unsigned int len)
{
    ASSERT(arg != nullptr);
    auto lwtData = static_cast<LWTData*>(arg);
    uintptr_t threadData = MRT_GetThreadLocalData();
    Mutator* mutator = reinterpret_cast<ThreadLocalData*>(threadData)->mutator;
    MRT_PreRunManagedCode(mutator, 0, reinterpret_cast<ThreadLocalData*>(threadData));
    // zBarrierSetNMethod.cpp:45-91: entry barrier before consuming group roots.
    CJThreadRootEntryBarrier();
    BaseObject* executeClosure = to_object(safe(RootSlotAt(&lwtData->execute).LoadPlain()));
    BaseObject* closureObj = to_object(safe(RootSlotAt(&lwtData->obj).LoadPlain()));
#if defined(__aarch64__)
    ExecuteExclusiveCangjieStub(closureObj, nullptr, executeClosure, reinterpret_cast<void*>(threadData), &g_ut);
#elif defined(__x86_64__)
    ExecuteExclusiveCangjieStub(&g_ut, nullptr, closureObj, executeClosure, reinterpret_cast<void*>(threadData));
#elif defined(__arm__)
    TypeInfo* ti = closureObj->GetTypeInfo();
    ExecuteExclusiveCangjieStub(&g_ut, ti, closureObj, executeClosure, reinterpret_cast<void*>(threadData));
#endif
    MutatorManager::Instance().TransitMutatorToExit();
    return nullptr;
}

void* MCC_NewExclusiveCJThread(void* executeClosure, void* closurePtr, void* futureTi)
{
    LWTData data {};
    data.execute = nullptr;
    data.fn = futureTi;
    data.obj = nullptr;
    data.threadObject = nullptr;
    StorePlain(RootSlotAt(&data.obj), from_object(from_native_ref(closurePtr)));
    StorePlain(RootSlotAt(&data.execute), from_object(from_native_ref(executeClosure)));
    CJThreadHandle handle = ExclusiveCJThreadNew(WrapperExclusiveClosure, &data, sizeof(LWTData), ZPointerStoreGoodMask);
    return handle;
}

static void ResetFinalizerThreadLocal()
{
    ThreadLocal::SetCJThread(nullptr);
    ThreadLocal::SetForeignCJThread(nullptr);
    ThreadLocal::SetSchedule(nullptr);
    ThreadLocal::SetMutator(nullptr);
    ThreadLocal::SetProtectAddr(nullptr);
    ThreadLocal::SetCJProcessorFlag(false);
    ThreadLocal::SetThreadType(ThreadType::CJ_PROCESSOR);
}

static void FiniAndFreeFinalizerScheduler(ScheduleHandle scheduler)
{
    if (scheduler == nullptr) {
        return;
    }
    auto runtime = reinterpret_cast<MapleRuntime::CangjieRuntime*>(&MapleRuntime::Runtime::Current());
    if (!runtime->FiniSubScheduler(scheduler)) {
        LOG(RTLOG_ERROR, "failed to fini finalizer sub scheduler");
    }
    SetSchedulerState(5); // 5: state is SCHEDULE_EXITED.
    ScheduleNonDefaultFree(scheduler);
}

void* NewFinalizerCJThread()
{
    // prepare foreign scheduler
    ScheduleHandle scheduler = nullptr;
    auto runtime = reinterpret_cast<MapleRuntime::CangjieRuntime*>(&MapleRuntime::Runtime::Current());
    scheduler = runtime->CreateSubSchedulerAndInit(SCHEDULE_FOREIGN_THREAD);
    if (scheduler == nullptr) {
        LOG(RTLOG_ERROR, "failed to create finalizer scheduler");
        return nullptr;
    }

    // Init finalizer cjthread
    CJThreadAttr attr;
    CJThreadAttrInit(&attr);
    CJThreadAttrNameSet(&attr, "cangjie");
    LWTData data = {};
    CJThreadHandle cjthread = CJThreadNewToSchedule(scheduler, (const struct CJThreadAttr*)(&attr),
                                                    WrapperTask, &data, sizeof(LWTData),
                                                    CJTHREAD_CREATE_SOURCE_FINALIZER, ZPointerStoreGoodMask);
    if (cjthread == nullptr) {
        LOG(RTLOG_ERROR, "failed to create finalizer cjthread");
        FiniAndFreeFinalizerScheduler(scheduler);
        return nullptr;
    }

    // Init finalizer thread local
    ThreadLocal::SetThreadType(ThreadType::FP_THREAD);
    ThreadLocal::SetCJProcessorFlag(true);
    ThreadLocal::SetCJThread(cjthread);
    CJThreadPreemptOffCntAdd();
    RebindCJThread(cjthread);
    ThreadLocal::SetForeignCJThread(cjthread);
    ThreadLocal::SetSchedule(scheduler);
    ThreadLocal::SetProtectAddr(nullptr);
    ScheduleNetpollInit(); // Initializes netpool only on the first execution.

    // Init finalizer mutator
    Mutator* mutator = static_cast<Mutator*>(CJThreadGetMutator());
    CHECK_DETAIL(mutator != nullptr, "create is null when create finalizer cjthread");
    MutatorManager::Instance().MutatorManagementRLock();
    mutator->InitTid();
    mutator->SetManagedContext(false);
    MutatorManager::Instance().BindMutator(*mutator);
    ThreadLocal::SetMutator(mutator);
    MutatorManager::Instance().MutatorManagementRUnlock();
    ThreadLocalData* threadData = reinterpret_cast<ThreadLocalData*>(MRT_GetThreadLocalData());
    // Managed-entry setup may block on sync/STW, so do not hold the mutator
    // management lock across it.
    MRT_PreRunManagedCode(mutator, 2, threadData); // 2 layers

    SetSchedulerState(1);
    return cjthread;
}

void EndFinalizerCJThread()
{
    auto* schedule = reinterpret_cast<ScheduleHandle>(ThreadLocal::GetSchedule());
    Mutator* mutator = ThreadLocal::GetMutator();
    CHECK_DETAIL(mutator != nullptr, "EndFinalizerCJThread with null mutator");
    // Same EXITING receipt path as ordinary CJThread teardown. If an epoch is
    // active, scheduler destruction reaches DestroyMutator and defers storage.
    MutatorManager::Instance().TransitMutatorToExit();

    // Free finalizer scheduler, cjthread and mutator
    FiniAndFreeFinalizerScheduler(schedule);
    ResetFinalizerThreadLocal();
}

/**
 * The thread entry function provided by runtime.
 * It is a wrapper function of the entry function from Cangjie frontend.
 */
static void* WrapperOfExecuteClosure(void* arg, unsigned int len)
{
    ASSERT(arg != nullptr);
    auto lwtData = static_cast<LWTData*>(arg);
    auto executeClosure = lwtData->fn;
    uintptr_t threadData = MRT_GetThreadLocalData();
    // mutator has been set to a valid pointer before.
    Mutator* mutator = reinterpret_cast<ThreadLocalData*>(threadData)->mutator;
    MRT_PreRunManagedCode(mutator, 0, reinterpret_cast<ThreadLocalData*>(threadData));
    // zBarrierSetNMethod.cpp:45-91: entry barrier before consuming group roots.
    CJThreadRootEntryBarrier(mutator->GetCjthreadPtr());
    BaseObject* closureObj = to_object(safe(RootSlotAt(&lwtData->obj).LoadPlain()));
    TypeInfo* futureTi = lwtData->futureTi;
#if defined(__aarch64__)
    ExecuteCangjieStub(closureObj, futureTi, 0, executeClosure, reinterpret_cast<void*>(threadData), &g_ut);
#elif defined(__arm__)
    ExecuteCangjieStub(&g_ut, closureObj, futureTi, executeClosure, threadData);
#elif defined(__x86_64__)
    ExecuteCangjieStub(&g_ut,      /* arg0: sret */
                       closureObj, /* arg1 */
                       futureTi,
                       executeClosure, threadData);
#endif
    MutatorManager::Instance().TransitMutatorToExit();
    return nullptr;
}

void* MCC_NewCJThreadNoReturn(void* executeClosure, void* closurePtr, void* scheduler, void* futureTi)
{
    LWTData data {};
    data.execute = nullptr;
    data.fn = executeClosure;
    data.obj = nullptr;
    data.threadObject = nullptr;
    StorePlain(RootSlotAt(&data.obj), from_object(from_native_ref(closurePtr)));
    data.futureTi = static_cast<TypeInfo*>(futureTi);
    if (!scheduler) {
        scheduler = MapleRuntime::Runtime::Current().GetConcurrencyModel().GetThreadScheduler();
    }
    const auto creator = CaptureSpawnCreator();
    return CJThreadNewWithCreator(scheduler, nullptr, WrapperOfExecuteClosure, &data, sizeof(LWTData),
            CJTHREAD_CREATE_SOURCE_DEFAULT, ZPointerStoreGoodMask, creator);
}

/**
 * Determine the default stack size and heap size according to system memory.
 * If system memory size is less then 1GB, heap size is 64MB and stack size is 64KB.
 * Otherwise heap size is 256MB and stack size is 1MB.
 */
static RuntimeParam InitRuntimeParam()
{
    CheckSysmemSize();
    size_t initHeapSize = g_sysmemSize > 1 * GB ? 256 * KB : 64 * KB;
    RuntimeParam param = {
        .heapParam = {
#if defined(__OHOS__) || defined(__ANDROID__)
                // Default region size is 1024KB.
                .regionSize = InitRegionSize(1024UL),
#else
                // Default region size is 64KB.
                .regionSize = InitRegionSize(64UL),
#endif
                // Default heap size is 256MB if system memory size is greater than 1GB, otherwise is 64MB.
                .heapSize = initHeapSize,
                /*
                 * The minimux live region threshold is 0% of region,
                 * the maximum is 100% of region, default to 80% of region.
                 */
                .exemptionThreshold = InitPercentParameter("cjExemptionThreshold", 0.0, 1.0, 0.8),
                /*
                 * The minimux heap utilization is 0% of heap,
                 * the maximum is 100% of heap, default to 80% of heap.
                 */
                .heapUtilization = InitPercentParameter("cjHeapUtilization", 0.0, 1.0, 0.8),
                // Default heap growth is (1 + 0.15) = 1.15.
                .heapGrowth = InitDecParameter("cjHeapGrowth", 0.0, 0.15),
                .heapSizeSet = false,
            },
        .gcParam = {
                // Default gc threshold is heapSize.
                .gcThreshold = InitSizeParameter("cjGCThreshold", 0, initHeapSize) * KB,
                // Default garbage ration is 50% of from space.
                .garbageThreshold = InitPercentParameterIncl("cjGarbageThreshold", 0.0, 1.0, 0.5),
                // Default GC interval is 150ms.
                .gcInterval = InitTimeParameter("cjGCInterval", 0, 150 * MILLI_SECOND_TO_NANO_SECOND),
                // Timer collections are disabled by default (ZGC z_globals.hpp:62-66).
                .backupGCInterval = InitTimeParameter("cjBackupGCInterval", 0, 0),
                .parallelGCThreads = InitGCWorkerCount("cjParallelGCThreads"),
                .concGCThreads = InitGCWorkerCount("cjConcGCThreads"),
                .youngGCThreads = InitGCWorkerCount("cjYoungGCThreads"),
                .oldGCThreads = InitGCWorkerCount("cjOldGCThreads"),
                .parallelGCThreadsSet = GetRuntimeConfigValue("cjParallelGCThreads") != nullptr,
                .concGCThreadsSet = GetRuntimeConfigValue("cjConcGCThreads") != nullptr,
                .youngGCThreadsSet = GetRuntimeConfigValue("cjYoungGCThreads") != nullptr,
                .oldGCThreadsSet = GetRuntimeConfigValue("cjOldGCThreads") != nullptr,
                .staticGCThreads = InitStaticGCThreads(),
                .maxTenuringThreshold = static_cast<uint32_t>(
                    InitTenuringThreshold("cjMaxTenuringThreshold", 0, 16, 15)),
                .zTenuringThreshold = InitTenuringThreshold("cjZTenuringThreshold", -1, 15, -1),
                .maxTenuringThresholdSet = GetRuntimeConfigValue("cjMaxTenuringThreshold") != nullptr,
                .zTenuringThresholdSet = GetRuntimeConfigValue("cjZTenuringThreshold") != nullptr,
            },
        .logParam = {
            .logLevel = LogFile::GetLogLevel(),
        },
        .coParam = {
                // Default thread stack size is 1 * KB KB = 1MB.
                .thStackSize = 1 * KB,
                .coStackSize = InitCoStackSize(),
                .processorNum = InitProcessorNum(),
            },
    };
    CHECK_DETAIL(GCArguments::parse_vm_init_args(param.heapParam), "Invalid heap size arguments");
    CHECK_DETAIL(GCArguments::initialize_heap_flags_and_sizes(param.heapParam),
                 "Invalid heap size flags");
    return param;
}

void MRT_CjRuntimeInit()
{
    SetRuntimeConfigEntries(nullptr, 0);
    RuntimeParam param = InitRuntimeParam();
    CangjieRuntime::CreateAndInit(param);
    RTErrorCode rtCode = SetRuntimeInitFlag();
    if (rtCode != E_OK) {
        LOG(RTLOG_FATAL, "Init cj runtime failed for %d\n", rtCode);
    }
}

void MRT_CjRuntimeInitWithConfigV1(const RuntimeConfigEntryV1* entries, size_t count)
{
    SetRuntimeConfigEntries(entries, count);
    RuntimeParam param = InitRuntimeParam();
    CangjieRuntime::CreateAndInit(param);
    RTErrorCode rtCode = SetRuntimeInitFlag();
    if (rtCode != E_OK) {
        LOG(RTLOG_FATAL, "Init cj runtime failed for %d\n", rtCode);
    }
}

void MRT_SetCommandLineArgs(int argc, const char* argv[])
{
    reinterpret_cast<CangjieRuntime*>(&MapleRuntime::Runtime::Current())->SetCommandLinesArgs(argc, argv);
    return;
}

const char** MRT_GetCommandLineArgs()
{
    return reinterpret_cast<CangjieRuntime*>(&MapleRuntime::Runtime::Current())->GetCommandLineArgs();
}

void MRT_CjRuntimeStart(void* execute)
{
    ScheduleHandle scheduler = MapleRuntime::Runtime::Current().GetConcurrencyModel().GetThreadScheduler();
    LWTData lwtData {};
    lwtData.execute = nullptr;
    lwtData.fn = execute;
    lwtData.obj = nullptr;
    lwtData.threadObject = nullptr;
    CJThreadAttr attr;
    CJThreadAttrInit(&attr);
    CJThreadAttrStackSizeSet(&attr, g_initStackSize * KB); // Set main task stack size.
    CJThreadAttrNameSet(&attr, "cangjie");
#ifndef _WIN64
    // processor.cpp:891-893: ProcessorWake returns while the scheduler is still
    // SCHEDULE_INIT. The global run queue is FIFO (schedule.cpp:1427-1430,
    // processor.cpp:129-131), and a one-processor start runs that head task
    // before anything else. Queue the dispatcher first so it enters the
    // saferegion and sem_wait before the main task can request a GC.
    // InitCJRuntime starts it only on the other public entry, after the
    // scheduler is already running.
    SignalStack::StartDispatcher();
#endif
    CJThreadHandle cjthread = CJThreadNew(scheduler, &attr, StartMainTask, &lwtData, sizeof(LWTData),
            CJTHREAD_CREATE_SOURCE_DEFAULT, ZPointerStoreGoodMask);
    MutatorManager::Instance().SetMainThreadHandle(cjthread);
    ScheduleStart();
}

int MRT_NewWaitQueue(void* waitQueuePtr) { return WaitqueueNew(reinterpret_cast<Waitqueue*>(waitQueuePtr)); }

bool ReportWaitQueueRetMsg(int err)
{
    if (err == 0) {
        return true;
    }
    if (err == WAIT_QUEUE_TIMEOUT) {
        return false;
    }
    if (err == ERRNO_QUEUE_DOESNT_EXIST) {
        LOG(RTLOG_INFO, "The waiting queue passed by the user does not exist!\n");
    }
    if (err == ERRNO_TIMER_STOP_FAILED) {
    }
    if (err == ERRNO_QUEUE_IS_EMPTY) {
    }
    if (err == ERRNO_CALLBACK_RETURN_TRUE) {
    }
    if (err == ERRNO_MALLOC_FAILED) {
        LOG(RTLOG_INFO, "Memory allocation failed!\n");
    }
    if (err == ERRNO_TIMER_STATE_INVALID) {
        LOG(RTLOG_INFO, "Illegal waiting time: time cannot be negative!\n");
    }
    return true;
}

void ReportSemRetMsg(int err)
{
    if (err == 0) {
        return;
    }
    if (err == ERRNO_SEMA_DOESNT_EXIST) {
        LOG(RTLOG_ERROR, "The semaphore transferred by the user does not exist!\n");
    }
}

bool MRT_SuspendWithTimeout(void* wq, WqCallbackFunc callBack, void* callBackObj, int64_t timeOut)
{
    auto handle = reinterpret_cast<Waitqueue*>(wq);
    return ReportWaitQueueRetMsg(WaitqueuePark(handle, timeOut, callBack, callBackObj, false));
}

void MRT_ResumeOne(void* wq, WqCallbackFunc callBack, void* callBackObj)
{
    auto handle = reinterpret_cast<Waitqueue*>(wq);
    ReportWaitQueueRetMsg(WaitqueueWakeOne(handle, callBack, callBackObj));
}

void MRT_ResumeAll(void* wq, WqCallbackFunc callBack, void* callBackObj)
{
    auto handle = reinterpret_cast<Waitqueue*>(wq);
    ReportWaitQueueRetMsg(WaitqueueWakeAll(handle, callBack, callBackObj));
}

int MRT_NewSem(void* semPtr) { return SemaNew(reinterpret_cast<Sema*>(semPtr), 0); }

void MRT_SemAcquire(void* sem, bool isPushToHead)
{
    auto handle = reinterpret_cast<Sema*>(sem);
    ReportSemRetMsg(SemaAcquire(handle, isPushToHead));
}

void MRT_SemRelease(void* sem)
{
    auto handle = reinterpret_cast<Sema*>(sem);
    ReportSemRetMsg(SemaRelease(handle));
}

int64_t MRT_GetCurrentThreadID() { return static_cast<int64_t>(CJThreadId()); }

struct SubSchedulerContextData {
    ScheduleHandle schedule;
    std::condition_variable* conditionVar;
    std::atomic_bool* inited;
    std::string threadName;
};

void* MRT_StartSubScheduler(void* args)
{
    auto runtime = reinterpret_cast<CangjieRuntime*>(&MapleRuntime::Runtime::Current());
    struct SubSchedulerContextData* data = static_cast<struct SubSchedulerContextData*>(args);
    void* schedule = runtime->CreateSubSchedulerAndInit();
#ifdef __APPLE__
    CHECK_PTHREAD_CALL(pthread_setname_np, (data->threadName.c_str()), "set sub-scheduler thread name");
#elif defined(__linux__) || defined(hongmeng)
    CHECK_PTHREAD_CALL(prctl, (PR_SET_NAME, data->threadName.c_str()), "set sub-scheduler thread name");
#endif
    data->schedule = schedule;
    data->inited->store(true);
    data->conditionVar->notify_all();
    ThreadLocal::SetCJProcessorFlag(true);
    ScheduleStart();
    return nullptr;
}

int8_t MRT_StopSubScheduler(void* schedule)
{
    auto runtime = reinterpret_cast<CangjieRuntime*>(&MapleRuntime::Runtime::Current());
    if (!runtime->FiniSubScheduler(schedule)) {
        LOG(RTLOG_ERROR, "Fail to stop sub-scheduler");
        return 1;
    }
    return 0;
}

static void ResolveCycleRefImpl()
{
    Heap::GetHeap().cross_vm().ResolveCycleRef();
}
extern "C" void CJ_MRT_RolveCycleRef()
{
    RunResolveCycle(reinterpret_cast<void*>(&ResolveCycleRefImpl));
}

const void* MRT_RuntimeNewSubScheduler()
{
    static int id = 0;
    std::condition_variable conditionVariable;
    std::atomic_bool subScheduleInited = ATOMIC_VAR_INIT(false);
    std::mutex mtx;
    struct SubSchedulerContextData args = {
        .schedule = nullptr,
        .conditionVar = &conditionVariable,
        .inited = &subScheduleInited,
        .threadName = ""
    };

    pthread_t thread;
    pthread_attr_t attr;
    size_t stackSize = CangjieRuntime::GetConcurrencyParam().thStackSize * MapleRuntime::KB;
    std::string threadName = "sub-schedule" + std::to_string(id++);
    args.threadName = threadName;

    CHECK_PTHREAD_CALL(pthread_attr_init, (&attr), "init pthread attr");
    CHECK_PTHREAD_CALL(pthread_attr_setdetachstate, (&attr, PTHREAD_CREATE_JOINABLE), "set pthread joinable");
    CHECK_PTHREAD_CALL(pthread_attr_setstacksize, (&attr, stackSize), "set pthread stacksize");
    CHECK_PTHREAD_CALL(pthread_create, (&thread, &attr, MRT_StartSubScheduler, &args), "create sub-scheduler thread");
#ifdef __WIN64
    CHECK_PTHREAD_CALL(pthread_setname_np, (thread, threadName.c_str()), "set sub-scheduler thread name");
#endif
    CHECK_PTHREAD_CALL(pthread_attr_destroy, (&attr), "destroy pthread attr");
    // Waiting for runtime initialize completely before continue.
    std::unique_lock<std::mutex> lck(mtx);
    conditionVariable.wait(lck, [&subScheduleInited]() { return subScheduleInited.load(); });
    return args.schedule;
}

#ifdef __APPLE__
MRT_EXPORT void CJ_MRT_CjRuntimeInit();
__asm__(".global _CJ_MRT_CjRuntimeInit\n\t.set _CJ_MRT_CjRuntimeInit, _MRT_CjRuntimeInit");
MRT_EXPORT void CJ_MRT_CjRuntimeInitWithConfigV1(const RuntimeConfigEntryV1* entries, size_t count);
__asm__(".global _CJ_MRT_CjRuntimeInitWithConfigV1\n\t.set _CJ_MRT_CjRuntimeInitWithConfigV1, "
    "_MRT_CjRuntimeInitWithConfigV1");
MRT_EXPORT void CJ_MRT_CjRuntimeStart(void* execute);
__asm__(".global _CJ_MRT_CjRuntimeStart\n\t.set _CJ_MRT_CjRuntimeStart, _MRT_CjRuntimeStart");
// Apple enters CJ_MCC_NewCJThread / CJ_MCC_NewCJThreadNoReturn through
// arch/*_{macos,ios}/CalleeSavedStub.S so callee-saved stack pointers stay
// visible across the saferegion exit inside ConstructMutator.
MRT_EXPORT void* CJ_MCC_NewCJThread(void* execute, void* future, void* scheduler);
MRT_EXPORT void* CJ_MCC_NewCJThreadNoReturn(void* executeClosure, void* closurePtr, void* scheduler, void* futureTi);
MRT_EXPORT void CJ_MRT_SetCommandLineArgs(int argc, const char* argv[]);
__asm__(".global _CJ_MRT_SetCommandLineArgs\n\t.set _CJ_MRT_SetCommandLineArgs, _MRT_SetCommandLineArgs");
MRT_EXPORT const char** CJ_MRT_GetCommandLineArgs();
__asm__(".global _CJ_MRT_GetCommandLineArgs\n\t.set _CJ_MRT_GetCommandLineArgs, _MRT_GetCommandLineArgs");
MRT_EXPORT const void* CJ_MRT_RuntimeNewSubScheduler();
__asm__(".global _CJ_MRT_RuntimeNewSubScheduler\n\t.set _CJ_MRT_RuntimeNewSubScheduler, _MRT_RuntimeNewSubScheduler");
MRT_EXPORT int8_t CJ_MRT_StopSubScheduler(void* schedule);
__asm__(".global _CJ_MRT_StopSubScheduler\n\t.set _CJ_MRT_StopSubScheduler, _MRT_StopSubScheduler");
#else
MRT_EXPORT void CJ_MRT_CjRuntimeInit() __attribute__((alias("MRT_CjRuntimeInit")));
MRT_EXPORT void CJ_MRT_CjRuntimeInitWithConfigV1(const RuntimeConfigEntryV1* entries, size_t count)
    __attribute__((alias("MRT_CjRuntimeInitWithConfigV1")));
MRT_EXPORT void CJ_MRT_CjRuntimeStart(void* execute)
    __attribute__((alias("MRT_CjRuntimeStart")));
#if defined(_WIN64) || defined(__linux__)
// Spawning can reach a safepoint (MutatorManager::ConstructMutator leaves its
// saferegion through ProcessSafepointIfRequested) while the managed caller keeps
// stack pointers in callee-saved registers. Those entries are therefore
// CalleeSavedRegistersStub C2R stubs (arch/*/CalleeSavedStub.S), like every
// other safepoint-capable CJ_MCC entry, so that the stack walk records the saved
// registers instead of crossing an unrecorded C++ frame. HotSpot routes such
// transitions through a frame anchor whose register save is known to the walker
// (javaFrameAnchor.hpp, frame_x86.cpp sender_for_entry_frame).
MRT_EXPORT void* CJ_MCC_NewCJThread(void* execute, void* future, void *scheduler);
MRT_EXPORT void* CJ_MCC_NewCJThreadNoReturn(void* executeClosure, void* closurePtr, void* scheduler, void* futureTi);
#else
MRT_EXPORT void* CJ_MCC_NewCJThread(void* execute, void* future, void *scheduler)
    __attribute__((alias("MCC_NewCJThread")));
MRT_EXPORT void* CJ_MCC_NewCJThreadNoReturn(void* executeClosure, void* closurePtr, void* scheduler, void* futureTi)
    __attribute__((alias("MCC_NewCJThreadNoReturn")));
#endif
MRT_EXPORT void CJ_MRT_SetCommandLineArgs(int argc, const char* argv[])
    __attribute__((alias("MRT_SetCommandLineArgs")));
MRT_EXPORT const char** CJ_MRT_GetCommandLineArgs() __attribute__((alias("MRT_GetCommandLineArgs")));
MRT_EXPORT const void* CJ_MRT_RuntimeNewSubScheduler() __attribute__((alias("MRT_RuntimeNewSubScheduler")));
MRT_EXPORT int8_t CJ_MRT_StopSubScheduler(void* schedule) __attribute__((alias("MRT_StopSubScheduler")));
#endif
#ifdef __cplusplus
};
#endif
} // namespace MapleRuntime
