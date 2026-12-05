#include "Heap/z/zRootsIterator.hpp"
// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
#include "gc_heap_fixture.hpp"
#include "gc_unittest.hpp"
#include "Cangjie.h"
#include "Common/Handle.h"
#include "Heap/z/zCrossVM.hpp"
#include "Heap/z/zAbort.inline.hpp"
#include "Heap/z/zBarrier.inline.hpp"
#include "Heap/z/zDriver.hpp"
#include "Heap/z/zWorkers.hpp"
#include "Heap/z/zForwarding.hpp"
#include "Heap/z/concurrentGCBreakpoints.hpp"
#include "Mutator/Mutator.inline.h"
#include "TypeInfoManager.h"
#include "ObjectModel/MObject.h"
#include <cstring>
#include <chrono>
#include <atomic>
#include "Heap/z/zMark.hpp"
#include "Heap/z/zMarkStack.hpp"
#include "Mutator/Handshake.h"
#include <sys/mman.h>
#include <thread>

using namespace MapleRuntime;
using namespace MapleRuntime::GcUnit;
namespace MapleRuntime {
extern "C" ObjRef MCC_NewObject(const TypeInfo*, MSize);
// Observation through the existing friend; all production and consumption is
// performed by the real collector, with no manually populated root carriers.
class RelocationReceiptTest {
public:
    static bool DiscoveredIdentity(BaseObject* expected)
    {
        auto& cross = Heap::GetHeap().cross_vm();
        std::lock_guard<std::mutex> lock(cross.cycleWorkStackMtx);
        for (const auto& entry : Heap::GetHeap().cross_vm().discoveredExternObjects) {
            if (entry.first.object != expected) continue;
            const bool keyGood = ZPointer::is_load_good(ZAddress::color(zaddress::null, entry.first.color));
            const bool valueGood = entry.second.size() == 1 &&
                entry.second.front().object == expected &&
                ZPointer::is_load_good(ZAddress::color(zaddress::null, entry.second.front().color));
            std::fprintf(stderr, "VALUE_ROOT_IDENTITY_TARGET expected=%p key=%p key_current=%d value_current=%d\n",
                expected, entry.first.object, keyGood, valueGood);
            return keyGood && valueGood;
        }
        std::fprintf(stderr, "VALUE_ROOT_IDENTITY_TARGET expected=%p missing=1\n", expected);
        return false;
    }
    static bool DiscoveredOwnership(BaseObject* expected)
    {
        const auto& discovered = Heap::GetHeap().cross_vm().discoveredExternObjects;
        auto entry = discovered.find(expected);
        return entry != discovered.end() && entry->second.size() == 1 &&
            entry->second.front().object == expected;
    }

