// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include "SignalManager.h"
#if defined(CJCJ_SELFHOST_SCHED)
#include "Signal/SignalStack.h"
#endif

#include <algorithm>
#include <atomic>
#include <dlfcn.h>
#include <unistd.h>

#include <sys/mman.h>

#include "Base/GcLog.h"
#include "Base/Log.h"
#include "Base/LogFile.h"
#include "Base/SysCall.h"
#include "Common/Runtime.h"
#include "Concurrency/ConcurrencyModel.h"
#include "Heap/z/zMark.hpp"
#include "Heap/z/zHeap.hpp"
#include "Heap/z/zGeneration.hpp"
#include "LoaderManager.h"
#include "Mutator/Mutator.h"
#include "Mutator/MutatorManager.h"
#include "Signal/SignalUtils.h"
#include "Inspector/CjHeapData.h"
#include "Heap/z/zDriver.hpp"
#include "Common/ScopedObjectAccess.h"
#include "securec.h"
namespace MapleRuntime {

namespace {
// sigaltstack is per pthread. Shutdown can run on a different pthread, in
// which case the installing thread retains its mapping until its own exit.
class SignalAltStack {
public:
    void install(size_t size)
    {
        release();
        stack_t stack{};
        stack.ss_sp = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        CHECK_DETAIL(stack.ss_sp != MAP_FAILED, "mmap signal stack failed: %d", errno);
        stack.ss_size = size;
        CHECK_SIGNAL_CALL(sigaltstack, (&stack, &previous), "install signal stack");
        mapping = stack;
    }

    bool installed() const { return mapping.ss_sp != nullptr; }

    void release()
    {
        if (mapping.ss_sp == nullptr) { return; }
        stack_t active{};
        CHECK_SIGNAL_CALL(sigaltstack, (nullptr, &active), "query signal stack");
        if (active.ss_sp == mapping.ss_sp && (active.ss_flags & SS_DISABLE) == 0) {
            const stack_t restore = SignalManager::NormalizeRestoreAltStack(previous);
            CHECK_SIGNAL_CALL(sigaltstack, (&restore, nullptr), "restore signal stack");
        }
        CHECK_DETAIL(munmap(mapping.ss_sp, mapping.ss_size) == 0, "munmap signal stack failed: %d", errno);
        mapping = {};
    }

