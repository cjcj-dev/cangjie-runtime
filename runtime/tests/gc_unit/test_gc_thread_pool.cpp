#include "gc_worker_fixture.hpp"
// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#include <algorithm>
#include <atomic>

#include "gc_heap_fixture.hpp"
#include "b09_runtime_fixture.hpp"
#include "Heap/z/zStat.hpp"
#include "Heap/z/zHeuristics.hpp"
#include "Heap/z/zTask.hpp"
#include "Heap/z/zWorkers.hpp"
#include "Heap/z/zForwardingTable.hpp"
#include "Heap/z/zPageAllocator.hpp"
#define private public
#include "Heap/z/zRelocate.hpp"
#undef private
#include "Heap/z/zIterator.inline.hpp"
#include "Heap/z/zMark.hpp"
#include "Heap/z/zDriver.hpp"
#include "Heap/z/zMark.hpp"
#include "Common/Runtime.h"
#include "Mutator/MutatorManager.h"
#include "gc_unittest.hpp"

extern "C" int CJ_ScheduleManagerInit();

using namespace MapleRuntime;
using namespace MapleRuntime::GcUnit;

namespace MapleRuntime {

class RelocationReceiptTest {
public:


#if defined(MRT_TESTABLE_INTERNALS)
    static void BindCollector(Heap& collector)
    {
        CHECK(&collector == &Heap::GetHeap());
    }
    static void ForwardYoungFromRuntimeEntry(Heap& collector)
    {
        auto& young = (*ZGeneration::young());
        ZRelocate::StartRelocationTasks(young.id());
        young.relocate().relocate(&young.relocation_set());
    }
#endif
};

} // namespace MapleRuntime

namespace {

// zPage.inline.hpp object_iterate walks a dense allocation interval.
void PlaceOwnerObjects(GcHeapFixture& fx)
{
    fx.obj0 = fx.PlaceObject(fx.region0()->GetRegionStart());
    fx.obj1 = fx.PlaceObject(fx.region1()->GetRegionStart());
    fx.region0()->SetRegionAllocPtr(reinterpret_cast<MAddress>(fx.obj0) + fx.obj0->GetSize());
    fx.region1()->SetRegionAllocPtr(reinterpret_cast<MAddress>(fx.obj1) + fx.obj1->GetSize());
}

void PrepareOwnerRegion(GcHeapFixture& fx)
{
    PlaceOwnerObjects(fx);
    // Relocation may compact in place and transfer remembered slots.
    ZPage* region = fx.region0();
    GC_EXPECT_TRUE(GcHeapFixture::MarkStrong(region, fx.obj0));
    GC_EXPECT_TRUE(GcHeapFixture::MarkStrong(fx.region1(), fx.obj1));
    GC_EXPECT_TRUE(BeginForwardingArena(Generation::Old, {region, fx.region1()}));
        ZGeneration::generation(region->generation_id())->forwarding(to_zaddress_unsafe(region->GetRegionStart()))->mark_done();
}

bool InstallOwnerReceipt(GcHeapFixture& fx, MAddress& from, MAddress& to)
{
    PlaceOwnerObjects(fx);
    // CompleteRelocationRequests consumes the current relocation set through
    // ForwardingTable::FindTo.  Build that exact active product state instead
    // of planting a retired table (which FindTo deliberately stopped scanning
    // when relocation-set reset was aligned with ZGC).
    ZPage* region = fx.region0();
    from = reinterpret_cast<MAddress>(fx.obj0);
    to = reinterpret_cast<MAddress>(fx.obj1);
    GC_EXPECT_TRUE(GcHeapFixture::MarkStrong(region, fx.obj0));
    GC_EXPECT_TRUE(GcHeapFixture::MarkStrong(fx.region1(), fx.obj1));
    GC_EXPECT_TRUE(BeginForwardingArena(Generation::Old, {region, fx.region1()}));
        ForwardingEntries* entries = (*ZGeneration::generation(static_cast<ZGenerationId>(region->GetOwnerGeneration()))).forwarding_table().get(to_zaddress_unsafe(region->GetRegionStart()));
    ForwardingCursor cursor;
    if (entries == nullptr || untype(entries->find(to_zaddress_unsafe(from), &cursor)) != 0 || untype(entries->insert(to_zaddress(from), to_zaddress(to), &cursor)) != to) {
        return false;
    }
    // Only the source is pending in this claimant fixture. The second sparse
    // page was needed for selection; publish its completed identity before
    // exercising a worker with an externally claimed source.
    auto* companion = ZGeneration::generation((fx.region1())->generation_id())->forwarding(to_zaddress_unsafe((fx.region1())->GetRegionStart()));
    GC_EXPECT_TRUE(companion != nullptr && companion->claim());
    GC_EXPECT_EQ(untype(companion->find(to_zaddress_unsafe(to), &cursor)), MAddress(0));
    GC_EXPECT_EQ(untype(companion->insert(to_zaddress(to), to_zaddress(to), &cursor)), to);
    companion->release_page();
    companion->mark_done();
    // The mapping is ready, but page completion belongs to the worker.
    // ZRelocateTask marks done after processing the claimed forwarding.
    return true;
}

bool RunParallelProductEntryClosesGeneration()
{
    GcHeapFixture fx;
    auto& manager = Heap::GetHeap().page_allocator();
    PrepareOwnerRegion(fx);

    ZRelocateQueue& queue = (*(*ZGeneration::generation(static_cast<ZGenerationId>(Generation::Old))).relocate().queue());
    auto& old = Heap::GetHeap().old();
    if (old.Workers() == nullptr) MapleRuntime::GcUnit::InitializeGenerationWorkers(old, 3);
    old.Workers()->set_active_workers(3);
    old.Workers()->set_active();
    ZRelocate::StartRelocationTasks(old.id());
    old.relocate().relocate(&old.relocation_set());
    old.Workers()->set_inactive();
    const bool closed = !queue.is_active() && queue.queue.length() == 0;
    return closed;
}

bool RunSerialProductEntryClosesGeneration()
{
    GcHeapFixture fx;
    auto& manager = Heap::GetHeap().page_allocator();
    PrepareOwnerRegion(fx);

    ZRelocateQueue& queue = (*(*ZGeneration::generation(static_cast<ZGenerationId>(Generation::Old))).relocate().queue());
    // ZRelocate uses the generation worker entry even with one participant.
    auto& old = Heap::GetHeap().old();
    if (old.Workers() == nullptr) MapleRuntime::GcUnit::InitializeGenerationWorkers(old, 1);
    old.Workers()->set_active_workers(1);
    old.Workers()->set_active();
    ZRelocate::StartRelocationTasks(old.id());
    old.relocate().relocate(&old.relocation_set());
    old.Workers()->set_inactive();
    return !queue.is_active() && queue.queue.length() == 0;
}

#if defined(MRT_TESTABLE_INTERNALS)
class YoungForwardTestRuntime : public Runtime {
public:
    explicit YoungForwardTestRuntime(MutatorManager& manager)
    {
        mutatorManager = &manager;
        runtime = this;
    }

