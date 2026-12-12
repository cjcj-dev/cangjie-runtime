#define MRT_USE_CJTHREAD_RENAME 1
#include <atomic>
#include <chrono>
#include <cstdio>
#include <future>
#include <dlfcn.h>
#include <thread>

#include "Cangjie.h"
#include "TypeInfoManager.h"
#include "gc_unittest.hpp"
#include "gc_product_access_test.hpp"
#include "Heap/z/zHeap.hpp"
#include "Heap/z/zAddress.hpp"
#include "Mutator/Mutator.h"
#include "Mutator/MutatorManager.h"

using namespace MapleRuntime;
using namespace MapleRuntime::GcUnit;

namespace MapleRuntime {
extern "C" ObjRef MCC_NewObject(const TypeInfo* type, MSize size);
extern "C" ObjectPtr CJ_MCC_ReadRefField(ObjectPtr object, RefField<false>* field);
}

namespace {
void CheckBindingAfterCollection(bool managerBinding, bool managedEntry = false, bool collect = true,
                                 bool resumedEntry = false)
{
    RuntimeParam param{};
    param.heapParam.heapSize = 512 * 1024;
    param.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    using Resume = void (*)(Mutator*, ThreadLocalData*);
    auto resume = reinterpret_cast<Resume>(dlsym(RTLD_DEFAULT,
        "_ZN12MapleRuntime7Mutator13PreparedToRunEPNS_15ThreadLocalDataE"));
    GC_EXPECT_TRUE(!resumedEntry || resume != nullptr);
    std::atomic<bool> ready{false};
    std::atomic<bool> collected{false};
    uintptr_t before = 0;
    uintptr_t after = 0;
    uintptr_t expected = 0;
    bool pending = true;
    bool active = false;
    bool readNull = false;
    std::thread thread([&] {
        auto& manager = MutatorManager::Instance();
        // Creation, GC attachment and SMR publication precede carrier binding.
        // A bare NewMutator is not yet a runnable logical thread.
        Mutator* owner = manager.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
        before = owner->GetGCData().storeGoodMask;
        manager.UnbindMutator(*owner);
        ready.store(true, std::memory_order_release);
        while (!collected.load(std::memory_order_acquire)) { std::this_thread::yield(); }
        auto* tls = ThreadLocal::GetThreadLocalData();
        if (managerBinding) {
            manager.BindMutator(*owner);
        } else {
            tls->SetMutator(owner);
        }
        pending = HasPendingSafepoint(tls);
        if (resumedEntry) {
            resume(owner, tls);
        } else if (managedEntry) {
            MRT_PreRunManagedCode(owner, 0, tls);
        } else {
            MRT_LeaveSaferegion();
        }
        after = tls->gcData->storeGoodMask;
        expected = ::g_cjStoreGoodMask;
        active = !owner->InSaferegion();
        owner->SetManagedContext(false);
        alignas(TypeInfo) static unsigned char storage[sizeof(TypeInfo)]{};
        auto* type = reinterpret_cast<TypeInfo*>(storage);
        type->SetType(TypeKind::TYPE_KIND_CLASS);
        type->SetInstanceSize(32 - TYPEINFO_PTR_SIZE);
        TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(reinterpret_cast<uintptr_t>(storage), sizeof(storage));
        auto* object = reinterpret_cast<BaseObject*>(MCC_NewObject(type, 32));
        auto* field = reinterpret_cast<RefField<false>*>(reinterpret_cast<uintptr_t>(object) + TYPEINFO_PTR_SIZE);
        readNull = CJ_MCC_ReadRefField(object, field) == nullptr;
        MRT_EnterSaferegion(false);
        manager.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    });
    while (!ready.load(std::memory_order_acquire)) { std::this_thread::yield(); }
    if (collect) {
        Heap::GetHeap().RequestGC(GC_REASON_YOUNG);
    }
    collected.store(true, std::memory_order_release);
    thread.join();
    std::fprintf(stderr,
                 "BINDING_MASK_TARGET executed=1 manager=%d managed=%d resumed=%d before=%#zx after=%#zx global=%#zx pending=%d active=%d\n",
                 managerBinding, managedEntry, resumedEntry, before, after, expected, pending, active);
    const bool target = after == expected;
    const bool setup = (collect ? before != expected : before == expected) && !pending && active;
    GC_EXPECT_TRUE(target);
    GC_EXPECT_TRUE(setup);
    GC_EXPECT_TRUE(readNull);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}
}

