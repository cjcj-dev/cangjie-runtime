// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.

// ZObjectAllocator::PerAge::alloc_object_in_shared_page / retire_pages and
// ZPage::alloc_object_atomic. OpenJDK has no dedicated object-allocator or
// ZPerCPU gtest; these deterministic cases cover those product invariants,
// with age enumeration corresponding to test_zPageAge.cpp.
#include <algorithm>
#include <atomic>
#if defined(__linux__)
#include <cinttypes>
#include <fstream>
#endif
#include <limits>
#include <thread>
#include <vector>
#include "gc_heap_fixture.hpp"
#include "gc_verify_fixture.hpp"
#include "gc_unittest.hpp"
#include "zunittest.hpp"
#include "Heap/z/zCPU.inline.hpp"
#include "Heap/z/zHeuristics.hpp"
#include "Heap/z/zObjectAllocator.hpp"
#include "Mutator/MutatorManager.h"
#include "Heap/z/zStat.hpp"
#include "Heap/z/z_globals.hpp"
#if defined(__linux__)
#include "Heap/z/zLargePages.inline.hpp"
#include <sched.h>
#include <unistd.h>
#endif

using namespace MapleRuntime;
using namespace MapleRuntime::GcUnit;

GC_OTHER_VM_TEST(SharedSmallPage, AtomicBoundsPreserveTop)
{
    GcHeapFixture fixture;
    ZPage* page = fixture.region0();
    const uintptr_t start = page->GetRegionStart();
    page->SetRegionAllocPtr(start);
    const size_t capacity = page->GetRegionSize();
    GC_EXPECT_EQ(page->alloc_object_atomic(capacity - 16), start);
    const uintptr_t top = page->GetRegionAllocPtr();
    GC_EXPECT_EQ(page->alloc_object_atomic(32), uintptr_t{0});
    GC_EXPECT_EQ(page->GetRegionAllocPtr(), top);
    // SIZE_MAX violates align_up's can_align_up precondition (utilities/align.hpp:82).
    GC_EXPECT_EQ(page->alloc_object_atomic(16), top);
    GC_EXPECT_EQ(page->GetRegionAllocPtr(), page->GetRegionEnd());
}

GC_OTHER_VM_TEST(SharedSmallPage, AtomicReservationsDoNotOverlap)
{
    GcHeapFixture fixture;
    ZPage* page = fixture.region0();
    page->SetRegionAllocPtr(page->GetRegionStart());
    constexpr size_t threads = 4;
    constexpr size_t perThread = 8;
    constexpr size_t bytes = 16;
    uintptr_t addresses[threads][perThread]{};
    std::atomic<size_t> ready{0};
    std::vector<std::thread> workers;
    for (size_t worker = 0; worker < threads; ++worker) {
        workers.emplace_back([&, worker] {
            ready.fetch_add(1);
            while (ready.load() != threads) { std::this_thread::yield(); }
            for (size_t index = 0; index < perThread; ++index) {
                addresses[worker][index] = page->alloc_object_atomic(bytes);
            }
        });
    }
    for (auto& worker : workers) { worker.join(); }
    std::vector<uintptr_t> sorted;
    for (const auto& arm : addresses) {
        sorted.insert(sorted.end(), std::begin(arm), std::end(arm));
    }
    std::sort(sorted.begin(), sorted.end());
    for (size_t index = 0; index < sorted.size(); ++index) {
        GC_EXPECT_EQ(sorted[index], page->GetRegionStart() + index * bytes);
    }
}

