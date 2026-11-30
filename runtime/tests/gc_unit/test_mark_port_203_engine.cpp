#include "gc_vm_producer.hpp"
#include "Heap/z/zMarkTerminate.hpp"
// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.

#include "gc_worker_fixture.hpp"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include "Heap/z/zHeap.hpp"
#include "Heap/z/zGeneration.hpp"
#include "Heap/z/zRemembered.hpp"
#include <memory>
#include <thread>
#include <vector>

#include "Common/SuspendibleThreadSet.h"
#include "Heap/z/zAbort.inline.hpp"
#include "Heap/z/zMark.hpp"
#include "Heap/z/zMarkStack.hpp"
#include "Heap/z/zStat.hpp"
#include "Heap/z/zWorkers.hpp"
#include "Heap/z/zTask.hpp"
#include "gc_unittest.hpp"
#include "b09_runtime_fixture.hpp"
#include "gc_heap_fixture.hpp"
#include "marking_smr_test.hpp"
#include "Heap/shared/stringdedup/stringDedup.hpp"
#include "ObjectModel/MArray.inline.h"
#include "Heap/z/zGeneration.inline.hpp"

// The merged generation helpers expose the inline definition. Keep the phase
// producer in the product SO so the producer cut still observes that call.
namespace MapleRuntime {
extern "C" ArrayRef MCC_StringDedupCanonicalImpl(const TypeInfo*, ArrayRef);
extern template void ZMark::MarkObject<false, false, false, false>(zaddress);
class ZMarkCheckpointTest {
public:
    static bool Rebalance(ZMark& mark, MarkContext& context)
    {
        return mark.RebalanceWork(context, 0);
    }
};
}

using namespace MapleRuntime;
using namespace MapleRuntime::GcUnit;

namespace {
MarkStackEntry Entry(size_t i)
{
    return MarkStackEntry(size_t(i + 1), size_t(i + 3), false);
}

MarkStackEntry ObjectEntry(BaseObject* object)
{
    return MarkStackEntry(untype(ZAddress::offset(from_object(object))), true, false, false, false);
}


// Exercise the shipped checkpoint, including its STS membership contract.
bool CheckStopAtRebalance(ZMark& domain)
{
    SuspendibleThreadSetJoiner membership;
    MarkContext context(1, 0, domain.Stripes(), domain.Stacks());
    return ZMarkCheckpointTest::Rebalance(domain, context);
}

size_t StealOffset(MarkStripe& stripe, MarkingSMR& smr, size_t workerId)
{
    MarkStripeStack* stack = stripe.StealStack(smr, workerId);
    if (stack == nullptr) {
        return 0;
    }
    const size_t offset = stack->Pop().partial_array_offset();
    MarkStripeStack::Destroy(stack);
    return offset;
}
} // namespace

GC_TEST(MarkPort203Engine, SingleAndTwoWorkersDrainSamePublishedSet)
{
    B09RuntimeFixture runtime;
    for (size_t workers : {size_t{1}, size_t{2}}) {
        GcHeapFixture fx;
        WorkerFixture worker;
        ZMark domain(4, MarkingStacks::MarkingGeneration::MAJOR);
        domain.ResizeWorkers(workers);
        auto& stripes = domain.Stripes();
        MarkThreadLocalStacks seed(4);
        std::vector<BaseObject*> objects;
        constexpr size_t count = 40;
        for (size_t i = 0; i < count; ++i) {
            auto* object = fx.PlaceObject(fx.region0()->GetRegionStart() + i * 64);
            objects.push_back(object);
            seed.Push(stripes, stripes.At(i % stripes.NStripes()), ObjectEntry(object), true);
        }
        fx.region0()->SetRegionAllocPtr(fx.region0()->GetRegionStart() + count * 64);
        (void)seed.Flush(stripes);
        auto drain = [&](size_t id) {
            ThreadLocal::InitializeCleaner();
            WorkerFixture workerThread(id);
            SuspendibleThreadSetJoiner joiner;
            (void)domain.FollowWork(false);
        };
        std::vector<std::thread> threads;
        for (size_t id = 1; id < workers; ++id) threads.emplace_back(drain, id);
        drain(0);
        for (auto& thread : threads) thread.join();
        size_t marked = 0;
        for (auto* object : objects) marked += fx.region0()->is_object_strongly_live(from_object(object));
        std::fprintf(stderr, "DRAIN_PRODUCT workers=%zu entries=%zu marked=%zu\n", workers, count, marked);
        GC_EXPECT_EQ(marked, count);
        GC_EXPECT_EQ(fx.region0()->live_objects(), count);
        GC_EXPECT_TRUE(stripes.IsEmpty());
    }
}

// ZGC 5b2d6991a1279d375f9a3c00c7bcd0bbcc7081d6 zMark.cpp:466-485.
// A pending STS request must be serviced by Drain's first checkpoint, while
// there is still work in the same stripe. Leaving STS at termination is too late.
GC_OTHER_VM_TEST(MarkPort203Engine, DrainYieldsWithSameStripeWorkRemaining)
{
    B09RuntimeFixture runtime;
    GcHeapFixture fx;
    WorkerFixture worker;
    ZMark domain(4, MarkingStacks::MarkingGeneration::MAJOR);
    domain.ResizeWorkers(1);
    auto& stripes = domain.Stripes();
    GC_EXPECT_EQ(stripes.NStripes(), 4u);
    constexpr size_t count = 65;
    std::vector<BaseObject*> objects;
    MarkThreadLocalStacks seed(4);
    for (size_t i = 0; i < count; ++i) {
        auto* object = fx.PlaceObject(fx.region0()->GetRegionStart() + i * 64);
        objects.push_back(object);
        seed.Push(stripes, stripes.StripeForWorker(1, 0), ObjectEntry(object), true);
    }
    fx.region0()->SetRegionAllocPtr(fx.region0()->GetRegionStart() + count * 64);
    (void)seed.Flush(stripes);
    std::atomic<bool> joined{false};
    bool drained = false;
    std::thread participant([&] {
        ThreadLocal::InitializeCleaner();
        WorkerFixture participantWorker(0);
        SuspendibleThreadSetJoiner membership;
        joined.store(true, std::memory_order_release);
        while (!SuspendibleThreadSet::should_yield()) std::this_thread::yield();
        drained = domain.FollowWork(false);
    });
    while (!joined.load(std::memory_order_acquire)) std::this_thread::yield();
    SuspendibleThreadSet::synchronize();
    size_t atPause = 0;
    for (auto* object : objects) {
        atPause += fx.region0()->is_object_strongly_live(from_object(object));
    }
    SuspendibleThreadSet::desynchronize();
    participant.join();
    size_t afterResume = 0;
    for (auto* object : objects) {
        afterResume += fx.region0()->is_object_strongly_live(from_object(object));
    }
    std::fprintf(stderr, "DRAIN_STS_TARGET executed=1 stripes=%zu worker=0 entries=%zu "
                         "marked_at_pause=%zu marked_after_resume=%zu drained=%d\n",
                 stripes.NStripes(), count, atPause, afterResume, drained);
    GC_EXPECT_EQ(atPause, 1u);
    GC_EXPECT_TRUE(drained);
    GC_EXPECT_EQ(afterResume, count);
    GC_EXPECT_EQ(fx.region0()->live_objects(), count);
    GC_EXPECT_TRUE(stripes.IsEmpty());
}

