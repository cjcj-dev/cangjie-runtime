// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.

#define MRT_USE_CJTHREAD_RENAME 1
#include "gc_unittest.hpp"
#include "stack_map_config_scope.hpp"
#if defined(__linux__)
#include <algorithm>
#include <atomic>
#include <chrono>
#include <climits>
#include <csignal>
#include <cstring>
#include <dlfcn.h>
#include <string>
#include <thread>
#include "Cangjie.h"
#include "Concurrency/CJThreadModel/CJThreadModel.h"
#include "Common/Runtime.h"
#include "Common/ScopedObjectAccess.h"
#include "Concurrency/ConcurrencyModel.h"
#include "ExceptionManager.inline.h"
#include "Heap/z/zHeap.hpp"
#include "ObjectModel/MObject.h"
#include "Loader/BinaryFile/CjFile/CjFile.h"
#include "Loader/CjFileLoader/CjFileLoader.h"
#include "Loader/ElfUnloadQuiescence.h"
#include "Loader/PackageInit.h"
#include "gc_heap_fixture.hpp"
#include "loader_access_test.hpp"
#include "LoaderManager.h"
#include "Interpreter/RuntimeTypes.h"
#include "TypeInfoManager.h"
#include "Mutator/Handshake.h"
#include "Mutator/ThreadSMR.h"
#include "schedule.h"
#include "waitqueue.h"

// The test executable replaces the external platform service, not any runtime
// function. Product UnloadLibrary still owns preflight, STW and rollback.
namespace {
std::atomic<void*> platformHandle{nullptr};
std::atomic<bool> platformPause{false}, platformEntered{false}, platformRelease{false};
std::atomic<bool> platformStw{false}, platformAdmission{false}, platformFail{false};
std::atomic<bool> directEntered{false}, directRelease{false};
void HoldDirectFini() {
    directEntered.store(true, std::memory_order_release);
    while (!directRelease.load(std::memory_order_acquire)) { std::this_thread::yield(); }
}
void ArmPlatform(void* handle) {
    platformHandle.store(handle, std::memory_order_release);
    platformEntered.store(false);
    platformRelease.store(false);
    platformPause.store(true, std::memory_order_release);
}
}
extern "C" int dlclose(void* handle) noexcept
{
    using Close = int (*)(void*);
    static Close realClose = reinterpret_cast<Close>(dlsym(RTLD_NEXT, "dlclose"));
    if (realClose == nullptr) { return -1; }
    if (platformFail.exchange(false, std::memory_order_acq_rel)) { return -1; }
    if (platformPause.load(std::memory_order_acquire) && handle == platformHandle.load(std::memory_order_acquire)) {
        platformStw.store(MapleRuntime::MutatorManager::Instance().WorldStopped());
        bool admitted = false;
        std::thread probe([&] { admitted = MapleRuntime::ElfUnloadQuiescenceTest::TrySharedAdmission(); });
        probe.join();
        platformAdmission.store(!admitted);
        platformEntered.store(true, std::memory_order_release);
        while (!platformRelease.load(std::memory_order_acquire)) { std::this_thread::yield(); }
        platformPause.store(false, std::memory_order_release);
    }
    return realClose(handle);
}

using namespace MapleRuntime;
namespace MapleRuntime {
extern "C" ObjRef MCC_NewObject(const TypeInfo*, MSize);
extern "C" bool MRT_NewForeignCJThread();
extern "C" bool MRT_EndForeignCJThread();
}
namespace {
using Result = PackageInitResult;
constexpr uint32_t Code(Result value) { return static_cast<uint32_t>(value); }
void (*packageBody)() = nullptr;
void PackageA() { if (packageBody != nullptr) { packageBody(); } }
void PackageB() {}
void UnitA() {}
void UnitB() {}
void Aggregate() {}

// ABI record used by the native registration test (TypeTemplate has no constructor).
struct ExtensionTemplateRecord {
    const char* name;
    I8 type;
    I8 flag;
    U16 fieldNum;
    U16 typeArgsNum;
    std::atomic<U16> uuid;
    const GenericFunc* fieldFns;
    GenericFunc superFn;
    FuncRef finalizerMethod;
    ReflectInfo* reflectInfo;
    ExtensionData** vExtensionDataStart;
    U16 validInheritNum;
};
static_assert(sizeof(ExtensionTemplateRecord) == sizeof(TypeTemplate));

// Real CJFile metadata in the executable image, loaded through the product
// catalog. These are native ABI consumers; compiler-generated consumers are #48.
struct Metadata {
    CJFileHeaderV2 header {};
    CJGCFlagsTable flags { 1, 1, 0 };
    Uptr entries[2] { reinterpret_cast<Uptr>(&PackageA), reinterpret_cast<Uptr>(&PackageB) };
    alignas(16) DYN_TypeInfo namedType {};
    alignas(16) ExtensionTemplateRecord genericTemplate {};
    I32 outerExtensionRef { 0 };
    DYN_ExtensionData outerExtension {};
    alignas(16) unsigned char typeExtension[32] {};
};
Metadata metadata;
Metadata secondaryMetadata;
CJFile* image;

bool Await(const std::atomic<bool>& flag)
{
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!flag.load(std::memory_order_acquire)) {
        if (std::chrono::steady_clock::now() >= until) { return false; }
        std::this_thread::yield();
    }
    return true;
}
void Target(const char* name, bool passed)
{
    std::fprintf(stderr, "PACKAGE_INIT_TARGET %s executed=1 pass=%d\n", name, passed);
    std::fflush(stderr);
    if (!passed) { std::_Exit(1); }
}
CJFile* RegisterMetadata(Metadata& value, const char* name)
{
    value.header.magic = CJ_METADATA_MAGIC;
    value.header.version = CJ_METADATA_VERSION_V2;
    value.header.tables[GC_FLAGS_TABLE] = {
        reinterpret_cast<Uptr>(&value.flags), reinterpret_cast<Uptr>(&value.flags) + sizeof(value.flags) };
    value.header.tables[GLOBAL_INIT_FUNC_TABLE] = {
        reinterpret_cast<Uptr>(value.entries), reinterpret_cast<Uptr>(value.entries) + sizeof(value.entries) };
    if (value.namedType.typeInfoName != nullptr) {
        value.header.tables[TYPE_INFO_TABLE] = {
            reinterpret_cast<Uptr>(&value.namedType),
            reinterpret_cast<Uptr>(&value.namedType) + sizeof(value.namedType) };
    }
    if (value.genericTemplate.name != nullptr) {
        value.header.tables[TYPE_TEMPLATE_TABLE] = {
            reinterpret_cast<Uptr>(&value.genericTemplate),
            reinterpret_cast<Uptr>(&value.genericTemplate) + sizeof(value.genericTemplate) };
    }
    if (value.outerExtensionRef != 0) {
        value.header.tables[OUTER_TYPE_EXTENSIONS_TABLE] = {
            reinterpret_cast<Uptr>(&value.outerExtensionRef),
            reinterpret_cast<Uptr>(&value.outerExtensionRef) + sizeof(value.outerExtensionRef) };
        value.header.tables[EXTENSION_DATA_TABLE] = {
            reinterpret_cast<Uptr>(&value.outerExtension),
            reinterpret_cast<Uptr>(&value.outerExtension) + sizeof(value.outerExtension) };
    }
    if (reinterpret_cast<TypeExt*>(value.typeExtension)->size != 0) {
        value.header.tables[TYPE_EXT_TABLE] = {
            reinterpret_cast<Uptr>(value.typeExtension),
            reinterpret_cast<Uptr>(value.typeExtension) + sizeof(value.typeExtension) };
    }
    auto* file = new CJFile(CString(name), reinterpret_cast<Uptr>(&value));
    auto* loader = static_cast<CJFileLoader*>(LoaderManager::GetInstance()->GetLoader());
    loader->AddLoadedFiles(file);
    loader->RegisterLoadFile(reinterpret_cast<Uptr>(&value));
    return file;
}
void RegisterImage() { image = RegisterMetadata(metadata, "package-init-main"); }
void Init(uint32_t workers = 1)
{
    (void)setenv("cjProcessorNum", workers == 1 ? "1" : "2", 1);
    RuntimeParam param {};
    param.coParam.processorNum = workers;
    param.heapParam.heapSize = 32 * 1024;
    Target("runtime-start", InitCJRuntime(&param) == E_OK);
    Target("configured-scheduler-workers", Runtime::Current().GetConcurrencyModel().GetProcessorNum() == workers);
    RegisterImage();
    void* nativeToken = reinterpret_cast<void*>(1);
    Target("unattached-after-runtime-init", MCC_PackageInitBegin(reinterpret_cast<const void*>(&PackageA),
        reinterpret_cast<const void*>(&UnitA), 0, &nativeToken) == Code(Result::Unavailable) && nativeToken == nullptr);
}

struct Task {
    void (*body)(void*);
    void* context;
};
void* Run(void* argument, unsigned int)
{
    // LWTData::fn is explicitly native and excluded by CJThreadRoot::oops_do;
    // the three managed slots remain null. Stay within COARGS_SIZE_MAX.
    auto* task = static_cast<Task*>(static_cast<LWTData*>(argument)->fn);
    const Task work = *task;
    delete task;
    Mutator::GetMutator()->SetManagedContext(false);
    work.body(work.context);
    return nullptr; // Real scheduler SCHD_DESTROY_MUTATOR performs owner cleanup.
}
void Start(void (*body)(void*), void* context = nullptr)
{
    LWTData roots {};
    roots.fn = new Task { body, context };
    CJThreadAttr attr;
    CJThreadAttrInit(&attr);
    CJThreadAttrCjFromCSet(&attr, true);
    auto scheduler = Runtime::Current().GetConcurrencyModel().GetThreadScheduler();
    Target("scheduler-admission", CJThreadNew(scheduler, &attr, Run, &roots, sizeof(roots)) != nullptr);
}
uint32_t Begin(const void* package, const void* unit, uint32_t phase, void** token)
{
    return MCC_PackageInitBegin(package, unit, phase, token);
}
const void* P() { return reinterpret_cast<const void*>(&PackageA); }
const void* U() { return reinterpret_cast<const void*>(&UnitA); }
const void* V() { return reinterpret_cast<const void*>(&UnitB); }

struct Completion {
    Waitqueue release {};
    std::atomic<bool> ownerStarted { false }, waiterStarted { false }, waiterDone { false };
    std::atomic<bool> witnessDone { false }, finish { false }, secondPackageDone { false };
    uint32_t waiterResult = 99;
    int payload = 0;
    int observedPayload = 0;
    bool fail = false;
    bool abandon = false;
    bool aggregate = false;
    void* ownerToken = nullptr;
    Completion() { Target("fixture-waitqueue", WaitqueueNew(&release) == 0); }
};
bool Released(void* p) { return static_cast<Completion*>(p)->finish.load(std::memory_order_acquire); }
void Owner(void* p)
{
    auto& c = *static_cast<Completion*>(p);
    void* token = nullptr;
    Target("owner-execute", Begin(P(), U(), 0, &token) == Code(Result::Execute) && token != nullptr);
    c.ownerToken = token;
    c.ownerStarted.store(true, std::memory_order_release);
    WaitqueuePark(&c.release, LLONG_MAX, Released, &c, false);
    c.payload = 73;
    if (c.abandon) { return; }
    if (c.fail) {
        // Preserve the exact native exception wrapper state, including its
        // pending managed reference. No GC is requested during this snapshot.
        auto& wrapper = Mutator::GetMutator()->GetExceptionWrapper();
        alignas(TypeInfo) static unsigned char storage[sizeof(TypeInfo)] {};
        auto* type = reinterpret_cast<TypeInfo*>(storage);
        type->SetType(TypeKind::TYPE_KIND_CLASS);
        type->SetInstanceSize(64);
        auto* exception = MCC_NewObject(type, 64 + TYPEINFO_PTR_SIZE);
        Target("pending-exception-positive", exception != nullptr);
        wrapper.SetExceptionRef(exception);
        wrapper.SetTypeIndex(19);
        MCC_PackageInitFail(token, 1);
        Target("pending-exception-unchanged", wrapper.GetExceptionRef() != nullptr &&
               wrapper.GetExceptionRef()->GetTypeInfo() == type && wrapper.GetTypeIndex() == 19);
        ExceptionManager::ClearPendingException();
    } else {
        MCC_PackageInitComplete(token);
    }
}
void Waiter(void* p)
{
    auto& c = *static_cast<Completion*>(p);
    void* token = reinterpret_cast<void*>(1);
    c.waiterStarted.store(true, std::memory_order_release);
    c.waiterResult = Begin(P(), c.aggregate ? reinterpret_cast<const void*>(&Aggregate) : U(), 0, &token);
    Target("waiter-token-empty", token == nullptr);
    if (!c.fail && !c.abandon) { c.observedPayload = c.payload; }
    c.waiterDone.store(true, std::memory_order_release);
}
void Witness(void* p)
{
    auto& c = *static_cast<Completion*>(p);
    // With one worker this task can run only after the preceding waiter has
    // yielded or returned. A real collection also rendezvous with both parked
    // logical threads; the task data has no native pointer in managed slots.
    Target("not-ready-before-complete", !c.waiterDone.load(std::memory_order_acquire));
    Heap::GetHeap().RequestGC(GC_REASON_YOUNG);
    c.witnessDone.store(true, std::memory_order_release);
}
void AggregateOwner(void* p)
{
    auto& c = *static_cast<Completion*>(p);
    void* aggregate = nullptr;
    Target("aggregate-execute", Begin(P(), reinterpret_cast<const void*>(&Aggregate), 0, &aggregate) ==
        Code(Result::Execute));
    void* dependency = nullptr;
    Target("aggregate-dependency-complete", Begin(P(), U(), 0, &dependency) == Code(Result::Ready));
    Target("aggregate-sees-body", c.payload == 73);
    MCC_PackageInitComplete(aggregate);
}

