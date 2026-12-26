#include "Heap/z/zAccess.hpp"
#include "Heap/z/zReferenceProcessor.hpp"

#include <new>

#include "Base/Log.h"
#include "Base/Panic.h"
#include "Common/SuspendibleThreadSet.h"
#include "Common/Mutex.h"
#include "Heap/z/zHeap.hpp"
#include "Heap/z/zPage.hpp"
#include "Base/TimeUtils.h"
#include "Heap/z/zGenerationId.hpp"
#include "Heap/z/zStat.hpp"
#include "Heap/z/zTask.hpp"
#include "Heap/z/zWorkers.hpp"
#include "Heap/z/workerThread.hpp"
#include "ObjectModel/RefField.inline.h"
#include <algorithm>
#include <chrono>
#include "Base/Macros.h"
#include "Heap/z/zUncommitter.hpp"
#include "Mutator/ThreadLocal.h"
#include "Common/ScopedObjectAccess.h"
#include "ExceptionManager.inline.h"
#include "Heap/shared/collectedHeap.hpp"
#include "Heap/z/zBarrier.hpp"
#include "Mutator/Mutator.h"
#include "Mutator/MutatorManager.h"
#include "ObjectModel/MObject.h"
#include "Cangjie.h"
#include "CjScheduler.h"
#include "ObjectModel/MReference.h"
#include "Common/Handle.h"
#include "Heap/z/zRootsIterator.hpp"



#if defined(CJCJ_SELFHOST_ZGC_CYCLE)
// Pure-Cangjie rt_zgc_cycle. No entry returns void: a Cangjie Unit result takes a hidden sret pointer.
extern "C" uint64_t CJCJ_ZRootsReferenceInactive(uint64_t kind, uint64_t word);
extern "C" uint64_t CJCJ_ZRootsReferenceSoftlyLive(uint64_t kind, uint64_t clearAll);
extern "C" uint64_t CJCJ_ZRootsListAppend(void* list, void* reference);
extern "C" uint64_t CJCJ_ZRootsListTake(void* slot);
extern "C" uint64_t CJCJ_ZRootsPendingPublish(void* pending, void* pendingTail, void* head, void* tail);
extern "C" uint64_t CJCJ_ZRootsCountersReset(void* rows, uint64_t stride, uint64_t workers);
extern "C" uint64_t CJCJ_ZRootsCountersSum(const void* rows, uint64_t stride, uint64_t workers, uint64_t kind);
extern "C" uint64_t CJCJ_ZRootsWorkerGate(uint64_t handler, uint64_t running, uint64_t ready, uint64_t state);
extern "C" uint64_t CJCJ_ZRootsPendingPresent(uint64_t word, uint64_t metadataMask);
#endif

