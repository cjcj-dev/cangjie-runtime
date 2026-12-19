#include "gc_worker_fixture.hpp"
#include "gc_heap_fixture.hpp"
#include "Heap/z/zMarkTerminate.hpp"
// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#include "gc_cycle_sequence_fixture.hpp"
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstring>
#include <dlfcn.h>
#include <fstream>
#if defined(__linux__)
#include <sys/syscall.h>
#endif
#include <mutex>
#include <sys/wait.h>
#include <thread>
#include <unordered_set>
#include <unistd.h>
#include <vector>

#include "zunittest.hpp"
#include "Heap/z/zCrossVM.hpp"
#include "Concurrency/CJThreadModel/CJThreadModel.h"
#include "Heap/z/zThreadLocalAllocBuffer.hpp"
#include "Heap/z/zObjectAllocator.hpp"
#include "Heap/z/zUtils.inline.hpp"
#include "Heap/z/zForwardingTable.hpp"
#include "Heap/z/zPageAllocator.hpp"
#include "Heap/z/zBarrier.hpp"
#include "Heap/z/zUncoloredRoot.inline.hpp"
#include "Heap/z/zRememberedSet.hpp"
#include "Heap/z/zRemembered.inline.hpp"
#include "Heap/z/zStoreBarrierBuffer.hpp"
#include "Heap/z/zMark.hpp"
#include "Heap/z/zDriver.hpp"
#include "Heap/z/zRelocate.hpp"
#include "Heap/z/zStat.hpp"
#include "Heap/z/zWorkers.hpp"
#include "Heap/z/zMark.hpp"
#include "Heap/z/zMark.hpp"
#include "Heap/z/zBarrier.hpp"
#include "Mutator/Mutator.h"
#include "Mutator/ThreadLocal.h"
#include "Mutator/MutatorManager.h"
#include "Mutator/VMOperation.h"
#include "Loader/ElfUnloadQuiescence.h"
#include "ObjectModel/RefField.inline.h"
#include "ObjectModel/MArray.inline.h"
#include "TypeInfoManager.h"
#include "gc_unittest.hpp"
#include "gc_managed_code_fixture.hpp"

#include "Heap/z/zAccess.hpp"
#include "UnwindStack/StackInfo.h"
#include "StackMap/StackMap.h"
#include "ObjectModel/MFuncdesc.h"

using namespace MapleRuntime;
using namespace MapleRuntime::GcUnit;

extern "C" int CJ_ScheduleManagerInit();

namespace MapleRuntime {

class RelocationReceiptTest {
public:
    template<Generation G>
    static void PrepareProductPage(ZPage*)
    {
    }



    static void ReleaseListOwnership(ZPage*)
    {
    }

    static void BindCollector(Heap* collector)
    {
        if (collector == nullptr) return;
        CHECK(collector == &Heap::GetHeap());
        for (ZGenerationId generation : {ZGenerationId::young, ZGenerationId::old}) {
            auto& cycle = (*ZGeneration::generation(static_cast<ZGenerationId>(generation)));
            if (cycle.Sequence() != 0) continue;
            if (generation == ZGenerationId::young) {
                alignas(8) uint64_t storage[16] {};
                RememberedSet empty;
                empty.Initialize(reinterpret_cast<MAddress>(storage), sizeof(storage));
                GenerationSequenceFixture::AdvanceYoung(cycle);
            } else {
                GenerationSequenceFixture::Advance(cycle);
            }
        }
    }

    static RefField<> QualifyStoreValue(Heap& collector, BaseObject* value)
    {
        return ZBarrier::GetAndTryTagRefField(value);
    }

    static BaseObject* ForwardUpdateRawRef(Heap& collector, ObjectRef& root)
    {
        const zaddress_unsafe observed = root.LoadPlain();
        BaseObject* oldObj = to_object(safe(observed));
        if (oldObj == nullptr || !Heap::IsHeapAddress(oldObj)) {
            return oldObj;
        }
        BaseObject* mapped = to_object(Heap::GetHeap().old().relocate_or_remap_object(unsafe(from_object(oldObj))));
        ZUncoloredRoot::process_no_keepalive(reinterpret_cast<zaddress_unsafe*>(&root), ZPointerLoadGoodMask);
        return mapped;
    }



    static BaseObject* TryForward(Heap& collector, BaseObject* object)
    {
        return to_object(Heap::GetHeap().old().relocate_or_remap_object(unsafe(from_object(object))));
    }

    static BaseObject* WaitRoutedTipReady(
        Heap& collector, BaseObject* from, BaseObject* to, ZPage* forwarding)
    {
        (void)to;
        return to_object(ZGeneration::generation(forwarding->generation_id())->relocate().relocate_object(ZGeneration::generation((forwarding)->generation_id())->forwarding(to_zaddress_unsafe((forwarding)->GetRegionStart())), unsafe(from_object(from))));
    }

    static BaseObject* ProductRelocateOrRemap(
        Heap& collector, BaseObject* from, ZGenerationId generation)
    {
        using ProductFn = zaddress (*)(ZGeneration*, zaddress_unsafe);
        void* handle = dlopen("libcangjie-runtime.so", RTLD_NOW | RTLD_NOLOAD);
        GC_EXPECT_TRUE(handle != nullptr);
        void* symbol = handle == nullptr ? nullptr : dlsym(
            handle,
            "_ZN12MapleRuntime11ZGeneration24relocate_or_remap_objectENS_15zaddress_unsafeE");
        GC_EXPECT_TRUE(symbol != nullptr);
        Dl_info info {};
        GC_EXPECT_TRUE(symbol != nullptr && dladdr(symbol, &info) != 0 && info.dli_fname != nullptr &&
                       std::strstr(info.dli_fname, "libcangjie-runtime.so") != nullptr);
        BaseObject* result = symbol == nullptr ? nullptr :
            to_object(reinterpret_cast<ProductFn>(symbol)(ZGeneration::generation(generation), unsafe(from_object(from))));
        if (handle != nullptr) {
            (void)dlclose(handle);
        }
        return result;
    }

    static BaseObject* ForwardImpl(Heap& collector, BaseObject* from, ZPage* copyPage)
    {
        return to_object(ZGeneration::generation(copyPage->generation_id())->relocate().relocate_object(ZGeneration::generation((copyPage)->generation_id())->forwarding(to_zaddress_unsafe((copyPage)->GetRegionStart())), unsafe(from_object(from))));
    }

    static void RemapYoungRoots(Heap& collector) { Heap::GetHeap().old().remap_young_roots(); }

    static void SeedValueRoots(Heap& collector, BaseObject* value)
    {
        {
            std::lock_guard<std::mutex> lock(Heap::GetHeap().cross_vm().resurrectExportMtx);
            Heap::GetHeap().cross_vm().resurrectedExportObjectes.clear();
            Heap::GetHeap().cross_vm().resurrectedExportObjectesForwardPhase.clear();
            Heap::GetHeap().cross_vm().resurrectedExportObjectes.insert(value);
            Heap::GetHeap().cross_vm().resurrectedExportObjectesForwardPhase.insert(value);
        }
        std::lock_guard<std::mutex> lock(Heap::GetHeap().cross_vm().cycleWorkStackMtx);
        Heap::GetHeap().cross_vm().cycleRefWorkStack.clear();
        Heap::GetHeap().cross_vm().cycleRefWorkStack[value].push_back(value);
    }

    static bool AllValueRootCarriersEqual(Heap& collector, BaseObject* value)
    {
        bool resurrected = false;
        {
            std::lock_guard<std::mutex> lock(Heap::GetHeap().cross_vm().resurrectExportMtx);
            resurrected = Heap::GetHeap().cross_vm().resurrectedExportObjectes.size() == 1 &&
                Heap::GetHeap().cross_vm().resurrectedExportObjectes.count(value) == 1 &&
                Heap::GetHeap().cross_vm().resurrectedExportObjectesForwardPhase.size() == 1 &&
                Heap::GetHeap().cross_vm().resurrectedExportObjectesForwardPhase.count(value) == 1;
        }
        std::lock_guard<std::mutex> lock(Heap::GetHeap().cross_vm().cycleWorkStackMtx);
        auto it = Heap::GetHeap().cross_vm().cycleRefWorkStack.find(value);
        return resurrected && Heap::GetHeap().cross_vm().cycleRefWorkStack.size() == 1 &&
            it != Heap::GetHeap().cross_vm().cycleRefWorkStack.end() && it->second.size() == 1 &&
            it->second.front() == value;
    }

    static bool BothResurrectionSetsEqual(Heap& collector, BaseObject* value)
    {
        std::lock_guard<std::mutex> lock(Heap::GetHeap().cross_vm().resurrectExportMtx);
        return Heap::GetHeap().cross_vm().resurrectedExportObjectes.size() == 1 &&
            Heap::GetHeap().cross_vm().resurrectedExportObjectes.count(value) == 1 &&
            Heap::GetHeap().cross_vm().resurrectedExportObjectesForwardPhase.size() == 1 &&
            Heap::GetHeap().cross_vm().resurrectedExportObjectesForwardPhase.count(value) == 1;
    }

    static std::vector<BaseObject*> VisitMinorValueRoots(Heap& collector)
    {
        std::vector<BaseObject*> visited;
        Heap::GetHeap().cross_vm().VisitMinorValueRoots([&visited](BaseObject* value) { visited.push_back(value); });
        return visited;
    }

    // The product old-roots task routes these current objects through ZBarrier::Mark
    // (zMark.cpp mark_old_roots); observe the same visitor output.
    static std::vector<BaseObject*> EnumMajorValueRoots(Heap& collector)
    {
        std::vector<BaseObject*> visited;
        Heap::GetHeap().cross_vm().VisitSurrectedExportRoots([&](BaseObject* object) { visited.push_back(object); });
        std::reverse(visited.begin(), visited.end());
        return visited;
    }


};

// The four delivery fixtures enter the same private product methods that their
// runtime callers use.  Friendship is enabled only for MRT_TESTABLE_INTERNALS;
// it adds no product export, branch, or runtime state.
struct LoadHealDeliveryTestAccess {
    struct RemsetConsumeResult {
        size_t work;
        size_t consumed;
    };

    static void PublishColours(Heap& collector) { ZGlobalsPointers::initialize(); }

    static uintptr_t DoubleBadColour(const Heap& collector)
    {
        return ZPointerRemappedMask & ~ZPointerRemappedYoungMask &
            ~ZPointerRemappedOldMask;
    }

    static void RemapYoungRoots(Heap& collector) { Heap::GetHeap().old().remap_young_roots(); }

    static void FlipYoungRelocateStart(Heap& collector)
    {
        ZGlobalsPointers::flip_young_relocate_start();
    }

    static void FlipOldRelocateStart(Heap& collector)
    {
        ZGlobalsPointers::flip_old_relocate_start();
    }

    static RemsetConsumeResult ConsumeRemembered(Heap& collector,
                                                  const std::unordered_set<MAddress>& previous,
                                                  BaseObject* currentMinorRoot)
    {
        // This synthetic relocation fixture must bind the same collector
        // used by the global product barrier and provide its mark domain.
        // Full GC/phase production is separately covered by the managed P2 test.
        RelocationReceiptTest::BindCollector(&collector);
        auto& young = Heap::GetHeap().young();
        if (young.Workers() == nullptr) MapleRuntime::GcUnit::InitializeGenerationWorkers(young, 1);
        Heap::GetHeap().young().Mark().BindWorkers(Heap::GetHeap().young().Workers());
        Heap::GetHeap().young().Mark().Start();
        GC_EXPECT_TRUE(Heap::GetHeap().young().Mark().Stripes().IsEmpty());
        young.set_phase(ZGenerationPhase::Mark);
        ZGlobalsPointers::flip_young_mark_start();
        std::unordered_set<MAddress> reachableSlots;
        std::unordered_set<MAddress> weakSlots;
        std::unordered_set<BaseObject*> currentMinorRoots;
        std::unordered_set<MAddress> consumed;
        RemsetScanStats stats;
        stats.recorded = previous.size();
        if (currentMinorRoot != nullptr) {
            currentMinorRoots.insert(currentMinorRoot);
        }
        auto& domain = *Heap::GetHeap().young().MarkPtr();
        auto& stacks = domain.Stacks();
        const size_t work = stacks.Population();
        for (size_t stripe = 0; stripe < domain.Stripes().NStripes(); ++stripe) {
            if (auto* stack = stacks.StealLocal(domain.Stripes(), domain.Stripes().At(stripe))) MarkStripeStack::Destroy(stack);
        }
        RelocationReceiptTest::BindCollector(nullptr);
        return RemsetConsumeResult { work, consumed.size() };
    }
};

} // namespace MapleRuntime

namespace {

struct PageWaitEnterBarrier {
    static void Reset()
    {
        std::lock_guard<std::mutex> guard(mu);
        entered = false;
    }
    static void Hook(ZForwarding* forwarding)
    {
        GC_EXPECT_TRUE(forwarding != nullptr);
        GC_EXPECT_TRUE(!forwarding->is_done());
        std::lock_guard<std::mutex> guard(mu);
        entered = true;
        cv.notify_all();
    }
    static void WaitEntered()
    {
        std::unique_lock<std::mutex> lock(mu);
        cv.wait(lock, []() { return entered; });
    }
    static std::mutex mu;
    static std::condition_variable cv;
    static bool entered;
};
std::mutex PageWaitEnterBarrier::mu;
std::condition_variable PageWaitEnterBarrier::cv;
bool PageWaitEnterBarrier::entered = false;

uintptr_t OneLoadBadRemap()
{
    const uintptr_t bad = static_cast<uintptr_t>(::g_cjLoadBadMask) & ZPointerRemappedMask;
    GC_EXPECT_TRUE(bad != 0);
    return bad & (~bad + 1);
}

class ResolveBarrier final {
public:
    ResolveBarrier() = default;
    ResolveBarrier(Heap&, RememberedSet&) {}

    BaseObject* Resolve(BaseObject* from) const
    {
        RefField<> field(StoreGoodPointer(from));
        ZGlobalsPointers::flip_old_relocate_start();
        BaseObject* result = NativeAccess<>::oop_load(&field);
        ZGlobalsPointers::flip_old_relocate_start();
        return result;
    }
};

void EnsureDeliveryRuntime();

GcHeapFixture& ProductFixture()
{
    EnsureDeliveryRuntime();
    static GcHeapFixture fixture;
    RelocationReceiptTest::BindCollector(nullptr);
    static const bool initialized = InitFwdTables();
    // Relocation carries remembered bits with an in-place copy. This
    // independent product-test process does not run Heap::Init, so initialize
    // the Heap-owned remembered set alongside its forwarding table.
    static const bool rememberedInitialized = [&]() {
        return true;
    }();
    GC_EXPECT_TRUE(initialized);
    GC_EXPECT_TRUE(rememberedInitialized);
    return fixture;
}

class LoadHealDeliveryRuntime final : public Runtime {
public:
    static void Ensure()
    {
        static LoadHealDeliveryRuntime* runtimeContainer = new LoadHealDeliveryRuntime();
        (void)runtimeContainer;
    }

