// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include "CJThreadModel.h"

#include <pthread.h>
#include <thread>

#include "Base/Log.h"
#include "Base/LogFile.h"
#include "Cki.h"
#include "Exception/ExceptionCApi.h"
#include "LoaderManager.h"
#include "Mutator/MutatorManager.h"
#if defined(CANGJIE_TSAN_SUPPORT)
#include "Sanitizer/SanitizerInterface.h"
#endif
#include "schedule.h"
#include "Heap/z/zUncoloredRoot.inline.hpp"
#if defined(CJCJ_SELFHOST_SCHED)
#include <cerrno>
#include <cstdlib>
#include <climits>
#include <unistd.h>
#include "CangjieRuntime.h"
#include "RuntimeStartup.h"
#include "SignalManager.h"
#include "ThreadCreatorInfo.h"
#include "Mutator/Mutator.inline.h"
#include "Mutator/ThreadLocal.h"
#include "Mutator/ThreadSMR.h"
#endif

namespace MapleRuntime {
namespace {
thread_local uintptr_t* g_uncoloredVisitColor = nullptr;
}

extern "C" uintptr_t* MRT_BindUncoloredVisitColor(uintptr_t* slot)
{
    auto* previous = g_uncoloredVisitColor;
    g_uncoloredVisitColor = slot;
    return previous;
}

namespace {
// zBarrierSetNMethod.cpp:53-91: mutator entry slow path. Runs under the group
// lock via CJThreadVisitRoots; heals with process_weak (keep-alive) and fully
// disarms by publishing the store-good guard.
void MutatorEntryCaller(void* argPtr, void* handle)
{
    CJThreadRoot root(*static_cast<LWTData*>(argPtr), *g_uncoloredVisitColor);
    root.entry_barrier();
    if (handle != nullptr) {
        root.oops_do(*static_cast<RootVisitor*>(handle));
    }
}
} // namespace

bool CJThreadRoot::is_armed() const
{
    return color != ZPointerStoreGoodMask;
}

void CJThreadRoot::oops_do(const RootVisitor& visitor)
{
    visitor(RootSlotAt(&data.obj));
    visitor(RootSlotAt(&data.threadObject));
    visitor(RootSlotAt(&data.execute));
}

void CJThreadRoot::entry_barrier()
{
    // ZGC zBarrierSetNMethod.cpp:53-97: recheck under the carrier lock.
    if (is_armed()) {
        ZUncoloredRootProcessWeakOopClosure closure(color);
        OopClosure& processWeak = closure;
        oops_do([&](RootSlot& slot) {
            processWeak.do_oop(&HeapSlotAt<>(static_cast<void*>(&slot)));
        });
        __atomic_store_n(&color, ZPointerStoreGoodMask, __ATOMIC_RELEASE);
    }
}

void VisitCJThreadRoots(const std::function<void(CJThreadRoot&)>& visitor)
{
    auto copy = visitor;
    ScheduleAllCJThreadVisit([](void* data, void* handle) {
        CJThreadRoot root(*static_cast<LWTData*>(data), *g_uncoloredVisitColor);
        (*static_cast<std::function<void(CJThreadRoot&)>*>(handle))(root);
    }, &copy);
}

void CJThreadRootEntryBarrier()
{
    CJThreadRootEntryBarrier(CJThreadGetHandle());
}

void CJThreadRootEntryBarrier(void* thread)
{
    // zBarrierSetNMethod.cpp:39-43: fast guard check against the disarmed
    // (store good) value; the GC partial color is still armed.
    if (!CJThreadRootsAreArmed(thread, ZPointerStoreGoodMask)) {
        return;
    }
    CJThreadVisitRoots(thread, MutatorEntryCaller, nullptr);
}

void StoreCJThreadObject(void* object)
{
    CJThreadVisitRoots(CJThreadGetHandle(), [](void* arg, void* value) {
        auto* data = static_cast<LWTData*>(arg);
        auto& slot = RootSlotAt(&data->threadObject);
        if (*g_uncoloredVisitColor == ZPointerStoreGoodMask && raw(slot.LoadPlain()) == 0) {
            StorePlain(slot, from_object(from_native_ref(value)));
            return;
        }
        CJThreadRoot root(*data, *g_uncoloredVisitColor);
        root.entry_barrier();
        root.oops_do([&](RootSlot& field) {
            ZUncoloredRoot::keep_alive_object(safe(field.LoadPlain()));
            if (&field == &slot) { StorePlain(slot, from_object(from_native_ref(value))); }
        });
    }, object);
}

// External interface for adapting to concurrent tasks
extern "C" uintptr_t MRT_CreateMutator()
{
    Mutator* mutator = MutatorManager::Instance().CreateMutator();
    ThreadLocalData* threadData = reinterpret_cast<ThreadLocalData*>(MRT_GetThreadLocalData());
    MRT_PreRunManagedCode(mutator, 1, threadData); // one layer call chain
    return 0;
}

extern "C" uintptr_t MRT_TransitMutatorToExit()
{
    MutatorManager::Instance().TransitMutatorToExit();
    return 0;
}

extern "C" void MRT_DestroyMutator(void* mutator)
{
    MutatorManager::Instance().DestroyMutator(reinterpret_cast<Mutator*>(mutator));
}

extern "C" bool MRT_CheckMutatorStatus(void* mutator)
{
    Mutator *curMutator = reinterpret_cast<Mutator*>(mutator);
    auto lock = curMutator->LockLifecycle();
    if (curMutator->IsGCDetached()) { return false; }
    auto status = curMutator->GetUnwindContext().GetUnwindContextStatus();
    if (status == UnwindContextStatus::RISKY && curMutator->InSaferegion()) {
        curMutator->SetSuspensionFlag(Mutator::SuspensionType::SUSPENSION_FOR_EXIT);

        status = curMutator->GetUnwindContext().GetUnwindContextStatus();
        if (status != UnwindContextStatus::RISKY || !curMutator->InSaferegion()) {
            curMutator->ClearSuspensionFlag(Mutator::SuspensionType::SUSPENSION_FOR_EXIT);
            return false;
        }

        return true;
    }
    return false;
}

static void RegisterCJThreadHooks()
{
    (void)CJThreadSchdHookRegister(MRT_StopGCWork, SCHD_STOP);
    (void)CJThreadSchdHookRegister(MRT_CreateMutator, SCHD_CREATE_MUTATOR);
    (void)CJThreadSchdHookRegister(MRT_TransitMutatorToExit, SCHD_DESTROY_MUTATOR);
    (void)CJThreadSchdHookRegister(MRT_GetSafepointProtectedPage, SCHD_PREEMPT_REQ);
    (void)CJThreadDestructorHookRegister(MRT_DestroyMutator);
    (void)CJThreadGetMutatorStatusHookRegister(MRT_CheckMutatorStatus);
    LogRegister(MRT_DumpLog, ENABLE_LOG(LogType::CJTHREAD), LogFile::GetLogLevel());
}

static bool GetStackGuardFlagEnv()
{
    const char* env = std::getenv("MRT_STACK_CHECK");
    if (env != nullptr) {
        if (CString::ParseFlagFromEnv(env)) {
            return true;
        }
        LOG(RTLOG_ERROR, "unsupported MRT_STACK_CHECK. Should set variable to 1 or true or TRUE\n");
    }
    return false;
}

// ConcurrencyParam.processorNum set the processor number of scheduler, it is set as following ways:
// 1. User can set the environment variable 'cjProcessorNum' firstly.
// 2. If the variable 'cjProcessorNum' is invalid, set it by return value of hardware_concurrency().
// 3. If not, use a default value of 8 to set it finally.
void CJThreadModel::Init(const ConcurrencyParam param, ScheduleType scheduleType)
{
    ScheduleAttr attr;
    stackGuardCheck = GetStackGuardFlagEnv();
    ScheduleAttrInitWithParams(&attr, param, stackGuardCheck, scheduleType != SCHEDULE_UI_THREAD);

    ScheduleGetTlsHookRegister((GetTlsHookFunc)MRT_GetThreadLocalData);

    // should not use system page size to calculate reserved stack size,
    // because the page size could be different in different system.
#ifdef _WIN64
    constexpr uint32_t reservedStackSize = 24 * KB;
#else
    constexpr uint32_t reservedStackSize = 8 * KB;
#endif
    CJThreadStackReversedSet(reservedStackSize);
    scheduler = ScheduleNew(scheduleType, &attr);
    // ScheduleAttrInitWithParams accepts zero as the request for the
    // scheduler default. Keep the model's public count in sync with the
    // effective scheduler value so callers never observe an unusable zero.
    processorNum = param.processorNum == 0 ? ScheduleGetProcessorNum() : param.processorNum;
    if (processorNum == 0) {
        processorNum = 1;
    }
    Cki::CreateCKI();

#if defined(CANGJIE_TSAN_SUPPORT)
    Sanitizer::TsanInitialize();
#endif
    RegisterCJThreadHooks();
}

void CJThreadModel::VisitGCRoots(RootVisitor* visitorHandle)
{
    // ZGC zHeapIterator.cpp:364-371: heap inspection enters the barrier
    // before observing the carrier's roots. GC tasks use their own closures.
    VisitCJThreadRoots([&](CJThreadRoot& root) {
        root.entry_barrier();
        root.oops_do(*visitorHandle);
    });
}

// Get current mutator from tls
Mutator* ConcurrencyModel::GetMutator()
{
    if (!IsRuntimeThread()) {
        return reinterpret_cast<Mutator*>(CJThreadGetMutator());
    } else {
        return ThreadLocal::GetMutator();
    }
}

void ConcurrencyModel::SetMutator(Mutator* mutator) { CJThreadSetMutator(mutator); }

#if defined(CJCJ_SELFHOST_SCHED)
#if defined(CANGJIE_TSAN_SUPPORT)
#error "CJCJ_SELFHOST_SCHED has no TSan annotations; build with CJCJ_SELFHOST_SCHED=OFF"
#endif

extern "C" {
void cj_sched_set_hooks(const void* table);
uint64_t CJCJ_SchedLiveSetActive(uint64_t active);
int CJCJ_SchedAttrInitWithParams(void* usrAttr, uint64_t thStackBytes, uint64_t coStackBytes,
                                 uint32_t processorNum, bool stackProtect, bool stackGrow);
void* CJCJ_SchedGetMutatorOf(void* cjt);
uint64_t CJCJ_SchedSetMutatorOf(void* cjt, void* mutator);
void* CJCJ_SchedGetParkedMutator(void* cjt);
uint64_t CJCJ_SchedSetParkedMutator(void* cjt, void* mutator);
bool CJCJ_SchedIsDefaultSchedule(void* cjt);
uint64_t CJCJ_SchedGetCreatorFrame(void* outPtr);
uint64_t CJCJ_SchedCarrierWakeIfNotSearching(void* cjt);
void* CJCJ_SchedProcClaimNextForTail(void* donorCjt, void** outProc);
bool CJCJ_SchedAwaitingFirst(void* cjt);
uint64_t CJCJ_SchedProcRestoreNextAfterTail(void* proc, void* nextCjt);

int CJCJ_LibcSigactionCall(int sig, const struct sigaction* act, struct sigaction* oldact);
int CJCJ_LibcSigprocmaskCall(int how, const sigset_t* set, sigset_t* oldset);
bool CJCJ_SignalHandlePlatformBridge(int sig, siginfo_t* info, void* ctx);
void CJCJ_SignalPrintStackBridge(int sig, const siginfo_t* info, void* ctx);
bool MRT_EnterSaferegion(bool updateUnwindContext);
bool MRT_LeaveSaferegion();
} // extern "C"

void MutatorManager::CacheCarrierMutator(Mutator* mutator, bool republished)
{
    void* task = mutator->GetCjthreadPtr();
    CJCJ_SchedSetMutatorOf(task, nullptr);
    CJCJ_SchedSetParkedMutator(task, mutator);
    if (republished) {
        CJCJ_SchedCarrierWakeIfNotSearching(task);
    }
}

bool MutatorManager::PassAllocationTail(Mutator& donor)
{
    void* proc = nullptr;
    void* next = CJCJ_SchedProcClaimNextForTail(donor.GetCjthreadPtr(), &proc);
    if (next == nullptr) {
        return false;
    }
    auto* nextMut = static_cast<Mutator*>(CJCJ_SchedGetMutatorOf(next));
    if (nextMut != nullptr && CJCJ_SchedAwaitingFirst(next) &&
        nextMut->GetStackWatermark().processing_started() &&
        nextMut->tlab()->TLABSize() == 0) {
        donor.tlab()->PassTail(*nextMut->tlab());
    }
    CJCJ_SchedProcRestoreNextAfterTail(proc, next);
    return true;
}

void MutatorManager::ConstructMutator(void* carrier)
{
    CHECK_DETAIL(carrier != nullptr && CJCJ_SchedGetMutatorOf(carrier) == nullptr,
                 "logical mutator construction requires an empty carrier");
    auto* mutator = static_cast<Mutator*>(CJCJ_SchedGetParkedMutator(carrier));
    const bool reuse = mutator != nullptr;
    if (!reuse) {
        mutator = Mutator::NewMutator();
        mutator->SetCjthreadPtr(carrier);
        mutator->reusableCarrier = CJCJ_SchedIsDefaultSchedule(carrier);
    }
    auto& manager = MutatorManager::Instance();
    auto* tls = ThreadLocal::GetThreadLocalData();
    tls = manager.AcquireReader(tls, tls->mutator);
    if (reuse) {
        auto lock = mutator->LockLifecycle();
        mutator->ReattachToGC();
        CJCJ_SchedSetParkedMutator(carrier, nullptr);
    } else {
        mutator->AttachToGC();
        ThreadsSMRSupport::add_thread(mutator, mutator->listActivity);
    }
    CJCJ_SchedSetMutatorOf(carrier, mutator);
    manager.ReleaseReader(tls);
}

CreatorFrameInfo CJThreadGetCreatorFrame()
{
    CreatorFrameInfo info{};
    CJCJ_SchedGetCreatorFrame(&info);
    return info;
}

extern "C" int ScheduleAttrInitWithParams(struct ScheduleAttr* usrAttr, const ConcurrencyParam param,
                                          bool stackProtect, bool stackGrow)
{
    return CJCJ_SchedAttrInitWithParams(usrAttr, param.thStackSize, param.coStackSize,
                                        static_cast<uint32_t>(param.processorNum), stackProtect, stackGrow);
}

namespace {
using SchedHookFn = uint64_t (*)(uint64_t, uint64_t, uint64_t, uint64_t);

uint64_t SchedHookGetTls(uint64_t, uint64_t, uint64_t, uint64_t)
{
    return MRT_GetThreadLocalData();
}
uint64_t SchedHookSetCJProcFlag(uint64_t flag, uint64_t, uint64_t, uint64_t)
{
    ThreadLocal::SetCJProcessorFlag(flag != 0);
    return 0;
}
uint64_t SchedHookRegisterMarkFlush(uint64_t, uint64_t, uint64_t, uint64_t)
{
    auto* tlData = ThreadLocal::GetThreadLocalData();
    if (UNLIKELY(!tlData->markFlushRegistered || !tlData->cleanerRegistered)) {
        RegisterCurrentMarkFlushThread();
    }
    return 0;
}
uint64_t SchedHookConstructMutator(uint64_t cjt, uint64_t, uint64_t, uint64_t)
{
    MutatorManager::ConstructMutator(reinterpret_cast<void*>(cjt));
    return 0;
}
uint64_t SchedHookSetMutatorDispatch(uint64_t tls, uint64_t mut, uint64_t, uint64_t)
{
    reinterpret_cast<ThreadLocalData*>(tls)->SetMutatorForDispatch(reinterpret_cast<Mutator*>(mut));
    return 0;
}
uint64_t SchedHookSetMutator(uint64_t tls, uint64_t mut, uint64_t, uint64_t)
{
    reinterpret_cast<ThreadLocalData*>(tls)->SetMutator(reinterpret_cast<Mutator*>(mut));
    return 0;
}
uint64_t SchedHookPreparedToPark(uint64_t mut, uint64_t pc, uint64_t fp, uint64_t)
{
    reinterpret_cast<Mutator*>(mut)->PreparedToPark(reinterpret_cast<void*>(pc), reinterpret_cast<void*>(fp));
    return 0;
}
uint64_t SchedHookPreparedToRun(uint64_t mut, uint64_t tls, uint64_t, uint64_t)
{
    reinterpret_cast<Mutator*>(mut)->PreparedToRun(reinterpret_cast<ThreadLocalData*>(tls));
    return 0;
}
uint64_t SchedHookBindUncoloredColor(uint64_t slot, uint64_t, uint64_t, uint64_t)
{
    return reinterpret_cast<uint64_t>(MRT_BindUncoloredVisitColor(reinterpret_cast<uintptr_t*>(slot)));
}
uint64_t SchedHookNotifyReady(uint64_t sch, uint64_t, uint64_t, uint64_t)
{
    NotifyRuntimeSchedulerReady(reinterpret_cast<ScheduleHandle>(sch));
    return 0;
}
uint64_t SchedHookCreateSubSched(uint64_t type, uint64_t, uint64_t, uint64_t)
{
    auto* rt = reinterpret_cast<CangjieRuntime*>(&Runtime::Current());
    return reinterpret_cast<uint64_t>(rt->CreateSubSchedulerAndInit(static_cast<ScheduleType>(type)));
}
uint64_t SchedHookInstallAltStack(uint64_t, uint64_t, uint64_t, uint64_t)
{
    SignalManager::InstallThreadAltStack();
    return 0;
}
uint64_t SchedHookPthreadCreate(uint64_t outTidPtr, uint64_t stackSize, uint64_t startRoutine, uint64_t arg)
{
    pthread_t tid{};
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_JOINABLE);
    if (stackSize > 0) {
        size_t sz = static_cast<size_t>(stackSize);
        if (sz < static_cast<size_t>(PTHREAD_STACK_MIN)) {
            sz = static_cast<size_t>(PTHREAD_STACK_MIN);
        }
        pthread_attr_setstacksize(&attr, sz);
    }
    int rc = pthread_create(&tid, &attr, reinterpret_cast<void* (*)(void*)>(startRoutine),
                            reinterpret_cast<void*>(arg));
    pthread_attr_destroy(&attr);
    if (rc == 0 && outTidPtr != 0) {
        *reinterpret_cast<pthread_t*>(outTidPtr) = tid;
    }
    return static_cast<uint64_t>(rc);
}
uint64_t SchedHookPthreadJoin(uint64_t tid, uint64_t, uint64_t, uint64_t)
{
    return static_cast<uint64_t>(pthread_join(static_cast<pthread_t>(tid), nullptr));
}
uint64_t SchedHookPthreadSelf(uint64_t, uint64_t, uint64_t, uint64_t)
{
    return static_cast<uint64_t>(pthread_self());
}
uint64_t SchedHookGetNprocs(uint64_t, uint64_t, uint64_t, uint64_t)
{
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    return n > 0 ? static_cast<uint64_t>(n) : 1ULL;
}
uint64_t SchedHookSigHandlePlatform(uint64_t sig, uint64_t info, uint64_t uctx, uint64_t)
{
    return CJCJ_SignalHandlePlatformBridge(static_cast<int>(sig),
                                           reinterpret_cast<siginfo_t*>(info),
                                           reinterpret_cast<void*>(uctx)) ? 1ULL : 0ULL;
}
uint64_t SchedHookSigPrintStack(uint64_t sig, uint64_t info, uint64_t uctx, uint64_t)
{
    CJCJ_SignalPrintStackBridge(static_cast<int>(sig),
                                reinterpret_cast<const siginfo_t*>(info),
                                reinterpret_cast<void*>(uctx));
    return 0;
}
uint64_t SchedHookSigLibcAction(uint64_t sig, uint64_t act, uint64_t oldact, uint64_t)
{
    return static_cast<uint64_t>(static_cast<int64_t>(
        CJCJ_LibcSigactionCall(static_cast<int>(sig),
                               reinterpret_cast<const struct sigaction*>(act),
                               reinterpret_cast<struct sigaction*>(oldact))));
}
uint64_t SchedHookSigLibcProcmask(uint64_t how, uint64_t set, uint64_t oldset, uint64_t)
{
    return static_cast<uint64_t>(static_cast<int64_t>(
        CJCJ_LibcSigprocmaskCall(static_cast<int>(how),
                                 reinterpret_cast<const sigset_t*>(set),
                                 reinterpret_cast<sigset_t*>(oldset))));
}
uint64_t SchedHookSigEnterSafe(uint64_t, uint64_t, uint64_t, uint64_t)
{
    return MRT_EnterSaferegion(false) ? 1ULL : 0ULL;
}
uint64_t SchedHookSigLeaveSafe(uint64_t entered, uint64_t, uint64_t, uint64_t)
{
    if (entered != 0) {
        (void)MRT_LeaveSaferegion();
    }
    return 0;
}
uint64_t SchedHookRunCJTask(uint64_t fn, uint64_t arg, uint64_t, uint64_t)
{
    return reinterpret_cast<uint64_t>(RunCJTask(reinterpret_cast<CJTaskFunc>(fn), reinterpret_cast<void*>(arg)));
}
uint64_t SchedHookGetTaskRet(uint64_t handle, uint64_t outRet, uint64_t, uint64_t)
{
    void* res = nullptr;
    int rc = GetTaskRet(reinterpret_cast<CJThreadHandle>(handle), &res);
    if (outRet != 0) {
        *reinterpret_cast<void**>(outRet) = res;
    }
    ReleaseHandle(reinterpret_cast<CJThreadHandle>(handle));
    return static_cast<uint64_t>(static_cast<int64_t>(rc));
}
uint64_t SchedHookReadErrno(uint64_t, uint64_t, uint64_t, uint64_t)
{
    return static_cast<uint64_t>(static_cast<int64_t>(errno));
}
uint64_t SchedHookWriteErrno(uint64_t val, uint64_t, uint64_t, uint64_t)
{
    errno = static_cast<int>(val);
    return 0;
}
uint64_t SchedHookAbort(uint64_t, uint64_t, uint64_t, uint64_t)
{
    std::abort();
}
uint64_t SchedHookPthreadMutexInit(uint64_t mtxPtr, uint64_t recursive, uint64_t, uint64_t)
{
    auto* mtx = reinterpret_cast<pthread_mutex_t*>(mtxPtr);
    if (recursive != 0) {
        pthread_mutexattr_t attr;
        int rc = pthread_mutexattr_init(&attr);
        if (rc != 0) { return static_cast<uint64_t>(rc); }
        rc = pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
        if (rc == 0) { rc = pthread_mutex_init(mtx, &attr); }
        pthread_mutexattr_destroy(&attr);
        return static_cast<uint64_t>(rc);
    }
    return static_cast<uint64_t>(pthread_mutex_init(mtx, nullptr));
}
uint64_t SchedHookPthreadMutexDestroy(uint64_t mtxPtr, uint64_t, uint64_t, uint64_t)
{
    return static_cast<uint64_t>(pthread_mutex_destroy(reinterpret_cast<pthread_mutex_t*>(mtxPtr)));
}
uint64_t SchedHookSyscallLibc(uint64_t, uint64_t, uint64_t, uint64_t)
{
    return 0;
}

// Same exact order as SCHED_HOOK_* constants in rt_sched/sched_live.cj (0..29).
static const SchedHookFn g_schedHooks[30] = {
    SchedHookGetTls,              // 0: SCHED_HOOK_GET_TLS
    SchedHookSetCJProcFlag,       // 1: SCHED_HOOK_SET_CJ_PROC_FLAG
    SchedHookRegisterMarkFlush,   // 2: SCHED_HOOK_REGISTER_MARK_FLUSH
    SchedHookConstructMutator,    // 3: SCHED_HOOK_CONSTRUCT_MUTATOR
    SchedHookSetMutatorDispatch,  // 4: SCHED_HOOK_SET_MUTATOR_DISPATCH
    SchedHookSetMutator,          // 5: SCHED_HOOK_SET_MUTATOR
    SchedHookPreparedToPark,      // 6: SCHED_HOOK_PREPARED_TO_PARK
    SchedHookPreparedToRun,       // 7: SCHED_HOOK_PREPARED_TO_RUN
    SchedHookBindUncoloredColor,  // 8: SCHED_HOOK_BIND_UNCOLORED_COLOR
    SchedHookNotifyReady,         // 9: SCHED_HOOK_NOTIFY_READY
    SchedHookCreateSubSched,      // 10: SCHED_HOOK_CREATE_SUB_SCHED
    SchedHookInstallAltStack,     // 11: SCHED_HOOK_INSTALL_ALT_STACK
    SchedHookPthreadCreate,       // 12: SCHED_HOOK_PTHREAD_CREATE
    SchedHookPthreadJoin,         // 13: SCHED_HOOK_PTHREAD_JOIN
    SchedHookPthreadSelf,         // 14: SCHED_HOOK_PTHREAD_SELF
    SchedHookGetNprocs,           // 15: SCHED_HOOK_GET_NPROCS
    SchedHookSigHandlePlatform,   // 16: SCHED_HOOK_SIG_HANDLE_PLATFORM
    SchedHookSigPrintStack,       // 17: SCHED_HOOK_SIG_PRINT_STACK
    SchedHookSigLibcAction,       // 18: SCHED_HOOK_SIG_LIBC_ACTION
    SchedHookSigLibcProcmask,     // 19: SCHED_HOOK_SIG_LIBC_PROCMASK
    SchedHookSigEnterSafe,        // 20: SCHED_HOOK_SIG_ENTER_SAFE
    SchedHookSigLeaveSafe,        // 21: SCHED_HOOK_SIG_LEAVE_SAFE
    SchedHookRunCJTask,           // 22: SCHED_HOOK_RUN_CJ_TASK
    SchedHookGetTaskRet,          // 23: SCHED_HOOK_GET_TASK_RET
    SchedHookReadErrno,           // 24: SCHED_HOOK_READ_ERRNO
    SchedHookWriteErrno,          // 25: SCHED_HOOK_WRITE_ERRNO
    SchedHookAbort,               // 26: SCHED_HOOK_ABORT
    SchedHookPthreadMutexInit,    // 27: SCHED_HOOK_PTHREAD_MUTEX_INIT
    SchedHookPthreadMutexDestroy, // 28: SCHED_HOOK_PTHREAD_MUTEX_DESTROY
    SchedHookSyscallLibc,         // 29: SCHED_HOOK_SYSCALL_LIBC
};

__attribute__((constructor(101))) static void InstallPureCangjieSchedHooks()
{
    cj_sched_set_hooks(g_schedHooks);
    CJCJ_SchedLiveSetActive(1);
}
} // namespace
#endif // CJCJ_SELFHOST_SCHED

} // namespace MapleRuntime