    static bool CycleHandoffIdentity(BaseObject* expected)
    {
        auto& cross = Heap::GetHeap().cross_vm();
        std::lock_guard<std::mutex> lock(cross.cycleWorkStackMtx);
        const auto& discovered = Heap::GetHeap().cross_vm().discoveredExternObjects;
        auto entry = cross.cycleRefWorkStack.find(expected);
        const bool handedOff = entry != cross.cycleRefWorkStack.end() &&
            entry->second.size() == 1 && entry->second.front().object == expected;
        std::fprintf(stderr, "DISCOVERED_OWNER_HANDOFF empty=%d handed_off=%d\n",
            discovered.empty(), handedOff);
        return discovered.empty() && handedOff;
    }

};
}
namespace {
// An assertion must not leave the product collector parked while the harness
// stops GC workers. Cancellation is the ordinary product shutdown protocol.
struct BreakpointFailureCleanup {
    ~BreakpointFailureCleanup()
    {
        if (std::uncaught_exceptions() != 0) {
            ZAbort::abort();
            ConcurrentGCBreakpoints::ReleaseControl();
        }
    }
};
void* AllocateExportForeignRoot(void* argument)
{
    alignas(TypeInfo) static unsigned char storage[sizeof(TypeInfo)]{};
    auto* type = reinterpret_cast<TypeInfo*>(storage);
    type->SetType(TypeKind::TYPE_KIND_FOREIGN_PROXY);
    type->SetInstanceSize(sizeof(void*));
    type->SetFlagHasRefField();
    GCTib tib{};
    tib.tag = SIGN_BIT | 1;
    type->SetGCTib(tib);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(
        reinterpret_cast<uintptr_t>(storage), sizeof(storage));
    auto* object = static_cast<BaseObject*>(MCC_NewObject(type, TYPEINFO_PTR_SIZE + sizeof(void*)));
    *static_cast<U64*>(argument) = Heap::GetHeap().cross_vm().export_roots().RegisterExportRoot(object);
    return nullptr;
}
struct SparseRoot {
    U64 root = 0;
    std::vector<U64> roots;
    uintptr_t from = 0;
    uintptr_t to = 0;
    bool table = false;
    bool fromKey = false;
};
void* AllocateSparseExportRoot(void* argument)
{
    auto& result = *static_cast<SparseRoot*>(argument);
    auto* mutator = Mutator::GetMutator();
    mutator->SetManagedContext(false);
    alignas(TypeInfo) static unsigned char storage[sizeof(TypeInfo)]{};
    auto* type = reinterpret_cast<TypeInfo*>(storage);
    type->SetType(TypeKind::TYPE_KIND_FOREIGN_PROXY);
    type->SetInstanceSize(4096 - TYPEINFO_PTR_SIZE);
    type->SetFlagHasRefField();
    GCTib tib{};
    tib.tag = SIGN_BIT | 1;
    type->SetGCTib(tib);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(reinterpret_cast<uintptr_t>(storage), sizeof(storage));
    alignas(TypeInfo) static unsigned char fillerStorage[sizeof(TypeInfo)]{};
    auto* fillerType = reinterpret_cast<TypeInfo*>(fillerStorage);
    fillerType->SetType(TypeKind::TYPE_KIND_CLASS);
    fillerType->SetInstanceSize(4096 - TYPEINFO_PTR_SIZE);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(
        reinterpret_cast<uintptr_t>(fillerStorage), sizeof(fillerStorage));
    {
        HandleMark mark(*mutator);
        std::vector<Handle> objects;
        for (size_t i = 0; i < 4 * ZPageSizeSmall / 4096 - 1; ++i) {
            objects.emplace_back(mutator, static_cast<BaseObject*>(MCC_NewObject(type, 4096)));
        }
        objects.emplace_back(mutator, static_cast<BaseObject*>(MCC_NewObject(type, 4096)));
        Heap::GetHeap().RequestGC(GC_REASON_USER);
        BaseObject* selected = objects.front()();
        ZPage* selectedPage = Heap::page(to_zaddress_unsafe(reinterpret_cast<uintptr_t>(selected)));
        for (const auto& handle : objects) {
            BaseObject* object = handle();
            ZPage* page = Heap::page(to_zaddress_unsafe(reinterpret_cast<uintptr_t>(object)));
            if (page != selectedPage) {
                result.roots.push_back(Heap::GetHeap().cross_vm().export_roots().RegisterExportRoot(selected));
                if (result.roots.size() == 1) result.from = reinterpret_cast<uintptr_t>(selected);
                selectedPage = page;
            }
            selected = object;
        }
        result.roots.push_back(Heap::GetHeap().cross_vm().export_roots().RegisterExportRoot(selected));
        result.root = result.roots.front();
    }
    HandleMark fillMark(*mutator);
    std::vector<Handle> capacityRoots;
    alignas(TypeInfo) static unsigned char largeStorage[sizeof(TypeInfo)]{};
    auto* largeType = reinterpret_cast<TypeInfo*>(largeStorage);
    largeType->SetType(TypeKind::TYPE_KIND_CLASS);
    largeType->SetInstanceSize(ZPageSizeSmall - TYPEINFO_PTR_SIZE);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(
        reinterpret_cast<uintptr_t>(largeStorage), sizeof(largeStorage));
    while (Heap::GetHeap().page_allocator().GetUsedBytes() + ZPageSizeSmall <= 32 * 1024 * 1024) {
        capacityRoots.emplace_back(mutator,
            static_cast<BaseObject*>(MCC_NewObject(largeType, ZPageSizeSmall)));
    }
    std::fprintf(stderr, "VALUE_ROOT_CAPACITY used=%zu large_roots=%zu\n",
        Heap::GetHeap().page_allocator().GetUsedBytes(), capacityRoots.size());
    Heap::GetHeap().RequestGC(GC_REASON_USER);
    result.to = reinterpret_cast<uintptr_t>(Heap::GetHeap().cross_vm().export_roots().GetExportRoot(result.root));
    auto* forwarding = Heap::GetHeap().old().forwarding_table().get(to_zaddress_unsafe(result.to));
    result.table = forwarding != nullptr;
    result.fromKey = forwarding != nullptr && untype(forwarding->find(to_zaddress_unsafe(result.to))) != 0;
    std::fprintf(stderr, "VALUE_ROOT_SPARSE_PREP from=%zx to=%zx table=%d from_key=%d\n",
        result.from, result.to, result.table, result.fromKey);
    mutator->SetManagedContext(true);
    return nullptr;
}
}

