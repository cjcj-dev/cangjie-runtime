#include "Heap/z/zAbort.inline.hpp"
// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include "Heap/z/zHeap.hpp"
#include "Mutator/VMOperation.h"
#include "Heap/z/zHeapIterator.hpp"
#include "Heap/z/zFlatArray.inline.hpp"
#include "Heap/z/zIterator.inline.hpp"
#include "Heap/z/zVerify.hpp"
#include "Heap/z/zMark.hpp"
#include "Heap/z/zRootsIterator.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <condition_variable>
#include <iterator>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <unistd.h>

#include "Concurrency/CJThreadModel/CJThreadModel.h"
#include "Heap/z/zStoreBarrierBuffer.hpp"
#include "Heap/z/zDirector.hpp"
#include "Heap/z/zMark.hpp"
#include "Heap/z/zBreakpoint.hpp"
#include "Heap/z/zMarkPartialArray.hpp"
#include "Heap/z/zMarkStack.hpp"
#include "Heap/z/zRelocationSetSelector.hpp"
#include "Heap/z/zTask.hpp"
#include "Heap/z/zWorkers.inline.hpp"
#include "Heap/z/zMark.hpp"
#include "Heap/z/zAddress.inline.hpp"
#include "Heap/z/zGeneration.inline.hpp"
#include "Heap/z/zBarrier.inline.hpp"
#include "Common/SuspendibleThreadSet.h"
#include "Heap/z/zUncoloredRoot.inline.hpp"
#include "Heap/z/zStackWatermark.hpp"
#include "Mutator/MutatorManager.h"
#include "Mutator/Mutator.inline.h"
#include "Mutator/Handshake.h"
#include "Heap/z/zReferenceProcessor.hpp"
#include "ObjectModel/MArray.inline.h"
#include "UnwindStack/StackFrameCursor.h"
#include "ObjectModel/RefField.inline.h"
#include "TypeInfoManager.h"
#include "Heap/z/zRelocate.hpp"

namespace MapleRuntime {

namespace {
// ZGC zMark.cpp:703-708,827-828,883: both generations use this thread closure.
// Cangjie has no return statepoint: retain the saved head color for the full
// scan and expand stack objects/headerless records before visiting heap slots.
class MarkThreadClosure {
public:
    MarkThreadClosure()
    {
        ZThreadLocalAllocBuffer::reset_statistics();
    }
    // ZGC zMark.cpp:699-701: publish TLAB statistics when root scanning ends.
    ~MarkThreadClosure()
    {
        ZThreadLocalAllocBuffer::publish_statistics();
    }
    static StackWatermarkProcessOopClosure::RootFunction root_function() { return ZUncoloredRoot::mark; }
    void DoThread(Mutator& mutator)
    {
        StackWatermarkSet::finish_processing(mutator, reinterpret_cast<void*>(root_function()));
        ZThreadLocalAllocBuffer::update_stats(mutator);
    }
};
} // namespace


namespace {
// ZMarkOopClosure (zMark.cpp:666-670). P08 owns the missing dedicated old
// mark barrier; this adapter consumes the existing old publication producer.
    class MarkOopClosure {
    public:
        void DoOop(NativeSlot& slot) const
        {
            ZBarrier::MarkBarrierOnOopField(slot, false);
        }
    };

// ZGC zMark.cpp:711-795. The scheduler holds the carrier lock while
// these closures inspect and publish the saved guard.
class MarkNMethodClosure {
public:
    void DoNMethod(CJThreadRoot& root)
    {
        if (!root.is_armed()) { return; }
        ZUncoloredRootMarkOopClosure closure(root.saved_color());
        OopClosure& mark = closure;
        root.oops_do([&](RootSlot& slot) { mark.do_oop(&HeapSlotAt<>(static_cast<void*>(&slot))); });
        root.guard_with(ZPointerStoreGoodMask);
    }
};
class MarkYoungNMethodClosure {
public:
    void DoNMethod(CJThreadRoot& root)
    {
        if (!root.is_armed()) { return; }
        const uintptr_t oldMarked = root.saved_color() & ZPointerMarkedOldMask;
        const uintptr_t nextColor = ZPointerLoadGoodMask | ZPointerMarkedYoung | oldMarked | ZPointerRemembered;
        ZUncoloredRootMarkYoungOopClosure closure(root.saved_color());
        OopClosure& mark = closure;
        root.oops_do([&](RootSlot& slot) { mark.do_oop(&HeapSlotAt<>(static_cast<void*>(&slot))); });
        root.guard_with(nextColor);
    }
};

// ZMarkOldRootsTask, zMark.cpp:797-834. Root results are published to the
// generation mark domain by closures, then flushed by each participating worker.
class MarkOldRootsTask final : public ZTask {
public:
    explicit MarkOldRootsTask(unsigned workers)
        : ZTask("ZMarkOldRootsTask"), rootsColored(workers, ZGenerationIdOptional::old),
          rootsUncolored(ZGenerationIdOptional::old) {}
    void work() override
    {
        rootsColored.Apply([&](NativeSlot& slot) {
            coloredClosure.DoOop(slot);
        });
        rootsUncolored.Apply([&](Mutator& mutator) {
            threadClosure.DoThread(mutator);
        }, [&](CJThreadRoot& root) { carrierClosure.DoNMethod(root); });
        // Cross-VM ownership roots remain pending alignment under #1334.
        if (!foreignClaimed.exchange(true, std::memory_order_relaxed)) {
            Heap::GetHeap().cross_vm().VisitSurrectedExportRoots([](BaseObject* object) {
                if (Heap::IsHeapAddress(object)) {
                    ZBarrier::Mark<false, false, true, false>(from_object(object));
                }
            });
        }
        // zMark.cpp:830-834: flush and free worker stacks for both generations
        // here, since the set of workers executing during root scanning can be
        // different from the set of workers executing during mark.
        ThreadLocal::FlushCurrentThreadMarkStacks();
    }
private:
    RootsIteratorStrongColored rootsColored;
    RootsIteratorStrongUncolored rootsUncolored;
    MarkOopClosure coloredClosure;
    MarkThreadClosure threadClosure;
    MarkNMethodClosure carrierClosure;
    std::atomic<bool> foreignClaimed{false};
};
} // namespace

void ZMark::EnumAllCommonRoots(ZWorkers& workers)
{
    CHECK_DETAIL(Heap::GetHeap().old().MarkPtr() != nullptr, "old mark domain must start before roots");
    MarkOldRootsTask task(workers.active_workers());
    workers.run(&task);
}

namespace {
// ZMarkYoungOopClosure, zMark.cpp:678-681.
class MarkYoungOopClosure {
public:
    void DoOop(NativeSlot& slot) const
    {
        ZBarrier::MarkYoungGoodBarrierOnOopField(slot);
    }
};

// ZMarkYoungRootsTask, zMark.cpp:852-891. Colored roots share one closure;
// Cangjie's stack/value-root scanner replaces HotSpot thread/nmethod closures.
class MarkYoungRootsTask final : public ZTask {
public:
    explicit MarkYoungRootsTask(unsigned workers)
        : ZTask("ZMarkYoungRootsTask"), rootsColored(workers, ZGenerationIdOptional::young),
          rootsUncolored(ZGenerationIdOptional::young) {}