#if defined(__linux__)
namespace {
// A synthetic, single-caller heap, using the product page allocator and page
// table. There are no registered mutators; retire_pages has a quiescent world.
struct SharedPageFixture {
    RegionManager& manager;
    explicit SharedPageFixture(size_t = 0) : manager(Heap::GetHeap().page_allocator())
    {
        ZStat::Initialize();
    }
};

// Check the advice itself. Physical collapse depends on kernel support and memory pressure.
bool HasVmFlag(uintptr_t address, const char* flag)
{
    std::ifstream smaps("/proc/self/smaps");
    bool inRange = false;
    std::string line;
    while (std::getline(smaps, line)) {
        uintptr_t start, end;
        if (std::sscanf(line.c_str(), "%" SCNxPTR "-%" SCNxPTR, &start, &end) == 2) {
            inRange = start <= address && address < end;
        } else if (inRange && line.compare(0, 8, "VmFlags:") == 0) {
            return (line + " ").find(std::string(" ") + flag + " ") != std::string::npos;
        }
    }
    return false;
}

class CPUAffinity {
public:
    CPUAffinity() : count(static_cast<size_t>(sysconf(_SC_NPROCESSORS_CONF))),
                    bytes(CPU_ALLOC_SIZE(count)), saved(CPU_ALLOC(count)), selected(CPU_ALLOC(count))
    {
        GC_EXPECT_TRUE(saved != nullptr && selected != nullptr);
        GC_EXPECT_EQ(sched_getaffinity(0, bytes, saved), 0);
        for (size_t cpu = 0; cpu < count; ++cpu) {
            if (CPU_ISSET_S(cpu, bytes, saved)) { available.push_back(cpu); }
        }
        GC_EXPECT_TRUE(!available.empty());
        Select(available.front());
    }
    ~CPUAffinity()
    {
        (void)sched_setaffinity(0, bytes, saved);
        CPU_FREE(selected);
        CPU_FREE(saved);
    }
    void Select(size_t cpu)
    {
        CPU_ZERO_S(bytes, selected);
        CPU_SET_S(cpu, bytes, selected);
        GC_EXPECT_EQ(sched_setaffinity(0, bytes, selected), 0);
    }
    std::vector<size_t> available;
private:
    size_t count;
    size_t bytes;
    cpu_set_t* saved;
    cpu_set_t* selected;
};
}

GC_COMPONENT_OTHER_VM_TEST(SharedSmallPage, StartupThpFollowsEachShard)
{
    GC_EXPECT_EQ(setenv("cjHeapBacking", "anon", 1), 0);
    unsetenv("cjUseLargePages");
    unsetenv("cjUseTransparentHugePages");
    ZAutomaticHeapSizing = true;
    ZSoftMaxExplicitlySet = false;
    SoftMaxHeapSize.store(64 * MB);
    ZHeuristics::set_max_heap_size(2 * GB);
    ZHeuristics::set_medium_page_size();
    CreateStandaloneHeap(1024);
    SharedPageFixture fixture;
    auto& manager = fixture.manager;

    // A descriptor without a mapping makes MADV_HUGEPAGE fail deterministically.
    ZPage unmapped;
    ZPageTest::StartupPagePending(unmapped).store(true);
    manager.promote_startup_page(&unmapped, true);
    GC_EXPECT_TRUE(ZPageTest::StartupPagePending(unmapped).load());
    if (!ZLargePages::is_transparent()) { return; }

    CPUAffinity affinity;
    auto& allocator = Heap::GetHeap().object_allocator();
    auto* eden = allocator.allocator(PageAge::eden);
    const size_t primed = manager.GetCachedBytes();
    GC_EXPECT_EQ(primed, 4 * ZGranuleSize);
    bool firstPrimed = true;
    for (ZPageType type : {ZPageType::large, ZPageType::medium}) {
        ZPage* page = eden->alloc_page(type, 2 * ZGranuleSize, NonBlockingAllocationFlags());
        GC_EXPECT_TRUE(page != nullptr);
        GC_EXPECT_EQ(page->has_zeroed_tail(), firstPrimed);
        firstPrimed = false;
        GC_EXPECT_EQ(manager.GetCachedBytes(), primed - page->size());
        GC_EXPECT_FALSE(ZPageTest::StartupPagePending(*page).load());
        GC_EXPECT_TRUE(HasVmFlag(page->GetRegionStart(), "hg"));
        GC_EXPECT_TRUE(HasVmFlag(page->GetRegionStart() + ZGranuleSize, "hg"));
        Heap::free_page(page);
    }

    // Keep a second shard sparse while Eden crosses the 1 MiB promotion threshold.
    auto* survivor = allocator.allocator(PageAge::survivor1);
    ZPage* sparse = survivor->alloc_page(ZPageType::small, ZPageSizeSmall, NonBlockingAllocationFlags());
    GC_EXPECT_TRUE(sparse != nullptr);
    GC_EXPECT_FALSE(sparse->has_zeroed_tail());
    const uintptr_t base = sparse->GetRegionStart();
    GC_EXPECT_TRUE(HasVmFlag(base, "nh"));
    constexpr size_t threshold = 1 * MB;
    const uintptr_t address = allocator.alloc(32 * KB);
    GC_EXPECT_TRUE(address != 0);
    ZPage* dense = Heap::page(to_zaddress_unsafe(address));
    GC_EXPECT_TRUE(ZPageTest::StartupPagePending(*dense).load());
    GC_EXPECT_TRUE(HasVmFlag(address, "nh"));
    size_t allocated = 32 * KB;
    while (allocated < threshold - 8) {
        const size_t chunk = std::min(ZObjectSizeLimitSmall, (threshold - 8) - allocated);
        GC_EXPECT_EQ(allocator.alloc(chunk), address + allocated);
        allocated += chunk;
    }
    GC_EXPECT_TRUE(ZPageTest::StartupPagePending(*dense).load());
    GC_EXPECT_TRUE(HasVmFlag(address, "nh"));
    GC_EXPECT_EQ(allocator.alloc(8), address + threshold - 8);
    GC_EXPECT_FALSE(ZPageTest::StartupPagePending(*dense).load());
    GC_EXPECT_TRUE(HasVmFlag(address, "hg"));
    GC_EXPECT_TRUE(ZPageTest::StartupPagePending(*sparse).load());
    GC_EXPECT_TRUE(HasVmFlag(base, "nh"));

    ZPage* promoted = sparse->clone_for_promotion();
    GC_EXPECT_TRUE(ZPageTest::StartupPagePending(*promoted).load());
    ZGeneration::young()->in_place_relocate_promote(sparse, promoted);
    manager.safe_destroy_page(sparse);
    GC_EXPECT_TRUE(HasVmFlag(base, "nh"));
    Heap::free_page(promoted);
    GC_EXPECT_EQ(manager.GetCachedBytes(), primed - ZPageSizeSmall);
    GC_EXPECT_TRUE(HasVmFlag(base, "hg"));
}

