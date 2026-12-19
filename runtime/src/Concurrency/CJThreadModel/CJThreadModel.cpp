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
} // namespace MapleRuntime