void SharedDependencyPackage(void* p)
{
    auto& c = *static_cast<Completion*>(p);
    void* owner = nullptr;
    Target("second-package-execute", Begin(reinterpret_cast<const void*>(&PackageB),
        reinterpret_cast<const void*>(&Aggregate), 0, &owner) == Code(Result::Execute));
    void* dependency = nullptr;
    Target("shared-dependency-not-reexecuted", Begin(P(), U(), 0, &dependency) == Code(Result::Ready) &&
           dependency == nullptr && c.payload == 73);
    MCC_PackageInitComplete(owner);
    c.secondPackageDone.store(true, std::memory_order_release);
}

void Repeat(void* p)
{
    auto& c = *static_cast<Completion*>(p);
    void* token = nullptr;
    const uint32_t expected = Code(c.fail || c.abandon ? Result::Failed : Result::Ready);
    Target("sticky-terminal", Begin(P(), U(), 0, &token) == expected && token == nullptr);
    c.witnessDone.store(true, std::memory_order_release);
}
void CompletionCase(bool fail, bool abandon, uint32_t workers = 1)
{
    Init(workers);
    Completion c;
    c.fail = fail;
    c.abandon = abandon;
    Start(Owner, &c);
    Target("owner-reached-body", Await(c.ownerStarted));
    Start(Waiter, &c);
    Target("waiter-reached-begin", Await(c.waiterStarted));
    Start(Witness, &c);
    Target("one-worker-gc-completed", Await(c.witnessDone));
    c.finish.store(true, std::memory_order_release);
    WaitqueueWakeAll(&c.release, nullptr, nullptr);
    Target("completion-notified", Await(c.waiterDone));
    Target("terminal-result", c.waiterResult == Code(fail || abandon ? Result::Failed : Result::Ready));
    if (!fail && !abandon) { Target("all-body-writes-visible", c.observedPayload == 73); }
    c.witnessDone.store(false, std::memory_order_release);
    Start(Repeat, &c);
    Target("repeat-completed", Await(c.witnessDone));
    // Fini joins worker teardown before stack-owned fixture data is released.
    Target("runtime-finish", FiniCJRuntime() == E_OK);
    WaitqueueDelete(&c.release);
}

void Isolation(void* p)
{
    void* token = nullptr;
    Target("isolation-first-execute", Begin(P(), U(), 0, &token) == Code(Result::Execute));
    void* reentrant = reinterpret_cast<void*>(1);
    Target("reentrant-distinct", Begin(P(), U(), 0, &reentrant) == Code(Result::Reentrant) && !reentrant);
    MCC_PackageInitComplete(token);
    const void* packages[] = { P(), P(), reinterpret_cast<const void*>(&PackageB) };
    const void* units[] = { V(), U(), U() };
    const uint32_t phases[] = { 0, 1, 0 };
    for (size_t i = 0; i != 3; ++i) {
        token = nullptr;
        const auto result = Begin(packages[i], units[i], phases[i], &token);
        std::fprintf(stderr, "PACKAGE_INIT_KEY index=%zu result=%u\n", i, result);
        Target("package-phase-unit-isolation", result == Code(Result::Execute) && token != nullptr);
        MCC_PackageInitComplete(token);
    }
    token = nullptr;
    Target("aggregate-independent", Begin(P(), reinterpret_cast<const void*>(&Aggregate), 0, &token) ==
        Code(Result::Execute));
    MCC_PackageInitComplete(token);
    static_cast<std::atomic<bool>*>(p)->store(true, std::memory_order_release);
}

struct Cycle {
    Waitqueue release {};
    std::atomic<bool> first { false }, second { false }, go { false }, done { false };
};
bool CycleGo(void* p) { return static_cast<Cycle*>(p)->go.load(std::memory_order_acquire); }
void CycleFirst(void* p)
{
    auto& c = *static_cast<Cycle*>(p);
    void* owner = nullptr;
    Target("cycle-first-execute", Begin(P(), U(), 0, &owner) == Code(Result::Execute));
    c.first.store(true, std::memory_order_release);
    WaitqueuePark(&c.release, LLONG_MAX, CycleGo, &c, false);
    void* dependency = nullptr;
    Target("cycle-first-terminal", Begin(P(), V(), 0, &dependency) == Code(Result::Cycle));
    MCC_PackageInitFail(owner, 1);
}
void CycleSecond(void* p)
{
    auto& c = *static_cast<Cycle*>(p);
    void* owner = nullptr;
    Target("cycle-second-execute", Begin(P(), V(), 0, &owner) == Code(Result::Execute));
    c.second.store(true, std::memory_order_release);
    void* dependency = nullptr;
    Target("cycle-propagated-failure", Begin(P(), U(), 0, &dependency) == Code(Result::Failed));
    MCC_PackageInitFail(owner, 1);
    c.done.store(true, std::memory_order_release);
}
void CycleWitness(void* p)
{
    auto& c = *static_cast<Cycle*>(p);
    c.go.store(true, std::memory_order_release);
    WaitqueueWakeAll(&c.release, nullptr, nullptr);
}

struct LookupContext {
    std::atomic<bool> done { false };
    bool alreadyReady = false;
};
void Lookup(void* p)
{
    auto& context = *static_cast<LookupContext*>(p);
    void* token = nullptr;
    const auto result = Begin(P(), U(), 0, &token);
    if (context.alreadyReady) {
        Target("retained-main-package-ready", result == Code(Result::Ready) && token == nullptr);
    } else {
        Target("code-to-real-basefile", result == Code(Result::Execute) && token != nullptr);
        MCC_PackageInitComplete(token);
    }
    Target("metadata-is-not-code", Begin(&metadata, U(), 0, &token) == Code(Result::Unavailable));
    Target("other-image-unit-rejected", Begin(P(), reinterpret_cast<const void*>(&MCC_PackageInitBegin), 0,
                                            &token) == Code(Result::Unavailable));
    context.done.store(true, std::memory_order_release);
}

struct UnloadRace {
    Completion c;
    std::atomic<bool> dependencyDone { false }, unloadStarted { false }, unloadDone { false };
};
void DependencyOwner(void* p)
{
    auto& race = *static_cast<UnloadRace*>(p);
    void* owner = nullptr;
    Target("unload-owner-execute", Begin(P(), U(), 0, &owner) == Code(Result::Execute));
    race.c.ownerStarted.store(true, std::memory_order_release);
    WaitqueuePark(&race.c.release, LLONG_MAX, Released, &race.c, false);
    void* dependency = nullptr;
    Target("dependency-admitted-during-direct-wait", Begin(P(), V(), 0, &dependency) == Code(Result::Execute));
    MCC_PackageInitComplete(dependency);
    race.dependencyDone.store(true, std::memory_order_release);
    Target("pending-prevents-purge", !race.unloadDone.load(std::memory_order_acquire));
    MCC_PackageInitComplete(owner);
}

struct AdmissionRace {
    std::atomic<bool> beginStarted { false }, done { false }, witness { false };
};
void AdmissionCaller(void* p)
{
    auto& race = *static_cast<AdmissionRace*>(p);
    void* token = nullptr;
    race.beginStarted.store(true, std::memory_order_release);
    Target("lock-competition-is-not-unavailable", Begin(P(), U(), 0, &token) == Code(Result::Execute));
    MCC_PackageInitComplete(token);
    race.done.store(true, std::memory_order_release);
}
void AdmissionWitness(void* p)
{
    auto& race = *static_cast<AdmissionRace*>(p);
    Target("admission-wait-yields-worker", !race.done.load(std::memory_order_acquire));
    Heap::GetHeap().RequestGC(GC_REASON_YOUNG);
    race.witness.store(true, std::memory_order_release);
}
} // namespace