GC_OTHER_VM_TEST(SharedSmallPage, AgeRefillAndRetirement)
{
    VerifyRuntime runtime;
    CPUAffinity affinity;
    SharedPageFixture fixture;
    auto& manager = fixture.manager;
    GcHeapFixture::AdvanceGeneration(Generation::Young);
    GcHeapFixture::AdvanceGeneration(Generation::Old);
    ZPage* pages[kPageAgeCount]{};
    for (PageAge age : kPageAgeRangeAll) {
        const uintptr_t address = Heap::GetHeap().object_allocator().alloc_for_relocation(16, age);
        GC_EXPECT_TRUE(address != 0);
        ZPage* page = Heap::page(to_zaddress_unsafe(address));
        pages[untype(age)] = page;
        GC_EXPECT_EQ(page->BirthSequence(), page->generation()->seqnum());
        GC_EXPECT_TRUE(page->IsAllocating());
        const auto other = age == PageAge::old ? ZGenerationId::young : ZGenerationId::old;
        GC_EXPECT_EQ(page->OtherSequence(), (*ZGeneration::generation(static_cast<ZGenerationId>(other))).seqnum());
        GC_EXPECT_EQ(page->IsYoungRegion(), age != PageAge::old);
        GC_EXPECT_EQ(page->GetYoungAge(), age == PageAge::old ? uint8_t{0} : static_cast<uint8_t>(untype(age)));
        GC_EXPECT_EQ(Heap::GetHeap().object_allocator().alloc_for_relocation(16, age), address + 16);
        for (uint32_t previous = 0; previous < untype(age); ++previous) {
            GC_EXPECT_TRUE(pages[previous] != page);
        }
    }
    ZPage* eden = pages[untype(PageAge::eden)];
    GC_EXPECT_EQ(Heap::GetHeap().object_allocator().alloc_for_relocation(std::min(eden->remaining(), ZObjectSizeLimitSmall), PageAge::eden),
                 eden->GetRegionStart() + 32);
    while (eden->remaining() >= 16) {
        const size_t chunk = std::min(eden->remaining(), ZObjectSizeLimitSmall);
        GC_EXPECT_TRUE(Heap::GetHeap().object_allocator().alloc_for_relocation(chunk, PageAge::eden) != 0);
    }
    const uintptr_t refilled = Heap::GetHeap().object_allocator().alloc_for_relocation(16, PageAge::eden);
    GC_EXPECT_TRUE(refilled != 0);
    GC_EXPECT_TRUE(Heap::page(to_zaddress_unsafe(refilled)) != eden);
    {
        ScopedStopTheWorld stopped("object allocator retirement");
        Heap::GetHeap().object_allocator().retire_pages(kPageAgeRangeYoung);
    }
    GcHeapFixture::AdvanceGeneration(Generation::Young);
    const uintptr_t retired = Heap::GetHeap().object_allocator().alloc_for_relocation(16, PageAge::eden);
    GC_EXPECT_TRUE(retired != 0);
    auto* retiredPage = Heap::page(to_zaddress_unsafe(retired));
    std::fprintf(stderr, "P1_SHARED_BIRTH_ASSERT generation=young birth=%llu owner=%llu\n",
        static_cast<unsigned long long>(retiredPage->BirthSequence()),
        static_cast<unsigned long long>(retiredPage->generation()->seqnum()));
    GC_EXPECT_TRUE(retiredPage->IsAllocating());
    GC_EXPECT_TRUE(Heap::page(to_zaddress_unsafe(retired)) != Heap::page(to_zaddress_unsafe(refilled)));
    ZPage* old = pages[untype(PageAge::old)];
    GC_EXPECT_EQ(Heap::GetHeap().object_allocator().alloc_for_relocation(16, PageAge::old), old->GetRegionStart() + 32);
    GC_EXPECT_TRUE(old->IsAllocating());
    {
        ScopedStopTheWorld stopped("object allocator retirement");
        Heap::GetHeap().object_allocator().retire_pages(kPageAgeRangeOld);
    }
    GcHeapFixture::AdvanceGeneration(Generation::Old);
    const uintptr_t newOld = Heap::GetHeap().object_allocator().alloc_for_relocation(16, PageAge::old);
    GC_EXPECT_TRUE(newOld != 0);
    auto* newOldPage = Heap::page(to_zaddress_unsafe(newOld));
    std::fprintf(stderr, "P1_SHARED_BIRTH_ASSERT generation=old birth=%llu owner=%llu\n",
        static_cast<unsigned long long>(newOldPage->BirthSequence()),
        static_cast<unsigned long long>(newOldPage->generation()->seqnum()));
    GC_EXPECT_TRUE(newOldPage->IsAllocating());
    GC_EXPECT_TRUE(old->IsRelocatable());
    GC_EXPECT_TRUE(Heap::page(to_zaddress_unsafe(newOld)) != old);
}

