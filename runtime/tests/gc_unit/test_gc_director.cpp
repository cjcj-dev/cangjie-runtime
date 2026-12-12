#include "Heap/z/zRootsIterator.hpp"
#include "gc_worker_fixture.hpp"
#include "Heap/z/zGlobals.hpp"
#include "gc_generation_test.hpp"
#include "Heap/z/zGeneration.hpp"
#include "Heap/z/zWorkers.hpp"
#include "Heap/z/zCollectedHeap.hpp"
#include "Heap/z/zDriver.hpp"
#include "Heap/z/zDirector.hpp"
#include "Heap/z/zHeap.hpp"
#include "Heap/z/zRelocationSetSelector.hpp"
#include "Heap/z/zStat.hpp"
#include "Heap/z/zPageAllocator.hpp"
#include "Base/TimeUtils.h"
#include "Cangjie.h"
#include "Common/ScopedObjectAccess.h"
#include "Mutator/MutatorManager.h"
#include "ObjectModel/MObject.h"
#include "TypeInfoManager.h"
#include "Inspector/ProfilerAgentImpl.h"
#include "gc_unittest.hpp"
#include "gc_capacity_objects.hpp"

#include <chrono>
#include <cfenv>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <thread>
#include <limits>

using namespace MapleRuntime;
using namespace MapleRuntime::GcUnit;

GC_COMPONENT_OTHER_VM_TEST(GcDirector, StallExpansionRunsOncePerCompletedCycle)
{
    ZSoftMaxPolicy policy;
    size_t soft = 64 * MB;
    auto tick = [&](bool stalling, bool completed) {
        soft = policy.update(soft, 2 * GB, 16 * MB, 8 * MB, ZGranuleSize, 0, 0, 0, 16,
                             true, stalling, completed);
        return soft;
    };
    GC_EXPECT_EQ(tick(true, false), 96 * MB);
    for (unsigned i = 0; i < 7; ++i) {
        GC_EXPECT_EQ(tick(true, false), 96 * MB);
    }
    GC_EXPECT_EQ(tick(false, false), 96 * MB);
    GC_EXPECT_EQ(tick(true, false), 96 * MB);
    GC_EXPECT_EQ(tick(true, true), 144 * MB);
    GC_EXPECT_EQ(tick(true, false), 144 * MB);
}

GC_TEST(GcDirector, SingleCompletionConsumedOnceAcrossSamplingBoundary)
{
    ZStatCycle young;
    ZStatCycle old;
    ZStatWorkers workers;
    ZSoftMaxPolicy policy;
    uint64_t lastYoung = 0;
    uint64_t lastOld = 0;
    size_t soft = 64 * MB;
    auto tick = [&](uint64_t now) {
        const bool newYoung = young.Stats(now).ConsumeCompletion(lastYoung);
        const bool newOld = old.Stats(now).ConsumeCompletion(lastOld);
        soft = policy.update(soft, 2 * GB, 16 * MB, 8 * MB, ZGranuleSize, 0, 0, 0, 16,
                             true, true, newYoung || newOld, newOld);
        return soft;
    };
    young.Initialize(0);
    old.Initialize(0);
    GC_EXPECT_EQ(tick(0), 96 * MB);
    young.AtStart(10000);
    constexpr uint64_t sampleTime = 30000;
    constexpr uint64_t endTime = 50000;
    // The first tick captured its timestamp before AtEnd and reads Stats after.
    young.AtEnd(endTime, &workers, false, true);
    GC_EXPECT_EQ(young.Stats(sampleTime).timeSinceLast, 0.0);
    GC_EXPECT_EQ(tick(sampleTime), 144 * MB);
    GC_EXPECT_EQ(tick(endTime + 20000), 144 * MB);
    old.AtStart(endTime + 30000);
    old.AtEnd(endTime + 40000, &workers, false, true);
    GC_EXPECT_EQ(tick(endTime + 50000), 216 * MB);
    GC_EXPECT_EQ(tick(endTime + 60000), 216 * MB);
}

GC_TEST(GcDirector, CompletionSequenceRolloverConsumedExactlyOnce)
{
    uint64_t lastCompleted = UINT64_MAX;
    ZStatCycleStats stats;
    stats.completedCollections = 0;
    GC_EXPECT_TRUE(stats.ConsumeCompletion(lastCompleted));
    GC_EXPECT_FALSE(stats.ConsumeCompletion(lastCompleted));
    stats.completedCollections = 1;
    GC_EXPECT_TRUE(stats.ConsumeCompletion(lastCompleted));
}

GC_TEST(GcDirector, CycleUsesWorkerAccountingAndControlledClock)
{
    ZStatCycle cycle;
    ZStatWorkers workers;
    cycle.Initialize(0);
    const uint64_t start = TimeUtil::NanoSeconds();
    cycle.AtStart(start);
    workers.at_start(2);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    workers.at_end();
    const auto recorded = workers.stats();
    GC_EXPECT_TRUE(recorded._accumulated_duration > 0.0);
    GC_EXPECT_TRUE(std::fabs(recorded._accumulated_time - 2.0 * recorded._accumulated_duration) < 0.000001);
    const uint64_t end = TimeUtil::NanoSeconds();
    cycle.AtEnd(end, &workers, true, true);
    const auto first = cycle.Stats(end + 1000000000);
    const double wall = static_cast<double>(end - start) / SECOND_TO_NANO_SECOND;
    GC_EXPECT_TRUE(std::fabs(first.serialTime - (wall - recorded._accumulated_duration)) < 0.000001);
    GC_EXPECT_TRUE(std::fabs(first.parallelTime - recorded._accumulated_time) < 0.000001);
    GC_EXPECT_TRUE(std::fabs(first.lastActiveWorkers - 2.0) < 0.000001);
    GC_EXPECT_EQ(first.timeSinceLast, 1.0);
    GC_EXPECT_EQ(first.warmupCycles, 1u);
    const auto reset = workers.stats();
    GC_EXPECT_EQ(reset._accumulated_duration, 0.0);
    GC_EXPECT_EQ(reset._accumulated_time, 0.0);
    workers.at_start(3);
    workers.at_end();
    cycle.AtStart(end);
    cycle.AtEnd(end + 1, &workers, false, false);
    GC_EXPECT_EQ(workers.stats()._accumulated_duration, 0.0);
    const auto unrecorded = cycle.Stats(end + 2);
    GC_EXPECT_TRUE(std::fabs(unrecorded.parallelTime - recorded._accumulated_time) < 0.000001);
    GC_EXPECT_EQ(unrecorded.warmupCycles, 1u);
}

#if defined(MRT_TESTABLE_INTERNALS)
GC_TEST(GcDirector, WorkerStatsIncludeInFlightBatch)
{
    uint64_t now = 1000000000;
    struct ClockScope {
        const uint64_t* previous;
        explicit ClockScope(const uint64_t& clock) : previous(ZStatWorkers::set_clock_for_test(&clock)) {}
        ~ClockScope() { ZStatWorkers::set_clock_for_test(previous); }
    } clockScope(now);
    ZStatWorkers workers;
    GC_EXPECT_EQ(workers.stats()._accumulated_time, 0.0);
    GC_EXPECT_EQ(workers.stats()._accumulated_duration, 0.0);
    workers.at_start(4);
    const auto stationary = workers.stats();
    GC_EXPECT_EQ(stationary._accumulated_time, 0.0);
    GC_EXPECT_EQ(stationary._accumulated_duration, 0.0);
    // Binary-exact quarter seconds avoid rounding in the equality oracle.
    for (uint64_t step = 1; step <= 4; ++step) {
        now += 250000000;
        const auto inFlight = workers.stats();
        GC_EXPECT_EQ(inFlight._accumulated_time, static_cast<double>(step));
        GC_EXPECT_EQ(inFlight._accumulated_duration, static_cast<double>(step) / 4.0);
        GC_EXPECT_EQ(inFlight._accumulated_time, 4.0 * inFlight._accumulated_duration);
    }
    now += 250000000;
    workers.at_end();
    now += 1000000000;
    const auto done = workers.stats();
    GC_EXPECT_EQ(done._accumulated_time, 5.0);
    GC_EXPECT_EQ(done._accumulated_duration, 1.25);
    GC_EXPECT_EQ(done._accumulated_time, 4.0 * done._accumulated_duration);
    GC_EXPECT_EQ(workers.get_and_reset_duration(), done._accumulated_duration);
    GC_EXPECT_EQ(workers.get_and_reset_time(), done._accumulated_time);
    GC_EXPECT_EQ(workers.stats()._accumulated_duration, 0.0);
    GC_EXPECT_EQ(workers.stats()._accumulated_time, 0.0);
}
#endif

GC_TEST(GcDirector, WarmupCountsOnlyWarmupRequests)
{
    ZStatCycle cycle;
    ZStatWorkers workers;
    cycle.Initialize(0);
    cycle.AtStart(1);
    cycle.AtEnd(2, &workers, false, true);
    GC_EXPECT_EQ(cycle.Stats(3).warmupCycles, 0u);
    GC_EXPECT_FALSE(cycle.Stats(3).isWarm);
    GC_EXPECT_FALSE(cycle.Stats(3).isTimeTrustable);
    for (uint64_t i = 0; i < 4; ++i) {
        cycle.AtStart(10 + 2 * i);
        cycle.AtEnd(11 + 2 * i, &workers, true, true);
        const auto stats = cycle.Stats(12 + 2 * i);
        GC_EXPECT_EQ(stats.isWarm, i >= 2);
        GC_EXPECT_TRUE(stats.isTimeTrustable);
    }
    GC_EXPECT_EQ(cycle.Stats(20).warmupCycles, 3u);
}

GC_COMPONENT_OTHER_VM_TEST(GcDirector, LargePageWarmupAllowanceIsBounded)
{
    SoftMaxHeapSize.store(64 * MB, std::memory_order_release);
    GC_EXPECT_EQ(ZSoftMaxPolicy::warmup_allowance(64 * MB, 256 * MB, 0), size_t{0});
    GC_EXPECT_EQ(ZSoftMaxPolicy::warmup_allowance(64 * MB, 256 * MB, 38 * MB), size_t{38} * MB);
    GC_EXPECT_EQ(ZSoftMaxPolicy::warmup_allowance(64 * MB, 192 * MB, 48 * MB), size_t{32} * MB);
    GC_EXPECT_EQ(ZSoftMaxPolicy::warmup_allowance(64 * MB, 128 * MB, 48 * MB), size_t{0});
    GC_EXPECT_EQ(ZSoftMaxPolicy::warmup_allowance(480 * MB, 2 * GB, 192 * MB), size_t{64} * MB);
    SoftMaxHeapSize.store(0, std::memory_order_release);
    GC_EXPECT_EQ(ZSoftMaxPolicy::warmup_allowance(64 * MB, 256 * MB, 38 * MB), size_t{0});
}

