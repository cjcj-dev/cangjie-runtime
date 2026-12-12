// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#ifndef MRT_THREAD_LOCAL_H
#define MRT_THREAD_LOCAL_H

#include <atomic>
#include <cstddef>
#include <cstdint>
#include "Base/RwLock.h"
#include "Interpreter/Options.h"
#include "Interpreter/RTInterface.h"
#include "Heap/z/zStoreBarrierBuffer.hpp"
#include "Heap/z/zMarkStack.hpp"

#include "Heap/z/zThreadLocalData.hpp"
namespace MapleRuntime {
class AllocBuffer;
class Mutator;
class ZMark;

enum class ThreadType { CJ_PROCESSOR = 0, GC_THREAD, FP_THREAD, HOT_UPDATE_THREAD, UNCOMMITTER_THREAD, VM_THREAD };

// Backend and CJThread will use external tls var through offset calculation, so external tls
// must in the first place, followed by the internal tls.
struct ThreadLocalData {
    // External thread local var.
    AllocBuffer* buffer; // ABI publication of the current mutator TLAB; never owns storage.
    Mutator* mutator;
    uint8_t* cjthread;
    uint8_t* schedule;
    uint8_t* preemptFlag;
    uint8_t* protectAddr;
    // Shared ordinary/return poll ABI (HotSpot safepointMechanism.cpp:47-48).
    // Bit zero requests a safepoint; an aligned stack address is a watermark.
    uint64_t pollingWord;
    uint64_t tid;
    void* foreignCJThread;
#ifdef INTERPRETER_ENABLED
    // Duplicate of Mutator::interpreterCJThreadData for fast access.
    // Should be updated together with mutator field.
    DYN_CJThreadSpecificData interpreterCJThreadData;
#endif
    // Internal thread local var.
    ThreadType threadType;
    bool isCJProcessor : 1;
    // Both flags belong to this physical carrier. Preserve the compiler TLS layout.
    bool markFlushRegistered : 1;
    bool cleanerRegistered : 1;
    // HotSpot thread.hpp:209-230: identity bookkeeping exists only in ASSERT builds.
#if defined(MRT_DEBUG) && (MRT_DEBUG == 1)
    bool isSuspendibleThread : 1;
    bool isIndirectlySuspendibleThread : 1;
    bool isIndirectlySafepointThread : 1;
#endif
    uint16_t managementReadDepth; // Physical carrier, including admissions in the overflow count.
    void* threadCache;
#ifndef INTERPRETER_ENABLED
    void* gcDataOffsetPadding;
#endif
    // Fixed ABI offset: borrowed current logical owner, followed by the
    // native owner retained across managed bindings on this OS thread.
    ThreadGCData* gcData;
    ThreadGCData* nativeGCData;

public:
    static constexpr uintptr_t PollBit = 1;
    static constexpr uintptr_t DisarmedPollWord = ~PollBit;
    uintptr_t GetPollWord() const
    {
        return static_cast<uintptr_t>(__atomic_load_n(&pollingWord, __ATOMIC_ACQUIRE));
    }
    void SetPollWord(uintptr_t value)
    {
        __atomic_store_n(&pollingWord, static_cast<uint64_t>(value), __ATOMIC_RELEASE);
    }
    bool IsPollArmed() const { return (GetPollWord() & PollBit) != 0; }
    void ClearReturnPoll()
    {
        // Replace only a return boundary. A concurrent carrier arm wins.
        uint64_t previous = GetPollWord();
        if (previous != DisarmedPollWord && !(previous & PollBit)) {
            __atomic_compare_exchange_n(&pollingWord, &previous, DisarmedPollWord,
                                        false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
        }
    }
    void SetMutator(Mutator* newMutator);
    void SetMutatorForDispatch(Mutator* newMutator);
};

static_assert(offsetof(ThreadLocalData, buffer) == 0, "compiler TLS buffer ABI");
#if UINTPTR_MAX == UINT64_MAX
static_assert(offsetof(ThreadLocalData, gcData) == ThreadGCDataABI::GCDataPointer,
              "ThreadLocalData ABI: gcData");
#endif

void MarkFlushOnEnterSaferegion();
void MarkFlushBeginLeaveSaferegion();
void MarkFlushEndLeaveSaferegion();
bool MarkFlushPendingForCurrentThread();
void RegisterCurrentMarkFlushThread();

struct CleanThreadLocalData {
    CleanThreadLocalData() noexcept;
    ~CleanThreadLocalData();
    ThreadGCData nativeData;
    void AddToList(ThreadLocalData* tls);
    void RemoveFromList();
    ThreadLocalData* NativeTLS() const { return nativeTLS; }

