// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#include "gc_unittest.hpp"
#include "gc_heap_fixture.hpp"
#include "gc_worker_fixture.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>
#include <vector>

#include "Cangjie.h"
#include "Common/BaseObject.inline.h"
#include "Heap/z/zAddress.inline.hpp"
#include "Heap/z/zBarrier.inline.hpp"
#include "Heap/z/zGeneration.inline.hpp"
#include "Heap/z/zMark.hpp"
#include "Heap/z/zMark.inline.hpp"
#include "Heap/z/zMarkContext.hpp"
#include "Heap/z/zMarkStack.hpp"
#include "Heap/z/zPage.inline.hpp"
#include "Heap/z/zRemembered.hpp"
#include "Heap/z/zRememberedSet.hpp"
#include "Heap/z/zStoreBarrierBuffer.hpp"
#include "Heap/z/zStoreBarrierBuffer.inline.hpp"
#include "Mutator/Mutator.h"
#include "Mutator/Mutator.inline.h"
#include "Mutator/MutatorManager.h"
#include "Mutator/ThreadLocal.h"
#include "Mutator/ThreadSMR.h"
#include "Mutator/VMOperation.h"
#include "ObjectModel/MArray.inline.h"
#include "ObjectModel/RefField.inline.h"
#include "TypeInfoManager.h"

#if defined(MRT_TESTABLE_INTERNALS) && defined(CJCJ_SELFHOST_ZGC_ALLOC)
extern "C" void MRT_TestResetZgcMutatorLeafCalls();
extern "C" uint64_t MRT_TestZgcMutatorRequestAllCalls();
extern "C" uint64_t MRT_TestZgcMutatorCompactRunningCalls();
extern "C" void CJCJ_ZMutatorRequestAll(void* mutators, size_t count, size_t flagOffset, uint64_t flag);
#endif

namespace {
using namespace MapleRuntime;
using namespace MapleRuntime::GcUnit;

#if defined(__linux__) && defined(MRT_TESTABLE_INTERNALS)
bool WaitUntil(const std::function<bool()>& pred, int timeoutMs = 5000)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (!pred()) {
        if (std::chrono::steady_clock::now() >= deadline) {
            return false;
        }
        std::this_thread::yield();
    }
    return true;
}
#endif
} // namespace

#if defined(__linux__) && defined(MRT_TESTABLE_INTERNALS)
GC_OTHER_VM_TEST(ZgcLatencyOpt, ThreadSmrDoubleCheckWakesWaiterAndReclaimsRetired)
{
    auto* identity = reinterpret_cast<Mutator*>(static_cast<uintptr_t>(0x6b0000000080ULL));
    ThreadsSMRSupport::add_thread(identity);

    std::atomic<bool> handleAcquired{false};
    std::atomic<bool> releaseHandle{false};
    std::atomic<bool> waiterEntered{false};
    std::atomic<bool> waiterDone{false};

    std::thread reader([&] {
        SMRThread smr;
        ThreadsListHandle held;
        GC_EXPECT_TRUE(held.includes(identity));
        handleAcquired.store(true, std::memory_order_release);
        GC_EXPECT_TRUE(WaitUntil([&] { return releaseHandle.load(std::memory_order_acquire); }));
    });

    GC_EXPECT_TRUE(WaitUntil([&] { return handleAcquired.load(std::memory_order_acquire); }));

    // Removing while reader holds the old list retires that list (setting hasRetired).
    ThreadsSMRSupport::remove_thread(identity);

    std::thread deleter([&] {
        waiterEntered.store(true, std::memory_order_release);
        ThreadsSMRSupport::wait_until_not_protected(identity);
        waiterDone.store(true, std::memory_order_release);
    });

    GC_EXPECT_TRUE(WaitUntil([&] { return waiterEntered.load(std::memory_order_acquire); }));
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    // Must remain blocked while reader still protects the list.
    GC_EXPECT_FALSE(waiterDone.load(std::memory_order_acquire));

    // Releasing the reader's handle must observe deleteNotify/hasRetired and wake deleter.
    releaseHandle.store(true, std::memory_order_release);
    reader.join();
    GC_EXPECT_TRUE(WaitUntil([&] { return waiterDone.load(std::memory_order_acquire); }));
    deleter.join();
    GC_EXPECT_FALSE(ThreadsSMRSupport::is_a_protected_JavaThread(identity));
}