// ZHeap::account_alloc_page / is_small_eden_page (zHeap.cpp:229-237).
GC_OTHER_VM_TEST(SharedSmallPage, TLABAccountingOnlySmallEden)
{
    CPUAffinity affinity;
    SharedPageFixture fixture;
    auto& manager = fixture.manager;
    size_t expected = 0;
    for (PageAge age : kPageAgeRangeAll) {
        const uintptr_t address = Heap::GetHeap().object_allocator().alloc_for_relocation(16, age);
        GC_EXPECT_TRUE(address != 0);
        if (age == PageAge::eden) {
            expected += Heap::page(to_zaddress_unsafe(address))->GetRegionSize();
        }
    }
    const uintptr_t large = Heap::GetHeap().object_allocator().alloc_for_relocation(std::max(ZObjectSizeLimitSmall, ZObjectSizeLimitMedium) + 16,
                                                                     PageAge::eden);
    GC_EXPECT_TRUE(large != 0);
    GC_EXPECT_TRUE(!Heap::page(to_zaddress_unsafe(large))->IsSmallRegion());
    GC_EXPECT_TRUE(expected != 0);
    Heap::GetHeap().reset_tlab_used();
    GC_EXPECT_EQ(Heap::GetHeap().tlab_used(), expected);
}

// zCPU.inline.hpp:36-46 / zCPU.cpp:54-66: ZCPU::id() caches the CPU per thread
// and revalidates through the affinity table; the cached id is only replaced
// once another thread has claimed that CPU's entry (the slow path). The shared
// small page follows ZCPU::id() (zObjectAllocator.cpp:48-50).
GC_COMPONENT_OTHER_VM_TEST(SharedSmallPage, MigrationUsesCurrentCPU)
{
    CPUAffinity affinity;
    // ZGC zHeuristics.cpp:69-74: choose a real heap capacity whose flag budget
    // admits one small page per configured CPU. Do not override the decision.
    const size_t units = static_cast<size_t>(100 / ZFragmentationLimit) * ZCPU::count();
    CreateStandaloneHeap(units);
    SharedPageFixture fixture(units);
    GC_EXPECT_TRUE(affinity.available.size() >= 2);
    GC_EXPECT_TRUE(ZHeuristics::use_per_cpu_shared_small_pages());
    GC_EXPECT_TRUE(Heap::GetHeap().object_allocator().allocator(PageAge::eden)->usePerCpuSharedSmallPages);
    const size_t cpuA = affinity.available.front();
    const size_t cpuB = affinity.available.back();
    affinity.Select(cpuA);
    // Fresh thread state: the first id() takes the slow path and reads cpuA.
    GC_EXPECT_EQ(ZCPU::id(), cpuA);
    const uintptr_t first = Heap::GetHeap().object_allocator().alloc_for_relocation(16, PageAge::eden);
    GC_EXPECT_TRUE(first != 0);
    const bool firstPublished = Heap::GetHeap().object_allocator().allocator(PageAge::eden)->sharedSmallPage.get(
        static_cast<uint32_t>(cpuA)) == Heap::page(to_zaddress_unsafe(first));

    affinity.Select(cpuB);
    // Fast path: the affinity entry for cpuA still names this thread.
    GC_EXPECT_EQ(ZCPU::id(), cpuA);
    GC_EXPECT_EQ(Heap::GetHeap().object_allocator().alloc_for_relocation(16, PageAge::eden), first + 16);

    // Another thread pinned to cpuA claims cpuA's entry (zCPU.cpp:62-64) ...
    std::thread claimer([&] {
        cpu_set_t* set = CPU_ALLOC(affinity.available.back() + 1);
        const size_t bytes = CPU_ALLOC_SIZE(affinity.available.back() + 1);
        CPU_ZERO_S(bytes, set);
        CPU_SET_S(cpuA, bytes, set);
        (void)sched_setaffinity(0, bytes, set);
        CPU_FREE(set);
        (void)ZCPU::id();
    });
    claimer.join();
    // ... so this thread's next id() falls to the slow path and reads cpuB.
    GC_EXPECT_EQ(ZCPU::id(), cpuB);
    const uintptr_t second = Heap::GetHeap().object_allocator().alloc_for_relocation(16, PageAge::eden);
    GC_EXPECT_TRUE(second != 0);
    std::fprintf(stderr, "CPU_MIGRATION_TARGET cpu_a=%zu cpu_b=%zu first=%p second=%p per_cpu=%d first_slot=%d\n",
                 cpuA, cpuB, Heap::page(to_zaddress_unsafe(first)), Heap::page(to_zaddress_unsafe(second)),
                 Heap::GetHeap().object_allocator().allocator(PageAge::eden)->usePerCpuSharedSmallPages, firstPublished);
    GC_EXPECT_TRUE(Heap::page(to_zaddress_unsafe(first)) != Heap::page(to_zaddress_unsafe(second)));
    GC_EXPECT_TRUE(firstPublished);
    GC_EXPECT_TRUE(Heap::GetHeap().object_allocator().allocator(PageAge::eden)->sharedSmallPage.get(static_cast<uint32_t>(cpuB)) ==
                   Heap::page(to_zaddress_unsafe(second)));
}
// The other legal heuristic input must route through slot zero on either CPU.
GC_COMPONENT_OTHER_VM_TEST(P13Heuristics, FragmentationBudgetSelectsSharedSlot)
{
    // Ten pages per CPU: 5% cannot fund one shared page per CPU, 25% can.
    // Construct the product heap so PerAge consumes the decision itself.
    CreateStandaloneHeap(10 * static_cast<size_t>(ZCPU::count()));
    auto& allocator = Heap::GetHeap().object_allocator();
    const uintptr_t address = allocator.alloc_for_relocation(16, PageAge::eden);
    const bool perCpu = allocator.allocator(PageAge::eden)->usePerCpuSharedSmallPages;
    std::fprintf(stderr, "FRAGMENTATION_ROUTE address=%zx per_cpu=%d\n", address, perCpu);
    GC_EXPECT_FALSE(perCpu);
    GC_EXPECT_TRUE(address != 0);
    GC_EXPECT_TRUE(allocator.allocator(PageAge::eden)->sharedSmallPage.get(0) == Heap::page(to_zaddress_unsafe(address)));
}