    ~SignalAltStack() { release(); }

private:
    stack_t mapping{};
    stack_t previous{};
};
thread_local SignalAltStack signalAltStack;

size_t AltStackSize(bool stackGuardCheck)
{
    size_t size = 4 * SIGSTKSZ;
#if !defined(__OHOS__) && !defined(__ANDROID__) && !defined(__IOS__)
    if (stackGuardCheck) {
        size = std::max(AlignUp(static_cast<size_t>(MINSIGSTKSZ), MRT_PAGE_SIZE), 16 * MRT_PAGE_SIZE);
    }
#endif
    return size;
}

// AS-safe stderr write for signal-handler diagnostic path only.
void WriteSigDiag(const char* buf, size_t len)
{
    if (buf == nullptr || len == 0) {
        return;
    }
    (void)write(STDERR_FILENO, buf, len);
}

// Fold free-text phase names into one key=value token (same rule as GcLog::Phase).
void FoldToken(const char* in, char* out, size_t outCap)
{
    if (out == nullptr || outCap == 0) {
        return;
    }
    if (in == nullptr) {
        out[0] = '\0';
        return;
    }
    size_t i = 0;
    for (; i + 1 < outCap && in[i] != '\0'; ++i) {
        char c = in[i];
        bool keep = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' ||
                    c == '_' || c == '-';
        out[i] = keep ? c : '_';
    }
    out[i] = '\0';
}

// Basename of a path without allocating (scan from the end).
const char* PathBase(const char* path)
{
    if (path == nullptr || path[0] == '\0') {
        return "unknown";
    }
    const char* base = path;
    for (const char* p = path; *p != '\0'; ++p) {
        if (*p == '/') {
            base = p + 1;
        }
    }
    return base[0] == '\0' ? "unknown" : base;
}

// Probe-read up to nBytes at pc into out hex string "aabbcc...". On failure writes "unreadable".
// Only attempted when dladdr already resolved the PC (page is likely mapped). No heap, no lock.
void FormatInsnHex(uintptr_t pc, char* out, size_t outCap, size_t nBytes)
{
    if (out == nullptr || outCap < 12) {
        return;
    }
    if (pc == 0 || nBytes == 0) {
        (void)sprintf_s(out, outCap, "none");
        return;
    }
    // Cap to what fits as hex in outCap (2 chars/byte + NUL).
    size_t maxBytes = (outCap - 1) / 2;
    if (nBytes > maxBytes) {
        nBytes = maxBytes;
    }
    if (nBytes > 16) {
        nBytes = 16;
    }
    const unsigned char* p = reinterpret_cast<const unsigned char*>(pc);
    // Best-effort: if the page was unmapped this may re-fault. Callers only invoke after
    // dladdr success so the text mapping is typically still present. Nested SEGV is
    // accepted as "diagnostic path re-fault" rather than inventing a non-AS-safe probe.
    size_t pos = 0;
    for (size_t i = 0; i < nBytes; ++i) {
        int n = sprintf_s(out + pos, outCap - pos, "%02x", static_cast<unsigned>(p[i]));
        if (n < 0) {
            (void)sprintf_s(out, outCap, "unreadable");
            return;
        }
        pos += static_cast<size_t>(n);
    }
    out[pos] = '\0';
}

// Emit machine-readable crash signature (GcLog schema v=3 rec=crash). Independent of
// MRT_GC_LOG so a crash before GcLog init still emits. Uses only stack + write(2).
void EmitCrashRec(int sig, const siginfo_t* info, void* context, uintptr_t sigPc, uintptr_t sigRbp)
{
    int siCode = (info != nullptr) ? info->si_code : 0;
    const void* siAddr = (info != nullptr) ? info->si_addr : nullptr;
    const char* sigName = SignalManager::GetSignalName(static_cast<uint8_t>(sig));
    const char* codeName = SignalCodeName(sig, siCode);

    // pc_mod + pc_off: dladdr is the existing runtime pattern (StackManager / Loader).
    // Not strictly POSIX AS-safe, but matches the in-tree precedent and is the only way
    // to get a stable cross-run offset without a private module table.
    const char* pcMod = "unknown";
    unsigned long pcOff = 0;
    const char* sym = "none";
    bool pcResolved = false;
    if (sigPc != 0) {
        Dl_info dli {};
        if (dladdr(reinterpret_cast<void*>(sigPc), &dli) != 0 && dli.dli_fbase != nullptr) {
            pcResolved = true;
            pcMod = PathBase(dli.dli_fname);
            pcOff = static_cast<unsigned long>(sigPc - reinterpret_cast<uintptr_t>(dli.dli_fbase));
            if (dli.dli_sname != nullptr) {
                sym = dli.dli_sname;
            }
        }
    }

    char regsBuf[768];
    regsBuf[0] = '\0';
    if (context != nullptr) {
        (void)FormatRegsFromUContext(*static_cast<ucontext_t*>(context), regsBuf, sizeof(regsBuf));
    }
    if (regsBuf[0] == '\0') {
        (void)sprintf_s(regsBuf, sizeof(regsBuf), "none");
    }

    char insnBuf[40];
    if (pcResolved) {
        FormatInsnHex(sigPc, insnBuf, sizeof(insnBuf), 16);
    } else {
        (void)sprintf_s(insnBuf, sizeof(insnBuf), "unreadable");
    }

    // GC phase: only if Runtime/Heap already exist. Crash can happen before init.
    char phaseTok[48] = "none";
    const char* gcKind = "none";
    int inParFix = 0;
    uint64_t seq = 0;
    if (Runtime::CurrentRef() != nullptr) {
        seq = GcLog::CurrentSeq();
        ZGeneration* old = ZGeneration::old();
        const char* phaseName = old != nullptr ? old->phase_to_string() : "none";
        FoldToken(phaseName, phaseTok, sizeof(phaseTok));
        if (old != nullptr && old->is_phase_relocate()) {
            inParFix = 1;
            gcKind = "fix";
        } else if (old == nullptr) {
            gcKind = "none";
        } else {
            gcKind = "active";
        }
    }

    char assertBuf[GcLog::FATAL_SLOT_CAP];
    size_t assertLen = GcLog::CopyFatal(assertBuf, sizeof(assertBuf));
    const char* assertTok = assertLen > 0 ? assertBuf : "none";

    // One line, stable field order. Schema v=3 advances only for rec=crash.
    char line[2048];
    int n = sprintf_s(line, sizeof(line),
                      "[GCLOG] v=%u rec=crash seq=%llu signo=%d signame=%s si_code=%d si_codename=%s "
                      "si_addr=%p pc=0x%lx pc_mod=%s pc_off=0x%lx sym=%s rbp=0x%lx "
                      "gc_phase=%s gc_kind=%s in_par_fix=%d regs=%s insn=%s assert=%s\n",
                      GcLog::CRASH_SCHEMA_VERSION, static_cast<unsigned long long>(seq), sig, sigName, siCode,
                      codeName, siAddr, static_cast<unsigned long>(sigPc), pcMod, pcOff, sym,
                      static_cast<unsigned long>(sigRbp), phaseTok, gcKind, inParFix, regsBuf, insnBuf, assertTok);
    if (n > 0) {
        WriteSigDiag(line, static_cast<size_t>(n));
    }
}
} // namespace

stack_t SignalManager::NormalizeRestoreAltStack(stack_t restore)
{
    if ((restore.ss_flags & SS_DISABLE) == 0) {
        return restore;
    }

    // Darwin's sigaltstack wrapper validates the size even for SS_DISABLE.
    restore.ss_sp = nullptr;
    restore.ss_flags = SS_DISABLE;
    const long macroMinimum = MINSIGSTKSZ;
    size_t minSize = macroMinimum > 0 ? static_cast<size_t>(macroMinimum) : 0;
#ifdef _SC_MINSIGSTKSZ
    const long kernelMinimum = sysconf(_SC_MINSIGSTKSZ);
    if (kernelMinimum > 0) {
        minSize = std::max(minSize, static_cast<size_t>(kernelMinimum));
    }
#endif
    restore.ss_size = std::max(restore.ss_size, minSize);
    return restore;
}

void SignalManager::Init(bool stackGuardCheck)
{
    signalAltStack.install(AltStackSize(stackGuardCheck));
    // Block some ignored signals
    BlockSignals();
#if !defined(__OHOS__) && !defined(__ANDROID__) && !defined(__IOS__)
    // Install unexpected handler first
    InstallUnexpectedSignalHandlers();
    // Install sigsegv handler
    InstallSegvHandler();
    // Install sigusr1 handler
    InstallSIGUSR1Handlers();
#endif
#ifdef __OHOS__
    // Install sigusr2 handler
    InstallSIGUSR2Handlers();
#endif
}

void SignalManager::InstallThreadAltStack()
{
    if (signalAltStack.installed()) { return; }
    // Carriers can start before Init has seen the guard flag, so take the size that suits both settings.
    signalAltStack.install(std::max(AltStackSize(false), AltStackSize(true)));
}

void SignalManager::Fini()
{
    signalAltStack.release();
}

void SignalManager::BlockSignals()
{
    sigset_t set;
    CHECK_SIGNAL_CALL(sigemptyset, (&set), "sigemptyset failed in BlockSignals");
    CHECK_SIGNAL_CALL(sigaddset, (&set, SIGPIPE), "sigaddset failed in BlockSignals");
    CHECK_SIGNAL_CALL(pthread_sigmask, (SIG_BLOCK, &set, nullptr), "pthread_sigmask failed in BlockSignals");
}

static void CheckStackOverflow(const siginfo_t& info)
{
    // HotSpot checks the current thread's red zone, not global VM initialization.
    // A signal can arrive while Runtime exists but its concurrency model does not.
    if (CJThreadIsStackGuardAddress(info.si_addr)) {
        constexpr char message[] = "unhandled SIGSEGV from unmanaged stack overflow!\n";
        (void)write(STDERR_FILENO, message, sizeof(message) - 1);
    }
}

static void CheckSuspendState()
{
    ThreadLocalData* tlData = ThreadLocal::GetThreadLocalData();
    Mutator* mutator = tlData->mutator;
    if (mutator == nullptr) {
        return;
    }
    if (mutator->HasSuspensionRequest(Mutator::SuspensionType::SUSPENSION_FOR_EXIT)) {
        while (true) {
            (void)pause();
        }
    }
}

void PrintSignalHandlerStack(int sig, const siginfo_t* info, void* context)
{
    // AS-safe path: key fields via stack buffer + write(2).
    // Full unwind / symbolize / FLOG / pthread_getname_np are deferred out of the
    // signal-context critical path (REPORT-gchang11 §5 D).
    // Emit once per OS signal delivery (HandlerImpl entry) so a user-registered
    // crash handler on an _exit path cannot suppress the pc line.
    uintptr_t sigPc = 0;
    uintptr_t sigRbp = 0;
    if (context != nullptr) {
        ucontext_t* ucontext = static_cast<ucontext_t*>(context);
        sigPc = GetPCFromUContext(*ucontext);
        // GetFAFromUContext returns the frame pointer (RBP/FP), not the fault address.
        // Field renamed to rbp= for clarity; value and source unchanged.
        sigRbp = GetFAFromUContext(*ucontext);
    }
    const void* siAddr = (info != nullptr) ? info->si_addr : nullptr;

    // Compatibility: keep the legacy free-text line byte-stable for existing greps
    // (field key still `fa=` so parsers that match the literal string keep working).
    // A new machine-readable [GCLOG] rec=crash line is emitted next to it for one cycle.
    char line[320];
    int n = sprintf_s(line, sizeof(line),
                      "%d E signal %s (%d) pc=0x%lx fa=0x%lx si_addr=%p\n",
                      static_cast<int>(GetTid()), SignalManager::GetSignalName(static_cast<uint8_t>(sig)), sig,
                      static_cast<unsigned long>(sigPc), static_cast<unsigned long>(sigRbp), siAddr);
    if (n > 0) {
        WriteSigDiag(line, static_cast<size_t>(n));
    }
    EmitCrashRec(sig, info, context, sigPc, sigRbp);
}

bool SignalManager::HandleUnexpectedSignal(int sig, siginfo_t* info, void* context)
{
    // signals_posix.cpp:637-641 platform step: AS-safe checks only.
    // Crash text (PrintSignalHandlerStack/EmitCrashRec) is the fatal report
    // at SignalStack::Handler, signals_posix.cpp:650-655.
    (void)sig;
    (void)info;
    (void)context;
    CheckSuspendState();
    return false;
}

void SignalManager::InstallUnexpectedSignalHandlers()
{
    SignalStack::InitializeSignalStack();
    // Fixed platform dispatch, like pd_hotspot_signal_handler. These are OS
    // registrations only; managed handlerStack is never read by fatal signals.
    for (int sig : {SIGABRT, SIGBUS, SIGILL, SIGFPE, SIGTRAP}) {
        SignalStack::GetStacks()[sig].MarkSig(sig);
    }
}

void SignalManager::InstallSIGUSR1Handlers() const
{
    sigset_t mask;
    CHECK_SIGNAL_CALL(sigemptyset, (&mask), "sigemptyset failed");
    SignalAction sa;
    sa.saSignalAction= HandleUnexpectedSIGUSR1;
    sa.scMask = mask;
    sa.scFlags = SA_SIGINFO | SA_ONSTACK;
    AddHandlerToSignalStack(SIGUSR1, &sa);
}

#ifdef __OHOS__
void SignalManager::InstallSIGUSR2Handlers() const
{
    sigset_t mask;
    CHECK_SIGNAL_CALL(sigemptyset, (&mask), "sigemptyset failed");
    SignalAction sa;
    sa.saSignalAction= HandleUnexpectedSIGUSR2;
    sa.scMask = mask;
    sa.scFlags = SA_SIGINFO | SA_ONSTACK;
    AddHandlerToSignalStack(SIGUSR2, &sa);
}

struct ProfDumpNode {
    int (*func)(void);
    ProfDumpNode *next;
};

std::atomic<ProfDumpNode*> profileDumpList {nullptr};

extern "C" void RegisterProfileDumpFunction(int (*func)(void))
{
    if (func == nullptr) {
        return;
    }

    // Check if func is already registered
    ProfDumpNode *current = profileDumpList.load(std::memory_order_acquire);
    while (current != nullptr) {
        if (current->func == func) {
            return;
        }
        current = current->next;
    }

    // Not found, allocate and add
    ProfDumpNode *node = reinterpret_cast<ProfDumpNode*>(malloc(sizeof(ProfDumpNode)));
    if (node == nullptr) {
        LOG(RTLOG_FATAL, "Failed to allocate for ProfDumpNode");
        return;
    }

    node->func = func;
    ProfDumpNode *old = profileDumpList.load(std::memory_order_relaxed);
    do {
        node->next = old;
    } while (!profileDumpList.compare_exchange_weak(old, node, std::memory_order_release,
        std::memory_order_relaxed));

    return;
}


extern "C" MRT_EXPORT
    void CJ_MRT_RegisterProfDumpFunc(int (*func)(void)) __attribute__((alias("RegisterProfileDumpFunction")));

bool SignalManager::HandleUnexpectedSIGUSR2(int sig, siginfo_t* info, void* context)
{
    ProfDumpNode *current = profileDumpList.load(std::memory_order_acquire);
    if (current == nullptr) {
        LOG(RTLOG_INFO, "[CJ]: No Profile Dump Registered.");
        return true;
    }
    LOG(RTLOG_INFO, "[CJ]: Inst Profile Dump Start.");

    while (current != nullptr) {
        if (current->func != nullptr) {
            current->func();
        }
        current = current->next;
    }

    LOG(RTLOG_INFO, "[CJ]: Inst Profile Dump Finished.");
    return true;
}
#endif

bool SignalManager::HandleUnexpectedSIGUSR1(int sig, siginfo_t* info, void* context)
{
    (void)sig;
    (void)info;
    (void)context;
    // os.cpp:419-426 runs the signal thread's heap inspection through
    // VMThread::execute, which makes that JavaThread safepoint-safe first.
    // This dispatcher is itself a mutator (SignalStack.cpp DispatchSignals).
    // WaitForSignal has already left its saferegion, and
    // MutatorManager::WaitUntilAllMutatorStopped counts every mutator that
    // is not in one, including the caller. DumpHeap's StopTheWorld would
    // then wait for this same mutator. User handlers stay outside this
    // scope: runtime_signal.cj signalHandler is the os.cpp:441 JavaCalls
    // path and must keep running as a mutator.
    ScopedEnterSaferegion safe(false);
    Heap::GetHeap().DumpHeap(HeapDumpKind::NORMAL);
    return true;
}

// Handle unexpected SIGSEGV
bool SignalManager::HandleUnexpectedSigsegv(int sig, siginfo_t* info, void* context)
{
    (void)sig;
    (void)context;
    CheckSuspendState();
    // Do more functional things here.
    if (info != nullptr) {
        CheckStackOverflow(*info);
    }
    return false;
}

// HotSpot signals_posix.cpp:637-641: one fixed platform step before chaining.
// No managed callbacks, mutable handler container, allocation or VM lock.
bool SignalManager::HandlePlatformSignal(int sig, siginfo_t* info, void* context)
{
#ifdef __APPLE__
    if (sig == SIGBUS) {
#else
    if (sig == SIGSEGV) {
#endif
        return HandleUnexpectedSigsegv(sig, info, context);
    }
    return HandleUnexpectedSignal(sig, info, context);
}

void SignalManager::InstallSegvHandler()
{
    sigset_t mask;
    // Allow some signals to be triggered when handling SIGSEGV
    CHECK_SIGNAL_CALL(sigfillset, (&mask), "sigfillset failed in InstallSegvHandler");
    CHECK_SIGNAL_CALL(sigdelset, (&mask, SIGABRT), "sigdelset SIGABRT failed in InstallSegvHandler");
    CHECK_SIGNAL_CALL(sigdelset, (&mask, SIGBUS), "sigdelset SIGBUS failed in InstallSegvHandler");
    CHECK_SIGNAL_CALL(sigdelset, (&mask, SIGFPE), "sigdelset SIGFPE failed in InstallSegvHandler");
    CHECK_SIGNAL_CALL(sigdelset, (&mask, SIGILL), "sigdelset SIGILL failed in InstallSegvHandler");
    CHECK_SIGNAL_CALL(sigdelset, (&mask, SIGSEGV), "sigdelset SIGSEGV failed in InstallSegvHandler");

    SignalStack::GetStacks()[SIGSEGV].MarkSig(SIGSEGV);
}

void SignalManager::AddHandlerToSignalStack(int signal, SignalAction* sa)
{
    SignalStack::InitializeSignalStack();

    if (signal <= 0 || signal >= _NSIG) {
        LOG(RTLOG_FATAL, "Invalid signal %d", signal);
    }

    SignalStack::GetStacks()[signal].AddHandler(sa);
    SignalStack::GetStacks()[signal].MarkSig(signal);
}

void SignalManager::RemoveHandlerFromSignalStack(int signal, bool (*fn)(int, siginfo_t*, void*))
{
    SignalStack::InitializeSignalStack();

    if (signal <= 0 || signal >= _NSIG) {
        LOG(RTLOG_FATAL, "Invalid signal %d", signal);
    }

    SignalStack::GetStacks()[signal].RemoveHandler(fn);
}

#if defined(CJCJ_SELFHOST_SCHED)
extern "C" {
uint64_t CJCJ_SignalStartDispatcher();
uint64_t CJCJ_SignalStopDispatcher();
uint64_t CJCJ_SignalMarkSig(int32_t sig);
uint64_t CJCJ_SignalAddHandler(int32_t sig, const void* sa);
uint64_t CJCJ_SignalRemoveHandler(int32_t sig, const void* fn);
}

SignalStack SignalStack::stacks[_NSIG];

static decltype(&sigaction) g_rtLinkedSigaction = nullptr;
static decltype(&sigprocmask) g_rtLinkedSigprocmask = nullptr;

static void ResolveLibcSignalSymbols()
{
    static std::once_flag once;
    std::call_once(once, []() {
#if defined(__OHOS__) || defined(__ANDROID__)
        constexpr const char* libName = "libc.so";
#else
        constexpr const char* libName = "libc.so.6";
#endif
        void* libc = dlopen(libName, RTLD_LOCAL | RTLD_LAZY);
        if (!libc) {
            LOG(RTLOG_FATAL, "failed to dlopen %s: %s", libName, dlerror());
        }
        g_rtLinkedSigaction = reinterpret_cast<decltype(&sigaction)>(dlsym(libc, "sigaction"));
        g_rtLinkedSigprocmask = reinterpret_cast<decltype(&sigprocmask)>(dlsym(libc, "sigprocmask"));
        if (!g_rtLinkedSigaction || !g_rtLinkedSigprocmask) {
            LOG(RTLOG_FATAL, "failed to resolve sigaction/sigprocmask from %s", libName);
        }
    });
}

extern "C" int CJCJ_LibcSigactionCall(int sig, const struct sigaction* act, struct sigaction* oldact)
{
    ResolveLibcSignalSymbols();
    return g_rtLinkedSigaction(sig, act, oldact);
}

extern "C" int CJCJ_LibcSigprocmaskCall(int how, const sigset_t* set, sigset_t* oldset)
{
    ResolveLibcSignalSymbols();
    return g_rtLinkedSigprocmask(how, set, oldset);
}

extern "C" bool CJCJ_SignalHandlePlatformBridge(int sig, siginfo_t* info, void* ctx)
{
    return SignalManager::HandlePlatformSignal(sig, info, ctx);
}

extern "C" void CJCJ_SignalPrintStackBridge(int sig, const siginfo_t* info, void* ctx)
{
    PrintSignalHandlerStack(sig, info, ctx);
}

void SignalStack::InitializeSignalStack()
{
    ResolveLibcSignalSymbols();
}

void SignalStack::Register(int signal)
{
    ResolveLibcSignalSymbols();
    CJCJ_SignalMarkSig(signal);
}

void SignalStack::AddHandler(SignalAction* sa)
{
    const int sig = static_cast<int>(this - SignalStack::stacks);
    ResolveLibcSignalSymbols();
    CJCJ_SignalAddHandler(sig, sa);
}

void SignalStack::RemoveHandler(bool (*fn)(int, siginfo_t*, void*))
{
    const int sig = static_cast<int>(this - SignalStack::stacks);
    CJCJ_SignalRemoveHandler(sig, reinterpret_cast<const void*>(fn));
}

void SignalStack::StartDispatcher()
{
    ResolveLibcSignalSymbols();
    CJCJ_SignalStartDispatcher();
}

void SignalStack::StopDispatcher()
{
    CJCJ_SignalStopDispatcher();
}
#endif // CJCJ_SELFHOST_SCHED

} // namespace MapleRuntime
