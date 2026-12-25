// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include <cstring>
#include <cerrno>
#include <csignal>
#include <unistd.h>
#include <cstdint>
#include <atomic>
#include <mutex>
#include "processor.h"
#include "schedule_impl.h"
#include "thread.h"
#include "log.h"
#include "securec.h"

#include "Mutator/Mutator.inline.h"
#include "Mutator/ThreadSMR.h"
#include "Mutator/MutatorManager.h"
#include "Common/ScopedObjectAccess.h"

#include "cjthread.h"
#if defined(CANGJIE_SANITIZER_SUPPORT)
#include "Sanitizer/SanitizerInterface.h"
#endif

#ifndef MRT_WINDOWS
#include <sys/mman.h>
#endif

// Keep the address-taken temporary on the global queue's slow path.
static ATTR_NO_INLINE int EnqueueGlobal(CJThread* task)
{
    return ScheduleGlobalWrite(&task, 1);
}

namespace MapleRuntime {
void MutatorManager::CacheCarrierMutator(Mutator* mutator, bool republished)
{
    auto* task = static_cast<CJThread*>(mutator->GetCjthreadPtr());
    task->mutator = nullptr;
    task->parkedMutator = mutator;
    // A thief can retire while PassAllocationTail owns the slot. Recheck
    // after releasing both phase admission and the donor's lifecycle lock.
    if (republished && task->schedule->schdThread.searchingNum.load() == 0) {
        ProcessorWake(task->schedule, nullptr);
    }
}

bool MutatorManager::PassAllocationTail(Mutator& donor)
{
    auto* task = static_cast<CJThread*>(donor.GetCjthreadPtr());
    auto* processor = task->thread ? static_cast<Processor*>(task->thread->processor) : nullptr;
    if (processor == nullptr) { return false; }
    // Claim before dereferencing. A thief may have recycled the task.
    auto* next = ProcessorCJhreadNextRead(processor);
    if (next == nullptr) { return false; }
    // Detach holds phase admission and has processed the donor watermark.
    // Skip a child still awaiting GC retirement, or one that has ever run.
    if (next->awaitingFirstDispatch && next->mutator->GetStackWatermark().processing_started() &&
        next->mutator->tlab()->TLABSize() == 0) {
        // Fini now retires the donor with no filler to write.
        donor.tlab()->PassTail(*next->mutator->tlab());
    }
    CJThread* empty = nullptr;
    if (!processor->cjthreadNext.compare_exchange_strong(empty, next)) {
        // A poll completion filled the slot during the transfer.
        EnqueueGlobal(next);
    }
    return true;
}

void MutatorManager::ConstructMutator(void* carrier)
{
    auto* cjthread = static_cast<CJThread*>(carrier);
    CHECK_DETAIL(cjthread != nullptr && cjthread->mutator == nullptr,
                 "logical mutator construction requires an empty carrier");
    Mutator* mutator = cjthread->parkedMutator;
    const bool reuse = mutator != nullptr;
    if (!reuse) {
        mutator = Mutator::NewMutator();
        mutator->SetCjthreadPtr(cjthread);
        mutator->reusableCarrier = cjthread->schedule != nullptr && cjthread->schedule->scheduleType == SCHEDULE_DEFAULT;
    }
    auto& manager = MutatorManager::Instance();
    auto* tls = ThreadLocal::GetThreadLocalData();
    tls = manager.AcquireReader(tls, tls->mutator);
    if (reuse) {
        auto lock = mutator->LockLifecycle();
        mutator->ReattachToGC();
        cjthread->parkedMutator = nullptr;
    } else {
        mutator->AttachToGC();
        ThreadsSMRSupport::add_thread(mutator, mutator->listActivity);
    }
    cjthread->mutator = mutator;
    manager.ReleaseReader(tls);
}
} // namespace MapleRuntime