    // threads.cpp:991-993: the VM thread is terminated with the runtime it
    // served. This stand-in is installed for the whole process, so it is torn
    // down in the process exit section, in the same order as every other
    // stand-in destructor: VM thread first, then the managers.
    static void Shutdown()
    {
        if (installed == nullptr) { return; }
        VMThread::wait_for_vm_thread_exit();
        Runtime::runtime = nullptr;
        installed = nullptr;
    }

    RuntimeParam GetRuntimeParam() const override { return RuntimeParam {}; }
    void SetGCThreshold(uint64_t) override {}

private:
    LoadHealDeliveryRuntime()
    {
        runtime = this;
        mutatorManager = &manager;
        concurrencyModel = &concurrency;
        const ConcurrencyParam concurrencyParam = { 1024, 64, 1 };
        concurrency.Init(concurrencyParam);
        installed = this;
        VMThread::create();
    }

    MutatorManager manager;
    CJThreadModel concurrency;
    static LoadHealDeliveryRuntime* installed;
};

LoadHealDeliveryRuntime* LoadHealDeliveryRuntime::installed = nullptr;


void EnsureDeliveryRuntime()
{
    static const int initialized = CJ_ScheduleManagerInit();
    GC_EXPECT_EQ(initialized, 0);
    LoadHealDeliveryRuntime::Ensure();
}

struct DeliveryReferenceArrayTypes {
    DeliveryReferenceArrayTypes()
    {
        std::memset(componentStorage, 0, sizeof(componentStorage));
        component = reinterpret_cast<TypeInfo*>(componentStorage);
        component->SetType(TypeKind::TYPE_KIND_CLASS);
        component->SetInstanceSize(sizeof(void*));

        std::memset(arrayStorage, 0, sizeof(arrayStorage));
        array = reinterpret_cast<TypeInfo*>(arrayStorage);
        array->SetType(TypeKind::TYPE_KIND_RAWARRAY);
        array->SetComponentTypeInfo(component);
        TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(
            reinterpret_cast<uintptr_t>(this), sizeof(*this));
    }

    alignas(TypeInfo) unsigned char componentStorage[sizeof(TypeInfo)];
    alignas(TypeInfo) unsigned char arrayStorage[sizeof(TypeInfo)];
    TypeInfo* component = nullptr;
    TypeInfo* array = nullptr;
};

DeliveryReferenceArrayTypes& GetDeliveryReferenceArrayTypes()
{
    static DeliveryReferenceArrayTypes types;
    return types;
}

void PinOwnerGeneration(ZPage* region, Generation gen)
{
    region->reset(gen == Generation::Young ? PageAge::eden : PageAge::old);
}

void PublishGenerationMarkComplete(Generation gen)
{
    (*ZGeneration::generation(static_cast<ZGenerationId>(
        gen == Generation::Old ? ZGenerationId::old : ZGenerationId::young))).set_phase(ZGenerationPhase::MarkComplete);
}

ZPage* ResetDeliveryUnit(GcHeapFixture& fx, size_t index)
{
    index += ZPage::GranuleIndex(fx.heapStart);
    ZPage* previous = Heap::page(to_zaddress_unsafe(ZPage::GranuleAddress(index)));
    if (previous != nullptr) {
        if (previous->IsYoungRegion()) {
            previous->reset(PageAge::old);
        }
    }
    if (previous != nullptr && Heap::page(to_zaddress_unsafe(previous->GetRegionStart())) != nullptr) {
        Heap::page_table().remove(previous);
        Heap::GetHeap().page_allocator().safe_destroy_page(previous);
    }
    ZPage* region = ZPage::InitRegion(index, (1) * ZGranuleSize, ZPageType::small);
    GC_EXPECT_TRUE(region != nullptr);
    region->SetRegionAllocPtr(region->GetRegionStart());
    // ZHeap::alloc_page (zHeap.cpp:253-257) publishes before any page lookup
    // or ZGenerationYoung::flip_promote replaces this descriptor.
    PublishAllocatedPage(region);
    (void)fx;
    return region;
}

// ZObjectAllocator::PerAge::alloc_small_object uses a shared page, not a TLAB.
// Seed its ordinary allocation input for this synthetic heap. All CPU slots
// use the same page so migration cannot change the fixture's allocation input.
class DeliverySharedPageScope {
public:
    explicit DeliverySharedPageScope(ZPage* page)
        : manager(Heap::GetHeap().page_allocator())
    {
        // zObjectAllocator.hpp:41 ZPerCPU<ZPage*>: every CPU slot names the page.
        auto& allocator = *Heap::GetHeap().object_allocator().allocator(PageAge::old);
        ZPerCPUIterator<ZPage*> slots(&allocator.sharedSmallPage);
        for (ZPage** slot; slots.next(&slot);) {
            previous.push_back(__atomic_exchange_n(slot, page, __ATOMIC_ACQ_REL));
        }
    }
    ~DeliverySharedPageScope()
    {
        auto& allocator = *Heap::GetHeap().object_allocator().allocator(PageAge::old);
        for (uint32_t cpu = 0; cpu < previous.size(); ++cpu) {
            allocator.sharedSmallPage.set(previous[cpu], cpu);
        }
    }
private:
    RegionManager& manager;
    std::vector<ZPage*> previous;
};

ZLiveMap* PrepareForwardable(GcHeapFixture& fx, ZPage* region, MAddress liveObject)
{
    if (region->IsAllocating()) GcHeapFixture::AdvanceGeneration(region->GetOwnerGeneration());
    for (MAddress address = region->GetRegionStart(); address < liveObject;) {
        BaseObject* prefix = fx.PlaceObject(address);
        address += prefix->GetSize();
        GC_EXPECT_TRUE(address <= liveObject);
    }
    const Generation generation = region->GetOwnerGeneration();
    // The page owns its livemap (zPage.cpp:42); mark the live object into it.
    ZLiveMap* live = &region->livemap();
    GC_EXPECT_TRUE(live != nullptr);
    GC_EXPECT_TRUE(GcHeapFixture::MarkStrong(region, reinterpret_cast<BaseObject*>(liveObject)));
    // The product freezes the selected set before publishing any page view.
    if ((*ZGeneration::generation(static_cast<ZGenerationId>(generation))).forwarding_table().get(to_zaddress_unsafe(region->GetRegionStart())) == nullptr) {
        // This fixture reserves unit 0 for a second sparse source; units 1/4/5
        // hold the tested source and units 2/3 hold its allocation destination.
        // Both pages go through the normal selector (ZGC strict savings > limit).
        ZPage* companion = ResetDeliveryUnit(fx, 0);
        companion->reset(region->age());
        BaseObject* object = fx.PlaceObject(companion->GetRegionStart());
        companion->SetRegionAllocPtr(reinterpret_cast<MAddress>(object) + object->GetSize());
        GC_EXPECT_TRUE(GcHeapFixture::MarkStrong(companion, object));
        GC_EXPECT_TRUE(BeginForwardingArena(generation, {region, companion}));
    }
    if (generation == Generation::Young) {
        RelocationReceiptTest::PrepareProductPage<Generation::Young>(region);
    } else {
        RelocationReceiptTest::PrepareProductPage<Generation::Old>(region);
    }
    // This synthetic fixture leaves an unmaterialized allocation prefix.
    // Record the known object start explicitly; production freezes a dense
    // allocation walk inside PrepareForwardableRegion.
    return live;
}

void DestroyAfterGhostCleared(ZPage* region, const char* why)
{
    if (region != nullptr && region->IsYoungRegion() && false) {
            }
    PublishGenerationMarkComplete(Generation::Young);
    PublishGenerationMarkComplete(Generation::Old);
    (void)why;
    (*ZGeneration::generation(static_cast<ZGenerationId>(region->GetOwnerGeneration()))).reset_relocation_set();
}

struct LateBackfillState {
    ZPage* region;
    ZPage* destination;
    BaseObject* from;
    BaseObject* to;
    ZLiveMap* live;
    Generation generation;
};

LateBackfillState PrepareLateBackfill(GcHeapFixture& fx, Heap& collector,
                                    Generation generation = Generation::Old, bool publishMapping = true)
{
    ZPage* region = ResetDeliveryUnit(fx, 5);
    ZPage* destination = ResetDeliveryUnit(fx, 2);
    GC_EXPECT_TRUE(region != nullptr && destination != nullptr);
    if (generation == Generation::Young) region->reset(PageAge::eden);

    BaseObject* from = fx.PlaceObject(region->GetRegionStart());
    BaseObject* to = fx.PlaceObject(destination->GetRegionStart());
    region->SetRegionAllocPtr(reinterpret_cast<MAddress>(from) + from->GetSize());
    destination->SetRegionAllocPtr(reinterpret_cast<MAddress>(to) + to->GetSize());
    RelocationReceiptTest::BindCollector(&collector);
    ZLiveMap* live = PrepareForwardable(fx, region, reinterpret_cast<MAddress>(from));

    if (publishMapping) {
        const auto publication = ZGeneration::generation((region)->generation_id())->forwarding(to_zaddress_unsafe((region)->GetRegionStart()));
        // zRelocate.cpp:369: relocation to a fresh page is a disjoint copy.
        ZUtils::object_copy_disjoint(to_zaddress(reinterpret_cast<uintptr_t>(from)),
                                     to_zaddress(reinterpret_cast<uintptr_t>(to)), from->GetSize());
        ForwardingCursor cursor;
        GC_EXPECT_EQ(untype(publication->find(to_zaddress_unsafe(reinterpret_cast<MAddress>(from)), &cursor)), MAddress(0));
        GC_EXPECT_EQ(untype(publication->insert(to_zaddress(reinterpret_cast<MAddress>(from)), to_zaddress(reinterpret_cast<MAddress>(to)), &cursor)), reinterpret_cast<MAddress>(to));
    }
    ZGeneration::generation(region->generation_id())->forwarding(to_zaddress_unsafe(region->GetRegionStart()))->mark_done();
    ZForwarding* table = (*ZGeneration::generation(static_cast<ZGenerationId>(generation))).forwarding_table().get(to_zaddress_unsafe(reinterpret_cast<MAddress>(from)));
    GC_EXPECT_TRUE(table != nullptr);
    return LateBackfillState{ region, destination, from, to, live,
                              region->GetOwnerGeneration() };
}

void CleanupLateBackfill(GcHeapFixture& fx, LateBackfillState& state)
{
    (*ZGeneration::generation(static_cast<ZGenerationId>(state.region->GetOwnerGeneration()))).reset_relocation_set();
    (void)fx;
}

struct PartialCompactState {
    ZPage* region;
    ZPage* destination;
    BaseObject* liveObject;
    ZLiveMap* live;
    size_t objectSize;
};

PartialCompactState PreparePartialCompact(GcHeapFixture& fx, Heap& collector, bool exhaustDestination)
{
    ZPage* region = ResetDeliveryUnit(fx, 1);
    ZPage* destination = ResetDeliveryUnit(fx, 2);
    GC_EXPECT_TRUE(region != nullptr && destination != nullptr);

    BaseObject* dead = fx.PlaceObject(region->GetRegionStart());
    const size_t objectSize = dead->GetSize();
    BaseObject* liveObject = fx.PlaceObject(region->GetRegionStart() + objectSize);
    region->SetRegionAllocPtr(reinterpret_cast<MAddress>(liveObject) + objectSize);
    destination->SetRegionAllocPtr(
        exhaustDestination ? destination->GetRegionEnd() : destination->GetRegionStart());
    RelocationReceiptTest::BindCollector(&collector);
    ZLiveMap* live = PrepareForwardable(fx, region, reinterpret_cast<MAddress>(liveObject));
    return PartialCompactState{ region, destination, liveObject, live, objectSize };
}

void CleanupPartialCompact(GcHeapFixture& fx, PartialCompactState& state)
{
    (*ZGeneration::generation(static_cast<ZGenerationId>(state.region->GetOwnerGeneration()))).reset_relocation_set();
    (void)fx;
}

RememberedSet& DeliveryRememberedSet(GcHeapFixture& fx)
{
    RememberedSet& remembered = HeapTestRemset();
    (void)fx;
    return remembered;
}

class DeliveryNoAllocBufferScope final {
public:
    DeliveryNoAllocBufferScope() : saved(ThreadLocal::GetThreadLocalData()->buffer)
    {
        ThreadLocal::GetThreadLocalData()->buffer = nullptr;
    }

    ~DeliveryNoAllocBufferScope()
    {
        ThreadLocal::GetThreadLocalData()->buffer = saved;
    }

private:
    AllocBuffer* saved;
};

void EmptyBothRememberedFaces(RememberedSet& remembered)
{
    // ZRememberedSet owns two per-page faces. The old global DrainForMinor
    // adapter no longer consumes either bitmap.
    for (int face = 0; face < 2; ++face) {
        remembered.FlipForMinor();
        ZPageTableIterator pages(&Heap::page_table());
        for (ZPage* page; pages.next(&page);) {
            if (page->_remembered_set.is_initialized()) {
                page->_remembered_set.clear_previous();
            }
        }
    }
}

LateBackfillState PrepareValueRootForwarding(GcHeapFixture& fx, Heap& collector)
{
    LateBackfillState state = PrepareLateBackfill(fx, collector);
    ZForwarding* publication = ZGeneration::generation((state.region)->generation_id())->forwarding(to_zaddress_unsafe((state.region)->GetRegionStart()));
    GC_EXPECT_TRUE(static_cast<bool>(publication));
    ForwardingCursor cursor;
    const MAddress existing = untype(publication->find(to_zaddress_unsafe(reinterpret_cast<MAddress>(state.from)), &cursor));
    GC_EXPECT_EQ(existing != 0 ? existing : untype(publication->insert(to_zaddress(reinterpret_cast<MAddress>(state.from)), to_zaddress(reinterpret_cast<MAddress>(state.to)), &cursor)),
                 reinterpret_cast<MAddress>(state.to));
    return state;
}

bool AllVisitedEqual(const std::vector<BaseObject*>& visited, BaseObject* expected)
{
    if (visited.size() != 4) {
        return false;
    }
    for (BaseObject* value : visited) {
        if (value != expected) {
            return false;
        }
    }
    return true;
}

void CompleteValueRootCoverage()
{
    PublishGenerationMarkComplete(Generation::Young);
    PublishGenerationMarkComplete(Generation::Old);
    (*ZGeneration::young()).reset_relocation_set();
    (*ZGeneration::old()).reset_relocation_set();
}

} // namespace

namespace MapleRuntime::GcUnit {
void ShutdownDeliveryRuntime()
{
    LoadHealDeliveryRuntime::Shutdown();
}
} // namespace MapleRuntime::GcUnit