GC_RUNTIME_OTHER_VM_TEST(ZgcLatencyOpt, StwSinglePassStopsActiveAndParkedMutators)
{
    RuntimeParam param{};
    param.heapParam.heapSize = 64 * 1024;
    param.coParam.processorNum = 2;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);

    // Exceed kInlineMutators (64) to exercise both inline and overflow buffer paths.
    constexpr int kParkedCount = 68;
    constexpr int kActiveCount = 4;
    std::atomic<int> ready{0};
    std::atomic<bool> stop{false};
    std::atomic<uint64_t> activeProgress[kActiveCount];
    for (int i = 0; i < kActiveCount; ++i) {
        activeProgress[i].store(0, std::memory_order_relaxed);
    }

    std::vector<Mutator*> trackedMutators(kParkedCount + kActiveCount, nullptr);
    std::vector<std::thread> threads;
    threads.reserve(kParkedCount + kActiveCount);

    for (int i = 0; i < kParkedCount; ++i) {
        threads.emplace_back([&, i] {
            Mutator* m = MutatorManager::Instance().CreateRuntimeMutator(ThreadType::FP_THREAD);
            m->EnterSaferegion(false);
            trackedMutators[i] = m;
            ready.fetch_add(1, std::memory_order_release);
            while (!stop.load(std::memory_order_acquire)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            MutatorManager::Instance().DestroyRuntimeMutator(ThreadType::FP_THREAD);
        });
    }

    for (int i = 0; i < kActiveCount; ++i) {
        threads.emplace_back([&, i] {
            Mutator* m = MutatorManager::Instance().CreateRuntimeMutator(ThreadType::FP_THREAD);
            (void)m->LeaveSaferegion();
            ThreadLocalData* tls = ThreadLocal::GetThreadLocalData();
            trackedMutators[kParkedCount + i] = m;
            ready.fetch_add(1, std::memory_order_release);
            while (!stop.load(std::memory_order_acquire)) {
                activeProgress[i].fetch_add(1, std::memory_order_relaxed);
                ProcessSafepointIfRequested(tls);
            }
            m->EnterSaferegion(false);
            MutatorManager::Instance().DestroyRuntimeMutator(ThreadType::FP_THREAD);
        });
    }

    GC_EXPECT_TRUE(WaitUntil([&] { return ready.load(std::memory_order_acquire) == kParkedCount + kActiveCount; }));

#if defined(MRT_TESTABLE_INTERNALS) && defined(CJCJ_SELFHOST_ZGC_ALLOC)
    MRT_TestResetZgcMutatorLeafCalls();
#endif

    class VM_VerifyStw final : public VMOperation {
    public:
        explicit VM_VerifyStw(const std::vector<Mutator*>& mutators) : mutators(mutators) {}
        const char* name() const override { return "VM_VerifyStw"; }
        bool evaluate_at_safepoint() const override { return true; }
        void doit() override
        {
            worldStopped = MutatorManager::Instance().WorldStopped();
            suspCount = MutatorManager::Instance().GetSuspensionMutatorCount();
            allStopped = true;
            for (Mutator* m : mutators) {
                if (m == nullptr || !m->InSaferegion()) {
                    allStopped = false;
                }
            }
#if defined(MRT_TESTABLE_INTERNALS) && defined(CJCJ_SELFHOST_ZGC_ALLOC)
            // Exercise the resolved request leaf while the real VMThread STW
            // operation owns the stopped world. This makes MUTB observable even
            // though the production global-poll fallback can mask a missing
            // first broadcast during normal execution.
            CJCJ_ZMutatorRequestAll(const_cast<Mutator**>(mutators.data()), mutators.size(),
                                    Mutator::SuspensionFlagOffset(), Mutator::SuspensionType::SUSPENSION_FOR_SYNC);
            requestFlagsSet = true;
            for (Mutator* m : mutators) {
                if (m == nullptr || !m->HasSuspensionRequest(Mutator::SuspensionType::SUSPENSION_FOR_SYNC)) {
                    requestFlagsSet = false;
                }
            }
#endif
        }
        const std::vector<Mutator*>& mutators;
        bool worldStopped = false;
        bool allStopped = false;
        uint32_t suspCount = 0;
#if defined(MRT_TESTABLE_INTERNALS) && defined(CJCJ_SELFHOST_ZGC_ALLOC)
        bool requestFlagsSet = false;
#endif
    };

    for (int iter = 0; iter < 15; ++iter) {
        uint64_t before[kActiveCount];
        for (int i = 0; i < kActiveCount; ++i) {
            before[i] = activeProgress[i].load(std::memory_order_relaxed);
        }
        VM_VerifyStw op(trackedMutators);
        VMThread::execute(&op);
        GC_EXPECT_TRUE(op.worldStopped);
        GC_EXPECT_TRUE(op.allStopped);
        GC_EXPECT_TRUE(op.suspCount >= static_cast<uint32_t>(kParkedCount + kActiveCount));
#if defined(MRT_TESTABLE_INTERNALS) && defined(CJCJ_SELFHOST_ZGC_ALLOC)
        GC_EXPECT_TRUE(op.requestFlagsSet);
        GC_EXPECT_TRUE(MRT_TestZgcMutatorRequestAllCalls() > 0);
        GC_EXPECT_TRUE(MRT_TestZgcMutatorCompactRunningCalls() > 0);
#endif
        for (int i = 0; i < kActiveCount; ++i) {
            GC_EXPECT_TRUE(WaitUntil([&] {
                return activeProgress[i].load(std::memory_order_relaxed) > before[i];
            }));
        }
    }

    stop.store(true, std::memory_order_release);
    for (auto& t : threads) {
        t.join();
    }
    FiniCJRuntime();
}