GC_RUNTIME_OTHER_VM_TEST(PackageInit, CompletionWaitsForBodyAndHandshake) { CompletionCase(false, false); }
GC_RUNTIME_OTHER_VM_TEST(PackageInit, CompletionWithTwoSchedulerWorkers) { CompletionCase(false, false, 2); }
GC_RUNTIME_OTHER_VM_TEST(PackageInit, FailureWakesAndRemainsSticky) { CompletionCase(true, false); }
GC_RUNTIME_OTHER_VM_TEST(PackageInit, OwnerExitWakesAndFails) { CompletionCase(false, true); }
GC_RUNTIME_OTHER_VM_TEST(PackageInit, PackagePhaseUnitAndReentry)
{
    Init();
    std::atomic<bool> done { false };
    Start(Isolation, &done);
    Target("isolation-completed", Await(done));
    Target("runtime-finish", FiniCJRuntime() == E_OK);
}
GC_RUNTIME_OTHER_VM_TEST(PackageInit, CrossOwnerCycleHasTerminalResult)
{
    Init();
    Cycle c;
    Target("fixture-waitqueue", WaitqueueNew(&c.release) == 0);
    Start(CycleFirst, &c);
    Target("cycle-first-started", Await(c.first));
    Start(CycleSecond, &c);
    Target("cycle-second-started", Await(c.second));
    Start(CycleWitness, &c);
    Target("cycle-completed", Await(c.done));
    Target("runtime-finish", FiniCJRuntime() == E_OK);
    WaitqueueDelete(&c.release);
}
GC_RUNTIME_OTHER_VM_TEST(PackageInit, RegisteredMainCodeAndImageLifetime)
{
    Init();
    for (int generation = 0; generation != 2; ++generation) {
        LookupContext context;
        context.alreadyReady = generation != 0 && ElfUnloadQuiescence::RetainsNativeImages();
        Start(Lookup, &context);
        Target("lookup-completed", Await(context.done));
        if (generation == 0) {
            auto* loader = static_cast<CJFileLoader*>(LoaderManager::GetInstance()->GetLoader());
            if (ElfUnloadQuiescence::RetainsNativeImages()) {
                Target("main-image-retained", image->GetImageAddressMap().retained &&
                    loader->GetBaseFileByMetaAddr(image->GetFileMetaAddr()) == image);
            } else {
                loader->RemoveLoadedFiles(image);
                RegisterImage();
            }
        }
    }
    Target("runtime-finish", FiniCJRuntime() == E_OK);
}
GC_RUNTIME_OTHER_VM_TEST(PackageInit, AggregateWaitsForLastUnit)
{
    Init();
    Completion c;
    c.aggregate = true;
    Start(Owner, &c);
    Target("owner-reached-body", Await(c.ownerStarted));
    Start(AggregateOwner, &c);
    Start(SharedDependencyPackage, &c);
    Start(Waiter, &c);
    Target("waiter-reached-begin", Await(c.waiterStarted));
    Start(Witness, &c);
    Target("aggregate-witness-completed", Await(c.witnessDone));
    c.finish.store(true, std::memory_order_release);
    WaitqueueWakeAll(&c.release, nullptr, nullptr);
    Target("aggregate-completed", Await(c.waiterDone) && c.waiterResult == Code(Result::Ready));
    Target("both-packages-share-completed-dependency", Await(c.secondPackageDone));
    Target("runtime-finish", FiniCJRuntime() == E_OK);
    WaitqueueDelete(&c.release);
}
GC_RUNTIME_OTHER_VM_TEST(PackageInit, DirectUnloadFollowsNativeLifetime)
{
    if (ElfUnloadQuiescence::RetainsNativeImages()) {
        // Physical purge is illegal when production readers bypass admission.
        // Require the actual product guard, not just an arbitrary child failure.
        int output[2];
        GC_EXPECT_EQ(pipe(output), 0);
        const pid_t child = fork();
        GC_EXPECT_TRUE(child >= 0);
        if (child == 0) {
            close(output[0]);
            (void)dup2(output[1], STDERR_FILENO);
            (void)dup2(output[1], STDOUT_FILENO);
            close(output[1]);
            Init();
            std::fprintf(stderr, "TARGET retained-physical-purge\n");
            static_cast<CJFileLoader*>(LoaderManager::GetInstance()->GetLoader())->RemoveLoadedFiles(image);
            std::_Exit(77);
        }
        close(output[1]);
        std::string transcript;
        char bytes[1024];
        ssize_t count;
        while ((count = read(output[0], bytes, sizeof(bytes))) > 0) {
            transcript.append(bytes, static_cast<size_t>(count));
        }
        close(output[0]);
        int status = 0;
        GC_EXPECT_EQ(waitpid(child, &status, 0), child);
        Target("retained-purge-target-reached", transcript.find("TARGET retained-physical-purge") != std::string::npos);
        Target("retained-purge-rejected", transcript.find(
            "ELF unload attempted with process-lifetime image retention") != std::string::npos);
        GC_EXPECT_TRUE(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
        return;
    }
    Init();
    UnloadRace race;
    Start(DependencyOwner, &race);
    Target("owner-reached-body", Await(race.c.ownerStarted));
    Start([](void* p) {
        auto& r = *static_cast<UnloadRace*>(p);
        r.unloadStarted.store(true, std::memory_order_release);
        static_cast<CJFileLoader*>(LoaderManager::GetInstance()->GetLoader())->RemoveLoadedFiles(image);
        r.unloadDone.store(true, std::memory_order_release);
    }, &race);
    Target("direct-unload-started", Await(race.unloadStarted));
    Start([](void* p) {
        auto& r = *static_cast<UnloadRace*>(p);
        Target("direct-wait-yields-worker", !r.unloadDone.load(std::memory_order_acquire));
        r.c.finish.store(true, std::memory_order_release);
        WaitqueueWakeAll(&r.c.release, nullptr, nullptr);
    }, &race);
    Target("dependency-completed", Await(race.dependencyDone));
    Target("direct-unload-completed", Await(race.unloadDone));
    Target("runtime-finish", FiniCJRuntime() == E_OK);
    WaitqueueDelete(&race.c.release);
}
GC_RUNTIME_OTHER_VM_TEST(PackageInit, AdmissionCompetitionParksAndRetries)
{
    Init();
    AdmissionRace race;
    {
        ElfUnloadQuiescence::TaskAdmissionScope exclusive;
        Start(AdmissionCaller, &race);
        Target("admission-begin-started", Await(race.beginStarted));
        Start(AdmissionWitness, &race);
        Target("admission-witness-completed", Await(race.witness));
    }
    Target("admission-release-notified", Await(race.done));
    Target("runtime-finish", FiniCJRuntime() == E_OK);
}
GC_RUNTIME_OTHER_VM_TEST(PackageInit, ForeignCJThreadWaitsForCompletion)
{
    Init();
    Completion c;
    Start(Owner, &c);
    Target("owner-reached-body", Await(c.ownerStarted));
    std::atomic<Mutator*> foreignMutator { nullptr };
    std::atomic<bool> mayDetach { false };
    std::thread foreign([&]() {
        Target("foreign-attach", MRT_NewForeignCJThread());
        foreignMutator.store(Mutator::GetMutator(), std::memory_order_release);
        Mutator::GetMutator()->SetManagedContext(false);
        Waiter(&c);
        {
            ScopedEnterSaferegion safe(false);
            while (!mayDetach.load(std::memory_order_acquire)) { std::this_thread::yield(); }
        }
        Target("foreign-detach", MRT_EndForeignCJThread());
    });
    Target("foreign-waiter-started", Await(c.waiterStarted));
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    auto* parked = foreignMutator.load(std::memory_order_acquire);
    while (!parked->InSaferegion() &&
           std::chrono::steady_clock::now() < deadline) { std::this_thread::yield(); }
    Target("foreign-really-parked", parked->InSaferegion() &&
           !c.waiterDone.load(std::memory_order_acquire));
    c.finish.store(true, std::memory_order_release);
    WaitqueueWakeAll(&c.release, nullptr, nullptr);
    Target("foreign-waiter-completed", Await(c.waiterDone));
    mayDetach.store(true, std::memory_order_release);
    foreign.join();
    Target("all-body-writes-visible", c.observedPayload == 73);
    Target("runtime-finish", FiniCJRuntime() == E_OK);
    WaitqueueDelete(&c.release);
}

#if defined(__x86_64__)
// The compiler's exported-entry ABI puts copy-size and callee on the stack.
// The real N2C stub consumes both words on return. The body below is a native
// ABI fixture, not a compiler-generated managed exception consumer.
extern "C" void GcUnitForeignN2C(void (*body)());
asm(".text\n.p2align 4\n.globl GcUnitForeignN2C\n"
    ".type GcUnitForeignN2C,@function\n"
    "GcUnitForeignN2C:\n.cfi_startproc\n"
    "pushq %rbp\n.cfi_def_cfa_offset 16\n.cfi_offset %rbp,-16\n"
    "movq %rsp,%rbp\n.cfi_def_cfa_register %rbp\n"
    "pushq %rdi\npushq $0\ncall CJ_MCC_N2CStub@PLT\n"
    "leave\n.cfi_def_cfa %rsp,8\nret\n.cfi_endproc\n"
    ".size GcUnitForeignN2C,.-GcUnitForeignN2C\n");
namespace {
thread_local unsigned foreignBodies = 0;
thread_local Mutator* outerForeign = nullptr;
void ForeignBody()
{
    auto* owner = Mutator::GetMutator();
    Target("foreign-body-owner", owner != nullptr && owner->IsForeignThread() && !owner->IsGCDetached());
    Target("foreign-body-carrier", owner->GetCjthreadPtr() == ThreadLocal::GetForeignCJThread());
    Target("foreign-body-binding", ThreadLocal::GetThreadLocalData()->gcData == &owner->GetGCData());
    ThreadsListHandle list;
    Target("foreign-body-published", list.list()->includes(owner));
    ++foreignBodies;
}
void ForeignNestedBody()
{
    ForeignBody();
    outerForeign = Mutator::GetMutator();
    GcUnitForeignN2C(ForeignBody);
    Target("nested-keeps-logical-owner", Mutator::GetMutator() == outerForeign);
    // Exercise the existing caught-exception wrapper cleanup before returning
    // through N2C. This does not pretend to throw a CJ exception through C++.
    auto& wrapper = outerForeign->GetExceptionWrapper();
    alignas(TypeInfo) static unsigned char storage[sizeof(TypeInfo)] {};
    auto* type = reinterpret_cast<TypeInfo*>(storage);
    type->SetType(TypeKind::TYPE_KIND_CLASS);
    type->SetInstanceSize(64);
    auto* pending = MCC_NewObject(type, 64 + TYPEINFO_PTR_SIZE);
    Target("caught-pending-object", pending != nullptr);
    wrapper.SetExceptionRef(pending);
    wrapper.SetTypeIndex(19);
    Target("caught-pending-positive", ExceptionManager::HasPendingException());
    ExceptionManager::ClearPendingException();
    Target("caught-state-cleared", !ExceptionManager::HasPendingException());
}
void ForeignCycles(unsigned cycles, bool nested)
{
    foreignBodies = 0;
    void* carrier = nullptr;
    for (unsigned i = 0; i < cycles; ++i) {
        GcUnitForeignN2C(nested ? ForeignNestedBody : ForeignBody);
        Target("outer-return-unbound", Mutator::GetMutator() == nullptr &&
               ThreadLocal::GetThreadLocalData()->cjthread == nullptr);
        void* current = ThreadLocal::GetForeignCJThread();
        Target("outer-return-carrier-retained", current != nullptr && (carrier == nullptr || current == carrier));
        carrier = current;
    }
    Target("foreign-body-count", foreignBodies == cycles * (nested ? 2u : 1u));
}
}
GC_RUNTIME_OTHER_VM_TEST(ForeignReentry, FirstN2CEntryControl)
{
    Init();
    std::thread first([] { ForeignCycles(1, false); });
    first.join(); // real TLS destructor releases the retained foreign scheduler
    Target("foreign-first-fini", FiniCJRuntime() == E_OK);
}
GC_RUNTIME_OTHER_VM_TEST(ForeignReentry, SameThreadN2CTwice)
{
    Init();
    std::thread repeated([] { ForeignCycles(2, false); });
    repeated.join();
    Target("foreign-repeat-fini", FiniCJRuntime() == E_OK);
}
GC_RUNTIME_OTHER_VM_TEST(ForeignReentry, NestedCaughtStateAndThreadExit)
{
    Init();
    std::thread first([] { ForeignCycles(2, true); });
    first.join();
    std::thread second([] { ForeignCycles(2, true); });
    second.join();
    Target("foreign-multiple-thread-fini", FiniCJRuntime() == E_OK);
}
#endif

GC_RUNTIME_OTHER_VM_TEST(PackageInit, LibraryCodeCloseReopenFollowsNativeLifetime)
{
    Init();
    char executable[4096] {};
    const ssize_t length = readlink("/proc/self/exe", executable, sizeof(executable) - 1);
    Target("library-fixture-executable", length > 0);
    std::string path(executable, static_cast<size_t>(length));
    path = path.substr(0, path.find_last_of('/') + 1) + "libcj_package_init_fixture.so";
    for (int generation = 0; generation != 2; ++generation) {
        void* library = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
        Target("library-fixture-open", library != nullptr);
        auto getMetadata = reinterpret_cast<void* (*)()>(dlsym(library, "PackageInitImageMetadata"));
        struct Context {
            const void* package;
            const void* unit;
            std::atomic<bool> done { false };
            bool alreadyReady { false };
        } context { dlsym(library, "PackageInitImagePackage"), dlsym(library, "PackageInitImageUnit") };
        context.alreadyReady = generation != 0 && ElfUnloadQuiescence::RetainsNativeImages();
        Target("library-fixture-symbols", getMetadata && context.package && context.unit);
        auto* loader = static_cast<CJFileLoader*>(LoaderManager::GetInstance()->GetLoader());
        auto* file = loader->GetBaseFileByMetaAddr(reinterpret_cast<Uptr>(getMetadata()));
        if (context.alreadyReady) {
            Target("library-same-metadata-owner", file != nullptr && file->GetImageAddressMap().retained);
        } else {
            Target("library-new-metadata-owner", file == nullptr);
            file = new CJFile(CString("package-init-library"), reinterpret_cast<Uptr>(getMetadata()));
            loader->AddLoadedFiles(file);
            loader->RegisterLoadFile(file->GetFileMetaAddr());
        }
        Start([](void* argument) {
            auto& c = *static_cast<Context*>(argument);
            void* token = nullptr;
            if (c.alreadyReady) {
                Target("library-retained-generation-ready", Begin(c.package, c.unit, 0, &token) == Code(Result::Ready) && !token);
            } else {
                Target("library-new-generation-execute", Begin(c.package, c.unit, 0, &token) == Code(Result::Execute));
                MCC_PackageInitComplete(token);
            }
            Target("library-generation-ready", Begin(c.package, c.unit, 0, &token) == Code(Result::Ready));
            c.done.store(true, std::memory_order_release);
        }, &context);
        Target("library-initialized", Await(context.done));
        if (!ElfUnloadQuiescence::RetainsNativeImages()) { loader->RemoveLoadedFiles(file); }
        Target("library-fixture-closed", dlclose(library) == 0);
    }
    Target("runtime-finish", FiniCJRuntime() == E_OK);
}
namespace {
std::atomic<bool> nativeFiniEntered { false };
void NativeFiniNotice() { nativeFiniEntered.store(true, std::memory_order_release); }
}
GC_RUNTIME_OTHER_VM_TEST(PackageInit, NativeDlcloseAllowsDependency)
{
    Init();
    char executable[4096] {};
    const ssize_t length = readlink("/proc/self/exe", executable, sizeof(executable) - 1);
    Target("library-fixture-executable", length > 0);
    std::string path(executable, static_cast<size_t>(length));
    path = path.substr(0, path.find_last_of('/') + 1) + "libcj_package_init_fixture.so";
    void* library = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    Target("library-fixture-open", library != nullptr);
    auto getMetadata = reinterpret_cast<void* (*)()>(dlsym(library, "PackageInitImageMetadata"));
    auto armUnload = reinterpret_cast<void (*)(void (*)())>(dlsym(library, "PackageInitImageArmUnload"));
    struct Context {
        Completion c;
        const void* package;
        const void* unit;
        std::atomic<bool> done { false }, closed { false };
    } context;
    context.package = dlsym(library, "PackageInitImagePackage");
    context.unit = dlsym(library, "PackageInitImageUnit");
    Target("library-fixture-symbols", getMetadata && armUnload && context.package && context.unit);
    auto* file = new CJFile(CString("package-init-library"), reinterpret_cast<Uptr>(getMetadata()));
    auto* loader = static_cast<CJFileLoader*>(LoaderManager::GetInstance()->GetLoader());
    loader->AddLoadedFiles(file);
    loader->RegisterLoadFile(file->GetFileMetaAddr());
    armUnload(NativeFiniNotice);
    Start([](void* argument) {
        auto& c = *static_cast<Context*>(argument);
        void* owner = nullptr;
        Target("native-close-owner", Begin(c.package, c.unit, 0, &owner) == Code(Result::Execute));
        c.c.ownerStarted.store(true, std::memory_order_release);
        WaitqueuePark(&c.c.release, LLONG_MAX, Released, &c.c, false);
        void* dependency = nullptr;
        Target("native-close-dependency-ready", Begin(P(), V(), 0, &dependency) == Code(Result::Execute));
        MCC_PackageInitComplete(dependency);
        MCC_PackageInitComplete(owner);
        c.done.store(true, std::memory_order_release);
    }, &context);
    Target("native-close-owner-started", Await(context.c.ownerStarted));
    std::thread closer([&]() {
        Target("native-close-return", dlclose(library) == 0);
        context.closed.store(true, std::memory_order_release);
    });
    if (ElfUnloadQuiescence::RetainsNativeImages()) {
        Target("native-close-with-pending-owner", Await(context.closed));
        Target("native-fini-deferred", !nativeFiniEntered.load(std::memory_order_acquire));
        Target("native-metadata-retained", loader->GetBaseFileByMetaAddr(file->GetFileMetaAddr()) == file);
    } else {
        Target("native-fini-entered", Await(nativeFiniEntered));
    }
    context.c.finish.store(true, std::memory_order_release);
    WaitqueueWakeAll(&context.c.release, nullptr, nullptr);
    Target("native-close-dependency-completed", Await(context.done));
    Target("native-close-completed", Await(context.closed));
    closer.join();
    Target("runtime-finish", FiniCJRuntime() == E_OK);
    WaitqueueDelete(&context.c.release);
}
#ifdef MRT_TESTABLE_INTERNALS
namespace {
Completion* libInitControl;
void LibInitBody()
{
    Mutator::GetMutator()->SetManagedContext(false);
    void* owner = nullptr;
    Target("libinit-body-execute", Begin(P(), U(), 0, &owner) == Code(Result::Execute));
    libInitControl->ownerStarted.store(true, std::memory_order_release);
    WaitqueuePark(&libInitControl->release, LLONG_MAX, Released, libInitControl, false);
    void* dependency = nullptr;
    Target("libinit-dependency-execute", Begin(P(), V(), 0, &dependency) == Code(Result::Execute));
    MCC_PackageInitComplete(dependency);
    MCC_PackageInitComplete(owner);
}
}
GC_RUNTIME_OTHER_VM_TEST(PackageInit, LibInitBodyDoesNotHoldGlobalReader)
{
    Init();
    Completion control;
    libInitControl = &control;
    packageBody = LibInitBody;
    char executable[4096] {};
    const auto length = readlink("/proc/self/exe", executable, sizeof(executable) - 1);
    Target("library-fixture-executable", length > 0);
    std::string path(executable, static_cast<size_t>(length));
    path = path.substr(0, path.find_last_of('/') + 1) + "libcj_package_init_fixture.so";
    void* library = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    Target("unrelated-library-open", library != nullptr);
    auto getMetadata = reinterpret_cast<void* (*)()>(dlsym(library, "PackageInitImageMetadata"));
    Target("unrelated-library-metadata", getMetadata != nullptr);
    auto* unrelated = new CJFile(CString("unrelated-package-init-library"), reinterpret_cast<Uptr>(getMetadata()));
    auto* loader = static_cast<CJFileLoader*>(LoaderManager::GetInstance()->GetLoader());
    loader->AddLoadedFiles(unrelated);
    loader->RegisterLoadFile(unrelated->GetFileMetaAddr());
    Start([](void* argument) {
        auto& c = *static_cast<Completion*>(argument);
        Target("libinit-return", LoaderManager::GetInstance()->LibInit("package-init-main"));
        c.waiterDone.store(true, std::memory_order_release);
    }, &control);
    Target("libinit-body-started", Await(control.ownerStarted));
    if (ElfUnloadQuiescence::RetainsNativeImages()) {
        Target("unrelated-native-close", dlclose(library) == 0);
        Target("unrelated-metadata-retained", loader->GetBaseFileByMetaAddr(unrelated->GetFileMetaAddr()) == unrelated);
        control.finish.store(true, std::memory_order_release);
        WaitqueueWakeAll(&control.release, nullptr, nullptr);
        Target("retained-libinit-dependency-progress", Await(control.waiterDone));
        packageBody = nullptr;
        Target("runtime-finish", FiniCJRuntime() == E_OK);
        WaitqueueDelete(&control.release);
        return;
    }
    // A separate short native reader establishes the real loader drain point.
    // The existing testable observation does not alter the product protocol.
    auto reader = std::make_unique<ElfUnloadQuiescence::ReadScope>();
    std::atomic<bool> removed { false };
    std::thread unload([&]() {
        loader->RemoveLoadedFiles(unrelated);
        removed.store(true, std::memory_order_release);
    });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!ElfUnloadQuiescenceTest::UnloadPending() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::yield();
    }
    Target("unrelated-unload-reached-drain", ElfUnloadQuiescenceTest::UnloadPending());
    control.finish.store(true, std::memory_order_release);
    WaitqueueWakeAll(&control.release, nullptr, nullptr);
    reader.reset();
    Target("libinit-and-unrelated-unload-progress", Await(control.waiterDone));
    Target("unrelated-unload-completed", Await(removed));
    unload.join();
    Target("unrelated-library-close", dlclose(library) == 0);
    packageBody = nullptr;
    Target("runtime-finish", FiniCJRuntime() == E_OK);
    WaitqueueDelete(&control.release);
}
#endif