#if defined(MRT_PRODUCT_TESTABLE_INTERNALS)
GC_RUNTIME_OTHER_VM_TEST(GcDirector, LargePageBurstDefersFirstWarmup)
{
    RuntimeParam params{};
    params.heapParam.heapSize = 256 * 1024;
    params.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&params), E_OK);
    auto& heap = Heap::GetHeap();
    auto& mutators = MutatorManager::Instance();
    mutators.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    std::vector<U64> roots;
    {
        ScopedObjectAccess access;
        roots = AllocateRootedCapacity(48 * MB, true);
    }
    const auto tick = ZWave1DirectorTestAccess::TestTickCount();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (ZWave1DirectorTestAccess::TestTickCount() < tick + 4 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    GC_EXPECT_TRUE(ZWave1DirectorTestAccess::TestTickCount() >= tick + 4);
    GC_EXPECT_EQ(heap.old().CycleStats().Stats(TimeUtil::NanoSeconds()).warmupCycles, 0u);
    GC_EXPECT_EQ(heap.page_allocator().large_page_bytes(), size_t{48} * MB);
    for (const U64 root : roots) {
        heap.cross_vm().export_roots().RemoveExportRoot(root);
    }
    heap.RequestGC(GC_REASON_USER);
    GC_EXPECT_EQ(heap.page_allocator().large_page_bytes(), size_t{0});
    mutators.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}
#endif

// Real allocation -> director thread -> driver -> cycle statistics. No direct
// rule calls or synthesized statistics are supplied to the director.
GC_RUNTIME_OTHER_VM_TEST(GcDirector, ProductWarmupStopsAfterThreeCycles)
{
    RuntimeParam params{};
    params.heapParam.heapSize = 64 * 1024;
    params.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&params), E_OK);
    auto& heap = Heap::GetHeap();
    auto& manager = MutatorManager::Instance();
    manager.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    const size_t size = heap.GetMaxCapacity() / 2;
    {
        ScopedObjectAccess access;
        AllocateRootedCapacity(size, true);
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (heap.old().CycleStats().Stats(TimeUtil::NanoSeconds()).warmupCycles < 3 &&
           std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    const auto stats = heap.old().CycleStats().Stats(TimeUtil::NanoSeconds());
    const auto before = heap.old().seqnum();
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    const auto after = heap.old().seqnum();
    std::fprintf(stderr, "DIRECTOR_WARMUP_TARGET cycles=%u warm=%d trustable=%d before=%llu after=%llu\n",
        stats.warmupCycles, stats.isWarm, stats.isTimeTrustable,
        static_cast<unsigned long long>(before), static_cast<unsigned long long>(after));
    manager.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    const bool detached = ThreadLocal::GetMutator() == nullptr;
    std::fprintf(stderr, "DIRECTOR_NATIVE_DETACH_TARGET detached=%d\n", detached);
    GC_EXPECT_TRUE(detached);
    GC_EXPECT_EQ(stats.warmupCycles, 3u);
    GC_EXPECT_EQ(after, before);
    GC_EXPECT_TRUE(stats.isWarm);
    GC_EXPECT_TRUE(stats.isTimeTrustable);
}

// Outstanding-queue state is covered through real drivers by
// AllocationStall.ProductLateWaiterRequiresNextCollection.

GC_TEST(GcDirector, CollectionCountsFollowYoungMarkStarts)
{
    // zGeneration.cpp:600,637: the total lives on the heap; a major start
    // snapshots it on ZGenerationOld (zGeneration.cpp:1248,1526).
    const uint32_t prior = ZCollectedHeap::heap()->total_collections();
    ZCollectedHeap::heap()->increment_total_collections();
    GC_EXPECT_EQ(ZCollectedHeap::heap()->total_collections(), prior + 1);
    ZStatCycle young;
    ZStatCycle old;
    young.Initialize(0);
    old.Initialize(0);

    ZStatWorkers youngWorkers;
    ZStatWorkers oldWorkers;
    young.AtStart(1);
    young.AtEnd(2, &youngWorkers, true, true);
    old.AtStart(2);
    old.AtEnd(3, &oldWorkers, true, true);
    // Cycle/worker accounting does not move the collection count.
    GC_EXPECT_EQ(ZCollectedHeap::heap()->total_collections(), prior + 1);

    ZCollectedHeap::heap()->increment_total_collections();
    GC_EXPECT_EQ(ZCollectedHeap::heap()->total_collections(), prior + 2);
    ZCollectedHeap::heap()->increment_total_collections();
    GC_EXPECT_EQ(ZCollectedHeap::heap()->total_collections(), prior + 3);
    ZCollectedHeap::heap()->increment_total_collections();
    GC_EXPECT_EQ(ZCollectedHeap::heap()->total_collections(), prior + 4);
}

GC_TEST(GenerationState, IndependentPhaseSequenceAndWorkers)
{
    class Probe : public ZGeneration {
    public:
        using ZGeneration::ZGeneration;
        bool should_record_stats() override { return false; }
    };
    Probe young(ZGenerationId::young);
    Probe old(ZGenerationId::old);
    MapleRuntime::GcUnit::InitializeGenerationWorkers(young, 2);
    MapleRuntime::GcUnit::InitializeGenerationWorkers(old, 2);
    young.set_phase(ZGenerationPhase::Mark);
    young.Workers()->set_active_workers(1);
    const auto before = young.seqnum();

    old.set_phase(ZGenerationPhase::Relocate);
    old.Workers()->set_active_workers(2);

    const auto after = young.seqnum();
    GC_EXPECT_EQ(after, before);
    GC_EXPECT_TRUE(young.is_phase_mark());
    GC_EXPECT_EQ(young.Workers()->active_workers(), 1u);
    GC_EXPECT_EQ(old.Workers()->active_workers(), 2u);
    GC_EXPECT_TRUE(young.StatHeap() != old.StatHeap());
    GC_EXPECT_TRUE(&young.CycleStats() != &old.CycleStats());

}

GC_TEST(GenerationState, FullPrecleanPromotesAllAndRootsComputeThreshold)
{
    class Probe : public ZGenerationYoung {
    public:
        Probe() : ZGenerationYoung(&Heap::page_table(), &Heap::GetHeap().old().forwarding_table(),
                                  &Heap::GetHeap().page_allocator()) {}
        bool should_record_stats() override { return false; }
    };
    GenerationFixtureState::Scope generationState;
    Probe young;
    TenuringInputs inputs;
    inputs.softMaxCapacity = 64 * 1024 * 1024;
    inputs.youngAllocated = 4096;
    inputs.youngGarbage = 1024;
    inputs.liveByAge[1] = 1024;
    {
        YoungTypeSetter type(young, ZYoungType::major_full_preclean);
        inputs.promoteAll = true;
        young.SelectTenuringThreshold(inputs);
        GC_EXPECT_EQ(young.tenuring_threshold(), 0u);
        GC_EXPECT_FALSE(young.IsMajorRoots());
    }
    GC_EXPECT_TRUE(young.YoungType() == ZYoungType::none);
    {
        YoungTypeSetter type(young, ZYoungType::major_full_roots);
        inputs.promoteAll = false;
        young.SelectTenuringThreshold(inputs);
        GC_EXPECT_TRUE(young.tenuring_threshold() > 0u);
        GC_EXPECT_TRUE(young.IsMajorRoots());
    }
    GC_EXPECT_TRUE(young.YoungType() == ZYoungType::none);
}


// #906: InitCJRuntime produces the effective flag values in the product SO.
// Explicitness is independent from the value: zero and -1 are real inputs.
#include "Heap/z/zHeuristics.hpp"
#include "CjScheduler.h"
#include <sys/wait.h>
#include <unistd.h>
#include "Heap/z/zPage.hpp"
namespace {
extern "C" ObjRef MCC_NewObject(const TypeInfo* klass, MSize size);
struct TenuringCollectionResult {
    uint32_t threshold = 0;
    PageAge survivorAge = PageAge::eden;
    bool full = false;
};
void* CollectWithTenuringFlags(void* context)
{
    Mutator::GetMutator()->SetManagedContext(false);
    alignas(TypeInfo) static unsigned char storage[sizeof(TypeInfo)]{};
    auto* type = reinterpret_cast<TypeInfo*>(storage);
    type->SetType(TypeKind::TYPE_KIND_CLASS);
    type->SetInstanceSize(4096 - TYPEINFO_PTR_SIZE);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(reinterpret_cast<uintptr_t>(storage), sizeof(storage));
    const U64 root = Heap::GetHeap().cross_vm().export_roots().RegisterExportRoot(MCC_NewObject(type, 4096));
    Heap::GetHeap().RequestGC(GC_REASON_YOUNG);
    auto& result = *static_cast<TenuringCollectionResult*>(context);
    if (result.full) { Heap::GetHeap().RequestGC(GC_REASON_USER); }
    result.threshold = Heap::GetHeap().young().tenuring_threshold();
    auto* survivor = Heap::GetHeap().cross_vm().export_roots().GetExportRoot(root);
    result.survivorAge = Heap::page(to_zaddress_unsafe(reinterpret_cast<uintptr_t>(survivor)))->age();
    Heap::GetHeap().cross_vm().export_roots().RemoveExportRoot(root);
    Mutator::GetMutator()->SetManagedContext(true);
    return nullptr;
}

void CheckTenuringResult(const TenuringCollectionResult& result, uint32_t selected)
{
    std::fprintf(stderr, "TENURING_CONSUMER_TARGET actual=%u expected=%u\n", result.threshold, selected);
    const bool thresholdMatches = result.threshold == selected;
    const PageAge expectedAge = result.full || selected == 0 ? PageAge::old : PageAge::survivor1;
    std::fprintf(stderr, "TENURING_PROMOTION_TARGET actual=%u expected=%u\n",
                 untype(result.survivorAge), untype(expectedAge));
    const bool promotionMatches = result.survivorAge == expectedAge;
    // Evaluate both product results before the single invariant assertion so
    // a threshold failure cannot hide the actual promotion observation.
    std::fprintf(stderr, "TENURING_RESULT_ASSERT threshold_match=%d promotion_match=%d\n",
                 thresholdMatches, promotionMatches);
    GC_EXPECT_TRUE(thresholdMatches && promotionMatches);
}
uint32_t environmentSelected;
int32_t RunEnvironmentTenuringMain()
{
    try {
        TenuringCollectionResult result;
        CollectWithTenuringFlags(&result);
        CheckTenuringResult(result, environmentSelected);
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "TENURING_ENV_ASSERT_FAILED %s\n", error.what());
        return 1;
    }
}

void CheckTenuringFlags(size_t heapKB, uint32_t workers, bool maxSet, uint32_t maximum,
                        bool overrideSet, int32_t overrideValue, bool environment = false, bool full = false)
{
    // The managed executable entry exits with its main result. Isolate that
    // normal product lifecycle in a child and assert its actual exit status.
    if (environment) {
        const pid_t child = fork();
        GC_EXPECT_TRUE(child >= 0);
        if (child != 0) {
            int status = 0;
            GC_EXPECT_EQ(waitpid(child, &status, 0), child);
            std::fprintf(stderr, "TENURING_MANAGED_EXIT status=%d\n", status);
            GC_EXPECT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0);
            return;
        }
    }
    RuntimeParam params{};
    params.heapParam.heapSize = heapKB;
    params.coParam.processorNum = 1;
    params.gcParam.concGCThreads = workers;
    params.gcParam.concGCThreadsSet = true;
    params.gcParam.maxTenuringThresholdSet = maxSet;
    params.gcParam.maxTenuringThreshold = maximum;
    params.gcParam.zTenuringThresholdSet = overrideSet;
    params.gcParam.zTenuringThreshold = overrideValue;
    if (environment) {
        setenv("cjHeapSize", (std::to_string(heapKB) + "KB").c_str(), 1);
        setenv("cjProcessorNum", "1", 1);
        setenv("cjConcGCThreads", std::to_string(workers).c_str(), 1);
        if (maxSet) {
            setenv("cjMaxTenuringThreshold", std::to_string(maximum).c_str(), 1);
        } else {
            unsetenv("cjMaxTenuringThreshold");
        }
        if (overrideSet) {
            setenv("cjZTenuringThreshold", std::to_string(overrideValue).c_str(), 1);
        } else {
            unsetenv("cjZTenuringThreshold");
        }
        MRT_CjRuntimeInit();
    } else {
        GC_EXPECT_EQ(InitCJRuntime(&params), E_OK);
    }
    const size_t overhead = ZHeuristics::relocation_headroom(ZHeuristics::max_heap_size(), true);
    const size_t budget = ZHeuristics::significant_young_overhead();
    const uint32_t actual = MaxTenuringThreshold;
    const bool fixed = maxSet || (overrideSet && overrideValue != -1);
    const uint32_t expected = maxSet ? maximum : static_cast<uint32_t>(overrideValue);
    const bool thresholdMatches = fixed ? actual == expected :
        actual <= 15 && (actual == 15 || overhead * actual >= budget) &&
        (actual == 0 || overhead * (actual - 1) < budget);
    std::fprintf(stderr, "TENURING_INIT_TARGET actual=%u fixed=%d expected=%u overhead=%zu budget=%zu match=%d\n",
                 actual, fixed, expected, overhead, budget, thresholdMatches);
    GC_EXPECT_TRUE(thresholdMatches);
    GC_EXPECT_EQ(ZTenuringThreshold, overrideSet ? overrideValue : -1);
    const uint32_t selected = overrideSet && overrideValue != -1 ?
        static_cast<uint32_t>(overrideValue) : std::min(1u, actual);
    if (environment) {
        environmentSelected = selected;
        MRT_CjRuntimeStart(reinterpret_cast<void*>(&RunEnvironmentTenuringMain));
        _exit(2); // The product main must terminate with its own result.
    }
    {
        TenuringCollectionResult result;
        result.full = full;
        CJThreadHandle task = RunCJTask(CollectWithTenuringFlags, &result);
        GC_EXPECT_TRUE(task != nullptr);
        void* taskResult = nullptr;
        GC_EXPECT_EQ(GetTaskRet(task, &taskResult), E_OK);
        ReleaseHandle(task);
        CheckTenuringResult(result, selected);
    }
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

void CheckConflictingTenuringFlags(bool environment)
{
    int output[2];
    GC_EXPECT_EQ(pipe(output), 0);
    const pid_t child = fork();
    GC_EXPECT_TRUE(child >= 0);
    if (child == 0) {
        close(output[0]);
        if (dup2(output[1], STDERR_FILENO) < 0) { _exit(126); }
        close(output[1]);
        signal(SIGABRT, SIG_DFL);
        RuntimeParam params{};
        params.heapParam.heapSize = 64 * 1024;
        params.coParam.processorNum = 1;
        params.gcParam.concGCThreads = 2;
        params.gcParam.concGCThreadsSet = true;
        params.gcParam.maxTenuringThresholdSet = true;
        params.gcParam.maxTenuringThreshold = 4;
        params.gcParam.zTenuringThresholdSet = true;
        params.gcParam.zTenuringThreshold = 9;
        if (environment) {
            setenv("cjHeapSize", "64MB", 1);
            setenv("cjProcessorNum", "1", 1);
            setenv("cjConcGCThreads", "2", 1);
            setenv("cjMaxTenuringThreshold", "4", 1);
            setenv("cjZTenuringThreshold", "9", 1);
            MRT_CjRuntimeInit();
        } else {
            if (InitCJRuntime(&params) != E_OK) { _exit(125); }
        }
        std::fprintf(stderr, "TENURING_CONFLICT_ACCEPTED maximum=%u override=%d\n",
                     MaxTenuringThreshold, ZTenuringThreshold);
        _exit(0);
    }
    close(output[1]);
    std::string transcript;
    char buffer[512];
    ssize_t count;
    while ((count = read(output[0], buffer, sizeof(buffer))) > 0) { transcript.append(buffer, count); }
    close(output[0]);
    std::fwrite(transcript.data(), 1, transcript.size(), stderr);
    int status = 0;
    GC_EXPECT_EQ(waitpid(child, &status, 0), child);
    // ZGC zArguments.cpp:188-191 rejects this combination at initialization.
    const bool rejected = WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT &&
        transcript.find("ZTenuringThreshold must be within bounds of MaxTenuringThreshold") != std::string::npos;
    std::fprintf(stderr, "TENURING_CONFLICT_TARGET environment=%d status=%d rejected=%d\n",
                 environment, status, rejected);
    GC_EXPECT_TRUE(rejected);
}

}
GC_RUNTIME_OTHER_VM_TEST(TenuringFlags, DefaultSmallHeap) { CheckTenuringFlags(64 * 1024, 2, false, 0, false, 0); }
GC_RUNTIME_OTHER_VM_TEST(TenuringFlags, DefaultLargeHeap) { CheckTenuringFlags(512 * 1024, 2, false, 0, false, 0); }
GC_RUNTIME_OTHER_VM_TEST(TenuringFlags, DefaultCeiling) { CheckTenuringFlags(2048 * 1024, 2, false, 0, false, 0); }
GC_RUNTIME_OTHER_VM_TEST(TenuringFlags, DefaultManyWorkers) { CheckTenuringFlags(64 * 1024, 8, false, 0, false, 0); }
GC_RUNTIME_OTHER_VM_TEST(TenuringFlags, ExplicitAutomatic) { CheckTenuringFlags(64 * 1024, 2, false, 0, true, -1); }
GC_RUNTIME_OTHER_VM_TEST(TenuringFlags, ExplicitMaximum) { CheckTenuringFlags(64 * 1024, 2, true, 12, false, 0); }
GC_RUNTIME_OTHER_VM_TEST(TenuringFlags, MaximumZero) { CheckTenuringFlags(64 * 1024, 2, true, 0, false, 0); }
GC_RUNTIME_OTHER_VM_TEST(TenuringFlags, OverrideZero) { CheckTenuringFlags(64 * 1024, 2, false, 0, true, 0); }
GC_RUNTIME_OTHER_VM_TEST(TenuringFlags, OverridePositive) { CheckTenuringFlags(64 * 1024, 2, false, 0, true, 9); }
GC_RUNTIME_OTHER_VM_TEST(TenuringFlags, MaximumAndOverride) { CheckConflictingTenuringFlags(false); }