    void work() override
    {
        rootsColored.Apply([this](NativeSlot& slot) {
            coloredClosure.DoOop(slot);
        });
        rootsUncolored.Apply([&](Mutator& mutator) { threadClosure.DoThread(mutator); },
                             [&](CJThreadRoot& root) { carrierClosure.DoNMethod(root); });
        // Cross-VM ownership roots remain pending alignment under #1334.
        if (!foreignClaimed.exchange(true, std::memory_order_relaxed)) {
            Heap::GetHeap().cross_vm().VisitMinorValueRoots([](BaseObject* object) {
                if (Heap::IsHeapAddress(object)) {
                    ZBarrier::Mark<false, false, true, false>(from_object(object));
                }
            });
        }
        // zMark.cpp:887-891: flush and free worker stacks for both generations.
        ThreadLocal::FlushCurrentThreadMarkStacks();
    }
private:
    RootsIteratorAllColored rootsColored;
    MarkYoungOopClosure coloredClosure;
    MarkThreadClosure threadClosure;
    MarkYoungNMethodClosure carrierClosure;
    std::atomic<bool> foreignClaimed{false};
    RootsIteratorAllUncolored rootsUncolored;
};
} // namespace

void ZMark::VisitMinorRoots()
{
    MarkYoungRootsTask task(Heap::GetHeap().young().Workers()->active_workers());
    SuspendibleThreadSetJoiner joiner;
    (*(*ZGeneration::young()).Workers()).run(&task);

}

#if defined(MRT_TESTABLE_INTERNALS)
namespace {
std::atomic<void (*)(ZMark*)> taskJoinedCallback{nullptr};
}
void ZMark::SetTaskJoinedCallback(void (*callback)(ZMark*))
{
    taskJoinedCallback.store(callback, std::memory_order_release);
}
#endif

class ZMarkTask : public ZRestartableTask {
public:
    explicit ZMarkTask(ZMark* mark)
        : ZRestartableTask("ZMarkTask"), mark(mark)
    {
        mark->PrepareWork();
    }
    ~ZMarkTask() { mark->FinishWork(); }

    void resize_workers(uint32_t workers) override { mark->ResizeWorkers(workers); }

    void work() override
    {
        SuspendibleThreadSetJoiner stsJoiner;
#if defined(MRT_TESTABLE_INTERNALS)
        if (auto callback = taskJoinedCallback.load(std::memory_order_acquire)) {
            callback(mark);
        }
#endif
        mark->FollowWorkComplete();
        Heap::GetHeap().mark_flush(ThreadLocal::GetGCData());
    }

private:
    ZMark* const mark;
};

void ZMark::ProcessFinalizers()
{
    FinalizerProcessor& fp = Heap::GetHeap().GetFinalizerProcessor();
    fp.ProcessReferences();
}

bool ZMark::FlushGCDataMarkProducers(ThreadGCData& data, ZMark* domain)
{
    return domain != nullptr && data.FlushMarkStacks(*domain);
}

bool ZMark::FlushGCDataMarkProducers(ThreadGCData& data)
{
    const bool young = ZMark::FlushGCDataMarkProducers(data, Heap::GetHeap().young().MarkPtr());
    return ZMark::FlushGCDataMarkProducers(data, Heap::GetHeap().old().MarkPtr()) || young;
}

bool ZMark::FlushThreadMarkProducers(ThreadLocalData* tls)
{
    bool published = ZMark::FlushThreadMarkProducers(tls, Heap::GetHeap().young().MarkPtr());
    return ZMark::FlushThreadMarkProducers(tls, Heap::GetHeap().old().MarkPtr()) || published;
}

bool ZMark::FlushThreadMarkProducers(ThreadLocalData* tls, ZMark* domain)
{
    if (tls == nullptr || domain == nullptr) {
        return false;
    }
    return ThreadLocal::FlushMarkStacks(tls, *domain);
}
} // namespace MapleRuntime

// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#include "Heap/z/zVerify.hpp"
#include "Heap/z/zMark.hpp"
#include "Heap/z/zMarkStack.hpp"
#include "Heap/z/zMark.hpp"

#include <algorithm>
#include "Base/CString.h"
#include "Common/Runtime.h"
#include "Concurrency/CJThreadModel/CJThreadModel.h"
#include "Heap/z/zThreadLocalAllocBuffer.hpp"
#include "Heap/z/zStoreBarrierBuffer.hpp"
#include "Heap/z/zMarkPartialArray.hpp"
#include "Heap/z/zMark.hpp"
#include "ObjectModel/RefField.inline.h"


namespace MapleRuntime {
} // namespace MapleRuntime

// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#include "Heap/z/zVerify.hpp"
#include "Heap/z/zMark.hpp"
#include "Heap/z/zMarkStack.hpp"
#include "Heap/z/zMark.hpp"

#include <algorithm>
#include "Base/CString.h"
#include "Common/Runtime.h"
#include "Concurrency/CJThreadModel/CJThreadModel.h"
#include "Heap/z/zThreadLocalAllocBuffer.hpp"
#include "Heap/z/zStoreBarrierBuffer.hpp"
#include "Heap/z/zMarkPartialArray.hpp"
#include "Heap/z/zMark.hpp"
#include "ObjectModel/RefField.inline.h"



// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#include "Heap/z/zVerify.hpp"
#include "Heap/z/zMark.hpp"
#include "Heap/z/zMarkStack.hpp"
#include "Heap/z/zMark.hpp"

#include <algorithm>
#include "Base/CString.h"
#include "Common/Runtime.h"
#include "Concurrency/CJThreadModel/CJThreadModel.h"
#include "Heap/z/zThreadLocalAllocBuffer.hpp"
#include "Heap/z/zStoreBarrierBuffer.hpp"
#include "Heap/z/zMarkPartialArray.hpp"
#include "Heap/z/zMark.hpp"
#include "ObjectModel/RefField.inline.h"


namespace MapleRuntime {


} // namespace MapleRuntime

// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#include "Heap/z/zMark.hpp"

#include "Base/Log.h"
#include "Heap/z/zWorkers.hpp"
#include "Mutator/MutatorManager.h"
#include "Heap/z/zMark.hpp"