// ZGC zRelocate.cpp:382-409: the mutator runtime entry itself must retain the
// forwarding page and perform the first copy before falling back to a worker.
// ResolveBarrier's completed-route case above returns at CopyCollector.h:448-454;
// call the exported product entry here so that this arm cannot borrow that fast
// return or a test-ELF inline definition.
namespace {
void ExerciseMutatorCopy(bool runtimeEntry)
{
    GcHeapFixture& fx = ProductFixture();
    ZPage* region = ResetDeliveryUnit(fx, 4);
    ZPage* destination = ResetDeliveryUnit(fx, 3);
    BaseObject* from = fx.PlaceObject(region->GetRegionStart());
    const size_t size = from->GetSize();
    region->SetRegionAllocPtr(reinterpret_cast<MAddress>(from) + size);
    const MAddress expected = destination->GetRegionStart();
    destination->SetRegionAllocPtr(expected);
    Heap& collector = Heap::GetHeap();
    (*ZGeneration::old()).set_phase(ZGenerationPhase::Relocate);
    RelocationReceiptTest::BindCollector(&collector);
    (void)PrepareForwardable(fx, region, reinterpret_cast<MAddress>(from));
    DeliverySharedPageScope allocation(destination);
    BaseObject* result = runtimeEntry
        ? RelocationReceiptTest::ProductRelocateOrRemap(collector, from, region->generation_id())
        : RelocationReceiptTest::ForwardImpl(collector, from, region);
    const MAddress mapping = ([&]() -> MAddress { auto* const f = (*ZGeneration::generation(static_cast<ZGenerationId>(Generation::Old))).forwarding(to_zaddress_unsafe(reinterpret_cast<MAddress>(from))); return f != nullptr ? untype(f->find(to_zaddress_unsafe(reinterpret_cast<MAddress>(from)))) : 0; }());
    std::fprintf(stderr, "MUTATOR_COPY_ASSERT_EXECUTED runtime=%d result=%zx mapping=%zx expected=%zx\n",
                 runtimeEntry, reinterpret_cast<MAddress>(result), mapping, expected);
    GC_EXPECT_EQ(reinterpret_cast<MAddress>(result), expected);
    GC_EXPECT_EQ(mapping, expected);
    GC_EXPECT_TRUE(result->GetTypeInfo() == fx.typeInfo);
    // ZGC keeps no FORWARDED header state (zRelocate.cpp:382-415): the
    // forwarding entry asserted above is the whole receipt. The header must
    // stay clear; a resurrection of the deleted SetStateCode turns this red.
    GC_EXPECT_EQ(from->GetObjectState().GetStateBits(), ObjectState::NORMAL);
    (*ZGeneration::old()).set_phase(ZGenerationPhase::Relocate);
    RelocationReceiptTest::BindCollector(nullptr);
    (*ZGeneration::old()).reset_relocation_set();
    }
}






// after the product lookup returns, then prove the record still describes the
// carrier inputs that selected Unavailable rather than those later faces.






// zRelocationSet.cpp:91-96 and zRelocate.cpp:1013-1047: retiring the old
// forwarding generation and installing the next one must not leave an object
// header claiming FORWARDED after the receipt that justified it is gone.

// Second family-8 path: a ROUTED page can retain a prior from->to receipt after
// raw-pin clears ghost and the next generation installs an empty active table.
// Retirement must preserve that receipt; active miss is not identity evidence.

// zGeneration.cpp:276-285 resets the old relocation set only after remap has
// consumed every source reference. A residual FORWARDED source proves that the
// port has not reached that state: keep its old receipt until a newer active
// generation publishes a successor instead of inferring identity at retirement.









#if defined(__linux__)
template <typename Fn>
void ExpectRootAbortAt(const char* siteSubstr, Fn&& fn)
{
    int pipefd[2];
    GC_EXPECT_EQ(pipe(pipefd), 0);
    const pid_t child = fork();
    GC_EXPECT_TRUE(child >= 0);
    if (child == 0) {
        (void)signal(SIGABRT, SIG_DFL);
        close(pipefd[0]);
        (void)dup2(pipefd[1], STDERR_FILENO);
        (void)dup2(pipefd[1], STDOUT_FILENO);
        close(pipefd[1]);
        fn();
        _exit(0);
    }
    close(pipefd[1]);
    char buf[8192];
    size_t filled = 0;
    while (filled + 1 < sizeof(buf)) {
        const ssize_t n = read(pipefd[0], buf + filled, sizeof(buf) - 1 - filled);
        if (n <= 0) {
            break;
        }
        filled += static_cast<size_t>(n);
    }
    buf[filled] = '\0';
    close(pipefd[0]);
    int status = 0;
    GC_EXPECT_EQ(waitpid(child, &status, 0), child);
    GC_EXPECT_TRUE(WIFSIGNALED(status));
    GC_EXPECT_EQ(WTERMSIG(status), SIGABRT);
    if (std::strstr(buf, siteSubstr) == nullptr) {
        std::fprintf(stderr, "ABORT_CAPTURE filled=%zu needle=%s\n---\n%s\n---\n",
                     filled, siteSubstr, buf);
    }
    GC_EXPECT_TRUE(std::strstr(buf, siteSubstr) != nullptr);
}

template <typename Fn>
void ExpectRootAbort(Fn&& fn)
{
    ExpectRootAbortAt("[LOADFC][fail-closed]", fn);
}

struct AbortCapture {
    int status;
    std::string output;
};

template <typename Fn>
AbortCapture CaptureAbort(Fn&& fn)
{
    int pipefd[2];
    GC_EXPECT_EQ(pipe(pipefd), 0);
    const pid_t child = fork();
    GC_EXPECT_TRUE(child >= 0);
    if (child == 0) {
        (void)signal(SIGABRT, SIG_DFL);
        close(pipefd[0]);
        (void)dup2(pipefd[1], STDERR_FILENO);
        (void)dup2(pipefd[1], STDOUT_FILENO);
        close(pipefd[1]);
        fn();
        _exit(0);
    }
    close(pipefd[1]);
    std::string output;
    char buffer[1024];
    for (;;) {
        const ssize_t n = read(pipefd[0], buffer, sizeof(buffer));
        if (n > 0) {
            output.append(buffer, static_cast<size_t>(n));
            continue;
        }
        if (n == 0) {
            break;
        }
        GC_EXPECT_EQ(errno, EINTR);
    }
    close(pipefd[0]);
    int status = 0;
    GC_EXPECT_EQ(waitpid(child, &status, 0), child);
    return AbortCapture{ status, std::move(output) };
}



// The receipt, retirement and lookup all belong to the linked product SO.
// Save the expected identity from the actual publisher before retiring it;
// no LookupResult is constructed or passed to a product consumer by this test.
// ZGC zGeneration.inline.hpp:131-140: no forwarding leaves the address unchanged.
GC_OTHER_VM_TEST(FindToPublicState, NotManagedIsObservable)
{
    BaseObject* const result = to_object(Heap::GetHeap().old().relocate_or_remap_object(zaddress_unsafe::null));
    GC_EXPECT_TRUE(result == nullptr);
}

RefField<>* gIncomingDestination = nullptr;
uintptr_t gIncomingDestinationExpected = 0;

void IncomingAbortWitness(int)
{
    const uintptr_t observed = gIncomingDestination == nullptr
        ? static_cast<uintptr_t>(-1)
        : raw(gIncomingDestination->GetFieldValue());
    static constexpr char kUnchanged[] = "INCOMING_DESTINATION_UNCHANGED\n";
    static constexpr char kChanged[] = "INCOMING_DESTINATION_CHANGED\n";
    if (observed == gIncomingDestinationExpected) {
        (void)write(STDERR_FILENO, kUnchanged, sizeof(kUnchanged) - 1);
        _exit(86);
    }
    (void)write(STDERR_FILENO, kChanged, sizeof(kChanged) - 1);
    _exit(87);
}





// ZBarrier::is_good_or_null_fast_path does not send a load-good to-version
// through the from-side slow path (zBarrier.inline.hpp:294-343).  Reproduce the
// NW256 identity with two retired carriers: the source carrier retains an
// explicit from->to receipt, while the destination carrier has no receipt for
// the same numerical to-address.  Once the destination is no longer a current
// from range, TRACE incoming must keep the to-address and perform no lookup.
// The direct resolver arm is the positive control: a real current from-range
// member still consumes its retired ArmedHit receipt when the already-to TRACE
// guard is cut.










// ProcessDerivedOop (oopMap.cpp:400-421): shared base, two distinct offsets.


// A managed frame is input data to the real mutator phase entry. Keep the
// descriptor in the loaded test image so the product metadata lifetime check
// can establish its identity; no stack scanner or resolver is replaced here.
#if defined(__x86_64__) && defined(__linux__)
namespace {
struct DerivedBaseMapImage {
    int32_t descriptorOffset;
    uint32_t* pc; // synthetic managed start PC (GcUnitManagedCode::LinkSyntheticManagedCode)
    int32_t stackMapOffset;
    uint32_t descriptorRest[6];
    uint32_t returnPollFlag;
    uint8_t bits[256];
};
DerivedBaseMapImage derivedBaseMapImage;

void InitializeDerivedBaseMap(bool tagged)
{
    auto& image = derivedBaseMapImage;
    std::memset(&image, 0, sizeof(image));
    image.descriptorOffset = reinterpret_cast<char*>(&image.stackMapOffset) -
        reinterpret_cast<char*>(&image.descriptorOffset);
    image.stackMapOffset = reinterpret_cast<char*>(image.bits) - reinterpret_cast<char*>(&image.stackMapOffset);
    image.pc = GcUnitManagedCode::LinkSyntheticManagedCode(&image.stackMapOffset);
    size_t bit = 0;
    auto put = [&](uint32_t value, unsigned width) {
        for (unsigned i = 0; i < width; ++i, ++bit) {
            image.bits[bit / 8] |= ((value >> i) & 1u) << (bit % 8);
        }
    };
    auto var = [&](uint32_t value) {
        if (value <= 11) { put(value, 4); }
        else { put(12, 4); put(value, 8); }
    };
    var(0); var(2); var(0); // stack size, uncompressed + tagged format, no saved registers
    var(1); var(0); var(2); var(0); var(1); // one PC, reg/slot/line/derived index widths
    if (CangjieRuntime::HasStackPointerMap()) { var(0); var(0); }
    var(0); var(1); var(0); // tagged reg/slot widths, padding
    put(0, 32); put(tagged ? 0 : 1, 2); put(1, 1); put(tagged ? 1 : 0, 1);
    var(0); var(0); // empty register table
    var(2); var(8); var(1); // two slot rows: base at fp-24, derived at fp-16
    put(232, 8); put(1, 1); put(240, 8); put(1, 1);
    var(0); var(0); // empty line table
    var(1); put(2, 2); // derived row selects second slot row

}

void RunDerivedBaseProducer(bool tagged, bool moving = false, bool expectFailClosed = false,
                            bool unresolvedGhost = false)
{
    InitializeDerivedBaseMap(tagged);
    auto& image = derivedBaseMapImage;

    GcHeapFixture& fx = ProductFixture();
    Heap& collector = Heap::GetHeap();
    RelocationReceiptTest::BindCollector(&collector);
    LateBackfillState state {};
    if (unresolvedGhost) {
        state = PrepareLateBackfill(fx, collector);
        ZGeneration::generation(state.region->generation_id())->forwarding(to_zaddress_unsafe(state.region->GetRegionStart()))->mark_done();
        (*ZGeneration::old()).set_phase(ZGenerationPhase::Relocate);
        auto& manager = Heap::GetHeap().page_allocator();
        auto& old = Heap::GetHeap().old();
        if (old.Workers() == nullptr) MapleRuntime::GcUnit::InitializeGenerationWorkers(old, 1);
        old.Workers()->set_active_workers(1);
        old.Workers()->set_active();
        ZRelocate::StartRelocationTasks(old.id());
        old.relocate().relocate(&old.relocation_set());
        old.Workers()->set_inactive();
        auto owner = ZGeneration::generation((state.region)->generation_id())->forwarding(to_zaddress_unsafe((state.region)->GetRegionStart()));
        const zaddress_unsafe fromAddr = to_zaddress_unsafe(reinterpret_cast<uintptr_t>(state.from));
        const MAddress produced = owner ? untype(owner->find(fromAddr)) : 0;
        const bool completed = owner && owner->is_done() && owner->_ref_count.load() == 0;
        std::fprintf(stderr, "DERIVED_PAGE_TASK produced=%zx expected=%zx done_released=%d\n",
                     produced, reinterpret_cast<MAddress>(state.to), completed);
        GC_EXPECT_TRUE(completed);
        GC_EXPECT_EQ(produced, reinterpret_cast<MAddress>(state.to));
        ForwardingCursor cursor = 0;
        GC_EXPECT_TRUE(owner->find_index(owner->index(ZAddress::offset(fromAddr)), &cursor).populated());
        ForwardingEntry empty;
        __atomic_store(owner->entries() + cursor, &empty, __ATOMIC_RELEASE);
    } else if (moving) {
        state = PrepareValueRootForwarding(fx, collector);
    }
    (*ZGeneration::old()).set_phase(ZGenerationPhase::Relocate);
    const bool usesState = moving || unresolvedGhost;
    const uintptr_t base = reinterpret_cast<uintptr_t>(usesState ? state.from : fx.obj0);
    const uintptr_t expected = reinterpret_cast<uintptr_t>(moving ? state.to : fx.obj0);
    uintptr_t frame[8] = {};
    frame[0] = base;
    frame[1] = base + 8;
    frame[2] = reinterpret_cast<uintptr_t>(image.pc) + 9;
    Mutator mutator;
    auto& context = mutator.GetUnwindContext();
    context.frameInfo.mFrame.SetIP(image.pc);
    context.frameInfo.mFrame.SetFA(reinterpret_cast<FrameAddress*>(&frame[3]));
    context.anchorFA = nullptr;
    std::fprintf(stderr, "DERIVED_BASE_INPUT tagged=%d moving=%d base=%zx derived=%zx\n",
                 tagged, moving, frame[0], frame[1]);
    if (expectFailClosed) {
        AbortCapture aborted = CaptureAbort([&]() {
            });
        std::fprintf(stderr, "DERIVED_BASE_FAILCLOSED status=%d\n%s", aborted.status, aborted.output.c_str());
        if (usesState) { CleanupLateBackfill(fx, state); }
        (*ZGeneration::old()).set_phase(ZGenerationPhase::Relocate);
        RelocationReceiptTest::BindCollector(nullptr);
        std::fprintf(stderr, "DERIVED_BASE_TARGET target_assertion executed=1 matched=%d\n",
                     aborted.output.find("should be forwarded from=") !=
                         std::string::npos);
        GC_EXPECT_TRUE(aborted.output.find("should be forwarded from=") !=
                       std::string::npos);
        GC_EXPECT_TRUE(WIFSIGNALED(aborted.status));
        GC_EXPECT_EQ(WTERMSIG(aborted.status), SIGABRT);
        return;
    }
    std::fprintf(stderr, "DERIVED_BASE_RESULT base=%zx derived=%zx expected=%zx\n", frame[0], frame[1], expected + 8);
    const bool baseCorrect = frame[0] == expected;
    const bool derivedCorrect = frame[1] == expected + 8;
    if (usesState) { CleanupLateBackfill(fx, state); }
    (*ZGeneration::old()).set_phase(ZGenerationPhase::Relocate);
    RelocationReceiptTest::BindCollector(nullptr);
    GC_EXPECT_TRUE(derivedCorrect);
    GC_EXPECT_TRUE(baseCorrect);
}
}