    ~YoungForwardTestRuntime() override { runtime = nullptr; }

    RuntimeParam GetRuntimeParam() const override { return RuntimeParam {}; }
    void SetGCThreshold(uint64_t) override {}
};

bool RunYoungRuntimeProductEntry()
{
    // gc_unit does not start the language scheduler.  The product phase
    // transition still visits its real global mutator list, so initialize just
    // that list and its lock in this isolated child (which exits via _exit).
    if (CJ_ScheduleManagerInit() != 0) {
        return false;
    }
    MutatorManager mutatorManager;
    YoungForwardTestRuntime runtime(mutatorManager);
    RegionManager& space = Heap::GetHeap().page_allocator();
    RegionManager& manager = space;

    ZRelocateQueue& queue = (*(*ZGeneration::generation(static_cast<ZGenerationId>(Generation::Young))).relocate().queue());

    Heap& collector = Heap::GetHeap();
#if defined(MRT_TESTABLE_INTERNALS)
    RelocationReceiptTest::BindCollector(collector);
#endif
    MapleRuntime::GcUnit::InitializeGenerationWorkers((*ZGeneration::young()), 1);
    ZStat::Initialize();
    RelocationReceiptTest::ForwardYoungFromRuntimeEntry(collector);

    return !queue.is_active() && queue.queue.length() == 0;
}
#endif

} // namespace

// ZGC has no dedicated gtest for the relocation worker entry. These
// task-result checks exercise WorkerTaskDispatcher's complete-before-return
// contract through the generation worker set that ZRelocate uses.
GC_TEST(RelocateWorkers, FixedParticipantsCompleteEachBorrowedTask)
{
    for (uint32_t count : { 1u, 3u }) {
        ZStatWorkers statWorkers;
        MapleRuntime::GcUnit::WorkerBudgetFixture workersBudget(count);
        ZWorkers workers(ZGenerationId::old, &statWorkers);
        class Task : public ZTask {
        public:
            explicit Task(uint32_t count) : ZTask("ZWorkersUnitVisits"), visits(count, 0), handles(count) {}
            void work() override
            {
                const uint32_t id = WorkerThread::worker_id();
                ++visits[id];
                handles[id] = pthread_self();
            }
            std::vector<uint32_t> visits;
            std::vector<pthread_t> handles;
        } task(count);
        workers.run(&task);
        workers.run(&task);
        GC_EXPECT_EQ(workers.active_workers(), count);
        std::vector<pthread_t> owned;
        workers.threads_do([&](WorkerThread* thread) { owned.push_back(thread->os_thread()); });
        GC_EXPECT_EQ(owned.size(), count);
        for (uint32_t id = 0; id < count; ++id) {
            GC_EXPECT_EQ(task.visits[id], 2u);
            GC_EXPECT_FALSE(pthread_equal(task.handles[id], pthread_self()));
            bool owns = false;
            for (pthread_t thread : owned) owns = owns || pthread_equal(task.handles[id], thread);
            GC_EXPECT_TRUE(owns);
        }
    }
}

GC_TEST(RelocateWorkers, YoungAndOldOwnDistinctThreads)
{
    ZStatWorkers youngStats, oldStats;
    MapleRuntime::GcUnit::WorkerBudgetFixture youngBudget(1);
    ZWorkers young(ZGenerationId::young, &youngStats);
    MapleRuntime::GcUnit::WorkerBudgetFixture oldBudget(1);
    ZWorkers old(ZGenerationId::old, &oldStats);
    std::vector<pthread_t> youngThreads;
    young.threads_do([&](WorkerThread* thread) { youngThreads.push_back(thread->os_thread()); });
    GC_EXPECT_EQ(youngThreads.size(), 1u);
    unsigned oldThreads = 0;
    old.threads_do([&](WorkerThread* thread) {
        ++oldThreads;
        for (pthread_t other : youngThreads) GC_EXPECT_FALSE(pthread_equal(thread->os_thread(), other));
    });
    GC_EXPECT_EQ(oldThreads, 1u);
}