namespace MapleRuntime {

static bool StealLocalRound(MarkContext& context, MarkStripeSet& stripes)
{
    MarkThreadLocalStacks& stacks = context.Stacks();
    MarkStripe* const home = context.Stripe();
    for (MarkStripe* victim = stripes.Next(home); victim != home; victim = stripes.Next(victim)) {
        MarkStripeStack* stack = stacks.StealLocal(stripes, victim);
        if (stack != nullptr) {
            stacks.Install(stripes, home, stack);
            return true;
        }
    }
    return false;
}

static bool StealGlobalRound(MarkContext& context, MarkingSMR& smr, MarkStripeSet& stripes, size_t workerId)
{
    MarkThreadLocalStacks& stacks = context.Stacks();
    MarkStripe* const home = context.Stripe();
    for (MarkStripe* victim = stripes.Next(home); victim != home; victim = stripes.Next(victim)) {
        MarkStripeStack* stack = victim->StealStack(smr, workerId);
        if (stack != nullptr) {
            stacks.Install(stripes, home, stack);
            return true;
        }
    }
    return false;
}

bool ZMark::RebalanceWork(MarkContext& context, size_t workerId)
{
    const size_t assumed = context.NStripes();
    const size_t nstripes = stripes.NStripes();
    if (assumed != nstripes) {
        context.SetNStripes(nstripes);
    } else if (nstripes < stripes.CalculateNStripes(nworkers) && stripes.IsCrowded()) {
        const size_t restored = nstripes << 1;
        if (stripes.TrySetNStripes(nstripes, restored)) {
            context.SetNStripes(restored);
        }
    }
    MarkStripe* const stripe = stripes.StripeForWorker(nworkers, workerId);
    if (context.Stripe() != stripe) {
        context.SetStripe(stripe);
        (void)context.Stacks().Flush(stripes);
    } else if (!terminate.Saturated()) {
        (void)context.Stacks().Flush(stripes);
    }
    // ZGC 5b2d6991a1279d375f9a3c00c7bcd0bbcc7081d6 zMark.cpp:466-468.
    SuspendibleThreadSet::yield();
    return ZAbort::should_abort() || (gcWorkers != nullptr && gcWorkers->should_worker_resize());
}

#if defined(CJCJ_SELFHOST_ZGC_HEAP)
// Marks every parked object. Returns whether there was one, since marking it may have pushed new work.
bool ZMark::MarkDeferred(MarkContext& context)
{
    MarkLiveCache& cache = context.Cache();
    cache.SetDefersMarks(false);
    bool any = false;
    uint64_t address = 0;
    ZPage* page = nullptr;
    while (cache.TakeDeferredMark(address, page)) {
        any = true;
        MarkObject<false, true, true, false>(to_zaddress(address), page, &context.Stacks(), &cache);
    }
    return any;
}
#endif

bool ZMark::Drain(MarkContext& context, size_t workerId)
{
    MarkStackEntry entry;
    size_t processed = 0;
    context.SetStripe(stripes.StripeForWorker(nworkers, workerId));
    context.SetNStripes(stripes.NStripes());
#if defined(CJCJ_SELFHOST_ZGC_HEAP)
    // Parked objects count as this worker's work: the ring is empty whenever Drain returns, so stealing,
    // termination and worker resizing never see a stack that looks empty while marks are outstanding.
    do {
        context.Cache().SetDefersMarks(true);
        while (context.Stacks().Pop(smr, workerId, stripes, context.Stripe(), entry)) {
            MarkAndFollow(context, entry);
            if ((processed++ & 31) == 0 && RebalanceWork(context, workerId)) {
                if (MarkDeferred(context)) {
                    (void)context.Stacks().Flush(stripes);
                }
                return false;
            }
        }
    } while (MarkDeferred(context));
    return true;
#else
    while (context.Stacks().Pop(smr, workerId, stripes, context.Stripe(), entry)) {
        MarkAndFollow(context, entry);
        if ((processed++ & 31) == 0 && RebalanceWork(context, workerId)) {
            return false;
        }
    }
    return true;
#endif
}

bool ZMark::FollowWork(bool partial)
{
    const uint32_t workerId = WorkerThread::worker_id();
    MarkContext context(nworkers, workerId, stripes, Stacks());
    return FollowWork(context, partial);
}

bool ZMark::FollowWork(MarkContext& context, bool partial)
{
    const uint32_t workerId = WorkerThread::worker_id();
    for (;;) {
        if (!Drain(context, workerId)) {
            terminate.Leave();
            return false;
        }
        if (StealLocalRound(context, stripes) ||
            StealGlobalRound(context, smr, stripes, workerId)) {
            continue;
        }
        if (partial) {
            return true;
        }
        if (TryProactiveFlush(workerId)) {
            continue;
        }
        if (terminate.TryTerminate(stripes, context.NStripes())) {
            return true;
        }
    }
}

ZMark::ZMark(size_t capacity, MarkingStacks::MarkingGeneration generation)
    : stripes(capacity), generation(generation)
{
    stripes.SetTerminate(&terminate);
}

size_t ZMark::CalculateNStripes(size_t workers) const
{
    return stripes.CalculateNStripes(workers);
}

void ZMark::Start()
{
    if (ZVerifyMarking) { verify_all_stacks_empty(); }

    nproactiveflush = 0;
    nterminateflush = 0;
    ntrycomplete = 0;
    ncontinue = 0;
    CHECK_DETAIL(gcWorkers != nullptr, "ZMark::start requires workers");
    nworkers = gcWorkers->active_workers();
    targetNStripes = CalculateNStripes(nworkers);
    stripes.SetNStripes(targetNStripes);
    terminate.Reset(nworkers);
    // zMark.cpp:118-123: stripe count goes to the generation's mark account.
    const ZGenerationId statId =
        generation == MarkingStacks::MarkingGeneration::YOUNG ? ZGenerationId::young : ZGenerationId::old;
    (*ZGeneration::generation(static_cast<ZGenerationId>(statId))).StatMark()->AtMarkStart(targetNStripes);
}

void ZMark::PrepareWork()
{
    nworkers = gcWorkers->active_workers();
    targetNStripes = CalculateNStripes(nworkers);
    stripes.SetNStripes(targetNStripes);
    terminate.Reset(nworkers);
    workNProactiveFlush.store(0, std::memory_order_relaxed);
    workNTerminateFlush.store(0, std::memory_order_relaxed);
}

void ZMark::FollowWorkComplete()
{
    (void)FollowWork(false);
}

bool ZMark::FollowWorkPartial()
{
    return FollowWork(true);
}

void ZMark::MarkFollow()
{
    for (;;) {
        ZMarkTask task(this);
        gcWorkers->run(&task);
        if (ZAbort::should_abort() || !TryTerminateFlush()) {
            break;
        }
    }
}

// ZGC zMark.cpp:173-175: classify reference arrays before choosing the follower.
bool ZMark::is_array(TypeInfo* type)
{
    TypeInfo* const component = type->IsRawArray() ? type->GetComponentTypeInfo() : nullptr;
    return component != nullptr &&
           (component->IsObjectType() || component->IsArrayType() || component->IsInterface());
}

void ZMark::MarkAndFollow(MarkContext& ctx, const MarkStackEntry& entry)
{
    const bool finalizable = entry.finalizable();
    if (entry.partial_array()) {
        follow_partial_array(ctx, entry, finalizable);
        return;
    }

    const zaddress address = ZOffset::address(to_zoffset(entry.object_address()));
    const bool mark = entry.mark();
    bool incLive = entry.inc_live();
    const bool follow = entry.follow();
    ZPage* const page = Heap::page(address);
    CHECK_DETAIL(page->IsRelocatable(), "mark consumer requires a relocatable page");
    if (mark && !page->mark_object(address, finalizable, incLive)) {
        return;
    }
    BaseObject* const object = to_object(address);
    if (!follow && !incLive) { return; }
    TypeInfo* const klass = object->GetTypeInfoInline();
    if (incLive) {
        const size_t bytes = AlignUp(object->GetSize(klass), page->object_alignment());
        ctx.Cache().IncLive(page, bytes);
    }
    if (follow && (klass->HasRefField() || klass->IsReferenceType())) {
        if (is_array(klass)) {
            follow_array_object(ctx, reinterpret_cast<MArray*>(object), finalizable);
            return;
        }
        if (klass->IsRawArray() && !ZVerifyOops) {
            const size_t ref = ZFlatArray::PairReferenceOffset(klass->GetComponentTypeInfo());
            if (ref != ZFlatArray::NoReference) {
                DCHECK(!object->IsInvisibleObject());
                auto* array = static_cast<MArray*>(object);
                auto* start = reinterpret_cast<zpointer*>(array->ConvertToCArray() + ref);
                follow_array_elements(ctx, start, array->GetLength(), finalizable, 2);
                return;
            }
        }
        follow_object(ctx, object, klass, finalizable);
    }
}

void ZMark::ResizeWorkers(size_t workers)
{
    CHECK_DETAIL(workers != 0, "mark domain needs a worker");
    nworkers = workers;
    targetNStripes = CalculateNStripes(workers);
    stripes.SetNStripes(targetNStripes);
    terminate.Reset(workers);
}

void ZMark::FinishWork()
{
    nproactiveflush += workNProactiveFlush.load(std::memory_order_relaxed);
    nterminateflush += workNTerminateFlush.load(std::memory_order_relaxed);
}



MarkThreadLocalStacks& ZMark::Stacks()
{
    return ThreadLocal::GetMarkStacks(*this);
}

bool ZMark::FlushStacks()
{
    return ThreadLocal::FlushMarkStacks(ThreadLocal::GetThreadLocalData(), *this);
}

namespace {
bool FlushTargetGCData(ThreadGCData& data, ZMark* domain)
{
    if (domain != nullptr) { return domain->Flush(data); }
    const bool young = Heap::GetHeap().young().Mark().Flush(data);
    return Heap::GetHeap().old().Mark().Flush(data) || young;
}

} // namespace

bool ZMark::FlushThreadLocal(ThreadLocalData* tls, ZMark* domain)
{
    if (tls == nullptr) {
        return false;
    }
    bool published = false;
    if (tls->nativeGCData != nullptr && tls->nativeGCData != tls->gcData) {
        published = FlushTargetGCData(*tls->nativeGCData, domain);
    }
    if (tls->gcData != nullptr) {
        published = FlushTargetGCData(*tls->gcData, domain) || published;
    }
    return (domain == nullptr ? ZMark::FlushThreadMarkProducers(tls)
                              : ZMark::FlushThreadMarkProducers(tls, domain)) || published;
}

// ZGC zMark.cpp:535-585: one closure for managed and native owners.
class ZMarkFlushStacksHandshakeClosure : public HandshakeClosure {
public:
    explicit ZMarkFlushStacksHandshakeClosure(ZMark* domain)
        : HandshakeClosure("ZMarkFlushStacks"), domain_(domain), flushed_(false) {}
    void do_thread(Mutator* thread) override { do_thread(thread->GetGCData()); }
    void do_thread(ThreadGCData& data)
    {
        if (FlushTargetGCData(data, domain_)) { flushed_.store(true, std::memory_order_release); }
    }
    bool flushed() const { return flushed_.load(std::memory_order_acquire); }
private:
    ZMark* const domain_;
    std::atomic<bool> flushed_;
};

class VM_ZMarkFlushOperation final : public VMOperation {
public:
    explicit VM_ZMarkFlushOperation(ZMarkFlushStacksHandshakeClosure* cl) : cl_(cl) {}
    const char* name() const override { return "ZMarkFlushOperation"; }
    bool evaluate_at_safepoint() const override { return false; }
    bool is_gc_operation() const override { return true; }
    void doit() override
    {
        // A native VM thread has no Mutator; its owner is nativeGCData.
        cl_->do_thread(ThreadLocal::GetNativeGCData());
    }
private:
    ZMarkFlushStacksHandshakeClosure* const cl_;
};

bool ZMark::FlushNativeOwners(ZMark* domain)
{
    // OpenJDK zMark.cpp:960-966: pause-time mark end flushes only non-Java
    // (native) threads; managed mutators were flushed by the preceding
    // concurrent handshake and watermark protocol.
    ZMarkFlushStacksHandshakeClosure cl(domain);
    ThreadGCData::VisitNativeOwners([&](ThreadGCData& data, ThreadLocalData*) {
        cl.do_thread(data);
    });
    return cl.flushed();
}

bool ZMark::HandshakeFlush(ZMark* domain)
{
    // OpenJDK zMark.cpp:587-595: ZMark::flush unconditionally runs a global
    // handshake and VM-thread flush through VMThread. Never short-circuit on
    // global WorldStopped(): a concurrent young pause stops the world on
    // VMThread while the major driver or worker 0 calls Flush(), and
    // VMThread::execute serializes behind that pause instead of skipping
    // managed mutators.
    CHECK_DETAIL(!MutatorManager::Instance().WorldStoppedByCurrentThread(),
                 "HandshakeFlush must not run on the thread holding StopTheWorld");
    ZMarkFlushStacksHandshakeClosure cl(domain);
    VM_ZMarkFlushOperation vmCl(&cl);
    Handshake::execute(&cl);
    VMThread::execute(&vmCl);
    return cl.flushed();
}

bool ZMark::Flush()
{
    return HandshakeFlush(this) || !stripes.IsEmpty();
}

// ZGC zMark.cpp:998-1004: buffer processing may produce more stack work.
bool ZMark::Flush(ThreadGCData& data)
{
    // OpenJDK zMark.cpp:998-1004. Native owners publish mark stacks only.
    if (!data.managedOwner) {
        std::lock_guard<std::mutex> lock(data.nativeFlushLock);
        return data.FlushMarkStacks(*this);
    }
    if (!data.storeBarrierBuffer->IsEmpty()) { data.storeBarrierBuffer->Flush(); }
    return data.FlushMarkStacks(*this);
}

bool ZMark::Flush(ThreadLocalData* tls)
{
    return FlushThreadLocal(tls, this);
}

bool ZMark::FlushThread(ThreadLocalData* tls)
{
    return FlushThreadLocal(tls, nullptr);
}

bool ZMark::FlushAllGenerations()
{
    if (MutatorManager::Instance().WorldStoppedByCurrentThread()) {
        return FlushNativeOwners(nullptr);
    }
    return HandshakeFlush(nullptr);
}

bool ZMark::TryProactiveFlush(size_t workerId)
{
    constexpr size_t proactiveFlushMax = 10;
    if (workerId != 0) {
        return false;
    }
    if (workNProactiveFlush.load(std::memory_order_relaxed) == proactiveFlushMax) {
        return false;
    }
    workNProactiveFlush.fetch_add(1, std::memory_order_relaxed);
    SuspendibleThreadSetLeaver stsLeaver;
    return Flush();
}

bool ZMark::TryTerminateFlush()
{
    workNTerminateFlush.fetch_add(1, std::memory_order_relaxed);
    terminate.SetResurrected(false);
    if (ZVerifyMarking) { verify_worker_stacks_empty(); }
    return Flush() || terminate.Resurrected();
}

bool ZMark::TryEnd()
{
    if (terminate.Resurrected()) {
        return false;
    }
    // OpenJDK zMark.cpp:954-971: resurrected, then non-Java flush; empty stripes => complete.
    const bool flushedSelf = Flush(ThreadLocal::GetThreadLocalData());
    const bool published = FlushNativeOwners(this);
    if (flushedSelf || FlushStacks() || published || !stripes.IsEmpty()) {
        return false;
    }
    return true;
}

bool ZMark::End()
{
    if (!TryEnd()) {
        ++ncontinue;
        return false;
    }
    if (ZVerifyMarking) { verify_all_stacks_empty(); }
    // zMark.cpp:983-987: completed mark publishes its flush/continue counters.
    const ZGenerationId statId =
        generation == MarkingStacks::MarkingGeneration::YOUNG ? ZGenerationId::young : ZGenerationId::old;
    (*ZGeneration::generation(static_cast<ZGenerationId>(statId))).StatMark()->AtMarkEnd(nproactiveflush, nterminateflush,
                                                                 ntrycomplete, ncontinue);
    return true;
}

void ZMark::Free()
{
    smr.free();
}

} // namespace MapleRuntime

