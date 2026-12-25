#include "gc_worker_fixture.hpp"
// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
#include "gc_heap_fixture.hpp"
#include "gc_unittest.hpp"
#include "gc_managed_code_fixture.hpp"
#include "stack_map_config_scope.hpp"
#include "gc_generation_test.hpp"
#include "b09_runtime_fixture.hpp"
#include "Heap/z/zHeuristics.hpp"
#include "Mutator/ThreadLocal.h"
#include "Heap/z/zRelocate.hpp"
#include "Heap/z/zStoreBarrierBuffer.hpp"
#include "Heap/z/zWorkers.hpp"
#include "Heap/z/zStackWatermark.hpp"
#include "Heap/z/zAddress.hpp"
#include "Heap/z/zThreadLocalData.hpp"
#include "Loader/ElfUnloadQuiescence.h"
#include "CangjieRuntime.h"
#include "Mutator/Mutator.h"
#include "Mutator/Mutator.inline.h"
#include "Mutator/MutatorManager.h"
#include "UnwindStack/UnwindCApi.h"
extern "C" void HandleReturnSafepoint(MapleRuntime::ThreadLocalData*);
extern "C" uint32_t unwindPCForReturnSafepointHandlerStub;
#include <cstdio>
#include <chrono>
#include <cstring>
#include <thread>
#include <ucontext.h>
#include <cerrno>
#include <sys/mman.h>
#if defined(__linux__) && defined(__x86_64__) && !defined(__OHOS__) && !defined(__ANDROID__)
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#endif

using namespace MapleRuntime;
using namespace MapleRuntime::GcUnit;

// ZGC zRelocate.cpp:906-927,1010-1047. Saturate the real page allocator,
// then invoke the product relocation phase with two sparse old source pages.
// Mark bits/selection are fixture inputs; target choice, copying, page-table
// removal and physical accounting are exclusively produced by the runtime SO.
static void CheckInPlaceTargets(bool medium, bool promote, uint32_t workers, bool retain = false)
{
    CreateStandaloneHeap(medium ? 4 : 2);
    if (medium) {
        ZHeuristics::set_max_heap_size(128 * 1024 * 1024);
        ZHeuristics::set_medium_page_size();
    }
    const size_t pageSize = medium ? ZPageSizeMediumMax : ZPageSizeSmall;
    const size_t objectSize = medium ? ZObjectAlignmentMedium : 24;
    const PageAge age = promote ? PageAge::survivor1 : PageAge::old;
    ThreadLocal::SetThreadType(ThreadType::FP_THREAD);
    ZStat::Initialize();
    auto& heap = Heap::GetHeap();
    auto& manager = heap.page_allocator();
    ZGeneration& generation = promote ? static_cast<ZGeneration&>(heap.young())
                                     : static_cast<ZGeneration&>(heap.old());
    MapleRuntime::GcUnit::InitializeGenerationWorkers(generation, workers);
    generation.Workers()->set_active_workers(workers);
    GenerationSequenceFixture::Advance(generation);
    if (promote) { ZGenerationTest::SetTenuringThreshold(heap.young(), 1); }

    alignas(TypeInfo) static unsigned char storage[sizeof(TypeInfo)]{};
    auto* type = reinterpret_cast<TypeInfo*>(storage);
    type->SetType(TypeKind::TYPE_KIND_CLASS);
    type->SetInstanceSize(objectSize - sizeof(uintptr_t));
    type->SetAlign(8);
    GCTib tib{};
    tib.tag = SIGN_BIT;
    type->SetGCTib(tib);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(reinterpret_cast<uintptr_t>(storage), sizeof(storage));
    ZAllocationFlags flags;
    flags.set_non_blocking();
    ZPage* pages[2];
    MAddress starts[2];
    MAddress objects[2];
    for (size_t i = 0; i < 2; ++i) {
        pages[i] = Heap::alloc_page(pageSize, medium ? ZPageType::medium : ZPageType::small, age, flags);
        GC_EXPECT_TRUE(pages[i] != nullptr);
        starts[i] = pages[i]->GetRegionStart();
        objects[i] = pages[i]->alloc_object(objectSize);
        auto* dead = reinterpret_cast<BaseObject*>(objects[i]);
        dead->SetClassInfo(type);
        objects[i] = pages[i]->alloc_object(objectSize);
        auto* object = reinterpret_cast<BaseObject*>(objects[i]);
        object->SetClassInfo(type);
        *reinterpret_cast<uint64_t*>(objects[i] + 8) = 0x796000 + i;
        GC_EXPECT_TRUE(GcHeapFixture::MarkStrong(pages[i], object));
    }
    GC_EXPECT_EQ(manager.GetUsedBytes(), 2 * pageSize);
    ZRelocationSetSelector selector(0.0);
    for (ZPage* page : pages) {
        ZPageTest::MakeRelocatable(*page);
        selector.register_live_page(page);
    }
    selector.select();
    generation.relocation_set().install(&selector);
    ZRelocationSetIterator installed(&generation.relocation_set());
    for (ZForwarding* owner; installed.next(&owner);) { generation.forwarding_table().insert(owner); }
    ZForwarding* owners[2] = {ZGeneration::generation((pages[0])->generation_id())->forwarding(to_zaddress_unsafe((pages[0])->GetRegionStart())), ZGeneration::generation((pages[1])->generation_id())->forwarding(to_zaddress_unsafe((pages[1])->GetRegionStart()))};
    GC_EXPECT_TRUE(owners[0] != nullptr && owners[1] != nullptr);
    generation.set_phase(ZGenerationPhase::Relocate);
    if (retain) {
        GC_EXPECT_TRUE(owners[0]->retain_page(generation.relocate().queue()) &&
            owners[1]->retain_page(generation.relocate().queue()));
        ZRelocate::StartRelocationTasks(generation.id());
        std::thread worker([&] { generation.relocate().relocate(&generation.relocation_set()); });
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        bool claimedBeforeCopy = false;
        int32_t counts[2]{};
        MAddress published[2]{};
        do {
            counts[0] = owners[0]->_ref_count.load(std::memory_order_acquire);
            counts[1] = owners[1]->_ref_count.load(std::memory_order_acquire);
            published[0] = untype(owners[0]->find(to_zaddress_unsafe(objects[0])));
            published[1] = untype(owners[1]->find(to_zaddress_unsafe(objects[1])));
            claimedBeforeCopy = (counts[0] < 0 || counts[1] < 0) && published[0] == 0 && published[1] == 0;
            if (claimedBeforeCopy || published[0] != 0 || published[1] != 0) { break; }
            std::this_thread::yield();
        } while (std::chrono::steady_clock::now() < deadline);
        owners[0]->release_page();
        owners[1]->release_page();
        worker.join();
        std::fprintf(stderr, "INPLACE_CLAIM_RESULT refs0=%d refs1=%d published0=%zx published1=%zx "
            "claimed_before_copy=%d\n", counts[0], counts[1], published[0], published[1], claimedBeforeCopy);
        GC_EXPECT_TRUE(claimedBeforeCopy);
    } else {
        ZRelocate::StartRelocationTasks(generation.id());
        generation.relocate().relocate(&generation.relocation_set());
    }
    const MAddress destinations[2] = {untype(owners[0]->find(to_zaddress_unsafe(objects[0]))), untype(owners[1]->find(to_zaddress_unsafe(objects[1])))};
    GC_EXPECT_TRUE(destinations[0] != 0 && destinations[1] != 0);
    ZPage* target0 = Heap::page(to_zaddress_unsafe(destinations[0]));
    ZPage* target1 = Heap::page(to_zaddress_unsafe(destinations[1]));
    const size_t retired = (Heap::page(to_zaddress_unsafe(starts[0])) == nullptr) + (Heap::page(to_zaddress_unsafe(starts[1])) == nullptr);
    std::fprintf(stderr,
        "INPLACE_TARGET_RESULT target0=%p target1=%p top_bytes=%zu retired=%zu used=%zu payload0=%llu payload1=%llu\n",
        target0, target1, target0->GetRegionAllocatedSize(), retired, manager.GetUsedBytes(),
        static_cast<unsigned long long>(*reinterpret_cast<uint64_t*>(destinations[0] + 8)),
        static_cast<unsigned long long>(*reinterpret_cast<uint64_t*>(destinations[1] + 8)));
    GC_EXPECT_TRUE(target0 == target1);
    GC_EXPECT_EQ(target0->GetRegionAllocatedSize(), 2 * objectSize);
    GC_EXPECT_TRUE(target0->age() == PageAge::old);
    GC_EXPECT_EQ(retired, 1u);
    GC_EXPECT_EQ(manager.GetUsedBytes(), pageSize);
    GC_EXPECT_EQ(*reinterpret_cast<uint64_t*>(destinations[0] + 8), 0x796000u);
    GC_EXPECT_EQ(*reinterpret_cast<uint64_t*>(destinations[1] + 8), 0x796001u);
}

GC_COMPONENT_OTHER_VM_TEST(RelocationTargets, InPlaceTargetReusedAndSourceFreed)
{
    CheckInPlaceTargets(false, false, 1);
}
GC_COMPONENT_OTHER_VM_TEST(RelocationTargets, PromotedInPlaceTargetReusedAndSourceFreed)
{
    CheckInPlaceTargets(false, true, 1);
}
GC_COMPONENT_OTHER_VM_TEST(RelocationTargets, MediumInPlaceTargetSharedAcrossWorkers)
{
    CheckInPlaceTargets(true, false, 2);
}

GC_COMPONENT_OTHER_VM_TEST(RelocationTargets, InPlaceClaimsBeforeCopyWithRetainedPage)
{
    CheckInPlaceTargets(false, false, 1, true);
}

// ZGC zRelocate.cpp:977-985,1031: preserve relocated current bits, clear previous.
extern "C" int CJ_ScheduleManagerInit();

namespace {
// Runtime container only; pause and relocation execute the product methods.
class InPlaceRemsetRuntime final : public Runtime {
public:
    explicit InPlaceRemsetRuntime(MutatorManager& manager, size_t heapUnits)
    {
        CreateStandaloneHeap(heapUnits);
        mutatorManager = &manager;
        runtime = this;
        VMThread::create();
    }
    ~InPlaceRemsetRuntime() override
    {
        Heap::GetHeap().StopGCWork();
        VMThread::wait_for_vm_thread_exit();
        runtime = nullptr;
    }
    RuntimeParam GetRuntimeParam() const override { return RuntimeParam{}; }
    void SetGCThreshold(uint64_t) override {}
};
}

static void CheckInPlaceRemset()
{
    GC_EXPECT_EQ(CJ_ScheduleManagerInit(), 0);
    MutatorManager mutators;
    InPlaceRemsetRuntime runtime(mutators, 2);
    const bool medium=false, promote=false; const uint32_t workers=1;
    if (medium) {
        ZHeuristics::set_max_heap_size(128 * 1024 * 1024);
        ZHeuristics::set_medium_page_size();
    }
    const size_t pageSize = medium ? ZPageSizeMediumMax : ZPageSizeSmall;
    const size_t objectSize = medium ? ZObjectAlignmentMedium : 24;
    const PageAge age = promote ? PageAge::survivor1 : PageAge::old;
    ThreadLocal::SetThreadType(ThreadType::FP_THREAD);
    ZStat::Initialize();
    auto& heap = Heap::GetHeap();
    auto& manager = heap.page_allocator();
    ZGeneration& generation = promote ? static_cast<ZGeneration&>(heap.young())
                                     : static_cast<ZGeneration&>(heap.old());
    MapleRuntime::GcUnit::InitializeGenerationWorkers(generation, workers);
    generation.Workers()->set_active_workers(workers);
    {
        ScopedStopTheWorld pause("old relocate start", false);
        heap.old().relocate_start();
    }
    GenerationSequenceFixture::Advance(generation);
    if (promote) { ZGenerationTest::SetTenuringThreshold(heap.young(), 1); }

    alignas(TypeInfo) static unsigned char storage[sizeof(TypeInfo)]{};
    auto* type = reinterpret_cast<TypeInfo*>(storage);
    type->SetType(TypeKind::TYPE_KIND_CLASS);
    type->SetInstanceSize(objectSize - sizeof(uintptr_t));
    type->SetAlign(8);
    GCTib tib{};
    tib.tag = SIGN_BIT | 1; // one reference field at payload offset 0
    type->SetGCTib(tib);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(reinterpret_cast<uintptr_t>(storage), sizeof(storage));
    ZAllocationFlags flags;
    flags.set_non_blocking();
    ZPage* pages[2];
    MAddress starts[2];
    MAddress objects[2];
    for (size_t i = 0; i < 2; ++i) {
        pages[i] = Heap::alloc_page(pageSize, medium ? ZPageType::medium : ZPageType::small, age, flags);
        GC_EXPECT_TRUE(pages[i] != nullptr);
        starts[i] = pages[i]->GetRegionStart();
        objects[i] = pages[i]->alloc_object(objectSize);
        auto* dead = reinterpret_cast<BaseObject*>(objects[i]);
        dead->SetClassInfo(type);
        objects[i] = pages[i]->alloc_object(objectSize);
        auto* object = reinterpret_cast<BaseObject*>(objects[i]);
        object->SetClassInfo(type);
        *reinterpret_cast<uint64_t*>(objects[i] + 8) = 0; // valid null reference field
        GC_EXPECT_TRUE(GcHeapFixture::MarkStrong(pages[i], object));
    }
    GC_EXPECT_EQ(manager.GetUsedBytes(), 2 * pageSize);
    pages[0]->remember(reinterpret_cast<volatile zpointer*>(objects[0]+8));
    GC_EXPECT_FALSE(pages[0]->is_remset_cleared_current());
    GC_EXPECT_TRUE(pages[0]->is_remset_cleared_previous());
    GC_EXPECT_TRUE(ZGeneration::old()->active_remset_is_current());
    ZRelocationSetSelector selector(0.0);
    for (ZPage* page : pages) {
        ZPageTest::MakeRelocatable(*page);
        selector.register_live_page(page);
    }
    selector.select();
    generation.relocation_set().install(&selector);
    ZRelocationSetIterator installed(&generation.relocation_set());
    for (ZForwarding* owner; installed.next(&owner);) { generation.forwarding_table().insert(owner); }
    ZForwarding* owners[2] = {ZGeneration::generation((pages[0])->generation_id())->forwarding(to_zaddress_unsafe((pages[0])->GetRegionStart())), ZGeneration::generation((pages[1])->generation_id())->forwarding(to_zaddress_unsafe((pages[1])->GetRegionStart()))};
    GC_EXPECT_TRUE(owners[0] != nullptr && owners[1] != nullptr);
    generation.set_phase(ZGenerationPhase::Relocate);
    generation.relocate().relocate(&generation.relocation_set());
    std::fprintf(stderr, "REMSET_RESULT current_clear=%d previous_clear=%d done=%d\n",
        pages[0]->is_remset_cleared_current(), pages[0]->is_remset_cleared_previous(), owners[0]->is_done());
    GC_EXPECT_TRUE(pages[0]->is_remset_cleared_previous());
    GC_EXPECT_FALSE(pages[0]->is_remset_cleared_current());
    GC_EXPECT_TRUE(owners[0]->is_done());
    const MAddress destination = untype(owners[0]->find(to_zaddress_unsafe(objects[0])));
    GC_EXPECT_EQ(destination, starts[0]);
    GC_EXPECT_EQ(*reinterpret_cast<uint64_t*>(destination + 8), 0u);
}
GC_COMPONENT_OTHER_VM_TEST(RelocationTargets, WorkerInPlaceClearsPreviousRemset) { CheckInPlaceRemset(); }