GC_RUNTIME_OTHER_VM_TEST(TenuringFlags, EnvironmentOverride) { CheckTenuringFlags(64 * 1024, 2, false, 0, true, 9, true); }
GC_RUNTIME_OTHER_VM_TEST(TenuringFlags, EnvironmentMaximum) { CheckConflictingTenuringFlags(true); }
GC_RUNTIME_OTHER_VM_TEST(TenuringFlags, EnvironmentAutomatic) { CheckTenuringFlags(64 * 1024, 2, false, 0, true, -1, true); }
GC_RUNTIME_OTHER_VM_TEST(TenuringFlags, EnvironmentZero) { CheckTenuringFlags(64 * 1024, 2, true, 0, true, 0, true); }

GC_RUNTIME_OTHER_VM_TEST(TenuringFlags, MaximumOne) { CheckTenuringFlags(64 * 1024, 2, true, 1, false, 0); }

GC_RUNTIME_OTHER_VM_TEST(TenuringFlags, PrecleanOverridesFlag) { CheckTenuringFlags(64 * 1024, 2, false, 0, true, 9, false, true); }
GC_RUNTIME_OTHER_VM_TEST(TenuringFlags, MaximumBoundary) { CheckTenuringFlags(64 * 1024, 2, true, 16, false, 0); }
GC_RUNTIME_OTHER_VM_TEST(TenuringFlags, OverrideBoundary) { CheckTenuringFlags(64 * 1024, 2, false, 0, true, 15); }

GC_RUNTIME_OTHER_VM_TEST(TenuringFlags, DefaultBoundaryFourteen) { CheckTenuringFlags(112 * 1024, 1, false, 0, false, 0); }