#include "Heap/z/zMarkTerminate.inline.hpp"

// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
#include "Heap/z/zMark.hpp"
#include "Heap/z/zVerify.hpp"
#include "Heap/z/zMark.hpp"
#include "Mutator/MutatorManager.h"
#include "Mutator/ThreadLocal.h"
namespace MapleRuntime {
// ZGC zMark.cpp:1022-1035. The coordinator inspects the containers owned
// by each thread; verification neither flushes nor creates work.
void ZMark::verify_all_stacks_empty() const
{
    const size_t index = generation == MarkingStacks::MarkingGeneration::YOUNG ? 0 : 1;
    MutatorManager::Instance().VisitMarkingThreads([&](const ThreadGCData* data) {
        CHECK_DETAIL(data->markStacks[index].IsEmpty(),
                     "Thread marking stack is not empty: owner=%p generation=%zu", data, index);
    });
    CHECK_DETAIL(stripes.IsEmpty(), "Shared marking stripes are not empty");
}

void ZMark::verify_worker_stacks_empty() const
{
    const size_t index = generation == MarkingStacks::MarkingGeneration::YOUNG ? 0 : 1;
    gcWorkers->threads_do([&](WorkerThread* worker) {
        const ThreadGCData* data = worker->gc_data();
        CHECK_DETAIL(data != nullptr && data->markStacks[index].IsEmpty(),
                     "Worker marking stack is not empty: worker=%p generation=%zu", worker, index);
    });
}
}

// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#include "Heap/z/zMarkPartialArray.hpp"

#include <atomic>
#include <cstdio>
#include <cstdlib>

#include "Base/Log.h"
#include "Common/BaseObject.h"
#include "Heap/z/zHeap.hpp"
#include "ObjectModel/MArray.inline.h"
#include "ObjectModel/RefField.inline.h"

namespace MapleRuntime {
namespace MarkPartialArray {
// zMark.cpp:177-183 encode_partial_array_offset / decode_partial_array_offset.
MarkStackEntry Encode(const zpointer* chunkStart, size_t length, bool finalizable, size_t stride)
{
    using Layout = MarkStackEntry::ArrayLayout;
    const auto addr = reinterpret_cast<uintptr_t>(chunkStart);
    const auto aligned = AlignDown(addr, MIN_SIZE);
    DCHECK_D(stride == 1 || stride == 2, "Invalid array stride");
    DCHECK_D(addr == aligned || (stride == 2 && addr == aligned + sizeof(zpointer)), "Address misaligned");
    const size_t offset = untype(ZAddress::offset(to_zaddress_unsafe(aligned))) >> MIN_SIZE_SHIFT;
    const auto layout = stride == 1 ? Layout::Contiguous :
        (addr == aligned ? Layout::PairFirstWord : Layout::PairSecondWord);
    return MarkStackEntry(offset, length, finalizable, layout);
}

zpointer* Decode(const MarkStackEntry& entry)
{
    const zoffset offset = to_zoffset(entry.partial_array_offset() << MIN_SIZE_SHIFT);
    auto* const start = reinterpret_cast<zpointer*>(untype(ZOffset::address_unsafe(offset)));
    return start + (entry.partial_array_layout() == MarkStackEntry::ArrayLayout::PairSecondWord);
}

} // namespace MarkPartialArray

// ZGC zMark.cpp:185-196: enqueue continuations on the worker's local stacks.
void ZMark::push_partial_array(MarkContext& ctx, zpointer* start, size_t length, bool finalizable, size_t stride)
{
    MarkStripe* const stripe = stripes.StripeForAddress(reinterpret_cast<uintptr_t>(start));
    const MarkStackEntry entry = MarkPartialArray::Encode(start, length, finalizable, stride);
    ctx.Stacks().Push(stripes, stripe, entry, false);
}

static inline void PrefetchMarkTarget(zpointer observed, bool wantYoung)
{
    if (is_null_any(observed)) {
        return;
    }
    if (LIKELY(ZPointer::is_load_good_or_null(observed))) {
        const zaddress addr = ZPointer::uncolor(observed);
        if (LIKELY(!is_null(addr) && Heap::IsHeapAddress(to_object(addr)))) {
            ZPage* const page = Heap::page(addr);
            if (page->IsYoungRegion() == wantYoung) {
                page->prefetch_livemap(addr);
                __builtin_prefetch(to_object(addr), 0, 1);
            }
        }
        return;
    }
    ZGeneration* const gen = ZBarrier::remap_generation(observed);
    const zaddress_unsafe unsafe = ZPointer::uncolor_unsafe(observed);
    if (ZForwarding* const fwd = gen->forwarding_table().get(unsafe)) {
        fwd->prefetch_entry(unsafe, false);
    }
}

template<size_t stride, bool finalizable>
static void mark_barrier_on_old_oop_array(MarkContext& ctx, zpointer* start, size_t length)
{
    constexpr size_t prefetchDist = 8;
    for (size_t i = 0; i < length; ++i) {
        if (i + prefetchDist < length) {
            const zpointer upcoming = HeapSlotAt(start + (i + prefetchDist) * stride).GetFieldValue(std::memory_order_relaxed);
            if (!ZPointer::is_mark_good(upcoming)) {
                PrefetchMarkTarget(upcoming, false);
            }
        }
        ZBarrier::MarkBarrierOnOldOopField(HeapSlotAt(start + i * stride), finalizable, &ctx.Stacks(), &ctx.Cache());
    }
}

void ZMark::follow_array_elements_small(MarkContext& ctx, zpointer* start, size_t length, bool finalizable, size_t stride)
{
    DCHECK_D(length <= MarkPartialArray::MIN_LENGTH / stride, "Too large, should be split");
    auto& stacks = ctx.Stacks();
    auto& cache = ctx.Cache();
    const bool young = generation == MarkingStacks::MarkingGeneration::YOUNG;
    if (stride == 2) {
        if (young) {
            ZBarrier::MarkBarrierOnYoungOopPairs(start, length, &stacks, &cache);
        } else if (finalizable) {
            mark_barrier_on_old_oop_array<2, true>(ctx, start, length);
        } else {
            mark_barrier_on_old_oop_array<2, false>(ctx, start, length);
        }
    } else if (young) {
        constexpr size_t prefetchDist = 8;
        const uintptr_t bad = ZPointerStoreBadMask;
        for (size_t i = 0; i < length; ++i) {
            if (i + prefetchDist < length) {
                const zpointer upcoming = HeapSlotAt(start + i + prefetchDist).GetFieldValue(std::memory_order_relaxed);
                if ((raw(upcoming) & bad) != 0 && !is_null_any(upcoming)) {
                    PrefetchMarkTarget(upcoming, true);
                }
            }
            ZBarrier::MarkBarrierOnYoungOopField(HeapSlotAt(start + i), &stacks, &cache);
        }
    } else if (finalizable) {
        mark_barrier_on_old_oop_array<1, true>(ctx, start, length);
    } else {
        mark_barrier_on_old_oop_array<1, false>(ctx, start, length);
    }
}

void ZMark::follow_array_elements_large(MarkContext& ctx, zpointer* start, size_t length, bool finalizable, size_t stride)
{
    using namespace MarkPartialArray;
    const size_t minLength = MIN_LENGTH / stride;
    DCHECK_D(length > minLength, "Too small, should not be split");
    // Align the following chunk while preserving the reference column of each pair.
    const auto address = reinterpret_cast<uintptr_t>(start);
    const size_t wordOffset = (address / sizeof(zpointer)) % stride;
    zpointer* const middleStart = AlignUp(start - wordOffset + 1, MIN_SIZE) + wordOffset;
    const size_t leading = static_cast<size_t>(middleStart - start) / stride;
    const size_t middleLength = AlignDown(length - leading, minLength);
    const size_t trailing = length - leading - middleLength;
    if (trailing != 0) {
        push_partial_array(ctx, middleStart + middleLength * stride, trailing, finalizable, stride);
    }
    const size_t maxChunk = AlignDown(MarkStackEntry::MaxPartialArrayLength, minLength);
    for (size_t remaining = middleLength; remaining != 0;) {
        const size_t count = std::min(AlignUp(remaining / 2, minLength), maxChunk);
        remaining -= count;
        push_partial_array(ctx, middleStart + remaining * stride, count, finalizable, stride);
        // Leaf referents can finish without pushing any work. Publish large
        // subranges separately so a whole array cannot stay on one worker's
        // partial stack. Keep smaller splits local to amortize publication.
        if (nworkers > 1 && count >= 64 * minLength) {
            ctx.Stacks().Flush(stripes);
        }
    }
    follow_array_elements_small(ctx, start, leading, finalizable, stride);
}

void ZMark::follow_array_elements(MarkContext& ctx, zpointer* start, size_t length, bool finalizable, size_t stride)
{
    if (length <= MarkPartialArray::MIN_LENGTH / stride) {
        follow_array_elements_small(ctx, start, length, finalizable, stride);
    } else {
        follow_array_elements_large(ctx, start, length, finalizable, stride);
    }
}

void ZMark::follow_partial_array(MarkContext& ctx, const MarkStackEntry& entry, bool finalizable)
{
    const size_t stride = entry.partial_array_layout() == MarkStackEntry::ArrayLayout::Contiguous ? 1 : 2;
    follow_array_elements(ctx, MarkPartialArray::Decode(entry), entry.partial_array_length(), finalizable, stride);
}

// ZGC zMark.cpp:273-313: discovery is closure state, not an object-kind
// branch in mark_and_follow. Finalizable traversal follows the referent.
template <bool finalizable, ZGenerationIdOptional generation>
class ZMarkBarrierFollowOopClosure final : public OopIterateClosure {
    MarkThreadLocalStacks& stacks;
    MarkLiveCache& cache;
    static ReferenceDiscoverer* discoverer()
    {
        if (!finalizable) {
            return ZGeneration::old()->reference_discoverer();
        } else {
            return nullptr;
        }
    }
public:
    explicit ZMarkBarrierFollowOopClosure(MarkContext& ctx)
        : OopIterateClosure(discoverer()), stacks(ctx.Stacks()), cache(ctx.Cache()) {}
    void do_oop(RefField<>* field) override
    {
        switch (generation) {
            case ZGenerationIdOptional::young:
                ZBarrier::MarkBarrierOnYoungOopField(*field, &stacks, &cache);
                break;
            case ZGenerationIdOptional::old:
                ZBarrier::MarkBarrierOnOldOopField(*field, finalizable, &stacks,
                                                   finalizable ? nullptr : &cache);
                break;
            case ZGenerationIdOptional::none:
                ZBarrier::MarkBarrierOnOopField(*field, finalizable);
                break;
        }
    }
};

// ZGC zMark.cpp:371-392: select the static closure before VM enumeration.
void ZMark::follow_object(MarkContext& ctx, BaseObject* object, TypeInfo* klass, bool finalizable)
{
    if (generation == MarkingStacks::MarkingGeneration::MAJOR) {
        if (finalizable) {
            ZMarkBarrierFollowOopClosure<true, ZGenerationIdOptional::old> closure(ctx);
            ZIterator::oop_iterate(object, klass, &closure);
        } else {
            ZMarkBarrierFollowOopClosure<false, ZGenerationIdOptional::old> closure(ctx);
            ZIterator::oop_iterate(object, klass, &closure);
        }
    } else {
        ZMarkBarrierFollowOopClosure<false, ZGenerationIdOptional::young> closure(ctx);
        ZIterator::oop_iterate(object, klass, &closure);
    }
}

void ZMark::follow_array_object(MarkContext& ctx, MArray* array, bool finalizable)
{
    // Cangjie TypeInfo is native metadata; reference-array elements use the
    // same worker continuation path as ZGC zMark.cpp:346-368.
    follow_array_elements(ctx, reinterpret_cast<zpointer*>(array->ConvertToCArray()),
                          array->GetLength(), finalizable);
}

} // namespace MapleRuntime

#include "Heap/z/zMark.inline.hpp"

// Standalone users of the generation API declare this specialization extern.
template void MapleRuntime::ZMark::MarkObject<false, false, false, false>(MapleRuntime::zaddress);
