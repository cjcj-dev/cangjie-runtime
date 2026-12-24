// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
#include "gc_unittest.hpp"
#include "CangjieRuntime.h"
#include "RuntimeConfig.h"
#include "Heap/z/zHeuristics.hpp"
#include "Base/Log.h"
#include "Heap/z/zHeap.hpp"
#include "Heap/z/zGlobals.hpp"
#include "Heap/z/zInitialize.hpp"
#include <sys/wait.h>
#include <sys/resource.h>
#include <sys/mman.h>
#include "SignalManager.h"
#include "Heap/z/z_globals.hpp"
#include <csignal>
#include <cstring>
#include <dlfcn.h>
#include <string>
#include <thread>
#include <unistd.h>
#include <cstdlib>
#include <cstdio>

extern "C" void CJ_MRT_CjRuntimeInit();
extern "C" void CJ_MRT_CjRuntimeInitWithConfigV1(const MapleRuntime::RuntimeConfigEntryV1*, size_t);
extern "C" int CJ_ScheduleManagerInit();

namespace {
void CheckHeap(bool embedded, const char* environment, size_t expected)
{
    using namespace MapleRuntime;
    if (environment == nullptr) {
        unsetenv("cjHeapSize");
    } else {
        setenv("cjHeapSize", environment, 1);
    }
    // Keep the configuration alive for the runtime's lifetime, as codegen does.
    static const RuntimeConfigEntryV1 entries[] = {{"cjHeapSize", "64MB"}};
    GC_EXPECT_EQ(CJ_ScheduleManagerInit(), 0);
    if (embedded) {
        CJ_MRT_CjRuntimeInitWithConfigV1(entries, 1);
    } else {
        CJ_MRT_CjRuntimeInit();
    }
    const size_t actual = ZHeuristics::max_heap_size() / 1024;
    std::printf("RUNTIME_CONFIG_HEAP actual_kib=%zu expected_kib=%zu\n", actual, expected);
    std::fflush(stdout);
    GC_EXPECT_EQ(actual, expected);
}
}

// Startup argument delivery corresponds to HotSpot threads.cpp:495, before
// heap initialization. Each case executes the real exported product entry.
GC_RUNTIME_OTHER_VM_TEST(RuntimeConfigV1, EmbeddedHeap) { CheckHeap(true, nullptr, 64 * 1024); }
GC_RUNTIME_OTHER_VM_TEST(RuntimeConfigV1, EnvironmentHeap) { CheckHeap(false, "64MB", 64 * 1024); }
GC_RUNTIME_OTHER_VM_TEST(RuntimeConfigV1, EnvironmentOverridesEmbedded) { CheckHeap(true, "128MB", 128 * 1024); }
GC_RUNTIME_OTHER_VM_TEST(RuntimeConfigV1, EmptyTableEnvironment)
{
    using namespace MapleRuntime;
    setenv("cjHeapSize", "64MB", 1);
    GC_EXPECT_EQ(CJ_ScheduleManagerInit(), 0);
    CJ_MRT_CjRuntimeInitWithConfigV1(nullptr, 0);
    const size_t actual = ZHeuristics::max_heap_size() / 1024;
    std::printf("RUNTIME_CONFIG_HEAP actual_kib=%zu expected_kib=65536\n", actual);
    GC_EXPECT_EQ(actual, 64 * 1024UL);
}

namespace {
void CheckHeapDumpPath(bool embedded, const char* environment, const char* expectedBase)
{
    using namespace MapleRuntime;
    if (environment == nullptr) {
        unsetenv("cjHeapDumpLog");
    } else {
        setenv("cjHeapDumpLog", environment, 1);
    }
    // Existing absolute directories: no temporary files or OOM trigger needed.
    static const RuntimeConfigEntryV1 entries[] = {{"cjHeapDumpLog", "/usr/"}};
    GC_EXPECT_EQ(CJ_ScheduleManagerInit(), 0);
    if (embedded) {
        CJ_MRT_CjRuntimeInitWithConfigV1(entries, 1);
    } else {
        CJ_MRT_CjRuntimeInit();
    }
    CString actual;
    Logger::GetLogPath("cjHeapDumpLog", actual);
    const std::string expected = std::string(expectedBase) + "." + std::to_string(getpid());
    std::printf("RUNTIME_CONFIG_HEAP_DUMP_PATH actual=%s expected=%s\n", actual.Str(), expected.c_str());
    std::fflush(stdout);
    GC_EXPECT_EQ(std::strcmp(actual.Str(), expected.c_str()), 0);
}
}