namespace MapleRuntime {

#if defined(CJCJ_SELFHOST_ZGC_CYCLE)
static_assert(static_cast<int>(ReferenceType::SOFT) == 0 && static_cast<int>(ReferenceType::WEAK) == 1 &&
              static_cast<int>(ReferenceType::FINAL) == 2 && static_cast<int>(ReferenceType::PHANTOM) == 3 &&
              ReferenceProcessor::REFERENCE_TYPE_COUNT == 4 && sizeof(size_t) == 8,
              "ReferenceType values and counter rows are shared with rt_zgc_cycle");

// Keep list of one worker, written by CJCJ_ZRootsListAppend.
struct ReferenceKeepList {
    BaseObject* head;
    BaseObject* tail;
};
static_assert(sizeof(ReferenceKeepList) == 16 && offsetof(ReferenceKeepList, head) == 0 &&
              offsetof(ReferenceKeepList, tail) == 8, "ReferenceKeepList layout is shared with rt_zgc_cycle");

static size_t SumCounters(const void* rows, size_t kind)
{
    return CJCJ_ZRootsCountersSum(rows, ZPerWorkerStorage::Offset, ZPerWorkerStorage::count(), kind);
}
#endif

static const ZStatSubPhase ZSubPhaseConcurrentReferencesProcess("Concurrent References Process",
                                                                ZGenerationId::old);
static const ZStatSubPhase ZSubPhaseConcurrentReferencesEnqueue("Concurrent References Enqueue",
                                                                ZGenerationId::old);



uint32_t ReferenceProcessor::worker_index()
{
    const uint32_t id = WorkerThread::worker_id();
    CHECK(id != UINT32_MAX);
    CHECK(id < ZPerWorkerStorage::count());
    return id;
}

static volatile zpointer* reference_referent_addr(BaseObject* reference)
{
    return MReference::referent_addr(reference)->AsZPointer();
}
static zpointer reference_referent(BaseObject* reference) { return ZBarrier::load_atomic(reference_referent_addr(reference)); }
static BaseObject* reference_discovered(BaseObject* reference) { return MReference::discovered(reference); }
static void reference_set_discovered(BaseObject* reference, BaseObject* value) { MReference::set_discovered(reference, value); }
static BaseObject* reference_next(BaseObject* reference) { return MReference::next(reference); }
static void reference_set_next(BaseObject* reference, BaseObject* value) { MReference::set_next(reference, value); }

#if !defined(CJCJ_SELFHOST_ZGC_CYCLE)
void ReferenceProcessor::list_append(BaseObject*& head, BaseObject*& tail, BaseObject* reference)
{
    if (head == nullptr) { head = reference; }
    else { reference_set_discovered(tail, reference); }
    tail = reference;
}
#endif

ReferenceProcessor::ReferenceProcessor(ZWorkers* workers)
    : workers(workers),
      clear_all_soft_references(true),
      encountered_count(),
      discovered_count(),
      enqueued_count(),
      discovered_list(nullptr),
      pending_list(nullptr),
      pending_list_tail(nullptr)
{
    reset_statistics();
}

ReferenceProcessor::~ReferenceProcessor() = default;

void ReferenceProcessor::set_workers(ZWorkers* value) { workers = value; }

void ReferenceProcessor::set_soft_reference_policy(bool clear_all)
{
    clear_all_soft_references = clear_all;
}

bool ReferenceProcessor::uses_clear_all_soft_reference_policy() const
{
    return clear_all_soft_references;
}

bool ReferenceProcessor::is_inactive(BaseObject* reference, BaseObject* referent, ReferenceType type) const
{
#if defined(CJCJ_SELFHOST_ZGC_CYCLE)
    // HotSpot zReferenceProcessor.cpp:142.
    BaseObject* word = type == ReferenceType::FINAL ? reference_next(reference) : referent;
    return CJCJ_ZRootsReferenceInactive(TypeIndex(type), reinterpret_cast<uintptr_t>(word)) != 0;
#else
    if (type == ReferenceType::FINAL) { return reference_next(reference) != nullptr; }
    return referent == nullptr;
#endif
}

bool ReferenceProcessor::is_strongly_live(BaseObject* referent) const
{
    // Cangjie stack objects are outside the moving heap and cannot be cleared.
    if (!Heap::IsHeapAddress(referent)) { return true; }
    ZPage* region = Heap::page(from_object(referent));
    return region->IsYoungRegion() || region->is_object_strongly_live(from_object(referent));
}

bool ReferenceProcessor::is_softly_live(BaseObject* reference, ReferenceType type) const
{
    (void)reference;
#if defined(CJCJ_SELFHOST_ZGC_CYCLE)
    // HotSpot zReferenceProcessor.cpp:162.
    return CJCJ_ZRootsReferenceSoftlyLive(TypeIndex(type), clear_all_soft_references) != 0;
#else
    if (type != ReferenceType::SOFT) {
        return false;
    }
    return !clear_all_soft_references;
#endif
}

bool ReferenceProcessor::should_discover(BaseObject* reference, ReferenceType type) const
{
    BaseObject* referent = to_object(ZBarrier::load_barrier_on_oop_field(reference_referent_addr(reference)));
    if (is_inactive(reference, referent, type)) { return false; }
    if (Heap::page(from_object(reference))->IsYoungRegion()) { return false; }
    if (is_strongly_live(referent)) { return false; }
    if (is_softly_live(reference, type)) { return false; }
    return true;
}

bool ReferenceProcessor::try_make_inactive(BaseObject* reference, ReferenceType type) const
{
    const zpointer referent = reference_referent(reference);
    if (is_null_any(referent)) { return false; }
    auto* field = reference_referent_addr(reference);
    if (type == ReferenceType::WEAK) {
        return ZBarrier::clean_barrier_on_weak_oop_field(field);
    }
    if (type == ReferenceType::FINAL) {
        if (ZBarrier::clean_barrier_on_final_oop_field(field)) {
            DCHECK(reference_next(reference) == nullptr);
            reference_set_next(reference, reference);
            return true;
        }
    } else {
        LOG(RTLOG_FATAL, "unsupported Reference type");
    }
    return false;
}

void ReferenceProcessor::discover(BaseObject* reference, ReferenceType type)
{
    discovered_count.get(worker_index())[TypeIndex(type)]++;
    if (type == ReferenceType::FINAL) {
        ZBarrier::MarkBarrierOnOldOopField(*MReference::referent_addr(reference), true);
    }
    DCHECK(!Heap::page(from_object(reference))->IsYoungRegion());
    DCHECK(reference_discovered(reference) == nullptr);
    BaseObject** list = discovered_list.addr(worker_index());
    reference_set_discovered(reference, *list);
    *list = reference;
}

bool ReferenceProcessor::discover_reference(BaseObject* reference, ReferenceType type)
{
    encountered_count.get(worker_index())[TypeIndex(type)]++;
    // SOFT/PHANTOM remain unsupported under #399; no surrogate policy.
    if (type != ReferenceType::WEAK && type != ReferenceType::FINAL) { return false; }
    if (!should_discover(reference, type)) {
        return false;
    }
    discover(reference, type);
    return true;
}

void ReferenceProcessor::process_worker_discovered_list(BaseObject* list)
{
#if defined(CJCJ_SELFHOST_ZGC_CYCLE)
    ReferenceKeepList keep {};
#else
    BaseObject* keep_head = nullptr;
    BaseObject* keep_tail = nullptr;
#endif
    for (BaseObject* reference = list; reference != nullptr;) {
        const ReferenceType type = MReference::reference_type(reference->GetTypeInfo());
        BaseObject* next = reference_discovered(reference);
        reference_set_discovered(reference, nullptr);
        if (try_make_inactive(reference, type)) {
            enqueued_count.get(worker_index())[TypeIndex(type)]++;
#if defined(CJCJ_SELFHOST_ZGC_CYCLE)
            // HotSpot zReferenceProcessor.cpp:285-331.
            if (const uint64_t previous = CJCJ_ZRootsListAppend(&keep, reference); previous != 0) {
                reference_set_discovered(reinterpret_cast<BaseObject*>(previous), reference);
            }
#else
            list_append(keep_head, keep_tail, reference);
#endif
        }
        reference = next;
        SuspendibleThreadSet::yield();
    }
#if defined(CJCJ_SELFHOST_ZGC_CYCLE)
    if (keep.head != nullptr) {
        const uint64_t old = CJCJ_ZRootsPendingPublish(pending_list.addr(), &pending_list_tail, keep.head, keep.tail);
        reference_set_discovered(keep.tail, reinterpret_cast<BaseObject*>(old));
    }
#else
    if (keep_head != nullptr) {
        BaseObject* old = __atomic_exchange_n(pending_list.addr(), keep_head, __ATOMIC_ACQ_REL);
        reference_set_discovered(keep_tail, old);
        if (old == nullptr) { pending_list_tail = keep_tail; }
    }
#endif
}

void ReferenceProcessor::work()
{
    SuspendibleThreadSetJoiner stsJoiner;
    ZPerWorkerIterator<BaseObject*> iter(&discovered_list);
    for (BaseObject** start; iter.next(&start);) {
#if defined(CJCJ_SELFHOST_ZGC_CYCLE)
        // HotSpot zReferenceProcessor.cpp:333-345.
        BaseObject* list = reinterpret_cast<BaseObject*>(CJCJ_ZRootsListTake(start));
#else
        BaseObject* list = __atomic_exchange_n(start, nullptr, __ATOMIC_ACQ_REL);
#endif
        if (list != nullptr) {
            process_worker_discovered_list(list);
        }
    }
}

void ReferenceProcessor::verify_empty() const
{
#ifdef ASSERT
    ZPerWorkerIterator<BaseObject*> iter(const_cast<ZPerWorker<BaseObject*>*>(&discovered_list));
    for (BaseObject** list; iter.next(&list);) {
        CHECK(*list == nullptr);
    }
    CHECK(pending_list.get() == nullptr);
#endif
}

void ReferenceProcessor::reset_statistics()
{
    verify_empty();
#if defined(CJCJ_SELFHOST_ZGC_CYCLE)
    // HotSpot zReferenceProcessor.cpp:358-384.
    static_assert(sizeof(Counters) == 32, "counter rows are shared with rt_zgc_cycle");
    const uint32_t count = ZPerWorkerStorage::count();
    CJCJ_ZRootsCountersReset(encountered_count.addr(0), ZPerWorkerStorage::Offset, count);
    CJCJ_ZRootsCountersReset(discovered_count.addr(0), ZPerWorkerStorage::Offset, count);
    CJCJ_ZRootsCountersReset(enqueued_count.addr(0), ZPerWorkerStorage::Offset, count);
#else
    ZPerWorkerIterator<Counters> iter_encountered(&encountered_count);
    for (Counters* counters; iter_encountered.next(&counters);) {
        for (size_t i = 0; i < REFERENCE_TYPE_COUNT; ++i) {
            (*counters)[i] = 0;
        }
    }
    ZPerWorkerIterator<Counters> iter_discovered(&discovered_count);
    for (Counters* counters; iter_discovered.next(&counters);) {
        for (size_t i = 0; i < REFERENCE_TYPE_COUNT; ++i) {
            (*counters)[i] = 0;
        }
    }
    ZPerWorkerIterator<Counters> iter_enqueued(&enqueued_count);
    for (Counters* counters; iter_enqueued.next(&counters);) {
        for (size_t i = 0; i < REFERENCE_TYPE_COUNT; ++i) {
            (*counters)[i] = 0;
        }
    }
#endif
}

void ReferenceProcessor::collect_statistics()
{
    Counters encountered = {};
    Counters discovered = {};
    Counters enqueued = {};
#if defined(CJCJ_SELFHOST_ZGC_CYCLE)
    // HotSpot zReferenceProcessor.cpp:386-441.
    for (size_t i = 0; i < REFERENCE_TYPE_COUNT; ++i) {
        encountered[i] = SumCounters(encountered_count.addr(0), i);
        discovered[i] = SumCounters(discovered_count.addr(0), i);
        enqueued[i] = SumCounters(enqueued_count.addr(0), i);
    }
#else
    ZPerWorkerConstIterator<Counters> iter_encountered(&encountered_count);
    for (const Counters* counters; iter_encountered.next(&counters);) {
        for (size_t i = 0; i < REFERENCE_TYPE_COUNT; ++i) {
            encountered[i] += (*counters)[i];
        }
    }
    ZPerWorkerConstIterator<Counters> iter_discovered(&discovered_count);
    for (const Counters* counters; iter_discovered.next(&counters);) {
        for (size_t i = 0; i < REFERENCE_TYPE_COUNT; ++i) {
            discovered[i] += (*counters)[i];
        }
    }
    ZPerWorkerConstIterator<Counters> iter_enqueued(&enqueued_count);
    for (const Counters* counters; iter_enqueued.next(&counters);) {
        for (size_t i = 0; i < REFERENCE_TYPE_COUNT; ++i) {
            enqueued[i] += (*counters)[i];
        }
    }
#endif
    ZStatReferences::set_soft(encountered[0], discovered[0], enqueued[0]);
    ZStatReferences::set_weak(encountered[1], discovered[1], enqueued[1]);
    ZStatReferences::set_final(encountered[2], discovered[2], enqueued[2]);
    ZStatReferences::set_phantom(encountered[3], discovered[3], enqueued[3]);
}

void ReferenceProcessor::soft_reference_update_clock() {}

class ZReferenceProcessorTask : public ZTask {
private:
    ReferenceProcessor* const reference_processor;
public:
    explicit ZReferenceProcessorTask(ReferenceProcessor* processor)
        : ZTask("ZReferenceProcessorTask"), reference_processor(processor) {}
    void work() override { reference_processor->work(); }
};

void ReferenceProcessor::process_references()
{
    ZStatTimerOld timer(ZSubPhaseConcurrentReferencesProcess);
    ZReferenceProcessorTask task(this);
    workers->run(&task);
    soft_reference_update_clock();
    collect_statistics();
}

void ReferenceProcessor::verify_pending_references()
{
#ifdef ASSERT
    SuspendibleThreadSetJoiner stsJoiner;
    for (BaseObject* current = pending_list.get(); current != nullptr; current = reference_discovered(current)) {
        BaseObject* referent = to_object(ZBarrier::load_barrier_on_oop_field(reference_referent_addr(current)));
        const ReferenceType type = MReference::reference_type(current->GetTypeInfo());
        DCHECK(is_inactive(current, referent, type));
        if (type == ReferenceType::FINAL) {
            DCHECK(ZPointer::is_marked_any_old(reference_referent(current)));
        }
        SuspendibleThreadSet::yield();
    }
#endif
}

void ReferenceProcessor::enqueue_references()
{
    ZStatTimerOld timer(ZSubPhaseConcurrentReferencesEnqueue);
    if (pending_list.get() == nullptr) { return; }
    verify_pending_references();
    auto& owner = Heap::GetHeap().GetFinalizerProcessor();
    {
        MonitorLocker lock(HeapMonitor());
        SuspendibleThreadSetJoiner stsJoiner;
        BaseObject* previous = owner.SwapPendingList(pending_list.get());
        reference_set_discovered(pending_list_tail, previous);
        owner.NotifyPending();
    }
    pending_list.set(nullptr);
    pending_list_tail = nullptr;
}

size_t ReferenceProcessor::Encountered(ReferenceType type) const
{
#if defined(CJCJ_SELFHOST_ZGC_CYCLE)
    return SumCounters(encountered_count.addr(0), TypeIndex(type));
#else
    size_t sum = 0;
    ZPerWorkerConstIterator<Counters> iter(&encountered_count);
    for (const Counters* counters; iter.next(&counters);) {
        sum += (*counters)[TypeIndex(type)];
    }
    return sum;
#endif
}

size_t ReferenceProcessor::Discovered(ReferenceType type) const
{
#if defined(CJCJ_SELFHOST_ZGC_CYCLE)
    return SumCounters(discovered_count.addr(0), TypeIndex(type));
#else
    size_t sum = 0;
    ZPerWorkerConstIterator<Counters> iter(&discovered_count);
    for (const Counters* counters; iter.next(&counters);) {
        sum += (*counters)[TypeIndex(type)];
    }
    return sum;
#endif
}

size_t ReferenceProcessor::Enqueued(ReferenceType type) const
{
#if defined(CJCJ_SELFHOST_ZGC_CYCLE)
    return SumCounters(enqueued_count.addr(0), TypeIndex(type));
#else
    size_t sum = 0;
    ZPerWorkerConstIterator<Counters> iter(&enqueued_count);
    for (const Counters* counters; iter.next(&counters);) {
        sum += (*counters)[TypeIndex(type)];
    }
    return sum;
#endif
}

bool ReferenceProcessor::Empty() const
{
    ZPerWorkerIterator<BaseObject*> iter(const_cast<ZPerWorker<BaseObject*>*>(&discovered_list));
    for (BaseObject** list; iter.next(&list);) {
        if (*list != nullptr) {
            return false;
        }
    }
    return pending_list.get() == nullptr;
}

// The native threads provide Cangjie's managed-entry and shutdown boundary.
// All per-reference state, queues and finalizer registration live in std.core.
extern "C" MRT_EXPORT void* MRT_ProcessFinalizers(void* argument)
{
    static_cast<FinalizerProcessor*>(argument)->Run();
    return nullptr;
}
static void* ProcessReferenceHandler(void* argument)
{
    static_cast<FinalizerProcessor*>(argument)->RunReferenceHandler();
    return nullptr;
}

FinalizerProcessor::FinalizerProcessor(ZWorkers* workers)
    : referencePending(strongStorage.Allocate()), referenceProcessor(workers) {}

FinalizerProcessor::~FinalizerProcessor() { strongStorage.Release(referencePending); }

void FinalizerProcessor::Start()
{
    handlerState = HandlerState::Waiting;
    running.store(true, std::memory_order_release);
    pthread_attr_t attr;
    size_t stackSize = CangjieRuntime::GetConcurrencyParam().thStackSize * KB;
#if defined(__linux__) || defined(hongmeng) || defined(__APPLE__)
    stackSize = std::max(stackSize, static_cast<size_t>(PTHREAD_STACK_MIN));
#endif
    CHECK_PTHREAD_CALL(pthread_attr_init, (&attr), "init reference thread attr");
    CHECK_PTHREAD_CALL(pthread_attr_setdetachstate, (&attr, PTHREAD_CREATE_JOINABLE), "joinable reference threads");
    CHECK_PTHREAD_CALL(pthread_attr_setstacksize, (&attr, stackSize), "reference thread stack");
    CHECK_PTHREAD_CALL(pthread_create, (&referenceThread, &attr, ProcessReferenceHandler, this), "reference handler");
    CHECK_PTHREAD_CALL(pthread_create, (&finalizerThread, &attr, MRT_ProcessFinalizers, this), "finalizer thread");
    CHECK_PTHREAD_CALL(pthread_attr_destroy, (&attr), "destroy reference thread attr");
    WaitStarted();
}

void FinalizerProcessor::Stop()
{
    {
        MonitorLocker lock(HeapMonitor());
        CHECK_DETAIL(running.load(std::memory_order_acquire), "invalid finalizerProcessor status");
        running.store(false, std::memory_order_release);
        lock.notify_all();
    }
    WaitStop();
}

void FinalizerProcessor::NotifyStarted()
{
    std::lock_guard<std::mutex> lock(startedLock);
    ++started;
    startedCondition.notify_all();
}

void FinalizerProcessor::WaitStarted()
{
    std::unique_lock<std::mutex> lock(startedLock);
    startedCondition.wait(lock, [this] { return started == 2; });
}

void FinalizerProcessor::WaitStop()
{
    CHECK_PTHREAD_CALL(pthread_join, (referenceThread, nullptr), "join reference handler");
    CHECK_PTHREAD_CALL(pthread_join, (finalizerThread, nullptr), "join finalizer");
    referenceThread = 0;
    finalizerThread = 0;
    started = 0;
}

void FinalizerProcessor::Notify()
{
    MonitorLocker lock(HeapMonitor());
    lock.notify_all();
}

void FinalizerProcessor::SetReferenceMethods(void* registration, void* handler, void* finalizer)
{
    MonitorLocker lock(HeapMonitor());
    registerMethod = registration;
    handlerMethod = handler;
    finalizerMethod = finalizer;
    methodsReady.store(true, std::memory_order_release);
    lock.notify_all();
}

void FinalizerProcessor::InvokeManaged(void* entry, BaseObject* argument)
{
    Mutator* mutator = Mutator::GetMutator();
    const bool wasManaged = mutator->IsManagedContext();
    mutator->SetManagedContext(true);
    const uintptr_t data = MRT_GetThreadLocalData();
    uintptr_t unit = 0;
#if defined(__aarch64__)
    // The managed Unit result uses the AArch64 indirect-result register x8.
    ExecuteCangjieStub(argument, 0, 0, entry, reinterpret_cast<void*>(data), &unit);
#else
    // Unit is an sret parameter before the explicit managed arguments.
    ExecuteCangjieStub(&unit, argument, 0, entry, reinterpret_cast<void*>(data), 0);
#endif
    mutator->SetManagedContext(wasManaged);
}

void FinalizerProcessor::Run() { RunWorker(false); }
void FinalizerProcessor::RunReferenceHandler() { RunWorker(true); }

// The worker is registered and active here: MRT_PreRunManagedCode left the
// saferegion in NewFinalizerCJThread. A pause may already own the management
// write lock and wait for this mutator, so acquire it safepoint-cooperatively.
void FinalizerProcessor::PublishWorkerMutator(Mutator& mutator)
{
    MutatorManager::Instance().AcquireMutatorManagementRLockForMutator(mutator);
    fpMutator = &mutator;
    tid = mutator.GetTid();
    MutatorManager::Instance().MutatorManagementRUnlock();
}

// Still active after the managed service returns (ScopedObjectAccess restores
// the state it found), so the same acquisition applies.
void FinalizerProcessor::RetractWorkerMutator(Mutator& mutator)
{
    MutatorManager::Instance().AcquireMutatorManagementRLockForMutator(mutator);
    fpMutator = nullptr;
    MutatorManager::Instance().MutatorManagementRUnlock();
}

void FinalizerProcessor::RunWorker(bool handler)
{
    NotifyStarted();
    {
#if defined(CJCJ_SELFHOST_ZGC_CYCLE)
        static_assert(static_cast<int>(HandlerState::Waiting) == 0 && static_cast<int>(HandlerState::Bound) == 1 &&
                      static_cast<int>(HandlerState::Unavailable) == 2, "HandlerState values are shared with rt_zgc_cycle");
        constexpr uint64_t gateWait = 0;
        constexpr uint64_t gateServe = 1;
        constexpr uint64_t gateUnavailable = 2;
        MonitorLocker lock(HeapMonitor());
        uint64_t gate = gateWait;
        while ((gate = CJCJ_ZRootsWorkerGate(handler, IsRunning(),
                                             firstPending && methodsReady.load(std::memory_order_acquire),
                                             static_cast<uint64_t>(handlerState))) == gateWait) {
            lock.wait();
        }
        if (gate == gateUnavailable) {
            handlerState = HandlerState::Unavailable;
            lock.notify_all();
        }
        if (gate != gateServe) { return; }
#else
        MonitorLocker lock(HeapMonitor());
        if (handler) {
            while (IsRunning() && !(firstPending && methodsReady.load(std::memory_order_acquire))) {
                lock.wait();
            }
            if (!(firstPending && methodsReady.load(std::memory_order_acquire))) {
                handlerState = HandlerState::Unavailable;
                lock.notify_all();
                return;
            }
        } else {
            while (handlerState == HandlerState::Waiting) { lock.wait(); }
            if (handlerState != HandlerState::Bound) { return; }
        }
#endif
    }
    if (!RunBoundWorker(handler, NewFinalizerCJThread()) && handler) {
        MonitorLocker lock(HeapMonitor());
        handlerState = HandlerState::Unavailable;
        lock.notify_all();
    }
}

// jvm.cpp:2992-3004 / javaThread.cpp:2017-2021: a service thread whose native
// creation failed never runs its body. NewFinalizerCJThread returns null before
// any identity is bound (CjScheduler.cpp), so neither worker may publish,
// enter managed code, or tear down a mutator it does not have.
bool FinalizerProcessor::RunBoundWorker(bool handler, void* carrier)
{
    Mutator* mutator = carrier == nullptr ? nullptr : ThreadLocal::GetMutator();
    if (mutator == nullptr) {
        LOG(RTLOG_ERROR, "%s worker has no bound mutator (carrier %p); the service is not started",
            handler ? "reference handler" : "finalizer", carrier);
        return false;
    }
    if (handler) {
        MonitorLocker lock(HeapMonitor());
        handlerState = HandlerState::Bound;
        lock.notify_all();
    } else {
        PublishWorkerMutator(*mutator);
    }
    {
        ScopedObjectAccess access;
        InvokeManaged(handler ? handlerMethod : finalizerMethod, nullptr);
        CHECK_DETAIL(!ExceptionManager::HasPendingException(), "Reference service exited with an exception");
    }
    if (!handler) {
        RetractWorkerMutator(*mutator);
    }
    EndFinalizerCJThread();
    return true;
}

BaseObject* FinalizerProcessor::RegisterFinalizer(BaseObject* object)
{
    // instanceKlass.cpp:1919-1932: the argument remains an updatable root
    // throughout the managed allocation of its distinct FinalReference.
    BaseObject* result;
    {
        ScopedObjectAccess access;
        Mutator* mutator = Mutator::GetMutator();
        HandleMark mark(*mutator);
        Handle handle(mutator, object);
        CHECK_DETAIL(methodsReady.load(std::memory_order_acquire), "core Reference methods are not published");
        InvokeManaged(registerMethod, handle());
        result = handle();
    }
    if (ExceptionManager::HasPendingException()) {
        ExceptionManager::CheckAndThrowPendingException("Finalizer.register");
    }
    return result;
}

BaseObject* FinalizerProcessor::SwapPendingList(BaseObject* head)
{
    CHECK_DETAIL(HeapMonitor().owned_by_self(), "pending swap requires Heap_lock ownership");
    BaseObject* previous = NativeAccess<>::oop_load(referencePending);
    NativeAccess<>::oop_store(referencePending, head);
    return previous;
}

void FinalizerProcessor::NotifyPending()
{
    CHECK_DETAIL(HeapMonitor().owned_by_self(), "pending publication requires Heap_lock ownership");
    firstPending = true;
    HeapMonitor().notify_all();
}

bool FinalizerProcessor::HasPendingList() const
{
    CHECK_DETAIL(HeapMonitor().owned_by_self(), "pending predicate requires Heap_lock ownership");
#if defined(CJCJ_SELFHOST_ZGC_CYCLE)
    return CJCJ_ZRootsPendingPresent(untype(referencePending->GetFieldValue(std::memory_order_acquire)),
                                     ZPointerAllMetadataMask) != 0;
#else
    return !is_null_any(referencePending->GetFieldValue(std::memory_order_acquire));
#endif
}

BaseObject* FinalizerProcessor::WaitPending()
{
    ScopedObjectAccess access;
    MonitorLocker lock(HeapMonitor());
    while (IsRunning() && !HasPendingList()) { lock.wait(); }
    // No raw head survives a blocking transition. Resolve the updatable root
    // only after returning active and reacquiring Heap_lock.
    return SwapPendingList(nullptr);
}

// The service CJThread is bound to its native thread without going through the scheduler, so it
// stays READY. Report RUNNING while a finalizer body executes and restore the state afterwards.
class FinalizerCJThreadStateGuard {
public:
    explicit FinalizerCJThreadStateGuard(void* cjthread)
        : cjthread(cjthread), previousState(CJThreadGetState(cjthread))
    {
        CJThreadSetState(cjthread, CJTHREAD_RUNNING);
    }