    class Iterator {
    public:
        Iterator();
        ~Iterator();
        bool End() const { return current == nullptr; }
        CleanThreadLocalData* Current() const { return current; }
        void Step();
        Iterator(const Iterator&) = delete;
        Iterator& operator=(const Iterator&) = delete;
    private:
        unsigned entered;
        CleanThreadLocalData* current;
    };
private:
    struct List;
    static List& TheList();
    std::atomic<CleanThreadLocalData*> next{nullptr};
    ThreadLocalData* nativeTLS = nullptr;
    bool registered = false;
};

class ThreadLocal { // merge this to ThreadLocalData.
public:
    static ThreadLocalData* GetThreadLocalData();
    static void InitializeCleaner()
    {
        if (UNLIKELY(!GetThreadLocalData()->cleanerRegistered)) { InitializeCleanerSlow(); }
    }
    static void InitializeCleanerSlow();
    static ThreadGCData& GetGCData();
    static ThreadGCData& GetNativeGCData();
    static void FlushCurrentThreadMarkStacks();
    static MarkThreadLocalStacks& GetMarkStacks(ZMark& domain);
    static bool FlushMarkStacks(ThreadLocalData* tls, ZMark& domain);

    static void SetMutator(Mutator* newMutator) { GetThreadLocalData()->SetMutator(newMutator); }

    static Mutator* GetMutator() { return GetThreadLocalData()->mutator; }


    static uint8_t* GetPreemptFlag() { return GetThreadLocalData()->preemptFlag; }

    static void SetProtectAddr(uint8_t* addr) { GetThreadLocalData()->protectAddr = addr; }

    static void SetThreadType(ThreadType type) { InitializeCleaner(); GetThreadLocalData()->threadType = type; }

    static ThreadType GetThreadType() { return GetThreadLocalData()->threadType; }

    static void SetCJProcessorFlag(bool flag) { GetThreadLocalData()->isCJProcessor = flag; }

    static bool IsCJProcessor() { return GetThreadLocalData()->isCJProcessor; }

    static void SetForeignCJThread(void* cjthread)
    {
        GetThreadLocalData()->foreignCJThread = cjthread;
    }

    static void* GetForeignCJThread()
    {
        return GetThreadLocalData()->foreignCJThread;
    }

    static void SetCJThread(void* cjthread)
    {
        GetThreadLocalData()->cjthread = reinterpret_cast<uint8_t*>(cjthread);
    }

    static void* GetSchedule()
    {
        return GetThreadLocalData()->schedule;
    }

    static void SetSchedule(void* schedule)
    {
        GetThreadLocalData()->schedule = reinterpret_cast<uint8_t*>(schedule);
    }

    static void* GetThreadCache()
    {
        return GetThreadLocalData()->threadCache;
    }

    static void* SetThreadCache(void* threadCache)
    {
        return GetThreadLocalData()->threadCache = threadCache;
    }

    // When runtime is stop, we need to lock any operation which may access runtime.
    static void ThreadLocalFini()
    {
        tlEnableLock.LockWrite();
    }

    static bool TryGetRdLock()
    {
        return tlEnableLock.TryLockRead();
    }

    static void UnlockRdLock()
    {
        tlEnableLock.UnlockRead();
    }

private:
    static RwLock tlEnableLock;
};
} // namespace MapleRuntime

#include "Handshake.h"
#endif // MRT_THREAD_LOCAL_H