namespace {
void CheckTokenMisuse(bool nonOwner)
{
    int output[2];
    GC_EXPECT_EQ(pipe(output), 0);
    const pid_t child = fork();
    GC_EXPECT_TRUE(child >= 0);
    if (child == 0) {
        close(output[0]);
        (void)dup2(output[1], STDERR_FILENO);
        (void)dup2(output[1], STDOUT_FILENO);
        close(output[1]);
        Init();
        Completion c;
        if (nonOwner) {
            Start(Owner, &c);
            Target("misuse-owner-started", Await(c.ownerStarted));
            Start([](void* p) {
                auto& c = *static_cast<Completion*>(p);
                std::fprintf(stderr, "PACKAGE_INIT_MISUSE_TARGET non-owner\n");
                MCC_PackageInitComplete(c.ownerToken);
                std::_Exit(77);
            }, &c);
        } else {
            Start([](void*) {
                void* token = nullptr;
                Target("misuse-first-execute", Begin(P(), U(), 0, &token) == Code(Result::Execute));
                MCC_PackageInitComplete(token);
                void* newGeneration = nullptr;
                if (ElfUnloadQuiescence::RetainsNativeImages()) {
                    Target("completed-generation-retained", Begin(P(), U(), 0, &newGeneration) == Code(Result::Ready) &&
                           newGeneration == nullptr);
                } else {
                    static_cast<CJFileLoader*>(LoaderManager::GetInstance()->GetLoader())->RemoveLoadedFiles(image);
                    RegisterImage();
                    Target("new-generation-own-token", Begin(P(), U(), 0, &newGeneration) == Code(Result::Execute) &&
                           newGeneration != nullptr && newGeneration != token);
                }
                std::fprintf(stderr, "PACKAGE_INIT_MISUSE_TARGET duplicate\n");
                MCC_PackageInitFail(token, 1);
                std::_Exit(77);
            });
        }
        std::atomic<bool> never { false };
        (void)Await(never);
        std::_Exit(78);
    }
    close(output[1]);
    std::string transcript;
    char bytes[1024];
    ssize_t count;
    while ((count = read(output[0], bytes, sizeof(bytes))) > 0) { transcript.append(bytes, static_cast<size_t>(count)); }
    close(output[0]);
    int status = 0;
    GC_EXPECT_EQ(waitpid(child, &status, 0), child);
    const char* guard = nonOwner ? "package initializer token belongs to another logical CJThread" :
        "package initializer token is not active";
    const bool target = transcript.find("PACKAGE_INIT_MISUSE_TARGET") != std::string::npos &&
        transcript.find(guard) != std::string::npos;
    std::fprintf(stderr, "PACKAGE_INIT_TOKEN_GUARD nonOwner=%d status=%d target=%d\n", nonOwner, status, target);
    GC_EXPECT_TRUE(target);
    GC_EXPECT_TRUE(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
}
}
GC_RUNTIME_TEST(PackageInit, DuplicateTokenRejected) { CheckTokenMisuse(false); }
GC_RUNTIME_TEST(PackageInit, NonOwnerTokenRejected) { CheckTokenMisuse(true); }
GC_RUNTIME_OTHER_VM_TEST(PackageInit, LinkedAddressCacheFollowsLastMetadataOwner)
{
    using Images = ElfUnloadQuiescence;
    const Uptr temporary = reinterpret_cast<Uptr>(&metadata);
    // Both libc symbols have a single image identity and distinct addresses.
    const Uptr first = reinterpret_cast<Uptr>(dlsym(RTLD_DEFAULT, "fgetc"));
    const Uptr second = reinterpret_cast<Uptr>(dlsym(RTLD_DEFAULT, "fputs"));
    Target("two-native-entries", first != 0 && second != 0 && first != second);
    Target("native-image-starts-unlinked", !Images::IsLinkedAddress(first));
    const auto earlier = Images::LinkImage(temporary);
    const auto owner = Images::LinkImage(first);
    Target("distinct-native-images", earlier->identity != owner->identity);
    Images::UnlinkImage(temporary); // leave a free identity slot before libc
    Target("same-native-image", Images::LinkImage(second)->identity == owner->identity);
    Images::UnlinkImage(first);
    std::thread reader([&] {
        Target("remaining-native-owner", Images::IsLinkedAddress(first) && Images::IsLinkedAddress(second));
    });
    reader.join();
    Images::UnlinkImage(second);
    Target("last-unlink-revokes-cache", !Images::IsLinkedAddress(first) && !Images::IsLinkedAddress(second));
    Images::LinkImage(second);
    Target("relink-is-discoverable", Images::IsLinkedAddress(first));
    Images::UnlinkImage(second);
}

GC_RUNTIME_OTHER_VM_TEST(PackageInit, MultipleMetadataOwnersRequireExactIdentity)
{
    metadata.namedType.typeInfoName = "gc.lock:RemainingMetadataOwner";
    secondaryMetadata.namedType.typeInfoName = "gc.lock:RetiringMetadataOwner";
    Init();
    // The second metadata owner shares the executable image, with P as its
    // only canonical initializer. Q remains unambiguous in the first owner.
    secondaryMetadata.entries[0] = reinterpret_cast<Uptr>(&PackageA);
    secondaryMetadata.entries[1] = reinterpret_cast<Uptr>(&PackageA);
    auto* secondary = RegisterMetadata(secondaryMetadata, "package-init-secondary");
    auto* remainingTi = reinterpret_cast<TypeInfo*>(&metadata.namedType);
    remainingTi->TryInitMTable();
    auto* remainingTable = remainingTi->GetMTableDesc();
    Target("remaining-owner-ti-initialized", remainingTable != nullptr &&
        TypeInfoManager::GetTypeInfoManager().ContainsTypeInfo(remainingTi));
    std::atomic<bool> done { false };
    Start([](void* argument) {
        void* token = reinterpret_cast<void*>(1);
        Target("duplicate-canonical-owner-rejected", Begin(P(), U(), 0, &token) == Code(Result::Unavailable) && !token);
        Target("ambiguous-image-fallback-rejected", Begin(V(), U(), 0, &token) == Code(Result::Unavailable) && !token);
        Target("exact-owner-disambiguates-image", Begin(reinterpret_cast<const void*>(&PackageB), U(), 0,
            &token) == Code(Result::Execute));
        MCC_PackageInitComplete(token);
        static_cast<std::atomic<bool>*>(argument)->store(true, std::memory_order_release);
    }, &done);
    Target("multi-owner-completed", Await(done));
    if (ElfUnloadQuiescence::RetainsNativeImages()) {
        Target("second-metadata-owner-retained", secondary->GetImageAddressMap().retained);
    } else {
        static_cast<CJFileLoader*>(LoaderManager::GetInstance()->GetLoader())->RemoveLoadedFiles(secondary);
    }
    Target("remaining-owner-ti-retained", TypeInfoManager::GetTypeInfoManager().ContainsTypeInfo(remainingTi));
    Target("remaining-owner-table-retained", remainingTi->GetMTableDesc() == remainingTable);
    remainingTi->TryInitMTable();
    Target("remaining-image-still-linked", ElfUnloadQuiescence::IsLinkedAddress(reinterpret_cast<Uptr>(P())));
    done.store(false, std::memory_order_release);
    Start([](void* argument) {
        void* token = nullptr;
        Target("remaining-owner-state-retained", Begin(reinterpret_cast<const void*>(&PackageB), U(), 0,
            &token) == Code(Result::Ready));
        if (ElfUnloadQuiescence::RetainsNativeImages()) {
            Target("retained-ambiguity-still-rejected", Begin(P(), U(), 0, &token) == Code(Result::Unavailable) && !token);
        } else {
            Target("former-ambiguity-now-resolves", Begin(P(), U(), 0, &token) == Code(Result::Execute));
            MCC_PackageInitComplete(token);
        }
        static_cast<std::atomic<bool>*>(argument)->store(true, std::memory_order_release);
    }, &done);
    Target("remaining-owner-completed", Await(done));
    Target("runtime-finish", FiniCJRuntime() == E_OK);
}
namespace {
std::atomic<bool> managedInitBodyRan { false };
void ManagedInitBody()
{
    // This is the same entry-state invariant required by product PinArray.
    Target("libinit-body-has-managed-access", !Mutator::GetMutator()->InSaferegion());
    managedInitBodyRan.store(true, std::memory_order_release);
}
}
GC_RUNTIME_OTHER_VM_TEST(PackageInit, LibInitTransitionsNativeCallerToManagedBody)
{
    Init();
    packageBody = ManagedInitBody;
    std::atomic<bool> done { false };
    Start([](void* argument) {
        ScopedEnterSaferegion native(false);
        Target("libinit-native-caller-control", Mutator::GetMutator()->InSaferegion());
        Target("libinit-managed-entry-return", LoaderManager::GetInstance()->LibInit("package-init-main"));
        Target("libinit-restores-native-state", Mutator::GetMutator()->InSaferegion());
        static_cast<std::atomic<bool>*>(argument)->store(true, std::memory_order_release);
    }, &done);
    Target("libinit-body-actually-executed", Await(done) && managedInitBodyRan.load(std::memory_order_acquire));
    packageBody = nullptr;
    Target("runtime-finish", FiniCJRuntime() == E_OK);
}
namespace {
std::atomic<U32> failedInitBodyCalls { 0 };
void FailedManagedInitBody()
{
    failedInitBodyCalls.fetch_add(1, std::memory_order_relaxed);
    alignas(TypeInfo) static DYN_TypeInfo type {};
    type.typeInfoName = "gc.lock:RetainedInitFailure";
    auto* ti = reinterpret_cast<TypeInfo*>(&type);
    ti->SetType(TypeKind::TYPE_KIND_CLASS);
    ti->SetInstanceSize(64);
    auto* exception = MCC_NewObject(ti, 64 + TYPEINFO_PTR_SIZE);
    Target("failed-libinit-real-pending-reference", exception != nullptr);
    Mutator::GetMutator()->GetExceptionWrapper().SetExceptionRef(exception);
}
}
GC_RUNTIME_OTHER_VM_TEST(PackageInit, RetainedFailedInitializerIsNotReopened)
{
    metadata.namedType.typeInfoName = "gc.lock:RetainedFailedOwner";
    secondaryMetadata.namedType.typeInfoName = "gc.lock:RetainedIndependentOwner";
    Init();
    auto* loader = static_cast<CJFileLoader*>(LoaderManager::GetInstance()->GetLoader());
    auto* failedTi = reinterpret_cast<TypeInfo*>(&metadata.namedType);
    loader->RecordTypeInfo(failedTi);
    Target("failed-libinit-original-type-discoverable",
           loader->FindTypeInfoFromLoadedFiles("gc.lock:RetainedFailedOwner") == failedTi);
    packageBody = FailedManagedInitBody;
    std::atomic<bool> done { false };
    Start([](void* argument) {
        auto* manager = LoaderManager::GetInstance();
        Target("failed-libinit-original-body-rejected", !manager->LibInit("package-init-main"));
        Target("failed-libinit-retained-identity", image->HasLoadFailed() && image->IsRegistered());
        Target("failed-libinit-second-entry-rejected", !manager->LibInit("package-init-main"));
        Target("failed-libinit-body-not-reexecuted", failedInitBodyCalls.load(std::memory_order_relaxed) == 1);
        Target("failed-libinit-no-pending-exception-leak", !ExceptionManager::HasPendingException());
        auto* loader = static_cast<CJFileLoader*>(manager->GetLoader());
        Target("failed-libinit-type-no-longer-discoverable",
               loader->FindTypeInfoFromLoadedFiles("gc.lock:RetainedFailedOwner") == nullptr);
        secondaryMetadata.entries[0] = reinterpret_cast<Uptr>(&PackageB);
        RegisterMetadata(secondaryMetadata, "retained-independent-init");
        Target("failed-libinit-independent-metadata-owner-initializes", manager->LibInit("retained-independent-init"));
        // Both headers are in the same native executable. Successful ownership
        // of that image must not republish the failed header's metadata range.
        loader->RecordTypeInfo(reinterpret_cast<TypeInfo*>(&metadata.namedType));
        Target("failed-libinit-shared-image-does-not-republish-failed-owner",
               loader->FindTypeInfoFromLoadedFiles("gc.lock:RetainedFailedOwner") == nullptr);
        auto* independentTi = reinterpret_cast<TypeInfo*>(&secondaryMetadata.namedType);
        loader->RecordTypeInfo(independentTi);
        Target("failed-libinit-independent-type-remains-discoverable",
               loader->FindTypeInfoFromLoadedFiles("gc.lock:RetainedIndependentOwner") == independentTi);
        static_cast<std::atomic<bool>*>(argument)->store(true, std::memory_order_release);
    }, &done);
    Target("failed-libinit-consumer-completed", Await(done));
    packageBody = nullptr;
    Target("runtime-finish", FiniCJRuntime() == E_OK);
}
namespace {
std::atomic<U32> failedExtensionCalls { 0 }, healthyExtensionCalls { 0 };
void* FailedExtensionWhere(U32, TypeInfo*[])
{
    failedExtensionCalls.fetch_add(1, std::memory_order_relaxed);
    return reinterpret_cast<void*>(1);
}
void* HealthyExtensionWhere(U32, TypeInfo*[])
{
    healthyExtensionCalls.fetch_add(1, std::memory_order_relaxed);
    return reinterpret_cast<void*>(1);
}
void ConfigureExtension(Metadata& value, TypeTemplate* tt, DYN_TypeInfo* itf, void* where, TypeInfo* key)
{
    value.outerExtensionRef = offsetof(Metadata, outerExtension) - offsetof(Metadata, outerExtensionRef);
    value.outerExtension.argNum = 1;
    value.outerExtension.tt = tt;
    value.outerExtension.isInterfaceTypeInfo = 1;
    value.outerExtension.interfaceTypeInfo = itf;
    value.outerExtension.whereCondFn = where;
    auto* typeExt = reinterpret_cast<TypeExt*>(value.typeExtension);
    typeExt->ti = key;
    typeExt->size = sizeof(value.typeExtension);
}
}
GC_RUNTIME_OTHER_VM_TEST(PackageInit, FailedInitializerWithdrawsExternalExtensions)
{
    // F and H are distinct registered CJ headers in one retained native image.
    // H owns T and the interface; F supplies an external extension of T.
    secondaryMetadata.genericTemplate.name = "gc.extension:HealthyBox";
    secondaryMetadata.genericTemplate.type = TypeKind::TYPE_KIND_CLASS;
    secondaryMetadata.genericTemplate.typeArgsNum = 1;
    auto* tt = reinterpret_cast<TypeTemplate*>(&secondaryMetadata.genericTemplate);
    static DYN_TypeInfo argument {};
    argument.typeInfoName = "gc.extension:HealthyArgument";
    argument.type = TypeKind::TYPE_KIND_INT64;
    argument.instanceSize = sizeof(I64);
    argument.align = sizeof(I64);
    secondaryMetadata.namedType.typeInfoName = "gc.extension:HealthyInterface";
    secondaryMetadata.namedType.type = TypeKind::TYPE_KIND_INTERFACE;
    auto* argumentTi = reinterpret_cast<TypeInfo*>(&argument);
    auto* itf = reinterpret_cast<TypeInfo*>(&secondaryMetadata.namedType);
    ConfigureExtension(metadata, tt, &secondaryMetadata.namedType,
        reinterpret_cast<void*>(&FailedExtensionWhere), argumentTi);
    ConfigureExtension(secondaryMetadata, tt, &secondaryMetadata.namedType,
        reinterpret_cast<void*>(&HealthyExtensionWhere), itf);
    Init(); // Registers F's real OUTER_TYPE_EXTENSIONS_TABLE before LibInit.
    secondaryMetadata.entries[0] = reinterpret_cast<Uptr>(&PackageB);
    auto* healthyFile = RegisterMetadata(secondaryMetadata, "healthy-extension-owner");
    auto* loader = static_cast<CJFileLoader*>(LoaderManager::GetInstance()->GetLoader());
    Target("extension-real-typeext-registered", loader->GetTypeExt(argumentTi) ==
        reinterpret_cast<TypeExt*>(metadata.typeExtension));
    TypeInfoManager::GetTypeInfoManager().AddTypeInfo(argumentTi);
    packageBody = FailedManagedInitBody;
    std::atomic<bool> done { false };
    Start([](void* opaque) {
        auto* manager = LoaderManager::GetInstance();
        auto* loader = static_cast<CJFileLoader*>(manager->GetLoader());
        auto* tt = reinterpret_cast<TypeTemplate*>(&secondaryMetadata.genericTemplate);
        auto* arg = reinterpret_cast<TypeInfo*>(&argument);
        auto* itf = reinterpret_cast<TypeInfo*>(&secondaryMetadata.namedType);
        // An earlier selected snapshot remains valid across the failure, but
        // the next selection must not rediscover F. No storage is freed.
        unsigned selected = 0;
        loader->VisitExtensionData(itf, [&](ExtensionData* ed) {
            if (selected++ == 0) {
                Target("extension-real-libinit-failure", !manager->LibInit("package-init-main"));
            }
            Target("extension-earlier-snapshot-remains-readable", ed->GetTargetType() == tt);
            return false;
        }, tt);
        Target("extension-both-real-registrations-selected", selected == 2);
        Target("extension-healthy-owner-initializes", manager->LibInit("healthy-extension-owner"));
        TypeInfo* args[] = { arg };
        // First generic instantiation is after the failed LibInit returned.
        auto* ti = TypeInfoManager::GetTypeInfoManager().GetOrCreateTypeInfo(tt, 1, args);
        std::vector<TypeInfo*> interfaces;
        ti->GetInterfaces(interfaces); // Also exercises delayed outer resolution.
        Target("extension-healthy-callback-and-interface", healthyExtensionCalls.load() != 0 &&
            std::find(interfaces.begin(), interfaces.end(), itf) != interfaces.end());
        Target("extension-failed-callback-never-invoked", failedExtensionCalls.load() == 0);
        Target("extension-failed-typeext-withdrawn", loader->GetTypeExt(arg) == nullptr);
        Target("extension-healthy-typeext-preserved", loader->GetTypeExt(itf) ==
            reinterpret_cast<TypeExt*>(secondaryMetadata.typeExtension));
        loader->RegisterTypeExt(image);
        Target("extension-failed-typeext-cannot-reregister", loader->GetTypeExt(arg) == nullptr);
        static_cast<std::atomic<bool>*>(opaque)->store(true, std::memory_order_release);
    }, &done);
    Target("extension-consumer-completed", Await(done));
    Target("extension-resident-failed-and-healthy-headers", image->HasLoadFailed() && image->IsRegistered() &&
        !healthyFile->HasLoadFailed() && healthyFile->IsRegistered());
    packageBody = nullptr;
    Target("runtime-finish", FiniCJRuntime() == E_OK);
}
namespace {
std::string FixtureBesideExecutable(const char* name)
{
    char executable[4096] {};
    const ssize_t length = readlink("/proc/self/exe", executable, sizeof(executable) - 1);
    std::string path(executable, static_cast<size_t>(length > 0 ? length : 0));
    return path.substr(0, path.find_last_of('/') + 1) + name;
}
}
#ifdef MRT_TESTABLE_INTERNALS
// These assertions require an OS that physically unloads Cangjie images.
// Native glibc retention instead checks forbidden purge above and live metadata
// after close in ImageLifetimeControlsTypePublication and the public harness.
#if !defined(__GLIBC__) || defined(__OHOS__) || defined(__ANDROID__)
namespace {
using SlotEvent = ElfUnloadQuiescence::SlotEvent;
std::atomic<const void*> selectedSlot { nullptr };
std::atomic<bool> slotAdmitted { false }, counterAdmitted { false }, slotCounted { false };
std::atomic<bool> slotRelease { false }, slotRetired { false }, slotDrainChecked { false };
std::atomic<bool> slotDrained { false }, registryHeld { false }, registryRelease { false };
std::atomic<U64> slotDrainCount { 0 };
thread_local bool selectedReader = false, selectedWriter = false, holdRegistry = false;

void ObserveReaderSlot(SlotEvent event, const void* slot, U64 value)
{
    if (event == SlotEvent::LINKED && holdRegistry) {
        registryHeld.store(true, std::memory_order_release);
        while (!registryRelease.load(std::memory_order_acquire)) { std::this_thread::yield(); }
    }
    if (selectedReader && event == SlotEvent::ADMITTED) {
        selectedSlot.store(slot, std::memory_order_release);
        slotAdmitted.store(true, std::memory_order_release);
    }
    if (selectedReader && event == SlotEvent::COUNTER_ADMITTED) {
        counterAdmitted.store(true, std::memory_order_release);
    }
    if (slot != nullptr && slot == selectedSlot.load(std::memory_order_acquire)) {
        if (event == SlotEvent::COUNTED) { slotCounted.store(true, std::memory_order_release); }
        if (event == SlotEvent::RETIRED) { slotRetired.store(true, std::memory_order_release); }
    }
    if (selectedWriter && event == SlotEvent::DRAIN_CHECK &&
        !slotRelease.load(std::memory_order_acquire)) {
        slotDrainCount.store(value, std::memory_order_relaxed);
        slotDrainChecked.store(true, std::memory_order_release);
    }
    if (selectedWriter && event == SlotEvent::DRAINED) {
        // This point is after the actual drain wait, before loader purge.
        Target("slot-reader-release-before-purge", slotRelease.load(std::memory_order_acquire));
        slotDrained.store(true, std::memory_order_release);
    }
}

void CheckReaderSlotUnload(bool fallback)
{
    Init();
    const std::string path = FixtureBesideExecutable("libcj_package_init_fixture.so");
    void* library = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    Target("slot-image-open", library != nullptr);
    auto getMetadata = reinterpret_cast<void* (*)()>(dlsym(library, "PackageInitImageMetadata"));
    auto arm = reinterpret_cast<void (*)(void (*)())>(dlsym(library, "PackageInitImageArmUnload"));
    Target("slot-image-symbols", getMetadata && arm);
    auto* file = new CJFile(CString("slot-drain-image"), reinterpret_cast<Uptr>(getMetadata()));
    auto* loader = static_cast<CJFileLoader*>(LoaderManager::GetInstance()->GetLoader());
    loader->AddLoadedFiles(file);
    loader->RegisterLoadFile(file->GetFileMetaAddr());
    const Uptr imageAddress = file->GetFileMetaAddr();
    arm([]() {});

    ElfUnloadQuiescence::SetSlotObserverForTest(ObserveReaderSlot);
    std::thread holder;
    if (fallback) {
        holder = std::thread([]() {
            holdRegistry = true;
            ElfUnloadQuiescence::ReadScope reader;
        });
        Target("fallback-registry-actually-held", Await(registryHeld));
    }
    std::atomic<bool> ready { false }, closed { false };
    std::thread reader([&]() {
        selectedReader = true;
        {
            ElfUnloadQuiescence::ReadScope scope;
            ready.store(true, std::memory_order_release);
            while (!slotRelease.load(std::memory_order_acquire)) { std::this_thread::yield(); }
        }
        // Return through the real pthread-key destructor to retire the slot.
    });
    Target("slot-reader-ready", Await(ready));
    Target("slot-selected-real-admission", fallback ?
        (counterAdmitted.load() && !slotAdmitted.load()) :
        (slotAdmitted.load() && selectedSlot.load() != nullptr && !counterAdmitted.load()));
    if (fallback) {
        registryRelease.store(true, std::memory_order_release);
        holder.join();
    }
    std::thread closer([&]() {
        selectedWriter = true;
        Target("slot-real-dlclose", dlclose(library) == 0);
        closed.store(true, std::memory_order_release);
    });
    Target("slot-writer-reached-drain", Await(slotDrainChecked));
    // A disconnected folding arm must reach DRAINED and fail the invariant
    // there; do not release the reader to conceal the premature drain.
    if (slotDrainCount.load() == 0) {
        (void)Await(slotDrained);
        Target("slot-reader-release-before-purge", false);
    }
    Target("slot-folded-and-blocking", slotDrainCount.load() > 0 &&
        (fallback || slotCounted.load()) && !closed.load() &&
        ElfUnloadQuiescence::IsAddressInImage(imageAddress, imageAddress));
    slotRelease.store(true, std::memory_order_release);
    reader.join();
    Target("slot-close-after-reader", Await(closed));
    closer.join();
    Target("slot-count-returned-and-reopened",
        ElfUnloadQuiescenceTest::ReaderCount() == 0 && !ElfUnloadQuiescenceTest::UnloadPending());
    Target("slot-image-purged", !ElfUnloadQuiescence::IsAddressInImage(imageAddress, imageAddress));
    Target("slot-owner-retired", fallback || slotRetired.load());
    ElfUnloadQuiescence::SetSlotObserverForTest(nullptr);
    Target("runtime-finish", FiniCJRuntime() == E_OK);
}
}
GC_RUNTIME_OTHER_VM_TEST(PackageInit, SlotCountedHandoffDrainsBeforePurge)
{
    CheckReaderSlotUnload(false);
}
GC_RUNTIME_OTHER_VM_TEST(PackageInit, ContendedSlotRegistryUsesCounterDrain)
{
    CheckReaderSlotUnload(true);
}
GC_RUNTIME_OTHER_VM_TEST(PackageInit, DirectUnloadWaitsForPostUnlinkObserver)
{
    Init();
    const std::string path = FixtureBesideExecutable("libcj_package_init_fixture.so");
    void* library = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    Target("rendezvous-image-open", library != nullptr);
    auto metadata = reinterpret_cast<void* (*)()>(dlsym(library, "PackageInitImageMetadata"));
    auto arm = reinterpret_cast<void (*)(void (*)())>(dlsym(library, "PackageInitImageArmUnload"));
    Target("rendezvous-image-symbols", metadata && arm);
    auto* file = new CJFile(CString("rendezvous-image"), reinterpret_cast<Uptr>(metadata()));
    auto* loader = static_cast<CJFileLoader*>(LoaderManager::GetInstance()->GetLoader());
    loader->AddLoadedFiles(file);
    loader->RegisterLoadFile(file->GetFileMetaAddr());
    const Uptr imageAddress = file->GetFileMetaAddr();
    arm([]() {});

    std::atomic<bool> ready { false }, activate { false }, active { false }, release { false };
    std::atomic<HandshakeState*> state { nullptr };
    std::thread observer([&]() {
        Target("rendezvous-observer-attach", MRT_NewForeignCJThread());
        auto* mutator = Mutator::GetMutator();
        mutator->SetManagedContext(false);
        mutator->EnterSaferegion(false);
        state.store(&Handshake::Current(), std::memory_order_release);
        ready.store(true, std::memory_order_release);
        while (!activate.load(std::memory_order_acquire)) { std::this_thread::yield(); }
        mutator->LeaveSaferegion();
        active.store(true, std::memory_order_release);
        while (!release.load(std::memory_order_acquire)) { std::this_thread::yield(); }
        mutator->EnterSaferegion(false);
        Target("rendezvous-observer-detach", MRT_EndForeignCJThread());
    });
    Target("rendezvous-observer-ready", Await(ready));
    auto reader = std::make_unique<ElfUnloadQuiescence::ReadScope>();
    std::atomic<bool> closed { false };
    std::thread closer([&]() {
        Target("rendezvous-platform-close", dlclose(library) == 0);
        closed.store(true, std::memory_order_release);
    });
    const auto drainDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!ElfUnloadQuiescenceTest::UnloadPending() && std::chrono::steady_clock::now() < drainDeadline) {
        std::this_thread::yield();
    }
    Target("rendezvous-unlink-reached", ElfUnloadQuiescenceTest::UnloadPending());
    // The preflight has finished. Start a managed observer before releasing
    // the real metadata reader, so the post-unlink rendezvous must wait for it.
    activate.store(true, std::memory_order_release);
    Target("rendezvous-observer-active", Await(active));
    reader.reset();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!closed.load(std::memory_order_acquire) &&
           !state.load(std::memory_order_acquire)->has_operation() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::yield();
    }
    const bool rendezvousPending = state.load(std::memory_order_acquire)->has_operation();
    Target("rendezvous-before-purge", rendezvousPending && !closed.load(std::memory_order_acquire) &&
           ElfUnloadQuiescence::IsAddressInImage(imageAddress, imageAddress));
    release.store(true, std::memory_order_release);
    observer.join();
    Target("rendezvous-close-after-observer", Await(closed));
    closer.join();
    Target("rendezvous-image-purged", !ElfUnloadQuiescence::IsAddressInImage(imageAddress, imageAddress));
    Target("runtime-finish", FiniCJRuntime() == E_OK);
}
GC_RUNTIME_OTHER_VM_TEST(PackageInit, PublicUnloadDropsStwBeforePlatform)
{
    Init();
    const std::string aPath = FixtureBesideExecutable("libcj_package_init_fixture.so");
    const std::string uPath = FixtureBesideExecutable("libcj_package_init_unrelated.so");
    void* imageA = dlopen(aPath.c_str(), RTLD_NOW | RTLD_LOCAL);
    Target("b0-a-open", imageA != nullptr);
    auto getA = reinterpret_cast<void* (*)()>(dlsym(imageA, "PackageInitImageMetadata"));
    auto armA = reinterpret_cast<void (*)(void (*)())>(dlsym(imageA, "PackageInitImageArmUnload"));
    Target("b0-a-symbols", getA != nullptr && armA != nullptr);
    auto* fileA = new CJFile(CString("package-init-direct-a"), reinterpret_cast<Uptr>(getA()));
    auto* loader = static_cast<CJFileLoader*>(LoaderManager::GetInstance()->GetLoader());
    loader->AddLoadedFiles(fileA);
    loader->RegisterLoadFile(fileA->GetFileMetaAddr());
    armA([]() {});
    Target("b0-u-load", LoaderManager::GetInstance()->LoadCJLibrary(uPath.c_str()) != nullptr);
    auto getU = reinterpret_cast<void* (*)()>(
        reinterpret_cast<void*>(loader->FindSymbol(uPath.c_str(), "PackageInitImageMetadata")));
    auto armU = reinterpret_cast<void (*)(void (*)())>(
        reinterpret_cast<void*>(loader->FindSymbol(uPath.c_str(), "PackageInitImageArmUnload")));
    Target("b0-u-symbols", getU != nullptr && armU != nullptr);
    auto* fileU = new CJFile(CString("libcj_package_init_unrelated.so"), reinterpret_cast<Uptr>(getU()));
    loader->AddLoadedFiles(fileU);
    loader->RegisterLoadFile(fileU->GetFileMetaAddr());
    const Uptr uMeta = fileU->GetFileMetaAddr();
    armU([]() {});
    directEntered.store(false);
    directRelease.store(false);
    armA(HoldDirectFini);
    ArmPlatform(CJFileLoaderTest::Handle(*loader, uPath.c_str()));
    std::atomic<bool> aClosed { false };
    std::atomic<bool> uClosed { false };
    std::thread closerA([&]() {
        Target("b0-a-close", dlclose(imageA) == 0);
        aClosed.store(true, std::memory_order_release);
    });
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!directEntered.load(std::memory_order_acquire) &&
           std::chrono::steady_clock::now() < until) {
        std::this_thread::yield();
    }
    Target("b0-direct-preflight-entered", directEntered.load(std::memory_order_acquire));
    std::thread closerU([&]() {
        Target("b0-u-public-close", UnloadCJLibrary(uPath.c_str()) == E_OK);
        uClosed.store(true, std::memory_order_release);
    });
    while (!platformEntered.load(std::memory_order_acquire) &&
           std::chrono::steady_clock::now() < until) {
        std::this_thread::yield();
    }
    Target("b0-public-platform-boundary", platformEntered.load(std::memory_order_acquire));
    Target("b0-u-closing", ElfUnloadQuiescence::IsImageClosing(uMeta));
    Target("b0-public-platform-without-stw",
           !platformStw.load() &&
           !platformAdmission.load());
    platformRelease.store(true, std::memory_order_release);
    directRelease.store(true, std::memory_order_release);
    Target("b0-a-completed", Await(aClosed));
    Target("b0-u-completed", Await(uClosed));
    closerA.join();
    closerU.join();
    Target("runtime-finish", FiniCJRuntime() == E_OK);
}
GC_RUNTIME_OTHER_VM_TEST(PackageInit, PublicUnloadAllowsPendingOwnerAndIdleU)
{
    Init();
    const std::string aPath = FixtureBesideExecutable("libcj_package_init_fixture.so");
    const std::string uPath = FixtureBesideExecutable("libcj_package_init_unrelated.so");
    void* imageA = dlopen(aPath.c_str(), RTLD_NOW | RTLD_LOCAL);
    Target("b1-a-open", imageA != nullptr);
    auto getA = reinterpret_cast<void* (*)()>(dlsym(imageA, "PackageInitImageMetadata"));
    auto armA = reinterpret_cast<void (*)(void (*)())>(dlsym(imageA, "PackageInitImageArmUnload"));
    struct Context {
        Completion c;
        const void* package;
        const void* unit;
        std::atomic<bool> done { false };
        std::atomic<bool> closed { false };
        std::atomic<bool> publicDone { false };
    } context;
    context.package = dlsym(imageA, "PackageInitImagePackage");
    context.unit = dlsym(imageA, "PackageInitImageUnit");
    Target("b1-a-symbols", getA && armA && context.package && context.unit);
    auto* fileA = new CJFile(CString("package-init-direct-a"), reinterpret_cast<Uptr>(getA()));
    auto* loader = static_cast<CJFileLoader*>(LoaderManager::GetInstance()->GetLoader());
    loader->AddLoadedFiles(fileA);
    loader->RegisterLoadFile(fileA->GetFileMetaAddr());
    armA(NativeFiniNotice);
    nativeFiniEntered.store(false, std::memory_order_release);
    Target("b1-u-load", LoaderManager::GetInstance()->LoadCJLibrary(uPath.c_str()) != nullptr);
    auto getU = reinterpret_cast<void* (*)()>(
        reinterpret_cast<void*>(loader->FindSymbol(uPath.c_str(), "PackageInitImageMetadata")));
    auto armU = reinterpret_cast<void (*)(void (*)())>(
        reinterpret_cast<void*>(loader->FindSymbol(uPath.c_str(), "PackageInitImageArmUnload")));
    Target("b1-u-symbols", getU != nullptr && armU != nullptr);
    auto* fileU = new CJFile(CString("libcj_package_init_unrelated.so"), reinterpret_cast<Uptr>(getU()));
    loader->AddLoadedFiles(fileU);
    loader->RegisterLoadFile(fileU->GetFileMetaAddr());
    armU([]() {});
    Start([](void* argument) {
        auto& c = *static_cast<Context*>(argument);
        void* owner = nullptr;
        Target("b1-owner", Begin(c.package, c.unit, 0, &owner) == Code(Result::Execute));
        c.c.ownerStarted.store(true, std::memory_order_release);
        WaitqueuePark(&c.c.release, LLONG_MAX, Released, &c.c, false);
        void* dependency = nullptr;
        Target("b1-dependency", Begin(P(), V(), 0, &dependency) == Code(Result::Execute));
        MCC_PackageInitComplete(dependency);
        MCC_PackageInitComplete(owner);
        c.done.store(true, std::memory_order_release);
    }, &context);
    Target("b1-owner-started", Await(context.c.ownerStarted));
    ArmPlatform(CJFileLoaderTest::Handle(*loader, uPath.c_str()));
    std::thread closerA([&]() {
        Target("b1-a-close", dlclose(imageA) == 0);
        context.closed.store(true, std::memory_order_release);
    });
    Target("b1-a-fini", Await(nativeFiniEntered));
    std::thread closerU([&]() {
        Target("b1-u-public-close", UnloadCJLibrary(uPath.c_str()) == E_OK);
        context.publicDone.store(true, std::memory_order_release);
    });
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!platformEntered.load(std::memory_order_acquire) &&
           std::chrono::steady_clock::now() < until) {
        std::this_thread::yield();
    }
    Target("b1-public-platform-without-stw",
           platformEntered.load(std::memory_order_acquire) &&
           !platformStw.load());
    platformRelease.store(true, std::memory_order_release);
    context.c.finish.store(true, std::memory_order_release);
    WaitqueueWakeAll(&context.c.release, nullptr, nullptr);
    Target("b1-owner-done", Await(context.done));
    Target("b1-direct-close-done", Await(context.closed));
    Target("b1-public-close-done", Await(context.publicDone));
    closerA.join();
    closerU.join();
    Target("runtime-finish", FiniCJRuntime() == E_OK);
    WaitqueueDelete(&context.c.release);
}
GC_RUNTIME_OTHER_VM_TEST(PackageInit, DuplicatePublicCloseIsBusy)
{
    Init();
    const std::string uPath = FixtureBesideExecutable("libcj_package_init_unrelated.so");
    auto* loader = static_cast<CJFileLoader*>(LoaderManager::GetInstance()->GetLoader());
    Target("dup-u-load", LoaderManager::GetInstance()->LoadCJLibrary(uPath.c_str()) != nullptr);
    auto getU = reinterpret_cast<void* (*)()>(
        reinterpret_cast<void*>(loader->FindSymbol(uPath.c_str(), "PackageInitImageMetadata")));
    auto armU = reinterpret_cast<void (*)(void (*)())>(
        reinterpret_cast<void*>(loader->FindSymbol(uPath.c_str(), "PackageInitImageArmUnload")));
    Target("dup-u-symbols", getU != nullptr && armU != nullptr);
    auto* fileU = new CJFile(CString("libcj_package_init_unrelated.so"), reinterpret_cast<Uptr>(getU()));
    loader->AddLoadedFiles(fileU);
    loader->RegisterLoadFile(fileU->GetFileMetaAddr());
    armU([]() {});
    ArmPlatform(CJFileLoaderTest::Handle(*loader, uPath.c_str()));
    std::atomic<int> firstRc { 1 };
    std::atomic<int> secondRc { 0 };
    std::thread first([&]() {
        firstRc.store(UnloadCJLibrary(uPath.c_str()), std::memory_order_release);
    });
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!platformEntered.load(std::memory_order_acquire) &&
           std::chrono::steady_clock::now() < until) {
        std::this_thread::yield();
    }
    Target("dup-first-reserved", platformEntered.load(std::memory_order_acquire));
    secondRc.store(UnloadCJLibrary(uPath.c_str()), std::memory_order_release);
    Target("dup-second-busy", secondRc.load(std::memory_order_acquire) != E_OK);
    platformRelease.store(true, std::memory_order_release);
    first.join();
    Target("dup-first-ok", firstRc.load(std::memory_order_acquire) == E_OK);
    Target("runtime-finish", FiniCJRuntime() == E_OK);
}
GC_RUNTIME_OTHER_VM_TEST(PackageInit, PlatformUnloadFailureRollsBack)
{
    Init();
    const std::string uPath = FixtureBesideExecutable("libcj_package_init_unrelated.so");
    auto* loader = static_cast<CJFileLoader*>(LoaderManager::GetInstance()->GetLoader());
    Target("fail-u-load", LoaderManager::GetInstance()->LoadCJLibrary(uPath.c_str()) != nullptr);
    auto getU = reinterpret_cast<void* (*)()>(
        reinterpret_cast<void*>(loader->FindSymbol(uPath.c_str(), "PackageInitImageMetadata")));
    auto armU = reinterpret_cast<void (*)(void (*)())>(
        reinterpret_cast<void*>(loader->FindSymbol(uPath.c_str(), "PackageInitImageArmUnload")));
    Target("fail-u-symbols", getU != nullptr && armU != nullptr);
    auto* fileU = new CJFile(CString("libcj_package_init_unrelated.so"), reinterpret_cast<Uptr>(getU()));
    loader->AddLoadedFiles(fileU);
    loader->RegisterLoadFile(fileU->GetFileMetaAddr());
    armU([]() {});
    platformFail.store(true, std::memory_order_release);
    Target("fail-injected-close", UnloadCJLibrary(uPath.c_str()) != E_OK);
    Target("fail-handle-retained", CJFileLoaderTest::Handle(*loader, uPath.c_str()) != nullptr);
    Target("fail-retry-close", UnloadCJLibrary(uPath.c_str()) == E_OK);
    Target("fail-handle-cleared", CJFileLoaderTest::Handle(*loader, uPath.c_str()) == nullptr);
    Target("runtime-finish", FiniCJRuntime() == E_OK);
}
#endif
GC_TEST(PackageInit, PublicUnloadWithoutRuntimeInitFollowsNativeLifetime)
{
    const GcUnit::StackMapConfigScope saved;
    const std::string uPath = FixtureBesideExecutable("libcj_package_init_unrelated.so");
    auto* loader = static_cast<CJFileLoader*>(LoaderManager::GetInstance()->GetLoader());
    Target("uninit-load", LoaderManager::GetInstance()->LoadCJLibrary(uPath.c_str()) != nullptr);
    Target("uninit-handle-present", CJFileLoaderTest::Handle(*loader, uPath.c_str()) != nullptr);
    Target("uninit-close", UnloadCJLibrary(uPath.c_str()) == E_OK);
    if (ElfUnloadQuiescence::RetainsNativeImages()) {
        Target("uninit-handle-retained", CJFileLoaderTest::Handle(*loader, uPath.c_str()) != nullptr);
    } else {
        Target("uninit-handle-erased", CJFileLoaderTest::Handle(*loader, uPath.c_str()) == nullptr);
    }
}
// ZGC zRootsIterator.cpp:107,117 enumerates CLD roots from the loader data
// graph. The library image is loaded through the product entry
// (CjFileLoader.cpp:44 -> CJFile::RegisterFile -> CJFile::LoadLinuxCJFileMeta)
// and its own GC_ROOT_TABLE must reach the root enumeration; the object stored
// there is the product result the assertion reads.
GC_RUNTIME_OTHER_VM_TEST(PackageInit, LibraryStaticRootIsEnumerated)
{
    Init();
    const std::string path = FixtureBesideExecutable("libcj_package_init_fixture.so");
    void* library = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    Target("static-root-library-open", library != nullptr);
    auto getMetadata = reinterpret_cast<void* (*)()>(dlsym(library, "PackageInitImageMetadata"));
    auto rootSlot = reinterpret_cast<MAddress* (*)()>(dlsym(library, "PackageInitImageRootSlot"));
    auto setRoot = reinterpret_cast<void (*)(uintptr_t)>(dlsym(library, "PackageInitImageSetRoot"));
    Target("static-root-library-symbols", getMetadata != nullptr && rootSlot != nullptr && setRoot != nullptr);
    auto* file = new CJFile(CString("package-init-library"), reinterpret_cast<Uptr>(getMetadata()));
    auto* loader = static_cast<CJFileLoader*>(LoaderManager::GetInstance()->GetLoader());
    loader->AddLoadedFiles(file);
    struct StaticRootContext {
        void (*setRoot)(uintptr_t) { nullptr };
        MAddress object { 0 };
        std::atomic<bool> done { false };
    } context;
    context.setRoot = setRoot;
    // Registration happens before the object exists: only the image table can
    // make this root visible to the enumeration.
    loader->RegisterLoadFile(file->GetFileMetaAddr());
    Start([](void* argument) {
        auto& c = *static_cast<StaticRootContext*>(argument);
        alignas(TypeInfo) static unsigned char storage[sizeof(TypeInfo)] {};
        auto* type = reinterpret_cast<TypeInfo*>(storage);
        type->SetType(TypeKind::TYPE_KIND_CLASS);
        type->SetInstanceSize(64);
        c.object = reinterpret_cast<MAddress>(MCC_NewObject(type, 64 + TYPEINFO_PTR_SIZE));
        c.setRoot(static_cast<uintptr_t>(GcUnit::StoreGoodPointer(reinterpret_cast<BaseObject*>(c.object))));
        c.done.store(true, std::memory_order_release);
    }, &context);
    Target("static-root-object-published", Await(context.done) && context.object != 0);
    std::fprintf(stderr, "STATIC_ROOT_META roots_addr=%#zx roots_size=%u image_root=%#zx\n",
                 file->GetCJFileMeta().gcRootsAddr, file->GetCJFileMeta().gcRootSize,
                 reinterpret_cast<MAddress>(rootSlot()));
    size_t visited = 0;
    MAddress observed = 0;
    bool matched = false;
    LoaderManager::GetInstance()->VisitStaticRoots([&](NativeSlot& slot) {
        ++visited;
        std::fprintf(stderr, "STATIC_ROOT_SLOT slot=%#zx image_root=%#zx image_size=%zu\n",
                     reinterpret_cast<MAddress>(&slot), reinterpret_cast<MAddress>(rootSlot()), sizeof(MAddress));
        if (reinterpret_cast<MAddress>(&slot) == reinterpret_cast<MAddress>(rootSlot())) {
            matched = true;
            observed = slot.GetAddress();
        }
    });
    std::fprintf(stderr, "STATIC_ROOT_IMAGE_TARGET executed=1 visited=%zu matched=%d observed=%#zx object=%#zx\n",
                 visited, matched, observed, context.object);
    Target("static-root-enumerated", matched);
    Target("static-root-value", observed == context.object);
    // A retained native close preserves roots; physical unregister removes them.
    if (ElfUnloadQuiescence::RetainsNativeImages()) {
        Target("static-root-native-close", dlclose(library) == 0);
    } else {
        file->UnregisterFile();
    }
    matched = false;
    LoaderManager::GetInstance()->VisitStaticRoots([&](NativeSlot& slot) {
        if (reinterpret_cast<MAddress>(&slot) == reinterpret_cast<MAddress>(rootSlot())) { matched = true; }
    });
    if (ElfUnloadQuiescence::RetainsNativeImages()) {
        Target("static-root-retained-after-close", matched);
    } else {
        Target("static-root-unregistered", !matched);
        loader->RemoveLoadedFiles(file);
        Target("static-root-library-closed", dlclose(library) == 0);
    }
    Target("static-root-runtime-finish", FiniCJRuntime() == E_OK);
}
#endif
// These tests bound the catalog-held phase, not a synthetic mutex algorithm.
// The other thread runs the public type publication path; the bounded wait
// lets the old implementation unwind and join before reporting the target red.
GC_RUNTIME_OTHER_VM_TEST(PackageInit, RegistrationAllowsConcurrentTypePublication)
{
    Init();
    auto* loader = static_cast<CJFileLoader*>(LoaderManager::GetInstance()->GetLoader());
    DYN_TypeInfo type {};
    type.typeInfoName = "gc.lock:Registration";
    auto* ti = reinterpret_cast<TypeInfo*>(&type);
    std::atomic<bool> requested{false}, published{false};
    std::thread publisher([&] {
        while (!requested.load(std::memory_order_acquire)) { std::this_thread::yield(); }
        TypeInfoManager::GetTypeInfoManager().AddTypeInfo(ti);
        loader->RecordTypeInfo(ti);
        published.store(true, std::memory_order_release);
    });
    class RegisterFile final : public CJFile {
    public:
        RegisterFile(Uptr address, std::atomic<bool>& request, std::atomic<bool>& complete)
            : CJFile(CString("type-publication-main"), address), requested(request), published(complete) {}
        Uptr GetTypeInfoBase() override {
            if (!entered) {
                entered = true;
                requested.store(true, std::memory_order_release);
                progressed = Await(published);
            }
            return CJFile::GetTypeInfoBase();
        }
        bool progressed{false};
    private:
        bool entered{false};
        std::atomic<bool>& requested;
        std::atomic<bool>& published;
    };
    static Metadata local {};
    local.header.magic = CJ_METADATA_MAGIC;
    local.header.version = CJ_METADATA_VERSION_V2;
    local.header.tables[GC_FLAGS_TABLE] = {
        reinterpret_cast<Uptr>(&local.flags), reinterpret_cast<Uptr>(&local.flags) + sizeof(local.flags) };
    auto* file = new RegisterFile(reinterpret_cast<Uptr>(&local), requested, published);
    loader->AddLoadedFiles(file);
    loader->RegisterLoadFile(file->GetFileMetaAddr());
    publisher.join();
    Target("registration-concurrent-type-publication", file->progressed);
    Target("registration-published-cache", loader->FindTypeInfoFromLoadedFiles(type.typeInfoName) == ti);
    DYN_TypeInfo duplicate {};
    duplicate.typeInfoName = type.typeInfoName;
    TypeInfoManager::GetTypeInfoManager().AddTypeInfo(reinterpret_cast<TypeInfo*>(&duplicate));
    Target("registration-duplicate-canonical-uuid", type.uuid != 0 && type.uuid == duplicate.uuid);
    loader->RegisterLoadFile(file->GetFileMetaAddr());
    Target("registration-repeat-complete", file->IsRegistered());
    Target("registration-runtime-finish", FiniCJRuntime() == E_OK);
}