#ifdef __cplusplus
extern "C" {
#endif

/* attribute is used to optimize performance. When no attribute is added, call get_tls for
 * access. When attributes are added, use the fs register for access. */
#if !defined(TLS_SPEC_OFFSET) && !defined(TLS_COMMON_DYNAMIC)
__thread struct CJThread *g_cjthread __attribute__((tls_model("initial-exec"))) = nullptr;
__thread struct Schedule *g_schedule __attribute__((tls_model("initial-exec"))) = nullptr;
__thread uintptr_t g_preemptFlag __attribute__((tls_model("initial-exec"))) = 0;
__thread uintptr_t g_protectAddr __attribute__((tls_model("initial-exec"))) = 0;
#endif

/* Space reserved for stack overflow check */
uintptr_t g_cjthreadStackReservedSize = STACK_DEFAULT_REVERSED;

/* The reserved size actually baked into cjthread stacks, as one atomic word so that
 * set-before-freeze and freeze linearize against each other: bit 0 is the frozen flag,
 * the value lives in the upper bits. stackGuard is written as stackTopAddr + reserved,
 * and expand, recover and the freelist reuse check must all move or verify the guard by
 * that same amount, so the first stack init freezes the word and every later
 * CJThreadStackReversedSet fails its CAS on the frozen bit. (Set's older guard was only
 * the calling thread's TLS schedule, which an unbound foreign thread passes at any
 * time; and a separate flag beside a plain global would let Set slip a new value in
 * between the flag check and the freeze.) The shift costs one bit: Set rejects any
 * size above UINTPTR_MAX >> 1, which no real reserved size approaches.
 * g_cjthreadStackReservedSize stays defined only because it is an exported data
 * symbol; it is never read here. Set updates it under g_cjthreadStackReservedSetLock,
 * which orders runtime Sets so that among them the mirror ends at the last accepted
 * value (the lock-free CAS alone would let two Sets' mirror stores land in the
 * opposite order of their CASes). The mirror's ABI contract is a quiescent snapshot:
 * the public Set API is documented init-time-before-ScheduleNew, and a reader that
 * races a Set, or out-of-tree code writing the symbol directly, is outside that
 * contract — the lock cannot reach readers who cannot take it. Freeze stays
 * lock-free; its interleaving with a locked Set is decided by the state CAS. */
static std::atomic<uintptr_t> g_cjthreadStackReservedState{STACK_DEFAULT_REVERSED << 1};
static std::mutex g_cjthreadStackReservedSetLock;

static uintptr_t CJThreadStackReservedFreeze(void)
{
    uintptr_t state = g_cjthreadStackReservedState.load(std::memory_order_acquire);
    while ((state & 1) == 0) {
        if (g_cjthreadStackReservedState.compare_exchange_weak(
                state, state | 1, std::memory_order_acq_rel, std::memory_order_acquire)) {
            state |= 1;
        }
    }
    return state >> 1;
}

#if !defined(MRT_WINDOWS)
constexpr size_t HUGE_PAGE = 2UL * 1024 * 1024; // use mmap when stack size is beyond 2mb.
#endif

#ifdef MRT_WINDOWS
void CJThreadStackMemFree(struct CJThread *cjthread, char *stackTopAddr, size_t stackSize)
{
    char *stackFreeAddr;
    size_t pageSize;
    DWORD oldProt = 0;
    int error;

    if (stackTopAddr == nullptr) {
        return;
    }
    if (cjthread->schedule->schdCJThread.stackProtect == false) {
        stackFreeAddr = stackTopAddr;
        free(stackFreeAddr);
    } else {
        pageSize = SchedulePageSize();
        stackFreeAddr = stackTopAddr - pageSize;
        if (!VirtualProtect(stackFreeAddr, pageSize, PAGE_READWRITE, &oldProt)) {
            error = (int)GetLastError();
            LOG_ERROR(error, "VirtualProtect failed, page_size: %u", pageSize);
        }

        if (!VirtualFree(stackFreeAddr, 0, MEM_RELEASE)) {
            error = (int)GetLastError();
            LOG_ERROR(error, "VirtualFree failed, size: %u", stackSize);
        }
    }
}
#else
#if defined(__linux__) && defined(__x86_64__) && !defined(__OHOS__) && !defined(__ANDROID__)
struct StackReservationSlab {
    static constexpr size_t slots = 16;
    char* base;
    size_t used;
    size_t live;
};
static std::mutex stackSlabMutex;
static StackReservationSlab* allocatingSlab = nullptr;

static void* ReserveStackSlot(CJThread* thread, size_t length)
{
    std::lock_guard<std::mutex> lock(stackSlabMutex);
    if (allocatingSlab == nullptr) {
        auto* slab = new (std::nothrow) StackReservationSlab{};
        if (!slab) { return MAP_FAILED; }
        const size_t bytes = length * StackReservationSlab::slots;
        void* mapping = mmap(nullptr, bytes, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (mapping == MAP_FAILED) { delete slab; return MAP_FAILED; }
        slab->base = static_cast<char*>(mapping);
        MRT_PRCTL(mapping, bytes, "cj-stack");
        allocatingSlab = slab;
    }
    auto* slab = allocatingSlab;
    thread->stackSlab = slab;
    ++slab->live;
    char* slot = slab->base + length * slab->used++;
    if (slab->used == StackReservationSlab::slots) { allocatingSlab = nullptr; }
    return slot;
}

static void ReleaseStackRange(CJThread* thread, void* base, size_t length)
{
    if (munmap(base, length) != 0) { LOG_ERROR(errno, "stable cjthread stack munmap failed"); }
    auto* slab = thread->stackSlab;
    if (!slab) { return; }
    thread->stackSlab = nullptr;
    std::lock_guard<std::mutex> lock(stackSlabMutex);
    if (--slab->live == 0) {
        if (slab == allocatingSlab) {
            allocatingSlab = nullptr;
            const size_t remaining = StackReservationSlab::slots - slab->used;
            if (munmap(slab->base + length * slab->used, length * remaining) != 0) {
                LOG_ERROR(errno, "stable stack slab tail munmap failed");
            }
        }
        delete slab;
    }
}
#endif

void StackMemFreeInternel(void* stackAddr, size_t stackSize)
{
    if (stackSize >= HUGE_PAGE) {
        munmap(stackAddr, stackSize);
    } else {
        free(stackAddr);
    }
}
void CJThreadStackMemFree(struct CJThread *cjthread, char *stackTopAddr, size_t stackSize)
{
    char *stackFreeAddr;
    size_t pageSize;
    int error;

    if (stackTopAddr == nullptr) {
        return;
    }
#if defined(CANGJIE_TSAN_SUPPORT)
    MapleRuntime::Sanitizer::TsanFree(stackTopAddr, stackSize);
#endif
#if defined(__linux__) && defined(__x86_64__) && !defined(__OHOS__) && !defined(__ANDROID__)
    if (cjthread->stackReservation != nullptr) {
        ReleaseStackRange(cjthread, cjthread->stackReservation, cjthread->stackReservationSize);
        cjthread->stackReservation = nullptr;
        cjthread->stackReservationSize = 0;
        return;
    }
#endif
    if (cjthread->schedule->schdCJThread.stackProtect == false) {
        StackMemFreeInternel(stackTopAddr, stackSize);
    } else {
        pageSize = SchedulePageSize();
        stackFreeAddr = stackTopAddr - pageSize;
        error = mprotect(stackFreeAddr, pageSize, PROT_READ | PROT_WRITE);
        if (error) {
            HILOG_ERROR(errno, "mprotect failed in CJThreadStackMemFree. size is %u", pageSize);
        }
        error = munmap(stackFreeAddr, stackSize + pageSize);
        if (error) {
            HILOG_ERROR(errno, "munmap failed in CJThreadStackMemFree. size is %u", stackSize + pageSize);
        }
    }
}
#endif

void CJThreadMemFree(struct CJThread *cjthread)
{
    if (cjthread->parkedMutator != nullptr) {
        if (g_scheduleManager.destructorFunc != nullptr) {
            g_scheduleManager.destructorFunc(cjthread->parkedMutator);
        }
        cjthread->parkedMutator = nullptr;
    }
    CJThreadStackMemFree(cjthread, cjthread->stack.stackTopAddr, cjthread->stack.stackSize);
    cjthread->uncoloredRootLock.~CarrierLock();
    free(cjthread);
}

static bool HasDefaultStack(const CJThread* cjthread, const ScheduleCJThread* scheduleCJThread)
{
#if defined(__linux__) && defined(__x86_64__) && !defined(__OHOS__) && !defined(__ANDROID__)
    return cjthread->stackReservation != nullptr ?
        cjthread->stackInitialSize == scheduleCJThread->stackSize :
        cjthread->stack.stackSize == scheduleCJThread->stackSize;
#else
    return cjthread->stack.stackSize == scheduleCJThread->stackSize;
#endif
}

/* Put cjthread to free list or free cjthread */
void CJThreadFree(struct CJThread *cjthread, bool reuse)
{
    struct Processor *processor;
    struct ScheduleCJThread *scheduleCJThread;
    struct ScheduleGfreeList *gfreelist;
    struct Schedule *targetSchedule = cjthread->schedule;
    struct Schedule *schedule = ScheduleGet();

    if (reuse && (schedule == nullptr || targetSchedule == nullptr)) {
        LOG_ERROR(ERRNO_SCHD_UNINITED, "schedule not inited");
        return;
    }
    // Failed publication/cancelled tasks may never execute the ordinary exit
    // transition. Retire their identity before recycling the scheduling carrier.
    if (cjthread->mutator != nullptr && g_scheduleManager.destructorFunc != nullptr) {
        auto* mutator = cjthread->mutator;
        cjthread->mutator = nullptr;
        g_scheduleManager.destructorFunc(mutator);
    }
#if defined(CANGJIE_TSAN_SUPPORT)
    MapleRuntime::Sanitizer::TsanDeleteRaceState(cjthread);
#endif
    scheduleCJThread = &(targetSchedule->schdCJThread);
    if (reuse && HasDefaultStack(cjthread, scheduleCJThread)) {
        if (targetSchedule != schedule) {
            gfreelist = &targetSchedule->schdCJThread.gfreelist;
            pthread_mutex_lock(&gfreelist->gfreeLock);
            ScheduleGfreelistPush(gfreelist, cjthread);
            pthread_mutex_unlock(&gfreelist->gfreeLock);
        } else {
            processor = ProcessorGet();
            ProcessorFreelistPut(processor, cjthread);
        }
    } else {
        ScheduleAllCJThreadListRemove(cjthread);
        CJThreadMemFree(cjthread);
    }
}

/* Obtain the cjthread ID in atomic mode. The reentrant lock of the warehouse lock determines
 * whether it is the same cjthread based on cjthreadId. In multi-scheduler scenarios, the
 * unified global variable is used to obtain cjthreadId.
 **/
static unsigned long long NextThreadId(MapleRuntime::ThreadLocalData* tls)
{
#ifdef TLS_COMMON_DYNAMIC
    auto* current = reinterpret_cast<CJThread*>(tls->cjthread);
#else
    auto* current = CJThreadGet();
#endif
    auto* processor = current && current->thread ? static_cast<Processor*>(current->thread->processor) : nullptr;
    if (processor == nullptr || !tls->isCJProcessor) {
        return g_scheduleManager.cjthreadIdGen.fetch_add(1, std::memory_order_relaxed);
    }
    if (processor->nextThreadId == processor->endThreadId) {
        constexpr unsigned long long batch = 64;
        processor->nextThreadId = g_scheduleManager.cjthreadIdGen.fetch_add(batch, std::memory_order_relaxed);
        processor->endThreadId = processor->nextThreadId + batch;
    }
    return processor->nextThreadId++;
}

unsigned long long CJThreadNewId(void)
{
    return NextThreadId(MapleRuntime::ThreadLocal::GetThreadLocalData());
}

MRT_STATIC_INLINE int CJThreadInit(struct CJThread *newCJThread, struct ArgAttr *argAttr)
{
    int error;
    char *argBuffer;
    newCJThread->argSize = argAttr->argSize;
    if (argAttr->argStart != nullptr) {
        argBuffer = (char *)newCJThread + sizeof(struct CJThread);
        // CJThreadAttrCheck bounds argSize by the allocated argument capacity.
        if (argAttr->argSize == COARGS_SIZE_MAX) {
            // The common managed argument block has a fixed, inlineable size.
            memmove(argBuffer, argAttr->argStart, COARGS_SIZE_MAX);
        } else {
            error = memcpy_s(argBuffer, COARGS_SIZE_MAX, argAttr->argStart, argAttr->argSize);
            if (error) {
                HILOG_ERROR(error, "memcpy cjthread args failed when init cjthread");
                return error;
            }
        }
        newCJThread->argStart = argBuffer;
    } else {
        newCJThread->argStart = nullptr;
    }

    newCJThread->boundThread = nullptr;
    newCJThread->awaitingFirstDispatch = true;
    newCJThread->pollOwner = nullptr;
    DulinkInit(&(newCJThread->schdDulink));
    atomic_store_explicit(&newCJThread->state, CJTHREAD_IDLE, std::memory_order_relaxed);
    newCJThread->name[0] = '\0';
    newCJThread->creatorFrame = {};
    // Pair with CJThreadVisitRoots before it inspects the argument block.
    __atomic_store_n(&newCJThread->uncoloredRootColor, argAttr->rootColor, __ATOMIC_RELEASE);

    return 0;
}

/* Init cjthread_stack related attributes */
MRT_STATIC_INLINE void CJThreadStackAttrInit(struct CJThread *cjthread, size_t totalSize,
                                             char *stackAddr, struct StackAttr *stackAttr)
{
    cjthread->stack.totalSize = totalSize;
    cjthread->stack.stackTopAddr = stackAddr;
    cjthread->stack.stackSize = stackAttr->stackSizeAlign;

    if (stackAddr == nullptr) {
        // Foreign and exclusive cjthreads run on the OS thread's stack and own none of
        // their own. Leave every derived address null instead of computing it from
        // nullptr: the arithmetic is undefined, and its garbage results used to escape
        // through the getters looking like real addresses.
        cjthread->stack.stackGuard = nullptr;
        cjthread->stack.stackGuardExpanded = false;
        cjthread->stack.stackBaseAddr = nullptr;
        cjthread->stack.cjthreadStackBaseAddr = nullptr;
        cjthread->stack.stackGrowCnt = stackAttr->stackGrow ? 0 : 1;
        return;
    }

    // Reserve a part of the stack size to handle stack overflow. Freezing here pins the
    // reserved size for the whole process lifetime, so expand/recover/the reuse check
    // move the guard by the same amount this line used.
    cjthread->stack.stackGuard = stackAddr + CJThreadStackReservedFreeze();
    cjthread->stack.stackGuardExpanded = false;
    cjthread->stack.stackBaseAddr = stackAddr + stackAttr->stackSizeAlign;
    // 16-byte-aligned. Note that the 64 KB lower stack address is not 0x0 - 0x100000000,
    // but 0x0 - 0xffffff, and the 16 bytes are aligned to 0x0 - 0xfffffff0. The stack
    // address must be 16-byte aligned. Otherwise, an error occurs.
    cjthread->stack.cjthreadStackBaseAddr = (char *)STACK_ADDR_ALIGN_DOWN(
        stackAddr + stackAttr->stackSizeAlign, CJTHREAD_ARG_ALIGN);
#ifdef CANGJIE_SANITIZER_SUPPORT
    // reserve space for sanitizer thread-local variables
    cjthread->stack.cjthreadStackBaseAddr -= CJTHREAD_SANITIZER_CONTEXT_OFFSET;
#endif
    cjthread->stack.stackGrowCnt = stackAttr->stackGrow ? 0 : 1;
}

/* low address----------------------------------high address
* -------------------------------------------
* |                  |                      |
* | cjthread struct |  copy arg(COARGS_SIZE_MAX)    |
* |                  |                      |
* -------------------------------------------
*/
struct CJThread *CJThreadAndArgsMemAlloc()
{
    int error;
    void *ptr;
    struct CJThread *cjthread;
    size_t corouSize;
    size_t totalSize;

    corouSize = sizeof(struct CJThread);
    totalSize = corouSize + COARGS_SIZE_MAX;

    ptr = malloc(totalSize);
    if (ptr == nullptr) {
        HILOG_ERROR(ERRNO_SCHD_CJTHREAD_ALLOC_FAILED, "cjthread malloc failed, error %d", errno);
        return nullptr;
    }

    cjthread = (struct CJThread *)ptr;
    error = memset_s(cjthread, corouSize, 0, corouSize);
    if (error) {
        free(ptr);
        HILOG_ERROR(error, "cjthread memset_s failed");
        return nullptr;
    }
    new (&cjthread->uncoloredRootLock) MapleRuntime::CarrierLock;
    return cjthread;
}

#ifdef MRT_WINDOWS
char *CJThreadStackMemAlloc(struct Schedule *schedule, struct CJThread *cjthread,
                            size_t stackSizeAlign, size_t *totalSize)
{
    size_t pageSize;
    char *addr;
    char *stackAddr;
    DWORD oldProt = 0;
    int error;

    if (schedule->schdCJThread.stackProtect == false) {
        /* low address------------high address
        * ----------------------
        * |                    |
        * |   cjthread stack   |
        * |                    |
        * ----------------------
        */
        *totalSize = stackSizeAlign;
        stackAddr = static_cast<char *>(malloc(*totalSize));
        if (stackAddr == nullptr) {
            HILOG_FATAL(ERRNO_SCHD_CJTHREAD_ALLOC_FAILED, "alloc stack failed,  os memory is not enough size is %zu",
                        *totalSize);
            return nullptr;
        }
        cjthread->stack.protectAddr = 0;
    } else {
        /* low address--------------------------------high address
        * -----------------------------------------
        * |              |                        |
        * | protect page |      cjthread stack    |
        * |              |                        |
        * ------------------------------------------
        */

        pageSize = SchedulePageSize();
        *totalSize = pageSize + stackSizeAlign;
        addr = static_cast<char *>(VirtualAlloc(nullptr, *totalSize,
                                                MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        if (addr == nullptr) {
            error = (int)GetLastError();
            HILOG_FATAL(error, "allocate cj stack failed because the os memory is not enough, size is %u", *totalSize);
            return nullptr;
        }
        if (!VirtualProtect(addr, pageSize, PAGE_NOACCESS, &oldProt)) {
            error = (int)GetLastError();
            LOG_ERROR(error, "VirtualProtect failed, page_size: %u", pageSize);
            if (!VirtualFree(addr, 0, MEM_RELEASE)) {
                error = (int)GetLastError();
                LOG_ERROR(error, "VirtualFree failed, size: %u", *totalSize);
            }
            return nullptr;
        }
        cjthread->stack.protectAddr = addr;
        stackAddr = addr + pageSize;
    }

    return stackAddr;
}
#else
static char* StackMemAllocInternal(size_t allocSize)
{
    if (allocSize >= HUGE_PAGE) {
        void* stackAddr = mmap(nullptr, allocSize, PROT_READ | PROT_WRITE,
                               MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (stackAddr == MAP_FAILED) {
            HILOG_ERROR(ERRNO_SCHD_CJTHREAD_ALLOC_FAILED,
                        "allocate cjthread stack with huge page failed, error %d", errno);
            return nullptr;
        }
#ifdef CANGJIE_HWASAN_SUPPORT
        stackAddr =
            reinterpret_cast<char*>(MapleRuntime::Sanitizer::UntagAddr(reinterpret_cast<uintptr_t>(stackAddr)));
#endif
#if defined (__linux__) || defined(__OHOS__) || defined(__ANDROID__)
        (void)madvise(stackAddr, allocSize, MADV_NOHUGEPAGE);
        MRT_PRCTL(stackAddr, allocSize, "cj-stack");
#endif
        return static_cast<char*>(stackAddr);
    } else {
        char* stackAddr = static_cast<char*>(malloc(allocSize));
        if (stackAddr == nullptr) {
            HILOG_ERROR(ERRNO_SCHD_CJTHREAD_ALLOC_FAILED, "allocate cjthread stack failed, error %d", errno);
            return nullptr;
        }
#ifdef CANGJIE_HWASAN_SUPPORT
        stackAddr =
            reinterpret_cast<char*>(MapleRuntime::Sanitizer::UntagAddr(reinterpret_cast<uintptr_t>(stackAddr)));
#endif
        return stackAddr;
    }
}
char *CJThreadStackMemAlloc(struct Schedule *schedule, struct CJThread *cjthread,
                            size_t stackSizeAlign, size_t *totalSize)
{
    size_t pageSize;
    char *addr;
    char *stackAddr;
    int error;

    if (schedule->schdCJThread.stackProtect == false) {
        /* low address------------high address
        * ----------------------
        * |                    |
        * |   cjthread stack   |
        * |                    |
        * ----------------------
        */
       *totalSize = stackSizeAlign;
        stackAddr = StackMemAllocInternal(*totalSize);
        if (stackAddr == nullptr) {
            return nullptr;
        }
        cjthread->stack.protectAddr = 0;
    } else {
        /* low address--------------------------------high address
        * -----------------------------------------
        * |              |                        |
        * | protect page |      cjthread stack    |
        * |              |                        |
        * ------------------------------------------
        */
        pageSize = SchedulePageSize();
        *totalSize = pageSize + stackSizeAlign;
        addr = (char *)mmap(nullptr, *totalSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (addr == MAP_FAILED) {
            HILOG_ERROR(ERRNO_SCHD_CJTHREAD_ALLOC_FAILED,
                        "cjthread stack mmap failed, size %u, error %d", *totalSize, errno);
            return nullptr;
        }
#if defined (__linux__) || defined(__OHOS__) || defined(__ANDROID__)
        MRT_PRCTL(addr, *totalSize, "cj-stack");
#endif
#ifdef CANGJIE_HWASAN_SUPPORT
        addr = reinterpret_cast<char*>(MapleRuntime::Sanitizer::UntagAddr(reinterpret_cast<uintptr_t>(addr)));
#endif
        // The stack protection area is set to unreadable and non writable
        error = mprotect(addr, pageSize, PROT_NONE);
        if (error) {
            HILOG_ERROR(ERRNO_SCHD_CJTHREAD_ALLOC_FAILED,
                        "cjthread stack mprotect failed, page_size %u, error %d", pageSize, errno);
            munmap(addr, *totalSize);
            return nullptr;
        }
        cjthread->stack.protectAddr = addr;
        stackAddr = addr + pageSize;
    }

#ifdef CANGJIE_HWASAN_SUPPORT
        MapleRuntime::Sanitizer::UntagMemory(reinterpret_cast<void*>(stackAddr), stackSizeAlign);
#endif
    return stackAddr;
}
#endif

#if defined(__linux__) && defined(__x86_64__) && !defined(__OHOS__) && !defined(__ANDROID__)
// Retain moderately grown stable stacks across carrier reuse so growth-heavy
// workloads avoid mprotect(PROT_NONE)+madvise(MADV_DONTNEED) and regrowth
// page faults on every recycle. Default Linux x86_64 coStackSize is 128 KiB,
// so a 256 KiB cap retains one doubling on default stacks (and two on 64 KiB
// stacks) while bounding per-carrier RSS.
constexpr size_t STABLE_STACK_RETAIN_LIMIT = 256UL * 1024;

static size_t StableStackRetainTarget(size_t initial, size_t page)
{
    const size_t alignedLimit = STACK_ADDR_ALIGN_DOWN(STABLE_STACK_RETAIN_LIMIT, page);
    const size_t target = initial > alignedLimit ? initial : alignedLimit;
    return target > CJTHREAD_MAX_STACK_SIZE ? CJTHREAD_MAX_STACK_SIZE : target;
}

// Native frames contain addresses with no relocation metadata. Reserve the
// bounded address range once; growth only changes access permissions below SP.
static char* StableStackAlloc(CJThread* thread, size_t initial, bool protect, size_t* total)
{
    const size_t page = SchedulePageSize();
    if (initial == 0 || initial > CJTHREAD_MAX_STACK_SIZE || initial % page != 0 ||
        CJTHREAD_MAX_STACK_SIZE > SIZE_MAX - page) { return nullptr; }
    const size_t length = CJTHREAD_MAX_STACK_SIZE + page;
    void* mapping = protect ? MAP_FAILED : ReserveStackSlot(thread, length);
    if (mapping == MAP_FAILED) {
        mapping = mmap(nullptr, length, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    }
    if (mapping == MAP_FAILED) { return nullptr; }
    char* top = static_cast<char*>(mapping) + length - initial;
    if (mprotect(top, initial, PROT_READ | PROT_WRITE) != 0) {
        const int failure = errno;
        ReleaseStackRange(thread, mapping, length);
        errno = failure;
        return nullptr;
    }
    thread->stackReservation = static_cast<char*>(mapping);
    thread->stackReservationSize = length;
    thread->stackInitialSize = initial;
    thread->stack.protectAddr = protect ? top - page : nullptr;
    *total = initial + (protect ? page : 0);
    if (!thread->stackSlab) { MRT_PRCTL(mapping, length, "cj-stack"); }
#ifdef CANGJIE_HWASAN_SUPPORT
    MapleRuntime::Sanitizer::UntagMemory(top, initial);
#endif
    return top;
}

// Called only when acquiring an inactive cached carrier, before CJThreadInit.
// Its former logical execution has detached from GC.
static bool StableStackReset(CJThread* thread)
{
    if (thread->stackReservation == nullptr) { return true; }
    const size_t page = SchedulePageSize();
    const size_t retain = StableStackRetainTarget(thread->stackInitialSize, page);
    if (thread->stack.stackSize <= retain) { return true; }
    char* oldTop = thread->stack.stackTopAddr;
    char* top = thread->stack.stackBaseAddr - retain;
    const size_t release = top - oldTop;
    if (mprotect(oldTop, release, PROT_NONE) != 0) { return false; }
    // Discard only inactive pages. Failure to discard does not change validity
    // or permit their use; leave an explicit diagnostic rather than invent RSS.
    if (madvise(oldTop, release, MADV_DONTNEED) != 0) {
        LOG_ERROR(errno, "stable cjthread stack discard failed");
    }
    const bool protect = thread->stack.protectAddr != nullptr;
    thread->stack.stackTopAddr = top;
    thread->stack.stackSize = retain;
    thread->stack.totalSize = retain + (protect ? page : 0);
    thread->stack.protectAddr = protect ? top - page : nullptr;
    thread->stack.stackGuard = top + CJThreadStackReservedFreeze();
    return true;
}

static intptr_t StableStackGrow(CJThread* thread, size_t size)
{
    const size_t page = SchedulePageSize();
    if (size <= thread->stack.stackSize || size > CJTHREAD_MAX_STACK_SIZE || size % page != 0) {
        return -1;
    }
    char* oldTop = thread->stack.stackTopAddr;
    char* top = thread->stack.stackBaseAddr - size;
    const size_t increase = oldTop - top;
    const bool protect = thread->stack.protectAddr != nullptr;
    // The exception path may already have opened the old protection page.
    // Keep it accessible, and open the new one too, without revoking live bytes.
    const size_t extra = protect && thread->stack.stackGuardExpanded ? page : 0;
    char* newlyAccessible = top - extra;
    // Single contiguous reservation; no active page is revoked on failure.
    if (mprotect(newlyAccessible, increase, PROT_READ | PROT_WRITE) != 0) {
        const int failure = errno;
        // A failing permission operation must not leave a usable unpublished tail.
        if (mprotect(newlyAccessible, increase, PROT_NONE) != 0) {
            LOG(RTLOG_FATAL, "stable stack permission rollback failed");
        }
        errno = failure;
        return -1;
    }
#ifdef CANGJIE_HWASAN_SUPPORT
    MapleRuntime::Sanitizer::UntagMemory(newlyAccessible, increase);
#endif
#if defined(CANGJIE_TSAN_SUPPORT)
    MapleRuntime::Sanitizer::TsanCleanShadow(newlyAccessible, increase);
#endif
    thread->stack.stackTopAddr = top;
    thread->stack.stackSize = size;
    thread->stack.totalSize = size + (protect ? SchedulePageSize() : 0);
    thread->stack.protectAddr = protect ? top - SchedulePageSize() : nullptr;
    thread->stack.stackGuard = top + (thread->stack.stackGuardExpanded ? 0 : CJThreadStackReservedFreeze());
    ProtectAddrSet(reinterpret_cast<uintptr_t>(thread->stack.stackGuard));
    return 0; // Capacity grew; every live address stayed unchanged.
}
#endif

/* stackSizeAlign ensures page alignment before passing in */
struct CJThread *CJThreadMemAlloc(struct Schedule *schedule, struct StackAttr *stackAttr)
{
    size_t totalSize;
    char *stackAddr;
    struct CJThread *cjthread;

    // Allocate structure memory and args memory of CJThread.
    cjthread = CJThreadAndArgsMemAlloc();
    if (cjthread == nullptr) {
        return nullptr;
    }
    // for SCHEDULE_EXCLUSIVE cjthread to use osthread
    if (schedule->scheduleType == SCHEDULE_FOREIGN_THREAD || schedule->scheduleType == SCHEDULE_EXCLUSIVE) {
        // should not create new stack when cj thread is created by foreign thread.
        CJThreadStackAttrInit(cjthread, 0, nullptr, stackAttr);
    } else {
        // Allocate stack memeory of CJThread.
#if defined(__linux__) && defined(__x86_64__) && !defined(__OHOS__) && !defined(__ANDROID__)
        if (stackAttr->stackGrow) {
            stackAddr = StableStackAlloc(cjthread, stackAttr->stackSizeAlign,
                                         schedule->schdCJThread.stackProtect, &totalSize);
        } else
#endif
        {
            stackAddr = CJThreadStackMemAlloc(schedule, cjthread, stackAttr->stackSizeAlign, &totalSize);
        }
        if (stackAddr == nullptr) {
            cjthread->uncoloredRootLock.~CarrierLock();
            free(cjthread);
            return nullptr;
        }
        // Init cjthread stack attributes.
        CJThreadStackAttrInit(cjthread, totalSize, stackAddr, stackAttr);
    }

    // Initializes the global management linked list node for the cjthread that newly
    // applies for memory.
    DulinkInit(&(cjthread->allCJThreadDulink));
    DulinkInit(&(cjthread->cjSingleModeThreadDulink));

    return cjthread;
}

static MRT_INLINE bool ResetCachedStack(CJThread* newCJThread)
{
    // Freelist reuse keeps the dead cjthread's stack fields and CJThreadInit below does
    // not reinitialize them, so this is the one point every reused stack passes through,
    // no matter which entry path will run the task. A guard away from its birth value
    // means the expand/recover bookkeeping broke somewhere: below birth (the known
    // producer is an unrecovered stack-overflow expansion) the next task starts with
    // reduced or no overflow headroom; above birth a recover ran unpaired and the
    // threshold sits inside the reserved area. Either way, fail closed: running a task
    // on broken guard accounting turns this diagnosable state into a wild crash later,
    // and repairing the pointer here would erase the only evidence while leaving the
    // page protection out of sync.
    if (newCJThread->stack.stackTopAddr != nullptr) {
        char *birthGuard = newCJThread->stack.stackTopAddr + CJThreadStackReservedFreeze();
        if (newCJThread->stack.stackGuard != birthGuard) {
            LOG(RTLOG_FATAL,
                "reused cjthread stack guard at %p, not its birth value %p (reserved %zu)",
                newCJThread->stack.stackGuard, birthGuard,
                static_cast<size_t>(CJThreadStackReservedFreeze()));
        }
        // A guard back at its birth value means the expansion was recovered, so the
        // transition state must be back at its birth value too. Restoring it here rather
        // than trusting the pair discipline keeps a stack whose expansion was unpaired
        // from refusing the first legitimate expand of its next task.
        newCJThread->stack.stackGuardExpanded = false;
#if defined(__linux__) && defined(__x86_64__) && !defined(__OHOS__) && !defined(__ANDROID__)
        if (!StableStackReset(newCJThread)) {
            // Not published or running: destroy the failed cached carrier once.
            ScheduleAllCJThreadListRemove(newCJThread);
            CJThreadMemFree(newCJThread);
            return false;
        }
#endif
    }
    return true;
}

static CJThread* AllocateThread(Schedule* schedule, ArgAttr* argAttr, StackAttr* stackAttr,
                                CJThreadBuf coBuf, CJThreadCreateSource createSource, Processor* local)
{
    int error;
    struct CJThread *newCJThread = nullptr;
    struct ScheduleCJThread *scheduleCJThread = &(schedule->schdCJThread);
    bool addToList = false;

    if (stackAttr->stackSizeAlign == schedule->schdCJThread.stackSize && coBuf == LOCAL_BUF) {
        newCJThread = ProcessorFreelistGet(local);
    } else if (stackAttr->stackSizeAlign == schedule->schdCJThread.stackSize && coBuf == GLOBAL_BUF) {
        newCJThread = ScheduleGfreelistGet(&scheduleCJThread->gfreelist);
    }
    if (newCJThread != nullptr && !ResetCachedStack(newCJThread)) {
        newCJThread = nullptr;
    }
    if (newCJThread == nullptr) {
        newCJThread = CJThreadMemAlloc(schedule, stackAttr);
        addToList = (coBuf != NO_BUF) ? true : false;
    }
    if (newCJThread == nullptr) {
        HILOG_ERROR(errno, "cjthread memory alloc failed");
        return nullptr;
    }

    newCJThread->schedule = schedule;

    {
        // This path also receives cancelled tasks with still-visible roots.
        std::lock_guard<MapleRuntime::CarrierLock> lock(newCJThread->uncoloredRootLock);
        error = CJThreadInit(newCJThread, argAttr);
    }
    if (error) {
        HILOG_ERROR(error, "cjthread init failed");
        CJThreadFree(newCJThread, coBuf);
        return nullptr;
    }

    if (coBuf == NO_BUF) {
        newCJThread->id = 0;
        newCJThread->isCJThread0 = true;
    } else {
        newCJThread->id = CJTHREAD_INIT_ID;
        newCJThread->isCJThread0 = false;
        // co_buf is used to determine whether cjthread0 is used. cjthread0 is not put
        // in the list.
        if (addToList) {
            if (ScheduleAllCJThreadListAdd(newCJThread, createSource) != 0) {
                CJThreadMemFree(newCJThread);
                return nullptr;
            }
        }
    }
    return newCJThread;
}

struct CJThread *CJThreadAlloc(struct Schedule *schedule, struct ArgAttr *argAttr,
                               struct StackAttr *stackAttr, CJThreadBuf coBuf,
                               CJThreadCreateSource createSource)
{
    return AllocateThread(schedule, argAttr, stackAttr, coBuf, createSource,
                          coBuf == LOCAL_BUF ? ProcessorGet() : nullptr);
}

/* CJThreadMexit */
void *CJThreadMexit(struct CJThread *delCJThread)
{
    unsigned long long cjthreadId = delCJThread->id;
#ifdef __OHOS__
    TRACE_FINISH_ASYNC(TRACE_CJTHREAD_EXEC, cjthreadId);
    TRACE_START_ASYNC(TRACE_CJTHREAD_EXIT, cjthreadId);
#elif defined (__ANDROID__)
    TRACE_FINISH();
    // Bind the prvalue to a named local so the CString outlives the full-expression;
    // Str()'s returned pointer then stays valid for the synchronous ATrace_beginSection() call.
    MapleRuntime::CString traceInfo = MapleRuntime::TraceInfoFormat(TRACE_CJTHREAD_EXIT, cjthreadId);
    TRACE_START(traceInfo.Str());
#endif
    struct Schedule *schedule = delCJThread->schedule;
    struct ScheduleCJThread *scheduleCJThread = &schedule->schdCJThread;
#ifdef CANGJIE_ASAN_SUPPORT
    MapleRuntime::Sanitizer::AsanEndSwitchThreadContext(CJThreadGet());
#endif

    {
        std::lock_guard<MapleRuntime::CarrierLock> lock(delCJThread->uncoloredRootLock);
        delCJThread->argStart = nullptr;
        __atomic_store_n(&delCJThread->uncoloredRootColor, 0, __ATOMIC_RELEASE);
    }
    atomic_store_explicit(&delCJThread->state, CJTHREAD_IDLE, std::memory_order_relaxed);
    CJThreadKeysClean(delCJThread);
#if defined(TLS_COMMON_DYNAMIC) && !defined(CANGJIE_TSAN_SUPPORT) && !defined(__OHOS__) && !defined(__ANDROID__)
    // Only normal exit puts a carrier in the recent slot. Finish all root
    // visits and key destructors before handing ownership to the dispatcher.
    if (schedule->scheduleType == SCHEDULE_DEFAULT && !g_scheduleManager.trace.openType &&
        delCJThread->mutator == nullptr && HasDefaultStack(delCJThread, scheduleCJThread)) {
        ProcessorScheduleAfterExit(delCJThread);
        return nullptr;
    }
#endif
    // Non-default scheduler waits for CJThreadNum == 0 on exit to ensure normal execution
    // of CJThreadFree
    CJThreadFree(delCJThread, true);
    if (schedule->scheduleType != SCHEDULE_DEFAULT) {
        atomic_fetch_sub(&scheduleCJThread->cjthreadNum, 1ULL);
    }
    
#ifdef __OHOS__
    TRACE_FINISH_ASYNC(TRACE_CJTHREAD_EXIT, cjthreadId);
#elif defined (__ANDROID__)
    TRACE_FINISH();
#else
    (void)cjthreadId;
#endif
    // The special stackid of the event is set through hardcode.
    if (g_scheduleManager.trace.openType && (g_scheduleManager.trace.openType & TRACE_EV_CJTHREAD_END)) {
        ScheduleTraceEventOrigin(TRACE_EV_CJTHREAD_END, -1, nullptr, 1, SpecialStackId::CJTHREAD_EXIT);
    }
    // This function does not return, get the next cjthread run
    ProcessorSchedule();

    return nullptr;
}

MRT_STATIC_INLINE void CJThreadExit(void)
{
#ifdef CANGJIE_ASAN_SUPPORT
    MapleRuntime::Sanitizer::AsanStartSwitchThreadContext(CJThreadGet(), ThreadGet()->cjthread0);
#endif
    CJThreadMcallNosave(reinterpret_cast<void *>(CJThreadMexit), CJThreadAddr());
}

void *CJThreadEntry(struct CJThread *cjthread)
{
#ifdef __OHOS__
    PushUIThreadStackTop(GetThreadStackTop());
#endif
    // execute cjtrhead task
    cjthread->func(cjthread->argStart, cjthread->argSize);
#ifdef __OHOS__
    PopUIThreadStackTop();
#endif
    // cjthread exit. Switch cjthread to cjthread0, release cjthread and switch the next
    CJThreadExit();

    // Shouldn't be done here
    return nullptr;
}

#if defined(__OHOS__)
unsigned long long GetThreadStackTop()
{
    Schedule* schedule = ScheduleGet();
    if (schedule == nullptr || schedule->scheduleType != SCHEDULE_UI_THREAD) {
        return 0;
    }
    Thread* thread = ThreadGet();
    if (thread == nullptr) {
        return 0;
    }
#if defined(__aarch64__)
    return thread->context.sp;
#elif defined(__x86_64__)
    return thread->context.rsp;
#else
    return 0;
#endif
}

unsigned long long GetUIThreadStackTop()
{
    bool runtimeFinished = MapleRuntime::MRT_CheckRuntimeFinished();
    if (runtimeFinished) {
        return 0;
    }
    Schedule* schedule = ScheduleGet();
    if (schedule == nullptr || schedule->scheduleType != SCHEDULE_UI_THREAD) {
        return 0;
    }
    CJThread* cjthread = CJThreadGet();
    if (cjthread == nullptr || cjthread->threadStackTopList.size() == 0) {
        return 0;
    }
    unsigned long long res = cjthread->threadStackTopList.back();
    return res;
}

void PopUIThreadStackTop()
{
    bool runtimeFinished = MapleRuntime::MRT_CheckRuntimeFinished();
    if (runtimeFinished) {
        return;
    }
    Schedule* schedule = ScheduleGet();
    if (schedule == nullptr || schedule->scheduleType != SCHEDULE_UI_THREAD) {
        return;
    }
    CJThread* cjthread = CJThreadGet();
    if (cjthread == nullptr || cjthread->threadStackTopList.size() == 0) {
        return;
    }
    cjthread->threadStackTopList.pop_back();
}

void PushUIThreadStackTop(unsigned long long stackTop)
{
    bool runtimeFinished = MapleRuntime::MRT_CheckRuntimeFinished();
    if (runtimeFinished) {
        return;
    }
    Schedule* schedule = ScheduleGet();
    if (schedule == nullptr || schedule->scheduleType != SCHEDULE_UI_THREAD) {
        return;
    }
    CJThread* cjthread = CJThreadGet();
    if (cjthread == nullptr) {
        return;
    }
    cjthread->threadStackTopList.push_back(stackTop);
}
#endif

/* Creating a cjthread directly from C side without going through Cangjie requires initializing the mutator */
void *CJThreadEntryInitMutator(struct CJThread *cjthread)
{
    SchdCJThreadHookFunc hook_func;

    // mutator need to be initialized before running the cjthread task
    hook_func = g_scheduleManager.schdCJThreadHook[SCHD_CREATE_MUTATOR];
    if (hook_func != nullptr) {
        hook_func();
    }

    // execute cjtrhead task
    cjthread->func(cjthread->argStart, cjthread->argSize);

    hook_func = g_scheduleManager.schdCJThreadHook[SCHD_DESTROY_MUTATOR];
    if (hook_func != nullptr) {
        hook_func();
    }

    CJThreadExit();

    return nullptr;
}

#ifdef MRT_WINDOWS
/*
 * Initializes the GS register. gsStackLow and gsStackDeallocation are initialized to 0,
 * indicating that stack overflow check of Windows is disabled.
 */
static void GsStackContextInit(struct CJThread *newCJThread)
{
    newCJThread->context.gsStackHigh = (unsigned long long)newCJThread->stack.stackBaseAddr;
    newCJThread->context.gsStackLow = 0;
    newCJThread->context.gsStackDeallocation = 0;
}
#endif

/* Generate the context of cjthread. */
MRT_STATIC_INLINE void CJThreadMake(const struct CJThreadAttrInner *attr,
                                    CJThreadFunc func, struct CJThread *newCJThread)
{
    MapleRuntime::MutatorManager::ConstructMutator(newCJThread);
    newCJThread->func = func;
    newCJThread->context = {};

    // foreign thread schedule do not create new stack and not need to init cjthread context.
    if (newCJThread->schedule->scheduleType == SCHEDULE_FOREIGN_THREAD ||
        newCJThread->schedule->scheduleType == SCHEDULE_EXCLUSIVE) {
        return;
    }
    if (attr != nullptr && attr->cjFromC) {
        CJThreadContextInit(&newCJThread->context, reinterpret_cast<void *>(CJThreadEntryInitMutator),
                            newCJThread->stack.cjthreadStackBaseAddr);
    } else {
        // Initialize the SP, PC, and floating-point environments. Note that rbp must be set
        // to 0 in x86 and lr must be set to 0 in ARM64.
        CJThreadContextInit(&newCJThread->context, reinterpret_cast<void *>(CJThreadEntry),
                            newCJThread->stack.cjthreadStackBaseAddr);
    }
#ifdef MRT_WINDOWS
    GsStackContextInit(newCJThread);
#endif
}

/* The floating-point environment of cjthread0 is initialized only once. */
void CJThread0Make(struct CJThread *cjthread0)
{
    // foreign thread schedule do not create new stack and not need to init cjthread context.
    if (cjthread0->schedule->scheduleType == SCHEDULE_FOREIGN_THREAD ||
        cjthread0->schedule->scheduleType == SCHEDULE_EXCLUSIVE) {
        return;
    }
    CJThreadContextInit(&cjthread0->context, nullptr, cjthread0->stack.cjthreadStackBaseAddr);
#ifdef MRT_WINDOWS
    GsStackContextInit(cjthread0);
#endif
}

void CJThreadAttrInit(struct CJThreadAttr *attrUser)
{
    struct CJThreadAttrInner *attr = reinterpret_cast<struct CJThreadAttrInner *>(attrUser);

    if (attrUser == nullptr) {
        return;
    }

    attr->stackSize = 0;
    attr->named = false;

    attr->cjFromC = false;
    attr->hasSpecificData = false;
}

int CJThreadAttrNameSet(struct CJThreadAttr *attrUser, const char *name)
{
    struct CJThreadAttrInner *attr = reinterpret_cast<struct CJThreadAttrInner *>(attrUser);
    int ret;

    if (attrUser == nullptr || name == nullptr) {
        return ERRNO_SCHD_CJTHREAD_ARG_INVALID;
    }

    ret = strcpy_s(attr->name, CJTHREAD_NAME_SIZE, name);
    if (ret != 0) {
        return ret;
    }
    attr->named = true;
    return 0;
}

void CJThreadAttrStackSizeSet(struct CJThreadAttr *attrUser, unsigned int size)
{
    struct CJThreadAttrInner *attr = reinterpret_cast<struct CJThreadAttrInner *>(attrUser);
    if (attrUser == nullptr) {
        return;
    }
    attr->stackSize = size;
}

void CJThreadAttrCjFromCSet(struct CJThreadAttr *attrUser, bool flag)
{
    struct CJThreadAttrInner *attr = reinterpret_cast<struct CJThreadAttrInner *>(attrUser);
    if (attrUser == nullptr) {
        return;
    }
    attr->cjFromC = flag;
}

/* Set the relevant parameters of the cjthread local variable. */
int CJThreadAttrSpecificSet(struct CJThreadAttr *attrUser, unsigned int num,
                            struct CJThreadSpecificDataInner *data)
{
    struct CJThreadAttrInner *attr = reinterpret_cast<struct CJThreadAttrInner *>(attrUser);
    if (num > CJTHREAD_KEYS_MAX) {
        return ERRNO_SCHD_CJTHREAD_ARG_INVALID;
    }
    if (num == 0) {
        return 0;
    }
    if (attrUser == nullptr || data == nullptr) {
        return ERRNO_SCHD_CJTHREAD_ARG_INVALID;
    }
    int res = memset_s(attr->specificData, CJTHREAD_KEYS_MAX * sizeof(void *), 0,
                       CJTHREAD_KEYS_MAX * sizeof(void *));
    if (res != 0) {
        return res;
    }
    for (unsigned int i = 0; i < num; ++i) {
        if (data[i].key >= CJTHREAD_KEYS_MAX) {
            return ERRNO_SCHD_CJTHREAD_ARG_INVALID;
        }
        attr->specificData[data[i].key] = data[i].value;
    }
    attr->hasSpecificData = true;
    return 0;
}

MRT_STATIC_INLINE int CJThreadAttrCheck(const struct CJThreadAttrInner *attr, CJThreadFunc func,
                                        const void *argStart, unsigned int argSize)
{
    if (func == nullptr) {
        HILOG_ERROR(ERRNO_SCHD_CJTHREAD_ARG_INVALID, "CJThreadFunc is nullptr");
        return ERRNO_SCHD_CJTHREAD_ARG_INVALID;
    }
    if ((argStart != nullptr && argSize == 0) || (argStart == nullptr && argSize != 0)) {
        HILOG_ERROR(ERRNO_SCHD_CJTHREAD_ARG_INVALID, "argStart is %s, size is %d",
                    argStart == nullptr ? "nullptr" : "not nullptr", argSize);
        return ERRNO_SCHD_CJTHREAD_ARG_INVALID;
    }

    if (attr != nullptr) {
        if (attr->stackSize > CJTHREAD_MAX_STACK_SIZE) {
            HILOG_ERROR(ERRNO_SCHD_CJTHREAD_STACK_SIZE_INVALID, "attr stack size is %lu, max is %lu",
                        attr->stackSize, CJTHREAD_MAX_STACK_SIZE);
            return ERRNO_SCHD_CJTHREAD_STACK_SIZE_INVALID;
        }
    }

    if (argSize > COARGS_SIZE_MAX) {
        HILOG_ERROR(ERRNO_SCHD_CJTHREAD_ARG_INVALID, "argSize is %u, max is %u",
                    argSize, static_cast<unsigned int>(COARGS_SIZE_MAX));
        return ERRNO_SCHD_CJTHREAD_ARG_INVALID;
    }
    return 0;
}

/* Set local variables in cjthread through attr. */
MRT_STATIC_INLINE void CJThreadNewSetLocalData(struct CJThread *cjthread, const struct CJThreadAttrInner *attr)
{
    if (attr == nullptr || attr->hasSpecificData == false) {
        return;
    }
    (void)memcpy_s(cjthread->localData, CJTHREAD_KEYS_MAX * sizeof(void *),
                   attr->specificData, CJTHREAD_KEYS_MAX * sizeof(void *));
}

/* Set stack info in cjthread through attr. */
MRT_INLINE static void CJThreadNewSetAttr(const struct CJThreadAttrInner *attr,
                                          struct ScheduleCJThread *scheduleCJThread,
                                          struct StackAttr *stackAttr)
{
    stackAttr->stackSizeAlign = scheduleCJThread->stackSize;
    stackAttr->stackGrow = scheduleCJThread->stackGrow;
    if (attr != nullptr) {
        if (attr->stackSize != 0) {
            // stacksize page alignment
            stackAttr->stackSizeAlign = STACK_ADDR_ALIGN_UP(attr->stackSize, SchedulePageSize());
        }
    }
}

static Processor* LocalProcessor(const Schedule* schedule)
{
#ifdef TLS_COMMON_DYNAMIC
    const uintptr_t* tls = g_getTlsFunc();
    auto* current = reinterpret_cast<CJThread*>(tls[CJTHREAD_OFFSET]);
    auto* bound = reinterpret_cast<Schedule*>(tls[SCHEDULE_OFFSET]);
#else
    auto* current = CJThreadGet();
    auto* bound = ScheduleGet();
#endif
    if (bound != schedule || current == nullptr || current->thread == nullptr) { return nullptr; }
    return static_cast<Processor*>(current->thread->processor);
}

struct CJThread* CJThreadBuild(ScheduleHandle schedule, const struct CJThreadAttr *attrUser, CJThreadFunc func,
                               const void *argStart, unsigned int argSize, CJThreadCreateSource createSource, uintptr_t rootColor)
{
    struct StackAttr stackAttr;
    struct CJThread *newCJThread;
    struct Schedule *targetSchedule = (struct Schedule *)schedule;
    struct ArgAttr argAttr;
    struct ScheduleCJThread *scheduleCJThread;
    const struct CJThreadAttrInner *attr = reinterpret_cast<const struct CJThreadAttrInner *>(attrUser);

    argAttr.argStart = argStart;
    argAttr.argSize = argSize;
    argAttr.rootColor = rootColor;
    if (targetSchedule == nullptr || (targetSchedule->scheduleType != SCHEDULE_DEFAULT &&
                                   targetSchedule->state == SCHEDULE_WAITING)) {
        HILOG_ERROR(ERRNO_SCHD_INVALID, "can't new cjthread because schedule state is waiting");
        return nullptr;
    }
    scheduleCJThread = &targetSchedule->schdCJThread;
    if (CJThreadAttrCheck(attr, func, argStart, argSize) != 0) {
        return nullptr;
    }

    // Set stack info in cjthread through attr or default value
    CJThreadNewSetAttr(attr, scheduleCJThread, &stackAttr);
    // Method of obtaining the cjthread control block
    auto* local = LocalProcessor(targetSchedule);
    CJThreadBuf buf = local != nullptr ? LOCAL_BUF : GLOBAL_BUF;

    // scheduleCJThread increases by 1. The count is calculated when the cjthread upper limit
    // exists. The count is mandatory for a non-default scheduler. The count is used to
    // determine whether a cjthread is being executed when the scheduler exits.
    if (targetSchedule->scheduleType != SCHEDULE_DEFAULT) {
        atomic_fetch_add(&scheduleCJThread->cjthreadNum, 1ULL);
    }
    newCJThread = AllocateThread(targetSchedule, &argAttr, &stackAttr, buf, createSource, local);
    if (newCJThread == nullptr) {
        if (targetSchedule->scheduleType != SCHEDULE_DEFAULT) {
            atomic_fetch_sub(&scheduleCJThread->cjthreadNum, 1ULL);
        }
        return nullptr;
    }

    CJThreadNewSetLocalData(newCJThread, attr);

#if defined(CANGJIE_TSAN_SUPPORT)
    // No-stack cjthreads have no shadow to clean and no per-stack slot to hold a race
    // state, so as of this skip their TSAN tracking is forgone. Whether that stays the
    // accepted semantics — together with initialize ordering and proc-state teardown —
    // is the TSAN lifecycle work's to rule. Deletion stays balanced either way: a
    // freed foreign cjthread hands compiler-rt a null state, which it ignores, and an
    // exclusive one is freed without touching the state hooks at all.
    if (newCJThread->stack.stackTopAddr != nullptr) {
        MapleRuntime::Sanitizer::TsanNewRaceState(newCJThread, CJThreadGet(), __builtin_return_address(0));
        MapleRuntime::Sanitizer::TsanCleanShadow(newCJThread->stack.stackTopAddr, newCJThread->stack.totalSize);
    }
#endif

    CJThreadMake(attr, func, newCJThread);

    atomic_store_explicit(&newCJThread->state, CJTHREAD_READY, std::memory_order_relaxed);

    return newCJThread;
}

void ExclusiveExecutor(struct Thread* thread, struct CJThread* newCJThread)
{
    // Save old scheduler and processor before switching
    struct Schedule* newSchedule = newCJThread->schedule;
    thread->cjthread = newCJThread;
    newCJThread->thread = thread;
    // Temporarily switch thread->processor to EXCLUSIVE processor for timer wake to work
    struct Processor* exclusiveProcessor = &newSchedule->schdProcessor.processorGroup[0];
    thread->processor = exclusiveProcessor;
    // Switch to new scheduler
    ScheduleSet(newSchedule);
    CJThreadSet(newCJThread);
    MapleRuntime::ThreadLocal::SetProtectAddr(nullptr);
    uintptr_t threadData = MapleRuntime::MRT_GetThreadLocalData();
    MapleRuntime::ThreadLocalData* tlData = reinterpret_cast<MapleRuntime::ThreadLocalData*>(threadData);
    tlData->cjthread = reinterpret_cast<uint8_t*>(newCJThread);
    MapleRuntime::Mutator* mutator = newCJThread->mutator;
    tlData->SetMutatorForDispatch(mutator);
    mutator->PreparedToRun(tlData);
#if defined(__ANDROID__)
    MapleRuntime::CString traceInfo = MapleRuntime::TraceInfoFormat(TRACE_CJTHREAD_EXEC, CJThreadGetId(newCJThread));
    TRACE_START(traceInfo.Str());
#endif
    newCJThread->func(newCJThread->argStart, newCJThread->argSize);
    return;
}

// Called from ExclusiveScope.S assembly to avoid hardcoding of thread context offset,
//  which differs across platforms due to sizeof(sem_t)
void* ExclusiveGetThreadContext(struct Thread* thread)
{
    if (thread == nullptr) {
        LOG(RTLOG_ERROR, "ExclusiveGetThreadContext received null thread.");
        return nullptr;
    }
    return static_cast<void*>(&thread->context);
}

int IsExclusiveCJThread(struct CJThread* cjthread)
{
    if (cjthread == nullptr || cjthread->schedule == nullptr) {
        return 0;
    }
    return cjthread->schedule->scheduleType == SCHEDULE_EXCLUSIVE ? 1 : 0;
}

// ExclusiveRestore restore from exclusive cjthread
void ExclusiveRestore(struct CJThread* oldCJThread, struct Thread* thread,
                      struct CJThread* newCJThread, struct Processor* oldProcessor)
{
    if (oldCJThread == nullptr || thread == nullptr || newCJThread == nullptr || oldProcessor == nullptr) {
        LOG(RTLOG_ERROR, "ExclusiveRestore received null parameter. oldCJThread=%p, thread=%p, newCJThread=%p, oldProcessor=%p",
            oldCJThread, thread, newCJThread, oldProcessor);
        return;
    }

    struct Schedule* oldSchedule = oldCJThread->schedule;
    struct Schedule* newSchedule = newCJThread->schedule;

    if (oldSchedule == nullptr || newSchedule == nullptr) {
        LOG(RTLOG_ERROR, "ExclusiveRestore: invalid schedule detected. oldSchedule=%p, newSchedule=%p",
            oldSchedule, newSchedule);
        return;
    }

    // Get saved values
    uintptr_t threadData = MapleRuntime::MRT_GetThreadLocalData();
    MapleRuntime::ThreadLocalData* tlData = reinterpret_cast<MapleRuntime::ThreadLocalData*>(threadData);

    // Restore thread's original processor (passed from assembly)
    thread->processor = oldProcessor;
    oldProcessor->thread = thread;

    // Restore TLS
    ScheduleSet(oldSchedule);
    CJThreadSet(oldCJThread);

    // Restore thread data
    thread->cjthread = oldCJThread;
    tlData->SetMutator(oldCJThread->mutator);
    ProtectAddrSet(reinterpret_cast<uintptr_t>(oldCJThread->stack.stackGuard));

#if defined(__ANDROID__)
    TRACE_FINISH();
    MapleRuntime::CString traceInfo = MapleRuntime::TraceInfoFormat(TRACE_CJTHREAD_EXIT, CJThreadGetId(newCJThread));
    TRACE_START(traceInfo.Str());
#endif
    // Free cjthread and scheduler
    ScheduleAllCJThreadListRemove(newCJThread);
    newCJThread->uncoloredRootLock.~CarrierLock();
    free(newCJThread);
    ExclusiveScheduleFree(newSchedule);
#if defined(__ANDROID__)
    TRACE_FINISH();
#endif
}

CJThreadHandle ExclusiveCJThreadNew(CJThreadFunc func,
                                    const void *argStart, unsigned int argSize, uintptr_t rootColor)
{
    struct StackAttr stackAttr;
    stackAttr.stackGrow = false;
    
    struct ArgAttr argAttr;
    argAttr.argStart = argStart;
    argAttr.argSize = argSize;
    argAttr.rootColor = rootColor;

    // Use CreateSubSchedulerAndInit to properly initialize the exclusive scheduler
    auto runtime = reinterpret_cast<MapleRuntime::CangjieRuntime*>(&MapleRuntime::Runtime::Current());
    ScheduleHandle scheduler = runtime->CreateSubSchedulerAndInit(SCHEDULE_EXCLUSIVE);
    if (scheduler == nullptr) {
        HILOG_ERROR(errno, "failed to create exclusive scheduler");
        return nullptr;
    }
    
    // Set scheduler state to RUNNING to allow timer wake to work
    struct Schedule* schedule = reinterpret_cast<struct Schedule*>(scheduler);
    schedule->state = SCHEDULE_RUNNING;

    CJThreadHandle newCJThread = CJThreadNew(scheduler, nullptr, func, argStart, argSize, CJTHREAD_CREATE_SOURCE_DEFAULT, rootColor);
    if (newCJThread == nullptr) {
        LOG(RTLOG_FATAL, "failed to create exclusive cjthread");
    }
    return newCJThread;
}

#if defined(TLS_COMMON_DYNAMIC) && !defined(CANGJIE_TSAN_SUPPORT) && !defined(__OHOS__) && !defined(__ANDROID__)
// A local default spawn has no custom stack or local data to install.
static MRT_INLINE CJThread* TryReuseThread(CJThread* current, const void* argStart, uintptr_t rootColor,
                                           CJThreadFunc func)
{
    if (!current || !current->thread) { return nullptr; }
    auto* processor = static_cast<Processor*>(current->thread->processor);
    if (!processor) { return nullptr; }
    auto* task = processor->freelist.TakeRecent();
    if (!task || !ResetCachedStack(task)) { return nullptr; }

    // CJThreadMexit cleared the guard under the visitor lock. No visitor can
    // access the argument block until CJThreadInit release-publishes its color.
    ArgAttr args{argStart, COARGS_SIZE_MAX, rootColor};
    // The fixed-size memmove has no fallible memcpy_s path.
    CJThreadInit(task, &args);
    task->id = CJTHREAD_INIT_ID;
    CJThreadMake(nullptr, func, task);
    task->state.store(CJTHREAD_READY, std::memory_order_relaxed);
    return task;
}
#endif

// Keep the common empty slot inline. The reschedule path appends a
// displaced task without replacing the newly published one.
static MRT_INLINE int EnqueueNext(Processor* local, CJThread* task)
{
    auto* displaced = local->cjthreadNext.exchange(task);
    return displaced == nullptr ? 0 : ProcessorEnqueue(local, displaced, true);
}

static MRT_INLINE void WakeAfterEnqueue(Schedule* schedule)
{
    // Pair publication with the searcher's final recheck, as in TryReserveSearcher.
    if (schedule->scheduleType != SCHEDULE_DEFAULT || schedule->schdThread.searchingNum.load() == 0) {
        ProcessorWake(schedule, nullptr);
    }
}

/* Copy diagnostic metadata into the child before publishing it. */
CJThreadHandle CJThreadNewWithCreator(ScheduleHandle schedule, const struct CJThreadAttr *attrUser, CJThreadFunc func,
                                     const void *argStart, unsigned int argSize, CJThreadCreateSource createSource,
                                     uintptr_t rootColor, const MapleRuntime::CreatorFrameInfo& creator)
{
    if (schedule == nullptr) {
        LOG_ERROR(ERRNO_SCHD_INVALID, "schedule null invalid");
        return nullptr;
    }
    auto* tls = MapleRuntime::ThreadLocal::GetThreadLocalData();
    unsigned long long cjthreadId = NextThreadId(tls);
#ifdef __OHOS__
    TRACE_START_ASYNC(TRACE_CJTHREAD_NEW, cjthreadId);
#elif defined(__ANDROID__)
    MapleRuntime::CString traceInfo = MapleRuntime::TraceInfoFormat(TRACE_CJTHREAD_NEW, cjthreadId);
    TRACE_START(traceInfo.Str());
#endif
    int error = 0;
    struct Schedule *targetSchedule = (struct Schedule *)schedule;
    struct ScheduleCJThread *scheduleCJThread = &targetSchedule->schdCJThread;
    CJThread* current = nullptr;
    CJThread* newCJThread = nullptr;
#if defined(TLS_COMMON_DYNAMIC) && !defined(CANGJIE_TSAN_SUPPORT) && !defined(__OHOS__) && !defined(__ANDROID__)
    if (targetSchedule->scheduleType == SCHEDULE_DEFAULT && attrUser == nullptr && func != nullptr &&
        argStart != nullptr && argSize == COARGS_SIZE_MAX && createSource == CJTHREAD_CREATE_SOURCE_DEFAULT &&
        tls->isCJProcessor && reinterpret_cast<Schedule*>(tls->schedule) == targetSchedule) {
        current = reinterpret_cast<CJThread*>(tls->cjthread);
        newCJThread = TryReuseThread(current, argStart, rootColor, func);
    }
#endif
    if (UNLIKELY(newCJThread == nullptr)) {
        current = nullptr;
        newCJThread = CJThreadBuild(schedule, attrUser, func, argStart, argSize, createSource, rootColor);
    }
    if (newCJThread == nullptr) {
        HILOG_ERROR(ERRNO_SCHD_CJTHREAD_NULL, "build cjthread failed");
        return nullptr;
    }
    CJThreadSetId(newCJThread, cjthreadId);
    newCJThread->creatorFrame = creator;
#ifdef __OHOS__
    TRACE_FINISH_ASYNC(TRACE_CJTHREAD_NEW, cjthreadId);
#elif defined(__ANDROID__)
    TRACE_FINISH();
#endif
    // The spawning task survives a safepoint but can migrate. Reload its
    // binding after ConstructMutator before accessing the local queue.
    auto* owner = current && current->thread ? static_cast<Processor*>(current->thread->processor) : nullptr;
    if (LIKELY(owner != nullptr && owner->schedule == targetSchedule)) {
        error = EnqueueNext(owner, newCJThread);
    } else if (targetSchedule->scheduleType == SCHEDULE_UI_THREAD &&
        g_scheduleManager.postTaskFunc != nullptr) {
        error = AddToCJSingleModeThreadList(newCJThread);
    } else if (targetSchedule->scheduleType == SCHEDULE_EXCLUSIVE) {
        // Exclusive cjthread will not be written into the scheduler's scheduling queue.
        error = 0;
    } else if (auto* local = LocalProcessor(targetSchedule)) {
        // Re-read after construction, which may have crossed a safepoint.
        error = ProcessorEnqueue(local, newCJThread);
    } else {
        error = EnqueueGlobal(newCJThread);
    }
    if (error) {
        atomic_store_explicit(&newCJThread->state, CJTHREAD_IDLE, std::memory_order_relaxed);
        CJThreadFree(newCJThread, true);
        if (targetSchedule->scheduleType != SCHEDULE_DEFAULT) {
            atomic_fetch_sub(&scheduleCJThread->cjthreadNum, 1ULL);
        }
        HILOG_ERROR(error, "cjthread add to running queue failed");
        return nullptr;
    }

    if (g_scheduleManager.trace.openType && (g_scheduleManager.trace.openType & TRACE_EV_CJTHREAD_CREATE)) {
        ScheduleTraceEventOrigin(TRACE_EV_CJTHREAD_CREATE, TRACE_STACK_10, nullptr, 1, cjthreadId);
    }

    if (targetSchedule->scheduleType == SCHEDULE_UI_THREAD &&
        g_scheduleManager.postTaskFunc != nullptr) {
        return newCJThread;
    }
    
    WakeAfterEnqueue(targetSchedule);
    return newCJThread;
}

CJThreadHandle CJThreadNew(ScheduleHandle schedule, const struct CJThreadAttr *attrUser, CJThreadFunc func,
                           const void *argStart, unsigned int argSize, CJThreadCreateSource createSource, uintptr_t rootColor)
{
    return CJThreadNewWithCreator(schedule, attrUser, func, argStart, argSize, createSource, rootColor, {});
}

/* Submit tasks from an external thread to the scheduling framework. */
CJThreadHandle CJThreadNewToSchedule(ScheduleHandle schedule, const struct CJThreadAttr *attr,
                                     CJThreadFunc func, const void *argStart, unsigned int argSize,
                                     CJThreadCreateSource createSource, uintptr_t rootColor)
{
    if (schedule == nullptr) {
        LOG_ERROR(ERRNO_SCHD_INVALID, "schedule null invalid");
        return nullptr;
    }
    return CJThreadNew(schedule, attr, func, argStart, argSize, createSource, rootColor);
}

CJThreadHandle CJThreadNewToDefault(const struct CJThreadAttr *attr, CJThreadFunc func,
                                    const void *argStart, unsigned int argSize)
{
    if (g_scheduleManager.defaultSchedule == nullptr) {
        LOG_ERROR(ERRNO_SCHD_INVALID, "schedule null invalid");
        return nullptr;
    }
    return CJThreadNew(g_scheduleManager.defaultSchedule, attr, func, argStart, argSize);
}

/* Hook registered externally with the scheduling framework. */
int CJThreadSchdHookRegister(SchdCJThreadHookFunc func, CJThreadSchdHook type)
{
    struct Schedule *schedule;

    if (type >= SCHD_HOOK_BUTT) {
        return ERRNO_SCHD_HOOK_INVLAID;
    }
    schedule = ScheduleGet();
    if (schedule == nullptr) {
        return ERRNO_SCHD_UNINITED;
    }
    if (schedule->state != SCHEDULE_INIT) {
        return ERRNO_SCHD_IS_RUNNING;
    }

    g_scheduleManager.schdCJThreadHook[type] = func;
    return 0;
}

int CJThreadStateHookRegister(SchdCJThreadStateHookFunc func, CJThreadStateHook type)
{
    struct Schedule *schedule;

    if (type >= CJTHREAD_STATE_HOOK_BUTT) {
        return ERRNO_SCHD_HOOK_INVLAID;
    }
    schedule = ScheduleGet();
    if (schedule == nullptr) {
        return ERRNO_SCHD_UNINITED;
    }
    if (schedule->state != SCHEDULE_INIT) {
        return ERRNO_SCHD_IS_RUNNING;
    }

    g_scheduleManager.schdCJThreadStateHook[type] = func;
    return 0;
}

void *CJThreadMpark(struct CJThread *parkCJThread)
{
    int error;
    struct CJThread *cjthread0;
    ParkCallbackFunc callbackFunc;
    // Update cjthread status to PENDING
    MapleRuntime::Mutator* mutator = parkCJThread->mutator;
    if (parkCJThread->schedule->scheduleType == SCHEDULE_UI_THREAD) {
        MapleRuntime::ThreadLocal::SetMutator(nullptr);
    }
    auto& context = parkCJThread->context;
    mutator->PreparedToPark((void*)context.GetPC(), (void*)context.GetFrameAddress());
    atomic_store_explicit(&parkCJThread->state, CJTHREAD_PENDING, std::memory_order_relaxed);
    cjthread0 = CJThreadGet();
#ifdef CANGJIE_ASAN_SUPPORT
    MapleRuntime::Sanitizer::AsanEndSwitchThreadContext(cjthread0);
#endif
    callbackFunc = (ParkCallbackFunc)(cjthread0->func);
    if (callbackFunc != nullptr) {
        // Note: park_cjthread cannot be accessed when the callback function succeeds. After
        // the callback is successful, park_cjthread may be taken by other threads and then
        // freed. In this case, park_cjthread is a wild pointer.
        error = callbackFunc(cjthread0->argStart, (CJThreadHandle)parkCJThread);
        if (error != 0) {
            // If the callback function fails, roll back to park_cjthread.
            atomic_store_explicit(&parkCJThread->state, CJTHREAD_RUNNING, std::memory_order_relaxed);
            parkCJThread->result = error;
            MapleRuntime::ThreadLocalData* tlData = MapleRuntime::ThreadLocal::GetThreadLocalData();
            tlData->SetMutatorForDispatch(mutator);
            mutator->PreparedToRun(tlData);
            if (g_scheduleManager.trace.openType && (g_scheduleManager.trace.openType & TRACE_EV_CJTHREAD_UNBLOCK)) {
                ScheduleTraceEventOrigin(TRACE_EV_CJTHREAD_UNBLOCK, TRACE_STACK_1, nullptr, 1,
                                         CJThreadGetId(static_cast<CJThreadHandle>(parkCJThread)));
                ScheduleTraceEventOrigin(TRACE_EV_CJTHREAD_START, -1, nullptr, 1,
                                         CJThreadGetId(static_cast<CJThreadHandle>(parkCJThread)));
            }
#ifdef CANGJIE_ASAN_SUPPORT
            // target to next cj thread, just switch
            MapleRuntime::Sanitizer::AsanStartSwitchThreadContext(cjthread0, parkCJThread);
            MapleRuntime::Sanitizer::AsanEndSwitchThreadContext(parkCJThread);
#endif
            TRACE_FINISH_ASYNC(TRACE_CJTHREAD_PARK, parkCJThread->id);
#ifdef __OHOS__
            TRACE_START_ASYNC(TRACE_CJTHREAD_EXEC, parkCJThread->id);
#elif defined(__ANDROID__)
            MapleRuntime::CString traceInfo = MapleRuntime::TraceInfoFormat(TRACE_CJTHREAD_EXEC, parkCJThread->id);
            TRACE_START(traceInfo.Str());
#endif
            CJThreadExecute(parkCJThread, (void**)&tlData->cjthread);
        }
    }

    // Search a schedulable cjthread
    ProcessorSchedule();
    return nullptr;
}

int CJThreadParkInForeignThread(CJThread* cjthread, ParkCallbackFunc func, void *arg)
{
    // cjthread park in foreign thread do not call CJThreadMCall,
    // so we should update the cjthread context by call CJThreadContextGet
    CJThreadContextGet(&cjthread->context);
    // Update cjthread status to PENDING
    MapleRuntime::Mutator* mutator = cjthread->mutator;
    auto& context = cjthread->context;
    mutator->PreparedToPark((void*)context.GetPC(), (void*)context.GetFrameAddress());
    Thread* thread = cjthread->thread;
    thread->state = THREAD_PRE_SLEEP;
    atomic_store_explicit(&cjthread->state, CJTHREAD_PENDING, std::memory_order_relaxed);
    int error = func(arg, (CJThreadHandle)cjthread);
    if (error != 0) {
        HILOG_ERROR(error, "CJThreadParkInForeignThread callback failed, error %d", error);
        // Same rollback as CJThreadMpark: the callback refused the park, so this
        // cjthread is still running. Leaving PENDING would make CJThreadReady's
        // PENDING→READY CAS fail and drop the later wake.
        atomic_store_explicit(&cjthread->state, CJTHREAD_RUNNING, std::memory_order_relaxed);
        cjthread->result = error;
        thread->state = THREAD_RUNNING;
        MapleRuntime::ThreadLocalData* tlData = MapleRuntime::ThreadLocal::GetThreadLocalData();
        tlData->SetMutatorForDispatch(mutator);
        mutator->PreparedToRun(tlData);
        return cjthread->result;
    }

    // Wait for the semaphor, do not schedule in foreign thread.
    thread->state = THREAD_SLEEP;
    int ret = SemaphoreWait(&(thread->sem));
    if (ret != 0) {
        LOG_ERROR(ret, "sem_wait failed");
    }
    TRACE_FINISH_ASYNC(TRACE_CJTHREAD_PARK, cjthread->id);
#ifdef __OHOS__
    TRACE_START_ASYNC(TRACE_CJTHREAD_EXEC, cjthread->id);
#elif defined(__ANDROID__)
    MapleRuntime::CString traceInfo = MapleRuntime::TraceInfoFormat(TRACE_CJTHREAD_EXEC, cjthread->id);
    TRACE_START(traceInfo.Str());
#endif

    // Check the timer.
    ProcessorCheckFunc checkFunc;
    unsigned long long now = 0;
    checkFunc = g_scheduleManager.check[PROCESSOR_TIMER_HOOK];
    if (checkFunc != nullptr) {
            checkFunc(ProcessorGet(), &now, nullptr);
    }

    atomic_store_explicit(&cjthread->state, CJTHREAD_RUNNING, std::memory_order_relaxed);
    MapleRuntime::ThreadLocalData* tlData = MapleRuntime::ThreadLocal::GetThreadLocalData();
    tlData->SetMutatorForDispatch(mutator);
    mutator->PreparedToRun(tlData);
    thread->state = THREAD_RUNNING;
    return cjthread->result;
}

/* Park the current cjthread and schedule the next cjthread. */
int CJThreadPark(ParkCallbackFunc func, TraceEvent waitReason, void *arg)
{
    struct CJThread *cjthread0;
    void** current = CJThreadAddr();
    auto* cjthread = static_cast<CJThread*>(*current);
    if (UNLIKELY(cjthread == nullptr)) {
        MapleRuntime::ThreadType threadType = MapleRuntime::ThreadLocal::GetThreadType();
        HILOG_FATAL(ERRNO_SCHD_CJTHREAD_PARK_FAILED,
                    "cjthread park failed because of null cjthread, current thread type is %d",
                    static_cast<int>(threadType));
        return ERRNO_SCHD_CJTHREAD_NULL;
    }
    cjthread->result = 0;

#ifdef __OHOS__
    TRACE_FINISH_ASYNC(TRACE_CJTHREAD_EXEC, cjthread->id);
#elif defined(__ANDROID__)
    TRACE_FINISH();
#endif
    TRACE_START_ASYNC(TRACE_CJTHREAD_PARK, cjthread->id);
#ifdef __OHOS__
    // cjthread is with foreign context if threadStackTopList size greater than 1.
    // cjthread is on UI thread if schedule type is SCHEDULE_UI_THREAD.
    if (cjthread->schedule->scheduleType == SCHEDULE_UI_THREAD && cjthread->threadStackTopList.size() > 1) {
        HILOG_WARN(ERRNO_SCHD_UITHREAD_ERROR,
                   "parking cjthread with foreign function context on UI thread is not permitted.");
        return CJThreadParkInForeignThread(cjthread, func, arg);
    }
#endif

    // If cjthread is in exclusive thread schedule, do not schedule, just park.
    if (cjthread->schedule->scheduleType == SCHEDULE_EXCLUSIVE) {
        return CJThreadParkInForeignThread(cjthread, func, arg);
    }

    // If cjthread is in foregin thread schedule, do not schedule, just park.
    if (cjthread->schedule->scheduleType == SCHEDULE_FOREIGN_THREAD) {
        return CJThreadParkInForeignThread(cjthread, func, arg);
    }
    cjthread0 = static_cast<struct CJThread *>(cjthread->thread->cjthread0);
    if (waitReason == TRACE_EV_CJTHREAD_BLOCK_NET) {
        cjthread->pollOwner = static_cast<Processor*>(cjthread->thread->processor);
    }
    // The func field of cjthread0 is used to store callback functions.
    cjthread0->func = (CJThreadFunc)func;
    cjthread0->argStart = arg;
#ifdef CANGJIE_ASAN_SUPPORT
    MapleRuntime::Sanitizer::AsanStartSwitchThreadContext(cjthread, cjthread0);
#endif
    if (g_scheduleManager.trace.openType && (g_scheduleManager.trace.openType & waitReason)) {
        if (waitReason == TRACE_EV_CJTHREAD_BLOCK_NET) {
            ScheduleTraceEventOrigin(waitReason, -1, nullptr, 1, SpecialStackId::CJTHREAD_NET_BLOCK);
        } else {
            ScheduleTraceEventOrigin(waitReason, TRACE_STACK_1, nullptr, 0);
        }
    }
    CJThreadMcall(reinterpret_cast<void *>(CJThreadMpark), current);
    cjthread->pollOwner = nullptr;
    return cjthread->result;
}

void CJThreadWait()
{
    CJThreadPark(NULL, TRACE_EV_CJTHREAD_BLOCK, NULL);
}

/**
 * CJThreadMRAW Parks the given thread, and executes the next thread specified in
 * cjthread0->argStart.
 * It does this without going through the scheduler, but deterministically choosing the next
 * cjthread to execute.
 *
 * Note: the implementation is based on CJThreadMPark and ProcessorSchedule
 */
void *CJThreadMRAW(struct CJThread *parkCJThread)
{
    /* COPIED AND MODIFIED FROM CJThreadMpark */
    {
        // Park parkCJThread
        MapleRuntime::Mutator* mutator = parkCJThread->mutator;
        auto& context = parkCJThread->context;
        mutator->PreparedToPark((void*)context.GetPC(), (void*)context.GetFrameAddress());
        atomic_store_explicit(&parkCJThread->state, CJTHREAD_PENDING, std::memory_order_relaxed);
    }
    /* END COPY */

    struct CJThread *cjthread0 = CJThreadGet();
    // Recover the next thread to run from `argStart`
    // See the invocation from CJThreadResumeAndWait
    struct CJThread *nextCJThread = static_cast<struct CJThread *>(cjthread0->argStart);

    /* COPIED AND MODIFIED FROM ProcessorSchedule() */
    {
        atomic_store_explicit(&nextCJThread->state, CJTHREAD_RUNNING, std::memory_order_relaxed);
        ProtectAddrSet((uintptr_t)nextCJThread->stack.stackGuard);
        if (nextCJThread->boundThread != nullptr) {
            LOG_ERROR(-1, "BOUND THREADS NOT SUPPORTED WITH EFFECTS");
        } else {
            // Execute the thread
            MapleRuntime::Mutator* mutator = nextCJThread->mutator;
            MapleRuntime::ThreadLocalData* tlData = MapleRuntime::ThreadLocal::GetThreadLocalData();
            tlData->SetMutatorForDispatch(mutator);
            mutator->PreparedToRun(tlData);
#ifdef CANGJIE_ASAN_SUPPORT
            // target to next cj thread, just switch
            MapleRuntime::Sanitizer::AsanStartSwitchThreadContext(CJThreadGet(), nextCJThread);
            MapleRuntime::Sanitizer::AsanEndSwitchThreadContext(nextCJThread);
#endif
#ifdef __OHOS__
            TRACE_START_ASYNC(TRACE_CJTHREAD_EXEC, nextCJThread->id);
#elif defined (__ANDROID__)
            MapleRuntime::CString traceInfo = MapleRuntime::TraceInfoFormat(TRACE_CJTHREAD_EXEC, nextCJThread->id);
            TRACE_START(traceInfo.Str());
#endif
#ifdef __OHOS__
            if (nextCJThread->schedule->scheduleType == SCHEDULE_UI_THREAD) {
                SingleCJThreadStoreSP();
            }
#endif

            CJThreadExecute(nextCJThread, (void**)&tlData->cjthread);
        }
    }
    /* END COPY */

    return nullptr;
}

void CJThreadResumeAndWait(CJThreadHandle readyThread)
{
    struct CJThread *cjthread0 = static_cast<struct CJThread *>(ThreadGet()->cjthread0);
    /* This is a trick to pass an extra argument to CJThreadMRAW */
    cjthread0->argStart = readyThread;
    CJThreadMcall(reinterpret_cast<void *>(CJThreadMRAW), CJThreadAddr());
}

void *CJThreadMresched(struct CJThread *reCJThread)
{
    struct Schedule *schedule = reCJThread->schedule;
    MapleRuntime::Mutator* mutator = reCJThread->mutator;
    auto& context = reCJThread->context;
#ifdef CANGJIE_ASAN_SUPPORT
    MapleRuntime::Sanitizer::AsanEndSwitchThreadContext(CJThreadGet());
#endif
    mutator->PreparedToPark((void*)context.GetPC(), (void*)context.GetFrameAddress());
    struct CJThread *lastCJThread;
    atomic_store_explicit(&reCJThread->state, CJTHREAD_READY, std::memory_order_relaxed);
    // If the global queue is not empty, the cjthread is added into the global queue.
    // Otherwise, the cjthread is recorded in lastCJThread of the scheduler and the last
    // reschedule cjthread is added to the local queue. Minimize access to global queues
    // while ensuring fairness. The scheduler searches for cjthreads in the following
    // sequence: local -> lastCJThread -> global
    if (ScheduleGlobalQueueCount(schedule) != 0) {
        ScheduleGlobalWrite(&reCJThread, 1);
    } else {
        lastCJThread = reinterpret_cast<struct CJThread *>(atomic_exchange(&schedule->lastCJThread,
                                                                           reCJThread));
        if (lastCJThread) {
            ProcessorLocalWrite(lastCJThread, true);
        }
    }
    ProcessorSchedule();
    return nullptr;
}

/* Change the cjthread from running to ready and put it back at the running queue.
 * Note: This function always returns 0. The return value is meaningless. However, the function
 * definition must return int and cannot be defined as void. This is mainly to prevent compiler
 * optimizations. If void is returned, the compiler exits the stack before calling the second
 * hook function. The instruction for calling the hook is jmp instead of call, which causes
 * the stack frame to change. If the return value is int, the compiler does not perform this
 * optimization, the instruction that calls the hook is still call, and the stack is not
 * dropped first.
 * Disables inlining of this function. The same problem also occurs if the function is called
 * by another function and is inline. For example, CJThreadPreempt.
 **/
__attribute__((noinline)) int CJThreadResched(void)
{
    // If cjthread is in foreign or exclusive thread schedule, do not reschedule.
    struct CJThread *cjthread = CJThreadGet();
    if (cjthread->schedule->scheduleType == SCHEDULE_FOREIGN_THREAD ||
        cjthread->schedule->scheduleType == SCHEDULE_EXCLUSIVE) {
        return 0;
    }
    if (UNLIKELY(cjthread->boundThread)) {
        return 0;
    }
#ifdef CANGJIE_ASAN_SUPPORT
    MapleRuntime::Sanitizer::AsanStartSwitchThreadContext(CJThreadGet(), ThreadGet()->cjthread0);
#endif
#ifdef __OHOS__
    TRACE_FINISH_ASYNC(TRACE_CJTHREAD_EXEC, cjthread->id);
#elif defined(__ANDROID__)
    TRACE_FINISH();
#endif
    if (g_scheduleManager.trace.openType && (g_scheduleManager.trace.openType & TRACE_EV_CJTHREAD_RESCHED)) {
        ScheduleTraceEventOrigin(TRACE_EV_CJTHREAD_RESCHED, -1, nullptr,
                                 1, SpecialStackId::CJTHREAD_RESCHED);
    }
    CJThreadMcall(reinterpret_cast<void *>(CJThreadMresched), CJThreadAddr());
    return 0;
}

int CJThreadTryResched(void)
{
    struct Processor* processor = ProcessorGet();
    unsigned long overload = processor->schedCnt - processor->obRecord.lastSchedCnt;
    if (overload > PROCESSOR_SCHED_COUNT_THRESHOLD && overload % PROCESSOR_SCHED_COUNT_THRESHOLD != 0) {
        return 1;
    }
    return CJThreadResched();
}

/* Collaborative preemption. The current cjthread abandons the execution. */
void CJThreadPreemptResched(void)
{
    struct CJThread *cjthread = CJThreadGet();
    if (PreemptFlagGet() != PREEMPT_DO_FLAG) {
        return;
    }
    PreemptFlagSet(0);
    if (cjthread->preemptOffCnt != 0) {
        return;
    }
    ScheduleGet()->schdCJThread.preemptCnt++;
    CJThreadResched();
}

bool ShouldWakeDirectly(Schedule* schedule, CJThread* cjthread)
{
    // If cj thread is in foreign or exclusive thread schedule, just wake this schedule.
    if (schedule->scheduleType == SCHEDULE_FOREIGN_THREAD || schedule->scheduleType == SCHEDULE_EXCLUSIVE) {
        return true;
    }
#ifdef __OHOS__
    // If cj thread is in UI Thread schedule and the post task fun is registered,
    // and C2N count is greater than 0(there are native func in stack),
    // just wake this schedule.
    if (schedule->scheduleType == SCHEDULE_UI_THREAD &&
        g_scheduleManager.postTaskFunc != nullptr &&
        cjthread->threadStackTopList.size() > 1) {
        return true;
    }
#else
    (void)cjthread;
#endif
    return false;
}

bool CJThreadReadyForBroadcast(CJThreadHandle readyCJThread, Schedule* deferWake)
{
    struct CJThread *cjthread = (struct CJThread *)readyCJThread;
    CJThreadState expected = CJTHREAD_PENDING;
    struct Schedule *schedule;
    if (readyCJThread == nullptr) {
        LOG_ERROR(ERRNO_SCHD_CJTHREAD_NULL, "ready_cjthread is null");
        return false;
    }

    if (g_scheduleManager.trace.openType && (g_scheduleManager.trace.openType & TRACE_EV_CJTHREAD_UNBLOCK)) {
        struct CJThread *currCJThread = CJThreadGet();
        if (currCJThread != nullptr && currCJThread->isCJThread0) {
            ScheduleTraceEventOrigin(TRACE_EV_CJTHREAD_UNBLOCK, -1, nullptr, TRACE_ARGS_2,
                                     CJThreadGetId(readyCJThread), SpecialStackId::CJTHREAD_UNBLOCK);
        } else {
            ScheduleTraceEventOrigin(TRACE_EV_CJTHREAD_UNBLOCK, TRACE_STACK_10, nullptr,
                                     TRACE_ARGS_1, CJThreadGetId(readyCJThread));
        }
    }
    schedule = cjthread->schedule;
    // Use CAS to prevent CJThreadReady concurrency. CAS may fail, which is normal.
    if (atomic_compare_exchange_strong(&cjthread->state, &expected, CJTHREAD_READY)) {
        // If cj thread is in foreign thread schedule, just wake this schedule,
        // do not push cjthread to global or local list.
        if (ShouldWakeDirectly(schedule, cjthread)) {
            ProcessorWake(schedule, nullptr);
            return false;
        }
        TRACE_FINISH_ASYNC(TRACE_CJTHREAD_PARK, cjthread->id);
        if (schedule->scheduleType == SCHEDULE_UI_THREAD &&
            g_scheduleManager.postTaskFunc != nullptr) {
            AddToCJSingleModeThreadList(cjthread);
            return false;
        }
        if (auto* local = LocalProcessor(schedule)) {
            EnqueueNext(local, cjthread);
        } else {
            EnqueueGlobal(cjthread);
        }
        if (schedule == deferWake) {
            return true;
        }
        WakeAfterEnqueue(schedule);
    }
    return false;
}

/* CJThread ready, adds the specified cjthread to the running queue. */
void CJThreadReady(CJThreadHandle readyCJThread)
{
    CJThreadReadyForBroadcast(readyCJThread, nullptr);
}

/* Add cjthreads to the running queue in batches. Cjthreads have been set to the ready
 * state before calling this function. */
int CJThreadAddBatch(CJThreadHandle *list, unsigned int num)
{
    int error;
    struct CJThread *cjthread;
    struct Schedule *schedule;
    unsigned int proNum;
    unsigned int i;

    if (num == 0) {
        return 0;
    }
    schedule = ((struct CJThread **)list)[0]->schedule;
    // A foreign-thread CJThread parks on its owner OS thread. Its processor->cjthreadNext
    // entry remains for scheduler lifecycle management, so Netpoll must wake the owner
    // directly rather than publishing that intrusive node to a run queue a second time.
    if (schedule->scheduleType == SCHEDULE_FOREIGN_THREAD) {
        ProcessorWake(schedule, nullptr);
        return 0;
    }
    cjthread = CJThreadGet();
    if (cjthread == nullptr) {
        // The monitor can return one completion to each active owner
        // without touching its single-producer FIFO. Keep collisions global.
        if (schedule->scheduleType == SCHEDULE_DEFAULT) {
            unsigned int remaining = 0;
            for (i = 0; i < num; ++i) {
                auto* task = static_cast<CJThread*>(list[i]);
                auto* owner = task->pollOwner;
                CJThread* empty = nullptr;
                if (!owner || owner->state.load(std::memory_order_relaxed) != PROCESSOR_RUNNING ||
                    owner->cjthreadNext.load(std::memory_order_relaxed) != nullptr ||
                    !owner->cjthreadNext.compare_exchange_strong(empty, task)) {
                    list[remaining++] = task;
                }
            }
            num = remaining;
            if (num == 0) {
                ProcessorWake(schedule, nullptr);
                return 0;
            }
        }
        error = ScheduleGlobalWrite((struct CJThread **) list, num);
        if (error) {
            LOG_ERROR(error, "ScheduleGlobalWrite failed");
            return error;
        }
        for (i = 0; i < num; i++) {
            ProcessorWake(schedule, nullptr);
        }
    } else {
        proNum = schedule->schdProcessor.freeNum;
        if (proNum >= num) {
            // If the number of free processors is greater than the number of cjthreads, all
            // the cjthreads are put into the global queue.
            error = ScheduleGlobalWrite((struct CJThread **) list, num);
            if (error) {
                LOG_ERROR(error, "ScheduleGlobalWrite failed");
                return error;
            }
            for (i = 0; i < num; i++) {
                ProcessorWake(schedule, nullptr);
            }
        } else {
            // If the number of free processors is less than the number of cjthreads, n cjthreads
            // are selected to enter the global queue (n indicates the number of idle processors
            // currently), and others enter the local queue.
            error = ScheduleGlobalWrite((struct CJThread **) list, proNum);
            if (error) {
                LOG_ERROR(error, "ScheduleGlobalWrite failed");
                return error;
            }
            error = ProcessorLocalWriteBatch((struct CJThread **)(list + proNum), num - proNum);
            if (error) {
                LOG_ERROR(error, "ProcessorLocalWriteBatch failed");
                return error;
            }
            for (i = 0; i < proNum; i++) {
                ProcessorWake(schedule, nullptr);
            }
        }
    }
    return 0;
}

unsigned long long int CJThreadId(void)
{
    struct CJThread *cjthread = CJThreadGet();
    if (cjthread == nullptr) {
        return 0;
    }
    if (cjthread->id == CJTHREAD_INIT_ID) {
        cjthread->id = CJThreadNewId();
    }

    return cjthread->id;
}

char* CJThreadGetName(void* cjthreadPtr)
{
    struct CJThread *cjthread = reinterpret_cast<struct CJThread *>(cjthreadPtr);
    if (cjthread == nullptr) {
        return nullptr;
    }
    return cjthread->name;
}

int CJThreadGetState(void* cjthreadPtr)
{
    struct CJThread *cjthread = reinterpret_cast<struct CJThread *>(cjthreadPtr);
    if (cjthread == nullptr) {
        return -1;
    }
    return cjthread->state.load();
}

void CJThreadSetState(void* cjthreadPtr, int state)
{
    struct CJThread *cjthread = reinterpret_cast<struct CJThread *>(cjthreadPtr);
    if (cjthread == nullptr || state < CJTHREAD_IDLE || state > CJTHREAD_SYSCALL) {
        return;
    }
    cjthread->state.store(static_cast<CJThreadState>(state), std::memory_order_relaxed);
}

unsigned long long int CJThreadGetId(CJThreadHandle handle)
{
    struct CJThread *cjthread = (struct CJThread*)(handle);
    if (cjthread == nullptr) {
        return 0;
    }
    if (cjthread->id == CJTHREAD_INIT_ID) {
        cjthread->id = CJThreadNewId();
    }
    return cjthread->id;
}

/* ensure cjthread is not nullptr */
void CJThreadSetId(struct CJThread *cjthread, unsigned long long id)
{
    if (cjthread->id == CJTHREAD_INIT_ID) {
        cjthread->id = id;
    }
}

CJThreadHandle CJThreadGetHandle()
{
    return CJThreadGet();
}

void CJThreadSetName(CJThreadHandle handle, const char *name, size_t len)
{
    int error = 0;
    struct CJThread *cjthread = (struct CJThread*)(handle);
    if (cjthread == nullptr || name == nullptr) {
        return;
    }
    if (len > CJTHREAD_NAME_SIZE - 1) {
        len = CJTHREAD_NAME_SIZE - 1;
    }

    error = memcpy_s(cjthread->name, CJTHREAD_NAME_SIZE, name, len);
    if (error) {
        LOG_ERROR(error, "cjthread name set failed");
        return;
    } else {
        cjthread->name[len] = '\0';
    }
#ifdef __OHOS__
    MapleRuntime::ScopedEntryAsyncTrace(TRACE_CJTHREAD_SETNAME, cjthread->id, cjthread->name);
#elif defined(__ANDROID__)
    MapleRuntime::CString traceInfo = MapleRuntime::TraceInfoFormat(TRACE_CJTHREAD_SETNAME,
        cjthread->id, 1, cjthread->name);
    TRACE_START(traceInfo.Str());
    TRACE_FINISH();
#endif
}

void CJThreadGetInfo(struct CJThread *cjthread, struct CJThreadInfo *cjthreadInfo)
{
    struct Processor *processor = nullptr;
    unsigned int processorId = static_cast<unsigned int>(-1);
    struct Thread *thread = static_cast<struct Thread *>(cjthread->thread);

    if (cjthread->id == CJTHREAD_INIT_ID) {
        cjthread->id = CJThreadNewId();
    }
    cjthreadInfo->state = cjthread->state;
    cjthreadInfo->id = cjthread->id;

    CHECK_DETAIL(strcpy_s(cjthreadInfo->name, CJTHREAD_NAME_SIZE, cjthread->name) == EOK,
                 "strcpy_s failed when copy func or file names.\n");

    if (thread != nullptr) {
        processor = static_cast<struct Processor *>(thread->processor);
#ifdef MRT_MACOS
        cjthreadInfo->pthreadId = 0;
#else
        cjthreadInfo->pthreadId = static_cast<unsigned long long>(thread->osThread);
#endif
        cjthreadInfo->tid = static_cast<unsigned int>(thread->tid);
        if (processor != nullptr) {
            processorId = processor->processorId;
        }
    } else {
        cjthreadInfo->pthreadId = 0;
        cjthreadInfo->tid = 0;
    }
    cjthreadInfo->processorId = processorId;
    cjthreadInfo->argSize = cjthread->argSize;
    cjthreadInfo->argStart = cjthread->argStart;
    cjthreadInfo->context = cjthread->context;
}

int CJThreadStackReversedSet(uintptr_t size)
{
    struct Schedule *schedule = ScheduleGet();
    // Not allowed to modify at runtime
    if (schedule != nullptr) {
        return ERRNO_SCHD_IS_RUNNING;
    }

    // The value cannot be smaller than the default value because space needs to be reserved
    // for stack overflow processing.
    if (size < STACK_DEFAULT_REVERSED) {
        return ERRNO_SCHD_CJTHREAD_ARG_INVALID;
    }
    // The state word carries the value shifted left by one; a size with the top bit set
    // would be silently truncated by the encoding, so it is not representable.
    if (size > (UINTPTR_MAX >> 1)) {
        return ERRNO_SCHD_CJTHREAD_ARG_INVALID;
    }

    // The TLS check above only sees the calling thread; a thread with no bound schedule
    // passes it while stacks may already exist elsewhere in the process. Every stack
    // bakes the reserved size into its guard at init, which freezes the state word, so
    // the CAS below fails once any stack exists. The lock only orders Sets against each
    // other, keeping the exported mirror at the last accepted value.
    std::lock_guard<std::mutex> setLock(g_cjthreadStackReservedSetLock);
    uintptr_t state = g_cjthreadStackReservedState.load(std::memory_order_acquire);
    do {
        if ((state & 1) != 0) {
            return ERRNO_SCHD_IS_RUNNING;
        }
    } while (!g_cjthreadStackReservedState.compare_exchange_weak(
        state, size << 1, std::memory_order_acq_rel, std::memory_order_acquire));
    __atomic_store_n(&g_cjthreadStackReservedSize, size, __ATOMIC_RELEASE);
    return 0;
}

uintptr_t CJThreadStackReversedGet(void)
{
    return g_cjthreadStackReservedState.load(std::memory_order_acquire) >> 1;
}

/* This function is used for the exception try catch mechanism of cangjie. After the stack
 * overflow exception is caught, the stack boundary needs to be temporarily extended. */
void CJThreadStackGuardExpand(void)
{
    struct CJThread *cjthread = CJThreadGet();
    // Foreign and exclusive cjthreads own no stack: guard is null and there is no
    // reserved headroom to hand out. Return rather than walk a null pointer — the
    // protect threshold stays at its disabled (null) value.
    if (cjthread->stack.stackTopAddr == nullptr) {
        return;
    }
    // HotSpot stackOverflow.cpp:192-207: unguard the allocated protection page
    // before committing the disabled state. Re-entry must not move the boundary again.
    if (cjthread->stack.stackGuardExpanded) {
        return;
    }
    if (cjthread->stack.stackGuard < cjthread->stack.stackTopAddr + CJThreadStackReservedFreeze()) {
        LOG(RTLOG_FATAL, "Error calculating stack reserved zone: guard %p is not above the stack end %p",
            cjthread->stack.stackGuard, cjthread->stack.stackTopAddr);
        return;
    }
    uintptr_t expanded = reinterpret_cast<uintptr_t>(cjthread->stack.stackGuard) - CJThreadStackReservedFreeze();
    if (cjthread->stack.protectAddr != nullptr) {
#ifdef MRT_WINDOWS
        DWORD oldProt = 0;
        bool success = VirtualProtect(cjthread->stack.protectAddr, SchedulePageSize(), PAGE_READWRITE, &oldProt) != 0;
#else
        bool success = mprotect(cjthread->stack.protectAddr, SchedulePageSize(), PROT_READ | PROT_WRITE) == 0;
#endif
        if (!success) {
            LOG(RTLOG_ERROR, "Attempt to unguard cjthread stack reserved zone failed");
            return;
        }
    }
    ProtectAddrSet(expanded);
    cjthread->stack.stackGuard = reinterpret_cast<char *>(expanded);
    cjthread->stack.stackGuardExpanded = true;
}

/* This function is used for the exception try catch mechanism of cangjie. After the stack
 * overflow exception is caught, the stack boundary needs to be restored. */
void CJThreadStackGuardRecover(void)
{
    struct CJThread *cjthread = CJThreadGet();
    if (cjthread->stack.stackTopAddr == nullptr) {
        return;
    }
    // The recover is the enable side of the same state machine, and follows HotSpot
    // StackOverflow::reguard_stack (stackOverflow.cpp:220-246) step for step:
    //
    //   1. reguard_stack returns true immediately when the state is not one of the two
    //      disabled states (:220-223, "Stack already guarded or guard pages not
    //      needed") — a transition that already holds is not applied again;
    //   2. it then guarantees cur_sp > stack_reserved_zone_base() (:229): managed code
    //      never executes inside the reserved zone, so a clearer that is itself running
    //      there has not unwound out of it yet and must not re-guard under itself. Here
    //      the birth guard is that reserved-zone base, and the clearer runs on this
    //      cjthread's own stack, so its own stack pointer is the cur_sp;
    //   3. only after the re-guard took effect is the state committed back to enabled,
    //      the way enable_stack_reserved_zone (:150-155) commits after a successful
    //      os::guard_memory and warns without committing when it fails.
    if (!cjthread->stack.stackGuardExpanded) {
        return;
    }
    // The address of a local is this frame's stack pointer, without a
    // compiler-specific frame-address builtin.
    char *currentSp = nullptr;
    currentSp = reinterpret_cast<char *>(&currentSp);
    // The reserved zone is the headroom between stackTopAddr and the birth guard, and a
    // cjthread stack grows down toward stackTopAddr, so a frame that belongs to this stack
    // is inside [stackTopAddr, stackTopAddr + stackSize). A frame outside that mapping is
    // not executing in the reserved zone at all and comparing it with the guard would
    // compare two unrelated addresses, so the guarantee below is stated for the frames it
    // is about.
    uintptr_t reguarded = reinterpret_cast<uintptr_t>(cjthread->stack.stackGuard) + CJThreadStackReservedFreeze();
    if (currentSp >= cjthread->stack.stackTopAddr &&
        currentSp < cjthread->stack.stackTopAddr + cjthread->stack.stackSize) {
        if (reinterpret_cast<uintptr_t>(currentSp) <= reguarded) {
            LOG(RTLOG_FATAL,
                "not enough space to reguard - the clearer is running inside the reserved zone "
                "(sp %p, reserved zone base %p)",
                currentSp, reinterpret_cast<void *>(reguarded));
            return;
        }
    }
    // HotSpot stackOverflow.cpp:185-189: leave the disabled state intact if
    // the OS cannot restore protection; a later recovery may retry.
    if (cjthread->stack.protectAddr != nullptr) {
#ifdef MRT_WINDOWS
        DWORD oldProt = 0;
        bool success = VirtualProtect(cjthread->stack.protectAddr, SchedulePageSize(), PAGE_NOACCESS, &oldProt) != 0;
#else
        bool success = mprotect(cjthread->stack.protectAddr, SchedulePageSize(), PROT_NONE) == 0;
#endif
        if (!success) {
            LOG(RTLOG_ERROR, "Attempt to guard cjthread stack reserved zone failed");
            return;
        }
    }
    ProtectAddrSet(reguarded);
    cjthread->stack.stackGuard = reinterpret_cast<char *>(reguarded);
    cjthread->stack.stackGuardExpanded = false;
}

int CJBindOSThread(void)
{
    struct CJThread *cjthread = CJThreadGet();
    if (cjthread == nullptr) {
        LOG_ERROR(ERRNO_SCHD_CJTHREAD_NULL, "cjthread is null");
        return -1;
    }
    struct Thread *thread = ThreadGet();
    if (cjthread->boundThread != nullptr) {
        LOG_ERROR(ERRNO_SCHD_CJTHREAD_HAS_BEEN_BOUND_TO_THREAD, "cjthread has been bound to thread");
        return -1;
    }
    cjthread->boundThread = thread;
    thread->boundCJThread = cjthread;
    return 0;
}

int CJUnbindOSThread(void)
{
    struct CJThread *cjthread = CJThreadGet();
    if (cjthread == nullptr) {
        LOG_ERROR(ERRNO_SCHD_CJTHREAD_NULL, "cjthread is null");
        return -1;
    }
    struct Thread *thread = ThreadGet();
    if (cjthread->boundThread == nullptr) {
        LOG_ERROR(ERRNO_SCHD_CJTHREAD_NOT_BOUND_TO_THREAD, "cjthread not bound to thread");
        return -1;
    }
    cjthread->boundThread = nullptr;
    thread->boundCJThread = nullptr;
    return 0;
}

void *CJThreadStackGuardGet(void)
{
#ifdef TLS_COMMON_DYNAMIC
    const auto* tls = g_getTlsFunc();
    auto* cjthread = reinterpret_cast<CJThread*>(tls[CJTHREAD_OFFSET]);
    auto* schedule = reinterpret_cast<Schedule*>(tls[SCHEDULE_OFFSET]);
#else
    auto* cjthread = CJThreadGet();
    auto* schedule = ScheduleGet();
#endif
    if (cjthread == nullptr) {
        return nullptr;
    }

    // EXCLUSIVE uses OS thread stack which doesn't need checking
    if (schedule != nullptr && schedule->scheduleType == SCHEDULE_EXCLUSIVE) {
        return nullptr;
    }

#ifdef __arm__
    if (schedule == nullptr) {
        return nullptr;
    }
    if (schedule->scheduleType == SCHEDULE_FOREIGN_THREAD) {
        return nullptr;
    }
#endif
    return cjthread->stack.stackGuard;
}

bool CJThreadIsStackGuardAddress(const void *addr)
{
    const struct CJThread *cjthread = CJThreadGetOrNullSafe();
    if (cjthread == nullptr || cjthread->stack.protectAddr == nullptr || cjthread->stack.stackTopAddr == nullptr) {
        return false;
    }
    // Like HotSpot StackOverflow::in_stack_red_zone: [guard bottom, guard end).
    // Use the actual allocation bounds; unprotected and foreign stacks have no zone.
    uintptr_t faultAddr = reinterpret_cast<uintptr_t>(addr);
    return faultAddr >= reinterpret_cast<uintptr_t>(cjthread->stack.protectAddr) &&
           faultAddr < reinterpret_cast<uintptr_t>(cjthread->stack.stackTopAddr);
}

void *CJThreadStackAddrGet(void)
{
    struct CJThread *cjthread = CJThreadGet();
    if (cjthread == nullptr) {
        return nullptr;
    }
    return cjthread->stack.stackTopAddr;
}

void *CJThreadStackBaseAddrGet(void)
{
    struct CJThread *cjthread = CJThreadGet();
    if (cjthread == nullptr) {
        return nullptr;
    }
    return cjthread->stack.cjthreadStackBaseAddr;
}

void *CJThreadStackAddrGetByCJThrd(struct CJThread *cjthread)
{
    if (cjthread == nullptr) {
        cjthread = CJThreadGet();
    }
    if (cjthread == nullptr) {
        return nullptr;
    }
    return cjthread->stack.stackTopAddr;
}

void *CJThreadStackBaseAddrGetByCJThrd(struct CJThread *cjthread)
{
    if (cjthread == nullptr) {
        cjthread = CJThreadGet();
    }
    if (cjthread == nullptr) {
        return nullptr;
    }
    return cjthread->stack.cjthreadStackBaseAddr;
}

int CJThreadPreemptOffCntAdd(void)
{
    struct CJThread *cjthread = CJThreadGet();

    if (cjthread == nullptr) {
        return ERRNO_SCHD_PREEMPT_CNT_INVALID;
    }
    if (cjthread->preemptOffCnt == UINT_MAX) {
        LOG_ERROR(ERRNO_SCHD_PREEMPT_CNT_INVALID, "preempt_off_cnt overflow");
        return ERRNO_SCHD_PREEMPT_CNT_INVALID;
    }
    cjthread->preemptOffCnt++;
    return 0;
}

int CJThreadPreemptOffCntSub(void)
{
    struct CJThread *cjthread = CJThreadGet();

    if (cjthread == nullptr) {
        return ERRNO_SCHD_PREEMPT_CNT_INVALID;
    }
    if (cjthread->preemptOffCnt == 0) {
        LOG_ERROR(ERRNO_SCHD_PREEMPT_CNT_INVALID, "preempt_off_cnt flip");
        return ERRNO_SCHD_PREEMPT_CNT_INVALID;
    }
    cjthread->preemptOffCnt--;
    return 0;
}


int CJThreadDestructorHookRegister(SchdDestructorHookFunc func)
{
    struct Schedule *schedule;

    schedule = ScheduleGet();
    if (schedule == nullptr) {
        return ERRNO_SCHD_UNINITED;
    }
    if (schedule->state != SCHEDULE_INIT) {
        return ERRNO_SCHD_IS_RUNNING;
    }

    g_scheduleManager.destructorFunc = func;
    return 0;
}

int CJThreadGetMutatorStatusHookRegister(SchdMutatorStatusHookFunc func)
{
    struct Schedule *schedule;

    schedule = ScheduleGet();
    if (schedule == nullptr) {
        return ERRNO_SCHD_UNINITED;
    }
    if (schedule->state != SCHEDULE_INIT) {
        return ERRNO_SCHD_IS_RUNNING;
    }

    g_scheduleManager.mutatorStatusFunc = func;
    return 0;
}

int CJThreadSetMutator(void *mutator)
{
    struct CJThread *cjthread = CJThreadGet();
    if (cjthread == nullptr) {
        LOG_ERROR(ERRNO_SCHD_CJTHREAD_NULL, "cjthread is nullptr");
        return ERRNO_SCHD_CJTHREAD_NULL;
    }
    cjthread->mutator = reinterpret_cast<MapleRuntime::Mutator*>(mutator);
    if (cjthread->mutator != nullptr) { cjthread->mutator->SetCjthreadPtr(cjthread); }
    return 0;
}

void *CJThreadGetMutator(void)
{
    struct CJThread *cjthread = CJThreadGet();
    if (cjthread == nullptr) {
        LOG_ERROR(ERRNO_SCHD_CJTHREAD_NULL, "cjthread is nullptr");
        return nullptr;
    }
    return cjthread->mutator;
}

bool CJThreadHasLiveMutator(void)
{
    struct CJThread *cjthread = CJThreadGet();
    // cjthread0 is CJThread0Make and never gets ConstructMutator. An external
    // caller (FiniCJRuntime) has no cjthread. Neither may enter CJThreadResched:
    // CJThreadMresched calls PreparedToPark on the mutator.
    if (cjthread == nullptr || cjthread->isCJThread0 || cjthread->mutator == nullptr) {
        return false;
    }
    return true;
}

void* GetCJThreadScheduler()
{
    struct CJThread *cjthread = CJThreadGet();
    if (cjthread == nullptr) {
        LOG_ERROR(ERRNO_SCHD_CJTHREAD_NULL, "cjthread is nullptr");
        return nullptr;
    }
    return cjthread->schedule;
}

void RebindCJThread(void* cjthread)
{
    CJThread* cjRebindThread = reinterpret_cast<CJThread*>(cjthread);
    if (cjRebindThread == nullptr) {
        LOG_ERROR(ERRNO_SCHD_CJTHREAD_NULL, "cjthread is nullptr");
        return;
    }
    cjRebindThread->thread = cjRebindThread->schedule->thread0;
}

/* lua cjthreads run wrapper functions for user tasks */
void *LuaFuncWrap(void *arg, unsigned int size)
{
    (void)size;
    struct CJThread *cjthread = CJThreadGet();
    struct LuaCJThread *luaCJThread = *(struct LuaCJThread **)arg;

    cjthread->isLuaCJThread = true;
    luaCJThread->result = luaCJThread->func(luaCJThread->arg);
    cjthread->isLuaCJThread = false;
    luaCJThread->state = LUA_CJTHREAD_DONE;
    // Wake up the caller after the lua cjthread ends
    SemaphorePost(&luaCJThread->sem);
    return nullptr;
}

CJThreadHandle CJThreadCreate(const struct CJThreadAttr *attrUser, LuaCJThreadFunc func, void *arg)
{
    struct LuaCJThread *luaCJThread;

    if (func == nullptr || attrUser == nullptr) {
        LOG_ERROR(ERRNO_SCHD_CJTHREAD_ARG_INVALID, "arg invalid");
        return nullptr;
    }

    if (ScheduleGet() == nullptr) {
        LOG_ERROR(ERRNO_SCHD_UNINITED, "schedule not inited");
        return nullptr;
    }

    luaCJThread = (struct LuaCJThread*)malloc(sizeof(struct LuaCJThread));
    if (luaCJThread == nullptr) {
        LOG_ERROR(ERRNO_SCHD_CJTHREAD_ALLOC_FAILED, "malloc failed");
        return nullptr;
    }

    (void)memset_s(luaCJThread, sizeof(struct LuaCJThread), 0, sizeof(struct LuaCJThread));
    luaCJThread->func = func;
    luaCJThread->arg = arg;
    luaCJThread->state = LUA_CJTHREAD_INIT;
    (void)memcpy_s(&luaCJThread->attrUser, sizeof(struct CJThreadAttr),
                   attrUser, sizeof(struct CJThreadAttr));

    // The C side thread invokes this interface and uses semaphore for synchronization control.
    if (SemaphoreInit(&luaCJThread->sem, 0, 0) != 0) {
        LOG_ERROR(errno, "sem_init failed");
        free(luaCJThread);
        return nullptr;
    }

    return luaCJThread;
}

int CJThreadYieldCallback(void *arg, CJThreadHandle handle)
{
    (void)handle;
    struct LuaCJThread *luaCJThread = (struct LuaCJThread *)arg;
    luaCJThread->state = LUA_CJTHREAD_SUSPENDING;
    SemaphorePost(&luaCJThread->sem);
    return 0;
}

int CJThreadYield(void)
{
    struct CJThread *cjthread;
    struct LuaCJThread *luaCJThread;
    int state;

    cjthread = CJThreadGet();
    if (cjthread == nullptr || cjthread->argStart == nullptr || cjthread->isLuaCJThread == false) {
        LOG_ERROR(ERRNO_SCHD_CJTHREAD_NULL, "not in lua cjthread");
        return ERRNO_SCHD_CJTHREAD_NULL;
    }
    luaCJThread = *static_cast<struct LuaCJThread **>(cjthread->argStart);

    state = luaCJThread->state;
    if (state == LUA_CJTHREAD_RUNNING) {
        CJThreadPark(CJThreadYieldCallback, TRACE_EV_CJTHREAD_BLOCK, (void *)luaCJThread);
        return 0;
    } else {
        LOG_ERROR(ERRNO_SCHD_CJTHREAD_STATE_INVALID, "cjthread state wrong: %d", state);
        return ERRNO_SCHD_CJTHREAD_STATE_INVALID;
    }
}

int CJThreadResume(CJThreadHandle cjthread)
{
    struct LuaCJThread *luaCJThread;
    int state;

    luaCJThread = (struct LuaCJThread *)cjthread;
    if (luaCJThread == nullptr) {
        LOG_ERROR(ERRNO_SCHD_CJTHREAD_NULL, "cjthread is nullptr");
        return ERRNO_SCHD_CJTHREAD_NULL;
    }
    state = luaCJThread->state;
    switch (state) {
        case LUA_CJTHREAD_INIT: {
            luaCJThread->state = LUA_CJTHREAD_RUNNING;
            luaCJThread->cjthread = CJThreadNewToDefault((const struct CJThreadAttr *)(&luaCJThread->attrUser),
                                                         LuaFuncWrap, (void *)&luaCJThread, sizeof(void *));
            if (luaCJThread->cjthread == nullptr) {
                luaCJThread->state = LUA_CJTHREAD_INIT;
                LOG_ERROR(ERRNO_SCHD_CJTHREAD_ALLOC_FAILED, "CJThreadNew failed");
                return ERRNO_SCHD_CJTHREAD_ALLOC_FAILED;
            }
            SemaphoreWait(&luaCJThread->sem);
            return 0;
        }
        case LUA_CJTHREAD_SUSPENDING: {
            luaCJThread->state = LUA_CJTHREAD_RUNNING;
            CJThreadReady(luaCJThread->cjthread);
            SemaphoreWait(&luaCJThread->sem);
            return 0;
        }
        default: {
            LOG_ERROR(ERRNO_SCHD_CJTHREAD_STATE_INVALID, "cjthread state wrong: %d", state);
            return ERRNO_SCHD_CJTHREAD_STATE_INVALID;
        }
    }
}

int CJThreadStateGet(CJThreadHandle handle)
{
    struct LuaCJThread *cjthread = (struct LuaCJThread *)handle;
    if (cjthread == nullptr) {
        LOG_ERROR(ERRNO_SCHD_CJTHREAD_NULL, "cjthread is nullptr");
        return ERRNO_SCHD_CJTHREAD_NULL;
    }
    return cjthread->state;
}

int CJThreadDestroy(CJThreadHandle handle)
{
    struct LuaCJThread *cjthread = (struct LuaCJThread *)handle;
    // Resources can be released only in the initial and end states to avoid resource leakage.
    if (cjthread == nullptr || cjthread->state == LUA_CJTHREAD_SUSPENDING ||
        cjthread->state == LUA_CJTHREAD_RUNNING) {
        LOG_ERROR(ERRNO_SCHD_CJTHREAD_ARG_INVALID, "cjthread is nullptr, or not finished");
        return ERRNO_SCHD_CJTHREAD_ARG_INVALID;
    }
    SemaphoreDestroy(&cjthread->sem);
    free(cjthread);
    return 0;
}

void *CJThreadResultGet(CJThreadHandle handle)
{
    struct LuaCJThread *cjthread = (struct LuaCJThread *)handle;
    if (cjthread == nullptr || cjthread->state != LUA_CJTHREAD_DONE) {
        LOG_ERROR(ERRNO_SCHD_CJTHREAD_ARG_INVALID, "cjthread is nullptr, or not finished");
        return nullptr;
    }
    return cjthread->result;
}

void *CJThreadGetArg(void)
{
    struct CJThread *cjthread = CJThreadGet();
    if (cjthread != nullptr) {
        return cjthread->argStart;
    }
    return nullptr;
}

int CJThreadSetStackGrow(bool enableStackGrow)
{
    struct CJThread *cjthread = CJThreadGet();
    if (cjthread == nullptr) {
        LOG_ERROR(ERRNO_SCHD_CJTHREAD_NULL, "cjthread is nullptr");
        return ERRNO_SCHD_CJTHREAD_NULL;
    }

    // The stack scaling function is disabled globally. This interface is directly returned.
    if (!cjthread->schedule->schdCJThread.stackGrow) {
        return 0;
    }

    if (enableStackGrow) {
        if (cjthread->stack.stackGrowCnt == 0) {
            return 0;
        }
        cjthread->stack.stackGrowCnt--;
    } else {
        if (cjthread->stack.stackGrowCnt == UINT_MAX) {
            LOG_ERROR(ERRNO_SCHD_STACKGROW_CNT_INVALID, "stackGrow_cnt overflow");
            return ERRNO_SCHD_STACKGROW_CNT_INVALID;
        }
        cjthread->stack.stackGrowCnt++;
    }
    
    return 0;
}

size_t CJThreadStackSizeGet()
{
    struct CJThread *cjthread = CJThreadGet();
    if (cjthread == nullptr) {
        return static_cast<size_t>(-1);
    }

    return cjthread->stack.stackSize;
}

size_t CJThreadStackSizeGetByCJThrd(struct CJThread *cjthread)
{
    if (cjthread == nullptr) {
        cjthread = CJThreadGet();
    }
    if (cjthread == nullptr) {
        return static_cast<size_t>(-1);
    }

    return cjthread->stack.stackSize;
}

void CJThreadOldStackFree(void *stackAddr, size_t stackSize)
{
    struct CJThread *cjthread = CJThreadGet();
    if (cjthread == nullptr) {
        LOG_ERROR(ERRNO_SCHD_CJTHREAD_NULL, "cjthread is nullptr");
        return;
    }

    CJThreadStackMemFree(cjthread, (char *)stackAddr, stackSize);
}

intptr_t CJThreadStackAdjust(struct CJThread *cjthread, size_t newStackSizeAlign)
{
#if defined(__linux__) && defined(__x86_64__) && !defined(__OHOS__) && !defined(__ANDROID__)
    if (cjthread->stackReservation != nullptr) {
        return StableStackGrow(cjthread, newStackSizeAlign);
    }
    // A Linux owned growable stack is always reserved at creation. Never copy
    // an unexpected legacy stack while native frames might be alive.
    LOG_ERROR(ERRNO_SCHD_CJTHREAD_STACK_EXPAND_FAILED, "growable stack lacks reservation");
    return -1;
#else
    struct Schedule *schedule = cjthread->schedule;
    struct StackAttr newStackAttr;
    char *newStackAddr;
    char *spAddress = nullptr;
    char *oldStackBaseAddr;
    char *newStackBaseAddr;
    size_t totalSize;
    size_t stackUsed;

#ifdef CANGJIE_SANITIZER_SUPPORT
    // make sure sanitizer context is copied to new stack as well
    oldStackBaseAddr = cjthread->stack.cjthreadStackBaseAddr + CJTHREAD_SANITIZER_CONTEXT_OFFSET;
#else
    oldStackBaseAddr = cjthread->stack.cjthreadStackBaseAddr;
#endif
    // Allocate new cjthread stack memory
    newStackAttr.stackGrow = true;
    newStackAttr.stackSizeAlign = newStackSizeAlign;
    newStackAddr = CJThreadStackMemAlloc(schedule, cjthread, newStackSizeAlign, &totalSize);
    if (newStackAddr == nullptr) {
        return -1;
    }
    // Update stack attr
    CJThreadStackAttrInit(cjthread, totalSize, newStackAddr, &newStackAttr);
#if defined(CANGJIE_TSAN_SUPPORT)
    MapleRuntime::Sanitizer::TsanCleanShadow(cjthread->stack.stackTopAddr, cjthread->stack.totalSize);
#endif
    // Update the thread local variable protected by the stack.
    ProtectAddrSet(reinterpret_cast<uintptr_t>(cjthread->stack.stackGuard));
#ifdef CANGJIE_SANITIZER_SUPPORT
    // make sure sanitizer context is copied to new stack as well
    newStackBaseAddr = cjthread->stack.cjthreadStackBaseAddr + CJTHREAD_SANITIZER_CONTEXT_OFFSET;
#else
    newStackBaseAddr = cjthread->stack.cjthreadStackBaseAddr;
#endif

#if (VOS_WORDSIZE == 64) && (MRT_HARDWARE_PLATFORM == MRT_ARM)
    asm volatile (
    "mov %0, sp \n"
    :"=r"(spAddress)
    );
#endif

#if (VOS_WORDSIZE == 32) && (MRT_HARDWARE_PLATFORM == MRT_ARM)
    asm volatile (
    "mov %0, sp \n"
    :"=r"(spAddress)
    );
#endif

#if ((MRT_HARDWARE_PLATFORM == MRT_X86) || (MRT_HARDWARE_PLATFORM == MRT_WINDOWS_X86)) && (VOS_WORDSIZE == 64)
    asm volatile (
    "mov %%rsp, %0 \n"
    :"=r"(spAddress)
    );
#endif

    // Calculate the total used size of the old stack.(CjthreadEntry to the stack size used
    // by the current function)
    stackUsed = oldStackBaseAddr - spAddress;
    if (memmove_s(newStackBaseAddr - stackUsed, stackUsed, oldStackBaseAddr - stackUsed, stackUsed) != EOK) {
        LOG_ERROR(-1, "memmove_s failed");
        return -1;
    }

    return newStackBaseAddr - oldStackBaseAddr;
#endif
}

intptr_t CJThreadStackGrow(size_t stackSize)
{
    size_t newStackSize;
    size_t oldStackSize;
    size_t newStackSizeAlign;
    struct CJThread *cjthread = CJThreadGet();
    if (cjthread == nullptr) {
        LOG_ERROR(ERRNO_SCHD_CJTHREAD_NULL, "cjthread is nullptr");
        return -1;
    }
    // A cjthread with no stack of its own (foreign/exclusive) has nothing to grow:
    // same defined answer as the disabled case, and it keeps CJThreadStackAdjust from
    // treating the null base as a real old stack.
    if (cjthread->stack.stackTopAddr == nullptr) {
        return 0;
    }
    // Check whether the stack scaling function is disabled.
    if (cjthread->stack.stackGrowCnt != 0) {
        return 0;
    }

    oldStackSize = cjthread->stack.stackSize;
    if (stackSize == 0 && oldStackSize > CJTHREAD_MAX_STACK_SIZE / 2) {
        newStackSize = CJTHREAD_MAX_STACK_SIZE;
    } else {
        newStackSize = (stackSize == 0) ? oldStackSize * 2 : stackSize;
    }
    if (newStackSize > CJTHREAD_MAX_STACK_SIZE || newStackSize > SIZE_MAX - (SchedulePageSize() - 1)) {
        return -1;
    }
    if (newStackSize <= oldStackSize) {
        return 0;
    }

    // cjthread stack size requires page alignment.
    newStackSizeAlign = STACK_ADDR_ALIGN_UP(newStackSize, SchedulePageSize());
    if (newStackSizeAlign > CJTHREAD_MAX_STACK_SIZE || newStackSizeAlign <= oldStackSize) {
        LOG_ERROR(ERRNO_SCHD_CJTHREAD_STACK_EXPAND_FAILED,
                  "cjthread stack overflow, newStackSizeAlign = %u", newStackSizeAlign);
        return -1;
    }

    return CJThreadStackAdjust(cjthread, newStackSizeAlign);
}

bool CJThreadHasStableStack(void)
{
#if defined(__linux__) && defined(__x86_64__) && !defined(__OHOS__) && !defined(__ANDROID__)
    CJThread* thread = CJThreadGet();
    return thread != nullptr && thread->stackReservation != nullptr;
#else
    return false;
#endif
}

int CJThreadTryStackGrow(size_t size, intptr_t* offset)
{
    if (offset == nullptr) { return -1; }
    *offset = 0;
    CJThread* thread = CJThreadGet();
    if (thread == nullptr) { return -1; }
    const size_t before = thread->stack.stackSize;
    const intptr_t delta = CJThreadStackGrow(size);
    if (delta == -1) { return -1; }
    *offset = delta;
    return thread->stack.stackSize > before ? 1 : 0;
}

bool CJThreadStackSizeForLow(size_t current, uintptr_t base, uintptr_t low,
                            size_t reserved, size_t* target)
{
    if (target == nullptr || current == 0 || current > CJTHREAD_MAX_STACK_SIZE || low == 0 || low >= base) {
        return false;
    }
    const uintptr_t depth = base - low;
    if (depth > SIZE_MAX - reserved) { return false; }
    const size_t minimum = depth + reserved;
    if (minimum > CJTHREAD_MAX_STACK_SIZE) { return false; }
    size_t size = current;
    do {
        size = size > CJTHREAD_MAX_STACK_SIZE / 2 ? CJTHREAD_MAX_STACK_SIZE : size * 2;
    } while (size < minimum);
    *target = size;
    return true;
}

#ifdef CANGJIE_SANITIZER_SUPPORT
// The sanitizer context slot lives at the base of the cjthread's own stack. A no-stack
// cjthread (foreign/exclusive) has no slot: answer null / drop the store instead of
// dereferencing the null base. This closes the null dereference in these two
// accessors only — TSAN's wider lifecycle on no-stack paths (initialize ordering,
// proc-state teardown) is its own defect family, tracked separately.
void* CJThreadGetSanitizerContext(void* cjthread)
{
    CJThread* thread = static_cast<CJThread*>(cjthread);
    if (thread->stack.cjthreadStackBaseAddr == nullptr) {
        return nullptr;
    }
    return *reinterpret_cast<void**>(thread->stack.cjthreadStackBaseAddr);
}

void CJThreadSetSanitizerContext(void *cjthread, void *state)
{
    CJThread *thread = static_cast<CJThread *>(cjthread);
    if (thread->stack.cjthreadStackBaseAddr == nullptr) {
        return;
    }
    *reinterpret_cast<void **>(thread->stack.cjthreadStackBaseAddr) = state;
}
#endif
#ifdef __cplusplus
}
#endif

MapleRuntime::CreatorFrameInfo MapleRuntime::CJThreadGetCreatorFrame()
{
    const struct CJThread* thread = CJThreadGet();
    return thread == nullptr || thread->isCJThread0 ? CreatorFrameInfo{} : thread->creatorFrame;
}
