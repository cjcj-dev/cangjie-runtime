#include "Common/WeakHandle.inline.h"
#include "Cangjie.h"
#include "ObjectModel/MObject.h"
#include "TypeInfoManager.h"
#include "Sync/Sync.h"
#include "gc_heap_fixture.hpp"
#include "gc_unittest.hpp"
#if defined(MRT_TESTABLE_INTERNALS)
#include "Common/SuspendibleThreadSet.h"
#include <atomic>
#include <chrono>
#include <thread>
#endif

using namespace MapleRuntime;
using namespace MapleRuntime::GcUnit;

GC_TEST(SyncNativeWait, WeakHandleOnSyncStorageResolves)
{
    GcHeapFixture fx;
    WeakHandle handle(&SyncWeakOopStorage(), fx.obj0);
    GC_EXPECT_FALSE(handle.is_null());
    GC_EXPECT_TRUE(handle.resolve() == fx.obj0);
    handle.release(&SyncWeakOopStorage());
    GC_EXPECT_TRUE(handle.is_null());
    std::fprintf(stderr, "SYNC_NATIVE_WEAK_RESOLVE_ASSERT_EXECUTED\n");
}

GC_TEST(SyncNativeWait, FutureInitHasNoHeapWaitQueue)
{
    alignas(16) unsigned char buf[CJFuture::SYNC_OBJECT_SIZE] = {};
    CJFuture* future = reinterpret_cast<CJFuture*>(buf);
    MCC_FutureInit(future);
    GC_EXPECT_TRUE(future->waitNative == nullptr);
    GC_EXPECT_TRUE(future->isWaitQueueInit.load() == 0);
    GC_EXPECT_TRUE(future->completeFlag.load() == false);
    std::fprintf(stderr, "SYNC_FUTURE_INIT_NATIVE_ASSERT_EXECUTED\n");
}

GC_TEST(SyncNativeWait, RetireSkipsBusyWaitSet)
{
    GcHeapFixture fx;
    CJWaitQueue* queue = reinterpret_cast<CJWaitQueue*>(fx.obj0);
    GC_EXPECT_TRUE(MCC_WaitQueueInit(queue) == 0);
    NativeWaitSet* n = queue->waitNative;
    GC_EXPECT_TRUE(n != nullptr);
    n->busy.store(1);
    size_t before = SyncWeakOopStorage().AllocationCount();
    SyncRetireDead();
    GC_EXPECT_TRUE(queue->waitNative == n);
    GC_EXPECT_TRUE(n->object.resolve() == fx.obj0);
    GC_EXPECT_TRUE(SyncWeakOopStorage().AllocationCount() == before);
    n->busy.store(0);
    std::fprintf(stderr, "SYNC_RETIRE_BUSY_ASSERT_EXECUTED\n");
}

GC_TEST(SyncNativeWait, RetireReleasesIdleClearedHandle)
{
    GcHeapFixture fx;
    CJWaitQueue* queue = reinterpret_cast<CJWaitQueue*>(fx.obj0);
    GC_EXPECT_TRUE(MCC_WaitQueueInit(queue) == 0);
    NativeWaitSet* n = queue->waitNative;
    n->busy.store(0);
    n->object.release(&SyncWeakOopStorage());
    size_t before = SyncWeakOopStorage().AllocationCount();
    SyncRetireDead();
    GC_EXPECT_TRUE(SyncWeakOopStorage().AllocationCount() <= before);
    std::fprintf(stderr, "SYNC_RETIRE_RELEASE_ASSERT_EXECUTED\n");
}

GC_TEST(SyncNativeWait, WeakHandleResolveFollowsRelocatedObject)
{
    GcHeapFixture fx;
    CJWaitQueue* queue = reinterpret_cast<CJWaitQueue*>(fx.obj0);
    GC_EXPECT_TRUE(MCC_WaitQueueInit(queue) == 0);
    NativeWaitSet* n = queue->waitNative;
    BaseObject* from = fx.obj0;
    BaseObject* to = fx.obj1;
    n->object.replace(to);
    BaseObject* resolved = n->object.resolve();
    GC_EXPECT_TRUE(resolved == to);
    GC_EXPECT_TRUE(resolved != from);
    std::fprintf(stderr, "SYNC_WEAK_RELOCATE_RESOLVE_ASSERT_EXECUTED\n");
}



namespace {
void* CreateUnreachableWaitQueue(void* argument)
{
    auto& initialized = *static_cast<bool*>(argument);
    alignas(TypeInfo) static unsigned char metadata[sizeof(TypeInfo)]{};
    auto* type = reinterpret_cast<TypeInfo*>(metadata);
    type->SetType(TypeKind::TYPE_KIND_CLASS);
    type->SetInstanceSize(sizeof(CJWaitQueue) - TYPEINFO_PTR_SIZE);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(
        reinterpret_cast<uintptr_t>(metadata), sizeof(metadata));
    auto* queue = MObject::NewObject(type, sizeof(CJWaitQueue), AllocType::MOVEABLE_OBJECT);
    initialized = queue != nullptr && MCC_WaitQueueInit(queue) == 0;
    return nullptr;
}
}