GC_RUNTIME_OTHER_VM_TEST(PackageInit, ExtensionCallbackAllowsConcurrentTypePublication)
{
    Init();
    auto* loader = static_cast<CJFileLoader*>(LoaderManager::GetInstance()->GetLoader());
    DYN_TypeInfo type {};
    type.typeInfoName = "gc.lock:Extension";
    auto* ti = reinterpret_cast<TypeInfo*>(&type);
    TypeInfoManager::GetTypeInfoManager().AddTypeInfo(ti);
    DYN_ExtensionData extension {};
    CJFileLoaderTest::AddExtension(*loader, image, nullptr, reinterpret_cast<ExtensionData*>(&extension));
    std::atomic<bool> requested{false}, published{false};
    std::thread publisher([&] {
        while (!requested.load(std::memory_order_acquire)) { std::this_thread::yield(); }
        loader->RecordTypeInfo(ti);
        published.store(true, std::memory_order_release);
    });
    bool reached = false, progressed = false;
    loader->VisitExtensionData(ti, [&](ExtensionData* actual) {
        reached = actual == reinterpret_cast<ExtensionData*>(&extension);
        requested.store(true, std::memory_order_release);
        progressed = Await(published);
        return false;
    }, nullptr);
    publisher.join();
    Target("extension-callback-type-publication", reached && progressed);
    Target("extension-published-cache", loader->FindTypeInfoFromLoadedFiles(type.typeInfoName) == ti);
    Target("extension-runtime-finish", FiniCJRuntime() == E_OK);
}