GC_RUNTIME_OTHER_VM_TEST(BindingPoll, RebindWhileRegistryIsLocked)
{
    RuntimeParam param{};
    param.heapParam.heapSize = 512 * 1024;
    param.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    bool rebound = false;
    bool registeredAgain = false;
    std::thread carrier([&] {
        auto& manager = MutatorManager::Instance();
        Mutator* owner = manager.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
        auto* tls = ThreadLocal::GetThreadLocalData();
        manager.UnbindMutator(*owner);
        std::promise<void> acquired;
        std::promise<void> completed;
        auto completion = completed.get_future();
        std::thread enumerator([&] {
            manager.ForEachMarkFlushTls([&](ThreadLocalData* entry) {
                if (entry == tls) {
                    acquired.set_value();
                    rebound = completion.wait_for(std::chrono::seconds(2)) == std::future_status::ready;
                }
            });
        });
        acquired.get_future().wait();
        manager.BindMutator(*owner);
        completed.set_value();
        enumerator.join();
        manager.UnregisterMarkFlushThread(tls);
        manager.BindMutator(*owner);
        manager.ForEachMarkFlushTls([&](ThreadLocalData* entry) { registeredAgain |= entry == tls; });
        manager.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    });
    carrier.join();
    GC_EXPECT_TRUE(rebound);
    GC_EXPECT_TRUE(registeredAgain);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_RUNTIME_OTHER_VM_TEST(BindingPoll, ManagerBindingAfterCollection)
{
    CheckBindingAfterCollection(true);
}

GC_RUNTIME_OTHER_VM_TEST(BindingPoll, CarrierBindingAfterCollection)
{
    CheckBindingAfterCollection(false);
}

GC_RUNTIME_OTHER_VM_TEST(BindingPoll, ManagedEntryAfterCollection)
{
    CheckBindingAfterCollection(true, true);
}

GC_RUNTIME_OTHER_VM_TEST(BindingPoll, FreshOwnerWithoutCollection)
{
    CheckBindingAfterCollection(true, false, false);
}

GC_RUNTIME_OTHER_VM_TEST(BindingPoll, ResumedEntryAfterCollection)
{
    CheckBindingAfterCollection(false, false, true, true);
}

#if defined(__linux__) && defined(__x86_64__)
#include <limits.h>
#include <unistd.h>
#include "Interpreter/RuntimeAPI.h"
#include "StackManager.h"
#include "Mutator/ThreadSMR.h"
#include "Heap/z/zGlobals.hpp"
#include "Heap/z/zStoreBarrierBuffer.hpp"
#include "b09_runtime_fixture.hpp"
#include "schedule.h"
namespace MapleRuntime::GcUnit {
// Use the return-poll stack maps from test_return_safepoint_regmap.cpp.
void WithManagedFrameChain(void (*check)(Mutator&));
}

GC_OTHER_VM_TEST(BindingPoll, DrainingSavedStackPreservesCarrierPoll)
{
    WithManagedFrameChain([](Mutator& owner) {
        auto* tls = ThreadLocal::GetThreadLocalData();
        auto& watermark = owner.GetStackWatermark();
        StackWatermarkSet::on_safepoint(owner);
        UpdatePollValues(tls);
        GC_EXPECT_TRUE(watermark.processing_started());
        GC_EXPECT_FALSE(watermark.IsDone());
        GC_EXPECT_FALSE(tls->IsPollArmed());
        const FrameInfo saved = owner.GetUnwindContext().frameInfo;
        ArmThreadPoll(tls);
        watermark.restore_saved_top(saved);
        GC_EXPECT_TRUE(watermark.IsDone());
        GC_EXPECT_TRUE(tls->IsPollArmed());
    });
}

namespace {
void* LoadFiniteInterpreter()
{
    char path[PATH_MAX];
    const ssize_t n = readlink("/proc/self/exe", path, sizeof(path) - 1);
    GC_EXPECT_TRUE(n > 0);
    path[n] = 0;
    const std::string library = std::string(path).substr(0, std::string(path).find_last_of('/') + 1) +
                                "libcj_interpreter_root_fixture.so";
    InterpreterParam param{};
    param.interpreterLibName = library.c_str();
    GC_EXPECT_EQ(InitCJInterpreter(&param), E_OK);
    void* handle = dlopen(library.c_str(), RTLD_NOW | RTLD_NOLOAD);
    GC_EXPECT_TRUE(handle != nullptr);
    return handle;
}
struct AttachObservation {
    std::thread::id creator = std::this_thread::get_id();
    Mutator* owner = nullptr;
    bool phaseAdmitted = false;
    bool flip = true;
    bool probePublication = false;
    bool contendAdmission = false;
    bool firstAdmissionDenied = false;
    size_t publicationCallbacks = 0;
    bool publicationPhaseAdmitted = false;
    uintptr_t before = 0;
    uintptr_t after = 0;
};
// A failed try is not evidence that the callback's caller owns the lock:
// normal background mutator registration can hold a read lock, and the
// underlying weak CAS can fail spuriously. Follow the manager's pending-writer
// protocol, with a bounded wait so an illegal lock across the callback still
// reaches the phase-admission assertion instead of deadlocking the test.
bool AcquirePhaseLock(bool& firstDenied, std::atomic<bool>* firstAttempt = nullptr)
{
    auto& manager = MutatorManager::Instance();
    manager.AnnounceMgmtWriterPending();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    bool acquired = manager.TryAcquireMutatorManagementWLock();
    firstDenied = !acquired;
    if (firstAttempt != nullptr) { firstAttempt->store(true, std::memory_order_release); }
    while (!acquired && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::yield();
        acquired = manager.TryAcquireMutatorManagementWLock();
    }
    manager.WithdrawMgmtWriterPending();
    return acquired;
}
#if defined(MRT_PRODUCT_TESTABLE_INTERNALS)
AttachObservation* publicationObservation = nullptr;
void ProbePublicationLock()
{
    auto* observation = publicationObservation;
    if (observation == nullptr || std::this_thread::get_id() != observation->creator ||
        !ThreadsSMRSupport::get_java_thread_list()->includes(observation->owner)) { return; }
    ++observation->publicationCallbacks;
    std::thread phase([&] {
        auto& manager = MutatorManager::Instance();
        observation->publicationPhaseAdmitted = manager.TryAcquireMutatorManagementWLock();
        if (observation->publicationPhaseAdmitted) { manager.MutatorManagementWUnlock(); }
    });
    phase.join();
}
#endif
void FlipDuringInterpreterStart(void* context, void* owner)
{
    auto& observation = *static_cast<AttachObservation*>(context);
    if (std::this_thread::get_id() != observation.creator) { return; }
    observation.owner = static_cast<Mutator*>(owner);
    observation.before = ThreadGCData::PublishedMasks().storeGood;
    std::atomic<bool> readerReady{false};
    std::atomic<bool> firstAttempt{false};
    std::thread reader;
    if (observation.contendAdmission) {
        reader = std::thread([&] {
            auto& manager = MutatorManager::Instance();
            manager.MutatorManagementRLock();
            readerReady.store(true, std::memory_order_release);
            // Release on the first *attempt*, not phase admission or a flip.
            // Waiting for either of those under this read lock would self-lock.
            while (!firstAttempt.load(std::memory_order_acquire)) { std::this_thread::yield(); }
            manager.MutatorManagementRUnlock();
        });
        while (!readerReady.load(std::memory_order_acquire)) { std::this_thread::yield(); }
    }
    std::thread phase([&] {
        auto& manager = MutatorManager::Instance();
        observation.phaseAdmitted = AcquirePhaseLock(observation.firstAdmissionDenied,
            observation.contendAdmission ? &firstAttempt : nullptr);
        if (observation.phaseAdmitted) {
            if (observation.flip) { ZGlobalsPointers::flip_old_relocate_start(); }
            manager.MutatorManagementWUnlock();
        }
    });
    phase.join();
    if (reader.joinable()) { reader.join(); }
    observation.after = ThreadGCData::PublishedMasks().storeGood;
#if defined(MRT_PRODUCT_TESTABLE_INTERNALS)
    if (observation.probePublication) {
        publicationObservation = &observation;
        ThreadsSMRSupport::SetReclaimScanBreakpoint(ProbePublicationLock);
    }
#endif
}
void* UnstartedTask(void*, unsigned int) { return nullptr; }
}
static void CheckLogicalAttach(bool flip, bool probePublication = false, bool contendAdmission = false)
{
    RuntimeParam parameters{};
    parameters.heapParam.heapSize = 512 * 1024;
    parameters.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&parameters), E_OK);
    void* library = LoadFiniteInterpreter();
    using SetHook = void (*)(void (*)(void*, void*), void*);
    auto setHook = reinterpret_cast<SetHook>(dlsym(library, "GCInterpreterSetStartHook"));
    GC_EXPECT_TRUE(setHook != nullptr);
    AttachObservation observed;
    observed.flip = flip;
    observed.probePublication = probePublication;
    observed.contendAdmission = contendAdmission;
    setHook(FlipDuringInterpreterStart, &observed);
    CJThreadAttr attr{};
    CJThreadAttrInit(&attr);
    CJThreadAttrStackSizeSet(&attr, 1024 * 1024);
    void* task = CJThreadNew(Runtime::Current().GetConcurrencyModel().GetThreadScheduler(), &attr,
                            UnstartedTask, nullptr, 0, CJTHREAD_CREATE_SOURCE_DEFAULT, 0);
    setHook(nullptr, nullptr);