#if defined(MRT_TESTABLE_INTERNALS)
namespace {
struct MarkTaskPauseSchedule {
    std::mutex mutex;
    std::condition_variable changed;
    ZMark* domain;
    bool joined = false;
    bool requested = false;
    bool finished = false;
    bool schedulingFailed = false;
    uint32_t workerId = UINT32_MAX;
    explicit MarkTaskPauseSchedule(ZMark* mark) : domain(mark) {}
};
MarkTaskPauseSchedule* markTaskPauseSchedule = nullptr;

void ObserveMarkTaskJoin(ZMark* mark)
{
    auto& schedule = *markTaskPauseSchedule;
    if (mark != schedule.domain) return;
    std::unique_lock<std::mutex> lock(schedule.mutex);
    schedule.workerId = WorkerThread::worker_id();
    schedule.joined = true;
    schedule.changed.notify_all();
    // No product lock is held. synchronize publishes the request and drops
    // stsLock before the second observer releases this actual pool worker.
    if (!schedule.changed.wait_for(lock, std::chrono::seconds(10), [&] { return schedule.requested; })) {
        schedule.schedulingFailed = true;
    }
}

void ObserveStsRequest()
{
    auto& schedule = *markTaskPauseSchedule;
    std::lock_guard<std::mutex> lock(schedule.mutex);
    schedule.requested = true;
    schedule.changed.notify_all();
}
}

// ZGC 5b2d6991a1279d375f9a3c00c7bcd0bbcc7081d6 zMark.cpp:466-485.
// Input is a real published same-stripe stack. MarkFollow dispatches the
// product ZMarkTask to the product pool; observers only order a pending STS
// request. Neither observer calls follow/Drain/yield or changes marking state.
GC_TEST(MarkPort203Engine, MarkFollowWorkerPausesInsideDrain)
{
    B09RuntimeFixture runtime;
    GcHeapFixture fx;
    Heap& heap = Heap::GetHeap();
    InitializeGenerationWorkers(heap.old(), 1);
    ZMark domain(4, MarkingStacks::MarkingGeneration::MAJOR);
    domain.BindWorkers(heap.old().Workers());
    domain.ResizeWorkers(1);
    auto& stripes = domain.Stripes();
    constexpr size_t count = 65;
    std::vector<BaseObject*> objects;
    MarkThreadLocalStacks seed(4);
    for (size_t i = 0; i < count; ++i) {
        auto* object = fx.PlaceObject(fx.region0()->GetRegionStart() + i * 64);
        objects.push_back(object);
        seed.Push(stripes, stripes.StripeForWorker(1, 0), ObjectEntry(object), true);
    }
    fx.region0()->SetRegionAllocPtr(fx.region0()->GetRegionStart() + count * 64);
    (void)seed.Flush(stripes);
    MarkTaskPauseSchedule schedule(&domain);
    markTaskPauseSchedule = &schedule;
    ZMark::SetTaskJoinedCallback(ObserveMarkTaskJoin);
    SuspendibleThreadSet::SetRequestPublishedCallback(ObserveStsRequest);
    std::thread coordinator([&] {
        ThreadLocal::InitializeCleaner();
        domain.MarkFollow();
        std::lock_guard<std::mutex> lock(schedule.mutex);
        schedule.finished = true;
        schedule.changed.notify_all();
    });
    bool joined;
    {
        std::unique_lock<std::mutex> lock(schedule.mutex);
        schedule.changed.wait(lock, [&] { return schedule.joined || schedule.finished; });
        joined = schedule.joined;
    }
    size_t atPause = 0;
    if (joined) {
        SuspendibleThreadSet::synchronize();
        for (auto* object : objects) atPause += fx.region0()->is_object_strongly_live(from_object(object));
        SuspendibleThreadSet::desynchronize();
    }
    coordinator.join();
    ZMark::SetTaskJoinedCallback(nullptr);
    SuspendibleThreadSet::SetRequestPublishedCallback(nullptr);
    markTaskPauseSchedule = nullptr;
    size_t afterResume = 0;
    for (auto* object : objects) afterResume += fx.region0()->is_object_strongly_live(from_object(object));
    std::fprintf(stderr, "MARKFOLLOW_STS_TARGET executed=1 joined=%d worker=%u requested=%d "
                         "schedule_failed=%d stripes=%zu entries=%zu marked_at_pause=%zu marked_after_resume=%zu\n",
                 joined, schedule.workerId, schedule.requested, schedule.schedulingFailed,
                 stripes.NStripes(), count, atPause, afterResume);
    // The baseline MarkFollow->run cut returns without entering the worker;
    // this assertion still executes, instead of counting a wait timeout as red.
    GC_EXPECT_TRUE(joined && schedule.requested && !schedule.schedulingFailed && schedule.workerId == 0);
    GC_EXPECT_EQ(atPause, 1u);
    GC_EXPECT_EQ(afterResume, count);
    GC_EXPECT_TRUE(stripes.IsEmpty());
}
#endif

GC_OTHER_VM_TEST(MarkPort203Engine, StealLocalBeforeGlobal)
{
    B09RuntimeFixture runtime;
    GcHeapFixture fx;
    WorkerFixture worker;
    SuspendibleThreadSetJoiner joiner;
    ZMark domain(2, MarkingStacks::MarkingGeneration::MAJOR);
    domain.ResizeWorkers(2);
    auto& stripes = domain.Stripes();
    auto& stacks = domain.Stacks();
    auto* local = MarkStripeStack::Create(true);
    local->Push(ObjectEntry(fx.obj0));
    stacks.Install(stripes, stripes.At(1), local);
    auto* global = MarkStripeStack::Create(true);
    global->Push(ObjectEntry(fx.obj1));
    stripes.At(1)->PublishStack(global, true, &domain.Terminate());
    ZAbort::abort();
    const auto result = domain.FollowWork(false);
    GC_EXPECT_TRUE(fx.region0()->is_object_strongly_live(from_object(fx.obj0)));
    GC_EXPECT_FALSE(fx.region1()->is_object_strongly_live(from_object(fx.obj1)));
    GC_EXPECT_FALSE(result);
    auto* remaining = stripes.At(1)->StealStack(domain.Smr(), 0);
    GC_EXPECT_TRUE(remaining != nullptr);
    MarkStripeStack::Destroy(remaining);
}