GC_RUNTIME_OTHER_VM_TEST(PackageInit, ImageLifetimeControlsTypePublication)
{
    Init();
    const std::string path = FixtureBesideExecutable("libcj_package_init_fixture.so");
    void* library = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    Target("publication-image-open", library != nullptr);
    auto metadata = reinterpret_cast<void* (*)()>(dlsym(library, "PackageInitImageMetadata"));
    auto namedType = reinterpret_cast<DYN_TypeInfo* (*)()>(dlsym(library, "PackageInitImageNamedType"));
    auto extension = reinterpret_cast<DYN_ExtensionData* (*)()>(dlsym(library, "PackageInitImageExtension"));
    Target("publication-image-symbols", metadata && namedType && extension);
    auto* file = new CJFile(CString("publication-image"), reinterpret_cast<Uptr>(metadata()));
    TypeInfo* ti = reinterpret_cast<TypeInfo*>(namedType());
    auto* loader = static_cast<CJFileLoader*>(LoaderManager::GetInstance()->GetLoader());
    loader->AddLoadedFiles(file);
    loader->RegisterLoadFile(file->GetFileMetaAddr());
    const Uptr address = file->GetFileMetaAddr();
    loader->RecordTypeInfo(ti);
    Target("publication-before-unlink", loader->FindTypeInfoFromLoadedFiles(ti->GetName()) == ti);
    DYN_TypeInfo early {}, late {};
    early.typeInfoName = "gc.lock:ResidentEarly";
    late.typeInfoName = "gc.lock:ResidentLate";
    auto* earlyTi = reinterpret_cast<TypeInfo*>(&early);
    auto* lateTi = reinterpret_cast<TypeInfo*>(&late);
    auto& manager = TypeInfoManager::GetTypeInfoManager();
    manager.AddTypeInfo(earlyTi);
    manager.AddTypeInfo(lateTi);
    earlyTi->TryInitMTable();
    lateTi->TryInitMTable();
    auto* ed = reinterpret_cast<ExtensionData*>(extension());
    const U32 interfaceUUID = ti->GetUUID();
    earlyTi->AddMTable(ti, ed);
    Target("publication-early-mtable", earlyTi->GetMTableDesc()->mTable.count(interfaceUUID) == 1);
    if (ElfUnloadQuiescence::RetainsNativeImages()) {
        Target("publication-native-close", dlclose(library) == 0);
        Target("publication-metadata-still-linked", loader->GetBaseFileByMetaAddr(address) == file);
        // LinkImage verified the native pin before publication. Its metadata
        // remains readable after direct close without a TLS reader token.
        ElfUnloadQuiescence::AssertReaderActive();
        Target("retained-uuid-without-reader-token", ti->GetUUIDInReadScope() == interfaceUUID);
        loader->RecordTypeInfo(ti);
        lateTi->AddMTable(ti, ed);
        Target("retained-publication-cache-valid", loader->FindTypeInfoFromLoadedFiles(ti->GetName()) == ti);
        Target("retained-publication-early-mtable-valid", earlyTi->GetMTableDesc()->mTable.count(interfaceUUID) == 1);
        Target("retained-publication-late-mtable-valid", lateTi->GetMTableDesc()->mTable.count(interfaceUUID) == 1);
        const auto publishedShape = manager.GetTypeInfoIndexShape();
        auto* publishedTable = lateTi->GetMTableDesc();
        Target("publication-runtime-finish", FiniCJRuntime() == E_OK);
        // Native finalizers can still hold the published metadata closure.
        // No managed execution or allocation is permitted after runtime Fini.
        Target("retained-published-index-after-runtime-fini",
               manager.GetTypeInfoIndexShape() == publishedShape && publishedShape.first != 0);
        Target("retained-published-mtable-after-runtime-fini",
               publishedTable->mTable.count(interfaceUUID) == 1);
        return;
    }
    auto reader = std::make_unique<ElfUnloadQuiescence::ReadScope>();
    std::thread closer([&] { loader->RemoveLoadedFiles(file); });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    bool unlinked = false;
    while (!(unlinked = loader->GetBaseFileByMetaAddr(address) == nullptr) &&
           std::chrono::steady_clock::now() < deadline) { std::this_thread::yield(); }
    // This is a pre-cut reader finishing its real publication after unlink;
    // metadata is alive until it returns, but must not re-enter the cache.
    loader->RecordTypeInfo(ti);
    const bool absent = loader->FindTypeInfoFromLoadedFiles(ti->GetName()) == nullptr;
    lateTi->AddMTable(ti, ed);
    const bool lateAbsent = lateTi->GetMTableDesc()->mTable.count(interfaceUUID) == 0;
    reader.reset();
    closer.join();
    const int closed = dlclose(library);
    const bool earlyRemoved = earlyTi->GetMTableDesc()->mTable.count(interfaceUUID) == 0;
    std::fprintf(stderr, "PUBLICATION_UNLINK cache_absent=%d late_mtable_absent=%d early_mtable_removed=%d\n",
                 absent, lateAbsent, earlyRemoved);
    Target("publication-unlink-reached", unlinked);
    Target("publication-after-unlink-rejected", absent);
    Target("publication-late-mtable-rejected", lateAbsent);
    Target("publication-purged-mtable", earlyRemoved);
    Target("publication-image-close", closed == 0);
    Target("publication-runtime-finish", FiniCJRuntime() == E_OK);
}