#if defined(MRT_PRODUCT_TESTABLE_INTERNALS)
    ThreadsSMRSupport::SetReclaimScanBreakpoint(nullptr);
    publicationObservation = nullptr;
#endif
    std::fprintf(stderr, "LOGICAL_ATTACH_SETUP task=%p owner=%p\n", task, observed.owner);
    GC_EXPECT_TRUE(task != nullptr);
    GC_EXPECT_TRUE(observed.owner != nullptr);
    ThreadsListHandle members;
    const auto& data = observed.owner->GetGCData();
    const auto epoch = observed.owner->GetStackWatermark().GetEpoch();
    const bool published = members.includes(observed.owner);
    std::fprintf(stderr, "LOGICAL_ATTACH_TARGET executed=1 phase_admitted=%d before=%#zx after=%#zx "
                         "attached=%#zx epoch=%#zx current_epoch=%#zx buffer=%#zx published=%d\n",
                 observed.phaseAdmitted, observed.before, observed.after, data.storeGoodMask,
                 static_cast<size_t>(epoch), static_cast<size_t>(StackWatermark::epoch_id()),
                 data.storeBarrierBuffer->lastProcessedColor, published);
    GC_EXPECT_TRUE(observed.phaseAdmitted);
    if (contendAdmission) {
        std::fprintf(stderr, "ATTACH_ADMISSION_CONTENTION_TARGET first_denied=%d admitted=%d\n",
                     observed.firstAdmissionDenied, observed.phaseAdmitted);
        GC_EXPECT_TRUE(observed.firstAdmissionDenied);
    }
    GC_EXPECT_EQ(observed.before != observed.after, flip);
    GC_EXPECT_TRUE(published);
    GC_EXPECT_EQ(data.storeGoodMask, observed.after);
    GC_EXPECT_EQ(epoch, StackWatermark::epoch_id());
    GC_EXPECT_EQ(data.storeBarrierBuffer->lastProcessedColor, observed.after);
    if (probePublication) {
        bool outside = false;
        std::thread phase([&] {
            auto& manager = MutatorManager::Instance();
            bool firstDenied = false;
            outside = AcquirePhaseLock(firstDenied);
            if (outside) { manager.MutatorManagementWUnlock(); }
        });
        phase.join();
        std::fprintf(stderr, "ATTACH_PUBLICATION_LOCK_TARGET executed=1 callbacks=%zu "
                             "phase_inside=%d phase_outside=%d\n", observed.publicationCallbacks,
                     observed.publicationPhaseAdmitted, outside);
        GC_EXPECT_EQ(observed.publicationCallbacks, 1u);
        GC_EXPECT_FALSE(observed.publicationPhaseAdmitted);
        GC_EXPECT_TRUE(outside);
    }
}
GC_RUNTIME_OTHER_VM_TEST(LogicalAttach, PublishesMasksAndEpochAfterInterpreterConstruction)
{
    CheckLogicalAttach(true);
}
GC_RUNTIME_OTHER_VM_TEST(LogicalAttach, NoPhaseChangeControl)
{
    CheckLogicalAttach(false);
}
GC_RUNTIME_OTHER_VM_TEST(LogicalAttach, AdmissionAfterCompetingReader)
{
    CheckLogicalAttach(true, false, true);
}
#if defined(MRT_PRODUCT_TESTABLE_INTERNALS)
GC_RUNTIME_OTHER_VM_TEST(LogicalAttach, SmrPublicationExcludesPhaseChange)
{
    CheckLogicalAttach(true, true);
}
#endif