GC_RUNTIME_OTHER_VM_TEST(SyncNativeWait, CollectionRetiresUnreachableOwnerOnce)
{
    RuntimeParam params{};
    params.heapParam.heapSize = 64 * 1024;
    params.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&params), E_OK);
    const size_t before = SyncWeakOopStorage().AllocationCount();
    bool initialized = false;
    CJThreadHandle task = RunCJTask(CreateUnreachableWaitQueue, &initialized);
    GC_EXPECT_TRUE(task != nullptr);
    void* result = nullptr;
    GC_EXPECT_EQ(GetTaskRet(task, &result), E_OK);
    ReleaseHandle(task);
    const size_t registered = SyncWeakOopStorage().AllocationCount();
    Heap::GetHeap().RequestGC(GC_REASON_USER);
    const size_t after = SyncWeakOopStorage().AllocationCount();
    std::fprintf(stderr, "SYNC_OWNER_RETIRE_ASSERT initialized=%d before=%zu registered=%zu after=%zu\n",
                 initialized, before, registered, after);
    const bool inputPresent = initialized && registered == before + 1;
    const bool retired = after == before;
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
    GC_EXPECT_TRUE(inputPresent);
    GC_EXPECT_TRUE(retired);
}

#if defined(MRT_TESTABLE_INTERNALS)
namespace {
std::atomic<bool> g_retirePeekObserved{ false };
std::atomic<bool> g_pauseCompletedDuringPeek{ false };
std::atomic<bool> g_pauseRequestedDuringPeek{ false };
std::atomic<bool> g_pauseRequestPublished{ false };
std::atomic<bool> g_pauseCompleted{ false };
std::thread g_pauseThread;

void OnPauseRequestPublished() { g_pauseRequestPublished.store(true); }

// Runs on the retiring thread right before the first weak-handle peek. A
// pause (the young mark start rendezvous) is requested from another thread;
// it must not complete while the barrier window is open, otherwise the
// keep_alive_young phase check and the mark-good colour can straddle it.
void ObserveRetirePeek()
{
    if (g_retirePeekObserved.exchange(true)) {
        return;
    }
    g_pauseThread = std::thread([] {
        SuspendibleThreadSet::synchronize();
        g_pauseCompleted.store(true);
    });
    using Clock = std::chrono::steady_clock;
    const auto published = Clock::now() + std::chrono::seconds(5);
    while (!g_pauseCompleted.load() && !g_pauseRequestPublished.load() && Clock::now() < published) {
        std::this_thread::yield();
    }
    const auto settle = Clock::now() + std::chrono::milliseconds(200);
    while (!g_pauseCompleted.load() && Clock::now() < settle) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    g_pauseRequestedDuringPeek.store(g_pauseRequestPublished.load());
    g_pauseCompletedDuringPeek.store(g_pauseCompleted.load());
}
} // namespace

// Crash B/B2: OopStorage::report_num_dead runs on ZDriverMajor after the
// weak-roots workers leave the STS (zWeakRootsProcessor.cpp:60-65). The Sync
// num-dead callback must not run its phantom barriers there unsynchronised.
GC_TEST(SyncNativeWait, RetireFromDriverPeeksInsideSuspendibleThreadSet)
{
    GcHeapFixture fx;
    CJWaitQueue* queue = reinterpret_cast<CJWaitQueue*>(fx.obj0);
    GC_EXPECT_TRUE(MCC_WaitQueueInit(queue) == 0);
    NativeWaitSet* n = queue->waitNative;
    GC_EXPECT_TRUE(n != nullptr);
    n->busy.store(0);
    g_retirePeekObserved.store(false);
    g_pauseCompletedDuringPeek.store(false);
    g_pauseRequestedDuringPeek.store(false);
    g_pauseRequestPublished.store(false);
    g_pauseCompleted.store(false);
    SuspendibleThreadSet::SetRequestPublishedCallback(OnPauseRequestPublished);
    SyncSetRetirePeekObserverForTest(ObserveRetirePeek);
    // A plain native thread stands in for ZDriverMajor: no mutator, no STS.
    std::thread driver([] { SyncWeakOopStorage().report_num_dead(1); });
    driver.join();
    SyncSetRetirePeekObserverForTest(nullptr);
    if (g_pauseThread.joinable()) {
        g_pauseThread.join();
        SuspendibleThreadSet::desynchronize();
    }
    SuspendibleThreadSet::SetRequestPublishedCallback(nullptr);
    std::fprintf(stderr, "SYNC_RETIRE_PEEK_WINDOW requested=%d completed=%d\n",
                 g_pauseRequestedDuringPeek.load() ? 1 : 0, g_pauseCompletedDuringPeek.load() ? 1 : 0);
    GC_EXPECT_TRUE(g_retirePeekObserved.load());
    // The window only proves something once the pause was really requested in it.
    GC_EXPECT_TRUE(g_pauseRequestedDuringPeek.load());
    GC_EXPECT_FALSE(g_pauseCompletedDuringPeek.load());
    GC_EXPECT_TRUE(queue->waitNative == n);
    GC_EXPECT_TRUE(n->object.resolve() == fx.obj0);
    std::fprintf(stderr, "SYNC_RETIRE_PEEK_INSIDE_STS_ASSERT_EXECUTED\n");
}
#endif

GC_TEST(SyncNativeWait, IdleFutureQueuesReleaseOwnerAndReuseWeakSlot)
{
    GcHeapFixture heap;
    auto* first = reinterpret_cast<CJFuture*>(heap.heapStart + 4096);
    auto* second = reinterpret_cast<CJFuture*>(heap.heapStart + 8192);
    MCC_FutureInit(first);
    MCC_FutureInit(second);
    MRT_FutureWait(first, 0);
    const size_t allocated = SyncWeakOopStorage().AllocationCount();
    GC_EXPECT_TRUE(first->waitNative == nullptr);
    GC_EXPECT_EQ(first->isWaitQueueInit.load(), 0);
    MRT_FutureWait(second, 0);
    GC_EXPECT_TRUE(second->waitNative == nullptr);
    GC_EXPECT_EQ(SyncWeakOopStorage().AllocationCount(), allocated);
    MCC_FutureNotifyAll(second);
    GC_EXPECT_TRUE(MCC_FutureIsComplete(second));
}