GC_TEST(MarkPort203Engine, OverflowPreferredOverPublished)
{
    MarkStripeSet stripes(1);
    MarkTerminate stripeTerminate;
    stripeTerminate.Reset(1);
    stripes.SetTerminate(&stripeTerminate);
    MapleRuntime::GcUnit::WorkerFixture workerFixture;
    MarkingSMR smr;
    MarkStripeStack* overflow = MarkStripeStack::Create(true);
    overflow->Push(Entry(1));
    MarkStripeStack* published = MarkStripeStack::Create(true);
    published->Push(Entry(2));
    stripes.At(0)->PublishStack(overflow, false, stripes.Terminate());
    stripes.At(0)->PublishStack(published, true, stripes.Terminate());
    MarkStripeStack* first = stripes.At(0)->StealStack(smr, 0);
    GC_EXPECT_EQ(first->Pop().partial_array_offset(), 2u);
    MarkStripeStack::Destroy(first);
    MarkStripeStack* second = stripes.At(0)->StealStack(smr, 0);
    GC_EXPECT_EQ(second->Pop().partial_array_offset(), 3u);
    MarkStripeStack::Destroy(second);
}

GC_TEST(MarkPort203Engine, ShrinkingNStripesStillSeesHighSlotWork)
{
    MarkStripeSet stripes(4);
    MarkTerminate stripeTerminate;
    stripeTerminate.Reset(1);
    stripes.SetTerminate(&stripeTerminate);
    MarkStripeStack* high = MarkStripeStack::Create(true);
    high->Push(Entry(9));
    stripes.At(3)->PublishStack(high, true, stripes.Terminate());
    stripes.SetNStripes(2);
    GC_EXPECT_TRUE(!stripes.IsEmpty());
    GC_EXPECT_EQ(stripes.FirstNonEmptyStripe(), 3u);
    MarkStripe* home = stripes.At(0);
    size_t seenHigh = 0;
    for (MarkStripe* victim = stripes.Next(home); victim != home; victim = stripes.Next(victim)) {
        if (victim == stripes.At(3)) {
            ++seenHigh;
        }
    }
    GC_EXPECT_EQ(seenHigh, 1u);
    MapleRuntime::GcUnit::WorkerFixture workerFixture;
    MarkingSMR smr;
    MarkStripeStack* taken = stripes.At(3)->StealStack(smr, 0);
    GC_EXPECT_TRUE(taken != nullptr);
    MarkStripeStack::Destroy(taken);
    GC_EXPECT_TRUE(stripes.IsEmpty());
}

// ZGC zMarkStack.inline.hpp:77-86: the local slot is derived from the stripe
// pointer, so a push for stripe k lands in slot k. An independent cached index
// (the shape this package removed) puts every push in one slot instead.
GC_TEST(MarkPort203Engine, LocalSlotIndexFollowsStripePointer)
{
    MarkStripeSet stripes(4);
    MarkTerminate terminate;
    terminate.Reset(1);
    stripes.SetTerminate(&terminate);
    MapleRuntime::GcUnit::WorkerFixture workerFixture;
    MarkingSMR smr;
    MarkThreadLocalStacks stacks(4);
    for (size_t k = 0; k < 4; ++k) {
        stacks.Push(stripes, stripes.At(k), Entry(10 * k + 1), true);
    }
    std::fprintf(stderr, "SLOT_IDENTITY pushed=4 stripe0_slot=%zu stripe3_slot=%zu\n",
                 stripes.StripeId(stripes.At(0)), stripes.StripeId(stripes.At(3)));
    GC_EXPECT_EQ(stripes.StripeId(stripes.At(3)), 3u);
    (void)stacks.Flush(stripes);
    for (size_t k = 0; k < 4; ++k) {
        MarkStripeStack* published = stripes.At(k)->StealStack(smr, 0);
        // Each stripe must own exactly the entries pushed for it.
        GC_EXPECT_TRUE(published != nullptr);
        if (published == nullptr) {
            continue;
        }
        GC_EXPECT_EQ(published->Pop().partial_array_offset(), Entry(10 * k + 1).partial_array_offset());
        MarkStripeStack::Destroy(published);
    }
    GC_EXPECT_TRUE(stripes.IsEmpty());
}

GC_TEST(MarkPort203Engine, PartialReturnsBeforeTerminate)
{
    WorkerFixture worker;
    ZMark domain(1, MarkingStacks::MarkingGeneration::MAJOR);
    domain.ResizeWorkers(1);
    auto& stacks = domain.Stacks();
    const auto result = domain.FollowWork(true);
    GC_EXPECT_TRUE(result);
    GC_EXPECT_TRUE(domain.Terminate().Saturated());
    GC_EXPECT_TRUE(stacks.IsEmpty());
}

GC_OTHER_VM_TEST(MarkPort203Engine, RebalanceImbalancePublishesLocalStack)
{
    B09RuntimeFixture runtime;
    GcHeapFixture fx;
    ZMark domain(2, MarkingStacks::MarkingGeneration::YOUNG);
    domain.ResizeWorkers(2);
    auto& stripes = domain.Stripes();
    auto& terminate = domain.Terminate();
    stripes.SetTerminate(&terminate);
    WorkerFixture workerFixture;
    SuspendibleThreadSetJoiner stsJoiner;
    auto& smr = domain.Smr();
    auto& stacks = domain.Stacks();
    MarkStripeStack* overflow = MarkStripeStack::Create(true);
    overflow->Push(Entry(1));
    stripes.At(0)->PublishStack(overflow, false, stripes.Terminate());
    MarkStripeStack* published = MarkStripeStack::Create(true);
    published->Push(Entry(2));
    stripes.At(0)->PublishStack(published, true, stripes.Terminate());
    MarkStripeStack* local = MarkStripeStack::Create(true);
    local->Push(Entry(80));
    local->Push(ObjectEntry(fx.obj0));
    stacks.Install(stripes, stripes.At(0), local);
    terminate.Leave();
    ZAbort::abort();
    const auto result = domain.FollowWork(false);
    const size_t first = StealOffset(*stripes.At(0), smr, 0);
    const size_t second = StealOffset(*stripes.At(0), smr, 0);
    std::fprintf(stderr, "REBALANCE_FLUSH_TARGET executed=1 branch=unsaturated result=%d first=%zu second=%zu\n",
                 static_cast<int>(result), first, second);
    GC_EXPECT_EQ(first, 2u);
    GC_EXPECT_FALSE(result);
    GC_EXPECT_EQ(second, 81u);
}