namespace {
size_t interpreterRoots = 0;
size_t interpreterHeadRoots = 0;
uintptr_t* interpreterSlots[2]{};
uintptr_t interpreterOldColor = 0;
void ObserveInterpreterRoot(zaddress_unsafe* slot, uintptr_t color)
{
    GC_EXPECT_EQ(color, interpreterOldColor);
    auto* location = reinterpret_cast<uintptr_t*>(slot);
    if (location == interpreterSlots[0] || location == interpreterSlots[1]) {
        ++interpreterRoots;
        *location += 0x40;
    } else {
        // The head's exception root is visited even when it contains null.
        ++interpreterHeadRoots;
        GC_EXPECT_EQ(*location, uintptr_t{0});
    }
}
void CheckInterpreterWatermark(bool interpreted)
{
    B09RuntimeFixture runtime(8);
    ThreadLocal::SetThreadType(ThreadType::FP_THREAD);
    void* library = LoadFiniteInterpreter();
    void* pc = interpreted ? dlsym(library, "GCInterpreterFramePC") :
                             reinterpret_cast<void*>(&UnstartedTask);
    GC_EXPECT_TRUE(pc != nullptr);
    // Input frame chain is classified by the product from the loaded interpreter
    // image. Its finite ABI consumer reads roots from each received frame.fp.
    alignas(16) uintptr_t frames[2][4]{};
    frames[0][0] = reinterpret_cast<uintptr_t>(&frames[1][0]);
    frames[0][1] = reinterpret_cast<uintptr_t>(pc);
    frames[0][2] = 0x1000;
    frames[1][2] = 0x2000;
    Mutator owner;
    owner.SetManagedContext(true);
    owner.GetUnwindContext().frameInfo = FrameInfo {
        MachineFrame(reinterpret_cast<FrameAddress*>(&frames[0][0]), reinterpret_cast<uint32_t*>(pc)),
        FrameType::RUNTIME };
    owner.GetUnwindContext().frameInfo.mFrame.SetSP(reinterpret_cast<uintptr_t>(&frames[0][0]));
    owner.GetStackWatermark().Reset();
    interpreterOldColor = owner.GetStackWatermark().GetEpoch();
    ZGlobalsPointers::flip_old_relocate_start();
    interpreterRoots = 0;
    interpreterHeadRoots = 0;
    interpreterSlots[0] = &frames[0][2];
    interpreterSlots[1] = &frames[1][2];
    StackWatermarkSet::finish_processing(owner, reinterpret_cast<void*>(&ObserveInterpreterRoot));
    std::fprintf(stderr, "INTERPRETER_WATERMARK_TARGET executed=1 interpreted=%d roots=%zu "
                         "first=%#zx second=%#zx done=%d\n", interpreted, interpreterRoots,
                 frames[0][2], frames[1][2], owner.GetStackWatermark().IsDone());
    GC_EXPECT_EQ(interpreterHeadRoots, 1u);
    GC_EXPECT_EQ(interpreterRoots, interpreted ? 2u : 0u);
    GC_EXPECT_EQ(frames[0][2], interpreted ? 0x1040u : 0x1000u);
    GC_EXPECT_EQ(frames[1][2], interpreted ? 0x2040u : 0x2000u);
    GC_EXPECT_TRUE(owner.GetStackWatermark().IsDone());
}
}
GC_COMPONENT_OTHER_VM_TEST(InterpreterWatermark, VisitsLoadedInterpreterFrames)
{
    CheckInterpreterWatermark(true);
}
GC_COMPONENT_OTHER_VM_TEST(InterpreterWatermark, NativeFrameControl)
{
    CheckInterpreterWatermark(false);
}
GC_COMPONENT_OTHER_VM_TEST(InterpreterWatermark, RegistersLoadedInterpreterCode)
{
    B09RuntimeFixture runtime(8);
    ThreadLocal::SetThreadType(ThreadType::FP_THREAD);
    void* library = LoadFiniteInterpreter();
    void* pc = dlsym(library, "GCInterpreterFramePC");
    GC_EXPECT_TRUE(pc != nullptr);
    const bool interpreted = StackManager::IsInterpreterCodeAddr(reinterpret_cast<uintptr_t>(pc));
    const bool native = StackManager::IsInterpreterCodeAddr(reinterpret_cast<uintptr_t>(&UnstartedTask));
    std::fprintf(stderr, "INTERPRETER_IMAGE_TARGET executed=1 loaded=%d native=%d\n", interpreted, native);
    GC_EXPECT_TRUE(interpreted);
    GC_EXPECT_FALSE(native);
}
#endif