// ZGC zRelocate.cpp:382-410: a successful mutator relocation publishes only
// the requested object, irrespective of the caller's safepoint state. Spare
// capacity makes allocation success deterministic; the worker failure/reuse
// cases above exercise the separate allocation-failure in-place route.
static void CheckMutatorRelocation(bool stopped)
{
    GC_EXPECT_EQ(CJ_ScheduleManagerInit(), 0);
    MutatorManager mutators;
    InPlaceRemsetRuntime runtime(mutators, 8);
    ThreadLocal::SetThreadType(ThreadType::FP_THREAD);
    ZStat::Initialize();
    auto& heap = Heap::GetHeap();
    auto& generation = heap.old();
    GenerationSequenceFixture::Advance(generation);
    alignas(TypeInfo) static unsigned char storage[sizeof(TypeInfo)]{};
    auto* type = reinterpret_cast<TypeInfo*>(storage);
    type->SetType(TypeKind::TYPE_KIND_CLASS);
    type->SetInstanceSize(16);
    type->SetAlign(8);
    GCTib tib{};
    tib.tag = SIGN_BIT;
    type->SetGCTib(tib);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(reinterpret_cast<uintptr_t>(storage), sizeof(storage));
    ZAllocationFlags flags;
    flags.set_non_blocking();
    ZRelocationSetSelector selector(0.0);
    ZPage* pages[2];
    BaseObject* objects[2][2];
    for (size_t i = 0; i < 2; ++i) {
        pages[i] = Heap::alloc_page(ZPageSizeSmall, ZPageType::small, PageAge::old, flags);
        GC_EXPECT_TRUE(pages[i] != nullptr);
        for (size_t j = 0; j < 2; ++j) {
            objects[i][j] = reinterpret_cast<BaseObject*>(pages[i]->alloc_object(24));
            objects[i][j]->SetClassInfo(type);
            *reinterpret_cast<uint64_t*>(reinterpret_cast<uintptr_t>(objects[i][j]) + 8) = 0x909 + j;
            GC_EXPECT_TRUE(GcHeapFixture::MarkStrong(pages[i], objects[i][j]));
        }
        ZPageTest::MakeRelocatable(*pages[i]);
        selector.register_live_page(pages[i]);
    }
    if (generation.Workers() == nullptr) MapleRuntime::GcUnit::InitializeGenerationWorkers(generation, 1);
    generation.Workers()->set_active_workers(1);
    selector.select();
    generation.relocation_set().install(&selector);
    ZRelocationSetIterator installed(&generation.relocation_set());
    for (ZForwarding* owner; installed.next(&owner);) { generation.forwarding_table().insert(owner); }
    ZForwarding* owner = ZGeneration::generation((pages[0])->generation_id())->forwarding(to_zaddress_unsafe((pages[0])->GetRegionStart()));
    GC_EXPECT_TRUE(owner != nullptr);
    generation.set_phase(ZGenerationPhase::Relocate);
    auto relocate = [&] {
        BaseObject* result = to_object(generation.relocate().relocate_object(owner, unsafe(from_object(objects[0][0]))));
        const MAddress other = untype(owner->find(to_zaddress_unsafe(reinterpret_cast<MAddress>(objects[0][1]))));
        // Print the product results before the target assertion, including the
        // positive control that distinguishes a skipped call from a real copy.
        std::fprintf(stderr, "MUTATOR_RELOCATE_RESULT stopped=%d world_stopped=%d source=%p result=%p "
            "in_place=%d other=%zx done=%d refs=%d\n", stopped, mutators.WorldStopped(),
            objects[0][0], result, owner->in_place(), other, owner->is_done(),
            owner->_ref_count.load(std::memory_order_acquire));
        GC_EXPECT_FALSE(owner->in_place());
        GC_EXPECT_TRUE(result != nullptr && result != objects[0][0]);
        GC_EXPECT_EQ(untype(owner->find(to_zaddress_unsafe(reinterpret_cast<MAddress>(objects[0][0])))), reinterpret_cast<MAddress>(result));
        GC_EXPECT_EQ(other, 0u);
        GC_EXPECT_FALSE(owner->is_done());
        GC_EXPECT_EQ(owner->_ref_count.load(std::memory_order_acquire), 1);
        GC_EXPECT_EQ(*reinterpret_cast<uint64_t*>(reinterpret_cast<uintptr_t>(result) + 8), 0x909u);
    };
    if (stopped) {
        ScopedStopTheWorld pause("mutator relocation routing", false);
        relocate();
    } else {
        relocate();
    }
}

GC_COMPONENT_OTHER_VM_TEST(RelocationTargets, StoppedWorldCopiesOnlyRequestedObject)
{
    CheckMutatorRelocation(true);
}
GC_COMPONENT_OTHER_VM_TEST(RelocationTargets, RunningWorldCopiesOnlyRequestedObject)
{
    CheckMutatorRelocation(false);
}

#if (defined(__x86_64__) || defined(__aarch64__)) && defined(__linux__)
namespace {
// Top-frame return address: a call can never return to the function entry.
constexpr uint32_t FRAME_TOP_PC_OFFSET = 4;
struct FrameRootMapImage {
    uint32_t* pc; // synthetic managed start PC (GcUnitManagedCode::LinkSyntheticManagedCode)
    int32_t stackMapOffset;
    uint32_t descriptorRest[6];
    uint32_t returnPollFlag;
    uint8_t bits[256];
};
FrameRootMapImage frameRootMapImage;
using FrameRootChain = uintptr_t[12][8];
constexpr size_t registerSaveWords = sizeof(FrameRootChain) / sizeof(uintptr_t);

void InitializeFrameRootMap(bool sret = false, bool registerPointer = false, bool everyCallRoot = false)
{
    auto& image = frameRootMapImage;
    std::memset(&image, 0, sizeof(image));
    image.returnPollFlag = 1;
    image.stackMapOffset = static_cast<int32_t>(reinterpret_cast<char*>(image.bits) -
        reinterpret_cast<char*>(&image.stackMapOffset));
    image.pc = GcUnitManagedCode::LinkSyntheticManagedCode(&image.stackMapOffset);
    size_t bit = 0;
    auto put = [&](uint32_t value, unsigned width) {
        for (unsigned i = 0; i < width; ++i, ++bit) {
            image.bits[bit / 8] |= static_cast<uint8_t>(((value >> i) & 1u) << (bit % 8));
        }
    };
    auto var = [&](uint32_t value) {
        if (value <= 11) { put(value, 4); }
        else { put(12, 4); put(value, 8); }
    };
    if (sret && registerPointer) {
        // The top PC has no incoming pointer. PC 16 reads the preceding
        // frame's register save, one FrameRootChain away from its FP.
#if defined(__aarch64__)
        var(0); var(0); var(1); var(registerSaveWords); // X19, above FP
#else
        var(0); var(0); var(4); var(registerSaveWords); // R13, below FP
#endif
        var(2); var(0); var(1); var(0); var(0); var(1); var(0); var(0);
        put(FRAME_TOP_PC_OFFSET, 32); put(1, 1); put(0, 1);
        put(16, 32); put(1, 1); put(1, 1);
#if defined(__aarch64__)
        var(1); var(20); put(1u << 19, 20);
#else
        var(1); var(16); put(1u << 13, 16);
#endif
        var(1); var(8); var(1); put(0xf0, 8); put(1, 1);
        var(0); var(0); var(0);
        return;
    }
    if (sret) {
        // One PC, a heap root at fp-16 and a stack pointer at fp-24.
        // Both maps use the product decoder; only metadata/stack are inputs.
        var(0); var(0); var(0);
        var(1); var(0); var(2); var(0); var(0); var(0); var(2); var(0);
        put(16, 32); put(1, 2); put(2, 2);
        var(0); var(0); // no register table
        var(2); var(8); var(1);
        put(0xf0, 8); put(1, 1); // byte offset fp-16
        put(0xe8, 8); put(1, 1); // byte offset fp-24
        var(0); var(0); var(0); // line and derived tables
        return;
    }
    // Ordinary calls own their GC roots in frame slots, not a callee's saves.
    // HotSpot frame_x86.inline.hpp:455-464. Keep the relocation/copy assertions
    // below unchanged while migrating their input away from the removed ABI.
    var(0); var(0); var(0);
    var(2); var(1); var(1); var(1); var(1);
    if (CangjieRuntime::HasStackPointerMap()) { var(0); var(0); }
    var(0);
    put(FRAME_TOP_PC_OFFSET, 32); put(0, 1); put(1, 1); put(0, 1); put(0, 1);
    put(16, 32); put(0, 1); put(everyCallRoot ? 1 : 0, 1); put(0, 1); put(0, 1);
    var(0); var(0);
    var(1); var(8); var(1); put(0xf0, 8); put(1, 1);
    var(0); var(0);
    var(0);
}
}
#endif

// threads.cpp:935-942: the VM thread is terminated only after the other threads
// are gone, so the owner leaves the mutator set before the stand-in is torn
// down. End the mutator this body created the way a normal thread end does --
// leave the state it entered, then leave the manager. Teardown only; the
// sequence under test runs above it.
static void EndOwnerMutator(Mutator* owner)
{
    (void)owner->DoLeaveSaferegion();
    MutatorManager::Instance().DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
}

class ScopedOwnerMutator final {
public:
    explicit ScopedOwnerMutator(Mutator* owner) : owner(owner) {}
    ~ScopedOwnerMutator() { EndOwnerMutator(owner); }
    ScopedOwnerMutator(const ScopedOwnerMutator&) = delete;
    ScopedOwnerMutator& operator=(const ScopedOwnerMutator&) = delete;

private:
    Mutator* owner;
};

