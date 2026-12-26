// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include "SignalStack.h"
#include "SignalManager.h"
#include "CjcjSelfhost/MutatorSigBridge.h"
#include "Cangjie.h"

#include <dlfcn.h>
#include <pthread.h>
#include <unistd.h>
#include <csignal>
#include <cstdlib>
#include <climits>
#include <ucontext.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <initializer_list>
#include <mutex>
#include <type_traits>
#include <utility>
#include "Cangjie.h"
#include "Base/SysCall.h"
#include "securec.h"
#include "schedule.h"
#include "Common/ScopedObjectAccess.h"
#include "CJThread/src/syscall/include/inner/syscall_impl.h"
#ifdef __APPLE__
#include <mach/mach.h>
#else
#include <semaphore.h>
#endif
#ifdef COV_SIGNALHANDLE
extern "C" void __gcov_dump(void);
#endif
namespace MapleRuntime {
SignalStack SignalStack::stacks[_NSIG];

static decltype(&sigaction) g_linkedSignalAction;
static decltype(&sigprocmask) g_linkedSignalProcmask;
// HotSpot signals_posix.cpp:350-377: one counter per signal and a semaphore.
static std::atomic<int> g_pendingSignals[_NSIG + 1]{};
static_assert(ATOMIC_INT_LOCK_FREE == 2, "signal counters must be lock-free");
#ifdef __APPLE__
static semaphore_t g_signalSemaphore;
#else
static sem_t g_signalSemaphore;
#endif
#ifdef CJCJ_SELFHOST_MUTATOR_SIG
// Numbers, flags and layouts assumed by rt_signal_mutator.cj.
static_assert(SIGILL == 4 && SIGTRAP == 5 && SIGABRT == 6 && SIGBUS == 7 && SIGFPE == 8 && SIGSEGV == 11 &&
    SIGPIPE == 13 && SIGXFSZ == 25, "Linux signal numbers");
static_assert(SA_SIGINFO == 4 && SA_NODEFER == 0x40000000 && static_cast<uint32_t>(SA_RESETHAND) == 0x80000000U,
    "Linux sigaction flags");
static_assert(sizeof(std::atomic<int>) == 4 && sizeof(sigset_t) == 128 && sizeof(bool) == 1 && _NSIG == 65,
    "signal table layouts");
#endif
static CJThreadHandle g_signalDispatcher = nullptr;
// Set by DispatchSignals on the exit signal, before UserFuncExecutor publishes
// the future. The joiner may observe it only after that cjthread yields, which
// is after FLAG_DONE, or while the dispatcher still runs on another processor.
static std::atomic<bool> g_dispatcherExited{ false };
static std::mutex g_handlerMutex;

static void NotifySignal(int signal)
{
    // Lock-free increment plus sem_post. Both stay async-signal-safe.
    // signals_posix.cpp:359-365.
#ifdef CJCJ_SELFHOST_MUTATOR_SIG
    _CN6rt_api15rtSigPendingAddHmi(CjFieldAddr(g_pendingSignals), signal);
#else
    g_pendingSignals[signal].fetch_add(1, std::memory_order_release);
#endif
#ifdef __APPLE__
    semaphore_signal(g_signalSemaphore);
#else
    sem_post(&g_signalSemaphore);
#endif
}

#ifdef CJCJ_SELFHOST_MUTATOR_SIG
static inline int TakePendingSignal() { return _CN6rt_api16rtSigPendingTakeHmi(CjFieldAddr(g_pendingSignals), _NSIG); }
#else
static int TakePendingSignal()
{
    for (int signal = 0; signal <= _NSIG; ++signal) {
        int pending = g_pendingSignals[signal].load(std::memory_order_acquire);
        if (pending > 0 && g_pendingSignals[signal].compare_exchange_strong(
                pending, pending - 1, std::memory_order_acq_rel)) {
            return signal;
        }
    }
    return -1;
}
#endif

// Block until a post is consumed. The carrier is not held across the wait.
// os.cpp:419-426: the wait itself is safepoint-safe. There is no realtime
// deadline; CLOCK_REALTIME (F2) left with sem_timedwait.
static void BlockForSignal()
{
    ScopedEnterSaferegion blocked(false);
    // freeNum > 0: start an idle processor. ProcessorWake returns at
    // freeNum == 0 (processor.cpp:901), which is the single-carrier case.
    // SyscallEnter then marks PROCESSOR_SYSCALL and does not switch
    // (syscall_impl.cpp:33-37). The existing schmon retake uses the 10 ms
    // interval once the global FIFO or the timer-ready hook has work
    // (schmon.cpp). StopDispatcher's yield loop is a different path.
    CJ_WakeIdleProcessorBeforeBlock();
    SyscallEnter();
#ifdef __APPLE__
    while (semaphore_wait(g_signalSemaphore) == KERN_ABORTED) {}
#else
    while (sem_wait(&g_signalSemaphore) != 0 && errno == EINTR) {}
#endif
    SyscallExit();
}

static int WaitForSignal()
{
    // signals_posix.cpp:368-383 waits on a dedicated OS thread. This
    // dispatcher is a cjthread. An idle processor is started before the wait
    // (processor.cpp:901). A sole PROCESSOR_SYSCALL carrier is retaken by
    // schmon, not bound here. A consumed post returns
    // here so TakePendingSignal observes it; it is not dropped.
    for (;;) {
        int signal = TakePendingSignal();
        if (signal >= 0) {
            return signal;
        }
        BlockForSignal();
    }
}


// AS-safe helpers for the signal handler path (POSIX async-signal-safe only).
namespace {
void WriteAsSafe(const char* buf, size_t len)
{
    if (buf == nullptr || len == 0) {
        return;
    }
    (void)write(STDERR_FILENO, buf, len);
}

// Match FLOG(RTLOG_ERROR, "CJNative Handle signal: %d.") byte sequence exactly:
// "<tid> E CJNative Handle signal: <n>.\n"
void LogHandleSignalAsSafe(int signal)
{
    char buf[96];
    int n = sprintf_s(buf, sizeof(buf), "%d E CJNative Handle signal: %d.\n",
                      static_cast<int>(GetTid()), signal);
    if (n > 0) {
        WriteAsSafe(buf, static_cast<size_t>(n));
    }
}

void RaiseDefaultAsSafe(int signal)
{
    struct sigaction dfl = {};
    dfl.sa_handler = SIG_DFL;
    if (g_linkedSignalAction != nullptr) {
        g_linkedSignalAction(signal, &dfl, nullptr);
    }
    raise(signal);
}
} // namespace

void SignalStack::AddHandler(SignalAction* sa)
{
    std::lock_guard<std::mutex> lock(g_handlerMutex);
    handlerStack.push_back(*sa);
}

void SignalStack::RemoveHandler(bool (*fn)(int, siginfo_t*, void*))
{
    std::lock_guard<std::mutex> lock(g_handlerMutex);
#ifdef CJCJ_SELFHOST_MUTATOR_SIG
    if (handlerStack.empty()) { return; }
    static_assert(sizeof(handlerStack.data()->saSignalAction) == 8, "handler entries start with a 64-bit pointer");
    const int64_t index = _CN6rt_api16rtSigHandlerFindHmmmm(CjFieldAddr(&handlerStack.data()->saSignalAction),
        handlerStack.size(), sizeof(SignalAction), reinterpret_cast<uint64_t>(fn));
    if (index >= 0) { handlerStack.erase(handlerStack.begin() + index); }
#else
    for (std::vector<SignalAction>::iterator it = handlerStack.begin(); it != handlerStack.end(); it++) {
        if ((*it).saSignalAction == fn) {
            handlerStack.erase(it);
            break;
        }
    }
#endif
}

// HotSpot signals_posix.cpp:404-447. Native chained handlers run on the
// interrupted thread, with their own mask, before the unhandled-fatal branch.
static bool CallChainedHandler(int signal, siginfo_t* info, void* context)
{
    if (signal <= 0 || signal >= _NSIG) { return false; }
    auto& action = SignalStack::GetStacks()[signal].sigAction;
#ifdef CJCJ_SELFHOST_MUTATOR_SIG
    // RT_SIG_CHAIN_* bits: 0 none, 1 ignored, 2 call, 4 siginfo, 8 reset the action first.
    sigset_t mask = action.sa_mask;
    const int32_t plan = _CN6rt_api14rtSigChainPlanHmjim(reinterpret_cast<uint64_t>(action.sa_handler),
        static_cast<uint32_t>(action.sa_flags), signal, CjFieldAddr(&mask));
    if (plan < 2) { return plan == 1; }
    const bool wantsInfo = (plan & 4) != 0;
    const bool resetFirst = (plan & 8) != 0;
#else
    if (action.sa_handler == SIG_DFL) { return false; }
    if (action.sa_handler == SIG_IGN) { return true; }
    sigset_t mask = action.sa_mask;
    if (!(action.sa_flags & SA_NODEFER)) { sigaddset(&mask, signal); }
    const bool wantsInfo = (action.sa_flags & SA_SIGINFO) != 0;
    const bool resetFirst = (action.sa_flags & SA_RESETHAND) != 0;
#endif
    const auto handler = action.sa_handler;
    const auto sigactionHandler = action.sa_sigaction;
    if (resetFirst) { action.sa_handler = SIG_DFL; }
    sigset_t previous;
    g_linkedSignalProcmask(SIG_SETMASK, &mask, &previous);
    if (wantsInfo) { sigactionHandler(signal, info, context); }
    else { handler(signal); }
    g_linkedSignalProcmask(SIG_SETMASK, &previous, nullptr);
    return true;
}

void PrintSignalHandlerStack(int sig, const siginfo_t* info, void* context);

void SignalStack::Handler(int signal, siginfo_t* siginfo, void* context)
{
    const int savedErrno = errno;
    // HotSpot signals_posix.cpp:609-613: only these categories chain first.
    bool handled = false;
#ifdef CJCJ_SELFHOST_MUTATOR_SIG
    // RT_SIG_ROUTE_*: 0 chain first, 1 platform step, 2 managed dispatcher.
    const int32_t route = _CN6rt_api10rtSigRouteHi(signal);
    if (route == 1) {
        handled = SignalManager::HandlePlatformSignal(signal, siginfo, context);
    } else if (route == 0) {
        CallChainedHandler(signal, siginfo, context);
        handled = true;
    } else {
        NotifySignal(signal);
        handled = true;
    }
#else
    if (signal == SIGPIPE || signal == SIGXFSZ) {
        CallChainedHandler(signal, siginfo, context);
        handled = true;
    }
    // signals_posix.cpp:637-641 / os.cpp:371-380: platform/notification
    // handling precedes the fallback native chain for all other signals.
    if (!handled) {
        switch (signal) {
            case SIGSEGV:
            case SIGBUS:
            case SIGFPE:
            case SIGILL:
            case SIGABRT:
            case SIGTRAP:
                handled = SignalManager::HandlePlatformSignal(signal, siginfo, context);
                break;
            default:
                NotifySignal(signal);
                handled = true;
                break;
        }
    }
#endif
    if (!handled) {
        handled = CallChainedHandler(signal, siginfo, context);
    }
    if (!handled) {
        // signals_posix.cpp:650-655 VMError::report_and_die. Symbolization
        // (dladdr/sprintf in PrintSignalHandlerStack) belongs here, not in
        // the platform step at signals_posix.cpp:637-641.
        PrintSignalHandlerStack(signal, siginfo, context);
        LogHandleSignalAsSafe(signal);
        RaiseDefaultAsSafe(signal);
    }
    errno = savedErrno;
}

void SignalStack::HandlerImpl(int signal)
{
    // The managed dispatcher owns execution. User signal delivery carries a
    // signal number, not an interrupted stack (os.cpp:signal_thread_entry).
    std::vector<SignalAction> handlers;
    {
        std::lock_guard<std::mutex> lock(g_handlerMutex);
        handlers = stacks[signal].handlerStack;
    }
    for (auto it = handlers.rbegin(); it != handlers.rend(); ++it) {
        if (it->saSignalAction == nullptr) { break; }
        sigset_t previous;
        g_linkedSignalProcmask(SIG_SETMASK, &it->scMask, &previous);
        bool handled = it->saSignalAction(signal, nullptr, nullptr);
        g_linkedSignalProcmask(SIG_SETMASK, &previous, nullptr);
        if (handled) { return; }
    }
    RaiseDefaultAsSafe(signal);
}

void* SignalStack::DispatchSignals(void*)
{
    // os.cpp:371-380: a dedicated managed task, including an exit signal.
    for (;;) {
        int signal = WaitForSignal();
        if (signal == _NSIG) {
            g_dispatcherExited.store(true, std::memory_order_release);
            return nullptr;
        }
        HandlerImpl(signal);
    }
}

void SignalStack::StartDispatcher()
{
    g_dispatcherExited.store(false, std::memory_order_relaxed);
    g_signalDispatcher = RunCJTask(DispatchSignals, nullptr);
    CHECK(g_signalDispatcher != nullptr);
}

void SignalStack::StopDispatcher()
{
    if (g_signalDispatcher == nullptr) { return; }
    // os.cpp:500 posts the exit signal and does not join. The dispatcher may
    // be inside sem_wait on this carrier, or queued behind the caller.
    // Do not SyscallEnter here: SyscallExit0 requeues the caller and
    // processor.cpp:798 calls PreparedToRun with no null check. That reads a
    // null mutator once TransitMutatorToExit has cleared it.
    NotifySignal(_NSIG);
    if (CJThreadHasLiveMutator()) {
        // Yield until _NSIG has been taken and the task has returned.
        // GetTaskRet then finds the future done.
        while (!g_dispatcherExited.load(std::memory_order_acquire)) {
            CJThreadResched();
        }
    }
    void* result = nullptr;
    GetTaskRet(g_signalDispatcher, &result);
    ReleaseHandle(g_signalDispatcher);
    g_signalDispatcher = nullptr;
}

template <typename T>
static void FindSymbolInLibc(T* result, const char* name)
{
#if defined(__OHOS__) || defined(__ANDROID__)
    constexpr const char* libName = "libc.so";
#elif defined(__APPLE__)
    constexpr const char* libName = "libc.dylib";
#else
    constexpr const char* libName = "libc.so.6";
#endif
    static void* libc = []() {
        void* res = dlopen(libName, RTLD_LOCAL | RTLD_LAZY);
        if (!res) {
            LOG(RTLOG_FATAL, "failed to dlopen %s: %s", libName, dlerror());
        }
        return res;
    }();

    void* sym = dlsym(libc, name);
    if (sym == nullptr) {
        LOG(RTLOG_FATAL, "failed to find %s in %s", name, libName);
    }
    *result = reinterpret_cast<T>(sym);
}

__attribute__((constructor)) void SignalStack::InitializeSignalStack()
{
    static std::once_flag once;
    std::call_once(once, []() {
#ifdef __APPLE__
        CHECK(semaphore_create(mach_task_self(), &g_signalSemaphore, SYNC_POLICY_FIFO, 0) == KERN_SUCCESS);
#else
        CHECK(sem_init(&g_signalSemaphore, 0, 0) == 0);
#endif
        FindSymbolInLibc(&g_linkedSignalAction, "sigaction");
        FindSymbolInLibc(&g_linkedSignalProcmask, "sigprocmask");
    });
}

void SignalStack::Register(int signal)
{
    struct sigaction handlerAction = {};
    sigfillset(&handlerAction.sa_mask);

    handlerAction.sa_sigaction = SignalStack::Handler;
    handlerAction.sa_flags = SA_RESTART | SA_SIGINFO | SA_ONSTACK;

    // Change the current signal behavior and store the old behavior into `sigAction`.
    g_linkedSignalAction(signal, &handlerAction, &sigAction);
    // Do not modify the current behavior; only query and confirm the current behavior.
    g_linkedSignalAction(signal, nullptr, &handlerAction);
}

struct sigaction SignalStack::GetAction()
{
    return sigAction;
}

void SignalStack::SetAction(const struct sigaction* newAction)
{
    sigAction = *newAction;
}

static int SigactionImpl(int signal, const struct sigaction* newAction, struct sigaction* oldAction,
                         int (*linked)(int, const struct sigaction*, struct sigaction*))
{
    if (signal <= 0 || signal >= _NSIG) {
        errno = EINVAL;
        return -1;
    }

    if (SignalStack::GetStacks()[signal].IsMarked()) {
        struct sigaction tmpAction = SignalStack::GetStacks()[signal].GetAction();
        if (newAction != nullptr) {
            SignalStack::GetStacks()[signal].SetAction(newAction);
        }
        if (oldAction != nullptr) {
            *oldAction = tmpAction;
        }
        return 0;
    }

    return linked(signal, newAction, oldAction);
}

// since the -fvisibility=hidden property causes this symbol defaults to GLOBAL+HIDDEN
// this will cause the symbol to become LOCAL+HIDDEN when linked to libcangjie-runtime.so
// specify visibility for symbols that need to be exported
extern "C" MRT_EXPORT int sigaction(int signal, const struct sigaction* newAction, struct sigaction* oldAction)
{
    SignalStack::InitializeSignalStack();
    return SigactionImpl(signal, newAction, oldAction, g_linkedSignalAction);
}

extern "C" MRT_EXPORT sighandler_t signal(int signal, sighandler_t handler)
{
    SignalStack::InitializeSignalStack();

    if (signal <= 0 || signal >= _NSIG) {
        errno = EINVAL;
        return SIG_ERR;
    }

    struct sigaction sa = {};
    sa.sa_handler = handler;
    sa.sa_flags = SA_RESTART | SA_ONSTACK;
    sigemptyset(&sa.sa_mask);

    if (SignalStack::GetStacks()[signal].IsMarked()) {
        sighandler_t oldhandler =
            reinterpret_cast<sighandler_t>(SignalStack::GetStacks()[signal].GetAction().sa_handler);
        SignalStack::GetStacks()[signal].SetAction(&sa);
        return oldhandler;
    }

    if (g_linkedSignalAction(signal, &sa, &sa) == -1) {
        return SIG_ERR;
    }

    return reinterpret_cast<sighandler_t>(sa.sa_handler);
}

#ifndef CJCJ_SELFHOST_MUTATOR_SIG // cjcj-runtime rt_api rtSigMaskDropMarked
void AdjustSignalMask(sigset_t* set)
{
    for (int i = 1; i < _NSIG; ++i) {
        if (SignalStack::GetStacks()[i].IsMarked() && sigismember(set, i)) {
            sigdelset(set, i);
        }
    }
}
#endif // !CJCJ_SELFHOST_MUTATOR_SIG

int SigProcMask(int how, const sigset_t* newSet, sigset_t* oldSet,
                int (*linked)(int, const sigset_t*, sigset_t*))
{
    if (newSet == nullptr) {
        return linked(how, newSet, oldSet);
    }

    sigset_t tmpset = *newSet;

    if (how == SIG_BLOCK || how == SIG_SETMASK) {
#ifdef CJCJ_SELFHOST_MUTATOR_SIG
        _CN6rt_api19rtSigMaskDropMarkedHmmmi(CjFieldAddr(&tmpset), CjFieldAddr(SignalStack::MarkTable()),
            sizeof(SignalStack), _NSIG);
#else
        AdjustSignalMask(&tmpset);
#endif
    }

    return linked(how, &tmpset, oldSet);
}

extern "C" MRT_EXPORT int sigprocmask(int how, const sigset_t* newSet, sigset_t* oldSet)
{
    SignalStack::InitializeSignalStack();
    return SigProcMask(how, newSet, oldSet, g_linkedSignalProcmask);
}

} // namespace MapleRuntime