// ZGC zRelocate.cpp:134-191: duplicate requests share one claim, with done
// published by the worker before leave() prunes and wakes requesters.
GC_TEST(RelocateWorkers, RelocationRequestHasOneCompletionOwnerBeforeRunReturns)
{
    GcHeapFixture fx;
    MAddress from = 0, to = 0;
    GC_EXPECT_TRUE(InstallOwnerReceipt(fx, from, to));
    auto* owner = ZGeneration::generation(fx.region0()->generation_id())->forwarding(to_zaddress_unsafe(fx.region0()->GetRegionStart()));
    ZRelocateQueue queue;
    queue.activate(3);
    std::thread requester([&] { queue.add_and_wait(owner); });
    std::atomic<size_t> completionOwners{0};
    ZStatWorkers statWorkers;
    MapleRuntime::GcUnit::WorkerBudgetFixture workersBudget(3);
    ZWorkers workers(ZGenerationId::old, &statWorkers);
    class RequestTask : public ZTask {
    public:
        RequestTask(ZRelocateQueue& queue, ZForwarding* owner, std::atomic<size_t>& count)
            : ZTask("ZWorkersUnitRequest"), queue(queue), owner(owner), count(count) {}
        void work() override
        {
            while (!owner->is_done()) {
                if (auto* selected = queue.synchronize_poll()) {
                    selected->release_page();
                    selected->mark_done();
                    ++count;
                }
                std::this_thread::yield();
            }
            queue.leave();
        }
    private:
        ZRelocateQueue& queue;
        ZForwarding* owner;
        std::atomic<size_t>& count;
    } task(queue, owner, completionOwners);
    workers.run(&task);
    requester.join();
    queue.deactivate();
    GC_EXPECT_EQ(untype(owner->find(to_zaddress_unsafe(from))), to);
    GC_EXPECT_EQ(completionOwners.load(), 1U);
    GC_EXPECT_TRUE(owner->is_done());
    GC_EXPECT_FALSE(queue.is_active());
}

#if defined(MRT_TESTABLE_INTERNALS)
GC_TEST(RelocateWorkers, ActualForwardTaskPreservesExternalClaimant)
{
    GcHeapFixture fx;
    MAddress from = 0, to = 0;
    GC_EXPECT_TRUE(InstallOwnerReceipt(fx, from, to));
    auto owner = ZGeneration::generation((fx.region0())->generation_id())->forwarding(to_zaddress_unsafe((fx.region0())->GetRegionStart()));
    GC_EXPECT_TRUE(owner->claim());
    RegionManager manager;
    auto& queue = (*ZGeneration::old()->relocate().queue());
    queue.activate(1);
    // ForwardTask polls the owning generation's workers, as the runtime entry
    // does. This component fixture must provide that existing dependency.
    auto& old = Heap::GetHeap().old();
    if (old.Workers() == nullptr) MapleRuntime::GcUnit::InitializeGenerationWorkers(old, 1);
    ForwardTask<Generation::Old> task(manager, &(*ZGeneration::old()).relocation_set());
    WorkerFixture workerIdentity;
    task.work();
    GC_EXPECT_FALSE(owner->is_done());
    GC_EXPECT_TRUE(owner->is_claimed());
    owner->release_page();
    owner->mark_done();
    (void)queue.synchronize_poll();
    GC_EXPECT_TRUE(owner->is_done());
}

GC_TEST(RelocateWorkers, ClaimLoserWaitsForPageCompletionAndFindsEntry)
{
    GcHeapFixture fx;
    MAddress from = 0, to = 0;
    GC_EXPECT_TRUE(InstallOwnerReceipt(fx, from, to));
    auto owner = ZGeneration::generation((fx.region0())->generation_id())->forwarding(to_zaddress_unsafe((fx.region0())->GetRegionStart()));
    GC_EXPECT_TRUE(owner->claim());
    RegionManager manager;
    auto& queue = (*ZGeneration::old()->relocate().queue());
    queue.activate(2);
    auto& old = Heap::GetHeap().old();
    if (old.Workers() == nullptr) MapleRuntime::GcUnit::InitializeGenerationWorkers(old, 1);
    std::atomic<MAddress> answer{ 0 };
    std::thread waiter([&] {
        (void)queue.add_and_wait(owner);
        answer.store(untype(owner->find(to_zaddress_unsafe(from))), std::memory_order_release);
    });
    bool pending = false;
    {
        ForwardTask<Generation::Old> task(manager, &(*ZGeneration::old()).relocation_set());
        std::thread worker([&] { WorkerFixture workerIdentity; task.work(); });
        // ZGC zRelocate.cpp:1211: an ordinary worker leaves when its iterator
        // is exhausted; task destruction deactivates after all work joins.
        worker.join();
        pending = !owner->is_done() && answer.load(std::memory_order_acquire) == 0;
        owner->release_page();
        owner->mark_done();
        (void)queue.synchronize_poll();
        queue.leave(); // the externally claimed page's participant completes
        waiter.join();
    }
    const bool closed = !queue.is_active() && queue.queue.length() == 0;
    GC_EXPECT_TRUE(pending);
    GC_EXPECT_TRUE(closed);
    GC_EXPECT_EQ(answer.load(), to);
}
#endif

GC_OTHER_VM_TEST(RelocateWorkers, ProductParallelEntryRegistersWorkersAndClosesGeneration)
{
    GC_EXPECT_TRUE(RunParallelProductEntryClosesGeneration());
}

GC_OTHER_VM_TEST(RelocateWorkers, ProductSerialEntryRegistersWorkerAndClosesGeneration)
{
    GC_EXPECT_TRUE(RunSerialProductEntryClosesGeneration());
}