GC_OTHER_VM_TEST(ZgcLatencyOpt, YoungLeafMarkingAccountsWithoutStackPush)
{
    GcHeapFixture fx;
    ZAddress::OnHeapCreated(fx.heapStart);
    ZAddress::OnHeapExtended(fx.heapStart + GcHeapFixture::kUnits * ZGranuleSize);

    ZPage* page = fx.region1();
    page->reset(PageAge::eden);

    // Leaf class (no ref fields, 32B total)
    alignas(TypeInfo) unsigned char leafTiStorage[sizeof(TypeInfo)]{};
    auto* leafTi = reinterpret_cast<TypeInfo*>(leafTiStorage);
    leafTi->SetType(TypeKind::TYPE_KIND_CLASS);
    leafTi->SetInstanceSize(24);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(
        reinterpret_cast<uintptr_t>(leafTiStorage), sizeof(leafTiStorage));

    // Container class (6 ref fields)
    alignas(TypeInfo) unsigned char containerTiStorage[sizeof(TypeInfo)]{};
    auto* containerTi = reinterpret_cast<TypeInfo*>(containerTiStorage);
    containerTi->SetType(TypeKind::TYPE_KIND_CLASS);
    containerTi->SetFlagHasRefField();
    containerTi->SetInstanceSize(6 * sizeof(uintptr_t));
    GCTib containerTib{};
    containerTib.tag = SIGN_BIT | ((uint64_t{1} << 6) - 1);
    containerTi->SetGCTib(containerTib);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(
        reinterpret_cast<uintptr_t>(containerTiStorage), sizeof(containerTiStorage));

    // Non-leaf child class (1 ref field)
    alignas(TypeInfo) unsigned char nonLeafTiStorage[sizeof(TypeInfo)]{};
    auto* nonLeafTi = reinterpret_cast<TypeInfo*>(nonLeafTiStorage);
    nonLeafTi->SetType(TypeKind::TYPE_KIND_CLASS);
    nonLeafTi->SetFlagHasRefField();
    nonLeafTi->SetInstanceSize(sizeof(uintptr_t));
    GCTib nonLeafTib{};
    nonLeafTib.tag = SIGN_BIT | 1;
    nonLeafTi->SetGCTib(nonLeafTib);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(
        reinterpret_cast<uintptr_t>(nonLeafTiStorage), sizeof(nonLeafTiStorage));

    // Contiguous reference array of leafTi
    alignas(TypeInfo) unsigned char refArrayTiStorage[sizeof(TypeInfo)]{};
    auto* refArrayTi = reinterpret_cast<TypeInfo*>(refArrayTiStorage);
    refArrayTi->SetType(TypeKind::TYPE_KIND_RAWARRAY);
    refArrayTi->SetFlagHasRefField();
    refArrayTi->SetComponentTypeInfo(leafTi);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(
        reinterpret_cast<uintptr_t>(refArrayTiStorage), sizeof(refArrayTiStorage));

    // Pair struct (word0 = ref, word1 = scalar) and pair array
    alignas(TypeInfo) unsigned char pairStructTiStorage[sizeof(TypeInfo)]{};
    auto* pairStructTi = reinterpret_cast<TypeInfo*>(pairStructTiStorage);
    pairStructTi->SetType(TypeKind::TYPE_KIND_STRUCT);
    pairStructTi->SetFlagHasRefField();
    pairStructTi->SetInstanceSize(2 * sizeof(uintptr_t));
    GCTib pairTib{};
    pairTib.tag = SIGN_BIT | 1; // word 0 is ref, word 1 is primitive
    pairStructTi->SetGCTib(pairTib);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(
        reinterpret_cast<uintptr_t>(pairStructTiStorage), sizeof(pairStructTiStorage));

    alignas(TypeInfo) unsigned char pairArrayTiStorage[sizeof(TypeInfo)]{};
    auto* pairArrayTi = reinterpret_cast<TypeInfo*>(pairArrayTiStorage);
    pairArrayTi->SetType(TypeKind::TYPE_KIND_RAWARRAY);
    pairArrayTi->SetFlagHasRefField();
    pairArrayTi->SetComponentTypeInfo(pairStructTi);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(
        reinterpret_cast<uintptr_t>(pairArrayTiStorage), sizeof(pairArrayTiStorage));

    auto place = [&](MAddress& cursor, TypeInfo* ti, size_t totalBytes) -> BaseObject* {
        MAddress addr = AlignUp(cursor, size_t{8});
        *reinterpret_cast<uintptr_t*>(addr) = reinterpret_cast<uintptr_t>(ti);
        cursor = addr + AlignUp(totalBytes, size_t{8});
        return reinterpret_cast<BaseObject*>(addr);
    };

    MAddress cur = page->GetRegionStart() + 64;
    auto* container = place(cur, containerTi, TYPEINFO_PTR_SIZE + 6 * sizeof(uintptr_t));
    auto* nonLeafChild = place(cur, nonLeafTi, TYPEINFO_PTR_SIZE + sizeof(uintptr_t));
    HeapSlotAt<>(reinterpret_cast<MAddress>(nonLeafChild) + TYPEINFO_PTR_SIZE).StoreColoured(zpointer::null);

    std::vector<BaseObject*> objLeaves;
    for (int i = 0; i < 4; ++i) {
        objLeaves.push_back(place(cur, leafTi, 32));
    }
    auto* cFields = reinterpret_cast<HeapSlot<>*>(reinterpret_cast<MAddress>(container) + TYPEINFO_PTR_SIZE);
    for (int i = 0; i < 4; ++i) {
        cFields[i].StoreColoured(ZAddress::store_good(from_object(objLeaves[i])));
    }
    cFields[4].StoreColoured(ZAddress::store_good(from_object(objLeaves[0]))); // duplicate
    cFields[5].StoreColoured(ZAddress::store_good(from_object(nonLeafChild)));

    // Contiguous leaf array (8 slots: 6 distinct leaves + 2 duplicates)
    auto* refArr = reinterpret_cast<MArray*>(place(cur, refArrayTi, sizeof(MArray) + 8 * sizeof(uintptr_t)));
    refArr->SetLength(8);
    auto* refSlots = reinterpret_cast<HeapSlot<>*>(refArr->ConvertToCArray());
    std::vector<BaseObject*> arrLeaves;
    for (int i = 0; i < 6; ++i) {
        arrLeaves.push_back(place(cur, leafTi, 32));
        refSlots[i].StoreColoured(ZAddress::store_good(from_object(arrLeaves[i])));
    }
    refSlots[6].StoreColoured(ZAddress::store_good(from_object(arrLeaves[0])));
    refSlots[7].StoreColoured(ZAddress::store_good(from_object(arrLeaves[1])));

    // Pair array (6 pairs: 4 distinct leaves + 2 duplicates)
    auto* pairArr = reinterpret_cast<MArray*>(place(cur, pairArrayTi, sizeof(MArray) + 6 * 2 * sizeof(uintptr_t)));
    pairArr->SetLength(6);
    auto* pairSlots = reinterpret_cast<HeapSlot<>*>(pairArr->ConvertToCArray());
    std::vector<BaseObject*> pairLeaves;
    for (int i = 0; i < 4; ++i) {
        pairLeaves.push_back(place(cur, leafTi, 32));
        pairSlots[2 * i].StoreColoured(ZAddress::store_good(from_object(pairLeaves[i])));
        *reinterpret_cast<uintptr_t*>(pairSlots + 2 * i + 1) = static_cast<uintptr_t>(i + 100);
    }
    pairSlots[8].StoreColoured(ZAddress::store_good(from_object(pairLeaves[0])));
    *reinterpret_cast<uintptr_t*>(pairSlots + 9) = 200;
    pairSlots[10].StoreColoured(ZAddress::store_good(from_object(pairLeaves[1])));
    *reinterpret_cast<uintptr_t*>(pairSlots + 11) = 201;

    page->SetRegionAllocPtr(cur);

    // Flip young mark-start colors so existing store-good pointers become mark-bad.
    auto& young = *ZGeneration::young();
    ZGlobalsPointers::flip_young_mark_start();
    young.set_phase(ZGeneration::Phase::Mark);
    ZPageTest::MakeRelocatable(*page);
    young.Mark().ResizeWorkers(1);
    young.Mark().Stripes().SetNStripes(1);

    WorkerFixture worker;
    MarkThreadLocalStacks stacks(1);
    MarkContext ctx(1, 0, young.Mark().Stripes(), stacks);

    // 1) Follow container object: 4 leaves must be accounted directly, ONLY 1 nonLeafChild pushed!
    young.Mark().MarkAndFollow(ctx, MarkStackEntry(untype(ZAddress::offset(from_object(container))),
                                                   true, true, true, false));
    GC_EXPECT_EQ(stacks.Population(), size_t{1});

    // Drain the 1 nonLeafChild
    young.Mark().Drain(ctx, 0);
    GC_EXPECT_TRUE(stacks.IsEmpty());

    // 2) Follow contiguous leaf array: ZERO entries pushed!
    young.Mark().MarkAndFollow(ctx, MarkStackEntry(untype(ZAddress::offset(from_object(refArr))),
                                                   true, true, true, false));
    GC_EXPECT_TRUE(stacks.IsEmpty());

    // 3) Follow pair leaf array: ZERO entries pushed!
    young.Mark().MarkAndFollow(ctx, MarkStackEntry(untype(ZAddress::offset(from_object(pairArr))),
                                                   true, true, true, false));
    GC_EXPECT_TRUE(stacks.IsEmpty());

    ctx.Cache().Flush();

    for (BaseObject* leaf : objLeaves) {
        GC_EXPECT_TRUE(page->is_object_strongly_live(from_object(leaf)));
    }
    for (BaseObject* leaf : arrLeaves) {
        GC_EXPECT_TRUE(page->is_object_strongly_live(from_object(leaf)));
    }
    for (BaseObject* leaf : pairLeaves) {
        GC_EXPECT_TRUE(page->is_object_strongly_live(from_object(leaf)));
    }
    GC_EXPECT_TRUE(page->is_object_strongly_live(from_object(nonLeafChild)));

    const uint32_t expectedObjs = 1 + 1 + 4 + 1 + 6 + 1 + 4; // 18 distinct objects
    const size_t expectedBytes =
        AlignUp(container->GetSize(), page->object_alignment()) +
        AlignUp(nonLeafChild->GetSize(), page->object_alignment()) +
        AlignUp(refArr->GetSize(), page->object_alignment()) +
        AlignUp(pairArr->GetSize(), page->object_alignment()) +
        14 * AlignUp(size_t{32}, page->object_alignment());
    GC_EXPECT_EQ(page->live_objects(), expectedObjs);
    GC_EXPECT_EQ(page->live_bytes(), expectedBytes);
}