GC_RUNTIME_OTHER_VM_TEST(TenuringGeometry, ConfiguredMaximumSurvivesInitialization)
{
    RuntimeParam params{};
    params.heapParam.heapSize = 512 * 1024;
    params.coParam.processorNum = 1;
    params.gcParam.concGCThreads = 2;
    params.gcParam.concGCThreadsSet = true;
    GC_EXPECT_EQ(InitCJRuntime(&params), E_OK);
    const size_t configured = params.heapParam.heapSize * 1024;
    const size_t effective = ZHeuristics::max_heap_size();
    const size_t medium = ZPageSizeMediumMax;
    const size_t budget = ZHeuristics::significant_young_overhead();
    std::fprintf(stderr, "TENURING_GEOMETRY_TARGET configured=%zu effective=%zu medium=%zu budget=%zu\n",
                 configured, effective, medium, budget);
    // The input identity and power-of-two tier are checked independently of
    // the headroom outputs used by the threshold tests above.
    GC_EXPECT_TRUE(effective == configured && medium == 16 * 1024 * 1024 && budget == configured / 4);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_RUNTIME_OTHER_VM_TEST(TenuringFlags, OverrideEqualsMaximum) { CheckTenuringFlags(64 * 1024, 2, true, 4, true, 4); }
GC_RUNTIME_OTHER_VM_TEST(TenuringFlags, OverrideBelowMaximum) { CheckTenuringFlags(64 * 1024, 2, true, 4, true, 3); }
GC_RUNTIME_OTHER_VM_TEST(TenuringFlags, EnvironmentOverrideEqualsMaximum) { CheckTenuringFlags(64 * 1024, 2, true, 4, true, 4, true); }
GC_RUNTIME_OTHER_VM_TEST(TenuringFlags, EnvironmentOverrideBelowMaximum) { CheckTenuringFlags(64 * 1024, 2, true, 4, true, 3, true); }
GC_RUNTIME_OTHER_VM_TEST(TenuringFlags, MaximumWithAutomatic) { CheckTenuringFlags(64 * 1024, 2, true, 4, true, -1); }
GC_RUNTIME_OTHER_VM_TEST(TenuringFlags, EnvironmentMaximumWithAutomatic) { CheckTenuringFlags(64 * 1024, 2, true, 4, true, -1, true); }

// The debugger matrix observes real sampling and dispatch from this fixture.
// Its inputs are allocations and RuntimeParam, never precomputed rule results.
GC_RUNTIME_OTHER_VM_TEST(GcDirector, ProductCauseScenario)
{
    const char* scenario = std::getenv("GC_UNIT_CAUSE_SCENARIO");
    if (scenario == nullptr) scenario = "warmup";
    const bool highUsage = std::strcmp(scenario, "high_usage") == 0;
    const bool majorAllocationRate = std::strcmp(scenario, "major_allocation_rate") == 0;
    const bool allocationRate = majorAllocationRate || std::strncmp(scenario, "allocation_rate", 15) == 0;
    const bool proactive = std::strncmp(scenario, "proactive", 9) == 0;
    const bool timer = std::strstr(scenario, "timer") != nullptr;
    RuntimeParam params{};
    params.heapParam.heapSize = 64 * 1024;
    params.coParam.processorNum = 1;
    params.gcParam.backupGCInterval = timer ? 1 : 240;
    params.gcParam.concGCThreads = 2;
    params.gcParam.concGCThreadsSet = true;
    params.gcParam.youngGCThreads = 2;
    params.gcParam.youngGCThreadsSet = true;
    params.gcParam.oldGCThreads = 2;
    params.gcParam.oldGCThreadsSet = true;
    params.gcParam.staticGCThreads = std::strcmp(scenario, "allocation_rate_static") == 0;
    GC_EXPECT_EQ(InitCJRuntime(&params), E_OK);
    auto& heap = Heap::GetHeap();
    auto& manager = MutatorManager::Instance();
    manager.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    const size_t firstSize = heap.GetMaxCapacity() * (highUsage ? 15 : 8) / 16;
    {
        ScopedObjectAccess access;
        AllocateRootedCapacity(firstSize, true);
    }
    std::fprintf(stderr, "CAUSE_FIRST_ALLOCATION_READY scenario=%s\n", scenario);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    while (heap.old().CycleStats().Stats(TimeUtil::NanoSeconds()).warmupCycles < 3 &&
           std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    if (majorAllocationRate) heap.RequestGC(GC_REASON_YOUNG);
    if (allocationRate || proactive) {
        const size_t nextSize = heap.GetMaxCapacity() * (allocationRate ? 7 : 2) / 16;
        {
            ScopedObjectAccess access;
            AllocateRootedCapacity(nextSize, true);
        }
        std::fprintf(stderr, "CAUSE_SECOND_ALLOCATION_READY scenario=%s\n", scenario);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    const auto completed = heap.old().CycleStats().Stats(TimeUtil::NanoSeconds());
    manager.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    GC_EXPECT_EQ(completed.warmupCycles, 3u);
}

namespace {
void CheckDriverCauseResult(GCReason cause, bool minor, bool clearSoft, bool preclean)
{
    auto* collected = ZCollectedHeap::heap();
    auto& heap = Heap::GetHeap();
    const auto youngBefore = heap.young().seqnum();
    const auto oldBefore = heap.old().seqnum();
    ZDriverPort& port = minor ? collected->driver_minor()->port() : collected->driver_major()->port();
    {
        ScopedEnterSaferegion safe(false);
        // ZGC zDriver.cpp:183,399-400 consumes the request without truncation.
        const ZDriverRequest request(cause, ZYoungGCThreads, minor ? 0 : ZOldGCThreads);
        if (minor) collected->driver_minor()->collect(request);
        else collected->driver_major()->collect(request);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (port.is_busy() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    // Completion and policy assertions are independent: the target policy is
    // always printed, even if the request did not complete as expected.
    const bool done = !port.is_busy();
    const auto youngAfter = heap.young().seqnum();
    const auto oldAfter = heap.old().seqnum();
    const bool actualClear = heap.GetFinalizerProcessor().GetReferenceProcessor().uses_clear_all_soft_reference_policy();
    const auto expectedYoung = minor ? 1u : (preclean ? 2u : 1u);
    std::fprintf(stderr, "DRIVER_CAUSE_TARGET cause=%u minor=%d done=%d young=%llu old=%llu clear=%d expected_clear=%d expected_young=%u\n",
        cause, minor, done, static_cast<unsigned long long>(youngAfter - youngBefore),
        static_cast<unsigned long long>(oldAfter - oldBefore), actualClear, clearSoft, expectedYoung);
    GC_EXPECT_EQ(youngAfter - youngBefore, expectedYoung);
    GC_EXPECT_EQ(oldAfter - oldBefore, minor ? 0u : 1u);
    if (!minor) GC_EXPECT_EQ(actualClear, clearSoft);
    GC_EXPECT_TRUE(done);
}

void CheckDriverCause(GCReason cause, bool minor, bool clearSoft, bool preclean)
{
    RuntimeParam params{};
    params.heapParam.heapSize = 64 * 1024;
    params.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&params), E_OK);
    CheckDriverCauseResult(cause, minor, clearSoft, preclean);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

struct PrecleanTask {
    GCReason cause;
    bool clearSoft;
    bool preclean;
    int result = 1;
};

void* CollectForPrecleanInvariant(void* argument)
{
    Mutator::GetMutator()->SetManagedContext(false);
    auto& task = *static_cast<PrecleanTask*>(argument);
    try {
        CheckDriverCauseResult(task.cause, false, task.clearSoft, task.preclean);
        task.result = 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "PRECLEAN_TASK_ASSERT_FAILED %s\n", error.what());
    }
    return nullptr;
}

void CheckPrecleanWithoutShutdown(GCReason cause, bool clearSoft, bool preclean)
{
    // This fixture tests collection, not shutdown. The child completes a real
    // runtime task, then _exit skips shutdown (Debug native detach: #935).
    // Existing DriverCause fixtures still exercise FiniCJRuntime separately.
    const pid_t child = fork();
    GC_EXPECT_TRUE(child >= 0);
    if (child == 0) {
        int result = 1;
        try {
            RuntimeParam params{};
            params.heapParam.heapSize = 64 * 1024;
            params.coParam.processorNum = 1;
            GC_EXPECT_EQ(InitCJRuntime(&params), E_OK);
            PrecleanTask input{cause, clearSoft, preclean};
            CJThreadHandle task = RunCJTask(CollectForPrecleanInvariant, &input);
            GC_EXPECT_TRUE(task != nullptr);
            void* taskResult = nullptr;
            GC_EXPECT_EQ(GetTaskRet(task, &taskResult), E_OK);
            ReleaseHandle(task);
            result = input.result;
            std::fprintf(stderr, "PRECLEAN_TASK_COMPLETED cause=%u result=%d shutdown=excluded\n", cause, result);
        } catch (const std::exception& error) {
            std::fprintf(stderr, "PRECLEAN_TASK_SETUP_FAILED %s\n", error.what());
        }
        std::fflush(nullptr);
        _exit(result);
    }
    int status = 0;
    GC_EXPECT_EQ(waitpid(child, &status, 0), child);
    std::fprintf(stderr, "PRECLEAN_CHILD_EXIT cause=%u status=%d\n", cause, status);
    GC_EXPECT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}
}

GC_RUNTIME_TEST(PrecleanWithoutShutdown, WhiteBox) { CheckPrecleanWithoutShutdown(GC_REASON_FORCE, true, true); }
GC_RUNTIME_TEST(PrecleanWithoutShutdown, Timer) { CheckPrecleanWithoutShutdown(GC_REASON_TIMER, false, false); }
GC_RUNTIME_TEST(PrecleanWithoutShutdown, AllocationStall) { CheckPrecleanWithoutShutdown(GC_REASON_ALLOCATION_STALL, true, true); }
GC_RUNTIME_TEST(PrecleanWithoutShutdown, User) { CheckPrecleanWithoutShutdown(GC_REASON_USER, false, true); }

extern "C" const void* CJ_MRT_RuntimeNewSubScheduler();

GC_RUNTIME_TEST(RuntimeStartup, SubSchedulerIsolation)
{
    const pid_t child = fork();
    GC_EXPECT_TRUE(child >= 0);
    if (child == 0) {
        try {
            RuntimeParam params{};
            params.heapParam.heapSize = 64 * 1024;
            params.coParam.processorNum = 1;
            GC_EXPECT_EQ(InitCJRuntime(&params), E_OK);
            const void* scheduler = CJ_MRT_RuntimeNewSubScheduler();
            GC_EXPECT_TRUE(scheduler != nullptr);
            CJThreadHandle task = RunCJTaskToSchedule(
                [](void* argument) -> void* { return argument; }, nullptr, const_cast<void*>(scheduler));
            GC_EXPECT_TRUE(task != nullptr);
            void* result = nullptr;
            GC_EXPECT_EQ(GetTaskRet(task, &result), E_OK);
            ReleaseHandle(task);
            std::fprintf(stderr, "STARTUP_SUBSCHEDULER_TASK_COMPLETED scheduler=%p\n", scheduler);
            std::fflush(nullptr);
            _exit(0);
        } catch (const std::exception& error) {
            std::fprintf(stderr, "STARTUP_SUBSCHEDULER_FAILED %s\n", error.what());
            std::fflush(nullptr);
            _exit(1);
        }
    }
    int status = 0;
    GC_EXPECT_EQ(waitpid(child, &status, 0), child);
    GC_EXPECT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

GC_RUNTIME_OTHER_VM_TEST(DriverCause, MinorTimer) { CheckDriverCause(GC_REASON_TIMER, true, false, false); }
GC_RUNTIME_OTHER_VM_TEST(DriverCause, MinorAllocationRate) { CheckDriverCause(GC_REASON_ALLOCATION_RATE, true, false, false); }
GC_RUNTIME_OTHER_VM_TEST(DriverCause, MinorHighUsage) { CheckDriverCause(GC_REASON_HIGH_USAGE, true, false, false); }
GC_RUNTIME_OTHER_VM_TEST(DriverCause, MinorAllocationStall) { CheckDriverCause(GC_REASON_ALLOCATION_STALL, true, false, false); }
GC_RUNTIME_OTHER_VM_TEST(DriverCause, MinorWhiteBox) { CheckDriverCause(GC_REASON_YOUNG, true, false, false); }
GC_RUNTIME_OTHER_VM_TEST(DriverCause, MajorTimer) { CheckDriverCause(GC_REASON_TIMER, false, false, false); }
GC_RUNTIME_OTHER_VM_TEST(DriverCause, MajorAllocationRate) { CheckDriverCause(GC_REASON_ALLOCATION_RATE, false, false, false); }
GC_RUNTIME_OTHER_VM_TEST(DriverCause, MajorProactive) { CheckDriverCause(GC_REASON_PROACTIVE, false, false, false); }
GC_RUNTIME_OTHER_VM_TEST(DriverCause, MajorWarmup) { CheckDriverCause(GC_REASON_WARMUP, false, false, false); }
GC_RUNTIME_OTHER_VM_TEST(DriverCause, MajorAllocationStall) { CheckDriverCause(GC_REASON_ALLOCATION_STALL, false, true, true); }
GC_RUNTIME_OTHER_VM_TEST(DriverCause, MajorWhiteBox) { CheckDriverCause(GC_REASON_FORCE, false, true, true); }
GC_RUNTIME_OTHER_VM_TEST(DriverCause, MajorUser) { CheckDriverCause(GC_REASON_USER, false, false, true); }
GC_RUNTIME_OTHER_VM_TEST(DriverCause, MajorDiagnosticCommand) { CheckDriverCause(GC_REASON_DCMD_GC_RUN, false, false, true); }


#if defined(__OHOS__) && (__OHOS__ == 1)
// ProfilerAgent is an OHOS-only product entry (CangjieRuntimeApi.cpp).
GC_RUNTIME_OTHER_VM_TEST(DriverCause, ProfilerDiagnosticCommand)
{
    RuntimeParam params{};
    params.heapParam.heapSize = 64 * 1024;
    params.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&params), E_OK);
    auto& heap = Heap::GetHeap();
    const auto before = heap.old().seqnum();
    bool response = false;
    ProfilerAgentImpl(R"({"id":1,"method":"HeapProfiler.collectGarbage"})",
        [&](const std::string&) { response = true; });
    const auto result = heap.old().seqnum();
    std::fprintf(stderr, "PROFILER_CAUSE_TARGET cause=%u expected=%u completed=%llu response=%d\n",
        ZDriver::major()->gc_cause(), GC_REASON_INVALID,
        static_cast<unsigned long long>(result - before), response);
    GC_EXPECT_EQ(ZDriver::major()->gc_cause(), GC_REASON_INVALID);
    GC_EXPECT_EQ(result - before, 1u);
    GC_EXPECT_TRUE(response);
}
#endif

namespace {
void CheckExternalRequestWorkers(GCReason cause)
{
    RuntimeParam params{};
    params.heapParam.heapSize = 64 * 1024;
    params.coParam.processorNum = 1;
    params.gcParam.concGCThreads = 4;
    params.gcParam.concGCThreadsSet = true;
    params.gcParam.youngGCThreads = 2;
    params.gcParam.youngGCThreadsSet = true;
    params.gcParam.oldGCThreads = 3;
    params.gcParam.oldGCThreadsSet = true;
    params.gcParam.staticGCThreads = true;
    GC_EXPECT_EQ(InitCJRuntime(&params), E_OK);
    auto& heap = Heap::GetHeap();
    const auto youngBefore = heap.young().seqnum();
    const auto oldBefore = heap.old().seqnum();
    heap.RequestGC(cause);
    const auto young = heap.young().seqnum();
    const auto old = heap.old().seqnum();
    const auto youngWorkers = heap.young().Workers()->active_workers();
    const auto oldWorkers = heap.old().Workers()->active_workers();
    std::fprintf(stderr,
        "REQUEST_WORKERS_TARGET cause=%u young_workers=%u old_workers=%u young_cycles=%llu old_cycles=%llu\n",
        cause, youngWorkers, oldWorkers,
        static_cast<unsigned long long>(young - youngBefore),
        static_cast<unsigned long long>(old - oldBefore));
    // The result of the product request, not a separately executed driver.
    GC_EXPECT_EQ(youngWorkers, 2u);
    if (cause != GC_REASON_YOUNG) GC_EXPECT_EQ(oldWorkers, 3u);
    GC_EXPECT_EQ(young - youngBefore, cause == GC_REASON_YOUNG ? 1u : 2u);
    GC_EXPECT_EQ(old - oldBefore, cause == GC_REASON_YOUNG ? 0u : 1u);
}
}

GC_RUNTIME_OTHER_VM_TEST(RequestWorkers, ExternalYoung) { CheckExternalRequestWorkers(GC_REASON_YOUNG); }
GC_RUNTIME_OTHER_VM_TEST(RequestWorkers, ExternalUser) { CheckExternalRequestWorkers(GC_REASON_USER); }
GC_RUNTIME_OTHER_VM_TEST(RequestWorkers, ExternalForce) { CheckExternalRequestWorkers(GC_REASON_FORCE); }
GC_RUNTIME_OTHER_VM_TEST(RequestWorkers, ExternalDiagnostic) { CheckExternalRequestWorkers(GC_REASON_DCMD_GC_RUN); }

// ZGC zHeuristics.cpp:114-116 and zArguments.cpp:160-174: the same flag
// supplies the young budget and the initialization-time tenuring bound.
GC_RUNTIME_OTHER_VM_TEST(YoungCompactionLimit, BudgetUsesFlag)
{
    RuntimeParam params{};
    params.heapParam.heapSize = 64 * 1024;
    params.coParam.processorNum = 1;
    params.gcParam.concGCThreads = 2;
    params.gcParam.concGCThreadsSet = true;
    GC_EXPECT_EQ(InitCJRuntime(&params), E_OK);
    const size_t configured = params.heapParam.heapSize * 1024;
    const size_t expected = static_cast<size_t>(configured * (ZYoungCompactionLimit / 100));
    const size_t actual = ZHeuristics::significant_young_overhead();
    std::fprintf(stderr, "YOUNG_BUDGET_TARGET flag=%.1f heap=%zu expected=%zu actual=%zu\n",
                 ZYoungCompactionLimit, configured, expected, actual);
    GC_EXPECT_EQ(actual, expected);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_RUNTIME_OTHER_VM_TEST(YoungCompactionLimit, InitializationUsesFlagBudget)
{
    RuntimeParam params{};
    params.heapParam.heapSize = 64 * 1024;
    params.coParam.processorNum = 1;
    params.gcParam.concGCThreads = 2;
    params.gcParam.concGCThreadsSet = true;
    GC_EXPECT_EQ(InitCJRuntime(&params), E_OK);
    const size_t configured = params.heapParam.heapSize * 1024;
    const size_t budget = static_cast<size_t>(configured * (ZYoungCompactionLimit / 100));
    const size_t perAge = ZHeuristics::relocation_headroom(ZHeuristics::max_heap_size(), true);
    const uint32_t actual = MaxTenuringThreshold;
    const bool matches = actual <= 15 && (actual == 15 || perAge * actual >= budget) &&
                         (actual == 0 || perAge * (actual - 1) < budget);
    std::fprintf(stderr, "YOUNG_INIT_TARGET flag=%.1f budget=%zu per_age=%zu actual=%u matches=%d\n",
                 ZYoungCompactionLimit, budget, perAge, actual, matches);
    GC_EXPECT_TRUE(matches);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

// ZGC zDriver.cpp:76-89,124,325: constructor registration identifies the
// product-owned drivers before their thread starts.
GC_RUNTIME_OTHER_VM_TEST(DriverRegistration, ProductOwnedMinor)
{
    RuntimeParam params{};
    params.heapParam.heapSize = 64 * 1024;
    params.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&params), E_OK);
    auto* registered = ZDriver::minor();
    auto* owned = ZCollectedHeap::heap()->driver_minor();
    std::fprintf(stderr, "REGISTRATION_TARGET minor registered=%p owned=%p\n",
        static_cast<void*>(registered), static_cast<void*>(owned));
    GC_EXPECT_TRUE(registered == owned);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_RUNTIME_OTHER_VM_TEST(DriverRegistration, ProductOwnedMajor)
{
    RuntimeParam params{};
    params.heapParam.heapSize = 64 * 1024;
    params.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&params), E_OK);
    auto* registered = ZDriver::major();
    auto* owned = ZCollectedHeap::heap()->driver_major();
    std::fprintf(stderr, "REGISTRATION_TARGET major registered=%p owned=%p\n",
        static_cast<void*>(registered), static_cast<void*>(owned));
    GC_EXPECT_TRUE(registered == owned);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

namespace {
struct GenerationStateResult {
    uint32_t youngBefore = 0, youngAfter = 0, oldBefore = 0, oldAfter = 0;
};
void* CollectForGenerationState(void* context)
{
    auto& result = *static_cast<GenerationStateResult*>(context);
    auto& heap = Heap::GetHeap();
    auto* mutator = Mutator::GetMutator();
    alignas(TypeInfo) static unsigned char storage[sizeof(TypeInfo)]{};
    auto* type = reinterpret_cast<TypeInfo*>(storage);
    type->SetType(TypeKind::TYPE_KIND_CLASS);
    constexpr size_t size = 1024;
    type->SetInstanceSize(size - TYPEINFO_PTR_SIZE);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(reinterpret_cast<uintptr_t>(storage), sizeof(storage));
    std::vector<U64> roots;
    const size_t count = 3 * ZPageSizeSmall / size;
    for (size_t i = 0; i < count; ++i) {
        // Populate three old allocation pages using the product allocator.
        // Keep one object per page so the real selector can reclaim pages.
        const auto address = heap.object_allocator().alloc_for_relocation(size, PageAge::old);
        auto* object = reinterpret_cast<BaseObject*>(address);
        object->SetClassInfo(type);
        if (i % (ZPageSizeSmall / size) == 0) roots.push_back(heap.cross_vm().export_roots().RegisterExportRoot(object));
    }
    mutator->SetManagedContext(false);
    result.youngBefore = heap.young().seqnum();
    result.oldBefore = heap.old().seqnum();
    heap.RequestGC(GC_REASON_USER);
    heap.RequestGC(GC_REASON_USER);
    result.youngAfter = heap.young().seqnum();
    result.oldAfter = heap.old().seqnum();
    for (U64 root : roots) heap.cross_vm().export_roots().RemoveExportRoot(root);
    mutator->SetManagedContext(true);
    return nullptr;
}
}

GC_RUNTIME_OTHER_VM_TEST(GenerationState, ProductSequenceAndForwarding)
{
    RuntimeParam params{};
    params.heapParam.heapSize = 64 * 1024;
    params.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&params), E_OK);
    GenerationStateResult result;
    CJThreadHandle task = RunCJTask(CollectForGenerationState, &result);
    GC_EXPECT_TRUE(task != nullptr);
    void* taskResult = nullptr;
    GC_EXPECT_EQ(GetTaskRet(task, &taskResult), E_OK);
    ReleaseHandle(task);
    std::fprintf(stderr, "GENERATION_SEQUENCE_TARGET young=%u->%u old=%u->%u\n",
        result.youngBefore, result.youngAfter, result.oldBefore, result.oldAfter);
    GC_EXPECT_EQ(result.youngAfter, result.youngBefore + 4);
    GC_EXPECT_EQ(result.oldAfter, result.oldBefore + 2);
    GC_EXPECT_TRUE(Heap::GetHeap().young().is_phase_relocate());
    GC_EXPECT_TRUE(Heap::GetHeap().old().is_phase_relocate());
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

extern "C" bool CJ_MCC_IsGCRunning();
GC_RUNTIME_OTHER_VM_TEST(GenerationState, DriverActivityABI)
{
    RuntimeParam params{};
    params.heapParam.heapSize = 64 * 1024;
    params.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&params), E_OK);
    const bool before = CJ_MCC_IsGCRunning();
    CheckDriverCauseResult(GC_REASON_TIMER, false, false, false);
    const bool after = CJ_MCC_IsGCRunning();
    std::fprintf(stderr, "GENERATION_ACTIVITY_IDLE_TARGET before=%d after=%d\n", before, after);
    GC_EXPECT_FALSE(before);
    GC_EXPECT_FALSE(after);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}