GC_COMPONENT_OTHER_VM_TEST(SharedSmallPage, SmallHeapUsesSharedSlotZero)
{
    CPUAffinity affinity;
    constexpr size_t units = 1;
    ZHeuristics::set_max_heap_size(units * ZGranuleSize);
    CreateStandaloneHeap(units);
    SharedPageFixture fixture(units);
    GC_EXPECT_TRUE(affinity.available.size() >= 2);
    auto& allocator = Heap::GetHeap().object_allocator();
    GC_EXPECT_FALSE(ZHeuristics::use_per_cpu_shared_small_pages());
    GC_EXPECT_FALSE(allocator.allocator(PageAge::eden)->usePerCpuSharedSmallPages);
    affinity.Select(affinity.available.front());
    const uintptr_t first = allocator.alloc_for_relocation(16, PageAge::eden);
    affinity.Select(affinity.available.back());
    const uintptr_t second = allocator.alloc_for_relocation(16, PageAge::eden);
    ZPage* slot = allocator.allocator(PageAge::eden)->sharedSmallPage.get(0);
    std::fprintf(stderr, "CPU_SLOT_ZERO_TARGET first=%zx second=%zx slot=%p\n", first, second, slot);
    GC_EXPECT_TRUE(first != 0);
    GC_EXPECT_EQ(second, first + 16);
    GC_EXPECT_TRUE(slot == Heap::page(to_zaddress_unsafe(first)));
}
#endif