namespace {
// Park the real relocation workers using the queue's normal GC synchronization
// protocol, then request resize while that product task is already running.
// No test callback or timing race decides when the request is issued.
void ResizeRunningRelocation(ZGeneration& generation, uint32_t initial = 1, uint32_t requested = 3)
{
    auto* queue = generation.relocate().queue();
    const auto synchronizedCount = [&] {
        std::lock_guard<std::mutex> guard(queue->lock);
        return queue->nsynchronized;
    };
    queue->synchronize();
    ZRelocate::StartRelocationTasks(generation.id());
    std::thread relocating([&] { generation.relocate().relocate(&generation.relocation_set()); });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (synchronizedCount() != initial && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::yield();
    }
    const bool running = synchronizedCount() == initial;
    generation.Workers()->request_resize_workers(requested);
    queue->desynchronize();
    relocating.join();
    GC_EXPECT_TRUE(running);
}
}

// ZGC zRelocate.cpp:1193-1224 and zWorkers.cpp:108-124. A request made
// during the real relocation task must restart it with the new worker budget.
// zRelocate.cpp:1152 publishes done on the forwarding after the page may have
// been freed (zRelocate.cpp:1047). Observe that object, not the cached page.
// zRelocationSetSelector.cpp:155-156: one live page is not selected at
// fragmentation limit 0. region1 is installed only so the selector keeps
// region0. It is claimed and marked done first, so ForwardTask::work does
// not process it (zRelocate.cpp:562).
GC_OTHER_VM_TEST(RelocateWorkers, ProductEntryRestartsWithRequestedWorkers)
{
    GcHeapFixture fx;
    PlaceOwnerObjects(fx);
    GC_EXPECT_TRUE(GcHeapFixture::MarkStrong(fx.region0(), fx.obj0));
    GC_EXPECT_TRUE(GcHeapFixture::MarkStrong(fx.region1(), fx.obj1));
    GC_EXPECT_TRUE(BeginForwardingArena(Generation::Old, {fx.region0(), fx.region1()}));
    ZForwarding* const companion = ZGeneration::generation((fx.region1())->generation_id())->forwarding(to_zaddress_unsafe((fx.region1())->GetRegionStart()));
    const MAddress companionTo = reinterpret_cast<MAddress>(fx.obj1);
    GC_EXPECT_TRUE(companion != nullptr && companion->claim());
    ForwardingCursor companionCursor;
    GC_EXPECT_EQ(untype(companion->find(to_zaddress_unsafe(companionTo), &companionCursor)), MAddress(0));
    GC_EXPECT_EQ(untype(companion->insert(to_zaddress(companionTo), to_zaddress(companionTo), &companionCursor)), companionTo);
    companion->release_page();
    companion->mark_done();
    auto& old = Heap::GetHeap().old();
    auto& manager = Heap::GetHeap().page_allocator();
    if (old.Workers() == nullptr) MapleRuntime::GcUnit::InitializeGenerationWorkers(old, 3);
    old.Workers()->set_active_workers(1);
    old.Workers()->set_active();
    ZForwarding* const forwarding = ZGeneration::generation((fx.region0())->generation_id())->forwarding(to_zaddress_unsafe((fx.region0())->GetRegionStart()));
    GC_EXPECT_TRUE(forwarding != nullptr);
    ResizeRunningRelocation(old);
    const auto active = old.Workers()->active_workers();
    old.Workers()->set_inactive();
    const bool done = forwarding->is_done();
    const bool queueActive = old.relocate().queue()->is_active();
    std::fprintf(stderr, "ASSERT_RELOCATE_RESTART executed=1 active=%u done=%d queue_active=%d\n",
                 active, done ? 1 : 0, queueActive ? 1 : 0);
    GC_EXPECT_EQ(active, 3u);
    GC_EXPECT_TRUE(done);
    GC_EXPECT_FALSE(queueActive);
}

// The young branch must also select ZWorkers::run(ZRestartableTask*),
// including an empty installed set at the end of a relocation cycle.
GC_OTHER_VM_TEST(RelocateWorkers, YoungProductEntryRestartsWithRequestedWorkers)
{
    GcHeapFixture fx;
    auto& young = Heap::GetHeap().young();
    if (young.Workers() == nullptr) MapleRuntime::GcUnit::InitializeGenerationWorkers(young, 3);
    young.Workers()->set_active_workers(1);
    young.Workers()->set_active();
    ResizeRunningRelocation(young);
    const auto active = young.Workers()->active_workers();
    young.Workers()->set_inactive();
    GC_EXPECT_EQ(active, 3u);
    GC_EXPECT_FALSE(young.relocate().queue()->is_active());
}