GC_OTHER_VM_TEST(ZgcLatencyOpt, OldObjectLeafMarkingAccountsWithoutStackPush)
{
    GcHeapFixture fx;
    ZAddress::OnHeapCreated(fx.heapStart);
    ZAddress::OnHeapExtended(fx.heapStart + GcHeapFixture::kUnits * ZGranuleSize);

    ZPage* page = fx.region1();
    page->reset(PageAge::old);

    alignas(TypeInfo) unsigned char leafTiStorage[sizeof(TypeInfo)]{};
    auto* leafTi = reinterpret_cast<TypeInfo*>(leafTiStorage);
    leafTi->SetType(TypeKind::TYPE_KIND_CLASS);
    leafTi->SetInstanceSize(24);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(
        reinterpret_cast<uintptr_t>(leafTiStorage), sizeof(leafTiStorage));

    alignas(TypeInfo) unsigned char containerTiStorage[sizeof(TypeInfo)]{};
    auto* containerTi = reinterpret_cast<TypeInfo*>(containerTiStorage);
    containerTi->SetType(TypeKind::TYPE_KIND_CLASS);
    containerTi->SetFlagHasRefField();
    containerTi->SetInstanceSize(6 * sizeof(uintptr_t));
    GCTib containerTib{};
    containerTib.tag = SIGN_BIT | ((uint64_t{1} << 6) - 1);
    containerTi->SetGCTib(containerTib);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(
        reinterpret_cast<uintptr_t>(containerTiStorage), sizeof(containerTiStorage));

    alignas(TypeInfo) unsigned char nonLeafTiStorage[sizeof(TypeInfo)]{};
    auto* nonLeafTi = reinterpret_cast<TypeInfo*>(nonLeafTiStorage);
    nonLeafTi->SetType(TypeKind::TYPE_KIND_CLASS);
    nonLeafTi->SetFlagHasRefField();
    nonLeafTi->SetInstanceSize(sizeof(uintptr_t));
    GCTib nonLeafTib{};
    nonLeafTib.tag = SIGN_BIT | 1;
    nonLeafTi->SetGCTib(nonLeafTib);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(
        reinterpret_cast<uintptr_t>(nonLeafTiStorage), sizeof(nonLeafTiStorage));

    auto place = [&](MAddress& cursor, TypeInfo* ti, size_t totalBytes) -> BaseObject* {
        MAddress addr = AlignUp(cursor, size_t{8});
        *reinterpret_cast<uintptr_t*>(addr) = reinterpret_cast<uintptr_t>(ti);
        cursor = addr + AlignUp(totalBytes, size_t{8});
        return reinterpret_cast<BaseObject*>(addr);
    };

    MAddress cur = page->GetRegionStart() + 64;
    auto* strongContainer = place(cur, containerTi, TYPEINFO_PTR_SIZE + 6 * sizeof(uintptr_t));
    auto* nonLeafChild = place(cur, nonLeafTi, TYPEINFO_PTR_SIZE + sizeof(uintptr_t));
    HeapSlotAt<>(reinterpret_cast<MAddress>(nonLeafChild) + TYPEINFO_PTR_SIZE).StoreColoured(zpointer::null);

    std::vector<BaseObject*> leaves;
    for (int i = 0; i < 4; ++i) {
        leaves.push_back(place(cur, leafTi, 32));
    }
    auto* fields = reinterpret_cast<HeapSlot<>*>(reinterpret_cast<MAddress>(strongContainer) + TYPEINFO_PTR_SIZE);
    for (int i = 0; i < 4; ++i) {
        fields[i].StoreColoured(ZAddress::store_good(from_object(leaves[i])));
    }
    fields[4].StoreColoured(ZAddress::store_good(from_object(leaves[0]))); // duplicate
    fields[5].StoreColoured(ZAddress::store_good(from_object(nonLeafChild)));

    // Separate finalizable-only container + leaf to verify finalizable path is NOT strong-short-circuited.
    auto* finContainer = place(cur, nonLeafTi, TYPEINFO_PTR_SIZE + sizeof(uintptr_t));
    auto* finLeaf = place(cur, leafTi, 32);
    HeapSlotAt<>(reinterpret_cast<MAddress>(finContainer) + TYPEINFO_PTR_SIZE)
        .StoreColoured(ZAddress::store_good(from_object(finLeaf)));

    page->SetRegionAllocPtr(cur);

    auto& old = *ZGeneration::old();
    ZGlobalsPointers::flip_old_mark_start();
    old.set_phase(ZGeneration::Phase::Mark);
    ZPageTest::MakeRelocatable(*page);
    old.Mark().ResizeWorkers(1);
    old.Mark().Stripes().SetNStripes(1);

    WorkerFixture worker;
    MarkThreadLocalStacks stacks(1);
    MarkContext ctx(1, 0, old.Mark().Stripes(), stacks);

    // 1) Strong old container: 4 leaves accounted directly, ONLY 1 nonLeafChild pushed.
    old.Mark().MarkAndFollow(ctx, MarkStackEntry(untype(ZAddress::offset(from_object(strongContainer))),
                                                 true, true, true, false));
    GC_EXPECT_EQ(stacks.Population(), size_t{1});

    old.Mark().Drain(ctx, 0);
    GC_EXPECT_TRUE(stacks.IsEmpty());

    // 2) Finalizable old container: finLeaf is marked live (finalizable) but NOT strongly live.
    old.Mark().MarkAndFollow(ctx, MarkStackEntry(untype(ZAddress::offset(from_object(finContainer))),
                                                 true, true, true, true));
    old.Mark().Drain(ctx, 0);
    ctx.Cache().Flush();

    for (BaseObject* leaf : leaves) {
        GC_EXPECT_TRUE(page->is_object_strongly_live(from_object(leaf)));
    }
    GC_EXPECT_TRUE(page->is_object_strongly_live(from_object(nonLeafChild)));
    GC_EXPECT_TRUE(page->is_object_live(from_object(finLeaf)));
    GC_EXPECT_FALSE(page->is_object_strongly_live(from_object(finLeaf)));

    const uint32_t expectedObjs = 1 + 1 + 4 + 1 + 1; // 8 distinct objects
    const size_t expectedBytes =
        AlignUp(strongContainer->GetSize(), page->object_alignment()) +
        AlignUp(nonLeafChild->GetSize(), page->object_alignment()) +
        AlignUp(finContainer->GetSize(), page->object_alignment()) +
        5 * AlignUp(size_t{32}, page->object_alignment());
    GC_EXPECT_EQ(page->live_objects(), expectedObjs);
    GC_EXPECT_EQ(page->live_bytes(), expectedBytes);
}
#endif

