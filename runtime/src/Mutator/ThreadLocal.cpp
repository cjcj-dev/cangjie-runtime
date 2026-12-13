// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include "ThreadLocal.h"

#include "Common/Runtime.h"
#include "Common/ThreadCache.h"
#include "schedule.h"
#include "Base/Globals.h"
#include "Base/Macros.h"
#include "Mutator/Mutator.h"
#include "Mutator/MutatorManager.h"
#include "Mutator/Handshake.h"
#include "Heap/z/zMark.hpp"
#include "Base/SingleWriterSynchronizer.h"
#include "Common/SuspendibleThreadSet.h"
#include <mutex>
#include <new>

#if defined(__linux__) && defined(__GLIBC__)
extern "C" int __cxa_thread_atexit_impl(void (*)(void*), void*, void*);
extern "C" void* __dso_handle;
#endif

namespace MapleRuntime {
RwLock ThreadLocal::tlEnableLock;
__attribute__((used))
MRT_EXPORT thread_local uint64_t threadLocalData[sizeof(ThreadLocalData) / sizeof(uint64_t)] MRT_TLS_INITIAL_EXEC = {
#if UINTPTR_MAX == UINT64_MAX
    0, 0, 0, 0, 0, 0, ThreadLocalData::DisarmedPollWord
#else
    0, 0, 0, ThreadLocalData::DisarmedPollWord
#endif
};
#if defined(__linux__) && defined(__GLIBC__)
namespace {
using CleanerRegistrar = int (*)(void (*)(void*), void*, void*);
// POD TLS has no implicit destructor registration in the wrong libc. This
// state belongs to a physical carrier, not to a migrating Cangjie task.
struct CleanerStorage {
    alignas(CleanThreadLocalData) unsigned char bytes[sizeof(CleanThreadLocalData)];
    CleanerRegistrar registrar;
    bool initialized;
};
thread_local CleanerStorage cleanerStorage{};

void DestroyCleaner(void* object)
{
    // Keep the original complete destructor, including foreign scheduler exit,
    // barrier publication, list grace period and member destruction.
    static_cast<CleanThreadLocalData*>(object)->~CleanThreadLocalData();
}

CleanThreadLocalData& GetCleaner()
{
    if (!cleanerStorage.initialized) {
        auto* object = new (cleanerStorage.bytes) CleanThreadLocalData();
        if (cleanerStorage.registrar == nullptr) {
            cleanerStorage.registrar = __cxa_thread_atexit_impl;
        }
        // The original DSO owns DestroyCleaner and the complete destructor.
        // The selected libc owns only this carrier's destructor registry.
        const int status = cleanerStorage.registrar(DestroyCleaner, object, &__dso_handle);
        CHECK_DETAIL(status == 0, "failed to register carrier cleaner destructor");
        cleanerStorage.initialized = true;
    }
    return *reinterpret_cast<CleanThreadLocalData*>(cleanerStorage.bytes);
}
} // namespace

extern "C" MRT_EXPORT int CJ_MRT_SetForeignThreadCleanerRegistrarV1(CleanerRegistrar registrar)
{
    if (registrar == nullptr) { return 1; }
    if (cleanerStorage.registrar != nullptr && cleanerStorage.registrar != registrar) { return 2; }
    cleanerStorage.registrar = registrar;
    return 0;
}
#else
thread_local CleanThreadLocalData cleaner;
static CleanThreadLocalData& GetCleaner() { return cleaner; }
#endif

ThreadGCData& ThreadLocal::GetNativeGCData()
{
    return GetCleaner().nativeData;
}

void ThreadLocalData::SetMutatorForDispatch(Mutator* newMutator)
{
    if (UNLIKELY(!cleanerRegistered)) { ThreadLocal::InitializeCleanerSlow(); }
    mutator = newMutator;
    // One publication point for all scheduler binding paths. The logical
    // thread owns its TLAB; generated allocation code borrows this ABI slot.
    buffer = newMutator != nullptr ? newMutator->tlab() : nullptr;
    if (newMutator != nullptr) {
        // Binding an already constructed logical thread is not attachment.
        // Its masks, watermark and buffered stores survive carrier migration.
        gcData = &newMutator->GetGCData();
    } else {
        gcData = nativeGCData;
    }
#ifdef INTERPRETER_ENABLED
    interpreterCJThreadData = newMutator != nullptr ? newMutator->interpreterCJThreadData : nullptr;
#endif
}

void ThreadLocalData::SetMutator(Mutator* newMutator)
{
    SetMutatorForDispatch(newMutator);
    if (newMutator != nullptr && (GetPollWord() != DisarmedPollWord || GlobalPoll() ||
        newMutator->HasAnySuspensionRequest() || newMutator->GetHandshakeState().has_operation() ||
        !newMutator->GetStackWatermark().IsDone(StackWatermark::epoch_id()))) {
        ArmThreadPoll(this);
    }
}

#if defined(__linux__) && defined(__GLIBC__) && defined(__x86_64__) && defined(__LP64__) && \
    !defined(MRT_STARTUP_LOADED_TLS)
// Clang 14 emits the general-dynamic sequence on x86-64. A TLS descriptor
// lets glibc use a static offset when available and still resolve late-loaded
// copies through the DTV when its optional static TLS surplus is exhausted.
__attribute__((naked)) ThreadLocalData* ThreadLocal::GetThreadLocalData()
{
    __asm__ volatile(
        "subq $8, %rsp\n\t"
        ".cfi_adjust_cfa_offset 8\n\t"
        "leaq _ZN12MapleRuntime15threadLocalDataE@TLSDESC(%rip), %rax\n\t"
        "call *_ZN12MapleRuntime15threadLocalDataE@TLSCALL(%rax)\n\t"
        "addq %fs:0, %rax\n\t"
        "addq $8, %rsp\n\t"
        ".cfi_adjust_cfa_offset -8\n\t"
        "retq");
}
#else
ThreadLocalData* ThreadLocal::GetThreadLocalData()
{
    return reinterpret_cast<ThreadLocalData*>(threadLocalData);
}
#endif

ThreadGCData& ThreadLocal::GetGCData()
{
    ThreadLocalData* tls = GetThreadLocalData();
    CHECK_DETAIL(tls->gcData != nullptr, "GC producer must have an attached logical owner");
    return *tls->gcData;
}

MarkThreadLocalStacks& ThreadLocal::GetMarkStacks(ZMark& domain)
{
    const size_t index = domain.Generation() == MarkingStacks::MarkingGeneration::YOUNG ? 0 : 1;
    return GetGCData().markStacks[index];
}

bool ThreadLocal::FlushMarkStacks(ThreadLocalData* tls, ZMark& domain)
{
    if (tls == nullptr || tls->gcData == nullptr) {
        return false;
    }
    return tls->gcData->FlushMarkStacks(domain);
}

void ThreadLocal::FlushCurrentThreadMarkStacks()
{
    ThreadLocalData* tls = GetThreadLocalData();
    auto empty = [](const ThreadGCData* data) {
        return data == nullptr || (data->markStacks[0].IsEmpty() && data->markStacks[1].IsEmpty() &&
                                    data->storeBarrierBuffer->IsEmpty());
    };
    // Native workers can exist before the heap collector is bound and after
    // it is detached. An idle owner has no publication to perform. Pending
    // stacks, buffered stores, or an allocation-context producer still take
    // the collector path; never use collector absence to discard work.
    if (tls->mutator == nullptr && empty(tls->gcData) && empty(tls->nativeGCData)) {
        return;
    }
    Heap& heap = Heap::GetHeap();
    (void)heap.FlushThreadMarkProducers(tls);
    if (tls->nativeGCData != nullptr && tls->nativeGCData != tls->gcData) {
        (void)heap.FlushGCDataMarkProducers(*tls->nativeGCData);
    }
}

void ThreadLocal::InitializeCleanerSlow()
{
    auto& cleaner = GetCleaner();
    ThreadLocalData* tls = GetThreadLocalData();
    cleaner.AddToList(tls);
    tls->nativeGCData = &cleaner.nativeData;
    if (tls->mutator == nullptr) {
        tls->gcData = tls->nativeGCData;
    }
}

// HotSpot runtime/nonJavaThread.cpp:44-105. List mutation and grace-period
// serialization have distinct locks; Iterator never takes the mutation lock.
struct CleanThreadLocalData::List {
    std::atomic<CleanThreadLocalData*> head{nullptr};
    SingleWriterSynchronizer protect;
    std::mutex mutex;
    std::mutex syncMutex;
};

CleanThreadLocalData::List& CleanThreadLocalData::TheList()
{
    static List list;
    return list;
}

CleanThreadLocalData::Iterator::Iterator()
    : entered(TheList().protect.Enter()), current(TheList().head.load(std::memory_order_acquire)) {}

CleanThreadLocalData::Iterator::~Iterator()
{
    TheList().protect.Exit(entered);
}

void CleanThreadLocalData::Iterator::Step()
{
    DCHECK(current != nullptr);
    current = current->next.load(std::memory_order_acquire);
}

void CleanThreadLocalData::AddToList(ThreadLocalData* tls)
{
    // Only the carrier registers and removes its own cleaner.
    if (registered) { return; }
    auto& list = TheList();
    std::lock_guard<std::mutex> lock(list.mutex);
    ZBarrierSet* barrier_set = ZBarrierSet::barrier_set();
    if (barrier_set == nullptr) { return; }
    barrier_set->on_thread_attach(nativeData, nullptr, tls);
    // Bootstrap may run before colors are published; retry on the next attach.
    if (nativeData.storeGoodMask == 0) { return; }
    nativeTLS = tls;
    next.store(list.head.load(std::memory_order_relaxed), std::memory_order_release);
    list.head.store(this, std::memory_order_release);
    registered = true;
    tls->cleanerRegistered = true;
}

void CleanThreadLocalData::RemoveFromList()
{
    if (!registered) { return; }
    auto& list = TheList();
    {
        std::lock_guard<std::mutex> lock(list.mutex);
        ZBarrierSet::barrier_set()->on_thread_detach(nativeData);
        auto* link = &list.head;
        for (auto* node = link->load(std::memory_order_relaxed); node != nullptr;
             link = &node->next, node = link->load(std::memory_order_relaxed)) {
            if (node == this) {
                link->store(next.load(std::memory_order_relaxed), std::memory_order_release);
                break;
            }
        }
        nativeTLS->cleanerRegistered = false;
        registered = false;
    }
    std::lock_guard<std::mutex> lock(list.syncMutex);
    list.protect.Synchronize();
    next.store(nullptr, std::memory_order_relaxed);
}

CleanThreadLocalData::CleanThreadLocalData() noexcept
{
    ZBarrierSet* barrier_set = ZBarrierSet::barrier_set();
    if (barrier_set != nullptr) {
        barrier_set->on_thread_create(nativeData);
    }
    // Add a side effect to make sure the constructor wont be optimized out.
    std::atomic_thread_fence(std::memory_order_seq_cst);
}

CleanThreadLocalData::~CleanThreadLocalData()
{
    ThreadLocalData* local = ThreadLocal::GetThreadLocalData();
    void* cache = local->threadCache;
    local->threadCache = nullptr;

    if (!ThreadLocal::TryGetRdLock()) {
        // ScheduleExitMode's SCHD_STOP has stopped GC before ThreadLocalFini.
        // Native list readers still need their grace period before TLS dies.
        local->markFlushRegistered = false;
        RemoveFromList();
        local->gcData = nullptr;
        local->nativeGCData = nullptr;
        if (nativeData.storeBarrierBuffer != nullptr) {
            ZBarrierSet::barrier_set()->on_thread_destroy(nativeData);
        }
        return;
    }
    if (Runtime::CurrentRef() != nullptr) {
        if (!local->isCJProcessor && local->foreignCJThread != nullptr) {
            MRT_StopSubScheduler(local->schedule);
            CJForeignThreadExit(reinterpret_cast<CJThreadHandle>(local->foreignCJThread));
        }
        // Foreign exit is the last possible producer. Publish before removing
        // the owner from the handshake inventory (ZMark::flush, zMark.cpp:998).
        MutatorManager::Instance().UnregisterMarkFlushThread(local);
    }
    // Bootstrap storage which never acquired masks was never attached.
    RemoveFromList();
    // gcData may borrow a parked/migrating Mutator. The cleaner owns only
    // nativeData, whose member destructor runs after this body.
    local->gcData = nullptr;
    local->nativeGCData = nullptr;
    if (cache != nullptr) {
        delete reinterpret_cast<ThreadCache*>(cache);
    }
    ThreadLocal::UnlockRdLock();
    if (nativeData.storeBarrierBuffer != nullptr) {
        ZBarrierSet::barrier_set()->on_thread_destroy(nativeData);
    }
}

extern "C" void MCC_CheckThreadLocalDataOffset()
{
    static_assert(offsetof(ThreadLocalData, buffer) == 0,
                  "need to modify the offset of this value in llvm-project and cjthread at the same time");
    static_assert(offsetof(ThreadLocalData, mutator) == sizeof(void*),
                  "need to modify the offset of this value in llvm-project and cjthread at the same time");
    static_assert(offsetof(ThreadLocalData, cjthread) == sizeof(void*) * 2,
                  "need to modify the offset of this value in llvm-project and cjthread at the same time");
    static_assert(offsetof(ThreadLocalData, schedule) == sizeof(void*) * 3,
                  "need to modify the offset of this value in llvm-project and cjthread at the same time");
    static_assert(offsetof(ThreadLocalData, preemptFlag) == sizeof(void*) * 4,
                  "need to modify the offset of this value in llvm-project and cjthread at the same time");
    static_assert(offsetof(ThreadLocalData, protectAddr) == sizeof(void*) * 5,
                  "need to modify the offset of this value in llvm-project and cjthread at the same time");
    static_assert(offsetof(ThreadLocalData, pollingWord) == sizeof(void*) * 6,
                  "need to modify the offset of this value in llvm-project and cjthread at the same time");
#if defined(__arm__)
    static_assert(offsetof(ThreadLocalData, tid) == sizeof(void*) * 6 + sizeof(uint64_t),
                  "need to modify the offset of this value in llvm-project and cjthread at the same time");
    static_assert(offsetof(ThreadLocalData, foreignCJThread) == sizeof(void*) * 6 + sizeof(uint64_t) * 2,
                  "need to modify the offset of this value in llvm-project and cjthread at the same time");
#ifdef INTERPRETER_ENABLED
    static_assert(offsetof(ThreadLocalData, interpreterCJThreadData) == sizeof(void*) * 7 + sizeof(uint64_t) * 2,
                  "need to modify the offset of this value in llvm-project and cjthread at the same time");
    static_assert(sizeof(ThreadLocalData) == sizeof(void*) * 13 + sizeof(uint64_t) * 2,
                  "need to modify the offset of this value in llvm-project and cjthread at the same time");
#else
    static_assert(sizeof(ThreadLocalData) == sizeof(void*) * 13 + sizeof(uint64_t) * 2,
                  "need to modify the offset of this value in llvm-project and cjthread at the same time");
#endif
#else
    static_assert(offsetof(ThreadLocalData, gcData) == sizeof(void*) * 12,
                  "GC data binding offset must match the LLVM barrier lowering ABI");
    static_assert(offsetof(ThreadLocalData, tid) == sizeof(void*) * 7,
                  "need to modify the offset of this value in llvm-project and cjthread at the same time");
    static_assert(offsetof(ThreadLocalData, foreignCJThread) == sizeof(void*) * 8,
                  "need to modify the offset of this value in llvm-project and cjthread at the same time");
#ifdef INTERPRETER_ENABLED
    static_assert(offsetof(ThreadLocalData, interpreterCJThreadData) == sizeof(void*) * 9,
                  "need to modify the offset of this value in llvm-project and cjthread at the same time");
    static_assert(sizeof(ThreadLocalData) == sizeof(void*) * 14,
                  "need to modify the offset of this value in llvm-project and cjthread at the same time");
#else
    static_assert(sizeof(ThreadLocalData) == sizeof(void*) * 14,
                  "need to modify the offset of this value in llvm-project and cjthread at the same time");
#endif
#endif
}

#ifdef __APPLE__
extern "C" MRT_EXPORT void MRT_CheckThreadLocalDataOffset();
__asm__(
    ".global _MRT_CheckThreadLocalDataOffset\n\t.set _MRT_CheckThreadLocalDataOffset, _MCC_CheckThreadLocalDataOffset");
extern "C" MRT_EXPORT void CJ_MCC_CheckThreadLocalDataOffset();
__asm__(
    ".global _CJ_MCC_CheckThreadLocalDataOffset\n\t.set _CJ_MCC_CheckThreadLocalDataOffset, "
    "_MCC_CheckThreadLocalDataOffset");
#else
extern "C" MRT_EXPORT void MRT_CheckThreadLocalDataOffset() __attribute__((alias("MCC_CheckThreadLocalDataOffset")));
extern "C" MRT_EXPORT void CJ_MCC_CheckThreadLocalDataOffset() __attribute__((alias("MCC_CheckThreadLocalDataOffset")));
#endif
} // namespace MapleRuntime