// zUncoloredRoot.inline.hpp:62-68 and zGeneration.inline.hpp:131-139: relocate-start
// exit processing writes the to-address of a cset frame slot before concurrent relocate.
static void CheckRelocateStartExitRemapsFrameRoot(bool sret = false, bool hasPointer = true,
                                                bool registerPointer = false, bool inplaceSret = false, int requestEntry = 0)
{
    B09RuntimeFixture runtime(inplaceSret ? 2 : 8);
    ThreadLocal::SetThreadType(ThreadType::FP_THREAD);
    ZStat::Initialize();
    auto& heap = Heap::GetHeap();
    auto& generation = heap.old();
    GenerationSequenceFixture::Advance(generation);
    if (heap.young().Workers() == nullptr) {
        MapleRuntime::GcUnit::InitializeGenerationWorkers(heap.young(), 1);
    }
    heap.young().Workers()->set_active_workers(1);
    if (generation.Workers() == nullptr) {
        MapleRuntime::GcUnit::InitializeGenerationWorkers(generation, 1);
    }
    generation.Workers()->set_active_workers(1);
    alignas(TypeInfo) static unsigned char storage[sizeof(TypeInfo)]{};
    auto* type = reinterpret_cast<TypeInfo*>(storage);
    type->SetType(TypeKind::TYPE_KIND_CLASS);
    type->SetInstanceSize(16);
    type->SetAlign(8);
    GCTib tib{};
    tib.tag = SIGN_BIT;
    type->SetGCTib(tib);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(reinterpret_cast<uintptr_t>(storage), sizeof(storage));
    ZAllocationFlags flags;
    flags.set_non_blocking();
    ZRelocationSetSelector selector(0.0);
    ZPage* pages[2];
    BaseObject* objects[2][2];
    for (size_t i = 0; i < 2; ++i) {
        pages[i] = Heap::alloc_page(ZPageSizeSmall, ZPageType::small, PageAge::old, flags);
        GC_EXPECT_TRUE(pages[i] != nullptr);
        if (inplaceSret) {
            reinterpret_cast<BaseObject*>(pages[i]->alloc_object(24))->SetClassInfo(type);
        }
        for (size_t j = 0; j < 2; ++j) {
            objects[i][j] = reinterpret_cast<BaseObject*>(pages[i]->alloc_object(24));
            objects[i][j]->SetClassInfo(type);
            *reinterpret_cast<uint64_t*>(reinterpret_cast<uintptr_t>(objects[i][j]) + 8) = 0x1104 + j;
            GC_EXPECT_TRUE(GcHeapFixture::MarkStrong(pages[i], objects[i][j]));
        }
        ZPageTest::MakeRelocatable(*pages[i]);
        selector.register_live_page(pages[i]);
    }
    selector.select();
    generation.relocation_set().install(&selector);
    ZRelocationSetIterator installed(&generation.relocation_set());
    for (ZForwarding* owner; installed.next(&owner);) { generation.forwarding_table().insert(owner); }
    ZForwarding* owner = ZGeneration::generation((pages[0])->generation_id())->forwarding(to_zaddress_unsafe((pages[0])->GetRegionStart()));
    GC_EXPECT_TRUE(owner != nullptr);
#if (defined(__x86_64__) || defined(__aarch64__)) && defined(__linux__)
    const GcUnit::StackMapConfigScope mapConfig(sret ? StackGrowConfig::STACK_GROW_ON
                                                     : StackGrowConfig::STACK_GROW_OFF);
    InitializeFrameRootMap(sret, registerPointer, ((requestEntry >= 5 && requestEntry <= 7) || requestEntry == 9));
    const uintptr_t startIP = reinterpret_cast<uintptr_t>(frameRootMapImage.pc);
    uintptr_t younger[8] = {};
    uintptr_t caller[8] = {};
    younger[2] = reinterpret_cast<uintptr_t>(objects[0][0]);
    younger[4] = reinterpret_cast<uintptr_t>(&caller[4]);
    younger[5] = startIP + 16;
    // Only the frame bank belongs to the owner's stack. Each register save is backed
    // by a real word, but neither conservative scan can discover it.
    FrameRootChain storageBanks[2] = {};
#if defined(__aarch64__)
    constexpr size_t frameBank = 0;
#else
    constexpr size_t frameBank = 1;
#endif
    auto& frames = storageBanks[frameBank];
    auto& registerSaves = storageBanks[1 - frameBank];
    auto outPointer = [&](size_t i) -> uintptr_t& {
        return registerPointer ? registerSaves[i][4] : frames[i][1];
    };
    if (sret || ((requestEntry >= 5 && requestEntry <= 7) || requestEntry == 9)) {
        for (size_t i = 0; i < 12; ++i) {
            frames[i][4] = i + 1 < 12 ? reinterpret_cast<uintptr_t>(&frames[i + 1][4]) : 0;
            frames[i][5] = startIP + 16;
        }
        if (hasPointer && sret) {
            outPointer(0) = reinterpret_cast<uintptr_t>(&frames[6][2]);
            outPointer(6) = reinterpret_cast<uintptr_t>(&frames[8][2]);
        }
        if (inplaceSret) { frames[0][2] = reinterpret_cast<uintptr_t>(objects[0][1]); }
        if (sret) {
            frames[6][2] = reinterpret_cast<uintptr_t>(objects[0][0]);
            frames[8][2] = reinterpret_cast<uintptr_t>(objects[0][1]);
        } else {
            frames[3][2] = reinterpret_cast<uintptr_t>(objects[0][0]);
        }
    }
    Mutator* parked = MutatorManager::Instance().CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    ScopedOwnerMutator ownerScope(parked);
    GC_EXPECT_TRUE(parked != nullptr);
    parked->SetManagedContext(true);
    (void)parked->EnterSaferegion(false);
    if (parked->GetGCData().storeGoodMask == 0) {
        parked->GetGCData().InstallMasks(ThreadGCData::PublishedMasks());
    }
    auto& context = parked->GetUnwindContext();
    context.frameInfo.mFrame.SetIP(reinterpret_cast<const uint32_t*>(startIP + FRAME_TOP_PC_OFFSET));
    context.frameInfo.mFrame.SetFA(reinterpret_cast<FrameAddress*>(&younger[4]));
    context.anchorFA = nullptr;
    if (sret || ((requestEntry >= 5 && requestEntry <= 7) || requestEntry == 9)) {
        parked->SetStackTopAddr(reinterpret_cast<uintptr_t>(frames));
        parked->SetStackSize(sizeof(frames));
        context.frameInfo.mFrame.SetIP(reinterpret_cast<const uint32_t*>(startIP + (registerPointer ? FRAME_TOP_PC_OFFSET : 16)));
        context.frameInfo.mFrame.SetFA(reinterpret_cast<FrameAddress*>(&frames[0][4]));
        context.frameInfo.mFrame.SetSP(reinterpret_cast<uintptr_t>(&frames[0][1]));
    }
    const uintptr_t before = sret ? frames[6][2] : younger[2];
    GC_EXPECT_EQ(before, reinterpret_cast<uintptr_t>(objects[0][0]));
    GC_EXPECT_EQ(untype(owner->find(to_zaddress_unsafe(reinterpret_cast<MAddress>(objects[0][0])))), static_cast<MAddress>(0));
    ZGlobalsPointers::flip_old_relocate_start();
    generation.set_phase(ZGenerationPhase::Relocate);
    // The phase has already installed the new thread masks. Frame roots still
    // belong to the watermark's saved color (ZGC zStackWatermark.cpp:95-99).
    parked->GetGCData().InstallMasks(ThreadGCData::PublishedMasks());
    if (inplaceSret) {
        ZRelocate::StartRelocationTasks(generation.id());
        generation.relocate().relocate(&generation.relocation_set());
    }
    if (((requestEntry >= 5 && requestEntry <= 7) || requestEntry == 9)) {
        ThreadLocalData* tls = ThreadLocal::GetThreadLocalData();
        ArmThreadPoll(tls);
        HandleSafepoint(tls);
        const uintptr_t unexposed = frames[3][2];
        // Move the anchor to the return/native boundary; the watermark's
        // iterator remains at the frontier established by the ordinary poll.
        context.frameInfo.mFrame.SetFA(reinterpret_cast<FrameAddress*>(&frames[2][4]));
        context.frameInfo.mFrame.SetIP(reinterpret_cast<const uint32_t*>(startIP + 16));
        context.frameInfo.mFrame.SetSP(reinterpret_cast<uintptr_t>(&frames[2][0]));
        class ReadExposedRoot final : public HandshakeClosure {
        public:
            explicit ReadExposedRoot(uintptr_t* p) : HandshakeClosure("K3-unwind-order"), p(p) {}
            void do_thread(Mutator*) override { observed = *p; }
            uintptr_t* p;
            uintptr_t observed = 0;
        } closure(&frames[3][2]);
        HandshakeOperation operation(&closure, parked);
        parked->GetHandshakeState().add_operation(&operation);
#if defined(__aarch64__)
        alignas(16) uintptr_t returnStub[16 + MRT_AARCH64_STUB_FRAME_BYTES / sizeof(uintptr_t)] {};
#else
        alignas(16) uintptr_t returnStub[32] {};
#endif
        if (requestEntry == 5) {
            returnStub[16] = reinterpret_cast<uintptr_t>(&frames[2][4]);
            returnStub[17] = startIP + 16;
            context.frameInfo.mFrame.SetFA(reinterpret_cast<FrameAddress*>(&returnStub[16]));
            context.frameInfo.mFrame.SetIP(&unwindPCForReturnSafepointHandlerStub);
            HandleReturnSafepoint(tls);
        } else if (requestEntry == 6) {
            MRT_C2N_Leave(true, 0);
        } else if (requestEntry == 9) {
            MRT_LeaveSaferegion();
        } else {
            HandleSafepoint(tls);
        }
        const uintptr_t forwarding = untype(owner->find(to_zaddress_unsafe(reinterpret_cast<MAddress>(objects[0][0]))));
        const uintptr_t original = reinterpret_cast<uintptr_t>(objects[0][0]);
        const bool result = unexposed == original && ((requestEntry == 7 || requestEntry == 9)
            ? closure.observed == original && frames[3][2] == original && forwarding == 0
            : frames[3][2] == forwarding && forwarding != 0 && forwarding != original &&
              closure.observed == (requestEntry == 5 ? forwarding : original));
        std::fprintf(stderr, "K3_UNWIND_ORDER_ASSERT entry=%d original=%#zx unexposed=%#zx closure=%#zx final=%#zx forwarding=%#zx result=%d\n",
                     requestEntry, original, unexposed, closure.observed, frames[3][2], forwarding, result);
        GC_EXPECT_TRUE(result);
        return;
    }
    if (requestEntry == 4) {
        // Exercise the real VM_ZMarkStartYoung operation, whose policy is
        // inherited from VM_ZOperation. It must not process this old root.
        heap.young().pause_mark_start();
        const uintptr_t forwarding = untype(owner->find(to_zaddress_unsafe(reinterpret_cast<MAddress>(objects[0][0]))));
        std::fprintf(stderr, "K3_ZOP_SKIP_ASSERT old=%#zx observed=%#zx forwarding=%#zx\n",
                     before, younger[2], forwarding);
        GC_EXPECT_TRUE(younger[2] == before && forwarding == 0);
        return;
    }
    if (requestEntry == 3) {
        ScopedStopTheWorld operation("K3-non-Z-operation");
        const uintptr_t forwarding = untype(owner->find(to_zaddress_unsafe(reinterpret_cast<MAddress>(objects[0][0]))));
        std::fprintf(stderr, "K3_NON_ZOP_ASSERT old=%#zx observed=%#zx forwarding=%#zx\n",
                     before, younger[2], forwarding);
        GC_EXPECT_TRUE(younger[2] != before && younger[2] == forwarding);
    } else if (requestEntry != 0) {
        class ReadStackRoot final : public HandshakeClosure {
        public:
            ReadStackRoot(uintptr_t* slot, Mutator* owner)
                : HandshakeClosure("K3-read-stack-root"), slot(slot), owner(owner) {}
            void do_thread(Mutator*) override
            {
                observed = *slot;
                started = owner->GetStackWatermark().processing_started();
            }
            uintptr_t* slot;
            Mutator* owner;
            uintptr_t observed = 0;
            bool started = false;
        } closure(&younger[2], parked);
        if (requestEntry == 8) {
            std::atomic<Mutator*> target {nullptr};
            std::thread executor([&] {
                auto& manager = MutatorManager::Instance();
                Mutator* self = manager.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
                self->DoLeaveSaferegion();
                target.store(self, std::memory_order_release);
                while (!self->GetHandshakeState().has_operation()) { std::this_thread::yield(); }
                HandleSafepoint(ThreadLocal::GetThreadLocalData());
                (void)self->EnterSaferegion(false);
                manager.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
            });
            Mutator* other;
            while ((other = target.load(std::memory_order_acquire)) == nullptr) { std::this_thread::yield(); }
            Handshake::execute(&closure, other);
            executor.join();
        } else if (requestEntry == 1) {
            // The caller is a different executor. No test calls watermark
            // processing: execute -> try_process -> prepare must heal the slot.
            std::thread executor([&] { Handshake::execute(&closure, parked); });
            executor.join();
        } else {
            HandshakeOperation operation(&closure, parked);
            parked->GetHandshakeState().add_operation(&operation);
            HandleSafepoint(ThreadLocal::GetThreadLocalData());
        }
        const uintptr_t forwarding = untype(owner->find(to_zaddress_unsafe(reinterpret_cast<MAddress>(objects[0][0]))));
        std::fprintf(stderr,
            "K3_CLOSURE_ROOT_ASSERT entry=%d old=%#zx observed=%#zx forwarding=%#zx started=%d\n",
            requestEntry, before, closure.observed, forwarding, closure.started);
        // No preceding assertion masks this target invariant. The value is
        // read by the closure while the product handshake owns the target.
        GC_EXPECT_TRUE(closure.observed != before && closure.observed == forwarding && closure.started);
    } else {
        // The fixture flips the epoch directly, so publish the poll that the
        // real phase's DemandSuspensionForSync normally arms.
        ArmThreadPoll(ThreadLocal::GetThreadLocalData());
        parked->DoLeaveSaferegion();
    }
    const uintptr_t after = sret ? frames[6][2] : younger[2];
    const MAddress relocated = untype(owner->find(to_zaddress_unsafe(reinterpret_cast<MAddress>(objects[0][0]))));
    std::fprintf(stderr,
        "FRAME_ROOT_REMAP_ASSERT_EXECUTED startIP=%#zx before=%#zx after=%#zx relocated=%#zx root=frame-slot\n",
        startIP, before, after, relocated);
    if (sret) {
        const uintptr_t transitive = untype(owner->find(to_zaddress_unsafe(reinterpret_cast<MAddress>(objects[0][1]))));
        const bool covered = after == relocated && relocated != 0 && frames[8][2] == transitive && transitive != 0;
        const bool untouched = after == before && relocated == 0;
        const bool bounded = !parked->GetStackWatermark().IsDone();
        std::fprintf(stderr, "SRET_COVER_ASSERT_EXECUTED pointer=%d register=%d covered=%d untouched=%d bounded=%d\n",
                     hasPointer, registerPointer, covered, untouched, bounded);
        if (inplaceSret) {
            // The real phase exit heals the callee root. Its current address
            // overlaps an old forwarding key after in-place compaction.
            // Write that return value through sret before draining callers.
            const uintptr_t returned = frames[0][2];
            *reinterpret_cast<uintptr_t*>(outPointer(0)) = returned;
            parked->GetStackWatermark().finish_processing(nullptr);
            std::fprintf(stderr, "SRET_INPLACE_VALUE_ASSERT_EXECUTED returned=%#zx value=%#zx old_key=%#zx covered=%d\n",
                         returned, frames[6][2], reinterpret_cast<uintptr_t>(objects[0][0]), covered);
            GC_EXPECT_EQ(frames[6][2], returned);
            GC_EXPECT_EQ(returned, transitive);
        }
        GC_EXPECT_TRUE(hasPointer ? covered : untouched);
        GC_EXPECT_TRUE(bounded);
        // A callee writes its return value through sret after phase entry;
        // draining the remaining callers must preserve that current address.
        if (hasPointer && !inplaceSret) {
            *reinterpret_cast<uintptr_t*>(outPointer(0)) = transitive;
            parked->GetStackWatermark().finish_processing(nullptr);
            std::fprintf(stderr, "SRET_VALUE_ASSERT_EXECUTED value=%#zx expected=%#zx\n", frames[6][2], transitive);
            GC_EXPECT_EQ(frames[6][2], transitive);
        }
    } else {
        GC_EXPECT_EQ(after, relocated);
        GC_EXPECT_TRUE(relocated != 0 && relocated != reinterpret_cast<MAddress>(objects[0][0]));
    }
    (void)parked->EnterSaferegion(false);
    heap.young().pause_mark_start();
#else
    (void)owner;
    GC_EXPECT_TRUE(false);
#endif
}

GC_COMPONENT_OTHER_VM_TEST(SafepointHandshakeOrder, ReturnExposesFrameBeforeHandshake)
{
    CheckRelocateStartExitRemapsFrameRoot(false, true, false, false, 5);
}

GC_COMPONENT_OTHER_VM_TEST(SafepointHandshakeOrder, NativeExposesCallerAfterHandshake)
{
    CheckRelocateStartExitRemapsFrameRoot(false, true, false, false, 6);
}

GC_COMPONENT_OTHER_VM_TEST(SafepointHandshakeOrder, OrdinaryPollDoesNotExposeCaller)
{
    CheckRelocateStartExitRemapsFrameRoot(false, true, false, false, 7);
}

GC_COMPONENT_OTHER_VM_TEST(SafepointHandshakeOrder, N2CEntryDoesNotExposeCaller)
{
    CheckRelocateStartExitRemapsFrameRoot(false, true, false, false, 9);
}

// HotSpot stackWatermarkSet.cpp:163-171 and zGeneration.cpp:432-434.
GC_COMPONENT_OTHER_VM_TEST(SafepointHandshakeOrder, NonZOperationProcessesStackRoots)
{
    CheckRelocateStartExitRemapsFrameRoot(false, true, false, false, 3);
}

GC_COMPONENT_OTHER_VM_TEST(SafepointHandshakeOrder, ZOperationSkipsStackRoots)
{
    CheckRelocateStartExitRemapsFrameRoot(false, true, false, false, 4);
}

GC_COMPONENT_OTHER_VM_TEST(SafepointHandshakeOrder, TargetClosureReadsHealedRequesterRoot)
{
    CheckRelocateStartExitRemapsFrameRoot(false, true, false, false, 8);
}

// HotSpot handshake.cpp:316-330 and safepointMechanism.cpp:150-160.
GC_COMPONENT_OTHER_VM_TEST(SafepointHandshakeOrder, ExternalClosureReadsHealedStackRoot)
{
    CheckRelocateStartExitRemapsFrameRoot(false, true, false, false, 1);
}

GC_COMPONENT_OTHER_VM_TEST(SafepointHandshakeOrder, PollClosureReadsHealedStackRoot)
{
    CheckRelocateStartExitRemapsFrameRoot(false, true, false, false, 2);
}