// HotSpot heapDumper.cpp:2994 consumes the configured path. Exercise the real
// product path consumer after startup; path parsing and validation stay intact.
GC_RUNTIME_OTHER_VM_TEST(RuntimeConfigV1, EmbeddedHeapDumpPath)
{
    CheckHeapDumpPath(true, nullptr, "/usr");
}
GC_RUNTIME_OTHER_VM_TEST(RuntimeConfigV1, EnvironmentHeapDumpPath)
{
    CheckHeapDumpPath(false, "/usr/", "/usr");
}
GC_RUNTIME_OTHER_VM_TEST(RuntimeConfigV1, EnvironmentOverridesEmbeddedHeapDumpPath)
{
    CheckHeapDumpPath(true, "/var/", "/var");
}

// Cangjie upstream Base/CString.cpp:394-423; GC sizing remains ZGC-shaped.
// Observe the maximum produced by the exported managed runtime entry, not a
// separately compiled parser. Each registered case runs in a fresh process.
namespace {
void CheckMaximumBytes(const char* input, size_t expected)
{
    using namespace MapleRuntime;
    setenv("cjHeapSize", input, 1);
    setenv("cjProcessorNum", "1", 1);
    setenv("cjConcGCThreads", "2", 1);
    unsetenv("cjSoftMaxHeapSize");
    GC_EXPECT_EQ(CJ_ScheduleManagerInit(), 0);
    CJ_MRT_CjRuntimeInit();
    const size_t actual = ZHeuristics::max_heap_size();
    const size_t capacity = Heap::GetHeap().GetMaxCapacity();
    const size_t expectedCapacity = (expected + ZGranuleSize - 1) / ZGranuleSize * ZGranuleSize;
    std::fprintf(stderr, "MAX_BYTES_ASSERT input=%s actual=%zu expected=%zu capacity=%zu expected_capacity=%zu\n",
                 input, actual, expectedCapacity, capacity, expectedCapacity);
    GC_EXPECT_EQ(actual, expectedCapacity);
    GC_EXPECT_EQ(capacity, expectedCapacity);
}
void CheckMaximumRejected(const char* input, const char* diagnostic = "Invalid cjHeapSize")
{
    int output[2];
    GC_EXPECT_EQ(pipe(output), 0);
    pid_t child = fork();
    GC_EXPECT_TRUE(child >= 0);
    if (child == 0) {
        close(output[0]);
        if (dup2(output[1], STDERR_FILENO) < 0) _exit(126);
        close(output[1]);
        signal(SIGABRT, SIG_DFL);
        setenv("cjHeapSize", input, 1);
        setenv("cjProcessorNum", "1", 1);
        setenv("cjConcGCThreads", "2", 1);
        unsetenv("cjSoftMaxHeapSize");
        CJ_ScheduleManagerInit();
        CJ_MRT_CjRuntimeInit();
        _exit(0);
    }
    close(output[1]);
    std::string transcript;
    char buffer[512];
    ssize_t count;
    while ((count = read(output[0], buffer, sizeof(buffer))) > 0) transcript.append(buffer, count);
    close(output[0]);
    int status = 0;
    GC_EXPECT_EQ(waitpid(child, &status, 0), child);
    const bool rejected = WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT;
    const bool diagnosed = transcript.find(diagnostic) != std::string::npos;
    std::fprintf(stderr, "MAX_REJECT_ASSERT input=%s status=%d rejected=%d diagnosed=%d\n%s",
                 input, status, rejected, diagnosed, transcript.c_str());
    GC_EXPECT_TRUE(rejected && diagnosed);
}
}
GC_RUNTIME_OTHER_VM_TEST(MaxHeapSize, LeadingZeroEight) { CheckMaximumRejected("08MB"); }
GC_RUNTIME_OTHER_VM_TEST(MaxHeapSize, LeadingZeroDecimal) { CheckMaximumBytes("040MB", 32UL * 1024 * 1024); }
GC_RUNTIME_OTHER_VM_TEST(MaxHeapSize, SingleUnit) { CheckMaximumBytes("64MB", 64UL * 1024 * 1024); }
GC_RUNTIME_OTHER_VM_TEST(MaxHeapSize, Hexadecimal) { CheckMaximumRejected("0x40MB"); }
GC_RUNTIME_OTHER_VM_TEST(MaxHeapSize, ExactBytes) { CheckMaximumRejected("67108865"); }
GC_RUNTIME_OTHER_VM_TEST(MaxHeapSize, LowercaseUnit) { CheckMaximumBytes("65537kB", 65537UL * 1024); }
GC_RUNTIME_OTHER_VM_TEST(MaxHeapSize, TwoCharacterUnit) { CheckMaximumBytes("64MB", 64UL * 1024 * 1024); }
GC_RUNTIME_OTHER_VM_TEST(MaxHeapSize, InteriorWhitespace) { CheckMaximumBytes("6 4MB", 64UL * 1024 * 1024); }
GC_RUNTIME_OTHER_VM_TEST(MaxHeapSize, LeadingWhitespace) { CheckMaximumBytes(" 64MB", 64UL * 1024 * 1024); }
GC_RUNTIME_OTHER_VM_TEST(MaxHeapSize, TrailingWhitespace) { CheckMaximumBytes("64MB ", 64UL * 1024 * 1024); }
GC_RUNTIME_OTHER_VM_TEST(MaxHeapSize, NumberOverflow) { CheckMaximumRejected("18446744073709551616KB"); }
GC_RUNTIME_OTHER_VM_TEST(MaxHeapSize, UnitOverflow) { CheckMaximumRejected("18014398509481984KB"); }
GC_RUNTIME_OTHER_VM_TEST(MaxHeapSize, Negative) { CheckMaximumRejected("-64MB"); }
GC_RUNTIME_OTHER_VM_TEST(MaxHeapSize, Zero) { CheckMaximumRejected("0"); }