namespace {
void CheckSoftMax(size_t heapKB, const char* configured, size_t softKB, bool softSet,
                  size_t expected, bool managed = false)
{
    if (configured != nullptr) {
        setenv("cjSoftMaxHeapSize", configured, 1);
    } else {
        unsetenv("cjSoftMaxHeapSize");
    }
    RuntimeParam params{};
    params.heapParam.heapSize = heapKB;
    params.heapParam.softHeapSize = softKB;
    params.heapParam.softHeapSizeSet = softSet;
    params.coParam.processorNum = 1;
    params.gcParam.concGCThreads = 2;
    params.gcParam.concGCThreadsSet = true;
    pid_t child = -1;
    if (managed) {
        child = fork();
        GC_EXPECT_TRUE(child >= 0);
        if (child != 0) {
            int status = 0;
            GC_EXPECT_EQ(waitpid(child, &status, 0), child);
            GC_EXPECT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0);
            return;
        }
        if (heapKB == 0) {
            unsetenv("cjHeapSize");
        } else {
            setenv("cjHeapSize", (std::to_string(heapKB) + "KB").c_str(), 1);
        }
        setenv("cjProcessorNum", "1", 1);
        setenv("cjConcGCThreads", "2", 1);
        MRT_CjRuntimeInit();
    } else {
        GC_EXPECT_EQ(InitCJRuntime(&params), E_OK);
    }
    const size_t maximum = ZHeuristics::max_heap_size();
    const size_t soft = Heap::GetHeap().soft_max_capacity();
    std::fprintf(stderr, "SOFT_MAX_TARGET configured=%s max=%zu soft=%zu expected=%zu\n",
                 configured == nullptr ? "default" : configured, maximum, soft, expected);
    const size_t expectedMaximum = heapKB != 0 ? heapKB * KB :
        CangjieRuntime::GetHeapParam().heapSize * KB;
    // expected=0 denotes the all-default ergonomics case, not explicit zero.
    const size_t expectedSoft = expected == 0 ? maximum * 90 / 100 : expected;
    const bool hardMatches = maximum == expectedMaximum;
    const bool softMatches = soft == expectedSoft;
    std::fprintf(stderr, "SOFT_MAX_ASSERT hard_match=%d soft_match=%d expected_soft=%zu\n",
                 hardMatches, softMatches, expectedSoft);
    if (managed) {
        _exit(hardMatches && softMatches ? 0 : 1);
    }
    GC_EXPECT_TRUE(hardMatches);
    GC_EXPECT_TRUE(softMatches);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}
}