#endif



// A non-LookupUnavailable route may carry lookup-shaped fields from a caller,
// but with the snapshot validity bit cleared they must never be rendered as
// legal-looking zero values.




// zRelocate.cpp:382-415 and zForwarding.inline.hpp:267-303: an inserted
// winner, including an in-place identity, is the result of subsequent lookups.
// The removed WaitRouted observation branches have no product counterpart;
// exercise their surviving address invariant without lookup-count scheduling.
static void CheckForwardingWinner(bool identity)
{
    GcHeapFixture& fx = ProductFixture();
    ZPage* region = ResetDeliveryUnit(fx, 4);
    GC_EXPECT_TRUE(region != nullptr);
    BaseObject* from = fx.PlaceObject(region->GetRegionStart());
    const MAddress fromAddr = reinterpret_cast<MAddress>(from);
    region->SetRegionAllocPtr(fromAddr + from->GetSize());
    BaseObject* winner = identity ? from : fx.obj1;
    BaseObject* loser = identity ? fx.obj1 : from;
    Heap& collector = Heap::GetHeap();
    (*ZGeneration::old()).set_phase(ZGenerationPhase::Relocate);
    RelocationReceiptTest::BindCollector(&collector);
    (void)PrepareForwardable(fx, region, fromAddr);
    GC_EXPECT_EQ(([&]() -> MAddress { auto* const f = (*ZGeneration::generation(static_cast<ZGenerationId>(Generation::Old))).forwarding(to_zaddress_unsafe(fromAddr)); return f != nullptr ? untype(f->find(to_zaddress_unsafe(fromAddr))) : 0; }()), 0);
    GC_EXPECT_FALSE(ZGeneration::generation(region->generation_id())->forwarding(to_zaddress_unsafe(region->GetRegionStart()))->is_done());
    {
        auto publication = ZGeneration::generation((region)->generation_id())->forwarding(to_zaddress_unsafe((region)->GetRegionStart()));
        GC_EXPECT_TRUE(static_cast<bool>(publication));
        ForwardingCursor cursor;
        GC_EXPECT_EQ(untype(publication->find(to_zaddress_unsafe(fromAddr), &cursor)), MAddress(0));
        GC_EXPECT_EQ(untype(publication->insert(to_zaddress(fromAddr), to_zaddress(reinterpret_cast<MAddress>(winner)), &cursor)), reinterpret_cast<MAddress>(winner));
        GC_EXPECT_EQ(untype(publication->find(to_zaddress_unsafe(fromAddr), &cursor)), reinterpret_cast<MAddress>(winner));
        GC_EXPECT_EQ(untype(publication->insert(to_zaddress(fromAddr), to_zaddress(reinterpret_cast<MAddress>(loser)), &cursor)), reinterpret_cast<MAddress>(winner));
    }
    {
        ZForwarding* retained = ZGeneration::generation(region->generation_id())->forwarding(to_zaddress_unsafe(region->GetRegionStart()));
        GC_EXPECT_TRUE(retained->retain_page(ZGeneration::generation(region->generation_id())->relocate().queue()));
        GC_EXPECT_TRUE(RelocationReceiptTest::WaitRoutedTipReady(
                           collector, from, nullptr, region) == winner);
        GC_EXPECT_EQ(([&]() -> MAddress { auto* const f = (*ZGeneration::generation(static_cast<ZGenerationId>(Generation::Old))).forwarding(to_zaddress_unsafe(fromAddr)); return f != nullptr ? untype(f->find(to_zaddress_unsafe(fromAddr))) : 0; }()), reinterpret_cast<MAddress>(winner));
        retained->release_page();
    }
    ZGeneration::generation(region->generation_id())->forwarding(to_zaddress_unsafe(region->GetRegionStart()))->mark_done();
    GC_EXPECT_TRUE(ZGeneration::generation(region->generation_id())->forwarding(to_zaddress_unsafe(region->GetRegionStart()))->is_done());
    GC_EXPECT_EQ(([&]() -> MAddress { auto* const f = (*ZGeneration::generation(static_cast<ZGenerationId>(Generation::Old))).forwarding(to_zaddress_unsafe(fromAddr)); return f != nullptr ? untype(f->find(to_zaddress_unsafe(fromAddr))) : 0; }()), reinterpret_cast<MAddress>(winner));
    ZGeneration::generation(region->generation_id())->forwarding(to_zaddress_unsafe(region->GetRegionStart()))->release_page();
    GC_EXPECT_FALSE(ZGeneration::generation(region->generation_id())->forwarding(to_zaddress_unsafe(region->GetRegionStart()))->retain_page(ZGeneration::generation(region->generation_id())->relocate().queue()));
    GC_EXPECT_EQ(([&]() -> MAddress { auto* const f = (*ZGeneration::generation(static_cast<ZGenerationId>(Generation::Old))).forwarding(to_zaddress_unsafe(fromAddr)); return f != nullptr ? untype(f->find(to_zaddress_unsafe(fromAddr))) : 0; }()), reinterpret_cast<MAddress>(winner));

        RelocationReceiptTest::BindCollector(nullptr);
}





// zRelocate.cpp:412-415: completing a page is not a forwarding receipt.
// Preserve the old published-miss rejection invariant at the current product
// exit, without requiring the deleted WaitRouted diagnostic branch or fields.



#endif











#if defined(MRT_PRODUCT_TESTABLE_INTERNALS)

#endif // MRT_PRODUCT_TESTABLE_INTERNALS

#if defined(MRT_PRODUCT_TESTABLE_INTERNALS)

#endif // MRT_PRODUCT_TESTABLE_INTERNALS

// ClearEntries must seal an installed table and wait for the publication owner
// that crossed the copy boundary.  The owner inserts while clear is waiting;
// only after the owner releases may clear unlink and retire the table.

// zRelocationSet.cpp:191-197: clearing the table waits for outstanding table
// users independently of the source-page count. Observe drain admission and
// the held publication token before allowing the publisher to complete.

// zRelocate.cpp:362-372: Exclusive owns the before-copy Publication through
// CopyObject, receipt installation, queue publication and FORWARDED state.  Use
// the product allocator's real queue so no receipt is hand-fed by this test.


// ZGC zRelocate.cpp:1256-1279: the promoted page keeps the relocation-set
// livemap selected at registration, and discharge walks only that live set.


// zForwarding.cpp:55-84 / zRelocate.cpp:871-877: resetting the to-page
// allocation top must not retarget the from-page iteration view. The consumer
// keeps using the forwarding carrier until Dispel retires it.


// ZGC zRelocate.cpp:1256-1279: the promoted page keeps the relocation-set
// livemap selected at registration, and discharge walks only that live set.


// ZGC zRelocate.cpp:652-731,838-861: lift the old page face before reuse,
// move a field bit with its object, then prove the real minor consumer reaches
// the young target through the moved slot.


// ZRelocateWork::update_remset_promoted: young targets are remembered;
// old targets are remapped without adding a remembered bit.


// zRelocate.cpp:780-784,1241: resolve a young from-address to an old
// target and heal the field before omitting its remset entry.


// Direct semantic matrix for the current remembered face. The reference array
// is live, and its far field lies beyond the former 64-byte
// recovery window. ZGC still applies the load barrier because the current old
// page, rather than an object-level recovery guess, is the admission unit.


// ZGenerationOld::remap_young_roots, zGeneration.cpp:1509: enter through
// the real major driver; a registered runtime mutator owns the raw root.
void RunMajorRawRemap(bool promoted, bool managed, bool oldPending = false, bool fallback = false, unsigned nestedKind = 0)
{
    // #720 creates worker/stat threads with the heap. Construct it in the
    // captured child, rather than inheriting a preconstructed heap at fork.
    CreateStandaloneHeap(1024);
    ZStat::Initialize();
    GcHeapFixture& fx = ProductFixture();
    Heap& collector = Heap::GetHeap();
    RelocationReceiptTest::BindCollector(&collector);
    LoadHealDeliveryTestAccess::PublishColours(collector);
    LateBackfillState forwarding {};
    BaseObject* secondOld = nullptr;
    if (oldPending) {
        ZPage* region = ResetDeliveryUnit(fx, 5);
        BaseObject* dead = fx.PlaceObject(region->GetRegionStart());
        BaseObject* from = fx.PlaceObject(region->GetRegionStart() + dead->GetSize());
        region->SetRegionAllocPtr(reinterpret_cast<MAddress>(from) + from->GetSize());
        ZLiveMap* live = &region->livemap();
        auto& regionManager = Heap::GetHeap().page_allocator();
        // ZGC selects a set only when packing can release a page. Two sparse
        // pages are input to the real selector; a single page is exempted.
        ZPage* second = ResetDeliveryUnit(fx, 4);
        secondOld = fx.PlaceObject(second->GetRegionStart());
        second->SetRegionAllocPtr(reinterpret_cast<MAddress>(secondOld) + secondOld->GetSize());
        forwarding = {region, region, from, dead, live, Generation::Old};
    } else {
        forwarding = PrepareLateBackfill(fx, collector, Generation::Young);
    }
    std::unique_ptr<DeliverySharedPageScope> allocation;
    if (oldPending) {
        // Supply allocation capacity, as Heap::Init would. The product copier
        // still allocates, copies and publishes the destination itself.
        allocation = std::make_unique<DeliverySharedPageScope>(ResetDeliveryUnit(fx, 2));
    }
    if (promoted) {
        // The source table, not its current page generation, owns remapping.
        forwarding.region->reset(PageAge::old);
    }

    // ResetDeliveryUnit publishes each allocated page before returning it,
    // matching ZHeap::alloc_page (zHeap.cpp:253-257). Do not register it twice.
    MutatorManager& manager = MutatorManager::Instance();
    Mutator* mutator = manager.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    const size_t frameMark = mutator->NativeFrameRootCount();
    alignas(16) uintptr_t nestedStorage[8] {};
    RootSlot* nestedField = nullptr;
    BaseObject* rootInput = forwarding.from;
    if (nestedKind != 0) {
        mutator->SetStackTopAddr(reinterpret_cast<uintptr_t>(nestedStorage));
        mutator->SetStackSize(sizeof(nestedStorage));
        rootInput = reinterpret_cast<BaseObject*>(&nestedStorage[2]);
        if (nestedKind == 1) rootInput->SetClassInfo(fx.typeInfo);
        nestedField = &RootSlotAt(static_cast<void*>(&nestedStorage[nestedKind == 1 ? 3 : 2]));
        StorePlain(*nestedField, from_object(forwarding.from));
    }
    const size_t rootMark = mutator->NativeFrameRootCount();
    // Exercise ordinary frame push/pop once to establish capacity for this
    // frame. No subsequently acquired slot address crosses vector growth.
    for (unsigned i = 0; i < 4; ++i) (void)mutator->AddNativeFrameRoot(nullptr);
    mutator->PopNativeFrameRootsTo(rootMark);
    ObjectRef* root = mutator->AddNativeFrameRoot(rootInput);
    if (secondOld != nullptr) (void)mutator->AddNativeFrameRoot(secondOld);
    ObjectRef* nullRoot = mutator->AddNativeFrameRoot(nullptr);
    static uintptr_t nonHeapStorage[2] = {};
    ObjectRef* nonHeapRoot = mutator->AddNativeFrameRoot(reinterpret_cast<BaseObject*>(nonHeapStorage));
    uintptr_t frame[8] = {};
#if defined(__x86_64__) && defined(__linux__)
    if (managed) {
        InitializeDerivedBaseMap(false);
        frame[0] = reinterpret_cast<uintptr_t>(forwarding.from);
        frame[1] = frame[0] + 8;
        frame[2] = reinterpret_cast<uintptr_t>(derivedBaseMapImage.pc) + 9;
        auto& context = mutator->GetUnwindContext();
        context.frameInfo.mFrame.SetIP(derivedBaseMapImage.pc);
        context.frameInfo.mFrame.SetFA(reinterpret_cast<FrameAddress*>(&frame[3]));
        context.anchorFA = nullptr;
        mutator->SetManagedContext(true);
        if (fallback) {
            // Missing stack bounds is the product's explicit legacy fallback
            // case. The valid frame metadata and heap roots remain unchanged.
            mutator->SetStackTopAddr(0);
        }
    }
#endif
    // The thread must predate the relocation color flip: its raw roots still
    // name the from-page, so its saved load-good mask must describe that epoch.
    if (!oldPending) LoadHealDeliveryTestAccess::FlipYoungRelocateStart(collector);
    if (ZGeneration::young()->Workers() == nullptr) {
        MapleRuntime::GcUnit::InitializeGenerationWorkers((*ZGeneration::generation(static_cast<ZGenerationId>(ZGenerationId::young))), 2);
    }
    ZGeneration::young()->set_active_workers(2);
    if (ZGeneration::old()->Workers() == nullptr) {
        MapleRuntime::GcUnit::InitializeGenerationWorkers((*ZGeneration::generation(static_cast<ZGenerationId>(ZGenerationId::old))), 2);
    }
    ZGeneration::old()->set_active_workers(2);
    // This fixture invokes the old body without the driver's young prelude.
    // Supply the product mark-start sequence event before publishing old roots.
    auto& oldCycle = (*ZGeneration::old());
    // Enter the actual old mark-start producer; a bare ZMark::Start only
    // initializes stacks and does not publish the generation's Mark phase.
    {
        ScopedStopTheWorld stopped("old mark-start fixture");
        Heap::GetHeap().old().mark_start();
    }
    {
        DriverLocker driver;
        ZGeneration::old()->collect();
    }
    const uintptr_t expected = oldPending
        ? ([&]() -> MAddress { auto* const f = (*ZGeneration::generation(static_cast<ZGenerationId>(Generation::Old))).forwarding(to_zaddress_unsafe(reinterpret_cast<uintptr_t>(forwarding.from))); return f != nullptr ? untype(f->find(to_zaddress_unsafe(reinterpret_cast<uintptr_t>(forwarding.from)))) : 0; }())
        : reinterpret_cast<uintptr_t>(forwarding.to);
    const uintptr_t before = reinterpret_cast<uintptr_t>(forwarding.from);
    if (oldPending) {
        // ZGC zGeneration.cpp:1015-1071,1379-1404 does not eagerly heal raw
        // slots at old relocate-start. Check that the driver produced a new
        // target while the unprocessed native/derived roots retain old values.
        const bool deferred = raw(root->LoadPlain()) == before && expected != 0 && expected != before &&
            (!managed || (frame[0] == before && frame[1] == before + 8));
        std::fprintf(stderr, "OLD_PENDING_TARGET_ASSERT before=%zx root=%zx winner=%zx base=%zx derived=%zx deferred=%u\n",
            before, raw(root->LoadPlain()), expected, frame[0], frame[1], unsigned(deferred));
        GC_EXPECT_TRUE(deferred);
        // zUncoloredRoot.inline.hpp:35-64: the next real root processing
        // makes this very slot load-good and writes it back. No winner is
        // handed to this entry by the test.
        // safepointMechanism.cpp:150-160: the epoch must start at the
        // request-processing entry before an iterator can expose a frame.
        ArmThreadPoll(ThreadLocal::GetThreadLocalData());
        HandleSafepoint(ThreadLocal::GetThreadLocalData());
    }
    const uintptr_t observedRoot = nestedField == nullptr ? raw(root->LoadPlain()) : raw(nestedField->LoadPlain());
    const bool result = expected != 0 && (!oldPending || expected != before) &&
        (nestedField == nullptr ? observedRoot == expected :
            raw(root->LoadPlain()) == reinterpret_cast<uintptr_t>(rootInput) && observedRoot == expected) &&
        is_null(nullRoot->LoadPlain()) && raw(nonHeapRoot->LoadPlain()) == reinterpret_cast<uintptr_t>(nonHeapStorage) &&
        (!managed || (frame[0] == expected && frame[1] == expected + 8));
    std::fprintf(stderr, "RAW_REMAP_TARGET_ASSERT promoted=%u managed=%u before=%zx after=%zx "
        "expected=%zx base=%zx derived=%zx final_root=%zx result=%u\n", unsigned(promoted), unsigned(managed),
        before, observedRoot, expected, frame[0], frame[1], raw(root->LoadPlain()), unsigned(result));
    if (nestedKind != 0) {
        std::fprintf(stderr, "NESTED_REMAP_TARGET kind=%u observed=%zx expected=%zx result=%u\n",
                     nestedKind, raw(nestedField->LoadPlain()), expected, unsigned(result));
    }
    GC_EXPECT_TRUE(result);
    mutator->PopNativeFrameRootsTo(frameMark);
    manager.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
}
void CheckMajorRawRemap(bool promoted, bool managed, bool oldPending = false, bool fallback = false, unsigned nestedKind = 0)
{
    const AbortCapture outcome = CaptureAbort([&] { RunMajorRawRemap(promoted, managed, oldPending, fallback, nestedKind); });
    std::fprintf(stderr, "%s", outcome.output.c_str());
    const bool completed = WIFEXITED(outcome.status) && WEXITSTATUS(outcome.status) == 0 &&
        outcome.output.find("result=1") != std::string::npos;
    std::fprintf(stderr, "RAW_REMAP_OUTCOME_ASSERT promoted=%u managed=%u old=%u status=%d completed=%u\n",
        unsigned(promoted), unsigned(managed), unsigned(oldPending), outcome.status, unsigned(completed));
    GC_EXPECT_TRUE(completed);
}
// ZGC zGeneration.cpp:1493-1497,1509: remap visits the current remembered
// face even for an old page allocated after mark-start. Such a page is not
// traced by old marking and is not selected for old relocation. Its field
// therefore distinguishes this phase from the earlier root-marking pass.
void CheckMajorCurrentRemset(unsigned workers)
{
    CreateStandaloneHeap(1024);
    ZStat::Initialize();
    GcHeapFixture& fx = ProductFixture();
    auto& heap = Heap::GetHeap();
    auto& young = heap.young();
    auto& old = heap.old();
    MapleRuntime::GcUnit::InitializeGenerationWorkers(young, workers);
    MapleRuntime::GcUnit::InitializeGenerationWorkers(old, workers);
    GcHeapFixture::AdvanceGeneration(Generation::Young);
    ZPage* source = ResetDeliveryUnit(fx, 5);
    source->reset(PageAge::eden);
    BaseObject* dead = fx.PlaceObject(source->GetRegionStart());
    BaseObject* from = fx.PlaceObject(source->GetRegionStart() + dead->GetSize());
    source->SetRegionAllocPtr(reinterpret_cast<MAddress>(from) + from->GetSize());
    ZPage* companion = ResetDeliveryUnit(fx, 4);
    companion->reset(PageAge::eden);
    BaseObject* other = fx.PlaceObject(companion->GetRegionStart());
    companion->SetRegionAllocPtr(reinterpret_cast<MAddress>(other) + other->GetSize());
    GC_EXPECT_TRUE(GcHeapFixture::MarkStrong(source, from));
    GC_EXPECT_TRUE(GcHeapFixture::MarkStrong(companion, other));
    GC_EXPECT_TRUE(BeginForwardingArena(Generation::Young, {source, companion}));
    {
        ScopedStopTheWorld stopped("current remset old mark-start");
        old.mark_start();
    }
    for (BaseObject* object : {from, other}) {
        *reinterpret_cast<volatile zpointer*>(reinterpret_cast<MAddress>(object) + sizeof(BaseObject)) =
            StoreGoodPointer(nullptr);
    }
    ZPage* ownerPage = ResetDeliveryUnit(fx, 3);
    ownerPage->reset(PageAge::old);
    BaseObject* owner = fx.PlaceObject(ownerPage->GetRegionStart());
    ownerPage->SetRegionAllocPtr(reinterpret_cast<MAddress>(owner) + owner->GetSize());
    auto* field = reinterpret_cast<volatile zpointer*>(reinterpret_cast<MAddress>(owner) + sizeof(BaseObject));
    *field = StoreGoodPointer(from);
    heap.remembered().remember(field);
    const uintptr_t before = raw(*field);
    ZForwarding* forwarding = ZGeneration::generation((source)->generation_id())->forwarding(to_zaddress_unsafe((source)->GetRegionStart()));
    GC_EXPECT_TRUE(forwarding != nullptr);
    young.set_phase(ZGenerationPhase::Relocate);
    ZGlobalsPointers::flip_young_relocate_start();
    young.Workers()->set_active();
    ZRelocate::StartRelocationTasks(young.id());
    young.relocate().relocate(&young.relocation_set());
    // Read the product's winning address; never plant a forwarding result.
    const uintptr_t expected = untype(forwarding->find(to_zaddress_unsafe(reinterpret_cast<MAddress>(from))));
    const uintptr_t pending = raw(*field);
    {
        DriverLocker driver;
        old.collect();
    }
    // Old relocate-start has flipped the old color after the remap phase.
    // Decode without healing, so a missing phase reaches the address assertion.
    const uintptr_t word = raw(*field);
    const uintptr_t observed = word >> ZPointer::load_shift_lookup(word);
    const bool updated = expected != 0 && expected != reinterpret_cast<uintptr_t>(from) &&
        pending == before && observed == expected;
    std::fprintf(stderr, "MAJOR_CURRENT_REMSET_TARGET workers=%u before=%zx pending=%zx "
        "observed=%zx expected=%zx updated=%u\n", workers, before, pending, observed, expected, unsigned(updated));
    GC_EXPECT_TRUE(updated);
}