namespace {
// Retained source pages stop real workers in detach_page (or the in-place
// claim wait). Three pages hold the initial batch; the fourth holds its
// successor. This leaves ordinary forwarding work pending at the observation
// point, so ZWorkers' end-of-task resize cannot satisfy the assertion.
// ZGC zRelocate.cpp:1206-1214, zForwarding.cpp:86-157.
void CheckResizeBeforeRemainingForwarding(Generation id)
{
    GcHeapFixture fx;
    ZPage* pages[4] = {fx.region0(), fx.region1(), nullptr, nullptr};
    const PageAge age = id == Generation::Young ? PageAge::eden : PageAge::old;
    for (size_t i = 0; i < 4; ++i) {
        if (pages[i] == nullptr) {
            pages[i] = ZPage::InitRegion(ZPage::GranuleIndex(fx.heapStart) + i,
                                       ZGranuleSize, ZPageType::small);
            PublishAllocatedPage(pages[i]);
        }
        pages[i]->reset(age);
        auto* object = fx.PlaceObject(pages[i]->GetRegionStart());
        // This isolated relocation fixture starts after the promotion barrier.
        // Supply its input contract (ZGC zRelocate.cpp:742-749); the assertions
        // below observe worker resizing, not promotion-barrier production.
        ZIterator::basic_oop_iterate(object, [](RefField<>& field) {
            field.StoreColoured(ZAddress::store_good(zaddress::null));
        });
        pages[i]->SetRegionAllocPtr(reinterpret_cast<MAddress>(object) + object->GetSize());
        GC_EXPECT_TRUE(GcHeapFixture::MarkStrong(pages[i], object));
    }
    GC_EXPECT_TRUE(BeginForwardingArena(id, {pages[0], pages[1], pages[2], pages[3]}));
    auto& generation = (*ZGeneration::generation(static_cast<ZGenerationId>(id)));
    auto* queue = generation.relocate().queue();
    ZForwarding* owners[4] = {};
    ZRelocationSetIterator iterator(&generation.relocation_set());
    for (auto& owner : owners) {
        GC_EXPECT_TRUE(iterator.next(&owner));
        GC_EXPECT_TRUE(owner->retain_page(queue));
    }
    if (generation.Workers() == nullptr) MapleRuntime::GcUnit::InitializeGenerationWorkers(generation, 3);
    auto* workers = generation.Workers();
    workers->set_active_workers(3);
    workers->set_active();
    ZRelocate::StartRelocationTasks(generation.id());
    std::thread relocating([&] { generation.relocate().relocate(&generation.relocation_set()); });
    const auto waitUntil = [](const auto& predicate) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!predicate() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::yield();
        }
        return predicate();
    };
    const bool initialBatch = waitUntil([&] {
        return owners[0]->is_claimed() && owners[1]->is_claimed() && owners[2]->is_claimed();
    });
    const bool remainingUnclaimed = !owners[3]->is_claimed();
    workers->request_resize_workers(1);
    for (size_t i = 0; i < 3; ++i) owners[i]->release_page();
    const bool remainingClaimed = waitUntil([&] { return owners[3]->is_claimed(); });
    uint32_t activeWhilePending;
    {
        // Same lock as the product resize writer, avoiding an unsynchronized
        // read of WorkerThreads' active count while a batch is restarting.
        std::lock_guard<std::mutex> lock(*workers->resizing_lock());
        activeWhilePending = workers->active_workers();
    }
    const bool remainingPending = !owners[3]->is_done();
    owners[3]->release_page();
    relocating.join();
    const auto finalActive = workers->active_workers();
    workers->set_inactive();
    bool completed = true;
    for (auto* owner : owners) completed = completed && owner->is_done();
    std::fprintf(stderr,
        "RELOCATE_RESIZE_PENDING generation=%s initial_batch=%d remaining_unclaimed=%d "
        "remaining_claimed=%d remaining_pending=%d active_while_pending=%u final_active=%u\n",
        id == Generation::Young ? "young" : "old", initialBatch, remainingUnclaimed,
        remainingClaimed, remainingPending, activeWhilePending, finalActive);
    GC_EXPECT_TRUE(initialBatch);
    GC_EXPECT_TRUE(remainingUnclaimed);
    GC_EXPECT_TRUE(remainingClaimed);
    GC_EXPECT_TRUE(remainingPending);
    std::fprintf(stderr, "ASSERT_RELOCATE_RESIZE_BEFORE_COMPLETION executed=1 active=%u expected=1\n",
                 activeWhilePending);
    GC_EXPECT_EQ(activeWhilePending, 1u);
    GC_EXPECT_EQ(finalActive, 1u);
    GC_EXPECT_TRUE(completed);
    GC_EXPECT_FALSE(queue->is_active());
}
}

GC_OTHER_VM_TEST(RelocateWorkers, OldProductEntryReducesWorkersDuringRelocation)
{
    CheckResizeBeforeRemainingForwarding(Generation::Old);
}

GC_OTHER_VM_TEST(RelocateWorkers, YoungProductEntryReducesWorkersDuringRelocation)
{
    CheckResizeBeforeRemainingForwarding(Generation::Young);
}