GC_COMPONENT_OTHER_VM_TEST(SretWatermark, CoversTransitiveCallerBeforeWrite)
{
    CheckRelocateStartExitRemapsFrameRoot(true, true);
}

GC_COMPONENT_OTHER_VM_TEST(SretWatermark, UsesIncomingRegisterPointerMap)
{
    CheckRelocateStartExitRemapsFrameRoot(true, true, true);
}

GC_COMPONENT_OTHER_VM_TEST(SretWatermark, NoPointerKeepsLazyFrontier)
{
    CheckRelocateStartExitRemapsFrameRoot(true, false);
}

GC_COMPONENT_OTHER_VM_TEST(SretWatermark, PreservesCurrentSretAfterEpochFlip)
{
    CheckRelocateStartExitRemapsFrameRoot(true, true, false, true);
}

GC_COMPONENT_OTHER_VM_TEST(RelocateStartFrameRoot, WritesToAddressBeforeConcurrentRelocate)
{
    CheckRelocateStartExitRemapsFrameRoot();
}

#if defined(__x86_64__) && defined(__linux__)
extern "C" {
struct CJThread;
typedef uintptr_t* (*GrowTlsHook)();
#ifndef ScheduleGetTlsHookRegister
int CJ_ScheduleGetTlsHookRegister(GrowTlsHook func);
#endif
uintptr_t MRT_GetThreadLocalData();
#ifndef CJThreadNew
void* CJ_CJThreadNew(void* schedule, const void* attr, void* (*func)(void*, unsigned int), const void* arg,
    unsigned int argSize, int createSource, uintptr_t rootColor);
void CJ_CJThreadAttrInit(struct CJThreadAttr* attr);
void CJ_CJThreadAttrStackSizeSet(struct CJThreadAttr* attr, unsigned int size);
void* CJ_CJThreadStackAddrGetByCJThrd(struct CJThread* cjthread);
void* CJ_CJThreadStackBaseAddrGetByCJThrd(struct CJThread* cjthread);
size_t CJ_CJThreadStackSizeGetByCJThrd(struct CJThread* cjthread);
#endif
intptr_t MRT_StackGrow(intptr_t frameBase, uint32_t adjustedSize, void* ip);
void MRT_FreeOldStack(intptr_t offset);
}

struct GrowCopyObserved {
    intptr_t offset;
    uintptr_t before;
    uintptr_t oldAfter;
    uintptr_t copied;
    uintptr_t slot;
    uintptr_t sp;
    uintptr_t base;
    uintptr_t baseAfter;
    size_t sizeBefore;
    size_t sizeAfter;
    uintptr_t watermark;
    uintptr_t publishedFA;
    uintptr_t publishedSP;
    uintptr_t publishedAnchor;
    uintptr_t oldFA;
    uintptr_t oldSP;
    bool done;
};

static GrowCopyObserved g_growCopy;
static Mutator* g_growMutator;
static struct CJThread* g_growThread;
static BaseObject* g_growObject;
static ucontext_t g_growBack;

static void* GrowCopyUnused(void*, unsigned int)
{
    return nullptr;
}

static void GrowCopyBody();
extern "C" void GrowCopyEntry()
{
    GrowCopyBody();
}

static void GrowCopyBody()
{
    ThreadLocal::SetThreadType(ThreadType::CJ_PROCESSOR);
    (void)CJ_ScheduleGetTlsHookRegister(reinterpret_cast<GrowTlsHook>(MRT_GetThreadLocalData));
    ThreadLocal::SetCJThread(g_growThread);
    ThreadLocal::SetMutator(g_growMutator);
    g_growMutator->InitStackInfo(ThreadLocal::GetThreadLocalData());
    g_growMutator->SetManagedContext(true);
    InitializeFrameRootMap();
    const uintptr_t startIP = reinterpret_cast<uintptr_t>(frameRootMapImage.pc);
    uintptr_t younger[8] = {};
    uintptr_t caller[8] = {};
    younger[2] = reinterpret_cast<uintptr_t>(g_growObject);
    younger[4] = reinterpret_cast<uintptr_t>(&caller[4]);
    younger[5] = startIP + 16;
    auto& context = g_growMutator->GetUnwindContext();
    context.frameInfo.mFrame.SetIP(reinterpret_cast<const uint32_t*>(startIP + FRAME_TOP_PC_OFFSET));
    context.frameInfo.mFrame.SetFA(reinterpret_cast<FrameAddress*>(&younger[4]));
    context.frameInfo.mFrame.SetSP(reinterpret_cast<uintptr_t>(&younger[0]));
    context.anchorFA = nullptr;
    context.SetUnwindContextStatus(UnwindContextStatus::RISKY);
    uintptr_t sp = 0;
    asm volatile("mov %%rsp, %0" : "=r"(sp));
    g_growCopy.sp = sp;
    g_growCopy.base = g_growMutator->GetStackBaseAddr();
    g_growCopy.slot = reinterpret_cast<uintptr_t>(&younger[2]);
    g_growCopy.before = younger[2];
    g_growCopy.oldFA = reinterpret_cast<uintptr_t>(context.frameInfo.mFrame.GetFA());
    g_growCopy.oldSP = context.frameInfo.mFrame.GetSP();
    g_growCopy.sizeBefore = g_growMutator->GetStackSize();
    const intptr_t offset = MRT_StackGrow(0, 0, nullptr);
    g_growCopy.sizeAfter = g_growMutator->GetStackSize();
    g_growCopy.baseAfter = g_growMutator->GetStackBaseAddr();
    g_growCopy.offset = offset;
    g_growCopy.publishedFA = reinterpret_cast<uintptr_t>(context.frameInfo.mFrame.GetFA());
    g_growCopy.publishedSP = context.frameInfo.mFrame.GetSP();
    g_growCopy.publishedAnchor = reinterpret_cast<uintptr_t>(context.anchorFA);
    g_growCopy.oldAfter = younger[2];
    g_growCopy.copied = *reinterpret_cast<uintptr_t*>(
        static_cast<uintptr_t>(static_cast<intptr_t>(g_growCopy.slot) + offset));
    g_growCopy.watermark = g_growMutator->GetStackWatermark().watermark();
    g_growCopy.done = g_growMutator->GetStackWatermark().IsDone();
}

class GrowCopyRuntime final : public Runtime {
public:
    explicit GrowCopyRuntime(size_t heapUnits, size_t coStackKiB = 1024)
    {
        CreateStandaloneHeap(heapUnits);
        runtime = this;
        mutatorManager = &manager;
        concurrencyModel = &concurrency;
        concurrency.Init(ConcurrencyParam{1024, coStackKiB, 1});
        VMThread::create();
    }
    ~GrowCopyRuntime() override
    {
        Heap::GetHeap().StopGCWork();
        VMThread::wait_for_vm_thread_exit();
        runtime = nullptr;
    }
    RuntimeParam GetRuntimeParam() const override { return RuntimeParam{}; }
    void SetGCThreshold(uint64_t) override {}
private:
    MutatorManager manager;
    CJThreadModel concurrency;
};


#if !defined(__OHOS__) && !defined(__ANDROID__)
extern "C" {
int CJThreadTryStackGrow(size_t, intptr_t*);
bool CJThreadStackSizeForLow(size_t, uintptr_t, uintptr_t, size_t, size_t*);
void CJ_CJThreadFree(struct CJThread*, bool);
void* CJ_CJThreadStackGuardGet(void);
uintptr_t CJ_CJThreadStackReversedGet(void);
bool CJ_CJThreadIsStackGuardAddress(const void* addr);
void CJ_CJThreadStackGuardExpand(void);
void CJ_CJThreadStackGuardRecover(void);
}

static void ExpectStackPermission(uintptr_t address, const char* expected)
{
    FILE* f = std::fopen("/proc/self/maps", "r");
    GC_EXPECT_TRUE(f != nullptr);
    bool found = false; char line[512];
    while (std::fgets(line, sizeof(line), f)) {
        unsigned long low, high; char perm[5];
        if (std::sscanf(line, "%lx-%lx %4s", &low, &high, perm) == 3 && low <= address && address < high) {
            GC_EXPECT_TRUE(std::strncmp(perm, expected, 3) == 0);
            found = true; break;
        }
    }
    std::fclose(f); GC_EXPECT_TRUE(found);
}

// Record only this reservation, not an inventory of the process or machine.
static void DumpStackReservation(const char* phase, uintptr_t base)
{
    const uintptr_t low = base - 1024UL*1024*1024 - getpagesize();
    FILE* f = std::fopen("/proc/self/smaps", "r");
    GC_EXPECT_TRUE(f != nullptr);
    char line[512]; bool selected = false; size_t maps = 0, rss = 0, bytes = 0;
    while (std::fgets(line, sizeof(line), f)) {
        unsigned long a, b; char perm[5];
        if (std::sscanf(line, "%lx-%lx %4s", &a, &b, perm) == 3) {
            selected = a < base && b > low;
            if (selected) { ++maps; bytes += std::min<uintptr_t>(b,base)-std::max<uintptr_t>(a,low);
                std::fprintf(stderr, "STABLE_MAP %s %s", phase, line); }
        } else if (selected) {
            size_t kb;
            if (std::sscanf(line, "Rss: %zu kB", &kb) == 1) rss += kb;
        }
    }
    std::fclose(f);
    std::fprintf(stderr, "STABLE_COST %s reservation_bytes=%zu overlapping_vmas=%zu vma_rss_kib=%zu\n",phase,bytes,maps,rss);
}

GC_COMPONENT_OTHER_VM_TEST(StableStack, PermissionFailureKeepsOldCapacity)
{
    GrowCopyRuntime runtime(8);
    (void)CJ_ScheduleGetTlsHookRegister(reinterpret_cast<GrowTlsHook>(MRT_GetThreadLocalData));
    auto* tls = ThreadLocal::GetThreadLocalData();
    auto* saved = tls->cjthread;
    void* scheduler = runtime.GetConcurrencyModel().GetThreadScheduler();
    auto* t = reinterpret_cast<struct CJThread*>(CJ_CJThreadNew(scheduler, nullptr, GrowCopyUnused,
                                     nullptr, 0, CJTHREAD_CREATE_SOURCE_DEFAULT, 0));
    GC_EXPECT_TRUE(t != nullptr);
    const size_t initial = CJ_CJThreadStackSizeGetByCJThrd(t);
    auto* top = static_cast<char*>(CJ_CJThreadStackAddrGetByCJThrd(t));
    auto* base = static_cast<char*>(CJ_CJThreadStackBaseAddrGetByCJThrd(t));
    const uintptr_t denied = reinterpret_cast<uintptr_t>(top) - initial;
    // One kernel permission call fails deterministically, without exhausting VA
    // or replacing any product function. Rollback PROT_NONE remains permitted.
    sock_filter ins[] = {
      BPF_STMT(BPF_LD|BPF_W|BPF_ABS, offsetof(seccomp_data,nr)),
      BPF_JUMP(BPF_JMP|BPF_JEQ|BPF_K, SYS_mprotect, 0, 7),
      BPF_STMT(BPF_LD|BPF_W|BPF_ABS, offsetof(seccomp_data,args[0])),
      BPF_JUMP(BPF_JMP|BPF_JEQ|BPF_K, static_cast<uint32_t>(denied), 0, 5),
      BPF_STMT(BPF_LD|BPF_W|BPF_ABS, offsetof(seccomp_data,args[0])+4),
      BPF_JUMP(BPF_JMP|BPF_JEQ|BPF_K, static_cast<uint32_t>(denied>>32), 0, 3),
      BPF_STMT(BPF_LD|BPF_W|BPF_ABS, offsetof(seccomp_data,args[2])),
      BPF_JUMP(BPF_JMP|BPF_JEQ|BPF_K, PROT_READ|PROT_WRITE, 0, 1),
      BPF_STMT(BPF_RET|BPF_K, SECCOMP_RET_ERRNO|EPERM),
      BPF_STMT(BPF_RET|BPF_K, SECCOMP_RET_ALLOW)
    };
    sock_fprog filter{static_cast<unsigned short>(sizeof(ins)/sizeof(ins[0])), ins};
    GC_EXPECT_EQ(prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0), 0);
    GC_EXPECT_EQ(prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &filter), 0);
    ThreadLocal::SetCJThread(t);
    top[0] = 45; base[-64] = 47;
    intptr_t delta = 99; errno = 0;
    const int result = CJThreadTryStackGrow(initial*2, &delta);
    const int failure = errno;
    GC_EXPECT_EQ(result, -1); GC_EXPECT_EQ(failure, EPERM);
    GC_EXPECT_EQ(delta, intptr_t{0});
    GC_EXPECT_TRUE(CJ_CJThreadStackAddrGetByCJThrd(t) == top);
    GC_EXPECT_TRUE(CJ_CJThreadStackBaseAddrGetByCJThrd(t) == base);
    GC_EXPECT_EQ(CJ_CJThreadStackSizeGetByCJThrd(t), initial);
    GC_EXPECT_EQ(top[0], 45); GC_EXPECT_EQ(base[-64], 47);
    ExpectStackPermission(denied, "---");
    ExpectStackPermission(reinterpret_cast<uintptr_t>(top), "rw-");
    DumpStackReservation("permission-failure",reinterpret_cast<uintptr_t>(base));
    ThreadLocal::SetCJThread(saved);
    CJ_CJThreadFree(t, false);
    std::fprintf(stderr,"STABLE_PERMISSION_FAILURE rc=%d errno=%d unchanged=%zu\n",result,failure,initial);
}

GC_COMPONENT_OTHER_VM_TEST(StableStack, BoundedSizing)
{
    constexpr size_t mib = 1024 * 1024;
    constexpr uintptr_t base = uintptr_t{8} * 1024 * mib;
    size_t size = 123;
    GC_EXPECT_TRUE(CJThreadStackSizeForLow(768*mib, base, base-800*mib, 0, &size));
    GC_EXPECT_EQ(size, 1024*mib);
    GC_EXPECT_TRUE(CJThreadStackSizeForLow(768*mib, base, base-1024*mib, 0, &size));
    GC_EXPECT_EQ(size, 1024*mib);
    // Exact guard-boundary hit (prologues branch on sp <= guard, so depth + reserved == current):
    // must still double by at least one step instead of returning current unchanged.
    GC_EXPECT_TRUE(CJThreadStackSizeForLow(256*1024, base, base-(256*1024-8192), 8192, &size));
    GC_EXPECT_EQ(size, 512*1024);
    GC_EXPECT_TRUE(CJThreadStackSizeForLow(64*1024, base, base-(64*1024-8192), 8192, &size));
    GC_EXPECT_EQ(size, 128*1024);
    GC_EXPECT_TRUE(CJThreadStackSizeForLow(768*mib, base, base-768*mib, 0, &size));
    GC_EXPECT_EQ(size, 1024*mib);
    GC_EXPECT_TRUE(CJThreadStackSizeForLow(1024*mib, base, base-1024*mib, 0, &size));
    GC_EXPECT_EQ(size, 1024*mib);
    GC_EXPECT_TRUE(!CJThreadStackSizeForLow(768*mib, base, base-1024*mib-1, 0, &size));
    GC_EXPECT_TRUE(!CJThreadStackSizeForLow(0, base, base-1, 0, &size));
    GC_EXPECT_TRUE(!CJThreadStackSizeForLow(64*1024, base, 0, 0, &size));
    GC_EXPECT_TRUE(!CJThreadStackSizeForLow(64*1024, base, base, 0, &size));
    GC_EXPECT_TRUE(!CJThreadStackSizeForLow(64*1024, base, base+1, 0, &size));
    GC_EXPECT_TRUE(!CJThreadStackSizeForLow(64*1024, base, 1, SIZE_MAX, &size));
    GC_EXPECT_TRUE(!CJThreadStackSizeForLow(SIZE_MAX, base, base-1, 0, &size));
    std::fprintf(stderr, "STABLE_SIZING max/max+1/768->800->1024/low/overflow executed\n");
}