GC_RUNTIME_OTHER_VM_TEST(SoftMaxHeapSize, ExplicitEnvironment)
{
    CheckSoftMax(512 * 1024, "128MB", 0, false, size_t(128) * MB);
}
GC_RUNTIME_OTHER_VM_TEST(SoftMaxHeapSize, ExplicitHardLimit)
{
    CheckSoftMax(512 * 1024, "512MB", 0, false, size_t(512) * MB);
}

GC_RUNTIME_OTHER_VM_TEST(SoftMaxHeapSize, DefaultErgonomics)
{
    GC_EXPECT_EQ(setenv("cjDynamicSoftMaxHeapSize", "0", 1), 0);
    CheckSoftMax(0, nullptr, 0, false, 0);
}
GC_RUNTIME_OTHER_VM_TEST(SoftMaxHeapSize, ExplicitMaxEqualsDefault)
{
    GC_EXPECT_EQ(setenv("cjDynamicSoftMaxHeapSize", "0", 1), 0);
    CheckSoftMax(64 * 1024, nullptr, 0, false, size_t(64) * MB);
}
GC_RUNTIME_OTHER_VM_TEST(SoftMaxHeapSize, ExplicitMax512)
{
    GC_EXPECT_EQ(setenv("cjDynamicSoftMaxHeapSize", "0", 1), 0);
    CheckSoftMax(512 * 1024, nullptr, 0, false, size_t(512) * MB);
}
GC_RUNTIME_OTHER_VM_TEST(SoftMaxHeapSize, ExplicitParameter)
{
    CheckSoftMax(512 * 1024, nullptr, 128 * 1024, true, size_t(128) * MB);
}
GC_RUNTIME_OTHER_VM_TEST(SoftMaxHeapSize, EnvironmentPrecedesParameter)
{
    CheckSoftMax(512 * 1024, "256MB", 128 * 1024, true, size_t(256) * MB);
}
GC_RUNTIME_OTHER_VM_TEST(SoftMaxHeapSize, ManagedDefaultErgonomics)
{
    GC_EXPECT_EQ(setenv("cjDynamicSoftMaxHeapSize", "0", 1), 0);
    CheckSoftMax(0, nullptr, 0, false, 0, true);
}
GC_RUNTIME_OTHER_VM_TEST(SoftMaxHeapSize, ManagedExplicitMax)
{
    GC_EXPECT_EQ(setenv("cjDynamicSoftMaxHeapSize", "0", 1), 0);
    CheckSoftMax(256 * 1024, nullptr, 0, false, size_t(256) * MB, true);
}
GC_RUNTIME_OTHER_VM_TEST(SoftMaxHeapSize, ManagedExplicitSoft)
{
    CheckSoftMax(0, "128MB", 0, false, size_t(128) * MB, true);
}

namespace {
void CheckSoftConfig(size_t softKB, const char* env, RTErrorCode expected, bool explicitZero = false)
{
    if (env == nullptr) {
        unsetenv("cjSoftMaxHeapSize");
    } else {
        setenv("cjSoftMaxHeapSize", env, 1);
    }
    RuntimeParam params{};
    params.heapParam.heapSize = 64 * 1024;
    params.heapParam.softHeapSize = softKB;
    params.heapParam.softHeapSizeSet = explicitZero || softKB != 0;
    params.coParam.processorNum = 1;
    params.gcParam.concGCThreads = 2;
    params.gcParam.concGCThreadsSet = true;
    const RTErrorCode actual = InitCJRuntime(&params);
    std::fprintf(stderr, "SOFT_CONSTRAINT_ASSERT soft_kb=%zu env=%s actual=%d expected=%d\n",
                 softKB, env == nullptr ? "unset" : env, actual, expected);
    GC_EXPECT_EQ(actual, expected);
    if (actual == E_OK) {
        GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
    }
}
}

GC_RUNTIME_OTHER_VM_TEST(SoftMaxConstraint, BelowMaximum)
{
    CheckSoftConfig(32 * 1024, nullptr, E_OK);
}

GC_RUNTIME_OTHER_VM_TEST(SoftMaxConstraint, EqualsMaximum)
{
    CheckSoftConfig(64 * 1024, nullptr, E_OK);
}

GC_RUNTIME_OTHER_VM_TEST(SoftMaxConstraint, ExplicitZero)
{
    CheckSoftConfig(0, nullptr, E_OK, true);
}

GC_RUNTIME_OTHER_VM_TEST(SoftMaxConstraint, AboveMaximum)
{
    CheckSoftConfig(128 * 1024, nullptr, E_ARGS);
}

GC_RUNTIME_OTHER_VM_TEST(SoftMaxConstraint, ParameterOverflow)
{
    CheckSoftConfig(std::numeric_limits<size_t>::max() / KB + 1, nullptr, E_ARGS);
}

GC_RUNTIME_OTHER_VM_TEST(SoftMaxConstraint, EnvironmentAboveMaximum)
{
    CheckSoftConfig(32 * 1024, "128MB", E_ARGS);
}