#if defined(__linux__)
GC_OTHER_VM_TEST(ZgcLatencyOpt, RemsetDirectLeafAccountingAndReRemember)
{
    GcHeapFixture fx;
    ZAddress::OnHeapCreated(fx.heapStart);
    ZAddress::OnHeapExtended(fx.heapStart + GcHeapFixture::kUnits * ZGranuleSize);

    ZPage* oldPage = fx.region0();
    ZPage* youngPage = fx.region1();
    oldPage->reset(PageAge::old);
    if (!oldPage->is_remset_cleared_current()) {
        oldPage->clear_remset_previous();
    }
    youngPage->reset(PageAge::eden);

    alignas(TypeInfo) unsigned char leafTiStorage[sizeof(TypeInfo)]{};
    auto* leafTi = reinterpret_cast<TypeInfo*>(leafTiStorage);
    leafTi->SetType(TypeKind::TYPE_KIND_CLASS);
    leafTi->SetInstanceSize(24);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(
        reinterpret_cast<uintptr_t>(leafTiStorage), sizeof(leafTiStorage));

    alignas(TypeInfo) unsigned char nonLeafTiStorage[sizeof(TypeInfo)]{};
    auto* nonLeafTi = reinterpret_cast<TypeInfo*>(nonLeafTiStorage);
    nonLeafTi->SetType(TypeKind::TYPE_KIND_CLASS);
    nonLeafTi->SetFlagHasRefField();
    nonLeafTi->SetInstanceSize(sizeof(uintptr_t));
    GCTib nonLeafTib{};
    nonLeafTib.tag = SIGN_BIT | 1;
    nonLeafTi->SetGCTib(nonLeafTib);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(
        reinterpret_cast<uintptr_t>(nonLeafTiStorage), sizeof(nonLeafTiStorage));

    auto place = [&](MAddress& cursor, TypeInfo* ti, size_t totalBytes) -> BaseObject* {
        MAddress addr = AlignUp(cursor, size_t{8});
        *reinterpret_cast<uintptr_t*>(addr) = reinterpret_cast<uintptr_t>(ti);
        cursor = addr + AlignUp(totalBytes, size_t{8});
        return reinterpret_cast<BaseObject*>(addr);
    };

    MAddress oldCur = oldPage->GetRegionStart() + 64;
    auto* oldHolder = place(oldCur, leafTi, TYPEINFO_PTR_SIZE + 6 * sizeof(uintptr_t));
    auto* oldPeer = place(oldCur, leafTi, 32);
    oldPage->SetRegionAllocPtr(oldCur);

    MAddress youngCur = youngPage->GetRegionStart() + 64;
    std::vector<BaseObject*> youngLeaves;
    for (int i = 0; i < 3; ++i) {
        youngLeaves.push_back(place(youngCur, leafTi, 32));
    }
    auto* youngNonLeaf = place(youngCur, nonLeafTi, TYPEINFO_PTR_SIZE + sizeof(uintptr_t));
    HeapSlotAt<>(reinterpret_cast<MAddress>(youngNonLeaf) + TYPEINFO_PTR_SIZE).StoreColoured(zpointer::null);
    youngPage->SetRegionAllocPtr(youngCur);

    auto* slots = reinterpret_cast<HeapSlot<>*>(reinterpret_cast<MAddress>(oldHolder) + TYPEINFO_PTR_SIZE);
    for (int i = 0; i < 3; ++i) {
        slots[i].StoreColoured(ZAddress::store_good(from_object(youngLeaves[i])));
    }
    slots[3].StoreColoured(ZAddress::store_good(from_object(youngNonLeaf)));
    slots[4].StoreColoured(ZAddress::store_good(from_object(oldPeer)));
    slots[5].StoreColoured(zpointer::null);

    auto& young = *ZGeneration::young();
    ZGlobalsPointers::flip_young_mark_start();
    young.set_phase(ZGeneration::Phase::Mark);
    ZPageTest::MakeRelocatable(*youngPage);
    young.Mark().ResizeWorkers(1);
    young.Mark().Stripes().SetNStripes(1);

    WorkerFixture worker;
    MarkThreadLocalStacks stacks(1);
    MarkContext ctx(1, 0, young.Mark().Stripes(), stacks);

    for (int i = 0; i < 3; ++i) {
        GC_EXPECT_TRUE(ZBarrier::RemsetBarrierOnOopField(slots[i], &stacks, &ctx.Cache()));
        GC_EXPECT_TRUE(ZBarrier::IsMarkYoungGoodFastPath(slots[i].GetFieldValue()));
    }
    // All 3 young leaf referents must be marked and accounted directly without pushing to stack.
    GC_EXPECT_EQ(stacks.Population(), size_t{0});

    GC_EXPECT_TRUE(ZBarrier::RemsetBarrierOnOopField(slots[3], &stacks, &ctx.Cache()));
    GC_EXPECT_EQ(stacks.Population(), size_t{1});

    GC_EXPECT_FALSE(ZBarrier::RemsetBarrierOnOopField(slots[4], &stacks, &ctx.Cache()));
    GC_EXPECT_FALSE(ZBarrier::RemsetBarrierOnOopField(slots[5], &stacks, &ctx.Cache()));
    GC_EXPECT_TRUE(ZBarrier::IsMarkYoungGoodFastPath(slots[4].GetFieldValue()));
    GC_EXPECT_TRUE(ZBarrier::IsMarkYoungGoodFastPath(slots[5].GetFieldValue()));

    young.Mark().Drain(ctx, 0);
    ctx.Cache().Flush();

    for (BaseObject* leaf : youngLeaves) {
        GC_EXPECT_TRUE(youngPage->is_object_strongly_live(from_object(leaf)));
    }
    GC_EXPECT_TRUE(youngPage->is_object_strongly_live(from_object(youngNonLeaf)));
    const size_t expectedBytes =
        3 * AlignUp(size_t{32}, youngPage->object_alignment()) +
        AlignUp(youngNonLeaf->GetSize(), youngPage->object_alignment());
    GC_EXPECT_EQ(youngPage->live_objects(), uint32_t{4});
    GC_EXPECT_EQ(youngPage->live_bytes(), expectedBytes);
}