// This test uses the scheduler's real allocation, permission, cache and release
// paths. The carrier is inactive; it never substitutes a fabricated stack for a
// running mutator. The independent StackGrowCopy tests exercise GC publication.
GC_COMPONENT_OTHER_VM_TEST(StableStack, CapacityGuardCacheAndRelease)
{
    GrowCopyRuntime runtime(8);
    auto* tls = ThreadLocal::GetThreadLocalData();
    (void)CJ_ScheduleGetTlsHookRegister(reinterpret_cast<GrowTlsHook>(MRT_GetThreadLocalData));
    void* scheduler = runtime.GetConcurrencyModel().GetThreadScheduler();
    auto* savedThread = tls->cjthread;
    auto* savedMutator = ThreadLocal::GetMutator();
    auto* thread = reinterpret_cast<struct CJThread*>(
        CJ_CJThreadNew(scheduler, nullptr, GrowCopyUnused, nullptr, 0, CJTHREAD_CREATE_SOURCE_DEFAULT, 0));
    GC_EXPECT_TRUE(thread != nullptr);
    const size_t initial = CJ_CJThreadStackSizeGetByCJThrd(thread);
    auto* base = static_cast<char*>(CJ_CJThreadStackBaseAddrGetByCJThrd(thread));
    auto* top = static_cast<char*>(CJ_CJThreadStackAddrGetByCJThrd(thread));
    GC_EXPECT_TRUE(initial < 2*1024*1024);
    ExpectStackPermission(reinterpret_cast<uintptr_t>(top)-1, "---");
    DumpStackReservation("initial",reinterpret_cast<uintptr_t>(base));
    ThreadLocal::SetCJThread(thread);
    top[0] = 37;
    base[-64] = 41;
    intptr_t delta = 99;
    GC_EXPECT_EQ(CJThreadTryStackGrow(initial*2, &delta), 1);
    GC_EXPECT_EQ(delta, intptr_t{0});
    GC_EXPECT_TRUE(CJ_CJThreadStackBaseAddrGetByCJThrd(thread) == base);
    GC_EXPECT_EQ(CJ_CJThreadStackSizeGetByCJThrd(thread), initial*2);
    GC_EXPECT_EQ(top[0], 37);
    GC_EXPECT_EQ(base[-64], 41);
    auto* grown = static_cast<char*>(CJ_CJThreadStackAddrGetByCJThrd(thread));
    grown[0] = 43;
    ExpectStackPermission(reinterpret_cast<uintptr_t>(grown)-1, "---");
    ExpectStackPermission(reinterpret_cast<uintptr_t>(grown), "rw-");
    DumpStackReservation("grown",reinterpret_cast<uintptr_t>(base));
    GC_EXPECT_EQ(CJThreadTryStackGrow(SIZE_MAX, &delta), -1);
    GC_EXPECT_TRUE(CJ_CJThreadStackAddrGetByCJThrd(thread) == grown);
    GC_EXPECT_EQ(CJ_CJThreadStackSizeGetByCJThrd(thread), initial*2);
    ThreadLocal::SetCJThread(reinterpret_cast<struct CJThread*>(savedThread));
    ThreadLocal::SetMutator(savedMutator);
    // A foreign thread uses the ordinary cross-scheduler cache path. Its
    // scheduler owns an OS stack, and must never acquire a growable reservation.
    std::thread returning([&] {
        CJThreadModel foreign;
        foreign.Init(ConcurrencyParam{1024, 1024, 1}, SCHEDULE_FOREIGN_THREAD);
        CJ_CJThreadFree(thread, true);
    });
    returning.join();
    // Force the public CJThreadNew GLOBAL_BUF selection without starting it.
    ThreadLocal::SetCJThread(nullptr);
    auto* reused = reinterpret_cast<struct CJThread*>(
        CJ_CJThreadNew(scheduler, nullptr, GrowCopyUnused, nullptr, 0, CJTHREAD_CREATE_SOURCE_DEFAULT, 0));
    GC_EXPECT_TRUE(reused == thread);
    GC_EXPECT_TRUE(CJ_CJThreadStackBaseAddrGetByCJThrd(reused) == base);
    GC_EXPECT_TRUE(CJ_CJThreadStackAddrGetByCJThrd(reused) == top);
    GC_EXPECT_EQ(CJ_CJThreadStackSizeGetByCJThrd(reused), initial);
    ExpectStackPermission(reinterpret_cast<uintptr_t>(grown), "---");
    ExpectStackPermission(reinterpret_cast<uintptr_t>(top), "rw-");
    DumpStackReservation("reused",reinterpret_cast<uintptr_t>(base));
    unsigned char resident = 0;
    GC_EXPECT_EQ(mincore(grown, getpagesize(), &resident), 0); // reserved, not released
    CJ_CJThreadFree(reused, false);
    errno = 0;
    GC_EXPECT_EQ(mincore(top, getpagesize(), &resident), -1);
    GC_EXPECT_EQ(errno, ENOMEM);
    ThreadLocal::SetCJThread(reinterpret_cast<struct CJThread*>(savedThread));
    ThreadLocal::SetMutator(savedMutator);
    std::fprintf(stderr, "STABLE_CAPACITY_CACHE_RELEASE initial=%zu grown=%zu base=%p reused=%p\n",
                 initial, initial*2, base, reused);
}

static void ReturnCarrierToGlobalFreelist(struct CJThread* thread)
{
    std::thread returning([thread] {
        CJThreadModel foreign;
        foreign.Init(ConcurrencyParam{1024, 1024, 1}, SCHEDULE_FOREIGN_THREAD);
        CJ_CJThreadFree(thread, true);
    });
    returning.join();
}

// The OTHER_VM child must fail even if the caller ignores the syscall result.
// Classic BPF loads 32 bits at a time. Compare the high words first so the
// half-open interval also works when the stack crosses a 4 GiB boundary.
static void ForbidRetainedStackSyscalls(uintptr_t grownAddr, uintptr_t stackBaseAddr)
{
    constexpr uint32_t addrLow = offsetof(seccomp_data, args[0]);
    constexpr uint32_t addrHigh = addrLow + sizeof(uint32_t); // Linux x86_64
    sock_filter ins[] = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, nr)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_mprotect, 2, 0),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_madvise, 1, 0),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),

        // Allow addresses below grownAddr.
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, addrHigh),
        BPF_JUMP(BPF_JMP | BPF_JGT | BPF_K, static_cast<uint32_t>(grownAddr >> 32), 4, 0),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, static_cast<uint32_t>(grownAddr >> 32), 0, 2),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, addrLow),
        BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, static_cast<uint32_t>(grownAddr), 1, 0),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),

        // Allow addresses at or above stackBaseAddr. Kill on everything inside.
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, addrHigh),
        BPF_JUMP(BPF_JMP | BPF_JGT | BPF_K, static_cast<uint32_t>(stackBaseAddr >> 32), 3, 0),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, static_cast<uint32_t>(stackBaseAddr >> 32), 0, 3),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, addrLow),
        BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, static_cast<uint32_t>(stackBaseAddr), 0, 1),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
    };
    sock_fprog filter{static_cast<unsigned short>(sizeof(ins) / sizeof(ins[0])), ins};
    GC_EXPECT_EQ(prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0), 0);
    GC_EXPECT_EQ(prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &filter), 0);
}

// Default Linux x86_64 coStackSize is 128 KiB; growing once to 256 KiB stays
// within the retain cap so carrier reuse skips mprotect/madvise and keeps the
// committed pages resident.
GC_COMPONENT_OTHER_VM_TEST(StableStack, RetainsGrownStackUpToCap)
{
    constexpr size_t kInitialKiB = 128;
    constexpr size_t kRetainCap = 256 * 1024;
    GC_EXPECT_EQ(unsetenv("MRT_STACK_CHECK"), 0);

    GrowCopyRuntime runtime(8, kInitialKiB);
    auto* tls = ThreadLocal::GetThreadLocalData();
    (void)CJ_ScheduleGetTlsHookRegister(reinterpret_cast<GrowTlsHook>(MRT_GetThreadLocalData));
    void* scheduler = runtime.GetConcurrencyModel().GetThreadScheduler();
    auto* savedThread = tls->cjthread;
    auto* savedMutator = ThreadLocal::GetMutator();
    auto* savedProtect = tls->protectAddr;

    auto* thread = reinterpret_cast<struct CJThread*>(
        CJ_CJThreadNew(scheduler, nullptr, GrowCopyUnused, nullptr, 0, CJTHREAD_CREATE_SOURCE_DEFAULT, 0));
    GC_EXPECT_TRUE(thread != nullptr);
    const size_t initial = CJ_CJThreadStackSizeGetByCJThrd(thread);
    GC_EXPECT_EQ(initial, kInitialKiB * 1024);
    auto* base = static_cast<char*>(CJ_CJThreadStackBaseAddrGetByCJThrd(thread));
    auto* top = static_cast<char*>(CJ_CJThreadStackAddrGetByCJThrd(thread));

    ThreadLocal::SetCJThread(thread);
    intptr_t delta = 99;
    GC_EXPECT_EQ(CJThreadTryStackGrow(kRetainCap, &delta), 1);
    GC_EXPECT_EQ(delta, intptr_t{0});
    GC_EXPECT_EQ(CJ_CJThreadStackSizeGetByCJThrd(thread), kRetainCap);
    auto* grown = static_cast<char*>(CJ_CJThreadStackAddrGetByCJThrd(thread));
    GC_EXPECT_TRUE(grown == top - (kRetainCap - initial));
    grown[0] = 0x5A;
    // Write a non-zero sentinel at the entry return slot to verify reuse resets it.
    *reinterpret_cast<uint64_t*>(base - sizeof(uint64_t)) = 0xDEADBEEFCAFEBABEULL;
    ExpectStackPermission(reinterpret_cast<uintptr_t>(grown) - 1, "---");
    ExpectStackPermission(reinterpret_cast<uintptr_t>(grown), "rw-");

    ForbidRetainedStackSyscalls(reinterpret_cast<uintptr_t>(grown), reinterpret_cast<uintptr_t>(base));

    ThreadLocal::SetCJThread(reinterpret_cast<struct CJThread*>(savedThread));
    ThreadLocal::SetMutator(savedMutator);
    ReturnCarrierToGlobalFreelist(thread);

    ThreadLocal::SetCJThread(nullptr);
    auto* reused = reinterpret_cast<struct CJThread*>(
        CJ_CJThreadNew(scheduler, nullptr, GrowCopyUnused, nullptr, 0, CJTHREAD_CREATE_SOURCE_DEFAULT, 0));
    GC_EXPECT_TRUE(reused == thread);
    GC_EXPECT_EQ(CJ_CJThreadStackSizeGetByCJThrd(reused), kRetainCap);
    GC_EXPECT_TRUE(CJ_CJThreadStackAddrGetByCJThrd(reused) == grown);
    GC_EXPECT_TRUE(CJ_CJThreadStackBaseAddrGetByCJThrd(reused) == base);
    GC_EXPECT_EQ(*reinterpret_cast<uint64_t*>(base - sizeof(uint64_t)), uint64_t{0});

    ThreadLocal::SetCJThread(reused);
    const uintptr_t reserved = CJ_CJThreadStackReversedGet();
    GC_EXPECT_TRUE(CJ_CJThreadStackGuardGet() == grown + reserved);
    GC_EXPECT_TRUE(!CJ_CJThreadIsStackGuardAddress(grown - 1));
    ExpectStackPermission(reinterpret_cast<uintptr_t>(grown) - 1, "---");
    ExpectStackPermission(reinterpret_cast<uintptr_t>(grown), "rw-");

    unsigned char resident = 0;
    GC_EXPECT_EQ(mincore(grown, getpagesize(), &resident), 0);
    GC_EXPECT_EQ(static_cast<int>(resident & 1), 1);

    // Already at 256 KiB: requesting 256 KiB does not trigger regrowth.
    delta = 99;
    GC_EXPECT_EQ(CJThreadTryStackGrow(kRetainCap, &delta), 0);
    GC_EXPECT_EQ(delta, intptr_t{0});
    GC_EXPECT_EQ(CJ_CJThreadStackSizeGetByCJThrd(reused), kRetainCap);

    ThreadLocal::SetCJThread(reinterpret_cast<struct CJThread*>(savedThread));
    ThreadLocal::SetMutator(savedMutator);
    tls->protectAddr = savedProtect;
    CJ_CJThreadFree(reused, false);
    std::fprintf(stderr, "STABLE_RETAIN_UP_TO_CAP initial=%zu retained=%zu reused=%p\n",
                 initial, kRetainCap, reused);
}