GC_TEST(ManagementAdmission, PendingWriterWaitsForOutermostReader)
{
    MutatorManager manager;
    std::promise<void> pending, innerReleased, checked, outerReleased;
    manager.MutatorManagementRLock();
    auto* outer = ThreadLocal::GetThreadLocalData();
    bool rolledBack = false;
    bool excluded = false;
    bool acquired = false;
    std::thread writer([&] {
        manager.AnnounceMgmtWriterPending();
        rolledBack = !MutatorManagerTest::TryPublishCollidingReader(manager, outer);
        pending.set_value();
        innerReleased.get_future().wait();
        excluded = !manager.TryAcquireMutatorManagementWLock();
        if (!excluded) { manager.MutatorManagementWUnlock(); }
        checked.set_value();
        outerReleased.get_future().wait();
        acquired = manager.TryAcquireMutatorManagementWLock();
        if (acquired) { manager.MutatorManagementWUnlock(); }
        manager.WithdrawMgmtWriterPending();
    });
    pending.get_future().wait();
    const bool nested = manager.TryAcquireMutatorManagementRLock();
    if (nested) { manager.MutatorManagementRUnlock(); }
    innerReleased.set_value();
    checked.get_future().wait();
    manager.MutatorManagementRUnlock();
    outerReleased.set_value();
    writer.join();
    GC_EXPECT_TRUE(rolledBack);
    GC_EXPECT_TRUE(nested);
    GC_EXPECT_TRUE(excluded);
    GC_EXPECT_TRUE(acquired);
}