#if defined(__linux__) && defined(MRT_DEBUG) && MRT_DEBUG == 1
GC_OTHER_VM_TEST(ZValueRoot, PublishedForwardingWithInaccessibleSource)
{
    if (!ZVerifyOops) {
        return;
    }

    GcHeapFixture heap;
    auto& cross = Heap::GetHeap().cross_vm();
    cross.ResurrectExportObject(heap.obj0);
    const zpointer input = StoreGoodPointer(heap.obj0);
    const zaddress source = from_object(heap.obj0);
    const zaddress destination = from_object(heap.obj1);
    heap.InstallPageOwner(heap.region0());
    ZGeneration* generation = heap.region0()->generation();
    ZForwarding* forwarding = generation->forwarding(unsafe(source));
    GC_EXPECT_TRUE(forwarding != nullptr);
    ForwardingCursor cursor = 0;
    forwarding->find(unsafe(source), &cursor);
    GC_EXPECT_EQ(forwarding->insert(source, destination, &cursor), destination);

    if (generation->id() == ZGenerationId::young) {
        ZGlobalsPointers::flip_young_relocate_start();
    } else {
        ZGlobalsPointers::flip_old_relocate_start();
    }
    GC_EXPECT_FALSE(ZPointer::is_load_good(input));
    GC_EXPECT_TRUE(ZBarrier::remap_generation(input) == generation);

    // Protect the source after publishing forwarding, as after from-space is released.
    GC_EXPECT_EQ(mprotect(heap.mapping, ZGranuleSize, PROT_NONE), 0);
    std::fprintf(stderr, "VALUE_ROOT_INACCESSIBLE_SOURCE from=%#zx to=%#zx ZVerifyOops=1\n",
                 raw(source), raw(destination));
    std::vector<BaseObject*> visited;
    cross.VisitMinorValueRoots([&](BaseObject* object) { visited.push_back(object); });
    const zaddress relocated = ZBarrier::make_load_good(input);
    const zaddress remapped = ZBarrier::make_load_good_no_relocate(input);
    GC_EXPECT_EQ(mprotect(heap.mapping, ZGranuleSize, PROT_READ | PROT_WRITE), 0);

    GC_EXPECT_EQ(visited.size(), 1U);
    GC_EXPECT_TRUE(visited.front() == heap.obj1);
    GC_EXPECT_EQ(relocated, destination);
    GC_EXPECT_EQ(remapped, destination);
}
#endif