// ZGC zRelocationSet.hpp:70-78 / zArray.inline.hpp:131-132: one shared parallel
// cursor. ForwardTask::work (zRelocate.cpp) calls this same next(). claim()
// would hide a repeated index, so the assertion counts next() results.
GC_OTHER_VM_TEST(RelocateWorkers, ParallelCursorClaimsEachIndexOnce)
{
    constexpr size_t kPages = 256;
    constexpr unsigned kThreads = 64;
    CreateStandaloneHeap(kPages + 8);
    ThreadLocal::SetThreadType(ThreadType::FP_THREAD);
    ZStat::Initialize();
    std::vector<ZPage*> pages;
    pages.reserve(kPages);
    for (size_t i = 0; i < kPages; ++i) {
        ZPage* page = Heap::alloc_page(ZPageSizeSmall, ZPageType::small, PageAge::old,
                                        MapleRuntime::GcUnit::NonBlockingAllocationFlags());
        GC_EXPECT_TRUE(page != nullptr);
        if (page == nullptr) {
            return;
        }
        pages.push_back(page);
    }
    auto& generation = *ZGeneration::old();
    if (generation.Workers() == nullptr) MapleRuntime::GcUnit::InitializeGenerationWorkers(generation, 1);
    generation.Workers()->set_active_workers(1);
    ZRelocationSetSelector selector(0.0);
    for (ZPage* page : pages) {
        selector.register_live_page(page);
    }
    selector.select();
    generation.relocation_set().install(&selector);
    const size_t installed = generation.relocation_set().nforwardings();
    std::vector<std::vector<ZForwarding*>> bags(kThreads);
    if (installed == pages.size()) {
        ZRelocationSetParallelIterator iter(&generation.relocation_set());
        std::atomic<unsigned> arrived{0};
        std::atomic<bool> go{false};
        std::vector<std::thread> threads;
        threads.reserve(kThreads);
        for (unsigned t = 0; t < kThreads; ++t) {
            threads.emplace_back([&iter, &bags, &arrived, &go, t] {
                if (arrived.fetch_add(1u, std::memory_order_acq_rel) + 1u == kThreads) {
                    go.store(true, std::memory_order_release);
                } else {
                    while (!go.load(std::memory_order_acquire)) {
                        std::this_thread::yield();
                    }
                }
                for (ZForwarding* owner = nullptr; iter.next(&owner);) {
                    bags[t].push_back(owner);
                }
            });
        }
        for (std::thread& thread : threads) {
            thread.join();
        }
    }
    std::vector<ZForwarding*> got;
    for (const auto& bag : bags) {
        got.insert(got.end(), bag.begin(), bag.end());
    }
    std::sort(got.begin(), got.end());
    size_t duplicate = 0;
    size_t unique = 0;
    for (size_t i = 0; i < got.size();) {
        size_t j = i + 1;
        while (j < got.size() && got[j] == got[i]) {
            ++j;
        }
        ++unique;
        if (j - i > 1) {
            duplicate += j - i - 1;
        }
        i = j;
    }
    std::fprintf(stderr,
                 "RELOCATION_SET_PARALLEL_CURSOR installed=%zu got=%zu unique=%zu duplicate=%zu\n",
                 installed, got.size(), unique, duplicate);
    std::fprintf(stderr, "ASSERT_RELOCATION_SET_PARALLEL_CURSOR_UNIQUE executed=1 duplicate=%zu got=%zu\n",
                 duplicate, got.size());
    GC_EXPECT_EQ(installed, pages.size());
    GC_EXPECT_EQ(duplicate, 0u);
    GC_EXPECT_EQ(got.size(), installed);
    generation.relocation_set().reset(&Heap::GetHeap().page_allocator());
    for (ZPage* page : pages) {
        Heap::free_page(page);
    }
}

#if defined(MRT_TESTABLE_INTERNALS)
GC_OTHER_VM_TEST(RelocateWorkers, ProductYoungRuntimeEntryClosesRelocationRequestGeneration)
{
    GC_EXPECT_TRUE(RunYoungRuntimeProductEntry());
}
#endif

// The collected heap owns the runtime pool (ZGC zCollectedHeap.cpp:310-311),
// independently of either generation's GC worker set.
GC_TEST(RuntimeWorkers, CollectedHeapOwnsActiveRuntimePool)
{
    WorkerThreads* workers = ZCollectedHeap::heap()->safepoint_workers();
    GC_EXPECT_TRUE(workers != nullptr);
    const uint32_t count = workers->max_workers();
    GC_EXPECT_TRUE(count > 0);
    GC_EXPECT_EQ(workers->active_workers(), count);
    GC_EXPECT_EQ(workers->created_workers(), count);
    class RuntimeResultTask final : public WorkerTask {
    public:
        explicit RuntimeResultTask(uint32_t count)
            : WorkerTask("RuntimeResultTask"), size(count), results(new std::atomic<uint32_t>[count])
        {
            for (uint32_t i = 0; i < size; ++i) results[i].store(0);
        }
        void work(uint32_t id) override
        {
            if (id >= size || WorkerThread::worker_id() != id) {
                invalid.fetch_add(1);
                return;
            }
            results[id].fetch_add(1);
        }
        const uint32_t size;
        std::unique_ptr<std::atomic<uint32_t>[]> results;
        std::atomic<uint32_t> invalid{0};
    } task(count);
    workers->run_task(&task);
    std::fprintf(stderr, "RUNTIME_WORKERS_RESULT workers=%u invalid=%u\n", count, task.invalid.load());
    GC_EXPECT_EQ(task.invalid.load(), 0u);
    for (uint32_t i = 0; i < count; ++i) {
        GC_EXPECT_EQ(task.results[i].load(), 1u);
    }
}

// Runtime threads are created by the real collected-heap constructor. Exercise
// its normal shutdown in an exec-isolated process so other fixtures keep theirs.
GC_OTHER_VM_TEST(RuntimeWorkers, HeapStopJoinsRuntimePool)
{
    WorkerThreads* workers = ZCollectedHeap::heap()->safepoint_workers();
    GC_EXPECT_TRUE(workers != nullptr);
    const uint32_t createdBefore = workers->created_workers();
    const uint32_t activeBefore = workers->active_workers();
    GC_EXPECT_TRUE(createdBefore > 0);
    GC_EXPECT_TRUE(activeBefore > 0);

    Heap::GetHeap().StopGCWork();
    std::fprintf(stderr, "RUNTIME_WORKERS_STOP_RESULT before_created=%u before_active=%u created=%u active=%u\n",
                 createdBefore, activeBefore, workers->created_workers(), workers->active_workers());
    GC_EXPECT_EQ(workers->created_workers(), 0u);
    GC_EXPECT_EQ(workers->active_workers(), 0u);

    // The main entry also stops an existing heap before static destruction.
    Heap::GetHeap().StopGCWork();
    GC_EXPECT_EQ(workers->created_workers(), 0u);
    GC_EXPECT_EQ(workers->active_workers(), 0u);
}