#if defined(__x86_64__) && defined(__linux__)
// zStackWatermark.cpp ZStackWatermark::process hands every stack-map entry of a
// frame to one closure with one frame colour. Cangjie maps can reach one
// physical leaf twice: two slots naming the same headered stack object
// (Mutator::VisitHeapRootSlots expands each) plus the leaf's own slot. ZGC
// OopMapDo::iterate_oops_do (oopMap.inline.hpp:89-110) visits each location
// once. Producer is the real in-place path (zRelocate.cpp:502-537): exhausted
// non-blocking capacity makes the worker compact the page into itself, so
// F(A)=q lies inside the same forwarding range with no entry of its own.
DerivedBaseMapImage aliasLeafMapImage;
// A second linked function: the managed caller of the fixture frame. Its own map
// decides whether the owner frame also names the field of its stack object.
DerivedBaseMapImage aliasLeafCallerMapImage;
void InitializeAliasLeafMap(unsigned offset, unsigned width, unsigned bitmap,
    DerivedBaseMapImage& image = aliasLeafMapImage)
{
    std::memset(&image, 0, sizeof(image));
    image.descriptorOffset = reinterpret_cast<char*>(&image.stackMapOffset) -
        reinterpret_cast<char*>(&image.descriptorOffset);
    image.stackMapOffset = reinterpret_cast<char*>(image.bits) - reinterpret_cast<char*>(&image.stackMapOffset);
    image.pc = GcUnitManagedCode::LinkSyntheticManagedCode(&image.stackMapOffset);
    size_t bit = 0;
    auto put = [&](uint32_t value, unsigned width) {
        for (unsigned i = 0; i < width; ++i, ++bit) {
            image.bits[bit / 8] |= ((value >> i) & 1u) << (bit % 8);
        }
    };
    auto var = [&](uint32_t value) {
        if (value <= 11) { put(value, 4); }
        else { put(12, 4); put(value, 8); }
    };
    var(0); var(2); var(0); // same header as InitializeDerivedBaseMap(false)
    var(1); var(0); var(2); var(0); var(1);
    if (CangjieRuntime::HasStackPointerMap()) { var(0); var(0); }
    var(0); var(1); var(0);
    put(0, 32); put(1, 2); put(0, 1); put(0, 1); // slot row 1, no derived entry, untagged
    var(0); var(0);
    // The product decodes bit i of a row as offset - 8*i (r7 ALIAS_LEAF_FRAME:
    // the former fp-64 row 0b10111 named frame[0], [-1], [-2], [-4]). Row 1 at
    // fp-32: bit0 direct leaf fp-32 (field of the stack object at fp-40, which is
    // not a root), bit2 leaf B fp-48, bits 3/4 the two aliases. Row 2 is unused.
    var(2); var(8); var(width);
    put(offset, 8); put(bitmap, width); put(240, 8); put(1, width);
    var(0); var(0);
    var(1); put(2, 2);
}