GC_TEST(ManagementAdmission, WriterDrainsEveryCarrier)
{
    MutatorManager manager;
    constexpr size_t readers = 4;
    std::atomic<size_t> entered{0};
    std::atomic<size_t> release{0};
    std::atomic<size_t> left{0};
    std::thread carriers[readers];
    for (size_t i = 0; i < readers; ++i) {
        carriers[i] = std::thread([&, i] {
            manager.MutatorManagementRLock();
            entered.fetch_add(1);
            while (release.load() <= i) { std::this_thread::yield(); }
            manager.MutatorManagementRUnlock();
            left.fetch_add(1);
        });
    }
    while (entered.load() != readers) { std::this_thread::yield(); }
    manager.AnnounceMgmtWriterPending();
    bool excluded = true;
    for (size_t i = 0; i < readers; ++i) {
        if (manager.TryAcquireMutatorManagementWLock()) {
            excluded = false;
            manager.MutatorManagementWUnlock();
        }
        release.store(i + 1);
        while (left.load() <= i) { std::this_thread::yield(); }
    }
    for (auto& carrier : carriers) { carrier.join(); }
    GC_EXPECT_TRUE(excluded);
    GC_EXPECT_TRUE(manager.TryAcquireMutatorManagementWLock());
    GC_EXPECT_FALSE(manager.TryAcquireMutatorManagementRLock());
    manager.MutatorManagementWUnlock();
    manager.WithdrawMgmtWriterPending();
    GC_EXPECT_TRUE(manager.TryAcquireMutatorManagementRLock());
    manager.MutatorManagementRUnlock();
}