// The external teardown-order runner observes this real main/heap at the
// shutdown and completion boundaries; the body never stops the pool itself.
GC_OTHER_VM_TEST(RuntimeWorkers, ActivePoolBeforeHarnessShutdown)
{
    WorkerThreads* workers = ZCollectedHeap::heap()->safepoint_workers();
    GC_EXPECT_TRUE(workers != nullptr);
    GC_EXPECT_TRUE(workers->created_workers() > 0);
    GC_EXPECT_TRUE(workers->active_workers() > 0);
    std::fprintf(stderr, "RUNTIME_WORKERS_LIVE created=%u active=%u\n",
                 workers->created_workers(), workers->active_workers());
}

namespace {
// Exhaust real allocator capacity so relocation must use its in-place path.
// The GDB companion reads the published statistics at queue deactivation.
void RunRelocationEndCounts(Generation id, ZPageType type, uint32_t workers, bool exhaust = true, bool interleaveYoung = false)
{
    CreateStandaloneHeap(64);
    ZHeuristics::set_medium_page_size();
    GcHeapFixture fx;
    auto& generation = (*ZGeneration::generation(static_cast<ZGenerationId>(id)));
    const PageAge age = id == Generation::Old ? PageAge::old : PageAge::survivor1;
    const size_t size = type == ZPageType::small ? ZPageSizeSmall : ZPageSizeMediumMin;
    GC_EXPECT_TRUE(size != 0);
    ZPage* first = Heap::alloc_page(size, type, age, NonBlockingAllocationFlags());
    ZPage* second = Heap::alloc_page(size, type, age, NonBlockingAllocationFlags());
    GC_EXPECT_TRUE(first != nullptr && second != nullptr);
    GcHeapFixture::AdvanceGeneration(id);
    for (ZPage* page : {first, second}) {
        BaseObject* object = fx.PlaceObject(page->GetRegionStart());
        HeapSlotAt<>(page->GetRegionStart() + sizeof(BaseObject)).StoreColoured(StoreGoodPointer(nullptr));
        page->SetRegionAllocPtr(page->GetRegionStart() + object->GetSize());
        GC_EXPECT_TRUE(GcHeapFixture::MarkStrong(page, object));
    }
    GC_EXPECT_TRUE(BeginForwardingArena(id, {first, second}));
    std::vector<ZPage*> occupied;
    if (exhaust) {
        while (ZPage* page = Heap::alloc_page(ZPageSizeSmall, ZPageType::small,
                                             PageAge::old, NonBlockingAllocationFlags())) {
            occupied.push_back(page);
        }
    }
    if (generation.Workers() == nullptr) MapleRuntime::GcUnit::InitializeGenerationWorkers(generation, workers);
    generation.Workers()->set_active_workers(workers);
    generation.Workers()->set_active();
    std::thread youngStart;
    if (interleaveYoung) {
        auto& young = (*ZGeneration::young());
        if (young.Workers() == nullptr) MapleRuntime::GcUnit::InitializeGenerationWorkers(young, 1);
        young.Workers()->set_active_workers(1);
        young.Workers()->set_active();
        std::vector<ZForwarding*> sources;
        ZRelocationSetIterator pending(&generation.relocation_set());
        for (ZForwarding* forwarding; pending.next(&forwarding);) sources.push_back(forwarding);
        youngStart = std::thread([sources, &young] {
            pthread_setname_np(pthread_self(), "count-young");
            // All old source results exist before young starts. The external
            // observer can hold the old publishing thread while this thread
            // runs; neither the fixture nor debugger writes product counters.
            for (ZForwarding* source : sources) {
                while (!source->is_done()) std::this_thread::yield();
            }
            ZRelocate::StartRelocationTasks(young.id());
        });
    }
    ZRelocate::StartRelocationTasks(generation.id());
    generation.relocate().relocate(&generation.relocation_set());
    if (youngStart.joinable()) youngStart.join();
    // A second task sees already claimed forwardings. Its freshly constructed
    // allocators must publish zero, independent of the first task's failures.
    ZRelocate::StartRelocationTasks(generation.id());
    generation.relocate().relocate(&generation.relocation_set());
    if (interleaveYoung) {
        auto& young = (*ZGeneration::young());
        young.relocate().relocate(&young.relocation_set());
        young.Workers()->set_inactive();
    }
    generation.Workers()->set_inactive();
    GC_EXPECT_FALSE(generation.relocate().queue()->is_active());
    ZRelocationSetIterator iter(&generation.relocation_set());
    size_t completed = 0;
    for (ZForwarding* forwarding; iter.next(&forwarding);) {
        GC_EXPECT_TRUE(forwarding->is_done());
        GC_EXPECT_TRUE(untype(forwarding->find(ZOffset::address_unsafe(forwarding->start()))) != 0);
        ++completed;
    }
    std::fprintf(stderr, "RELOCATION_END_RESULT completed=%zu occupied=%zu\n", completed, occupied.size());
    GC_EXPECT_EQ(completed, size_t{2});
    // This isolated child owns the exhausted heap until process exit.
}
}
GC_RUNTIME_OTHER_VM_TEST(RelocationEndCounts, OldSmall)
{
    RunRelocationEndCounts(Generation::Old, ZPageType::small, 1);
}
GC_RUNTIME_OTHER_VM_TEST(RelocationEndCounts, OldMedium)
{
    RunRelocationEndCounts(Generation::Old, ZPageType::medium, 3);
}
GC_RUNTIME_OTHER_VM_TEST(RelocationEndCounts, YoungSmall)
{
    RunRelocationEndCounts(Generation::Young, ZPageType::small, 3);
}
GC_RUNTIME_OTHER_VM_TEST(RelocationEndCounts, YoungMedium)
{
    RunRelocationEndCounts(Generation::Young, ZPageType::medium, 1);
}