GC_RUNTIME_OTHER_VM_TEST(SoftMaxConstraint, EnvironmentOverridesInvalidParameter)
{
    CheckSoftConfig(128 * 1024, "32MB", E_OK);
}

GC_RUNTIME_OTHER_VM_TEST(SoftMaxConstraint, EnvironmentOverridesOverflowParameter)
{
    CheckSoftConfig(std::numeric_limits<size_t>::max(), "32MB", E_OK);
}

GC_RUNTIME_OTHER_VM_TEST(SoftMaxConstraint, EnvironmentZero)
{
    CheckSoftConfig(0, "0KB", E_ARGS);
}

GC_RUNTIME_OTHER_VM_TEST(SoftMaxConstraint, EnvironmentByteOverflow)
{
    CheckSoftConfig(0, "18014398509481984KB", E_ARGS);
}

GC_RUNTIME_OTHER_VM_TEST(SoftMaxConstraint, EnvironmentUnitOverflow)
{
    CheckSoftConfig(0, "17592186044416GB", E_ARGS);
}

GC_RUNTIME_OTHER_VM_TEST(SoftMaxConstraint, EnvironmentNumberOverflow)
{
    CheckSoftConfig(0, "18446744073709551616KB", E_ARGS);
}

namespace {
void CheckManagedSoftConstraint(const char* soft, const char* diagnostic)
{
    int output[2];
    GC_EXPECT_EQ(pipe(output), 0);
    const pid_t child = fork();
    GC_EXPECT_TRUE(child >= 0);
    if (child == 0) {
        close(output[0]);
        if (dup2(output[1], STDERR_FILENO) < 0) { _exit(126); }
        close(output[1]);
        signal(SIGABRT, SIG_DFL);
        setenv("cjHeapSize", "64MB", 1);
        setenv("cjProcessorNum", "1", 1);
        setenv("cjConcGCThreads", "2", 1);
        setenv("cjSoftMaxHeapSize", soft, 1);
        MRT_CjRuntimeInit();
        std::fprintf(stderr, "SOFT_CONSTRAINT_ACCEPTED soft=%s\n", soft);
        _exit(0);
    }
    close(output[1]);
    std::string transcript;
    char buffer[512];
    ssize_t count;
    while ((count = read(output[0], buffer, sizeof(buffer))) > 0) { transcript.append(buffer, count); }
    close(output[0]);
    std::fwrite(transcript.data(), 1, transcript.size(), stderr);
    int status = 0;
    GC_EXPECT_EQ(waitpid(child, &status, 0), child);
    const bool rejected = WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT &&
        transcript.find(diagnostic) != std::string::npos;
    std::fprintf(stderr, "SOFT_MANAGED_CONSTRAINT_ASSERT soft=%s status=%d rejected=%d\n", soft, status, rejected);
    GC_EXPECT_TRUE(rejected);
}
}
GC_RUNTIME_OTHER_VM_TEST(SoftMaxConstraint, ManagedAboveMaximum)
{
    CheckManagedSoftConstraint("128MB", "SoftMaxHeapSize must be less than or equal");
}
GC_RUNTIME_OTHER_VM_TEST(SoftMaxConstraint, ManagedByteOverflow)
{
    CheckManagedSoftConstraint("18014398509481984KB", "Invalid cjSoftMaxHeapSize");
}
GC_RUNTIME_OTHER_VM_TEST(SoftMaxConstraint, ManagedUnitOverflow)
{
    CheckManagedSoftConstraint("17592186044416GB", "Invalid cjSoftMaxHeapSize");
}

GC_RUNTIME_OTHER_VM_TEST(SoftMaxRadix, Decimal)
{
    CheckSoftMax(64 * 1024, "40MB", 0, false, size_t(40) * MB);
}

GC_RUNTIME_OTHER_VM_TEST(SoftMaxRadix, LeadingZeroDecimal)
{
    CheckSoftMax(64 * 1024, "040MB", 0, false, size_t(32) * MB);
}

GC_RUNTIME_OTHER_VM_TEST(SoftMaxRadix, DecimalEight)
{
    CheckSoftMax(64 * 1024, "8MB", 0, false, size_t(8) * MB);
}

GC_RUNTIME_OTHER_VM_TEST(SoftMaxRadix, LeadingZeroEight)
{
    CheckSoftConfig(0, "08MB", E_ARGS);
}

GC_RUNTIME_OTHER_VM_TEST(SoftMaxRadix, Hexadecimal)
{
    CheckSoftConfig(0, "0x20MB", E_ARGS);
}

GC_RUNTIME_OTHER_VM_TEST(SoftMaxRadix, UppercaseHexadecimal)
{
    CheckSoftConfig(0, "0X20MB", E_ARGS);
}

GC_RUNTIME_OTHER_VM_TEST(SoftMaxRadix, DecimalHexControl)
{
    CheckSoftMax(64 * 1024, "32MB", 0, false, size_t(32) * MB);
}

GC_RUNTIME_OTHER_VM_TEST(SoftMaxRadix, AboveMaximum)
{
    CheckSoftConfig(0, "100MB", E_ARGS);
}

GC_RUNTIME_OTHER_VM_TEST(SoftMaxRadix, LeadingZeroAboveMaximum)
{
    CheckSoftConfig(0, "0100MB", E_OK);
}

// Cangjie upstream Base/CString.cpp:394-423 defines environment syntax.
#include "Heap/shared/gcArguments.hpp"
namespace {
void CheckMemoryParser(const char* input, bool accepted, size_t expected, int referenceLine)
{
    size_t parsed = 4711;
    const auto rc = GCArguments::parse_memory_size(input, &parsed, 0,
                                                  std::numeric_limits<size_t>::max());
    std::fprintf(stderr, "MEMORY_TABLE input=[%s] reference_line=%d rc=%d accepted=%d bytes=%zu expected=%zu\n",
                 input, referenceLine, rc, accepted, parsed, expected);
    GC_EXPECT_EQ(rc, accepted ? GCArguments::arg_in_range : GCArguments::arg_unreadable);
    if (accepted) GC_EXPECT_EQ(parsed, expected);
}
void CheckMemoryRuntime(const char* input, bool accepted, size_t expected)
{
    setenv("cjSoftMaxHeapSize", input, 1);
    RuntimeParam params{};
    params.heapParam.heapSize = 64 * 1024;
    params.coParam.processorNum = 1;
    params.gcParam.concGCThreads = 2;
    params.gcParam.concGCThreadsSet = true;
    const auto rc = InitCJRuntime(&params);
    const bool valid = accepted && expected <= 64 * MB;
    std::fprintf(stderr, "MEMORY_RUNTIME input=[%s] rc=%d valid=%d expected=%zu\n", input, rc, valid, expected);
    GC_EXPECT_EQ(rc, valid ? E_OK : E_ARGS);
    if (rc == E_OK) {
        const size_t actual = Heap::GetHeap().soft_max_capacity();
        std::fprintf(stderr, "MEMORY_CONSUMER actual=%zu expected=%zu\n", actual, expected);
        GC_EXPECT_EQ(actual, expected);
        GC_EXPECT_EQ(ZHeuristics::max_heap_size(), 64 * MB);
        GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
    }
}
}
#define SOFT_MEMORY_CASE(id, input, accepted, bytes, line) \
    GC_TEST(SoftMemoryTable, id) { CheckMemoryParser(input, accepted, bytes, line); } \
    GC_RUNTIME_OTHER_VM_TEST(SoftMemoryRuntime, id) { CheckMemoryRuntime(input, accepted, bytes); }
#include "soft_memory_cases.inc"
#undef SOFT_MEMORY_CASE

GC_TEST(SoftMemoryTable, MemoryRangeBounds)
{
    constexpr size_t max_uintx = std::numeric_limits<size_t>::max();
    constexpr size_t max_intx = std::numeric_limits<intptr_t>::max();
    struct RangeCase { size_t value; size_t minimum; size_t maximum; GCArguments::ArgsRange expected; };
    const RangeCase cases[] = {
        { 999,  1000, max_uintx, GCArguments::arg_too_small },
        { 1000, 1000, max_uintx, GCArguments::arg_in_range },
        { 1001, 1000, max_uintx, GCArguments::arg_in_range },
        { max_intx - 2, max_intx - 1, max_uintx, GCArguments::arg_too_small },
        { max_intx - 1, max_intx - 1, max_uintx, GCArguments::arg_in_range },
        { max_intx - 0, max_intx - 1, max_uintx, GCArguments::arg_in_range },
        { max_intx - 1, max_intx, max_uintx, GCArguments::arg_too_small },
        { max_intx    , max_intx, max_uintx, GCArguments::arg_in_range },
        { max_uintx - 2, max_uintx - 1, max_uintx, GCArguments::arg_too_small },
        { max_uintx - 1, max_uintx - 1, max_uintx, GCArguments::arg_in_range },
        { max_uintx    , max_uintx - 1, max_uintx, GCArguments::arg_in_range },
        { max_uintx - 1, max_uintx, max_uintx, GCArguments::arg_too_small },
        { max_uintx    , max_uintx, max_uintx, GCArguments::arg_in_range },
        { max_uintx - 1, 1000, max_uintx, GCArguments::arg_in_range },
        { max_uintx    , 1000, max_uintx, GCArguments::arg_in_range },
        { max_intx - 2     , 1000, max_intx - 1, GCArguments::arg_in_range },
        { max_intx - 1     , 1000, max_intx - 1, GCArguments::arg_in_range },
        { max_intx         , 1000, max_intx - 1, GCArguments::arg_too_big },
        { max_intx - 1     , 1000, max_intx, GCArguments::arg_in_range },
        { max_intx         , 1000, max_intx, GCArguments::arg_in_range },
    };
    for (const auto& entry : cases) {
        const auto actual = GCArguments::check_memory_size(entry.value, entry.minimum, entry.maximum);
        std::fprintf(stderr, "MEMORY_RANGE value=%zu min=%zu max=%zu actual=%d expected=%d\n",
                     entry.value, entry.minimum, entry.maximum, actual, entry.expected);
        GC_EXPECT_EQ(actual, entry.expected);
    }
}