#if defined(__linux__)
namespace {
template<class Action>
void ExpectAllocatorAbort(const char* test, const char* diagnostic, Action action)
{
    VerifyRuntime runtime;
    if (std::getenv("GC_UNIT_ALLOCATOR917_SCENE") == nullptr) {
        GC_EXPECT_EQ(setenv("GC_UNIT_ALLOCATOR917_SCENE", "1", 1), 0);
        try {
            RunInOtherVm(test, diagnostic);
        } catch (...) {
            unsetenv("GC_UNIT_ALLOCATOR917_SCENE");
            throw;
        }
        GC_EXPECT_EQ(unsetenv("GC_UNIT_ALLOCATOR917_SCENE"), 0);
        return;
    }
    GC_EXPECT_TRUE(!MutatorManager::Instance().WorldStopped());
    (void)signal(SIGABRT, SIG_DFL);
    action();
}
}

// ZGC zObjectAllocator.cpp:196-202: retirement is legal only in a pause.
GC_OTHER_VM_TEST(ObjectAllocator917, RetireYoungRequiresSafepoint)
{
    ExpectAllocatorAbort("ObjectAllocator917.RetireYoungRequiresSafepoint", "Should be at safepoint", [] {
        Heap::GetHeap().object_allocator().retire_pages(kPageAgeRangeYoung);
    });
}

GC_OTHER_VM_TEST(ObjectAllocator917, RetireOldRequiresSafepoint)
{
    ExpectAllocatorAbort("ObjectAllocator917.RetireOldRequiresSafepoint", "Should be at safepoint", [] {
        Heap::GetHeap().object_allocator().retire_pages(kPageAgeRangeOld);
    });
}

GC_OTHER_VM_TEST(ObjectAllocator917, YoungPhaseRequiresSafepoint)
{
    ExpectAllocatorAbort("ObjectAllocator917.YoungPhaseRequiresSafepoint", "Should be at safepoint", [] {
        GcHeapFixture fixture;
        Heap::GetHeap().young().mark_start();
    });
}

GC_OTHER_VM_TEST(ObjectAllocator917, OldPhaseRequiresSafepoint)
{
    ExpectAllocatorAbort("ObjectAllocator917.OldPhaseRequiresSafepoint", "Should be at safepoint", [] {
        GcHeapFixture fixture;
        Heap::GetHeap().old().mark_start();
    });
}
#endif

#if defined(__linux__)
// ZGC zObjectAllocator.cpp:227: only a mutator queries its allocation page.
GC_OTHER_VM_TEST(ObjectAllocator917, FastAvailableRequiresMutator)
{
    ExpectAllocatorAbort("ObjectAllocator917.FastAvailableRequiresMutator", "Should be a mutator thread", [] {
        GC_EXPECT_TRUE(ThreadLocal::GetMutator() == nullptr);
        (void)Heap::GetHeap().object_allocator().fast_available(PageAge::eden);
    });
}

#endif