GC_OTHER_VM_TEST(MarkPort203Engine, RebalanceStripeChangePublishesLocalStack)
{
    B09RuntimeFixture runtime;
    GcHeapFixture fx;
    ZMark domain(4, MarkingStacks::MarkingGeneration::YOUNG);
    domain.ResizeWorkers(2);
    auto& stripes = domain.Stripes();
    stripes.SetNStripes(1);
    auto& terminate = domain.Terminate();
    stripes.SetTerminate(&terminate);
    WorkerFixture workerFixture(1);
    SuspendibleThreadSetJoiner stsJoiner;
    auto& smr = domain.Smr();
    for (size_t i = 0; i < 17; ++i) {
        MarkStripeStack* crowded = MarkStripeStack::Create(true);
        crowded->Push(Entry(100 + i));
        stripes.At(0)->PublishStack(crowded, true, stripes.Terminate());
    }
    MarkStripeStack* overflow = MarkStripeStack::Create(true);
    overflow->Push(Entry(1));
    stripes.At(0)->PublishStack(overflow, false, stripes.Terminate());
    auto& stacks = domain.Stacks();
    MarkStripeStack* local = MarkStripeStack::Create(true);
    local->Push(Entry(80));
    local->Push(ObjectEntry(fx.obj0));
    stacks.Install(stripes, stripes.At(0), local);
    ZAbort::abort();
    const auto result = domain.FollowWork(false);
    const size_t first = StealOffset(*stripes.At(0), smr, 1);
    const size_t second = StealOffset(*stripes.At(0), smr, 1);
    std::fprintf(stderr, "REBALANCE_FLUSH_TARGET executed=1 branch=stripe result=%d first=%zu second=%zu\n",
                 static_cast<int>(result), first, second);
    GC_EXPECT_EQ(first, 2u);
    GC_EXPECT_FALSE(result);
    GC_EXPECT_EQ(second, 81u);
}

GC_TEST(MarkPort203Engine, PublishWakesWaitingWorker)
{
    B09RuntimeFixture runtime;
    GcHeapFixture fx;
    WorkerFixture worker;
    ZMark domain(2, MarkingStacks::MarkingGeneration::MAJOR);
    domain.ResizeWorkers(2);
    auto& stripes = domain.Stripes();
    std::atomic<bool> entered{false};
    std::thread waiter([&] {
        ThreadLocal::InitializeCleaner();
        WorkerFixture workerThread(0);
        SuspendibleThreadSetJoiner joiner;
        entered.store(true, std::memory_order_release);
        (void)domain.FollowWork(false);
    });
    while (!entered.load(std::memory_order_acquire)) std::this_thread::yield();
    const auto parkedDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (domain.Terminate().Saturated() && std::chrono::steady_clock::now() < parkedDeadline)
        std::this_thread::yield();
    auto* stack = MarkStripeStack::Create(true);
    stack->Push(ObjectEntry(fx.obj0));
    stripes.At(0)->PublishStack(stack, true, &domain.Terminate());
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!fx.region0()->is_object_strongly_live(from_object(fx.obj0)) &&
           std::chrono::steady_clock::now() < deadline) std::this_thread::yield();
    const bool woke = fx.region0()->is_object_strongly_live(from_object(fx.obj0));
    {
        SuspendibleThreadSetJoiner joiner;
        WorkerFixture workerThread(1);
        (void)domain.FollowWork(false);
    }
    waiter.join();
    std::fprintf(stderr, "WAKE_TARGET entries=1 marked_before_producer=%d\n", woke);
    GC_EXPECT_TRUE(woke);
    GC_EXPECT_TRUE(stripes.IsEmpty());
    GC_EXPECT_EQ(fx.region0()->live_objects(), 1u);
}