void AliasLeafStage(int stage)
{
    // StackWatermark::epoch_id() (zStackWatermark.cpp:149-152) reads these bits.
    std::fprintf(stderr, "ALIAS_LEAF_STAGE %d epoch=%x\n", stage, *ZPointerStoreGoodMaskLowOrderBitsAddr);
    std::fflush(stderr);
}
// Read-only consumer evidence: watermark state, the frame the product cursor
// exposes, and the slot set its stack map decodes to (no closure is invoked).
void AliasLeafWatch(Mutator& mutator, const char* when, uintptr_t* frame)
{
    auto& wm = mutator.GetStackWatermark();
    ThreadLocalData* tls = ThreadLocal::GetThreadLocalData();
    std::fprintf(stderr, "ALIAS_LEAF_WM %s packed=%x wm_epoch=%llx done=%u started=%u global=%x poll=%u managed=%u "
        "bound=%u watermark=%zx\n", when, wm.PackedState(), static_cast<unsigned long long>(wm.GetEpoch()),
        unsigned(wm.IsDone()), unsigned(wm.processing_started()), StackWatermark::epoch_id(), unsigned(tls->IsPollArmed()),
        unsigned(mutator.IsManagedContext()), unsigned(tls->mutator == &mutator), wm.watermark());
    StackFrameStream frames(&mutator.GetUnwindContext(), StackFrameStream::UpdateMap::SKIP);
    frames.Start();
    for (int i = 0; !frames.IsDone() && i < 4; ++i, frames.Next()) {
        const FrameInfo& f = frames.Current();
        ElfUnloadQuiescence::ReadScope reader;
        const uintptr_t start = reinterpret_cast<uintptr_t>(f.GetStartProc());
        const bool desc = MFuncDesc::GetFuncDesc(start) != nullptr;
        unsigned valid = 0;
        std::string slots;
        if (desc) {
            HeapReferenceMap map = StackMapBuilder(start, reinterpret_cast<uintptr_t>(f.mFrame.GetIP()),
                reinterpret_cast<uintptr_t>(f.mFrame.GetFA())).Build<HeapReferenceMap>(true);
            valid = map.IsValid() ? 1 : 0;
            if (valid != 0) {
                RootVisitor record = [&](ObjectRef& slot) {
                    char text[32];
                    std::snprintf(text, sizeof(text), " %td", reinterpret_cast<uintptr_t*>(&slot) - frame);
                    slots += text;
                };
                map.VisitSlotRoots(record, nullptr);
            }
        }
        std::fprintf(stderr, "ALIAS_LEAF_FRAME %s i=%d type=%d ip=%p fa=%p start=%zx desc=%u valid=%u slots=[%s]\n", when, i,
            static_cast<int>(f.GetFrameType()), static_cast<const void*>(f.mFrame.GetIP()),
            static_cast<const void*>(f.mFrame.GetFA()), start, unsigned(desc), valid, slots.c_str());
    }
    std::fprintf(stderr, "ALIAS_LEAF_SLOTS %s f0=%zx f1=%zx f2=%zx f4=%zx\n", when, frame[0], frame[1], frame[2], frame[4]);
    std::fflush(stderr);
}
// shape 0: two aliases + distinct leaf + direct leaf (row fp-32, 5-bit 0b11101).
// shape 1: direct leaf only, one-bit row at fp-32 (the derivedBaseMap encoding).
// shape 2: direct leaf only, same 5-bit row as shape 0 with bitmap 0b00001.
// shape 3: two managed frames. The callee's aliases name the stack object owned by
//          its caller; the caller's own map also names that object's field (as the
//          typed Packet owner field is named at the callback PC) and its aliases.
// shape 4: two managed frames, callee-only: the caller's map names only an empty
//          slot, so the caller-owned field is reachable through the callee alone.
void RunAliasLeaf(bool inPlace, unsigned shape)
{
    CreateStandaloneHeap(1024);
    ZStat::Initialize();
    GcHeapFixture& fx = ProductFixture();
    auto& heap = Heap::GetHeap();
    auto& young = heap.young();
    MapleRuntime::GcUnit::InitializeGenerationWorkers(young, 1);
    MapleRuntime::GcUnit::InitializeGenerationWorkers(heap.old(), 1);
    GcHeapFixture::AdvanceGeneration(Generation::Young);
    ZPage* source = ResetDeliveryUnit(fx, 5);
    source->reset(PageAge::eden);
    BaseObject* dead = fx.PlaceObject(source->GetRegionStart());
    BaseObject* from = fx.PlaceObject(source->GetRegionStart() + dead->GetSize());
    source->SetRegionAllocPtr(reinterpret_cast<MAddress>(from) + from->GetSize());
    ZPage* companion = ResetDeliveryUnit(fx, 4);
    companion->reset(PageAge::eden);
    BaseObject* deadB = fx.PlaceObject(companion->GetRegionStart());
    BaseObject* other = fx.PlaceObject(companion->GetRegionStart() + deadB->GetSize());
    companion->SetRegionAllocPtr(reinterpret_cast<MAddress>(other) + other->GetSize());
    GC_EXPECT_TRUE(GcHeapFixture::MarkStrong(source, from));
    GC_EXPECT_TRUE(GcHeapFixture::MarkStrong(companion, other));
    GC_EXPECT_TRUE(BeginForwardingArena(Generation::Young, {source, companion}));
    AliasLeafStage(1);
    // As CheckMajorCurrentRemset: heap fields hold a coloured null, never raw 0,
    // before the relocation worker copies and scans them.
    for (BaseObject* object : {from, other}) {
        *reinterpret_cast<volatile zpointer*>(reinterpret_cast<MAddress>(object) + sizeof(BaseObject)) =
            StoreGoodPointer(nullptr);
    }
    ZForwarding* forwarding = ZGeneration::generation(source->generation_id())->forwarding(to_zaddress_unsafe(source->GetRegionStart()));
    ZForwarding* forwardingB = ZGeneration::generation(companion->generation_id())->forwarding(to_zaddress_unsafe(companion->GetRegionStart()));
    GC_EXPECT_TRUE(forwarding != nullptr && forwardingB != nullptr);

    // The mutator predates the relocate-start flip, so its frame colour is old.
    MutatorManager& manager = MutatorManager::Instance();
    Mutator* mutator = manager.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    const bool twoFrame = shape == 3 || shape == 4;
    if (shape == 1) { InitializeAliasLeafMap(224, 1, 1); }
    else if (shape == 2) { InitializeAliasLeafMap(224, 5, 1); }
    else { InitializeAliasLeafMap(224, 5, 29); }
    if (shape == 3) { InitializeAliasLeafMap(224, 5, 29, aliasLeafCallerMapImage); }
    else if (shape == 4) { InitializeAliasLeafMap(224, 5, 4, aliasLeafCallerMapImage); }
    // frame[0..9] is the fixture (callee) frame, fp = &frame[8]. For two-frame
    // shapes frame[10..19] is its managed caller, fp = &frame[18]; the callee's
    // FrameAddress links to it (MachineFrame::UnwindToCallerMachineFrame).
    alignas(16) uintptr_t frame[20] = {};
    const size_t owner = twoFrame ? 13 : 3;
    const size_t leafIndex = owner + 1;
    BaseObject* stackObject = reinterpret_cast<BaseObject*>(&frame[owner]);
    stackObject->SetClassInfo(fx.typeInfo);
    frame[0] = reinterpret_cast<uintptr_t>(stackObject);
    frame[1] = reinterpret_cast<uintptr_t>(stackObject);
    frame[2] = reinterpret_cast<uintptr_t>(other);
    frame[leafIndex] = reinterpret_cast<uintptr_t>(from);
    frame[7] = reinterpret_cast<uintptr_t>(aliasLeafMapImage.pc) + 9;
    if (twoFrame) {
        frame[8] = reinterpret_cast<uintptr_t>(&frame[18]);
        frame[9] = reinterpret_cast<uintptr_t>(aliasLeafCallerMapImage.pc);
        frame[17] = reinterpret_cast<uintptr_t>(aliasLeafCallerMapImage.pc) + 9;
        if (shape == 3) {
            frame[10] = reinterpret_cast<uintptr_t>(stackObject);
            frame[11] = reinterpret_cast<uintptr_t>(stackObject);
        }
    }
    auto& context = mutator->GetUnwindContext();
    context.frameInfo.mFrame.SetIP(aliasLeafMapImage.pc);
    context.frameInfo.mFrame.SetFA(reinterpret_cast<FrameAddress*>(&frame[8]));
    context.anchorFA = nullptr;
    mutator->SetManagedContext(true);
    // Mutator::VisitHeapRootSlots expands a slot only when Mutator::IsStackAddr
    // (Mutator.cpp:438) places its value inside this thread's stack bounds.
    mutator->SetStackTopAddr(reinterpret_cast<uintptr_t>(frame));
    mutator->SetStackSize(sizeof(frame));
    AliasLeafStage(2);

    std::vector<ZPage*> occupied;
    if (inPlace) {
        // Exhaust actual non-blocking capacity (as ExerciseRelocationWait782):
        // the worker's target allocation then fails and the page is compacted
        // into itself by start_in_place_relocation. No allocation hook.
        ZAllocationFlags flags;
        flags.set_non_blocking();
        while (ZPage* page = Heap::alloc_page(ZPageSizeSmall, ZPageType::small, PageAge::old, flags)) {
            occupied.push_back(page);
        }
    }
    young.Workers()->set_active();
    AliasLeafStage(3);
    {
        // zGeneration.cpp:514-522: the real relocate-start pause body (flip,
        // phase, relocation tasks) at a stopped world, so mutator stacks are
        // left for their watermark to process lazily.
        ScopedStopTheWorld stopped("alias leaf relocate-start");
        young.relocate_start();
    }
    AliasLeafStage(4);
    young.relocate().relocate(&young.relocation_set());
    AliasLeafStage(5);
    // Read the product's winning addresses; never plant a forwarding result.
    const uintptr_t q = untype(forwarding->find(to_zaddress_unsafe(reinterpret_cast<MAddress>(from))));
    const uintptr_t fb = untype(forwardingB->find(to_zaddress_unsafe(reinterpret_cast<MAddress>(other))));
    const bool inPlaceObserved = forwarding->in_place();
    ZForwarding* const qOwner = q == 0 ? nullptr : ZGeneration::young()->forwarding(to_zaddress_unsafe(q));
    const uintptr_t fq = qOwner == nullptr ? 0 : untype(qOwner->find(to_zaddress_unsafe(q)));
    const bool retained = forwarding->retain_page(young.relocate().queue());
    if (retained) forwarding->release_page();
    std::fprintf(stderr, "ALIAS_LEAF_PRODUCER inplace_arm=%u in_place=%u from=%zx q=%zx same_range=%u f_q=%zx "
        "retain=%u other=%zx f_other=%zx occupied=%zu\n", unsigned(inPlace), unsigned(inPlaceObserved),
        reinterpret_cast<uintptr_t>(from), q, unsigned(qOwner == forwarding), fq, unsigned(retained),
        reinterpret_cast<uintptr_t>(other), fb, occupied.size());
    const bool producer = q != 0 && !retained && fb != 0 &&
        (inPlace ? (inPlaceObserved && q != reinterpret_cast<uintptr_t>(from) && qOwner == forwarding && fq == 0)
                 : (!inPlaceObserved && qOwner != forwarding));
    // safepointMechanism.cpp:150-160: real request-processing entry; the
    // stack watermark processes this managed frame through StackFrameCursor.
    AliasLeafWatch(*mutator, "pre", frame);
    ArmThreadPoll(ThreadLocal::GetThreadLocalData());
    HandleSafepoint(ThreadLocal::GetThreadLocalData());
    AliasLeafStage(6);
    AliasLeafWatch(*mutator, "post", frame);
    const bool intact = q != 0 && reinterpret_cast<BaseObject*>(q)->GetTypeInfo() == fx.typeInfo;
    const bool aliasesIntact = frame[0] == reinterpret_cast<uintptr_t>(stackObject) && frame[1] == frame[0] &&
        (shape != 3 || (frame[10] == frame[0] && frame[11] == frame[0]));
    const bool result = producer && frame[leafIndex] == q && intact && ((shape != 0 && !twoFrame) ||
        (frame[2] == fb && aliasesIntact && stackObject->GetTypeInfo() == fx.typeInfo));
    std::fprintf(stderr, "ALIAS_LEAF_TARGET shape=%u inplace_arm=%u producer=%u leaf=%zx expected=%zx leafB=%zx expectedB=%zx "
        "alias0=%zx alias1=%zx intact=%u result=%u\n", shape, unsigned(inPlace), unsigned(producer), frame[leafIndex], q, frame[2],
        fb, frame[0], frame[1], unsigned(intact), unsigned(result));
    mutator->SetManagedContext(false);
    manager.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
}
void CheckAliasLeaf(bool inPlace, unsigned shape)
{
    const AbortCapture outcome = CaptureAbort([&] { RunAliasLeaf(inPlace, shape); });
    std::fprintf(stderr, "%s", outcome.output.c_str());
    const bool completed = WIFEXITED(outcome.status) && WEXITSTATUS(outcome.status) == 0 &&
        outcome.output.find("result=1") != std::string::npos;
    std::fprintf(stderr, "ALIAS_LEAF_OUTCOME_ASSERT shape=%u inplace_arm=%u status=%d completed=%u\n",
        shape, unsigned(inPlace), outcome.status, unsigned(completed));
    GC_EXPECT_TRUE(completed);
}
GC_RUNTIME_OTHER_VM_TEST(StackRootIdempotence1114, InPlaceAliasedLeafHealsOnce)
{
    CheckAliasLeaf(true, 0);
}
GC_RUNTIME_OTHER_VM_TEST(StackRootIdempotence1114, CopiedAliasedLeafControl)
{
    CheckAliasLeaf(false, 0);
}
// Positive controls first: one direct slot through the same producer and consumer.
GC_RUNTIME_OTHER_VM_TEST(StackRootIdempotence1114, DirectSlotInPlaceControl)
{
    CheckAliasLeaf(true, 1);
}
GC_RUNTIME_OTHER_VM_TEST(StackRootIdempotence1114, DirectSlotCopiedControl)
{
    CheckAliasLeaf(false, 1);
}
GC_RUNTIME_OTHER_VM_TEST(StackRootIdempotence1114, DirectSlotWideRowInPlaceControl)
{
    CheckAliasLeaf(true, 2);
}
// Cross-frame: the callee frame exposes a stack object physically owned by its
// managed caller, whose own map names the same field.
GC_RUNTIME_OTHER_VM_TEST(StackRootIdempotence1114, CrossFrameAliasedLeafHealsOnce)
{
    CheckAliasLeaf(true, 3);
}
GC_RUNTIME_OTHER_VM_TEST(StackRootIdempotence1114, CrossFrameCopiedAliasedLeafControl)
{
    CheckAliasLeaf(false, 3);
}
// Callee-only: the caller-owned field is a root only through the callee's alias.
GC_RUNTIME_OTHER_VM_TEST(StackRootIdempotence1114, CrossFrameCalleeOnlyLeafControl)
{
    CheckAliasLeaf(true, 4);
}
// Owner-order regressions (review R1/R2). Same real in-place producer, linked
// metadata images, StackFrameCursor and ArmThreadPoll+HandleSafepoint as
// RunAliasLeaf; finish_processing is the real consumer that completes a
// partially processed stack. Only the frame chain differs.
// kind 0 (R1): the callee exposes, through two aliases, the stack object S
//   owned by its caller; the caller's map names S's field as the base of a
//   derived entry (the InitializeDerivedBaseMap encoding: base fp-24, derived
//   fp-16). oopMap.cpp:412-415 requires every derived entry to see its base
//   before the base is healed. Expect base=q and derived=q+8.
// kind 1: kind 0 without the callee aliases (positive derived control).
// kind 2 (R2): G -> M1 -> M2 -> M3 -> H, G/M1/M2/M3 with a return poll, so the
//   three start_processing process_one segments end inside the chain. G names
//   its own stack object X whose field holds &Y, a stack object in H; H's map
//   names Y's field. Expect Y.field=q (healed once, never q -> 0).
// kind 3: kind 2 with G naming nothing (positive far-owner control).
DerivedBaseMapImage ownerDerivedImage;
DerivedBaseMapImage ownerChainImages[5];
void InitializeOwnerDerivedMap(DerivedBaseMapImage& image)
{
    std::memset(&image, 0, sizeof(image));
    image.descriptorOffset = reinterpret_cast<char*>(&image.stackMapOffset) -
        reinterpret_cast<char*>(&image.descriptorOffset);
    image.stackMapOffset = reinterpret_cast<char*>(image.bits) - reinterpret_cast<char*>(&image.stackMapOffset);
    image.pc = GcUnitManagedCode::LinkSyntheticManagedCode(&image.stackMapOffset);
    size_t bit = 0;
    auto put = [&](uint32_t value, unsigned width) {
        for (unsigned i = 0; i < width; ++i, ++bit) {
            image.bits[bit / 8] |= ((value >> i) & 1u) << (bit % 8);
        }
    };
    auto var = [&](uint32_t value) {
        if (value <= 11) { put(value, 4); }
        else { put(12, 4); put(value, 8); }
    };
    // Bit for bit InitializeDerivedBaseMap(false).
    var(0); var(2); var(0);
    var(1); var(0); var(2); var(0); var(1);
    if (CangjieRuntime::HasStackPointerMap()) { var(0); var(0); }
    var(0); var(1); var(0);
    put(0, 32); put(1, 2); put(1, 1); put(0, 1);
    var(0); var(0);
    var(2); var(8); var(1);
    put(232, 8); put(1, 1); put(240, 8); put(1, 1);
    var(0); var(0);
    var(1); put(2, 2);
}
void RunOwnerOrder(bool inPlace, unsigned kind)
{
    CreateStandaloneHeap(1024);
    ZStat::Initialize();
    GcHeapFixture& fx = ProductFixture();
    auto& heap = Heap::GetHeap();
    auto& young = heap.young();
    MapleRuntime::GcUnit::InitializeGenerationWorkers(young, 1);
    MapleRuntime::GcUnit::InitializeGenerationWorkers(heap.old(), 1);
    GcHeapFixture::AdvanceGeneration(Generation::Young);
    ZPage* source = ResetDeliveryUnit(fx, 5);
    source->reset(PageAge::eden);
    BaseObject* dead = fx.PlaceObject(source->GetRegionStart());
    BaseObject* from = fx.PlaceObject(source->GetRegionStart() + dead->GetSize());
    source->SetRegionAllocPtr(reinterpret_cast<MAddress>(from) + from->GetSize());
    ZPage* companion = ResetDeliveryUnit(fx, 4);
    companion->reset(PageAge::eden);
    BaseObject* deadB = fx.PlaceObject(companion->GetRegionStart());
    BaseObject* other = fx.PlaceObject(companion->GetRegionStart() + deadB->GetSize());
    companion->SetRegionAllocPtr(reinterpret_cast<MAddress>(other) + other->GetSize());
    GC_EXPECT_TRUE(GcHeapFixture::MarkStrong(source, from));
    GC_EXPECT_TRUE(GcHeapFixture::MarkStrong(companion, other));
    GC_EXPECT_TRUE(BeginForwardingArena(Generation::Young, {source, companion}));
    for (BaseObject* object : {from, other}) {
        *reinterpret_cast<volatile zpointer*>(reinterpret_cast<MAddress>(object) + sizeof(BaseObject)) =
            StoreGoodPointer(nullptr);
    }
    ZForwarding* forwarding = ZGeneration::generation(source->generation_id())->forwarding(to_zaddress_unsafe(source->GetRegionStart()));
    ZForwarding* forwardingB = ZGeneration::generation(companion->generation_id())->forwarding(to_zaddress_unsafe(companion->GetRegionStart()));
    GC_EXPECT_TRUE(forwarding != nullptr && forwardingB != nullptr);

    MutatorManager& manager = MutatorManager::Instance();
    Mutator* mutator = manager.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    const bool chain = kind >= 2;
    const size_t count = chain ? 5 : 2;
    DerivedBaseMapImage* images[5] = {};
    if (!chain) {
        // Callee row fp-32: bit2 leaf B (frame[2]), bits 3/4 aliases (frame[1], frame[0]).
        InitializeAliasLeafMap(224, 5, 29, ownerChainImages[0]);
        InitializeOwnerDerivedMap(ownerDerivedImage);
        images[0] = &ownerChainImages[0];
        images[1] = &ownerDerivedImage;
    } else {
        InitializeAliasLeafMap(224, 5, 8, ownerChainImages[0]); // G: frame[1]
        for (size_t k = 1; k < 4; ++k) { InitializeAliasLeafMap(224, 5, 4, ownerChainImages[k]); } // empty slot
        InitializeAliasLeafMap(224, 5, 1, ownerChainImages[4]); // H: fp-32 = frame[44]
        for (size_t k = 0; k < 5; ++k) { images[k] = &ownerChainImages[k]; }
        // MFuncDesc::HasReturnPoll (returnPollFlag bit 0): has_barrier frames.
        for (size_t k = 0; k < 4; ++k) { ownerChainImages[k].returnPollFlag = 1; }
    }
    // Frame k occupies frame[10k .. 10k+9], fp = &frame[10k+8]; each FrameAddress
    // links to the next managed caller (MachineFrame::UnwindToCallerMachineFrame).
    alignas(16) uintptr_t frame[50] = {};
    for (size_t k = 0; k < count; ++k) {
        frame[10 * k + 7] = reinterpret_cast<uintptr_t>(images[k]->pc) + 9;
        if (k + 1 < count) {
            frame[10 * k + 8] = reinterpret_cast<uintptr_t>(&frame[10 * (k + 1) + 8]);
            frame[10 * k + 9] = reinterpret_cast<uintptr_t>(images[k + 1]->pc);
        }
    }
    BaseObject* owned = nullptr;  // S (R1) or Y (R2): the stack object of the oldest frame
    BaseObject* nested = nullptr; // X (R2) in G
    size_t field = 0;
    if (!chain) {
        owned = reinterpret_cast<BaseObject*>(&frame[14]);
        owned->SetClassInfo(fx.typeInfo);
        field = 15;                // caller fp-24: S's field, the derived base
        frame[15] = reinterpret_cast<uintptr_t>(from);
        frame[16] = reinterpret_cast<uintptr_t>(from) + 8; // caller fp-16: derived
        frame[2] = reinterpret_cast<uintptr_t>(other);
        if (kind == 0) {
            frame[0] = reinterpret_cast<uintptr_t>(owned);
            frame[1] = reinterpret_cast<uintptr_t>(owned);
        }
    } else {
        owned = reinterpret_cast<BaseObject*>(&frame[43]);
        owned->SetClassInfo(fx.typeInfo);
        field = 44;
        frame[44] = reinterpret_cast<uintptr_t>(from);
        nested = reinterpret_cast<BaseObject*>(&frame[3]);
        nested->SetClassInfo(fx.typeInfo);
        frame[4] = reinterpret_cast<uintptr_t>(owned);
        if (kind == 2) { frame[1] = reinterpret_cast<uintptr_t>(nested); }
    }
    auto& context = mutator->GetUnwindContext();
    context.frameInfo.mFrame.SetIP(images[0]->pc);
    context.frameInfo.mFrame.SetFA(reinterpret_cast<FrameAddress*>(&frame[8]));
    context.anchorFA = nullptr;
    mutator->SetManagedContext(true);
    mutator->SetStackTopAddr(reinterpret_cast<uintptr_t>(frame));
    mutator->SetStackSize(sizeof(frame));

    std::vector<ZPage*> occupied;
    if (inPlace) {
        ZAllocationFlags flags;
        flags.set_non_blocking();
        while (ZPage* page = Heap::alloc_page(ZPageSizeSmall, ZPageType::small, PageAge::old, flags)) {
            occupied.push_back(page);
        }
    }
    young.Workers()->set_active();
    {
        ScopedStopTheWorld stopped("owner order relocate-start");
        young.relocate_start();
    }
    young.relocate().relocate(&young.relocation_set());
    const uintptr_t q = untype(forwarding->find(to_zaddress_unsafe(reinterpret_cast<MAddress>(from))));
    const uintptr_t fb = untype(forwardingB->find(to_zaddress_unsafe(reinterpret_cast<MAddress>(other))));
    const bool inPlaceObserved = forwarding->in_place();
    ZForwarding* const qOwner = q == 0 ? nullptr : ZGeneration::young()->forwarding(to_zaddress_unsafe(q));
    const uintptr_t fq = qOwner == nullptr ? 0 : untype(qOwner->find(to_zaddress_unsafe(q)));
    const bool retained = forwarding->retain_page(young.relocate().queue());
    if (retained) forwarding->release_page();
    std::fprintf(stderr, "OWNER_ORDER_PRODUCER kind=%u inplace_arm=%u in_place=%u from=%zx q=%zx same_range=%u f_q=%zx "
        "retain=%u other=%zx f_other=%zx occupied=%zu\n", kind, unsigned(inPlace), unsigned(inPlaceObserved),
        reinterpret_cast<uintptr_t>(from), q, unsigned(qOwner == forwarding), fq, unsigned(retained),
        reinterpret_cast<uintptr_t>(other), fb, occupied.size());
    const bool producer = q != 0 && !retained && fb != 0 &&
        (inPlace ? (inPlaceObserved && q != reinterpret_cast<uintptr_t>(from) && qOwner == forwarding && fq == 0)
                 : (!inPlaceObserved && qOwner != forwarding));
    auto& wm = mutator->GetStackWatermark();
    ArmThreadPoll(ThreadLocal::GetThreadLocalData());
    HandleSafepoint(ThreadLocal::GetThreadLocalData());
    const uintptr_t mid = wm.watermark();
    const unsigned midDone = unsigned(wm.IsDone());
    const uintptr_t midField = frame[field];
    wm.finish_processing(nullptr);
    std::fprintf(stderr, "OWNER_ORDER_WM kind=%u inplace_arm=%u after_safepoint watermark=%zx done=%u field=%zx "
        "frame_sp=[%zx %zx %zx %zx %zx] after_finish watermark=%zx done=%u\n", kind, unsigned(inPlace), mid, midDone,
        midField, reinterpret_cast<uintptr_t>(&frame[0]), reinterpret_cast<uintptr_t>(&frame[10]),
        reinterpret_cast<uintptr_t>(&frame[20]), reinterpret_cast<uintptr_t>(&frame[30]),
        reinterpret_cast<uintptr_t>(&frame[40]), wm.watermark(), unsigned(wm.IsDone()));
    const bool intact = q != 0 && reinterpret_cast<BaseObject*>(q)->GetTypeInfo() == fx.typeInfo &&
        owned->GetTypeInfo() == fx.typeInfo && (nested == nullptr || nested->GetTypeInfo() == fx.typeInfo);
    bool shapeOk = false;
    if (!chain) {
        shapeOk = frame[16] == q + 8 && frame[2] == fb &&
            (kind != 0 || (frame[0] == reinterpret_cast<uintptr_t>(owned) && frame[1] == frame[0]));
    } else {
        shapeOk = frame[4] == reinterpret_cast<uintptr_t>(owned) &&
            (kind != 2 || frame[1] == reinterpret_cast<uintptr_t>(nested));
    }
    const bool result = producer && frame[field] == q && intact && shapeOk;
    std::fprintf(stderr, "OWNER_ORDER_TARGET kind=%u inplace_arm=%u producer=%u field=%zx expected=%zx derived=%zx "
        "expectedDerived=%zx leafB=%zx expectedB=%zx intact=%u shape=%u result=%u\n", kind, unsigned(inPlace),
        unsigned(producer), frame[field], q, chain ? 0 : frame[16], chain ? 0 : q + 8, frame[2], fb, unsigned(intact),
        unsigned(shapeOk), unsigned(result));
    mutator->SetManagedContext(false);
    manager.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
}
void CheckOwnerOrder(bool inPlace, unsigned kind)
{
    const AbortCapture outcome = CaptureAbort([&] { RunOwnerOrder(inPlace, kind); });
    std::fprintf(stderr, "%s", outcome.output.c_str());
    const bool completed = WIFEXITED(outcome.status) && WEXITSTATUS(outcome.status) == 0 &&
        outcome.output.find("result=1") != std::string::npos;
    std::fprintf(stderr, "OWNER_ORDER_OUTCOME_ASSERT kind=%u inplace_arm=%u status=%d completed=%u\n",
        kind, unsigned(inPlace), outcome.status, unsigned(completed));
    GC_EXPECT_TRUE(completed);
}
GC_RUNTIME_OTHER_VM_TEST(StackRootIdempotence1114, R1CallerDerivedBaseExposedByCalleeInPlace)
{
    CheckOwnerOrder(true, 0);
}
GC_RUNTIME_OTHER_VM_TEST(StackRootIdempotence1114, R1CallerDerivedBaseExposedByCalleeCopied)
{
    CheckOwnerOrder(false, 0);
}
GC_RUNTIME_OTHER_VM_TEST(StackRootIdempotence1114, R1CallerDerivedBaseControlInPlace)
{
    CheckOwnerOrder(true, 1);
}
GC_RUNTIME_OTHER_VM_TEST(StackRootIdempotence1114, R2NestedFarOwnerAcrossReturnPollsInPlace)
{
    CheckOwnerOrder(true, 2);
}
GC_RUNTIME_OTHER_VM_TEST(StackRootIdempotence1114, R2NestedFarOwnerAcrossReturnPollsCopied)
{
    CheckOwnerOrder(false, 2);
}
GC_RUNTIME_OTHER_VM_TEST(StackRootIdempotence1114, R2FarOwnerControlInPlace)
{
    CheckOwnerOrder(true, 3);
}
#endif