    ~FinalizerCJThreadStateGuard() { CJThreadSetState(cjthread, previousState); }

private:
    void* cjthread;
    int previousState;
};

void FinalizerProcessor::InvokeFinalize(BaseObject* object)
{
    {
        ScopedObjectAccess access;
        Mutator* mutator = Mutator::GetMutator();
        HandleMark mark(*mutator);
        Handle handle(mutator, object);
        TypeInfo* klass = handle()->GetTypeInfo();
        FuncRef method = klass->GetFinalizeMethod();
        CHECK_DETAIL(method != nullptr, "FinalReference referent has no finalize method");
        const bool wasManaged = mutator->IsManagedContext();
        mutator->SetManagedContext(true);
        {
            FinalizerCJThreadStateGuard stateGuard(ThreadLocal::GetForeignCJThread());
            ExecuteCangjieStub(handle(), klass, 0, reinterpret_cast<void*>(method),
                               reinterpret_cast<void*>(MRT_GetThreadLocalData()), 0);
        }
        mutator->SetManagedContext(wasManaged);
    }
    if (ExceptionManager::HasPendingException()) {
        ExceptionManager::CheckAndThrowPendingException("Finalizer.invokeFinalize");
    }
}

extern "C" void MCC_SetReferenceMethods(void* registration, void* handler, void* finalizer)
{
    Heap::GetHeap().GetFinalizerProcessor().SetReferenceMethods(registration, handler, finalizer);
}
#if defined(_WIN64) || defined(__linux__) || defined(__APPLE__)
// WaitPending blocks inside Monitor::wait (MutatorBlockInVMPreprocess enters a
// saferegion and polls safepoints on exit), so managed callers must enter via
// CalleeSavedStub.S to keep callee-saved stack pointers visible to GC.
extern "C" BaseObject* MCC_ReferenceWaitPending()
#else
extern "C" MRT_EXPORT BaseObject* CJ_MCC_ReferenceWaitPending()
#endif
{
    return Heap::GetHeap().GetFinalizerProcessor().WaitPending();
}
extern "C" MRT_EXPORT bool CJ_MCC_ReferenceRuntimeRunning()
{
    return Heap::GetHeap().GetFinalizerProcessor().IsRunning();
}
extern "C" MRT_EXPORT int64_t CJ_MCC_ReferenceNanoTime() { return TimeUtil::NanoSeconds(); }
#if defined(_WIN64) || defined(__linux__) || defined(__APPLE__)
// The managed caller can retain stack pointers in callee-saved registers.
// Keep its slots visible across the native frame and nested managed finalizer
// through the public CalleeSavedStub.S entry, as for other managed callbacks.
extern "C" void MCC_ReferenceInvokeFinalize(BaseObject* object)
#else
extern "C" MRT_EXPORT void CJ_MCC_ReferenceInvokeFinalize(BaseObject* object)
#endif
{
    FinalizerProcessor::InvokeFinalize(object);
}
} // namespace MapleRuntime