GC_TEST(PackageInit, UnattachedNativeUnavailable)
{
    void* token = reinterpret_cast<void*>(1);
    GC_EXPECT_EQ(Begin(P(), U(), 0, &token), Code(Result::Unavailable));
    GC_EXPECT_TRUE(token == nullptr);
}
namespace MapleRuntime {
extern "C" void MRT_LibraryOnLoadRetainedV1(uint64_t, bool, NativeImageRetainerV1);
}
GC_RUNTIME_OTHER_VM_TEST(PackageInit, ImageLocalRetentionV1)
{
    const std::string path = FixtureBesideExecutable("libcj_package_init_fixture.so");
    void* library = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    Target("v1-native-open", library != nullptr);
    auto metadata = reinterpret_cast<void* (*)()>(dlsym(library, "PackageInitImageMetadata"));
    auto retainer = reinterpret_cast<NativeImageRetainerV1>(dlsym(library, "__CJ_ImageRetainV1"));
    auto wrongInstance = reinterpret_cast<NativeImageRetainerV1>(dlsym(library, "PackageInitImageWrongInstance"));
    auto calls = reinterpret_cast<unsigned int (*)()>(dlsym(library, "PackageInitImageRetainCalls"));
    Target("v1-native-symbols", metadata && retainer && wrongInstance && calls);
    const Uptr address = reinterpret_cast<Uptr>(metadata());
    // Before positive registration: a retained map is intentionally reusable,
    // and would make these invalid callbacks irrelevant on a subsequent call.
    for (int mode = 0; mode != 2; ++mode) {
        int output[2];
        Target("v1-negative-pipe", pipe(output) == 0);
        const pid_t child = fork();
        Target("v1-negative-fork", child >= 0);
        if (child == 0) {
            close(output[0]);
            (void)dup2(output[1], STDERR_FILENO);
            close(output[1]);
            std::fprintf(stderr, "V1_REJECT_TARGET mode=%d entered\n", mode);
            MRT_LibraryOnLoadRetainedV1(address, true,
                mode == 0 ? reinterpret_cast<NativeImageRetainerV1>(&dlopen) : wrongInstance);
            std::_Exit(77);
        }
        close(output[1]);
        std::string transcript;
        char bytes[1024];
        ssize_t count;
        while ((count = read(output[0], bytes, sizeof(bytes))) > 0) { transcript.append(bytes, count); }
        close(output[0]);
        int status = 0;
        Target("v1-negative-wait", waitpid(child, &status, 0) == child);
        const char* message = mode == 0 ? "callback is not owned by metadata image" :
            "lookup resolved another image instance";
        const bool reached = transcript.find("V1_REJECT_TARGET") != std::string::npos &&
            transcript.find(message) != std::string::npos;
        std::fprintf(stderr, "V1_REJECT mode=%d raw_status=%d target=%d\n", mode, status, reached);
        Target("v1-wrong-identity-rejected", reached && WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
    }
    Init();
    MRT_LibraryOnLoadRetainedV1(address, true, retainer);
    Target("v1-both-native-lookup-and-promotion", calls() == 2);
    auto* loader = static_cast<CJFileLoader*>(LoaderManager::GetInstance()->GetLoader());
    auto* file = loader->GetBaseFileByMetaAddr(address);
    Target("v1-entry-publishes-owner", file != nullptr);
    Target("v1-native-close", dlclose(library) == 0);
    Target("v1-native-close-keeps-metadata", loader->GetBaseFileByMetaAddr(address) == file && metadata() != nullptr);
    void* reopened = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL | RTLD_NOLOAD);
    Target("v1-reopen-same-native-instance", reopened != nullptr &&
        dlsym(reopened, "__CJ_ImageRetainV1") == reinterpret_cast<void*>(retainer));
    MRT_LibraryOnLoadRetainedV1(address, true, retainer);
    Target("v1-registration-reuse-no-repin", calls() == 2 && loader->GetBaseFileByMetaAddr(address) == file);
    Target("v1-reopen-close", dlclose(reopened) == 0);
    Target("v1-runtime-finish", FiniCJRuntime() == E_OK);
}