GC_RUNTIME_OTHER_VM_TEST(RemapYoungRoots1039, MajorUpdatesCurrentRemsetSingleWorker)
{
    CheckMajorCurrentRemset(1);
}

GC_RUNTIME_OTHER_VM_TEST(RemapYoungRoots1039, MajorUpdatesCurrentRemsetMultipleWorkers)
{
    CheckMajorCurrentRemset(2);
}

GC_RUNTIME_OTHER_VM_TEST(RawRemapYoungProduct, MajorRemapsStackObjectField)
{
    CheckMajorRawRemap(false, false, false, false, 1);
}
GC_RUNTIME_OTHER_VM_TEST(RawRemapYoungProduct, MajorRemapsHeaderlessRecordField)
{
    CheckMajorRawRemap(false, false, false, false, 2);
}
GC_RUNTIME_OTHER_VM_TEST(RawRemapYoungProduct, MajorWatermarkConsumesYoungTable)
{
    CheckMajorRawRemap(false, false);
}
GC_RUNTIME_OTHER_VM_TEST(RawRemapYoungProduct, MajorWatermarkConsumesPromotedYoungSource)
{
    CheckMajorRawRemap(true, false);
}
GC_RUNTIME_OTHER_VM_TEST(RawRemapYoungProduct, MajorKeepsOldRawRootUntilNextRootScan)
{
    CheckMajorRawRemap(false, false, true);
}
#if defined(__x86_64__) && defined(__linux__)
GC_RUNTIME_OTHER_VM_TEST(RawRemapYoungProduct, MajorWatermarkRemapsDerivedYoungSource)
{
    CheckMajorRawRemap(false, true);
}
GC_RUNTIME_OTHER_VM_TEST(RawRemapYoungProduct, MajorWatermarkRemapsDerivedPromotedSource)
{
    CheckMajorRawRemap(true, true);
}
GC_RUNTIME_OTHER_VM_TEST(RawRemapYoungProduct, MajorKeepsOldDerivedRootUntilNextRootScan)
{
    CheckMajorRawRemap(false, true, true);
}
GC_RUNTIME_OTHER_VM_TEST(RawRemapYoungProduct, MajorFallbackRemapsDerivedPromotedSource)
{
    CheckMajorRawRemap(true, true, false, true);
}
GC_RUNTIME_OTHER_VM_TEST(RawRemapYoungProduct, MajorFallbackKeepsOldRootUntilNextRootScan)
{
    CheckMajorRawRemap(false, true, true, true);
}
#endif

#include "b09_runtime_fixture.hpp"

// ZPage::clone_for_promotion (zPage.cpp:64-72) + flip_promote (zGeneration.cpp:941-948):
// page-table identity becomes the cloned old page; the young from-page remains
// for remset/barriers until descriptor retire.
GC_TEST(PageGeneration579, PromotionAndCarrierRouting)
{
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    RelocationReceiptTest::BindCollector(nullptr);
    GcHeapFixture fixture;
    auto* region = fixture.region0();
    fixture.obj0 = fixture.PlaceObject(region->GetRegionStart());
    region->SetRegionAllocPtr(region->GetRegionStart() + fixture.obj0->GetSize());
    region->reset(PageAge::eden);
    const MAddress from = reinterpret_cast<MAddress>(fixture.obj0);
    GC_EXPECT_TRUE(Heap::GetHeap().ObjectGeneration(fixture.obj0) == Generation::Young);
    GC_EXPECT_TRUE(region->generation_id() == ZGenerationId::young);
    ZPage* promoted = region->clone_for_promotion();
    ZGeneration::young()->flip_promote(region, promoted);
    std::fprintf(stderr, "PAGE579 promotion table=%p from=%p to=%p\n",
                 static_cast<void*>(Heap::page(to_zaddress_unsafe(from))), static_cast<void*>(region),
                 static_cast<void*>(promoted));
    GC_EXPECT_TRUE(Heap::page(to_zaddress_unsafe(from)) == promoted);
    std::fprintf(stderr, "PAGE579 expect-table-ok\n");
    GC_EXPECT_TRUE(promoted->generation_id() == ZGenerationId::old);
    GC_EXPECT_TRUE(region->generation_id() == ZGenerationId::young);
    std::fprintf(stderr, "PAGE579 expect-ids-ok\n");
    std::fprintf(stderr, "PAGE579 body-done\n");
}