GC_OTHER_VM_TEST(ZgcLatencyOpt, StoreBarrierFlushRemembersOutsideMarkAndMarksInMark)
{
    GcHeapFixture fx;
    ZAddress::OnHeapCreated(fx.heapStart);
    ZAddress::OnHeapExtended(fx.heapStart + GcHeapFixture::kUnits * ZGranuleSize);

    ZPage* oldPage = fx.region0();
    ZPage* youngPage = fx.region1();
    oldPage->reset(PageAge::old);
    youngPage->reset(PageAge::eden);

    alignas(TypeInfo) unsigned char leafTiStorage[sizeof(TypeInfo)]{};
    auto* leafTi = reinterpret_cast<TypeInfo*>(leafTiStorage);
    leafTi->SetType(TypeKind::TYPE_KIND_CLASS);
    leafTi->SetInstanceSize(24);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(
        reinterpret_cast<uintptr_t>(leafTiStorage), sizeof(leafTiStorage));

    auto place = [&](MAddress& cursor, TypeInfo* ti, size_t totalBytes) -> BaseObject* {
        MAddress addr = AlignUp(cursor, size_t{8});
        *reinterpret_cast<uintptr_t*>(addr) = reinterpret_cast<uintptr_t>(ti);
        cursor = addr + AlignUp(totalBytes, size_t{8});
        return reinterpret_cast<BaseObject*>(addr);
    };

    MAddress oldCur = oldPage->GetRegionStart() + 64;
    auto* oldObj = place(oldCur, leafTi, TYPEINFO_PTR_SIZE + 2 * sizeof(uintptr_t));
    oldPage->SetRegionAllocPtr(oldCur);

    MAddress youngCur = youngPage->GetRegionStart() + 64;
    auto* y0 = place(youngCur, leafTi, 32);
    auto* y1 = place(youngCur, leafTi, 32);
    youngPage->SetRegionAllocPtr(youngCur);

    auto* slot0 = HeapSlotAt<>(reinterpret_cast<MAddress>(oldObj) + TYPEINFO_PTR_SIZE).AsZPointer();
    auto* slot1 = HeapSlotAt<>(reinterpret_cast<MAddress>(oldObj) + TYPEINFO_PTR_SIZE + sizeof(uintptr_t)).AsZPointer();

    auto& young = *ZGeneration::young();
    auto& old = *ZGeneration::old();
    ZPageTest::MakeRelocatable(*youngPage);

    // Phase A: outside Mark phase -> remembers old slot, does NOT mark y0.
    young.set_phase(ZGeneration::Phase::Relocate);
    old.set_phase(ZGeneration::Phase::Relocate);
    StoreBarrierBuffer buf;
    buf.Initialize(::g_cjStoreGoodMask);
    buf.add(slot0, ZAddress::store_good(from_object(y0)));
    buf.Flush();
    GC_EXPECT_TRUE(buf.IsEmpty());
    GC_EXPECT_TRUE(oldPage->is_remembered(slot0));
    GC_EXPECT_FALSE(youngPage->is_object_marked_strong(from_object(y0)));

    // Phase B: during young Mark phase -> remembers slot1 AND enqueues y1 for marking.
    ZGlobalsPointers::flip_young_mark_start();
    young.set_phase(ZGeneration::Phase::Mark);
    young.Mark().ResizeWorkers(1);
    young.Mark().Stripes().SetNStripes(1);

    buf.add(slot1, ZAddress::store_good(from_object(y1)));
    buf.Flush();
    GC_EXPECT_TRUE(buf.IsEmpty());
    GC_EXPECT_TRUE(oldPage->is_remembered(slot1));
    GC_EXPECT_TRUE(young.Mark().FlushStacks());

    WorkerFixture worker;
    MarkThreadLocalStacks drainStacks;
    MarkContext ctx(1, 0, young.Mark().Stripes(), drainStacks);
    young.Mark().FollowWork(ctx, true);
    ctx.Cache().Flush();
    GC_EXPECT_TRUE(youngPage->is_object_strongly_live(from_object(y1)));
}