GC_RUNTIME_OTHER_VM_TEST(BindingPoll, UnbindPreservesPendingPoll)
{
    RuntimeParam param{};
    param.heapParam.heapSize = 512 * 1024;
    param.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    bool preserved = false;
    std::thread carrier([&] {
        auto& manager = MutatorManager::Instance();
        Mutator* owner = manager.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
        auto* tls = ThreadLocal::GetThreadLocalData();
        tls->SetPollWord(ThreadLocalData::DisarmedPollWord);
        ArmThreadPoll(tls);
        manager.UnbindMutator(*owner);
        preserved = tls->IsPollArmed();
        manager.BindMutator(*owner);
        manager.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    });
    carrier.join();
    GC_EXPECT_TRUE(preserved);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_RUNTIME_OTHER_VM_TEST(BindingPoll, ResumeFindsQueuedHandshakeWithDisarmedPoll)
{
    RuntimeParam param{};
    param.heapParam.heapSize = 512 * 1024;
    param.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    bool completed = false;
    std::thread carrier([&] {
        auto& manager = MutatorManager::Instance();
        Mutator* owner = manager.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
        auto* tls = ThreadLocal::GetThreadLocalData();
        struct Closure final : HandshakeClosure {
            Closure() : HandshakeClosure("disarmed resume") {}
            Mutator* observed = nullptr;
            void do_thread(Mutator* thread) override { observed = thread; }
        } closure;
        HandshakeOperation op(&closure, owner);
        owner->GetHandshakeState().enqueue_operation(&op, owner->Incarnation());
        tls->SetPollWord(ThreadLocalData::DisarmedPollWord);
        owner->PreparedToRun(tls);
        completed = op.is_completed() && closure.observed == owner;
        (void)MRT_EnterSaferegion(false);
        manager.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    });
    carrier.join();
    GC_EXPECT_TRUE(completed);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_RUNTIME_OTHER_VM_TEST(BindingPoll, RestoringCompletedStackPreservesCarrierPoll)
{
    RuntimeParam param{};
    param.heapParam.heapSize = 64 * 1024;
    param.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    bool preserved = false;
    std::thread carrier([&] {
        auto& manager = MutatorManager::Instance();
        Mutator* owner = manager.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
        auto* tls = ThreadLocal::GetThreadLocalData();
        ArmThreadPoll(tls);
        owner->GetStackWatermark().restore_saved_top(owner->GetUnwindContext().frameInfo);
        preserved = tls->IsPollArmed();
        manager.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    });
    carrier.join();
    GC_EXPECT_TRUE(preserved);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_RUNTIME_OTHER_VM_TEST(BindingPoll, NewCarrierOuterSafeArmsAcrossGlobalPoll)
{
    RuntimeParam param{};
    param.heapParam.heapSize = 512 * 1024;
    param.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    bool fresh = false;
    bool registeredArmed = false;
    bool resumedArmed = false;
    bool outerSafe = false;
    std::thread source([&] {
        auto& manager = MutatorManager::Instance();
        Mutator* owner = manager.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
        owner->PreparedToPark(nullptr, nullptr);
        manager.UnbindMutator(*owner);
        std::promise<void> swept;
        std::thread destination([&] {
            swept.get_future().wait();
            auto* tls = ThreadLocal::GetThreadLocalData();
            fresh = !tls->markFlushRegistered && tls->GetPollWord() == ThreadLocalData::DisarmedPollWord;
            RegisterCurrentMarkFlushThread();
            registeredArmed = tls->markFlushRegistered && tls->IsPollArmed();
            // Exercise the scheduler's outer-safe check independently of registration.
            tls->SetMutatorForDispatch(owner);
            tls->SetPollWord(ThreadLocalData::DisarmedPollWord);
            owner->PreparedToRun(tls);
            resumedArmed = tls->IsPollArmed();
            outerSafe = GlobalPoll() && owner->InSaferegion() &&
                        owner->GetStackWatermark().IsDone(StackWatermark::epoch_id());
            manager.UnbindMutator(*owner);
        });
        manager.StopTheWorld();
        swept.set_value();
        destination.join();
        manager.StartTheWorld();
        manager.BindMutator(*owner);
        manager.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    });
    source.join();
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
    GC_EXPECT_TRUE(fresh && outerSafe);
    GC_EXPECT_TRUE(registeredArmed);
    GC_EXPECT_TRUE(resumedArmed);
}

#if defined(__linux__) && defined(__x86_64__)
GC_OTHER_VM_TEST(BindingPoll, LeaveNativeAndLeaveSaferegionEnforceUnfinishedWatermarkOnDisarmedCarrier)
{
    WithManagedFrameChain([](Mutator& owner) {
        auto* tls = ThreadLocal::GetThreadLocalData();
        auto& watermark = owner.GetStackWatermark();
        StackWatermarkSet::on_safepoint(owner);
        GC_EXPECT_TRUE(watermark.processing_started());
        GC_EXPECT_FALSE(watermark.IsDone());
        GC_EXPECT_NE(watermark.watermark(), uintptr_t{0});
        tls->SetPollWord(ThreadLocalData::DisarmedPollWord);
        GC_EXPECT_TRUE(MRT_LeaveNative());
        GC_EXPECT_TRUE(watermark.processing_started());
        GC_EXPECT_NE(tls->GetPollWord(), ThreadLocalData::DisarmedPollWord);
        GC_EXPECT_TRUE(watermark.IsDone() || tls->GetPollWord() <= watermark.watermark());
    });
    WithManagedFrameChain([](Mutator& owner) {
        auto* tls = ThreadLocal::GetThreadLocalData();
        auto& watermark = owner.GetStackWatermark();
        GC_EXPECT_FALSE(watermark.processing_started());
        tls->SetPollWord(ThreadLocalData::DisarmedPollWord);
        GC_EXPECT_TRUE(MRT_LeaveSaferegion());
        GC_EXPECT_TRUE(watermark.processing_started());
        GC_EXPECT_FALSE(watermark.IsDone());
        GC_EXPECT_EQ(tls->GetPollWord(), watermark.watermark());

        // A plain saferegion exit must also repair an already started watermark.
        GC_EXPECT_TRUE(MRT_EnterSaferegion(false));
        tls->SetPollWord(ThreadLocalData::DisarmedPollWord);
        GC_EXPECT_TRUE(MRT_LeaveSaferegion());
        GC_EXPECT_EQ(tls->GetPollWord(), watermark.watermark());
    });
}
#endif