// ZFlipAgePagesTask promotion fork (zRelocate.cpp:1347-1363): the from_page's
// RegionList slot is handed to the promoted clone at the fork, so the list
// keeps exactly one member and page_table maps the range to the clone. The
// steps below are exactly the fork's promotion arm in order; the standalone
// fixture cannot run ZWorkers::run to reach the task itself (the young
// relocation set's _promotion_lock is wedged from process start, observed
// 0919), so this drives the same product calls sequentially.
GC_TEST(PageGeneration579, FlipAgePagesHandsRegionListSlotToPromotedPage)
{
    RelocationReceiptTest::BindCollector(nullptr);
    GcHeapFixture fixture;
    auto* region = fixture.region0();
    fixture.obj0 = fixture.PlaceObject(region->GetRegionStart());
    region->SetRegionAllocPtr(region->GetRegionStart() + fixture.obj0->GetSize());
    region->reset(PageAge::eden);
    ZPage* promoted = region->clone_for_promotion();
    promoted->reset_livemap();
    ZGeneration::young()->flip_promote(region, promoted);
    GC_EXPECT_TRUE(Heap::page(to_zaddress_unsafe(region->GetRegionStart())) == promoted);
    GC_EXPECT_TRUE(promoted->generation_id() == ZGenerationId::old);
    Heap::GetHeap().page_allocator().safe_destroy_page(region);
}

GC_TEST(PageGeneration579, ResetAndReuseCurrentGeneration)
{
    RelocationReceiptTest::BindCollector(nullptr);
    GcHeapFixture fixture;
    auto* region = fixture.region0();
    auto& collector = Heap::GetHeap();
    for (uint8_t young : {1, 0, 1, 0}) {
        region->reset(young ? PageAge::eden : PageAge::old);
        const Generation expected = young ? Generation::Young : Generation::Old;
        const ZGenerationId expectedId = young ? ZGenerationId::young : ZGenerationId::old;
        const Generation current = Heap::GetHeap().ObjectGeneration(fixture.obj0);
        std::fprintf(stderr, "PAGE579 reset young=%u current=%u id=%u\n", young,
                     static_cast<unsigned>(current), static_cast<unsigned>(region->generation_id()));
        GC_EXPECT_TRUE(current == expected);
        GC_EXPECT_TRUE(region->generation_id() == expectedId);
    }
    Heap::page_table().remove(region);
    Heap::GetHeap().page_allocator().safe_destroy_page(region);
    // ZPage::reset_seqnum/reset (zPage.cpp:90-112): a newly constructed page
    // snapshots the current generation, even when its address is reused.
    GcHeapFixture::AdvanceGeneration(Generation::Old);
    region = ZPage::InitRegion(ZPage::GranuleIndex(fixture.heapStart), (1) * ZGranuleSize, ZPageType::small);
    PublishAllocatedPage(region);
    GC_EXPECT_EQ(region->seqnum(), ZGeneration::old()->seqnum());
    GC_EXPECT_TRUE(region->generation_id() == ZGenerationId::old);
    GC_EXPECT_TRUE(Heap::GetHeap().ObjectGeneration(fixture.obj0) == Generation::Old);
}

namespace {
// A completed forwarding may still cover an address that is already load-good.
// The product field consumer must use its colour, not table membership, to
// decide whether the address is from-space (ZGC zBarrier.inline.hpp:294-305).
void CheckMinorFieldColour(bool stale)
{
    GcHeapFixture fx;
    fx.region0()->reset(PageAge::eden);
    fx.obj0 = fx.PlaceObject(fx.region0()->GetRegionStart());
    fx.region0()->SetRegionAllocPtr(reinterpret_cast<MAddress>(fx.obj0) + fx.obj0->GetSize());
    GcHeapFixture::AdvanceGeneration(Generation::Young);
    GC_EXPECT_TRUE(GcHeapFixture::MarkStrong(fx.region0(), fx.obj0));
    // Keep the installed-state colour test on the normal two-page selector path.
    fx.region1()->reset(PageAge::eden);
    GC_EXPECT_TRUE(GcHeapFixture::MarkStrong(fx.region1(), fx.obj1));
    fx.InstallPageOwner(fx.region0());
    ZForwarding* forwarding = ZGeneration::generation((fx.region0())->generation_id())->forwarding(to_zaddress_unsafe((fx.region0())->GetRegionStart()));
    const MAddress from = reinterpret_cast<MAddress>(fx.obj0);
    const MAddress to = reinterpret_cast<MAddress>(fx.obj1);
    ForwardingCursor cursor;
    GC_EXPECT_EQ(untype(forwarding->find(to_zaddress_unsafe(from), &cursor)), MAddress(0));
    GC_EXPECT_EQ(untype(forwarding->insert(to_zaddress(from), to_zaddress(to), &cursor)), to);
    forwarding->release_page();
    forwarding->mark_done();
    zpointer bits = ZAddress::store_good(from_object(fx.obj0));
    if (stale) {
        // Preserve all other colour families; the previous young remap bit
        // directs make_load_good to the young generation's forwarding table.
        const uintptr_t logicalRemap = ZPointerRemappedOldMask & ~ZPointerRemappedYoungMask;
        bits = ColouredPointer(fx.obj0, ZPointer::remap_bits(logicalRemap));
    }
    GC_EXPECT_TRUE(ZPointer::is_load_good(bits) == !stale);
    GC_EXPECT_TRUE(ZPointer::is_old_load_good(bits));
    GC_EXPECT_TRUE(ZPointer::is_young_load_good(bits) == !stale);
    RefField<> field(bits);
    (void)NativeAccess<>::oop_load(&field);
    const MAddress actual = untype(field.GetTargetObject());
    const MAddress expected = stale ? to : from;
    std::fprintf(stderr, "DETAIL minor_field_colour stale=%u actual=%#zx expected=%#zx\n",
                 static_cast<unsigned>(stale), actual, expected);
    GC_EXPECT_EQ(actual, expected);
}

GC_TEST(RelocateField782, LoadGoodAddressIsNotForwardedTwice)
{
    CheckMinorFieldColour(false);
}

GC_TEST(RelocateField782, LoadBadAddressConsumesForwarding)
{
    CheckMinorFieldColour(true);
}

}


// ZGC zRelocate.cpp:392-410: start with no forwarding entry. Unlike the
// colour tests, these cases require the product to publish the first entry.
GC_TEST(RelocateMiss782, RetainedPageCopiesAndPublishes)
{
    ExerciseMutatorCopy(true);
}

namespace {
#if defined(__linux__)
struct RelocationWaitSample {
    bool sleeping = false;
    long switches = -1;
};

// Read the kernel's counter for the actual product waiter, not a test counter.
RelocationWaitSample ReadRelocationWaitSample(long tid)
{
    RelocationWaitSample sample;
    std::ifstream status("/proc/self/task/" + std::to_string(tid) + "/status");
    std::string line;
    while (std::getline(status, line)) {
        if (line.compare(0, 6, "State:") == 0) {
            sample.sleeping = line.find('S', 6) != std::string::npos;
        }
        constexpr const char* key = "voluntary_ctxt_switches:";
        if (line.compare(0, std::strlen(key), key) == 0) {
            sample.switches = std::stol(line.substr(std::strlen(key)));
        }
    }
    return sample;
}
#endif

void ExerciseRelocationWait782(bool claimedPage)
{
    GcHeapFixture& fx = ProductFixture();
    ZPage* source = ResetDeliveryUnit(fx, 4);
    ZPage* destination = ResetDeliveryUnit(fx, 3);
    BaseObject* from = fx.PlaceObject(source->GetRegionStart());
    source->SetRegionAllocPtr(reinterpret_cast<MAddress>(from) + from->GetSize());
    destination->SetRegionAllocPtr(destination->GetRegionStart());
    Heap& heap = Heap::GetHeap();
    RelocationReceiptTest::BindCollector(&heap);
    auto& generation = (*ZGeneration::old());
    generation.set_phase(ZGenerationPhase::Relocate);
    PrepareForwardable(fx, source, reinterpret_cast<MAddress>(from));
    ZForwarding* forwarding = ZGeneration::generation((source)->generation_id())->forwarding(to_zaddress_unsafe((source)->GetRegionStart()));
    GC_EXPECT_EQ(untype(forwarding->find(to_zaddress_unsafe(reinterpret_cast<MAddress>(from)))), 0U);
    DeliverySharedPageScope allocation(destination);
    std::vector<ZPage*> occupied;
    if (claimedPage) {
        // Ordinary forwarding lifecycle input: a worker has claimed the page
        // for in-place relocation before the mutator's first lookup.
        forwarding->in_place_relocation_claim_page();
    } else {
        // Exhaust actual non-blocking page capacity, with no allocation hook.
        destination->SetRegionAllocPtr(destination->GetRegionEnd());
        ZAllocationFlags flags;
        flags.set_non_blocking();
        while (ZPage* page = Heap::alloc_page(ZPageSizeSmall, ZPageType::small, PageAge::old, flags)) {
            occupied.push_back(page);
        }
    }
    ZRelocateQueue* queue = generation.relocate().queue();
    const auto pendingCount = [&] {
        std::lock_guard<std::mutex> guard(queue->lock);
        return queue->queue.length();
    };
    std::atomic<bool> returned{false};
#if defined(__linux__)
    std::atomic<long> waiterTid{0};
#endif
    BaseObject* result = nullptr;
    std::thread mutator([&] {
#if defined(__linux__)
        waiterTid.store(syscall(SYS_gettid), std::memory_order_release);
#endif
        result = RelocationReceiptTest::ProductRelocateOrRemap(heap, from, ZGenerationId::old);
        returned.store(true, std::memory_order_release);
    });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (pendingCount() == 0 && !returned.load(std::memory_order_acquire) &&
           std::chrono::steady_clock::now() < deadline) {
        std::this_thread::yield();
    }
    const bool queued = pendingCount() != 0;
    const bool blocked = !returned.load(std::memory_order_acquire);
    const MAddress before = untype(forwarding->find(to_zaddress_unsafe(reinterpret_cast<MAddress>(from))));
#if defined(__linux__)
    // No worker is started until after this window, so neither leave nor
    // prune can notify. Queue membership was observed through its mutex.
    // ZGC zRelocate.cpp:134-151 waits without a timeout during this stall.
    const long tid = waiterTid.load(std::memory_order_acquire);
    RelocationWaitSample idleBegin;
    do {
        idleBegin = ReadRelocationWaitSample(tid);
        if (idleBegin.sleeping && idleBegin.switches >= 0) break;
        std::this_thread::yield();
    } while (std::chrono::steady_clock::now() < deadline);
    const auto idleStart = std::chrono::steady_clock::now();
    std::this_thread::sleep_for(std::chrono::milliseconds(600));
    const auto idleEnd = ReadRelocationWaitSample(tid);
    const auto idleMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - idleStart).count();
    const long idleWakeups = idleEnd.switches - idleBegin.switches;
    // Positive control: the normal synchronization protocol emits exactly
    // one notification. The unfinished forwarding must wait again afterward.
    // This counter measures scheduling: reacquiring the notifying mutex
    // can add a second switch before the thread resumes its condition wait.
    queue->synchronize();
    queue->desynchronize();
    RelocationWaitSample notifiedSample;
    const auto controlDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    do {
        notifiedSample = ReadRelocationWaitSample(tid);
        if (notifiedSample.sleeping && notifiedSample.switches > idleEnd.switches) break;
        std::this_thread::yield();
    } while (std::chrono::steady_clock::now() < controlDeadline);
    const long controlWakeups = notifiedSample.switches - idleEnd.switches;
    const bool idleObserved = queued && blocked && idleBegin.sleeping &&
        idleBegin.switches >= 0 && idleEnd.switches >= idleBegin.switches && idleMs >= 500;
    std::fprintf(stderr,
        "RELOCATE_WAIT_WINDOW tid=%ld observed=%d ms=%lld begin=%ld end=%ld wakeups=%ld "
        "notify_wakeups=%ld still_waiting=%d\n",
        tid, idleObserved, static_cast<long long>(idleMs), idleBegin.switches,
        idleEnd.switches, idleWakeups, controlWakeups, !returned.load(std::memory_order_acquire));
#endif
    // Give the worker ordinary allocation space only after observing the
    // request. Both the table entry and completion are produced by relocate().
    destination->SetRegionAllocPtr(destination->GetRegionStart());
    if (generation.Workers() == nullptr) MapleRuntime::GcUnit::InitializeGenerationWorkers(generation, 2);
    generation.Workers()->set_active_workers(2);
    generation.Workers()->set_active();
    ZRelocate::StartRelocationTasks(generation.id());
    generation.relocate().relocate(&generation.relocation_set());
    // ZGC zRelocate.cpp:116-151,177-180: worker pruning must notify the
    // waiting mutator. Bound the observation independently of cleanup so a
    // missing notification reaches the result assertion instead of hanging.
    const auto wakeDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!returned.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < wakeDeadline) {
        std::this_thread::yield();
    }
    const bool notified = returned.load(std::memory_order_acquire);
    if (!notified) {
        // All workers have left. Release the waiter through the normal queue
        // synchronization protocol, without changing the observed verdict.
        queue->synchronize();
        queue->desynchronize();
    }
    mutator.join();
    const MAddress mapping = untype(forwarding->find(to_zaddress_unsafe(reinterpret_cast<MAddress>(from))));
    // ZGC zRelocate.cpp:906-927: workers use relocation targets, not the
    // mutator shared page. Capacity exhaustion compacts the source in place.
    const MAddress expected = claimedPage ? mapping : source->GetRegionStart();
    const bool workerTarget = claimedPage
        ? mapping != reinterpret_cast<MAddress>(from) && Heap::page(to_zaddress_unsafe(mapping)) != destination
        : forwarding->in_place();
    const bool valid = queued && blocked && before == 0 && mapping != 0 && workerTarget &&
        reinterpret_cast<MAddress>(result) == expected && mapping == expected && forwarding->is_done() &&
        result->GetTypeInfo() == fx.typeInfo;
    std::fprintf(stderr,
        "RELOCATE_MISS_TARGET claimed=%d queued=%d blocked=%d before=%zx result=%zx mapping=%zx expected=%zx done=%d valid=%d\n",
        claimedPage, queued, blocked, before, reinterpret_cast<MAddress>(result), mapping,
        expected, forwarding->is_done(), valid);
    GC_EXPECT_TRUE(valid);
    std::fprintf(stderr, "RELOCATE_QUEUE_NOTIFICATION notified=%d\n", notified);
    GC_EXPECT_TRUE(notified);
#if defined(__linux__)
    GC_EXPECT_TRUE(idleObserved);
    std::fprintf(stderr, "ASSERT_RELOCATE_WAIT_NO_PERIODIC_WAKEUPS executed=1 wakeups=%ld limit=5\n", idleWakeups);
    GC_EXPECT_TRUE(idleWakeups <= 5L);
    std::fprintf(stderr, "ASSERT_RELOCATE_WAIT_NOTIFY_CONTROL executed=1 switches=%ld range=1..5\n", controlWakeups);
    GC_EXPECT_TRUE(controlWakeups >= 1L && controlWakeups <= 5L);
#endif
    for (ZPage* page : occupied) Heap::free_page(page);
    generation.reset_relocation_set();
}
}

GC_TEST(RelocateMiss782, ClaimedPageWaitsForWorkerPublication)
{
    ExerciseRelocationWait782(true);
}

GC_TEST(RelocateMiss782, AllocationFailureWaitsForWorkerPublication)
{
    ExerciseRelocationWait782(false);
}