GC_RUNTIME_OTHER_VM_TEST(MaxHeapSize, ApiKilobytes)
{
    using namespace MapleRuntime;
    unsetenv("cjHeapSize");
    unsetenv("cjSoftMaxHeapSize");
    RuntimeParam params{};
    params.heapParam.heapSize = 65537;
    params.coParam.processorNum = 1;
    params.gcParam.concGCThreads = 2;
    params.gcParam.concGCThreadsSet = true;
    GC_EXPECT_EQ(InitCJRuntime(&params), E_OK);
    const size_t actual = ZHeuristics::max_heap_size();
    const size_t capacity = Heap::GetHeap().GetMaxCapacity();
    std::fprintf(stderr, "MAX_API_ASSERT actual=%zu expected=%zu capacity=%zu\n", actual, 66UL * 1024 * 1024, capacity);
    GC_EXPECT_EQ(actual, 66UL * 1024 * 1024);
    GC_EXPECT_EQ(capacity, 66UL * 1024 * 1024);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}
GC_RUNTIME_OTHER_VM_TEST(MaxHeapSize, ApiEnvironmentBytes)
{
    using namespace MapleRuntime;
    setenv("cjHeapSize", "65537KB", 1);
    unsetenv("cjSoftMaxHeapSize");
    RuntimeParam params{};
    params.heapParam.heapSize = 128 * 1024;
    params.coParam.processorNum = 1;
    params.gcParam.concGCThreads = 2;
    params.gcParam.concGCThreadsSet = true;
    GC_EXPECT_EQ(InitCJRuntime(&params), E_OK);
    const size_t actual = ZHeuristics::max_heap_size();
    const size_t capacity = Heap::GetHeap().GetMaxCapacity();
    std::fprintf(stderr, "MAX_API_ENV_ASSERT actual=%zu expected=69206016 capacity=%zu\n", actual, capacity);
    GC_EXPECT_EQ(actual, 66UL * 1024 * 1024);
    GC_EXPECT_EQ(capacity, 66UL * 1024 * 1024);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_RUNTIME_OTHER_VM_TEST(MaxHeapSize, TooSmall) { CheckMaximumRejected("1MB"); }
GC_RUNTIME_OTHER_VM_TEST(MaxHeapSize, AlignmentOverflow) { CheckMaximumRejected("18014398509481983KB", "maximum heap alignment overflows bytes"); }
GC_RUNTIME_OTHER_VM_TEST(MaxHeapSize, Minimum) { CheckMaximumBytes("2MB", 2UL * 1024 * 1024); }

GC_RUNTIME_OTHER_VM_TEST(MaxHeapSize, ApiMinimum)
{
    using namespace MapleRuntime;
    unsetenv("cjHeapSize");
    unsetenv("cjSoftMaxHeapSize");
    RuntimeParam params{};
    params.heapParam.heapSize = 2 * 1024;
    params.coParam.processorNum = 1;
    params.gcParam.concGCThreads = 2;
    params.gcParam.concGCThreadsSet = true;
    const auto rc = InitCJRuntime(&params);
    std::fprintf(stderr, "MAX_API_MINIMUM_ASSERT rc=%d expected=%d\n", rc, E_OK);
    GC_EXPECT_EQ(rc, E_OK);
    GC_EXPECT_EQ(ZHeuristics::max_heap_size(), 2UL * 1024 * 1024);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}
GC_RUNTIME_OTHER_VM_TEST(MaxHeapSize, ApiTooSmall)
{
    using namespace MapleRuntime;
    unsetenv("cjHeapSize");
    RuntimeParam params{};
    params.heapParam.heapSize = 1024;
    const auto rc = InitCJRuntime(&params);
    std::fprintf(stderr, "MAX_API_SMALL_ASSERT rc=%d expected=%d\n", rc, E_ARGS);
    GC_EXPECT_EQ(rc, E_ARGS);
}
GC_RUNTIME_OTHER_VM_TEST(MaxHeapSize, ApiOverflow)
{
    using namespace MapleRuntime;
    unsetenv("cjHeapSize");
    RuntimeParam params{};
    params.heapParam.heapSize = SIZE_MAX;
    const auto rc = InitCJRuntime(&params);
    std::fprintf(stderr, "MAX_API_OVERFLOW_ASSERT rc=%d expected=%d\n", rc, E_ARGS);
    GC_EXPECT_EQ(rc, E_ARGS);
}
GC_RUNTIME_OTHER_VM_TEST(MaxHeapSize, EnvironmentOverridesApiOverflow)
{
    using namespace MapleRuntime;
    setenv("cjHeapSize", "64MB", 1);
    unsetenv("cjSoftMaxHeapSize");
    RuntimeParam params{};
    params.heapParam.heapSize = SIZE_MAX;
    params.coParam.processorNum = 1;
    params.gcParam.concGCThreads = 2;
    params.gcParam.concGCThreadsSet = true;
    const auto rc = InitCJRuntime(&params);
    std::fprintf(stderr, "MAX_API_SOURCE_ASSERT rc=%d expected=%d\n", rc, E_OK);
    GC_EXPECT_EQ(rc, E_OK);
    GC_EXPECT_EQ(ZHeuristics::max_heap_size(), 64UL * 1024 * 1024);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

namespace {
// Cangjie upstream CString.cpp:394-423: case-insensitive kb/mb/gb, in KB.
// Exercise the API entry and observe the actual heap consumer after startup.
void CheckOfficialHeapUnit(const char* input, size_t expected, bool soft)
{
    using namespace MapleRuntime;
    unsetenv("cjHeapSize");
    unsetenv("cjSoftMaxHeapSize");
    setenv(soft ? "cjSoftMaxHeapSize" : "cjHeapSize", input, 1);
    RuntimeParam params{};
    params.heapParam.heapSize = 32UL * 1024 * 1024;
    params.coParam.processorNum = 1;
    params.gcParam.concGCThreads = 2;
    params.gcParam.concGCThreadsSet = true;
    const auto rc = InitCJRuntime(&params);
    const auto expectedRc = expected == 0 ? E_ARGS : E_OK;
    std::fprintf(stderr, "OFFICIAL_UNIT_ACCEPT input=%s soft=%d actual=%d expected=%d\n",
                 input, soft, rc, expectedRc);
    GC_EXPECT_EQ(rc, expectedRc);
    if (rc == E_OK) {
        const size_t actual = soft ? Heap::GetHeap().soft_max_capacity() : Heap::GetHeap().GetMaxCapacity();
        std::fprintf(stderr, "OFFICIAL_UNIT_CAPACITY input=%s soft=%d actual=%zu expected=%zu\n",
                     input, soft, actual, expected);
        GC_EXPECT_EQ(actual, expected);
        GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
    }
}
}
#define OFFICIAL_HEAP_UNIT(id, input, bytes) \
    GC_RUNTIME_OTHER_VM_TEST(OfficialHeapUnit, Hard##id) { CheckOfficialHeapUnit(input, bytes, false); } \
    GC_RUNTIME_OTHER_VM_TEST(OfficialHeapUnit, Soft##id) { CheckOfficialHeapUnit(input, bytes, true); }
OFFICIAL_HEAP_UNIT(GB, "20GB", 20UL * 1024 * 1024 * 1024)
OFFICIAL_HEAP_UNIT(MB, "32768MB", 32UL * 1024 * 1024 * 1024)
OFFICIAL_HEAP_UNIT(kb, "20480kb", 20UL * 1024 * 1024)
OFFICIAL_HEAP_UNIT(Invalid, "20XB", 0)
OFFICIAL_HEAP_UNIT(MixedCase, "20mB", 20UL * 1024 * 1024)
OFFICIAL_HEAP_UNIT(SingleLetter, "20M", 0)
#undef OFFICIAL_HEAP_UNIT

// ZGC zCollectedHeap.cpp:80-92: a failed backing constructor propagates
// through the heap state to the initialization owner, before GC starts.
namespace {
enum class InitFailure { Backing, Virtual, Prime };
void CheckInitializationFailure(InitFailure failure)
{
    int output[2];
    GC_EXPECT_EQ(pipe(output), 0);
    const pid_t child = fork();
    GC_EXPECT_TRUE(child >= 0);
    if (child == 0) {
        close(output[0]);
        dup2(output[1], STDERR_FILENO);
        dup2(output[1], STDOUT_FILENO);
        close(output[1]);
        // /dev/null is a file, so it cannot supply a heap backing directory.
        if (failure == InitFailure::Backing) { setenv("cjAllocateHeapAt", "/dev/null", 1); }
        else { unsetenv("cjAllocateHeapAt"); }
        setenv("cjHeapSize", failure == InitFailure::Virtual ? "8GB" : "64MB", 1);
        if (CJ_ScheduleManagerInit() != 0) { _exit(91); }
        if (failure == InitFailure::Virtual) {
            // Keep runtime worker arenas out of this reservation-failure case.
            setenv("cjParallelGCThreads", "1", 1);
            // Constrain the 8 GB heap reservation below its required capacity.
            const rlimit limit{4ULL << 30, 4ULL << 30};
            if (setrlimit(RLIMIT_AS, &limit) != 0) { _exit(93); }
        }
#if defined(MRT_TESTABLE_INTERNALS)
        if (failure == InitFailure::Prime) { MapleRuntime::ZFailLargerCommits = 1; }
#endif
        CJ_MRT_CjRuntimeInit();
        _exit(92);
    }
    close(output[1]);
    std::string diagnostic;
    char chunk[1024];
    for (ssize_t count; (count = read(output[0], chunk, sizeof(chunk))) > 0;) {
        diagnostic.append(chunk, static_cast<size_t>(count));
    }
    close(output[0]);
    int status = 0;
    GC_EXPECT_EQ(waitpid(child, &status, 0), child);
    const size_t ownerPosition = diagnostic.find("Check failed: ZCollectedHeap::heap()->initialize()");
    const bool ownerRejected = ownerPosition != std::string::npos;
    // Match the owner's fatal diagnostic after its failed admission, not the
    // backing producer's earlier log. Disconnecting first-error storage must
    // fail this assertion even if that earlier log still contains the text.
    const char* expected = failure == InitFailure::Backing ? "Failed to create heap backing file" :
        failure == InitFailure::Virtual ? "Failed to reserve" : "Failed to allocate initial heap";
    const bool originalError = ownerRejected &&
        diagnostic.find(expected, ownerPosition) != std::string::npos;
    // Print before the combined target assertion: a wrong earlier failure
    // must never conceal whether the owner consumed the construction result.
    std::fprintf(stderr, "INIT1310_TARGET owner_rejected=%d original_error=%d status=%d\n%s",
                 ownerRejected, originalError, status, diagnostic.c_str());
    GC_EXPECT_TRUE(ownerRejected && originalError && WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
}

} // namespace

GC_RUNTIME_OTHER_VM_TEST(Lifecycle1310, BackingFailureReachesInitializationOwner)
{
    CheckInitializationFailure(InitFailure::Backing);
}

GC_RUNTIME_OTHER_VM_TEST(Lifecycle1310, VirtualFailureReachesInitializationOwner)
{
    CheckInitializationFailure(InitFailure::Virtual);
}

#if defined(MRT_TESTABLE_INTERNALS)
GC_RUNTIME_OTHER_VM_TEST(Lifecycle1310, PrimeFailureReachesInitializationOwner)
{
    CheckInitializationFailure(InitFailure::Prime);
}
#endif

namespace {
void CheckInitializationFinished(bool lateError)
{
    using namespace MapleRuntime;
    int output[2];
    GC_EXPECT_EQ(pipe(output), 0);
    const pid_t child = fork();
    GC_EXPECT_TRUE(child >= 0);
    if (child == 0) {
        close(output[0]);
        dup2(output[1], STDERR_FILENO);
        dup2(output[1], STDOUT_FILENO);
        close(output[1]);
        unsetenv("cjAllocateHeapAt");
        setenv("cjHeapSize", "64MB", 1);
        if (CJ_ScheduleManagerInit() != 0) { _exit(91); }
        CJ_MRT_CjRuntimeInit();
        std::fprintf(stderr, "INIT1310_PRODUCT_INITIALIZED\n");
        if (lateError) { ZInitialize::error("late initialization error"); }
        else { ZInitialize::finish(); }
        _exit(92);
    }
    close(output[1]);
    std::string diagnostic;
    char chunk[1024];
    for (ssize_t count; (count = read(output[0], chunk, sizeof(chunk))) > 0;) {
        diagnostic.append(chunk, static_cast<size_t>(count));
    }
    close(output[0]);
    int status = 0;
    GC_EXPECT_EQ(waitpid(child, &status, 0), child);
    const bool initialized = diagnostic.find("INIT1310_PRODUCT_INITIALIZED") != std::string::npos;
    const char* expected = lateError ? "Only register errors during initialization" : "Only finish initialization once";
    const bool rejected = diagnostic.find(expected) != std::string::npos;
    std::fprintf(stderr, "INIT1310_FINISH_TARGET initialized=%d rejected=%d late_error=%d status=%d\n%s",
                 initialized, rejected, lateError, status, diagnostic.c_str());
    GC_EXPECT_TRUE(initialized && rejected && WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
}
}

GC_RUNTIME_OTHER_VM_TEST(Lifecycle1310, OwnerFinishesInitializationOnce)
{
    CheckInitializationFinished(false);
}

GC_RUNTIME_OTHER_VM_TEST(Lifecycle1310, FinishedOwnerRejectsLateError)
{
    CheckInitializationFinished(true);
}

#if defined(__linux__) && !defined(__OHOS__) && !defined(__ANDROID__)
namespace {
thread_local bool enforceDisabledStackSize = false;
thread_local unsigned disabledStackRestores = 0;
}

// Emulate the Darwin libc size check for disabled restore requests on Linux.
extern "C" int sigaltstack(const stack_t* next, stack_t* previous) noexcept
{
    static const auto realSigaltstack = reinterpret_cast<decltype(&sigaltstack)>(dlsym(RTLD_NEXT, "sigaltstack"));
    if (realSigaltstack == nullptr) {
        errno = ENOSYS;
        return -1;
    }
    if (enforceDisabledStackSize && next != nullptr && (next->ss_flags & SS_DISABLE) != 0) {
        ++disabledStackRestores;
        if (next->ss_size < static_cast<size_t>(MINSIGSTKSZ)) {
            errno = ENOMEM;
            return -1;
        }
    }
    return realSigaltstack(next, previous);
}

GC_RUNTIME_OTHER_VM_TEST(SignalManager, NormalizesDisabledAltStack)
{
    char unused = 0;
    stack_t disabled{};
    disabled.ss_flags = SS_DISABLE;
    stack_t withStrayFields = disabled;
    withStrayFields.ss_sp = &unused;
    withStrayFields.ss_flags |= SS_ONSTACK;
    enforceDisabledStackSize = true;
    for (const stack_t& saved : {disabled, withStrayFields}) {
        const stack_t restore = MapleRuntime::SignalManager::NormalizeRestoreAltStack(saved);
        GC_EXPECT_TRUE(restore.ss_sp == nullptr);
        GC_EXPECT_EQ(restore.ss_flags, SS_DISABLE);
        GC_EXPECT_TRUE(restore.ss_size >= static_cast<size_t>(MINSIGSTKSZ));
        GC_EXPECT_EQ(sigaltstack(&restore, nullptr), 0);
    }
    enforceDisabledStackSize = false;
}

GC_RUNTIME_OTHER_VM_TEST(SignalManager, RestoresDisabledAltStack)
{
    stack_t before{};
    GC_EXPECT_EQ(sigaltstack(nullptr, &before), 0);
    GC_EXPECT_EQ(before.ss_flags, SS_DISABLE);
    GC_EXPECT_EQ(before.ss_size, 0U);

    MapleRuntime::SignalManager signals;
    signals.Init(false);
    stack_t installed{};
    GC_EXPECT_EQ(sigaltstack(nullptr, &installed), 0);
    GC_EXPECT_EQ(installed.ss_flags, 0);
    GC_EXPECT_TRUE(installed.ss_sp != nullptr);

    enforceDisabledStackSize = true;
    signals.Fini();
    enforceDisabledStackSize = false;
    GC_EXPECT_EQ(disabledStackRestores, 1U);
    stack_t restored{};
    GC_EXPECT_EQ(sigaltstack(nullptr, &restored), 0);
    GC_EXPECT_EQ(restored.ss_flags, SS_DISABLE);
}

GC_RUNTIME_OTHER_VM_TEST(SignalManager, GuardStackRestoresPriorAltStackAndUnmaps)
{
    const size_t bytes = SIGSTKSZ;
    stack_t prior{};
    prior.ss_sp = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    GC_EXPECT_TRUE(prior.ss_sp != MAP_FAILED);
    prior.ss_size = bytes;
    const stack_t enabled = MapleRuntime::SignalManager::NormalizeRestoreAltStack(prior);
    GC_EXPECT_TRUE(enabled.ss_sp == prior.ss_sp);
    GC_EXPECT_EQ(enabled.ss_size, prior.ss_size);
    GC_EXPECT_EQ(enabled.ss_flags, prior.ss_flags);
    stack_t saved{};
    GC_EXPECT_EQ(sigaltstack(&prior, &saved), 0);
    MapleRuntime::SignalManager signals;
    signals.Init(false);
    signals.Init(true);
    stack_t installed{};
    GC_EXPECT_EQ(sigaltstack(nullptr, &installed), 0);
    GC_EXPECT_TRUE(installed.ss_sp != prior.ss_sp && !(installed.ss_flags & SS_DISABLE));
    GC_EXPECT_TRUE(installed.ss_size >= static_cast<size_t>(MINSIGSTKSZ));
    unsigned char resident;
    const size_t page = MapleRuntime::MRT_PAGE_SIZE;
    GC_EXPECT_EQ(mincore(installed.ss_sp, page, &resident), 0);
    signals.Fini();
    stack_t restored{};
    GC_EXPECT_EQ(sigaltstack(nullptr, &restored), 0);
    GC_EXPECT_TRUE(restored.ss_sp == prior.ss_sp && restored.ss_size == bytes);
    GC_EXPECT_EQ(restored.ss_flags, prior.ss_flags);
    GC_EXPECT_EQ(mincore(installed.ss_sp, page, &resident), -1);
    GC_EXPECT_EQ(errno, ENOMEM);
    const stack_t restore = MapleRuntime::SignalManager::NormalizeRestoreAltStack(saved);
    GC_EXPECT_EQ(sigaltstack(&restore, nullptr), 0);
    GC_EXPECT_EQ(munmap(prior.ss_sp, bytes), 0);
}

GC_RUNTIME_OTHER_VM_TEST(SignalManager, ThreadAltStackIsReleasedAtThreadExit)
{
    stack_t installed{};
    stack_t repeated{};
    std::thread carrier([&installed, &repeated] {
        MapleRuntime::SignalManager::InstallThreadAltStack();
        (void)sigaltstack(nullptr, &installed);
        MapleRuntime::SignalManager::InstallThreadAltStack();
        (void)sigaltstack(nullptr, &repeated);
    });
    carrier.join();
    GC_EXPECT_TRUE(installed.ss_sp != nullptr);
    GC_EXPECT_EQ(installed.ss_flags, 0);
    GC_EXPECT_TRUE(repeated.ss_sp == installed.ss_sp);
    unsigned char resident;
    GC_EXPECT_EQ(mincore(installed.ss_sp, MapleRuntime::MRT_PAGE_SIZE, &resident), -1);
    GC_EXPECT_EQ(errno, ENOMEM);
}
#endif