#include "gclog_capture.hpp"
#include "Heap/z/concurrentGCBreakpoints.hpp"
#include <regex>
#include <sstream>
namespace {
void CheckCollectionLog(const char* target)
{
    setenv("MRT_GC_LOG", "1", 1);
    RuntimeParam params{};
    params.heapParam.heapSize = 64 * 1024;
    params.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&params), E_OK);
    auto& heap = Heap::GetHeap();
    auto& manager = MutatorManager::Instance();
    manager.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    // A deterministic unrooted large object makes the minor's used-at-start
    // positive; the separately rooted pinned object then changes the major input.
    alignas(TypeInfo) static unsigned char largeStorage[sizeof(TypeInfo)]{};
    auto* largeType = reinterpret_cast<TypeInfo*>(largeStorage);
    constexpr size_t largeBytes = 4 * 1024 * 1024;
    largeType->SetType(TypeKind::TYPE_KIND_CLASS);
    largeType->SetInstanceSize(largeBytes - TYPEINFO_PTR_SIZE);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(reinterpret_cast<uintptr_t>(largeStorage), sizeof(largeStorage));
    {
        ScopedObjectAccess access;
        const uintptr_t address = heap.object_allocator().alloc(largeBytes);
        GC_EXPECT_TRUE(address != 0);
        reinterpret_cast<BaseObject*>(address)->SetClassInfo(largeType);
    }
    GcLogCapture capture;
    size_t before[2], after[2];
    before[0] = heap.GetUsedPageSize();
    heap.RequestGC(GC_REASON_YOUNG);
    after[0] = heap.GetUsedPageSize();
    alignas(TypeInfo) static unsigned char storage[sizeof(TypeInfo)]{};
    auto* type = reinterpret_cast<TypeInfo*>(storage);
    type->SetType(TypeKind::TYPE_KIND_CLASS);
    type->SetInstanceSize(sizeof(void*));
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(reinterpret_cast<uintptr_t>(storage), sizeof(storage));
    U64 root;
    {
        ScopedObjectAccess access;
        root = heap.cross_vm().export_roots().RegisterExportRoot(MObject::NewPinnedObject(type, 2 * sizeof(void*)));
    }
    before[1] = heap.GetUsedPageSize();
    heap.RequestGC(GC_REASON_USER);
    after[1] = heap.GetUsedPageSize();
    const std::string text = capture.Finish();
    heap.cross_vm().export_roots().RemoveExportRoot(root);
    manager.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    std::istringstream lines(text);
    std::string line;
    size_t count = 0;
    const std::regex end(".*name=(Minor|Major)_Collection cause=[^ ]+ event=end start_ns=[0-9]+ dur_ns=[0-9]+ used_at_start=([0-9]+) used_at_end=([0-9]+)");
    bool values = true;
    while (std::getline(lines, line)) {
        if (line.find("rec=cycle ") == std::string::npos || line.find(std::string("event=") + target) == std::string::npos) continue;
        ++count;
        values = values && line.find("gc_tag=- ") != std::string::npos;
        values = values && (line.find("name=Minor_Collection cause=young ") != std::string::npos ||
                            line.find("name=Major_Collection cause=user ") != std::string::npos);
        if (std::strcmp(target, "end") == 0) {
            std::smatch match;
            if (!std::regex_match(line, match, end)) { values = false; continue; }
            const size_t i = match[1] == "Minor" ? 0 : 1;
            values = values && std::stoull(match[2]) == before[i] && std::stoull(match[3]) == after[i];
        }
    }
    std::fprintf(stderr, "GCLOG_TARGET event=%s count=%zu values=%d used0=%zu used1=%zu\n",
                 target, count, values, before[0], before[1]);
    // Each event has its own entry so cutting start cannot hide the end assertion.
    GC_EXPECT_EQ(count, size_t{2});
    GC_EXPECT_TRUE(values);
    GC_EXPECT_TRUE(before[0] > 0 && before[1] > 0 && before[0] != before[1]);
}
}
GC_RUNTIME_OTHER_VM_TEST(GcLifecycleLog, CollectionStart) { CheckCollectionLog("start"); }
GC_RUNTIME_OTHER_VM_TEST(GcLifecycleLog, CollectionEnd) { CheckCollectionLog("end"); }
GC_RUNTIME_OTHER_VM_TEST(GcLifecycleLog, CollectionAbort)
{
    setenv("MRT_GC_LOG", "1", 1);
    RuntimeParam params{};
    params.heapParam.heapSize = 64 * 1024;
    params.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&params), E_OK);
    GcLogCapture capture;
    ConcurrentGCBreakpoints::AcquireControl();
    const bool reached = ConcurrentGCBreakpoints::RunTo("BEFORE MARKING COMPLETED");
    ZAbort::abort();
    ConcurrentGCBreakpoints::ReleaseControl();
    // Aborted drivers return before AtAfterGC; join via the real stop entry,
    // rather than waiting for a normal-completion breakpoint notification.
    Heap::GetHeap().StopGCWork();
    const std::string text = capture.Finish();
    size_t collectionAbort = 0, generationAbort = 0, collectionEnd = 0;
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        if (line.find("rec=cycle ") != std::string::npos) {
            collectionAbort += line.find("event=abort") != std::string::npos;
            collectionEnd += line.find("event=end") != std::string::npos;
        }
        if (line.find("rec=generation ") != std::string::npos) generationAbort += line.find("event=abort") != std::string::npos;
    }
    std::fprintf(stderr, "GCLOG_TARGET event=abort collection=%zu generation=%zu end=%zu reached=%d\n",
                 collectionAbort, generationAbort, collectionEnd, reached);
    GC_EXPECT_EQ(collectionAbort, size_t{1});
    GC_EXPECT_EQ(generationAbort, size_t{1});
    GC_EXPECT_EQ(collectionEnd, size_t{0});
    GC_EXPECT_TRUE(reached);
}
GC_RUNTIME_OTHER_VM_TEST(GcLifecycleLog, GenerationUsed)
{
    setenv("MRT_GC_LOG", "1", 1);
    RuntimeParam params{};
    params.heapParam.heapSize = 64 * 1024;
    params.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&params), E_OK);
    GcLogCapture capture;
    auto& heap = Heap::GetHeap();
    heap.RequestGC(GC_REASON_YOUNG);
    const size_t expectedStart = heap.young().StatHeap()->UsedAtCollectionStart();
    const size_t expectedEnd = heap.young().StatHeap()->UsedAtCollectionEnd();
    const std::string text = capture.Finish();
    const std::regex record(".*rec=generation seq=[0-9]+ gc_tag=y name=Young_Generation event=end start_ns=[0-9]+ dur_ns=[0-9]+ used_at_collection_start=([0-9]+) used_at_collection_end=([0-9]+)");
    std::smatch match;
    std::istringstream lines(text);
    std::string line;
    size_t count = 0;
    bool values = true;
    while (std::getline(lines, line)) {
        if (!std::regex_match(line, match, record)) continue;
        ++count;
        values = values && std::stoull(match[1]) == expectedStart && std::stoull(match[2]) == expectedEnd;
    }
    std::fprintf(stderr, "GCLOG_GENERATION_USED_TARGET count=%zu values=%d expected_start=%zu expected_end=%zu\n",
                 count, values, expectedStart, expectedEnd);
    GC_EXPECT_TRUE(values);
    GC_EXPECT_EQ(count, size_t{1});
}
GC_RUNTIME_OTHER_VM_TEST(GcLifecycleLog, GenerationStart)
{
    setenv("MRT_GC_LOG", "1", 1);
    RuntimeParam params{};
    params.heapParam.heapSize = 64 * 1024;
    params.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&params), E_OK);
    GcLogCapture capture;
    Heap::GetHeap().RequestGC(GC_REASON_YOUNG);
    const std::string text = capture.Finish();
    size_t count = 0;
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        if (line.find("rec=generation ") != std::string::npos &&
            line.find("gc_tag=y name=Young_Generation event=start") != std::string::npos) ++count;
    }
    std::fprintf(stderr, "GCLOG_TARGET generation_start_records=%zu expected=1\n", count);
    GC_EXPECT_EQ(count, size_t{1});
}

GC_COMPONENT_OTHER_VM_TEST(GcDirector, DeadlineReservesWorkerRelocationPages)
{
    SoftMaxHeapSize.store(64 * MB);
    ConcGCThreads = 8;
    CreateStandaloneHeap(1024);
    const size_t partitions = ZPerNUMAStorage::count();
    const size_t workers = ConcGCThreads * ZPageSizeSmall;
    GC_EXPECT_TRUE(ZHeuristics::use_dynamic_soft_max());
    GC_EXPECT_EQ(ZHeuristics::collection_headroom(64 * MB, 0), std::min<size_t>(workers * partitions, 32 * MB));
    GC_EXPECT_EQ(ZHeuristics::collection_headroom(64 * MB, 16 * MB), 32 * MB);
    ConcGCThreads = 64;
    GC_EXPECT_EQ(ZHeuristics::collection_headroom(64 * MB, 0), 32 * MB);
}

GC_COMPONENT_OTHER_VM_TEST(GcDirector, SmallHeapLeavesAllocationSpace)
{
    SoftMaxHeapSize.store(32 * MB);
    ConcGCThreads = 8;
    CreateStandaloneHeap(8);
    const size_t capacity = ZHeuristics::soft_max_capacity(16 * MB);
    GC_EXPECT_EQ(capacity, 16 * MB);
    GC_EXPECT_EQ(ZHeuristics::collection_headroom(capacity, 0), 8 * MB);
    GC_EXPECT_EQ(ZHeuristics::collection_headroom(32 * MB, 16 * MB), 16 * MB);
}

#if defined(MRT_PRODUCT_TESTABLE_INTERNALS)
GC_COMPONENT_OTHER_VM_TEST(GcDirector, IdleAllocationRateHandlesExhaustedSpace)
{
    SoftMaxHeapSize.store(32 * MB);
    ConcGCThreads = 8;
    ZYoungGCThreads = 8;
    CreateStandaloneHeap(8);
    for (size_t capacity : {16 * MB, 32 * MB}) {
        const size_t medium = capacity == 32 * MB ? 16 * MB : 0;
        for (size_t used : {size_t{0}, capacity}) {
            std::feclearexcept(FE_ALL_EXCEPT);
            const auto request = ZWave1DirectorTestAccess::SoftMinorAllocationRate(capacity, used, medium, 0.0);
            GC_EXPECT_EQ(std::fetestexcept(FE_INVALID | FE_DIVBYZERO), 0);
            GC_EXPECT_EQ(request.cause(), used == 0 ? GC_REASON_INVALID : GC_REASON_ALLOCATION_RATE);
            GC_EXPECT_EQ(request.young_nworkers(), used == 0 ? 1u : 8u);
        }
    }
}
#endif