// zUncoloredRoot.inline.hpp:62-69: a barrier-produced address retains its
// load-good identity when published in a value root. Stop at the real phase
// boundary so the assertion precedes any subsequent forwarding consumption.
GC_RUNTIME_OTHER_VM_TEST(ZValueRoot, ExportDiscoveryPreservesCurrentIdentity)
{
    RuntimeParam param{};
    param.heapParam.heapSize = 512 * 1024;
    param.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    U64 root = 0;
    auto task = RunCJTask(AllocateExportForeignRoot, &root);
    GC_EXPECT_TRUE(task != nullptr);
    void* returned = nullptr;
    GC_EXPECT_EQ(GetTaskRet(task, &returned), E_OK);
    ReleaseHandle(task);
    ConcurrentGCBreakpoints::AcquireControl();
    BreakpointFailureCleanup cleanup;
    GC_EXPECT_TRUE(ConcurrentGCBreakpoints::RunTo("AFTER CONCURRENT REFERENCE PROCESSING STARTED"));
    auto* expected = Heap::GetHeap().cross_vm().export_roots().GetExportRoot(root);
    GC_EXPECT_TRUE(RelocationReceiptTest::DiscoveredIdentity(expected));
    ConcurrentGCBreakpoints::RunToIdle();
    ConcurrentGCBreakpoints::ReleaseControl();
    Heap::GetHeap().cross_vm().export_roots().RemoveExportRoot(root);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

// A real minor cycle changes the remap epoch after old root enumeration.
// The owner is already old, so the young table has no forwarding for it:
// make_load_good must retain that address and publish a current carrier.
GC_RUNTIME_OTHER_VM_TEST(ZValueRoot, YoungFlipBetweenEnumerationAndConsumption)
{
    RuntimeParam param{};
    param.heapParam.heapSize = 512 * 1024;
    param.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    U64 root = 0;
    auto task = RunCJTask(AllocateExportForeignRoot, &root);
    GC_EXPECT_TRUE(task != nullptr);
    void* returned = nullptr;
    GC_EXPECT_EQ(GetTaskRet(task, &returned), E_OK);
    ReleaseHandle(task);
    ConcurrentGCBreakpoints::AcquireControl();
    BreakpointFailureCleanup cleanup;
    GC_EXPECT_TRUE(ConcurrentGCBreakpoints::RunTo("BEFORE MARKING COMPLETED"));
    const uintptr_t savedColor = g_cjLoadGoodMask;
    BaseObject* before = Heap::GetHeap().cross_vm().export_roots().GetExportRoot(root);
    Heap::GetHeap().RequestGC(GC_REASON_YOUNG);
    const bool colorChanged = !ZPointer::is_load_good(ZAddress::color(zaddress::null, savedColor));
    GC_EXPECT_TRUE(ConcurrentGCBreakpoints::RunTo("AFTER CONCURRENT REFERENCE PROCESSING STARTED"));
    BaseObject* after = Heap::GetHeap().cross_vm().export_roots().GetExportRoot(root);
    const bool currentIdentity = RelocationReceiptTest::DiscoveredIdentity(after);
    std::fprintf(stderr, "VALUE_ROOT_EPOCH_TARGET before=%p after=%p color_changed=%d current_identity=%d\n",
        before, after, colorChanged, currentIdentity);
    GC_EXPECT_TRUE(colorChanged && before == after && currentIdentity);
    ConcurrentGCBreakpoints::RunToIdle();
    ConcurrentGCBreakpoints::ReleaseControl();
    Heap::GetHeap().cross_vm().export_roots().RemoveExportRoot(root);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

// In-place relocation under a full 32MiB heap: export roots pinned one per
// sparse old small page must be re-resolved to their current addresses after
// the old relocation set completes (issue #839 regression).
GC_RUNTIME_OTHER_VM_TEST(ZValueRoot, CurrentDestinationOnForwardedPage)
{
    RuntimeParam param{};
    param.heapParam.heapSize = 32 * 1024;
    param.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    SparseRoot root;
    auto task = RunCJTask(AllocateSparseExportRoot, &root);
    GC_EXPECT_TRUE(task != nullptr);
    void* returned = nullptr;
    GC_EXPECT_EQ(GetTaskRet(task, &returned), E_OK);
    ReleaseHandle(task);
    ConcurrentGCBreakpoints::AcquireControl();
    BreakpointFailureCleanup cleanup;
    GC_EXPECT_TRUE(ConcurrentGCBreakpoints::RunTo("AFTER CONCURRENT REFERENCE PROCESSING STARTED"));
    auto* current = Heap::GetHeap().cross_vm().export_roots().GetExportRoot(root.root);
    const bool identity = RelocationReceiptTest::DiscoveredIdentity(current);
    std::fprintf(stderr, "VALUE_ROOT_DESTINATION_TARGET moved=%d table=%d from_key=%d identity=%d\n",
        root.from != root.to, root.table, root.fromKey, identity);
    // ZGC zGeneration.cpp:205-213: forwardings are dropped at the next old
    // collection's relocation-set reset, so table presence is observational;
    // the invariant is re-resolution (moved, current identity) and that a
    // present forwarding never names the destination as a from-key.
    GC_EXPECT_TRUE(root.from != root.to && identity && !root.fromKey);
    ConcurrentGCBreakpoints::RunToIdle();
    ConcurrentGCBreakpoints::ReleaseControl();
    for (U64 id : root.roots) Heap::GetHeap().cross_vm().export_roots().RemoveExportRoot(id);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

// zGeneration.cpp:1228 / zReferenceProcessor.cpp:347-359: only the owner
// generation checks its discovered list at the next cycle's mark start.
GC_RUNTIME_OTHER_VM_TEST(ZValueRoot, MinorPreservesOldDiscoveredOwnership)
{
    RuntimeParam param{};
    param.heapParam.heapSize = 512 * 1024;
    param.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    U64 root = 0;
    auto task = RunCJTask(AllocateExportForeignRoot, &root);
    GC_EXPECT_TRUE(task != nullptr);
    void* returned = nullptr;
    GC_EXPECT_EQ(GetTaskRet(task, &returned), E_OK);
    ReleaseHandle(task);
    ConcurrentGCBreakpoints::AcquireControl();
    BreakpointFailureCleanup cleanup;
    GC_EXPECT_TRUE(ConcurrentGCBreakpoints::RunTo("AFTER CONCURRENT REFERENCE PROCESSING STARTED"));
    BaseObject* before = Heap::GetHeap().cross_vm().export_roots().GetExportRoot(root);
    const bool produced = RelocationReceiptTest::DiscoveredOwnership(before);
    const auto oldSequence = Heap::GetHeap().old().seqnum();
    const auto youngSequence = Heap::GetHeap().young().seqnum();
    Heap::GetHeap().RequestGC(GC_REASON_YOUNG);
    BaseObject* after = Heap::GetHeap().cross_vm().export_roots().GetExportRoot(root);
    const bool preserved = RelocationReceiptTest::DiscoveredOwnership(after);
    const bool minorCompleted = Heap::GetHeap().young().seqnum() > youngSequence &&
        Heap::GetHeap().old().seqnum() == oldSequence;
    std::fprintf(stderr, "DISCOVERED_OWNER_ISOLATION produced=%d preserved=%d minor_completed=%d\n",
        produced, preserved, minorCompleted);
    GC_EXPECT_TRUE(produced && preserved && before == after && minorCompleted);
    ConcurrentGCBreakpoints::RunToIdle();
    const bool consumed = RelocationReceiptTest::CycleHandoffIdentity(Heap::GetHeap().cross_vm().export_roots().GetExportRoot(root));
    GC_EXPECT_TRUE(consumed);
    // A subsequent owner cycle must pass the real mark-start empty check.
    GC_EXPECT_TRUE(ConcurrentGCBreakpoints::RunTo("AFTER CONCURRENT REFERENCE PROCESSING STARTED"));
    const bool rediscovered = RelocationReceiptTest::DiscoveredOwnership(Heap::GetHeap().cross_vm().export_roots().GetExportRoot(root));
    std::fprintf(stderr, "DISCOVERED_OWNER_NEXT_CYCLE rediscovered=%d\n", rediscovered);
    GC_EXPECT_TRUE(rediscovered);
    ConcurrentGCBreakpoints::RunToIdle();
    ConcurrentGCBreakpoints::ReleaseControl();
    Heap::GetHeap().cross_vm().export_roots().RemoveExportRoot(root);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

namespace {
struct ExportTaskInputs {
    bool includeYoung = true;
    BaseObject* young = nullptr;
    BaseObject* old = nullptr;
    U64 handles[3]{};
};
void* AllocateExportTaskInputs(void* argument)
{
    auto& input = *static_cast<ExportTaskInputs*>(argument);
    auto& heap = Heap::GetHeap();
    alignas(TypeInfo) static unsigned char storage[sizeof(TypeInfo)]{};
    auto* type = reinterpret_cast<TypeInfo*>(storage);
    type->SetType(TypeKind::TYPE_KIND_CLASS);
    type->SetInstanceSize(sizeof(uint64_t));
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(
        reinterpret_cast<uintptr_t>(storage), sizeof(storage));
    input.young = reinterpret_cast<BaseObject*>(heap.object_allocator().alloc_for_relocation(16, PageAge::eden));
    input.old = reinterpret_cast<BaseObject*>(heap.object_allocator().alloc_for_relocation(16, PageAge::old));
    input.young->SetClassInfo(type);
    input.old->SetClassInfo(type);
    if (input.includeYoung) { input.handles[0] = heap.cross_vm().export_roots().RegisterExportRoot(input.young); }
    input.handles[1] = heap.cross_vm().export_roots().RegisterExportRoot(input.old);
    if (input.includeYoung) { input.handles[2] = heap.cross_vm().export_roots().RegisterExportRoot(input.young); }
    return nullptr;
}
}

// Observe the real root phase before mark-follow or mark-end can publish a
// forgotten stack. Inputs use the public export registry; the product pause
// owns both generation flips, and mark_roots owns task dispatch and merging.
static void CheckExportTaskPublication(bool includeYoung)
{
    RuntimeParam param{};
    param.heapParam.heapSize = 512 * 1024;
    param.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    ExportTaskInputs input;
    input.includeYoung = includeYoung;
    auto task = RunCJTask(AllocateExportTaskInputs, &input);
    GC_EXPECT_TRUE(task != nullptr);
    void* returned = nullptr;
    GC_EXPECT_EQ(GetTaskRet(task, &returned), E_OK);
    ReleaseHandle(task);
    size_t localYoung = 0, localOld = 0, publishedYoung = 0, publishedOld = 0;
    {
        DriverLocker lock;
        auto& heap = Heap::GetHeap();
        YoungTypeSetter type(heap.young(), ZYoungType::major_partial_roots);
        heap.young().pause_mark_start();
        heap.old().mark_roots();
        heap.old().Workers()->threads_do([&](WorkerThread* worker) {
            const auto* data = worker->gc_data();
            if (data != nullptr) {
                localYoung += data->markStacks[0].Population();
                localOld += data->markStacks[1].Population();
            }
        });
        // Include the driver: the deleted task-external route used its TLS.
        localYoung += ThreadLocal::GetGCData().markStacks[0].Population();
        localOld += ThreadLocal::GetGCData().markStacks[1].Population();
        publishedYoung = heap.young().Mark().Stripes().Population();
        publishedOld = heap.old().Mark().Stripes().Population();
        std::fprintf(stderr, "EXPORT_TASK_TARGET executed=1 local_young=%zu local_old=%zu published_young=%zu published_old=%zu\n",
            localYoung, localOld, publishedYoung, publishedOld);
    }
    // Shutdown owns cleanup even in a cut arm; evaluate the captured boundary
    // result without an earlier existence assertion masking its verdict.
    Heap::GetHeap().cross_vm().export_roots().RemoveExportRoot(input.handles[1]);
    if (includeYoung) {
        Heap::GetHeap().cross_vm().export_roots().RemoveExportRoot(input.handles[0]);
        Heap::GetHeap().cross_vm().export_roots().RemoveExportRoot(input.handles[2]);
    }
    const auto fini = FiniCJRuntime();
    GC_EXPECT_TRUE(localYoung == 0 && localOld == 0 && (!includeYoung || publishedYoung > 0) && publishedOld > 0);
    GC_EXPECT_EQ(fini, E_OK);
}

GC_RUNTIME_OTHER_VM_TEST(ZValueRoot, ExportTaskPublishesBothGenerations)
{
    CheckExportTaskPublication(true);
}
GC_RUNTIME_OTHER_VM_TEST(ZValueRoot, ExportTaskPublishesOldOnly)
{
    CheckExportTaskPublication(false);
}


namespace {
void CheckRootTaskHandshake(bool positiveControl)
{
    RuntimeParam param{};
    param.heapParam.heapSize = 512 * 1024;
    param.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    std::atomic<Mutator*> owner{nullptr};
    std::atomic<bool> enter{false}, running{false}, finish{false}, done{false};
    std::thread mutator([&] {
        auto& manager = MutatorManager::Instance();
        auto* current = manager.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
        owner.store(current, std::memory_order_release);
        while (!enter.load(std::memory_order_acquire)) { std::this_thread::yield(); }
        current->DoLeaveSaferegion();
        running.store(true, std::memory_order_release);
        while (!finish.load(std::memory_order_acquire)) { std::this_thread::yield(); }
        current->DoEnterSaferegion();
        manager.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    });
    while (owner.load(std::memory_order_acquire) == nullptr) { std::this_thread::yield(); }
    bool observedHandshake = false, completedWithoutHandshake = false;
    {
        DriverLocker lock;
        auto& heap = Heap::GetHeap();
        YoungTypeSetter type(heap.young(), ZYoungType::major_partial_roots);
        heap.young().pause_mark_start();
        enter.store(true, std::memory_order_release);
        while (!running.load(std::memory_order_acquire)) { std::this_thread::yield(); }
        std::thread roots([&] {
            // The real mark driver is a GC thread, including its handshake.
            ThreadLocal::SetThreadType(ThreadType::GC_THREAD);
            if (positiveControl) { (void)heap.old().Mark().Flush(); }
            else { heap.old().mark_roots(); }
            done.store(true, std::memory_order_release);
        });
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!done.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline) {
            if (owner.load()->GetHandshakeState().has_operation()) { observedHandshake = true; break; }
            std::this_thread::yield();
        }
        completedWithoutHandshake = done.load(std::memory_order_acquire) && !observedHandshake;
        finish.store(true, std::memory_order_release);
        roots.join();
        mutator.join();
    }
    std::fprintf(stderr, "ROOT_TASK_HANDSHAKE_TARGET executed=1 positive=%d handshake=%d completed_without_handshake=%d\n",
                 positiveControl, observedHandshake, completedWithoutHandshake);
    GC_EXPECT_TRUE(positiveControl ? observedHandshake : completedWithoutHandshake);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}
}
GC_RUNTIME_OTHER_VM_TEST(ZRootTask, OldRootTaskHasNoExtraHandshake) { CheckRootTaskHandshake(false); }
GC_RUNTIME_OTHER_VM_TEST(ZRootTask, HandshakeObservationPositiveControl) { CheckRootTaskHandshake(true); }

#if defined(MRT_TESTABLE_INTERNALS)
// ZGC zMark.cpp:535-622: a worker handshake publishes an owner's partial
// stack before the mark-completed breakpoint. The owner stays attached and
// outside saferegion until observation, so exit/saferegion flush cannot help.
GC_RUNTIME_OTHER_VM_TEST(ZMarkFlush, ConcurrentWorkerPublishesPartialMutatorStack)
{
    RuntimeParam param{};
    param.heapParam.heapSize = 512 * 1024;
    param.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    U64 root = 0;
    auto task = RunCJTask(AllocateExportForeignRoot, &root);
    GC_EXPECT_TRUE(task != nullptr);
    void* returned = nullptr;
    GC_EXPECT_EQ(GetTaskRet(task, &returned), E_OK);
    ReleaseHandle(task);
    ConcurrentGCBreakpoints::AcquireControl();
    BreakpointFailureCleanup cleanup;
    GC_EXPECT_TRUE(ConcurrentGCBreakpoints::RunTo("AFTER MARKING STARTED"));
    BaseObject* object = Heap::GetHeap().cross_vm().export_roots().GetExportRoot(root);
    std::atomic<bool> ready{false};
    std::atomic<unsigned> requests{1};
    std::atomic<bool> observe{false};
    std::atomic<bool> observed{false};
    std::atomic<bool> release{false};
    size_t before = 0;
    size_t after = 0;
    std::thread owner([&] {
        auto& manager = MutatorManager::Instance();
        Mutator* mutator = manager.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
        mutator->LeaveSaferegion();
        auto& mark = Heap::GetHeap().old().Mark();
        auto& stacks = mark.Stacks();
        // One valid, already-live object's mark-only work is sufficient to
        // create an unfilled stack, without introducing a second root model.
        const auto address = from_object(object);
        while (!release.load(std::memory_order_acquire)) {
            const unsigned input = requests.exchange(0, std::memory_order_acq_rel);
            if (input != 0) {
                stacks.Push(mark.Stripes(), mark.Stripes().StripeForAddress(raw(address)),
                    MarkStackEntry(untype(ZAddress::offset(address)), false, false, false, false), true);
                if (input == 2) {
                    // ZGC zBarrierSet.cpp:271-273: real thread detach flushes
                    // its remaining stack. Schedule this input after the
                    // handshake to exercise Flush's independent stripes term.
                    mutator->EnterSaferegion(false);
                    manager.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
                    ready.store(true, std::memory_order_release); // STRIPES_INPUT_READY
                    return;
                }
                before = stacks.Population();
                ready.store(true, std::memory_order_release);
            }
            ProcessSafepointIfRequested(ThreadLocal::GetThreadLocalData());
            if (observe.load(std::memory_order_acquire) && !observed.load()) {
                after = stacks.Population();
                observed.store(true, std::memory_order_release);
            }
            std::this_thread::yield();
        }
        mutator->EnterSaferegion(false);
        manager.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    });
    while (!ready.load(std::memory_order_acquire)) { std::this_thread::yield(); }
    const bool reached = ConcurrentGCBreakpoints::RunTo("BEFORE MARKING COMPLETED");
    observe.store(true, std::memory_order_release);
    while (!observed.load(std::memory_order_acquire)) { std::this_thread::yield(); }
    release.store(true, std::memory_order_release);
    owner.join();
    std::fprintf(stderr, "MARK_FLUSH_PARTIAL_TARGET reached=%d before=%zu after=%zu\n", reached, before, after);
    GC_EXPECT_TRUE(reached && before == 1 && after == 0);
    ConcurrentGCBreakpoints::RunToIdle();
    ConcurrentGCBreakpoints::ReleaseControl();
    Heap::GetHeap().cross_vm().export_roots().RemoveExportRoot(root);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}
#endif