GC_OTHER_VM_TEST(ZgcLatencyOpt, PageCachedAlignmentShiftAndInlineTypeInfoParity)
{
    GcHeapFixture fx;
    ZAddress::OnHeapCreated(fx.heapStart);
    ZAddress::OnHeapExtended(fx.heapStart + GcHeapFixture::kUnits * ZGranuleSize);

    ZPage* smallPage = fx.region1();
    GC_EXPECT_EQ(smallPage->object_alignment_shift(), ZObjectAlignmentSmallShift);

    ZVirtualMemory largeVmem(to_zoffset(0), ZGranuleSize);
    ZPage largePage(ZPageType::large, PageAge::eden, largeVmem);
    GC_EXPECT_EQ(largePage.object_alignment_shift(), ZObjectAlignmentLargeShift);

    alignas(TypeInfo) unsigned char tiStorage[sizeof(TypeInfo)]{};
    auto* ti = reinterpret_cast<TypeInfo*>(tiStorage);
    ti->SetType(TypeKind::TYPE_KIND_CLASS);
    ti->SetInstanceSize(16);

    alignas(8) unsigned char objStorage[32]{};
    auto* obj = reinterpret_cast<BaseObject*>(objStorage);
    obj->SetClassInfo(ti);
    GC_EXPECT_TRUE(obj->GetTypeInfoInline() == ti);
    GC_EXPECT_TRUE(obj->GetTypeInfoInline() == obj->GetTypeInfo());

    // Setting upper-16-bit ObjectState flags must not corrupt the 48-bit TypeInfo pointer.
    obj->SetInvisibleObject(true);
    GC_EXPECT_TRUE(obj->IsInvisibleObject());
    GC_EXPECT_TRUE(obj->GetTypeInfoInline() == ti);
    GC_EXPECT_TRUE(obj->GetTypeInfoInline() == obj->GetTypeInfo());
}
#endif