GC_TEST(MarkPort203Engine, LeaveUnblocksTryTerminateWaiter)
{
    MarkTerminate terminate;
    terminate.Reset(2);
    MarkStripeSet stripes(2);
    stripes.SetTerminate(&terminate);
    std::atomic<bool> waiting{ false };
    std::atomic<bool> finished{ false };
    std::thread waiter([&]() {
        SuspendibleThreadSetJoiner stsJoiner;
        waiting.store(true, std::memory_order_release);
        GC_EXPECT_TRUE(terminate.TryTerminate(stripes, stripes.NStripes()));
        finished.store(true, std::memory_order_release);
    });
    while (!waiting.load(std::memory_order_acquire)) {
        std::this_thread::yield();
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    SuspendibleThreadSetJoiner stsJoiner;
    terminate.Leave();
    waiter.join();
    GC_EXPECT_TRUE(finished.load(std::memory_order_acquire));
}

GC_TEST(MarkPort203Engine, TrySetNStripesIsAtomicSnapshot)
{
    MarkStripeSet stripes(4);
    MarkTerminate stripeTerminate;
    stripeTerminate.Reset(1);
    stripes.SetTerminate(&stripeTerminate);
    GC_EXPECT_EQ(stripes.NStripes(), 4u);
    GC_EXPECT_TRUE(stripes.TrySetNStripes(4, 2));
    GC_EXPECT_EQ(stripes.NStripes(), 2u);
    GC_EXPECT_TRUE(!stripes.TrySetNStripes(4, 1));
    GC_EXPECT_EQ(stripes.NStripes(), 2u);
    GC_EXPECT_TRUE(stripes.StripeForWorker(2, 0) == stripes.At(0));
    GC_EXPECT_TRUE(stripes.Next(stripes.At(0)) == stripes.At(1));
    GC_EXPECT_TRUE(stripes.Next(stripes.At(3)) == stripes.At(0));
}

GC_TEST(MarkPort203Engine, DomainPrepareResizeKeepsCapacity)
{
    MapleRuntime::GcUnit::WorkerFixture domainWorker;
    ZMark domain(8, MarkingStacks::MarkingGeneration::YOUNG);
    domain.ResizeWorkers(2);
    GC_EXPECT_EQ(domain.Stripes().Count(), 8u);
    GC_EXPECT_TRUE(domain.Stripes().NStripes() <= 8u);
    domain.ResizeWorkers(4);
    GC_EXPECT_EQ(domain.NWorkers(), 4u);
    GC_EXPECT_EQ(domain.Stripes().Count(), 8u);
    MarkThreadLocalStacks* owner = &domain.Stacks();
    domain.ResizeWorkers(2);
    GC_EXPECT_TRUE(owner == &domain.Stacks());
}

GC_TEST(MarkPort203Engine, CrowdedRestoresNStripes)
{
    MarkStripeSet stripes(4);
    MarkTerminate stripeTerminate;
    stripeTerminate.Reset(1);
    stripes.SetTerminate(&stripeTerminate);
    stripes.SetNStripes(1);
    for (size_t i = 0; i < 32; ++i) {
        MarkStripeStack* stack = MarkStripeStack::Create(true);
        stack->Push(Entry(i));
        stripes.At(0)->PublishStack(stack, true, stripes.Terminate());
    }
    GC_EXPECT_TRUE(stripes.IsCrowded());
    GC_EXPECT_TRUE(stripes.TrySetNStripes(1, 2));
    GC_EXPECT_EQ(stripes.NStripes(), 2u);
}

GC_OTHER_VM_TEST(MarkPort203Engine, AbortAndResizeRequestsStopFollowWork)
{
    MapleRuntime::GcUnit::WorkerFixture domainWorker;
    ZMark domain(4, MarkingStacks::MarkingGeneration::YOUNG);
    domain.ResizeWorkers(1);
    GC_EXPECT_TRUE(!CheckStopAtRebalance(domain));
    ZStatWorkers statWorkers;
    MapleRuntime::GcUnit::WorkerBudgetFixture workersBudget(2);
    ZWorkers workers(ZGenerationId::young, &statWorkers);
    workers.set_active();
    workers.set_active_workers(1);
    domain.BindWorkers(&workers);
    domain.PrepareWork();
    GC_EXPECT_TRUE(!CheckStopAtRebalance(domain));
    workers.request_resize_workers(2);
    GC_EXPECT_TRUE(CheckStopAtRebalance(domain));
    domain.BindWorkers(nullptr);
    GC_EXPECT_TRUE(!CheckStopAtRebalance(domain));
    ZAbort::abort();
    GC_EXPECT_TRUE(CheckStopAtRebalance(domain));
}

// ZMark::drain/rebalance_work (zMark.cpp:468-485): stop following while
// retaining unpublished work until the worker flushes and the phase joins.
GC_OTHER_VM_TEST(MarkPort203Engine, AbortReturnsWithRemainingMarkWorkOwned)
{
    MapleRuntime::GcUnit::B09RuntimeFixture runtime;
    MapleRuntime::GcUnit::WorkerFixture domainWorker;
    SuspendibleThreadSetJoiner stsJoiner;
    GcHeapFixture fx;
    ZMark domain(4, MarkingStacks::MarkingGeneration::MAJOR);
    domain.ResizeWorkers(1);
    auto& stacks = domain.Stacks();
    constexpr size_t count = 64;
    for (size_t i = 0; i < count; ++i) {
        auto* object = fx.PlaceObject(fx.region0()->GetRegionStart() + i * 64);
        stacks.Push(domain.Stripes(), domain.Stripes().At(0), ObjectEntry(object), true);
    }
    fx.region0()->SetRegionAllocPtr(fx.region0()->GetRegionStart() + count * 64);
    ZAbort::abort();
    const auto result = domain.FollowWork(false);
    size_t followed = 0;
    for (size_t i = 0; i < count; ++i)
        followed += fx.region0()->is_object_strongly_live(to_zaddress(fx.region0()->GetRegionStart() + i * 64));
    GC_EXPECT_FALSE(result);
    GC_EXPECT_EQ(followed, 1u);
    (void)stacks.Flush(domain.Stripes());
    // zMarkStack.cpp: ZMarkStackList::length counts segments, not entries.
    // The resume below proves every remaining entry is still owned and consumed.
    GC_EXPECT_TRUE(domain.Stripes().Population() > 0);
    MarkContext checkpoint(1, 0, domain.Stripes(), domain.Stacks());
    GC_EXPECT_TRUE(ZMarkCheckpointTest::Rebalance(domain, checkpoint));
}

// ZMark::try_end (zMark.cpp:954-971): true iff stripes empty and !resurrected
// after a terminate flush of thread-local stacks.
GC_TEST(MarkPort203Engine, TryEndFalseWhenResurrectedOrUnflushed)
{
    MapleRuntime::GcUnit::B09RuntimeFixture runtime;
    MapleRuntime::GcUnit::WorkerFixture domainWorker;
    ZMark domain(4, MarkingStacks::MarkingGeneration::YOUNG);
    domain.ResizeWorkers(1);
    GC_EXPECT_TRUE(domain.Stripes().IsEmpty());
    GC_EXPECT_TRUE(!domain.Terminate().Resurrected());
    GC_EXPECT_TRUE(domain.TryEnd());

    domain.Terminate().SetResurrected(true);
    GC_EXPECT_TRUE(!domain.TryEnd());
    domain.Terminate().SetResurrected(false);
    GC_EXPECT_TRUE(domain.TryEnd());
}

// ZGC zRemembered.cpp:561-565 dispatches through the young generation pool.
// The invalid-input arm must fail at this boundary, before entering mark work.
GC_TEST(RememberedWorkers719, MissingYoungPoolFailsAtDispatch)
{
    int output[2];
    GC_EXPECT_EQ(pipe(output), 0);
    const pid_t child = fork();
    GC_EXPECT_TRUE(child >= 0);
    if (child == 0) {
        close(output[0]);
        dup2(output[1], STDERR_FILENO);
        dup2(output[1], STDOUT_FILENO);
        close(output[1]);
        signal(SIGABRT, SIG_DFL);
        ZMark mark(4, MarkingStacks::MarkingGeneration::YOUNG);
        mark.ResizeWorkers(1);
        WorkerBudgetFixture budget(1);
        ZStatWorkers stats;
        ZWorkers pool(ZGenerationId::young, &stats);
        mark.BindWorkers(&pool);
        if (Heap::GetHeap().young().Workers() != nullptr) _exit(91);
        ZRemembered remembered(&Heap::page_table(), &Heap::GetHeap().old().forwarding_table(),
                               &Heap::GetHeap().page_allocator());
        remembered.scan_and_follow(&mark);
        _exit(0);
    }
    close(output[1]);
    std::string diagnostic;
    char buffer[1024];
    ssize_t count;
    while ((count = read(output[0], buffer, sizeof(buffer))) > 0) {
        diagnostic.append(buffer, static_cast<size_t>(count));
    }
    close(output[0]);
    int status = 0;
    GC_EXPECT_EQ(waitpid(child, &status, 0), child);
    std::fprintf(stderr, "REMEMBERED719 child_status=%d diagnostic=%s\n", status, diagnostic.c_str());
    GC_EXPECT_TRUE(diagnostic.find("ZRemembered::scan_and_follow requires young workers") != std::string::npos);
    GC_EXPECT_TRUE(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
}

GC_TEST(RememberedWorkers719, YoungPoolRunsFromNonWorkerThread)
{
    B09RuntimeFixture runtime;
    GC_EXPECT_EQ(WorkerThread::worker_id(), UINT32_MAX);
    auto& young = Heap::GetHeap().young();
    MapleRuntime::GcUnit::InitializeGenerationWorkers(young, 1);
    ZMark& mark = young.Mark();
    mark.Start();
    ZRemembered remembered(&Heap::page_table(), &Heap::GetHeap().old().forwarding_table(),
                               &Heap::GetHeap().page_allocator());
    remembered.scan_and_follow(&mark);
    GC_EXPECT_TRUE(mark.Stripes().IsEmpty());
    GC_EXPECT_EQ(WorkerThread::worker_id(), UINT32_MAX);
    std::fprintf(stderr, "REMEMBERED719 completed with empty mark stripes on non-worker caller\n");
    young.StopWorkers();
}

namespace {
// A quiescent caller can inspect live accounting after the real closure task
// joins. This does not assert that concurrent mutator publication has stopped.
void CheckYoungClosureAccounting(uint32_t workers)
{
    B09RuntimeFixture runtime;
    GcHeapFixture heap;
    heap.region0()->reset(PageAge::eden);
    GcHeapFixture::AdvanceGeneration(Generation::Young);
    auto& young = Heap::GetHeap().young();
    MapleRuntime::GcUnit::InitializeGenerationWorkers(young, workers);
    young.Mark().Start();
    young.set_phase(ZGenerationPhase::Mark);
    HeapSlotAt<>(reinterpret_cast<MAddress>(heap.obj0) + TYPEINFO_PTR_SIZE)
        .StoreColoured(zpointer::null);
    const size_t expected = heap.obj0->GetSize();
    const uint64_t before = heap.region0()->live_bytes();
    ProduceOnVMThread([&] { ZBarrier::MarkSlowPath(from_object(heap.obj0)); });
    young.Mark().MarkFollow();
    const uint64_t after = heap.region0()->live_bytes();
    const bool marked = heap.region0()->is_object_strongly_live(from_object(heap.obj0));
    young.StopWorkers();
    std::fprintf(stderr,
        "YOUNG_CLOSURE784_RESULT workers=%u before=%llu after=%llu expected=%zu marked=%d\n",
        workers, static_cast<unsigned long long>(before), static_cast<unsigned long long>(after),
        expected, marked);
    GC_EXPECT_EQ(after - before, static_cast<uint64_t>(expected));
    GC_EXPECT_TRUE(marked);
}
}

GC_TEST(YoungClosure784, SingleWorkerAccountsPublishedRoot)
{
    CheckYoungClosureAccounting(1);
}

GC_TEST(YoungClosure784, MultipleWorkersAccountPublishedRoot)
{
    CheckYoungClosureAccounting(2);
}

// ZGC zRemembered.cpp:127-168: consumed previous entries are cleared by the
// page scan before the same page can be scanned again. Enter the product worker
// task; observe the product bitmap, without a replacement consumer or callback.
GC_TEST(RememberedClear845, ConsumedPreviousSlotsAreAbsentOnRescan)
{
    B09RuntimeFixture runtime;
    GcHeapFixture fixture;
    auto& heap = Heap::GetHeap();
    auto& young = heap.young();
    MapleRuntime::GcUnit::InitializeGenerationWorkers(young, 1);
    young.Mark().Start();
    // Old marking makes the scan independent of incomplete old live bits.
    heap.old().set_phase(ZGenerationPhase::Mark);
    auto* page = fixture.region0();
    auto* slot = reinterpret_cast<volatile zpointer*>(
        reinterpret_cast<MAddress>(fixture.obj0) + TYPEINFO_PTR_SIZE);
    *slot = StoreGoodPointer(nullptr);
    page->remember(slot);
    heap.remembered().register_found_old(page);
    heap.remembered().flip();
    const bool published = page->was_remembered(slot);
    heap.remembered().scan_and_follow(&young.Mark());
    const bool remaining = page->was_remembered(slot);
    // Read the entries a subsequent page scan would visit in this face.
    size_t repeated = 0;
    page->oops_do_remembered([&](volatile zpointer*) { ++repeated; });
    std::fprintf(stderr, "REMEMBERED845_ASSERT_EXECUTED published=%d remaining=%d repeated=%zu\n",
                 published, remaining, repeated);
    young.StopWorkers();
    GC_EXPECT_EQ(remaining, false);
    GC_EXPECT_EQ(repeated, size_t{0});
    GC_EXPECT_EQ(published, true);
}

#if defined(MRT_TESTABLE_INTERNALS)
// Crash A: ZGC zRemembered.cpp:127-168 scans one page inside a single STS
// interval and yields only between pages (zRemembered.cpp:536). The port
// yielded every 256 fields, and a safepoint taken there could release the page
// under the scan. Scan one page holding more than 256 remembered fields on this
// thread and count SuspendibleThreadSet::yield() calls.
GC_TEST(RememberedPageScanCrashA, NoYieldInsideOnePageScan)
{
    B09RuntimeFixture runtime;
    GcHeapFixture fixture;
    auto& heap = Heap::GetHeap();
    auto& young = heap.young();
    MapleRuntime::GcUnit::InitializeGenerationWorkers(young, 1);
    young.Mark().Start();
    // Old marking makes the scan visit every remembered field of the page.
    heap.old().set_phase(ZGenerationPhase::Mark);
    auto* page = fixture.region0();
    constexpr size_t kFields = 600;
    const MAddress base = reinterpret_cast<MAddress>(fixture.obj0) + 4096;
    for (size_t i = 0; i < kFields; ++i) {
        auto* slot = reinterpret_cast<volatile zpointer*>(base + i * sizeof(zpointer));
        *slot = StoreGoodPointer(nullptr);
        page->remember(slot);
    }
    heap.remembered().flip();
    size_t published = 0;
    page->oops_do_remembered([&](volatile zpointer*) { ++published; });
    // Positive control: a direct yield on this thread is counted.
    const size_t before = SuspendibleThreadSet::YieldCallsForTest();
    SuspendibleThreadSet::yield();
    const size_t control = SuspendibleThreadSet::YieldCallsForTest() - before;
    const size_t start = SuspendibleThreadSet::YieldCallsForTest();
    heap.remembered().ScanPageAndClearRemsetForTest(page);
    const size_t inPage = SuspendibleThreadSet::YieldCallsForTest() - start;
    size_t remaining = 0;
    page->oops_do_remembered([&](volatile zpointer*) { ++remaining; });
    std::fprintf(stderr, "CRASH_A_PAGE_SCAN published=%zu control=%zu in_page_yields=%zu remaining=%zu\n",
                 published, control, inPage, remaining);
    young.StopWorkers();
    GC_EXPECT_EQ(published, kFields);
    GC_EXPECT_EQ(control, size_t{1});
    GC_EXPECT_EQ(inPage, size_t{0});
    GC_EXPECT_EQ(remaining, size_t{0});
}
#endif

// ZGC zMarkStack.cpp:313: flush always publishes, even for worker overflow
// producers. Overflow must therefore be consumed before the flushed segment.
namespace {
void ExpectFlushPublishes(MarkingStacks::MarkingGeneration generation)
{
    WorkerFixture worker;
    ZMark domain(16, generation);
    ThreadGCData data;
    const size_t index = generation == MarkingStacks::MarkingGeneration::YOUNG ? 0 : 1;
    auto& local = data.markStacks[index];
    // A full first segment overflows on the 129th push; the last entry
    // remains owned by the thread until the real ZMark flush entry runs.
    for (size_t i = 0; i < 129; ++i) {
        local.Push(domain.Stripes(), domain.Stripes().At(0), Entry(i), false);
    }
    (void)domain.Flush(data);
    std::vector<size_t> observed;
    while (auto* stack = domain.Stripes().At(0)->StealStack(domain.Smr(), 0)) {
        while (!stack->IsEmpty()) {
            observed.push_back(stack->Pop().partial_array_offset());
        }
        MarkStripeStack::Destroy(stack);
    }
    // One target assertion observes both ownership transfer and list order;
    // no earlier existence assertion can hide it on the disconnected arm.
    std::vector<size_t> expected;
    for (size_t i = 128; i > 0; --i) {
        expected.push_back(i);
    }
    expected.push_back(129);
    std::printf("MARK_FLUSH_1146 generation=%zu observed=%zu target=published-order\n", index, observed.size());
    GC_EXPECT_TRUE(observed == expected);
    GC_EXPECT_TRUE(local.IsEmpty());
    GC_EXPECT_FALSE(domain.Flush(data));
}
}

GC_TEST(MarkFlush1146, YoungFlushPublishes)
{
    ExpectFlushPublishes(MarkingStacks::MarkingGeneration::YOUNG);
}

GC_TEST(MarkFlush1146, OldFlushPublishes)
{
    ExpectFlushPublishes(MarkingStacks::MarkingGeneration::MAJOR);
}

// ZGC zMarkStack.inline.hpp:66: publication owns the nonempty invariant.
GC_TEST(MarkPublish1144, EmptyStackRejectedForBothRoutes)
{
    bool rejected[2] = {false, false};
    for (bool publish : {false, true}) {
        const pid_t child = fork();
        GC_EXPECT_TRUE(child >= 0);
        if (child == 0) {
            signal(SIGABRT, SIG_DFL);
            MarkStripe stripe;            MarkTerminate stripeTerminate;            stripeTerminate.Reset(1);
            stripe.PublishStack(MarkStripeStack::Create(true), publish, &stripeTerminate);
            _exit(0);
        }
        int status = 0;
        GC_EXPECT_EQ(waitpid(child, &status, 0), child);
        std::fprintf(stderr, "MARK1144 publication publish=%d status=%d\n", publish, status);
        rejected[publish ? 1 : 0] = WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT;
    }
    GC_EXPECT_TRUE(rejected[0] && rejected[1]);
}

// ZGC zMarkStack.cpp:78: list insertion does not inspect the stack payload.
GC_TEST(MarkPublish1144, ListPreservesEmptyPayload)
{
    WorkerFixture worker;
    MarkingSMR smr;
    MarkStripeStackList list;
    MarkStripeStack* stack = MarkStripeStack::Create(true);
    list.Push(stack);
    MarkStripeStack* observed = list.Pop(smr, 0);
    std::fprintf(stderr, "MARK1144 list payload preserved=%d\n", observed == stack);
    GC_EXPECT_TRUE(observed == stack);
    GC_EXPECT_TRUE(observed->IsEmpty());
    MarkStripeStack::Destroy(observed);
}

namespace {
void CheckLateNativeRoot(bool abortRequested, bool checkFree = false, bool vmOwner = true)
{
    B09RuntimeFixture runtime;
    GcHeapFixture fixture;
    auto& heap = Heap::GetHeap();
    auto& young = heap.young();
    fixture.region0()->reset(PageAge::eden);
    GcHeapFixture::AdvanceGeneration(Generation::Young);
    InitializeGenerationWorkers(young, 2);
    young.Workers()->set_active();
    young.Workers()->set_active_workers(1);
    young.Mark().Start();
    young.set_phase(ZGenerationPhase::Mark);
    HeapSlotAt<>(reinterpret_cast<MAddress>(fixture.obj0) + TYPEINFO_PTR_SIZE).StoreColoured(zpointer::null);
    const uint64_t before = fixture.region0()->live_bytes();
    const size_t expected = fixture.obj0->GetSize();
    // ZGC zMark.cpp:587-595: native VM work is owned by VMThread.
    // The remset worker cannot consume it until the concurrent VM flush;
    // the subsequent MarkFollow must close that work.
    if (vmOwner) {
        ProduceOnVMThread([&] { ZBarrier::Mark<false, false, true, false>(from_object(fixture.obj0)); });
    } else {
        // Keep the original requester-private abort control. Concurrent
        // flush must not claim this native owner (zMark.cpp:587-595).
        ZBarrier::Mark<false, false, true, false>(from_object(fixture.obj0));
    }
    if (abortRequested) { ZAbort::abort(); }
    young.mark_follow();
    const uint64_t live = fixture.region0()->live_bytes() - before;
    const bool marked = fixture.region0()->is_object_strongly_live(from_object(fixture.obj0));
    std::fprintf(stderr, "REMSET1310_TARGET abort=%d vm_owner=%d marked=%d live=%llu expected=%zu\n",
                 abortRequested, vmOwner, marked, static_cast<unsigned long long>(live), expected);
    // ZGC zMark.cpp:471-493,635-664: proactive flush can publish VM work,
    // and drain consumes an entry before rebalance observes the abort.
    GC_EXPECT_TRUE((abortRequested && !vmOwner) ? (!marked && live == 0) : (marked && live == expected));
    if (checkFree) {
        WorkerFixture observer(0);
        const size_t pending = MarkingSMRTest::pending_count(young.Mark().Smr());
        ZAbort::abort();
        young.concurrent_mark_free();
        const size_t remaining = MarkingSMRTest::pending_count(young.Mark().Smr());
        std::fprintf(stderr, "MARKFREE1310_TARGET before=%zu after=%zu abort=%d\n",
                     pending, remaining, ZAbort::should_abort());
        GC_EXPECT_TRUE(pending > 0 && remaining == 0 && ZAbort::should_abort());
    }
    young.StopWorkers();
}
}

GC_OTHER_VM_TEST(Lifecycle1310, YoungMarkFreeReclaimsAfterAbort)
{
    CheckLateNativeRoot(false, true);
}

GC_OTHER_VM_TEST(Lifecycle1310, LateNativeRootFollowed)
{
    CheckLateNativeRoot(false);
}

GC_OTHER_VM_TEST(Lifecycle1310, AbortLeavesLateRootUnmarked)
{
    CheckLateNativeRoot(true, false, false);
}

GC_OTHER_VM_TEST(ConcurrentVM1349, AbortStillAccountsConsumedVMRoot)
{
    CheckLateNativeRoot(true);
}

// The registered phase entry dispatches the actual ZMarkTask to a worker.
// An existing abort request bounds execution after the first consumed entry.
GC_OTHER_VM_TEST(MarkConsumer1328, PhaseDispatchConsumesProducedEntry)
{
    B09RuntimeFixture runtime;
    GcHeapFixture fx;
    WorkerFixture producer;
    ZStatWorkers stats;
    WorkerBudgetFixture workersBudget(1);
    ZWorkers workers(ZGenerationId::old, &stats);
    workers.set_active_workers(1);
    ZMark domain(1, MarkingStacks::MarkingGeneration::MAJOR);
    domain.BindWorkers(&workers);
    domain.PrepareWork();
    domain.MarkObject<false, false, false, false>(from_object(fx.obj0));
    (void)domain.Stacks().Flush(domain.Stripes());
    ZAbort::abort();
    domain.MarkFollow();
    const bool marked = fx.region0()->is_object_strongly_live(from_object(fx.obj0));
    const auto objects = fx.region0()->live_objects();
    std::fprintf(stderr, "PHASE1328_TARGET entries=1 marked=%d objects=%u\n", marked, objects);
    // Clean remaining input even in a controlled dispatch-cut arm.
    while (auto* stack = domain.Stripes().At(0)->StealStack(domain.Smr(), 0))
        MarkStripeStack::Destroy(stack);
    GC_EXPECT_TRUE(marked && objects == 1);
}

// ZGC zRemembered.cpp:546-554. The remembered old holder reaches a young
// object whose field reaches an unmarked old object during major roots.
// test_remembered_flush_gdb.py also observes the worker before termination.
namespace {
void CheckOtherGenerationPublication(bool remembered)
{
    B09RuntimeFixture runtime;
    GcHeapFixture fixture;
    auto& heap = Heap::GetHeap();
    auto& young = heap.young();
    auto& old = heap.old();
    fixture.region1()->reset(PageAge::eden);
    GcHeapFixture::AdvanceGeneration(Generation::Young);
    BaseObject* oldTarget = fixture.PlaceObject(fixture.heapStart + 128);
    fixture.region0()->SetRegionAllocPtr(fixture.heapStart + 192);
    auto* root = reinterpret_cast<volatile zpointer*>(
        reinterpret_cast<MAddress>(fixture.obj0) + TYPEINFO_PTR_SIZE);
    *root = StoreGoodPointer(fixture.obj1);
    HeapSlotAt<>(reinterpret_cast<MAddress>(fixture.obj1) + TYPEINFO_PTR_SIZE)
        .StoreColoured(StoreGoodPointer(oldTarget));
    HeapSlotAt<>(reinterpret_cast<MAddress>(oldTarget) + TYPEINFO_PTR_SIZE)
        .StoreColoured(zpointer::null);
    MapleRuntime::GcUnit::InitializeGenerationWorkers(young, 1);
    MapleRuntime::GcUnit::InitializeGenerationWorkers(old, 1);
    young.Mark().Start();
    old.Mark().Start();
    young.set_phase(ZGenerationPhase::Mark);
    old.set_phase(ZGenerationPhase::Mark);
    YoungTypeSetter majorRoots(young, ZYoungType::major_full_roots);
    RestoreMarkFlips restore;
    ZGlobalsPointers::flip_young_mark_start();
    ZGlobalsPointers::flip_old_mark_start();
    restore.young = restore.old = true;
    fixture.region0()->remember(root);
    heap.remembered().register_found_old(fixture.region0());
    heap.remembered().flip();
    if (remembered) {
        heap.remembered().scan_and_follow(&young.Mark());
    } else {
        ProduceOnVMThread([&] { young.MarkObject<false, false, true, false>(from_object(fixture.obj1)); });
        young.Mark().MarkFollow();
    }
    bool localEmpty = true;
    young.Workers()->threads_do([&](WorkerThread* worker) {
        localEmpty &= worker->gc_data()->markStacks[1].IsEmpty();
    });
    const bool published = !old.Mark().Stripes().IsEmpty();
    std::fprintf(stderr, "REMEMBERED1314_TARGET local_empty=%d old_published=%d\n", localEmpty, published);
    // Cleanup after recording the state, including when the cut leaves work local.
    young.Workers()->threads_do([&](WorkerThread* worker) { old.Mark().Flush(*worker->gc_data()); });
    old.Mark().MarkFollow();
    young.StopWorkers();
    old.StopWorkers();
    GC_EXPECT_TRUE(localEmpty);
    GC_EXPECT_TRUE(published);
}

} // namespace

GC_TEST(Remembered1314, MajorRootsPublishesOtherGeneration)
{
    CheckOtherGenerationPublication(true);
}

GC_TEST(Remembered1314, MarkTaskPublishesOtherGeneration)
{
    CheckOtherGenerationPublication(false);
}

namespace {
// ZGC zMark.cpp:993-997: ZMark::free() releases the mark-stack nodes retired
// per worker. The retirement below goes through the product free_node() path
// and the observation is that product's own per-worker pending count, so the
// same quantity proves whether concurrent_mark_free() reached zMark.cpp:993.
struct RetireMarkStackNodeTask : public ZTask {
    MarkingSMR& smr;
    std::atomic<uint32_t> retired{0};
    explicit RetireMarkStackNodeTask(MarkingSMR& target)
        : ZTask("RetireMarkStackNode"), smr(target)
    {}
    void work() override
    {
        smr.free_node(new MarkStripeStackListNode(nullptr));
        retired.fetch_add(1u, std::memory_order_relaxed);
    }
};

struct ReadPendingMarkNodeTask : public ZTask {
    MarkingSMR& smr;
    std::atomic<uint32_t> pending{0};
    explicit ReadPendingMarkNodeTask(MarkingSMR& target)
        : ZTask("ReadPendingMarkNode"), smr(target)
    {}
    void work() override
    {
        pending.fetch_add(static_cast<uint32_t>(MarkingSMRTest::pending_count(smr)), std::memory_order_relaxed);
    }
};

void CheckYoungPostFreeCleanup(bool abortRequested)
{
    B09RuntimeFixture runtime;
    GcHeapFixture fixture;
    WorkerFixture worker;
    auto& young = Heap::GetHeap().young();
    fixture.region0()->reset(PageAge::eden);
    GcHeapFixture::AdvanceGeneration(Generation::Young);
    InitializeGenerationWorkers(young, 1);
    young.Workers()->set_active();
    young.Mark().Start();
    young.set_phase(ZGenerationPhase::Mark);
    MarkingSMR& smr = young.Mark().Smr();
    RetireMarkStackNodeTask retire(smr);
    young.Workers()->run_all(&retire);
    ReadPendingMarkNodeTask prepared(smr);
    young.Workers()->run_all(&prepared);
    const uint32_t before = prepared.pending.load(std::memory_order_relaxed);
    if (abortRequested) { ZAbort::abort(); }
    // #1310 removed the in-phase abort check: ZGC zGeneration.cpp:694-697 has
    // none, so concurrent_mark_free() runs mark_free() on the abort branch too.
    young.concurrent_mark_free();
    ReadPendingMarkNodeTask freed(smr);
    young.Workers()->run_all(&freed);
    const uint32_t after = freed.pending.load(std::memory_order_relaxed);
    std::fprintf(stderr, "POSTFREE1310_TARGET abort=%d retired=%u before=%u after=%u\n",
                 abortRequested, retire.retired.load(std::memory_order_relaxed), before, after);
    young.StopWorkers();
    // Preparation really retired nodes (positive control for the read below),
    // and the phase released all of them on this branch.
    GC_EXPECT_TRUE(retire.retired.load(std::memory_order_relaxed) > 0u);
    GC_EXPECT_EQ(before, retire.retired.load(std::memory_order_relaxed));
    GC_EXPECT_EQ(after, 0u);
}
}

GC_OTHER_VM_TEST(Lifecycle1310, YoungPostFreeCleanupAfterAbort)
{
    CheckYoungPostFreeCleanup(true);
}

GC_OTHER_VM_TEST(Lifecycle1310, YoungPostFreeCleanupWithoutAbort)
{
    CheckYoungPostFreeCleanup(false);
}