GC_TEST(PackageInit, RetainedMetadataRejectsIndependentPurge)
{
    if (!ElfUnloadQuiescence::RetainsNativeImages()) { return; }
    int output[2];
    GC_EXPECT_EQ(pipe(output), 0);
    const pid_t child = fork();
    GC_EXPECT_TRUE(child >= 0);
    if (child == 0) {
        close(output[0]);
        (void)dup2(output[1], STDERR_FILENO);
        close(output[1]);
        std::fprintf(stderr, "PACKAGE_INIT_PURGE_TARGET entered\n");
        TypeInfoManager::GetTypeInfoManager().RemoveTypeInfosInRange(1, 1);
        std::_Exit(77);
    }
    close(output[1]);
    std::string transcript;
    char bytes[1024];
    ssize_t count;
    while ((count = read(output[0], bytes, sizeof(bytes))) > 0) { transcript.append(bytes, count); }
    close(output[0]);
    int status = 0;
    GC_EXPECT_EQ(waitpid(child, &status, 0), child);
    const bool target = transcript.find("PACKAGE_INIT_PURGE_TARGET entered") != std::string::npos &&
        transcript.find("published TypeInfo purge conflicts with process-lifetime image retention") != std::string::npos;
    std::fprintf(stderr, "PACKAGE_INIT_PURGE_GUARD status=%d target=%d\n", status, target);
    GC_EXPECT_TRUE(target);
    GC_EXPECT_TRUE(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
}
GC_TEST(PackageInit, AbortUsesNativeExit70)
{
    pid_t child = fork();
    GC_EXPECT_TRUE(child >= 0);
    if (child == 0) { MCC_PackageInitAbort(P(), U(), 0, Code(Result::Failed)); }
    int status = 0;
    GC_EXPECT_EQ(waitpid(child, &status, 0), child);
    GC_EXPECT_TRUE(WIFEXITED(status));
    GC_EXPECT_EQ(WEXITSTATUS(status), 70);
}
#endif