// With stackProtect enabled and 64 KiB initial size:
// - 64 -> 128 KiB is retained intact across reuse;
// - 128 -> 512 KiB trims only the excess above 256 KiB, keeping 256 KiB
//   resident and relocating protectAddr + stackGuard to the 256 KiB boundary.
GC_COMPONENT_OTHER_VM_TEST(StableStack, ShrinksAboveCapToRetainLimitWithProtect)
{
    constexpr size_t kInitialKiB = 64;
    constexpr size_t kMidSize = 128 * 1024;
    constexpr size_t kRetainCap = 256 * 1024;
    constexpr size_t kOversize = 512 * 1024;
    GC_EXPECT_EQ(setenv("MRT_STACK_CHECK", "1", 1), 0);

    GrowCopyRuntime runtime(8, kInitialKiB);
    auto* tls = ThreadLocal::GetThreadLocalData();
    (void)CJ_ScheduleGetTlsHookRegister(reinterpret_cast<GrowTlsHook>(MRT_GetThreadLocalData));
    void* scheduler = runtime.GetConcurrencyModel().GetThreadScheduler();
    auto* savedThread = tls->cjthread;
    auto* savedMutator = ThreadLocal::GetMutator();
    auto* savedProtect = tls->protectAddr;
    const size_t page = static_cast<size_t>(getpagesize());

    auto* thread = reinterpret_cast<struct CJThread*>(
        CJ_CJThreadNew(scheduler, nullptr, GrowCopyUnused, nullptr, 0, CJTHREAD_CREATE_SOURCE_DEFAULT, 0));
    GC_EXPECT_TRUE(thread != nullptr);
    const size_t initial = CJ_CJThreadStackSizeGetByCJThrd(thread);
    GC_EXPECT_EQ(initial, kInitialKiB * 1024);
    auto* base = static_cast<char*>(CJ_CJThreadStackBaseAddrGetByCJThrd(thread));
    auto* initialTop = static_cast<char*>(CJ_CJThreadStackAddrGetByCJThrd(thread));
    const uintptr_t reserved = CJ_CJThreadStackReversedGet();

    // Phase 1: 64 KiB -> 128 KiB (<= 256 KiB) must be retained across reuse.
    ThreadLocal::SetCJThread(thread);
    intptr_t delta = 99;
    GC_EXPECT_EQ(CJThreadTryStackGrow(kMidSize, &delta), 1);
    auto* midTop = static_cast<char*>(CJ_CJThreadStackAddrGetByCJThrd(thread));
    GC_EXPECT_TRUE(midTop == initialTop - (kMidSize - initial));
    midTop[0] = 0x33;

    ThreadLocal::SetCJThread(reinterpret_cast<struct CJThread*>(savedThread));
    ThreadLocal::SetMutator(savedMutator);
    ReturnCarrierToGlobalFreelist(thread);

    ThreadLocal::SetCJThread(nullptr);
    auto* reusedMid = reinterpret_cast<struct CJThread*>(
        CJ_CJThreadNew(scheduler, nullptr, GrowCopyUnused, nullptr, 0, CJTHREAD_CREATE_SOURCE_DEFAULT, 0));
    GC_EXPECT_TRUE(reusedMid == thread);
    GC_EXPECT_EQ(CJ_CJThreadStackSizeGetByCJThrd(reusedMid), kMidSize);
    GC_EXPECT_TRUE(CJ_CJThreadStackAddrGetByCJThrd(reusedMid) == midTop);
    ThreadLocal::SetCJThread(reusedMid);
    GC_EXPECT_TRUE(CJ_CJThreadStackGuardGet() == midTop + reserved);
    GC_EXPECT_TRUE(CJ_CJThreadIsStackGuardAddress(midTop - 1));
    GC_EXPECT_TRUE(!CJ_CJThreadIsStackGuardAddress(midTop));
    ExpectStackPermission(reinterpret_cast<uintptr_t>(midTop) - 1, "---");
    ExpectStackPermission(reinterpret_cast<uintptr_t>(midTop), "rw-");

    // Phase 2: 128 KiB -> 512 KiB (> 256 KiB) must trim to 256 KiB on reuse.
    GC_EXPECT_EQ(CJThreadTryStackGrow(kOversize, &delta), 1);
    GC_EXPECT_EQ(CJ_CJThreadStackSizeGetByCJThrd(reusedMid), kOversize);
    auto* oversizeTop = static_cast<char*>(CJ_CJThreadStackAddrGetByCJThrd(reusedMid));
    auto* expectedCapTop = initialTop - (kRetainCap - initial);
    oversizeTop[0] = 0x77;
    expectedCapTop[0] = 0x88;

    ThreadLocal::SetCJThread(reinterpret_cast<struct CJThread*>(savedThread));
    ThreadLocal::SetMutator(savedMutator);
    ReturnCarrierToGlobalFreelist(reusedMid);

    ThreadLocal::SetCJThread(nullptr);
    auto* reusedCap = reinterpret_cast<struct CJThread*>(
        CJ_CJThreadNew(scheduler, nullptr, GrowCopyUnused, nullptr, 0, CJTHREAD_CREATE_SOURCE_DEFAULT, 0));
    GC_EXPECT_TRUE(reusedCap == thread);
    GC_EXPECT_EQ(CJ_CJThreadStackSizeGetByCJThrd(reusedCap), kRetainCap);
    GC_EXPECT_TRUE(CJ_CJThreadStackAddrGetByCJThrd(reusedCap) == expectedCapTop);
    GC_EXPECT_TRUE(CJ_CJThreadStackBaseAddrGetByCJThrd(reusedCap) == base);

    ThreadLocal::SetCJThread(reusedCap);
    GC_EXPECT_TRUE(CJ_CJThreadStackGuardGet() == expectedCapTop + reserved);
    GC_EXPECT_TRUE(CJ_CJThreadIsStackGuardAddress(expectedCapTop - 1));
    GC_EXPECT_TRUE(CJ_CJThreadIsStackGuardAddress(expectedCapTop - page));
    GC_EXPECT_TRUE(!CJ_CJThreadIsStackGuardAddress(expectedCapTop));
    GC_EXPECT_TRUE(!CJ_CJThreadIsStackGuardAddress(oversizeTop));
    ExpectStackPermission(reinterpret_cast<uintptr_t>(oversizeTop), "---");
    ExpectStackPermission(reinterpret_cast<uintptr_t>(expectedCapTop) - 1, "---");
    ExpectStackPermission(reinterpret_cast<uintptr_t>(expectedCapTop), "rw-");

    unsigned char trimmedRes = 1;
    unsigned char keptRes = 0;
    GC_EXPECT_EQ(mincore(oversizeTop, page, &trimmedRes), 0);
    GC_EXPECT_EQ(static_cast<int>(trimmedRes & 1), 0);
    GC_EXPECT_EQ(mincore(expectedCapTop, page, &keptRes), 0);
    GC_EXPECT_EQ(static_cast<int>(keptRes & 1), 1);

    // Guard expand/recover must operate on the relocated 256 KiB protect page.
    CJ_CJThreadStackGuardExpand();
    GC_EXPECT_TRUE(CJ_CJThreadStackGuardGet() == expectedCapTop);
    ExpectStackPermission(reinterpret_cast<uintptr_t>(expectedCapTop) - 1, "rw-");
    CJ_CJThreadStackGuardRecover();
    GC_EXPECT_TRUE(CJ_CJThreadStackGuardGet() == expectedCapTop + reserved);
    ExpectStackPermission(reinterpret_cast<uintptr_t>(expectedCapTop) - 1, "---");

    // Phase 3: Reusing the trimmed 256 KiB carrier stays at 256 KiB.
    ThreadLocal::SetCJThread(reinterpret_cast<struct CJThread*>(savedThread));
    ThreadLocal::SetMutator(savedMutator);
    ReturnCarrierToGlobalFreelist(reusedCap);

    ThreadLocal::SetCJThread(nullptr);
    auto* reusedAgain = reinterpret_cast<struct CJThread*>(
        CJ_CJThreadNew(scheduler, nullptr, GrowCopyUnused, nullptr, 0, CJTHREAD_CREATE_SOURCE_DEFAULT, 0));
    GC_EXPECT_TRUE(reusedAgain == thread);
    GC_EXPECT_EQ(CJ_CJThreadStackSizeGetByCJThrd(reusedAgain), kRetainCap);
    GC_EXPECT_TRUE(CJ_CJThreadStackAddrGetByCJThrd(reusedAgain) == expectedCapTop);

    ThreadLocal::SetCJThread(reinterpret_cast<struct CJThread*>(savedThread));
    ThreadLocal::SetMutator(savedMutator);
    tls->protectAddr = savedProtect;
    CJ_CJThreadFree(reusedAgain, false);
    std::fprintf(stderr, "STABLE_SHRINK_TO_CAP initial=%zu mid=%zu oversize=%zu retained=%zu\n",
                 initial, kMidSize, kOversize, kRetainCap);
}
#endif

static void CheckGrowCopiesHealedFrameRoot(bool checkPublishedAnchor = false, bool checkReleased = false)
{
    GrowCopyRuntime runtime(8);
    ThreadLocal::SetThreadType(ThreadType::FP_THREAD);
    ZStat::Initialize();
    auto& heap = Heap::GetHeap();
    auto& generation = heap.old();
    GenerationSequenceFixture::Advance(generation);
    if (heap.young().Workers() == nullptr) {
        MapleRuntime::GcUnit::InitializeGenerationWorkers(heap.young(), 1);
    }
    heap.young().Workers()->set_active_workers(1);
    if (generation.Workers() == nullptr) {
        MapleRuntime::GcUnit::InitializeGenerationWorkers(generation, 1);
    }
    generation.Workers()->set_active_workers(1);
    alignas(TypeInfo) static unsigned char storage[sizeof(TypeInfo)]{};
    auto* type = reinterpret_cast<TypeInfo*>(storage);
    type->SetType(TypeKind::TYPE_KIND_CLASS);
    type->SetInstanceSize(16);
    type->SetAlign(8);
    GCTib tib{};
    tib.tag = SIGN_BIT;
    type->SetGCTib(tib);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(reinterpret_cast<uintptr_t>(storage), sizeof(storage));
    ZAllocationFlags flags;
    flags.set_non_blocking();
    ZRelocationSetSelector selector(0.0);
    ZPage* pages[2];
    BaseObject* objects[2][2];
    for (size_t i = 0; i < 2; ++i) {
        pages[i] = Heap::alloc_page(ZPageSizeSmall, ZPageType::small, PageAge::old, flags);
        GC_EXPECT_TRUE(pages[i] != nullptr);
        for (size_t j = 0; j < 2; ++j) {
            objects[i][j] = reinterpret_cast<BaseObject*>(pages[i]->alloc_object(24));
            objects[i][j]->SetClassInfo(type);
            *reinterpret_cast<uint64_t*>(reinterpret_cast<uintptr_t>(objects[i][j]) + 8) = 0x4980 + j;
            GC_EXPECT_TRUE(GcHeapFixture::MarkStrong(pages[i], objects[i][j]));
        }
        ZPageTest::MakeRelocatable(*pages[i]);
        selector.register_live_page(pages[i]);
    }
    selector.select();
    generation.relocation_set().install(&selector);
    ZRelocationSetIterator installed(&generation.relocation_set());
    for (ZForwarding* owner; installed.next(&owner);) { generation.forwarding_table().insert(owner); }
    ZForwarding* owner = ZGeneration::generation((pages[0])->generation_id())->forwarding(to_zaddress_unsafe((pages[0])->GetRegionStart()));
    GC_EXPECT_TRUE(owner != nullptr);
    Mutator* parked = MutatorManager::Instance().CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    ScopedOwnerMutator ownerScope(parked);
    GC_EXPECT_TRUE(parked != nullptr);
    if (parked->GetGCData().storeGoodMask == 0) {
        parked->GetGCData().InstallMasks(ThreadGCData::PublishedMasks());
    }
    ZGlobalsPointers::flip_old_relocate_start();
    generation.set_phase(ZGenerationPhase::Relocate);
    parked->GetGCData().InstallMasks(ThreadGCData::PublishedMasks());
    CJThreadAttr attr{};
    CJ_CJThreadAttrInit(&attr);
    CJ_CJThreadAttrStackSizeSet(&attr, (checkReleased ? 2 : 1) * 1024 * 1024);
    void* scheduler = runtime.GetConcurrencyModel().GetThreadScheduler();
#ifdef CJThreadNew
    void* created = CJThreadNew(scheduler, &attr, GrowCopyUnused, nullptr, 0, CJTHREAD_CREATE_SOURCE_DEFAULT, 0);
#else
    void* created = CJ_CJThreadNew(scheduler, &attr, GrowCopyUnused, nullptr, 0, 0, 0);
#endif
    GC_EXPECT_TRUE(created != nullptr);
    auto* thread = reinterpret_cast<struct CJThread*>(created);
    void* low = CJ_CJThreadStackAddrGetByCJThrd(thread);
    void* high = CJ_CJThreadStackBaseAddrGetByCJThrd(thread);
    const size_t stackBytes = CJ_CJThreadStackSizeGetByCJThrd(thread);
    GC_EXPECT_TRUE(low != nullptr && high != nullptr && stackBytes > 64 * 1024);
    g_growCopy = {};
    g_growMutator = parked;
    g_growThread = thread;
    g_growObject = objects[0][0];
    ucontext_t stackContext{};
    GC_EXPECT_EQ(getcontext(&stackContext), 0);
    stackContext.uc_stack.ss_sp = low;
    stackContext.uc_stack.ss_size = reinterpret_cast<uintptr_t>(high) - reinterpret_cast<uintptr_t>(low);
    stackContext.uc_link = &g_growBack;
    makecontext(&stackContext, GrowCopyEntry, 0);
    BaseObject* relocatedObject = to_object(generation.relocate().relocate_object(owner, unsafe(from_object(objects[0][0]))));
    GC_EXPECT_TRUE(relocatedObject != nullptr && relocatedObject != objects[0][0]);
    GC_EXPECT_EQ(swapcontext(&g_growBack, &stackContext), 0);
    const MAddress relocated = reinterpret_cast<MAddress>(relocatedObject);
    std::fprintf(stderr,
        "GROW_COPY_ROOT_RESULT offset=%ld before=%#zx oldAfter=%#zx copied=%#zx relocated=%#zx "
        "slot=%#zx sp=%#zx base=%#zx watermark=%#zx done=%d\n",
        static_cast<long>(g_growCopy.offset), g_growCopy.before, g_growCopy.oldAfter, g_growCopy.copied,
        static_cast<uintptr_t>(relocated), g_growCopy.slot, g_growCopy.sp, g_growCopy.base,
        g_growCopy.watermark, g_growCopy.done ? 1 : 0);
#if !defined(__OHOS__) && !defined(__ANDROID__)
    GC_EXPECT_EQ(g_growCopy.offset, intptr_t{0});
    GC_EXPECT_EQ(g_growCopy.baseAfter, g_growCopy.base);
    GC_EXPECT_TRUE(g_growCopy.sizeAfter > g_growCopy.sizeBefore);
    std::fprintf(stderr, "STABLE_GROW before=%zu after=%zu base=%#zx\n",
                 g_growCopy.sizeBefore, g_growCopy.sizeAfter, g_growCopy.baseAfter);
#else
    GC_EXPECT_TRUE(g_growCopy.offset != 0);
#endif
    GC_EXPECT_EQ(g_growCopy.before, reinterpret_cast<uintptr_t>(objects[0][0]));
    GC_EXPECT_TRUE(g_growCopy.slot > g_growCopy.sp && g_growCopy.slot < g_growCopy.base);
    GC_EXPECT_TRUE(relocated != 0 && relocated != reinterpret_cast<MAddress>(objects[0][0]));
    GC_EXPECT_EQ(g_growCopy.copied, static_cast<uintptr_t>(relocated));
    GC_EXPECT_EQ(g_growCopy.oldAfter, static_cast<uintptr_t>(relocated));
    GC_EXPECT_TRUE(g_growCopy.done || g_growCopy.watermark == 0);
    if (checkPublishedAnchor) {
        std::fprintf(stderr, "GROW_PUBLISHED_ANCHOR_TARGET executed=1 offset=%ld "
                             "old_fa=%#zx new_fa=%#zx old_sp=%#zx new_sp=%#zx anchor=%#zx\n",
                     static_cast<long>(g_growCopy.offset), g_growCopy.oldFA, g_growCopy.publishedFA,
                     g_growCopy.oldSP, g_growCopy.publishedSP, g_growCopy.publishedAnchor);
        GC_EXPECT_EQ(g_growCopy.publishedFA, g_growCopy.oldFA + g_growCopy.offset);
        GC_EXPECT_EQ(g_growCopy.publishedSP, g_growCopy.oldSP + g_growCopy.offset);
        GC_EXPECT_EQ(g_growCopy.publishedAnchor, uintptr_t{0});
    }
    if (checkReleased) {
        // Return to the test's native stack before the product releases the old
        // CJThread mapping. No old-stack word is read after this call.
        MRT_FreeOldStack(g_growCopy.offset);
        unsigned char resident = 0;
        const uintptr_t oldPage = g_growCopy.oldFA & ~(static_cast<uintptr_t>(getpagesize()) - 1);
        errno = 0;
        const int mapped = mincore(reinterpret_cast<void*>(oldPage), getpagesize(), &resident);
        const int mapError = errno;
        const uintptr_t newSlot = g_growCopy.slot + g_growCopy.offset;
        size_t visited = 0;
        parked->VisitMutatorRoots([&](RootSlot& slot) {
            if (reinterpret_cast<uintptr_t>(&slot) == newSlot) {
                ++visited;
                GC_EXPECT_EQ(raw(slot.LoadPlain()), relocated);
            }
        });
        std::fprintf(stderr, "GROW_RELEASED_ANCHOR_TARGET executed=1 mincore_rc=%d errno=%d "
                             "new_slot=%#zx visited=%zu\n", mapped, mapError, newSlot, visited);
#if !defined(__OHOS__) && !defined(__ANDROID__)
        // Zero displacement never releases the active reservation. The same
        // healed root must remain visitable after the normal stub cleanup call.
        GC_EXPECT_EQ(mapped, 0);
#else
        GC_EXPECT_EQ(mapped, -1);
        GC_EXPECT_EQ(mapError, ENOMEM);
#endif
        GC_EXPECT_EQ(visited, 1u);
    }
    (void)parked->EnterSaferegion(false);
    heap.young().pause_mark_start();
}
#else
static void CheckGrowCopiesHealedFrameRoot() {}
#endif

