// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include "Heap/z/zAccess.hpp"
// GC side of the sync primitives when cjcj-runtime rt_sync and rt_sched provide
// everything else (CJCJ_SELFHOST_SCHED). rt_sync/sync_store.cj owns the wait
// nodes, their pool and their retirement; Sync.cpp is not compiled. What stays
// here touches managed references: weak slots, native frame roots, the mutex
// field of a monitor, and the cjthread object root.
#include "Sync.h"

#include <atomic>
#include <optional>
#include <type_traits>

#include "Base/ImmortalWrapper.h"
#include "Common/SuspendibleThreadSet.h"
#include "Common/WeakHandle.inline.h"
#include "Concurrency/ConcurrencyModel.h"
#include "Heap/z/zAddress.inline.hpp"
#include "Heap/z/zBarrier.hpp"
#include "Heap/z/zRootsIterator.hpp"
#include "Mutator/Mutator.h"
#include "Mutator/ThreadLocal.h"
#include "schedule.h"

#if defined(CANGJIE_TSAN_SUPPORT)
#error "rt_sync has no TSan annotations; build with CJCJ_SELFHOST_RUNTIME=OFF"
#endif

namespace MapleRuntime {
// Object fields that the compiler and rt_sync/sync_live.cj address directly.
static_assert(offsetof(CJMutex, ownerThreadId) == 8, "LM_OWNER");
static_assert(offsetof(CJMutex, ownCount) == 16, "LM_COUNT");
static_assert(offsetof(CJMutex, state) == 24, "LM_STATE");
static_assert(offsetof(CJMutex, isSemaInit) == 32, "LM_SEMA_INIT");
static_assert(offsetof(CJMutex, waitNative) == 40, "LM_WAIT_NATIVE");
static_assert(offsetof(CJFuture, completeFlag) == 40, "LF_COMPLETE");
static_assert(offsetof(CJFuture, isWaitQueueInit) == 44, "LF_QUEUE_STATE");
static_assert(offsetof(CJFuture, waitNative) == 48, "LF_WAIT_NATIVE");
static_assert(offsetof(CJMonitor, mutexPtr) == 8, "LN_MUTEX");
static_assert(offsetof(CJMonitor, useDedicatedQueue) == 16, "LN_DEDICATED");
static_assert(offsetof(CJMonitor, waitNative) == 24, "LN_WAIT_NATIVE");
static_assert(offsetof(CJWaitQueue, isWaitQueueInit) == 8, "LQ_INIT");
static_assert(offsetof(CJWaitQueue, waitNative) == 16, "LQ_WAIT_NATIVE");
static_assert(offsetof(CJMultiConditionMonitor, mutexPtr) == 8, "LN_MUTEX");
// sync_store.cj reserves 88 bytes at the start of a node for either one.
static_assert(sizeof(Waitqueue) <= 88 && alignof(Waitqueue) <= 8, "NODE_SLOT");
static_assert(sizeof(Sema) <= 88 && alignof(Sema) <= 8, "NODE_SLOT");
static_assert(sizeof(WeakHandle) == sizeof(NativeSlot*) && std::is_trivially_copyable<WeakHandle>::value,
              "a node stores the slot of a WeakHandle");

static ImmortalWrapper<OopStorage> g_syncWeakStorage;

extern "C" uint64_t CJCJ_SyncRetireDead();
void SyncRetireDead() { (void)CJCJ_SyncRetireDead(); }

OopStorage& SyncWeakOopStorage()
{
    // oopStorage.hpp:179: register the owner before GC creates its ParState.
    static const bool registered = [] {
        g_syncWeakStorage->register_num_dead_callback([](size_t numDead) {
            if (numDead != 0) {
                SyncRetireDead();
            }
        });
        return true;
    }();
    (void)registered;
    return *g_syncWeakStorage;
}

#if defined(MRT_TESTABLE_INTERNALS)
static std::atomic<void (*)()> g_syncRetirePeekObserver{ nullptr };
void SyncSetRetirePeekObserverForTest(void (*observer)())
{
    g_syncRetirePeekObserver.store(observer, std::memory_order_release);
}
#endif

static uint64_t HookValue(const void* ptr) { return reinterpret_cast<uint64_t>(ptr); }
static BaseObject* HookObject(uint64_t ptr) { return from_native_ref(reinterpret_cast<void*>(ptr)); }
static WeakHandle HookHandle(uint64_t slot)
{
    WeakHandle handle;
    __builtin_memcpy(&handle, &slot, sizeof(handle));
    return handle;
}

static uint64_t HookWeakNew(uint64_t owner, uint64_t, uint64_t)
{
    return HookValue(WeakHandle(&SyncWeakOopStorage(), HookObject(owner)).ptr_raw());
}
static uint64_t HookWeakStore(uint64_t slot, uint64_t owner, uint64_t)
{
    HookHandle(slot).replace(owner == 0 ? nullptr : HookObject(owner));
    return 0;
}
static uint64_t HookWeakLoad(uint64_t slot, uint64_t, uint64_t) { return HookValue(HookHandle(slot).resolve()); }
static uint64_t HookWeakFree(uint64_t slot, uint64_t, uint64_t)
{
    HookHandle(slot).release(&*g_syncWeakStorage);
    return 0;
}
// peek() runs the phantom no-keep-alive barrier. While resurrection is blocked
// it may mark a young referent and heal the slot with the mark-good colour, so
// it must run where no GC pause can split the check from the colour.
static uint64_t HookWeakIsDead(uint64_t slot, uint64_t, uint64_t)
{
#if defined(MRT_TESTABLE_INTERNALS)
    if (auto observer = g_syncRetirePeekObserver.load(std::memory_order_acquire)) {
        observer();
    }
#endif
    return slot == 0 || HookHandle(slot).peek() == nullptr;
}
// A mutator outside a safe region already blocks pauses. Any other thread joins
// the suspendible set, and publishes its mark stacks before leaving it so that
// young mark end cannot miss a keep-alive push (zMark.cpp:830-835). The retire
// lock of sync_store.cj admits one pass at a time, so one joiner is enough.
static std::optional<SuspendibleThreadSetJoiner> g_syncRetireSts;
static uint64_t HookStsEnter(uint64_t, uint64_t, uint64_t)
{
    Mutator* mutator = ThreadLocal::GetMutator();
    if (mutator != nullptr && !mutator->InSaferegion()) {
        return 0;
    }
    g_syncRetireSts.emplace(true);
    return 1;
}
static uint64_t HookStsLeave(uint64_t joined, uint64_t, uint64_t)
{
    if (joined != 0) {
        ThreadLocal::FlushCurrentThreadMarkStacks();
        g_syncRetireSts.reset();
    }
    return 0;
}

static uint64_t HookFramePush(uint64_t obj, uint64_t, uint64_t)
{
    return HookValue(Mutator::GetMutator()->AddNativeFrameRoot(HookObject(obj)));
}
static uint64_t HookFrameLoad(uint64_t root, uint64_t, uint64_t)
{
    BaseObject* obj = to_object(safe(reinterpret_cast<ObjectRef*>(root)->LoadPlain()));
    return HookValue(obj);
}
static uint64_t HookFramePop(uint64_t root, uint64_t, uint64_t)
{
    Mutator::GetMutator()->PopNativeFrameRoot(reinterpret_cast<ObjectRef*>(root));
    return 0;
}

static uint64_t HookLoadRef(uint64_t slot, uint64_t, uint64_t)
{
    using Field = decltype(CJMonitor::mutexPtr);
    BaseObject* obj = HeapAccess<>::oop_load(reinterpret_cast<Field*>(slot));
    return HookValue(obj);
}

static uint64_t HookReport(uint64_t what, uint64_t, uint64_t)
{
    CHECK_DETAIL(what != 2, "Failed to initialize monitor wait queue");
    CHECK_DETAIL(what != 3, "Failed to initialize mutex wait semaphore");
    LOG(RTLOG_ERROR, what == 0 ? "Sync error: inconsistent mutex state!\n" : "FutureWait queue initialization failed");
    return 0;
}

extern "C" {
using SyncHook = uint64_t (*)(uint64_t, uint64_t, uint64_t);
using SyncPairHook = uint64_t (*)(uint64_t, uint64_t);
void cj_sync_set_hooks(const void* table);
bool MRT_EnterSaferegion(bool updateUnwindContext);
bool MRT_LeaveSaferegion();
bool CJCJ_SyncSetSaferegionHooks(SyncPairHook enter, SyncPairHook leave, uint64_t ctx);
bool CJCJ_SyncSetRefResolveHook(SyncPairHook resolve, uint64_t ctx);
}

// Same order as the HOOK_* constants in sync_live.cj (0-22) and sync_store.cj
// (23-32). Slots that rt_sched and sync_store.cj serve themselves stay null.
static constexpr SyncHook g_syncHooks[] = {
    nullptr,       nullptr,      nullptr,      nullptr,       nullptr,       nullptr,        nullptr,
    nullptr,       nullptr,      nullptr,      nullptr,       nullptr,       nullptr,        nullptr,
    nullptr,       nullptr,      HookLoadRef,  nullptr,       nullptr,       nullptr,        nullptr,
    nullptr,       HookReport,   HookWeakNew,  HookWeakStore, HookWeakLoad,  HookWeakFree,   HookWeakIsDead,
    HookStsEnter,  HookStsLeave, HookFramePush, HookFrameLoad, HookFramePop,
};
static_assert(sizeof(g_syncHooks) / sizeof(g_syncHooks[0]) == 33, "keep in step with sync_store.cj");
static_assert(g_syncHooks[16] == HookLoadRef && g_syncHooks[22] == HookReport && g_syncHooks[23] == HookWeakNew &&
              g_syncHooks[32] == HookFramePop, "keep in step with sync_live.cj and sync_store.cj");

// Hooks for the OS-thread futex primitives in sync_primitives.cj.
static uint64_t HookEnterSaferegion(uint64_t, uint64_t) { return MRT_EnterSaferegion(true) ? 1 : 0; }
static uint64_t HookLeaveSaferegion(uint64_t entered, uint64_t)
{
    return entered != 0 && MRT_LeaveSaferegion() ? 1 : 0;
}
static uint64_t HookResolveRefField(uint64_t slot, uint64_t) { return HookLoadRef(slot, 0, 0); }

// Runs while the library loads, before any managed thread exists.
__attribute__((constructor)) static void InstallSyncHooks()
{
    cj_sync_set_hooks(g_syncHooks);
    CHECK(CJCJ_SyncSetSaferegionHooks(HookEnterSaferegion, HookLeaveSaferegion, 0));
    CHECK(CJCJ_SyncSetRefResolveHook(HookResolveRefField, 0));
}

extern "C" {
bool MCC_IsThreadObjectInited()
{
    return MRT_GetCurrentCJThreadObject() != nullptr;
}

void* MRT_GetCurrentCJThreadObject()
{
    void* argStart = CJThreadGetArg();
    if (argStart == nullptr) {
        return nullptr;
    }
    RootSlot& root = RootSlotAt(&reinterpret_cast<LWTData*>(argStart)->threadObject);
    // zBarrierSetNMethod.cpp:45-91: heal the root group from its saved
    // guard before a mutator consumes any member. The visitor shares the
    // guard predicate and group lock with StoreCJThreadObject.
    CJThreadRootEntryBarrier();
    auto res = to_object(safe(root.LoadPlain()));
    return res;
}

void MCC_SetCurrentCJThreadObject(void* ptr)
{
    LWTData* data = reinterpret_cast<LWTData*>(CJThreadGetArg());
    if (data == nullptr) {
        LOG(RTLOG_FATAL, "CJThread or arg of CJThread is nullptr.");
    }
    StoreCJThreadObject(ptr);
}

#include "CommonAlias.h"
}
} // namespace MapleRuntime