GC_RUNTIME_OTHER_VM_TEST(RelocationEndCounts, OldSmallAvailable)
{
    RunRelocationEndCounts(Generation::Old, ZPageType::small, 1, false);
}

GC_RUNTIME_OTHER_VM_TEST(RelocationEndCounts, OldMediumAvailable)
{
    RunRelocationEndCounts(Generation::Old, ZPageType::medium, 1, false);
}

GC_RUNTIME_OTHER_VM_TEST(RelocationEndCounts, YoungSmallAvailable)
{
    RunRelocationEndCounts(Generation::Young, ZPageType::small, 1, false);
}

GC_RUNTIME_OTHER_VM_TEST(RelocationEndCounts, YoungMediumAvailable)
{
    RunRelocationEndCounts(Generation::Young, ZPageType::medium, 1, false);
}

GC_RUNTIME_OTHER_VM_TEST(RelocationEndCounts, OldSmallYoungStart)
{
    RunRelocationEndCounts(Generation::Old, ZPageType::small, 1, true, true);
}

GC_RUNTIME_OTHER_VM_TEST(RelocationEndCounts, OldMediumYoungStart)
{
    RunRelocationEndCounts(Generation::Old, ZPageType::medium, 3, true, true);
}

// ZGC zForwarding.cpp:95-101; zRemembered.cpp:284-317; zRelocate.cpp:1152.
// Hold a real reader reference until the old worker has inverted the count.
// The young phase must then wait for that worker's publication before scanning.
GC_OTHER_VM_TEST(ForwardingRetain1316, YoungScanWaitsForInPlacePublication)
{
    B09RuntimeFixture runtime;
    GcHeapFixture fixture;
    auto& heap = Heap::GetHeap();
    auto& old = heap.old();
    auto& young = heap.young();
    PlaceOwnerObjects(fixture);
    for (auto* page : {fixture.region0(), fixture.region1()}) {
        auto* object = reinterpret_cast<BaseObject*>(page->GetRegionStart());
        HeapSlotAt<>(page->GetRegionStart() + sizeof(BaseObject)).StoreColoured(StoreGoodPointer(nullptr));
        GC_EXPECT_TRUE(GcHeapFixture::MarkStrong(page, object));
    }
    GC_EXPECT_TRUE(BeginForwardingArena(Generation::Old, {fixture.region0(), fixture.region1()}));
    auto* owner = ZGeneration::generation(fixture.region0()->generation_id())->forwarding(to_zaddress_unsafe(fixture.region0()->GetRegionStart()));
    auto* queue = old.relocate().queue();
    GC_EXPECT_TRUE(owner->retain_page(queue));
    std::vector<ZPage*> occupied;
    while (auto* page = Heap::alloc_page(ZPageSizeSmall, ZPageType::small,
                                        PageAge::old, NonBlockingAllocationFlags())) {
        occupied.push_back(page);
    }
    heap.remembered().register_found_old(fixture.region0());
    heap.remembered().flip();
    if (young.Workers() == nullptr) MapleRuntime::GcUnit::InitializeGenerationWorkers(young, 1);
    young.Workers()->set_active_workers(1);
    young.Workers()->set_active();
    young.Mark().Start();
    young.set_phase(ZGenerationPhase::Mark);
    if (old.Workers() == nullptr) MapleRuntime::GcUnit::InitializeGenerationWorkers(old, 1);
    old.Workers()->set_active_workers(1);
    old.Workers()->set_active();
    ZRelocate::StartRelocationTasks(old.id());
    std::thread relocating([&] { old.relocate().relocate(&old.relocation_set()); });
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (owner->_ref_count.load() >= 0 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::yield();
    }
    const int32_t observedCount = owner->_ref_count.load();
    std::atomic<bool> scanReturned{false};
    bool doneAtScanReturn = false;
    auto stateAtScanReturn = ZForwarding::ZPublishState::none;
    std::thread scanning([&] {
        heap.remembered().scan_and_follow(&young.Mark());
        doneAtScanReturn = owner->is_done();
        stateAtScanReturn = owner->_relocated_remembered_fields_state.load();
        scanReturned.store(true, std::memory_order_release);
    });
    bool queued = false;
    deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!scanReturned.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline) {
        {
            std::lock_guard<std::mutex> guard(queue->lock);
            queued = queue->queue.length() != 0;
        }
        if (queued) break;
        std::this_thread::yield();
    }
    owner->release_page();
    relocating.join();
    scanning.join();
    old.Workers()->set_inactive();
    young.Workers()->set_inactive();
    std::fprintf(stderr,
        "RETAIN1316_PRECONDITION negative_count=%d negative_observed=%d queued=%d occupied=%zu\n",
        observedCount, observedCount < 0, queued, occupied.size());
    const bool publicationConsumed = stateAtScanReturn == ZForwarding::ZPublishState::reject;
    std::fprintf(stderr, "RETAIN1316_TARGET executed=1 done=%d state=%d publication_consumed=%d\n",
                 doneAtScanReturn, static_cast<int>(stateAtScanReturn), publicationConsumed);
    GC_EXPECT_TRUE(doneAtScanReturn && publicationConsumed);
    GC_EXPECT_TRUE(observedCount < 0);
}