GC_COMPONENT_OTHER_VM_TEST(StackGrowCopy, HealsFrameRootBeforeCopy)
{
    CheckGrowCopiesHealedFrameRoot();
}

#if defined(__x86_64__) && defined(__linux__)
// Uses the existing CJThread allocation/copy and MRT_StackGrow chain. This
// checks its published context, not a fabricated unmapped-stack crash.
GC_COMPONENT_OTHER_VM_TEST(StackGrowCopy, RepublishesFrameAnchorAfterCopy)
{
    CheckGrowCopiesHealedFrameRoot(true);
}

GC_COMPONENT_OTHER_VM_TEST(StackGrowCopy, VisitsPublishedRootsAfterOldMappingRelease)
{
    CheckGrowCopiesHealedFrameRoot(true, true);
}
#endif

#if defined(MRT_PRODUCT_TESTABLE_INTERNALS)
#include <csignal>
#include <string>
#include <sys/wait.h>
#include <unistd.h>

namespace {
// The unmarked object has valid metadata: omitting the product precondition
// must complete relocation, rather than fail in an unrelated size reader.
void RunRelocateLiveness(bool worker, bool marked)
{
    GC_EXPECT_EQ(CJ_ScheduleManagerInit(), 0);
    MutatorManager mutators;
    InPlaceRemsetRuntime runtime(mutators, 8);
    ThreadLocal::SetThreadType(ThreadType::FP_THREAD);
    ZStat::Initialize();
    auto& heap = Heap::GetHeap();
    auto& generation = heap.old();
    MapleRuntime::GcUnit::InitializeGenerationWorkers(generation, 1);
    generation.Workers()->set_active_workers(1);
    GenerationSequenceFixture::Advance(generation);
    alignas(TypeInfo) static unsigned char storage[sizeof(TypeInfo)]{};
    auto* type = reinterpret_cast<TypeInfo*>(storage);
    type->SetType(TypeKind::TYPE_KIND_CLASS);
    type->SetInstanceSize(16);
    type->SetAlign(8);
    GCTib tib{};
    tib.tag = SIGN_BIT;
    type->SetGCTib(tib);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(reinterpret_cast<uintptr_t>(storage), sizeof(storage));
    ZAllocationFlags flags;
    flags.set_non_blocking();
    ZPage* pages[2];
    BaseObject* live[2];
    BaseObject* dead[2];
    ZRelocationSetSelector selector(0.0);
    for (size_t i = 0; i < 2; ++i) {
        pages[i] = Heap::alloc_page(ZPageSizeSmall, ZPageType::small, PageAge::old, flags);
        GC_EXPECT_TRUE(pages[i] != nullptr);
        dead[i] = reinterpret_cast<BaseObject*>(pages[i]->alloc_object(24));
        live[i] = reinterpret_cast<BaseObject*>(pages[i]->alloc_object(24));
        for (auto* object : {dead[i], live[i]}) {
            object->SetClassInfo(type);
            *reinterpret_cast<uint64_t*>(reinterpret_cast<uintptr_t>(object) + 8) = 0x869;
        }
        GC_EXPECT_TRUE(GcHeapFixture::MarkStrong(pages[i], live[i]));
        ZPageTest::MakeRelocatable(*pages[i]);
        GC_EXPECT_TRUE(heap.IsSurvivedObject(live[i]));
        GC_EXPECT_FALSE(heap.IsSurvivedObject(dead[i]));
        selector.register_live_page(pages[i]);
    }
    selector.select();
    generation.relocation_set().install(&selector);
    ZRelocationSetIterator installed(&generation.relocation_set());
    for (ZForwarding* owner; installed.next(&owner);) { generation.forwarding_table().insert(owner); }
    ZForwarding* owner = ZGeneration::generation((pages[0])->generation_id())->forwarding(to_zaddress_unsafe((pages[0])->GetRegionStart()));
    GC_EXPECT_TRUE(owner != nullptr);
    generation.set_phase(ZGenerationPhase::Relocate);
    BaseObject* source = marked ? live[0] : dead[0];
    BaseObject* result;
    if (worker) {
        ZRelocate::StartRelocationTasks(generation.id());
        generation.relocate().relocate(&generation.relocation_set());
        result = reinterpret_cast<BaseObject*>(untype(owner->find(to_zaddress_unsafe(reinterpret_cast<uintptr_t>(source)))));
    } else {
        result = to_object(generation.relocate().relocate_object(owner, unsafe(from_object(source))));
    }
    const MAddress published = untype(owner->find(to_zaddress_unsafe(reinterpret_cast<MAddress>(source))));
    std::fprintf(stderr, "FORWARD_MAPPING_TARGET executed=1 worker=%d published=%#zx result=%p\n",
                 worker, published, result);
    GC_EXPECT_EQ(published, reinterpret_cast<MAddress>(result));
    GC_EXPECT_TRUE(result != nullptr && result != source);
    const PageAge resultAge = Heap::page(to_zaddress_unsafe(reinterpret_cast<uintptr_t>(result)))->age();
    std::fprintf(stderr, "RELOCATION_AGE_TARGET worker=%d actual=%u expected=%u\n",
                 worker, unsigned(untype(resultAge)), unsigned(untype(PageAge::old)));
    GC_EXPECT_TRUE(resultAge == PageAge::old);
    const uint64_t payload = *reinterpret_cast<uint64_t*>(reinterpret_cast<uintptr_t>(result) + 8);
    std::fprintf(stderr, "FORWARD_COPY_TARGET executed=1 worker=%d payload=%#zx\n", worker, size_t(payload));
    GC_EXPECT_EQ(payload, 0x869u);
    std::fprintf(stderr, "RELOCATE_LIVE_RESULT worker=%d marked=%d source=%p result=%p payload=0x869\n",
                 worker, marked, source, result);
}

void CheckRelocateLiveness(bool worker, bool marked)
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
        RunRelocateLiveness(worker, marked);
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
    const bool target = WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT &&
        transcript.find("ZRelocate::relocate_object_inner") != std::string::npos &&
        transcript.find("Should be live") != std::string::npos;
    std::fprintf(stderr, "RELOCATE_LIVE_ASSERT worker=%d marked=%d status=%d target=%d\n",
                 worker, marked, status, target);
    if (!marked) {
        GC_EXPECT_TRUE(target);
    } else {
        GC_EXPECT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0);
        GC_EXPECT_TRUE(transcript.find("RELOCATE_LIVE_RESULT") != std::string::npos);
    }
}
}
GC_COMPONENT_OTHER_VM_TEST(RelocateLiveness, MutatorRejectsUnmarkedSource) { CheckRelocateLiveness(false, false); }
GC_COMPONENT_OTHER_VM_TEST(RelocateLiveness, MutatorCopiesMarkedSource) { CheckRelocateLiveness(false, true); }
GC_COMPONENT_OTHER_VM_TEST(RelocateLiveness, WorkerCopiesMarkedSource) { CheckRelocateLiveness(true, true); }
#endif

// ZGC zRelocate.cpp:354-380,801-835: mutator publishes a copy; only the
// worker remembers promoted fields. Observe the product bitmap, not a counter.
#include "Heap/z/zBarrier.hpp"
static void CheckRelocationRemsetOwnership(bool worker)
{
    CreateStandaloneHeap(16);
    ThreadLocal::SetThreadType(ThreadType::FP_THREAD);
    ZStat::Initialize();
    auto& heap = Heap::GetHeap();
    auto& young = heap.young();
    MapleRuntime::GcUnit::InitializeGenerationWorkers(young, 1);
    young.Workers()->set_active_workers(1);
    GenerationSequenceFixture::Advance(young);
    ZGenerationTest::SetTenuringThreshold(young, 1);
    alignas(TypeInfo) static unsigned char storage[sizeof(TypeInfo)]{};
    auto* type = reinterpret_cast<TypeInfo*>(storage);
    type->SetType(TypeKind::TYPE_KIND_CLASS);
    type->SetFlagHasRefField();
    type->SetInstanceSize(sizeof(uintptr_t));
    type->SetAlign(8);
    GCTib tib{};
    tib.tag = SIGN_BIT | 1;
    type->SetGCTib(tib);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(reinterpret_cast<uintptr_t>(storage), sizeof(storage));
    ZAllocationFlags flags;
    flags.set_non_blocking();
    ZPage* source = Heap::alloc_page(ZPageSizeSmall, ZPageType::small, PageAge::survivor1, flags);
    ZPage* childPage = Heap::alloc_page(ZPageSizeSmall, ZPageType::small, PageAge::eden, flags);
    GC_EXPECT_TRUE(source != nullptr && childPage != nullptr);
    auto* object = reinterpret_cast<BaseObject*>(source->alloc_object(16));
    auto* child = reinterpret_cast<BaseObject*>(childPage->alloc_object(16));
    object->SetClassInfo(type);
    child->SetClassInfo(type);
    HeapSlotAt<>(reinterpret_cast<MAddress>(child) + 8).StoreColoured(StoreGoodPointer(nullptr));
    HeapSlotAt<>(reinterpret_cast<MAddress>(object) + 8).StoreColoured(StoreGoodPointer(child));
    GC_EXPECT_TRUE(GcHeapFixture::MarkStrong(source, object));
    ZPageTest::MakeRelocatable(*source);
    ZRelocationSetSelector selector(0.0);
    selector.register_live_page(source);
    // The selector needs two sparse pages to reclaim a whole page.
    ZPage* peer = Heap::alloc_page(ZPageSizeSmall, ZPageType::small, PageAge::survivor1, flags);
    GC_EXPECT_TRUE(peer != nullptr);
    auto* peerObject = reinterpret_cast<BaseObject*>(peer->alloc_object(16));
    peerObject->SetClassInfo(type);
    HeapSlotAt<>(reinterpret_cast<MAddress>(peerObject) + 8).StoreColoured(StoreGoodPointer(child));
    GC_EXPECT_TRUE(GcHeapFixture::MarkStrong(peer, peerObject));
    ZPageTest::MakeRelocatable(*peer);
    selector.register_live_page(peer);
    selector.select();
    young.relocation_set().install(&selector);
    ZRelocationSetIterator installed(&young.relocation_set());
    for (ZForwarding* owner; installed.next(&owner);) { young.forwarding_table().insert(owner); }
    auto* forwarding = ZGeneration::generation((source)->generation_id())->forwarding(to_zaddress_unsafe((source)->GetRegionStart()));
    GC_EXPECT_TRUE(forwarding != nullptr && forwarding->to_age() == PageAge::old);
    zpointer root = StoreGoodPointer(object);
    ZGlobalsPointers::flip_young_relocate_start();
    young.set_phase(ZGenerationPhase::Relocate);
    BaseObject* result;
    if (worker) {
        young.Workers()->set_active();
        ZRelocate::StartRelocationTasks(young.id());
        young.relocate().relocate(&young.relocation_set());
        young.Workers()->set_inactive();
        result = reinterpret_cast<BaseObject*>(untype(forwarding->find(to_zaddress_unsafe(reinterpret_cast<MAddress>(object)))));
    } else {
        result = to_object(ZBarrier::load_barrier_on_oop_field(&root));
    }
    GC_EXPECT_TRUE(result != nullptr && result != object);
    auto* target = Heap::page(to_zaddress_unsafe(reinterpret_cast<MAddress>(result)));
    auto* field = reinterpret_cast<volatile zpointer*>(reinterpret_cast<MAddress>(result) + 8);
    const bool remembered = target->is_remembered(field);
    const bool copied = to_object(RefField<>(*field).GetTargetObject()) == child;
    const bool published = untype(forwarding->find(to_zaddress_unsafe(reinterpret_cast<MAddress>(object)))) == reinterpret_cast<MAddress>(result);
    std::fprintf(stderr, "RELOCATE958_RESULT worker=%d remembered=%d copied=%d published=%d old=%d target_assertion=executed\n",
                 worker, remembered, copied, published, target->age() == PageAge::old);
    GC_EXPECT_EQ(remembered, worker);
    GC_EXPECT_TRUE(copied && published && target->age() == PageAge::old);
}
GC_COMPONENT_OTHER_VM_TEST(RelocateInner958, MutatorDoesNotRememberPromotion)
{
    CheckRelocationRemsetOwnership(false);
}
GC_COMPONENT_OTHER_VM_TEST(RelocateInner958, WorkerRemembersPromotion)
{
    CheckRelocationRemsetOwnership(true);
}

#include "Heap/z/zObjectAllocator.hpp"
GC_COMPONENT_OTHER_VM_TEST(RelocateInner958, WorkerWinnerUndoesMutatorAllocation)
{
    CreateStandaloneHeap(64);
    ZHeuristics::set_max_heap_size(128 * 1024 * 1024);
    ZHeuristics::set_medium_page_size();
    ThreadLocal::SetThreadType(ThreadType::FP_THREAD);
    ZStat::Initialize();
    auto& heap = Heap::GetHeap();
    auto& generation = heap.old();
    MapleRuntime::GcUnit::InitializeGenerationWorkers(generation, 1);
    generation.Workers()->set_active_workers(1);
    GenerationSequenceFixture::Advance(generation);
    const size_t size = ZObjectSizeLimitSmall + ZObjectAlignmentMedium;
    GC_EXPECT_TRUE(size <= ZObjectSizeLimitMedium);
    alignas(TypeInfo) static unsigned char storage[sizeof(TypeInfo)]{};
    auto* type = reinterpret_cast<TypeInfo*>(storage);
    type->SetType(TypeKind::TYPE_KIND_CLASS);
    type->SetInstanceSize(size - sizeof(uintptr_t));
    type->SetAlign(8);
    GCTib tib{};
    tib.tag = SIGN_BIT;
    type->SetGCTib(tib);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(reinterpret_cast<uintptr_t>(storage), sizeof(storage));
    ZAllocationFlags flags;
    flags.set_non_blocking();
    BaseObject* objects[2];
    ZPage* pages[2];
    ZRelocationSetSelector selector(0.0);
    for (size_t i = 0; i < 2; ++i) {
        pages[i] = Heap::alloc_page(ZPageSizeMediumMax, ZPageType::medium, PageAge::old, flags);
        GC_EXPECT_TRUE(pages[i] != nullptr);
        objects[i] = reinterpret_cast<BaseObject*>(pages[i]->alloc_object(size));
        objects[i]->SetClassInfo(type);
        *reinterpret_cast<uint64_t*>(reinterpret_cast<MAddress>(objects[i]) + 8) = 0x958;
        GC_EXPECT_TRUE(GcHeapFixture::MarkStrong(pages[i], objects[i]));
        ZPageTest::MakeRelocatable(*pages[i]);
        selector.register_live_page(pages[i]);
    }
    selector.select();
    generation.relocation_set().install(&selector);
    ZRelocationSetIterator installed(&generation.relocation_set());
    for (ZForwarding* owner; installed.next(&owner);) { generation.forwarding_table().insert(owner); }
    ZForwarding* owner = ZGeneration::generation((pages[0])->generation_id())->forwarding(to_zaddress_unsafe((pages[0])->GetRegionStart()));
    GC_EXPECT_TRUE(owner != nullptr);
    zpointer root = StoreGoodPointer(objects[0]);
    ZGlobalsPointers::flip_old_relocate_start();
    generation.set_phase(ZGenerationPhase::Relocate);
    auto* allocator = heap.object_allocator().allocator(PageAge::old);
    GC_EXPECT_TRUE(*allocator->shared_medium_page_addr() == nullptr);
    // Hold the existing product lock, so a retained mutator cannot allocate
    // until the real worker has inserted the winning forwarding entry.
    std::unique_lock<ZLock> lock(allocator->mediumPageAllocLock);
    BaseObject* result = nullptr;
    std::thread mutator([&] {
        ThreadLocal::SetThreadType(ThreadType::FP_THREAD);
        result = to_object(ZBarrier::load_barrier_on_oop_field(&root));
    });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (owner->_ref_count.load(std::memory_order_acquire) != 2 &&
           std::chrono::steady_clock::now() < deadline) { std::this_thread::yield(); }
    const bool retained = owner->_ref_count.load(std::memory_order_acquire) == 2;
    generation.Workers()->set_active();
    ZRelocate::StartRelocationTasks(generation.id());
    std::thread worker([&] { generation.relocate().relocate(&generation.relocation_set()); });
    const MAddress from = reinterpret_cast<MAddress>(objects[0]);
    const auto publishDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    MAddress winner = 0;
    while ((winner = untype(owner->find(to_zaddress_unsafe(from)))) == 0 &&
           std::chrono::steady_clock::now() < publishDeadline) { std::this_thread::yield(); }
    lock.unlock();
    mutator.join();
    worker.join();
    generation.Workers()->set_inactive();
    ZPage* unused = *allocator->shared_medium_page_addr();
    const size_t allocated = unused == nullptr ? size : unused->GetRegionAllocatedSize();
    const bool published = winner != 0 && reinterpret_cast<MAddress>(result) == winner;
    const bool copied = result != nullptr && *reinterpret_cast<uint64_t*>(reinterpret_cast<MAddress>(result) + 8) == 0x958;
    std::fprintf(stderr, "RELOCATE958_UNDO retained=%d winner=%zx result=%p copied=%d unused=%p allocated=%zu target_assertion=executed\n",
                 retained, winner, result, copied, unused, allocated);
    // Keep the result assertion independent of the scheduling preconditions.
    GC_EXPECT_EQ(allocated, 0u);
    GC_EXPECT_TRUE(retained && published && copied && unused != nullptr);
}

extern "C" void CJ_MCC_StoreBarrierOnHeapField(volatile zpointer*);

static void CheckPromotionRemset1313(bool flip, int referent, bool buffered = false, bool phase = false)
{
    std::unique_ptr<B09RuntimeFixture> runtime;
    runtime = std::make_unique<B09RuntimeFixture>(16);
    CreateStandaloneHeap(16);
    ThreadLocal::SetThreadType(ThreadType::FP_THREAD);
    ZStat::Initialize();
    auto& heap = Heap::GetHeap();
    auto& young = heap.young();
    young.InitializeWorkers();
    young.Workers()->set_active_workers(1);
    GenerationSequenceFixture::Advance(young);
    ZGenerationTest::SetTenuringThreshold(young, 1);
    alignas(TypeInfo) static unsigned char storage[sizeof(TypeInfo)]{};
    auto* type = reinterpret_cast<TypeInfo*>(storage);
    type->SetType(TypeKind::TYPE_KIND_CLASS);
    type->SetFlagHasRefField();
    type->SetInstanceSize(sizeof(uintptr_t));
    type->SetAlign(8);
    GCTib tib{};
    tib.tag = SIGN_BIT | 1;
    type->SetGCTib(tib);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(reinterpret_cast<uintptr_t>(storage), sizeof(storage));
    ZAllocationFlags flags;
    flags.set_non_blocking();
    ZPage* source = Heap::alloc_page(ZPageSizeSmall, ZPageType::small, PageAge::survivor1, flags);
    ZPage* childPage = Heap::alloc_page(ZPageSizeSmall, ZPageType::small, referent == 1 ? PageAge::old : PageAge::eden, flags);
    GC_EXPECT_TRUE(source != nullptr && childPage != nullptr);
    auto* object = reinterpret_cast<BaseObject*>(source->alloc_object(16));
    auto* child = reinterpret_cast<BaseObject*>(childPage->alloc_object(16));
    object->SetClassInfo(type);
    child->SetClassInfo(type);
    HeapSlotAt<>(reinterpret_cast<MAddress>(child) + 8).StoreColoured(StoreGoodPointer(nullptr));
    HeapSlotAt<>(reinterpret_cast<MAddress>(object) + 8).StoreColoured(StoreGoodPointer(referent == 2 ? nullptr : child));
    Mutator* mutator = nullptr;
    if (buffered) {
        mutator = MutatorManager::Instance().CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
        MRT_LeaveSaferegion();
        auto& field = HeapSlotAt<>(reinterpret_cast<MAddress>(object) + 8);
        field.StoreColoured(to_zpointer(raw(StoreGoodPointer(nullptr)) ^ ZPointerMarkedOldMask));
        CJ_MCC_StoreBarrierOnHeapField(reinterpret_cast<volatile zpointer*>(&field));
        field.StoreColoured(StoreGoodPointer(nullptr));
        MRT_EnterSaferegion(false);
    }
    GC_EXPECT_TRUE(GcHeapFixture::MarkStrong(source, object));
    ZPageTest::MakeRelocatable(*source);
    if (!flip) {
        ZPage* peer = Heap::alloc_page(ZPageSizeSmall, ZPageType::small, PageAge::survivor1, flags);
        GC_EXPECT_TRUE(peer != nullptr);
        auto* peerObject = reinterpret_cast<BaseObject*>(peer->alloc_object(16));
        peerObject->SetClassInfo(type);
        HeapSlotAt<>(reinterpret_cast<MAddress>(peerObject) + 8).StoreColoured(StoreGoodPointer(nullptr));
        GC_EXPECT_TRUE(GcHeapFixture::MarkStrong(peer, peerObject));
        ZPageTest::MakeRelocatable(*peer);
    }
    young.select_relocation_set(true);
    auto* forwarding = ZGeneration::generation((source)->generation_id())->forwarding(to_zaddress_unsafe((source)->GetRegionStart()));
    ZGlobalsPointers::flip_young_relocate_start();
    young.set_phase(ZGenerationPhase::Relocate);
    size_t expectedFreed = young.freed();
    ZRelocationSetIterator selected(&young.relocation_set());
    for (ZForwarding* owner; selected.next(&owner);) { expectedFreed += owner->size(); }
    ZRelocate::StartRelocationTasks(young.id());
    if (phase) {
        young.concurrent_relocate();
        const size_t actualFreed = young.freed();
        std::fprintf(stderr, "FREED1313_TARGET flip=%d actual=%zu expected=%zu target_assertion=executed\n",
                     flip, actualFreed, expectedFreed);
        GC_EXPECT_EQ(actualFreed, expectedFreed);
    } else {
        young.relocate().relocate(&young.relocation_set());
    }
    BaseObject* result = flip ? object : (forwarding == nullptr ? nullptr :
        reinterpret_cast<BaseObject*>(untype(forwarding->find(to_zaddress_unsafe(reinterpret_cast<MAddress>(object))))));
    if (result == nullptr) {
        std::fprintf(stderr, "PROMOTION1313_PRECONDITION no relocation result flip=%d\n", flip);
        result = object;
    }
    auto* target = Heap::page(to_zaddress_unsafe(reinterpret_cast<MAddress>(result)));
    auto* field = reinterpret_cast<volatile zpointer*>(reinterpret_cast<MAddress>(result) + 8);
    if (buffered) {
        auto& buffer = *mutator->GetGCData().storeBarrierBuffer;
        const size_t pending = buffer.Pending();
        const bool installed = pending == 1 && untype(buffer.basePointers[buffer.Current()]) == reinterpret_cast<uintptr_t>(object);
        const bool relocatedSlot = StoreBarrierBuffer::is_in(field);
        std::fprintf(stderr, "BUFFER_REMAP1313_TARGET pending=%zu installed=%d relocated_slot=%d target_assertion=executed\n",
            pending, installed, relocatedSlot);
        GC_EXPECT_TRUE(installed && relocatedSlot);
        buffer.on_new_phase();
        MutatorManager::Instance().DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    }
    const bool remembered = target->is_remembered(field);
    const bool old = target->age() == PageAge::old;
    std::fprintf(stderr, "PROMOTION1313_TARGET flip=%d referent=%d old=%d moved=%d remembered=%d expected=%d target_assertion=executed\n",
        flip, referent, old, result != object, remembered, referent == 0 || buffered);
    GC_EXPECT_EQ(remembered, referent == 0 || buffered);
    GC_EXPECT_TRUE(old);
    GC_EXPECT_EQ(result == object, flip);
}
GC_COMPONENT_OTHER_VM_TEST(Remset1313, RelocateYoung) { CheckPromotionRemset1313(false, 0); }
GC_COMPONENT_OTHER_VM_TEST(Remset1313, RelocateOldControl) { CheckPromotionRemset1313(false, 1); }
GC_COMPONENT_OTHER_VM_TEST(Remset1313, RelocateNullControl) { CheckPromotionRemset1313(false, 2); }
GC_COMPONENT_OTHER_VM_TEST(Remset1313, FlipYoung) { CheckPromotionRemset1313(true, 0); }
GC_COMPONENT_OTHER_VM_TEST(Remset1313, FlipOldControl) { CheckPromotionRemset1313(true, 1); }
GC_COMPONENT_OTHER_VM_TEST(Remset1313, FlipNullControl) { CheckPromotionRemset1313(true, 2); }

GC_COMPONENT_OTHER_VM_TEST(Remset1313, BufferedSlotRelocates) { CheckPromotionRemset1313(false, 2, true); }

// ZGC zGeneration.cpp:850-853,933-940; zRelocate.cpp:1010.
GC_COMPONENT_OTHER_VM_TEST(Remset1313, PhaseRelocateFreed)
{
    CheckPromotionRemset1313(false, 0, false, true);
}
GC_COMPONENT_OTHER_VM_TEST(Remset1313, PhaseFlipFreedControl)
{
    CheckPromotionRemset1313(true, 0, false, true);
}

// The old start captures parity once; later young starts only change the reader.
GC_COMPONENT_OTHER_VM_TEST(Remset1313, OldRelocateStartParity)
{
    B09RuntimeFixture runtime;
    CreateStandaloneHeap(8);
    ThreadLocal::SetThreadType(ThreadType::FP_THREAD);
    ZStat::Initialize();
    auto& old = Heap::GetHeap().old();
    auto& young = Heap::GetHeap().young();
    old.InitializeWorkers();
    old.Workers()->set_active_workers(1);
    GenerationSequenceFixture::Advance(young);
    GenerationSequenceFixture::Advance(young);
    old.set_phase(ZGenerationPhase::MarkComplete);
    {
        ScopedStopTheWorld pause("old relocate parity", false);
        old.relocate_start();
    }
    const bool phase = old.GcPhase() == ZGenerationPhase::Relocate;
    const bool queue = old.relocate().queue()->is_active();
    const bool initial = old.active_remset_is_current();
    GenerationSequenceFixture::Advance(young);
    const bool flipped = old.active_remset_is_current();
    GenerationSequenceFixture::Advance(young);
    const bool restored = old.active_remset_is_current();
    std::fprintf(stderr, "PARITY1313_TARGET phase=%d queue=%d initial=%d flipped=%d restored=%d target_assertion=executed\n",
                 phase, queue, initial, flipped, restored);
    GC_EXPECT_TRUE(initial && !flipped && restored);
    GC_EXPECT_TRUE(phase && queue);
    old.concurrent_relocate();
}
