// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.

// Timeout-only thread telemetry for MutatorManager::DumpMutators(). Nothing in
// this header runs unless a stop-the-world wait has already timed out, so it
// adds no cost to the safepoint fast path. It is dependency-free on purpose so
// tests/stw_diagnostics_unit.cpp can exercise it without linking the runtime.
#ifndef MRT_STW_DIAGNOSTICS_H
#define MRT_STW_DIAGNOSTICS_H

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#if defined(__linux__)
#include <cerrno>
#include <csignal>
#include <ctime>
#include <fcntl.h>
#include <sys/syscall.h>
#include <ucontext.h>
#include <unistd.h>
#endif

namespace MapleRuntime {
namespace StwDiag {

// Fields of /proc/<pid>/task/<tid>/stat that separate "spinning" from
// "blocked": state, user/system ticks and the last CPU.
struct TaskStat {
    char state = '?';
    unsigned long long utime = 0;
    unsigned long long stime = 0;
    int processor = -1;
};

// Parses a stat line. comm (field 2) may contain spaces and ')', so parsing
// starts after the last ')'. Returns false unless state, utime and stime exist.
inline bool ParseTaskStat(const char* line, TaskStat& out)
{
    out = TaskStat();
    if (line == nullptr) { return false; }
    const char* p = std::strrchr(line, ')');
    if (p == nullptr) { return false; }
    ++p;
    constexpr int stateField = 3;
    constexpr int utimeField = 14;
    constexpr int stimeField = 15;
    constexpr int processorField = 39;
    int field = stateField;
    bool haveState = false;
    bool haveUtime = false;
    bool haveStime = false;
    while (*p != '\0') {
        while (*p == ' ') { ++p; }
        if (*p == '\0' || *p == '\n') { break; }
        const char* token = p;
        while (*p != '\0' && *p != ' ' && *p != '\n') { ++p; }
        if (field == stateField) {
            out.state = *token;
            haveState = true;
        } else if (field == utimeField) {
            out.utime = std::strtoull(token, nullptr, 10);
            haveUtime = true;
        } else if (field == stimeField) {
            out.stime = std::strtoull(token, nullptr, 10);
            haveStime = true;
        } else if (field == processorField) {
            out.processor = static_cast<int>(std::strtol(token, nullptr, 10));
            break;
        }
        ++field;
    }
    return haveState && haveUtime && haveStime;
}

// Register snapshot of one thread. pc/sp/fp/lr come from the signal ucontext
// (lr is 0 on x86_64); frames[] is the frame-pointer chain, read through a
// pipe so a bad frame pointer ends the walk instead of faulting.
struct PcSample {
    bool valid = false;
    uintptr_t pc = 0;
    uintptr_t sp = 0;
    uintptr_t fp = 0;
    uintptr_t lr = 0;
    static constexpr int kMaxFrames = 16;
    int frameCount = 0;
    uintptr_t frames[kMaxFrames] = {};
};

#if defined(__linux__)
// Reads /proc/self/task/<tid>/<leaf>; returns the length or -1. Trailing
// newlines become spaces so each file fits one log line. No allocation.
inline long ReadTaskFile(long tid, const char* leaf, char* buf, size_t len)
{
    if (buf == nullptr || len == 0) { return -1; }
    buf[0] = '\0';
    char path[96];
    int n = std::snprintf(path, sizeof(path), "/proc/self/task/%ld/%s", tid, leaf);
    if (n <= 0 || static_cast<size_t>(n) >= sizeof(path)) { return -1; }
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) { return -1; }
    size_t total = 0;
    while (total + 1 < len) {
        ssize_t got = read(fd, buf + total, len - 1 - total);
        if (got < 0 && errno == EINTR) { continue; }
        if (got <= 0) { break; }
        total += static_cast<size_t>(got);
    }
    (void)close(fd);
    buf[total] = '\0';
    for (size_t i = 0; i < total; ++i) {
        if (buf[i] == '\n') { buf[i] = ' '; }
    }
    while (total > 0 && buf[total - 1] == ' ') { buf[--total] = '\0'; }
    return static_cast<long>(total);
}

// One line of kernel-side state for a thread: scheduler state, CPU ticks,
// schedstat run time (ns), wait channel and the blocked syscall. syscall
// prints "nr args... sp pc" for a thread blocked in the kernel and "running"
// for a thread on a CPU, which is when SamplePc() is needed.
inline int FormatTaskLine(long tid, char* out, size_t len)
{
    char stat[1024];
    char schedstat[128];
    char wchan[128];
    char syscallLine[256];
    TaskStat ts;
    bool statOk = ReadTaskFile(tid, "stat", stat, sizeof(stat)) > 0 && ParseTaskStat(stat, ts);
    if (ReadTaskFile(tid, "schedstat", schedstat, sizeof(schedstat)) < 0) { std::strcpy(schedstat, "?"); }
    if (ReadTaskFile(tid, "wchan", wchan, sizeof(wchan)) < 0) { std::strcpy(wchan, "?"); }
    if (wchan[0] == '\0') { std::strcpy(wchan, "0"); }
    if (ReadTaskFile(tid, "syscall", syscallLine, sizeof(syscallLine)) < 0) { std::strcpy(syscallLine, "?"); }
    if (!statOk) {
        return std::snprintf(out, len, "tid %ld: /proc stat unavailable (exited?) wchan=%s syscall=[%s]", tid, wchan,
                             syscallLine);
    }
    return std::snprintf(out, len,
                         "tid %ld: state=%c utime=%llu stime=%llu cpu=%d schedstat=[%s] wchan=%s syscall=[%s]", tid,
                         ts.state, ts.utime, ts.stime, ts.processor, schedstat, wchan, syscallLine);
}

namespace detail {
struct SampleSlot {
    volatile pid_t target = 0;
    volatile int done = 0;
    PcSample sample;
};
inline SampleSlot& Slot()
{
    static SampleSlot slot;
    return slot;
}

inline void SampleHandler(int, siginfo_t*, void* context)
{
    SampleSlot& slot = Slot();
    if (static_cast<pid_t>(syscall(SYS_gettid)) != slot.target || context == nullptr) { return; }
    const ucontext_t* uc = static_cast<const ucontext_t*>(context);
#if defined(__aarch64__)
    slot.sample.pc = static_cast<uintptr_t>(uc->uc_mcontext.pc);
    slot.sample.sp = static_cast<uintptr_t>(uc->uc_mcontext.sp);
    slot.sample.fp = static_cast<uintptr_t>(uc->uc_mcontext.regs[29]);
    slot.sample.lr = static_cast<uintptr_t>(uc->uc_mcontext.regs[30]);
#elif defined(__x86_64__)
    slot.sample.pc = static_cast<uintptr_t>(uc->uc_mcontext.gregs[REG_RIP]);
    slot.sample.sp = static_cast<uintptr_t>(uc->uc_mcontext.gregs[REG_RSP]);
    slot.sample.fp = static_cast<uintptr_t>(uc->uc_mcontext.gregs[REG_RBP]);
    slot.sample.lr = 0;
#else
    (void)uc;
#endif
    __atomic_store_n(&slot.done, 1, __ATOMIC_RELEASE);
}

// Reads two words at fp without faulting: {caller fp, return address} on
// both AArch64 (x29/x30 pair) and x86_64 (rbp/ret). The kernel copies the
// words into a pipe and reports EFAULT for an unmapped address, so a corrupt
// frame pointer ends the walk instead of crashing the dumping thread.
inline bool ReadFrameRecord(const int pipeFds[2], uintptr_t fp, uintptr_t record[2])
{
    constexpr size_t recordSize = 2 * sizeof(uintptr_t);
    if (write(pipeFds[1], reinterpret_cast<const void*>(fp), recordSize) != static_cast<ssize_t>(recordSize)) {
        return false;
    }
    return read(pipeFds[0], record, recordSize) == static_cast<ssize_t>(recordSize);
}
} // namespace detail

// Walks the frame-pointer chain starting at fp. Stops on misalignment, on a
// non-increasing fp (stacks grow down), on a jump over maxSpan bytes, or on an
// unreadable record.
inline int WalkFramePointers(uintptr_t fp, uintptr_t* frames, int maxFrames, uintptr_t maxSpan = 16u << 20)
{
    int pipeFds[2] = { -1, -1 };
    if (pipe2(pipeFds, O_CLOEXEC | O_NONBLOCK) != 0) { return 0; }
    int count = 0;
    while (count < maxFrames && fp != 0 && (fp & (sizeof(uintptr_t) - 1)) == 0) {
        uintptr_t record[2] = { 0, 0 };
        if (!detail::ReadFrameRecord(pipeFds, fp, record) || record[1] == 0) { break; }
        frames[count++] = record[1];
        if (record[0] <= fp || record[0] - fp > maxSpan) { break; }
        fp = record[0];
    }
    (void)close(pipeFds[0]);
    (void)close(pipeFds[1]);
    return count;
}

// Interrupts tid with sampleSignal and records its user-mode registers. The
// handler is installed only for the duration of the call and the previous
// disposition is restored. Not reentrant: call from a single dumping thread.
// A thread blocked in an uninterruptible kernel wait, or with the signal
// masked, yields valid=false after timeoutMs.
inline PcSample SamplePc(pid_t tid, int sampleSignal = SIGURG, int timeoutMs = 200)
{
    PcSample result;
    detail::SampleSlot& slot = detail::Slot();
    slot.sample = PcSample();
    __atomic_store_n(&slot.done, 0, __ATOMIC_RELEASE);
    slot.target = tid;
    struct sigaction action;
    struct sigaction previous;
    std::memset(&action, 0, sizeof(action));
    std::memset(&previous, 0, sizeof(previous));
    action.sa_sigaction = detail::SampleHandler;
    action.sa_flags = SA_SIGINFO | SA_RESTART | SA_ONSTACK;
    sigemptyset(&action.sa_mask);
    if (sigaction(sampleSignal, &action, &previous) != 0) { return result; }
    if (syscall(SYS_tgkill, getpid(), tid, sampleSignal) == 0) {
        constexpr long kStepNs = 1000000;
        for (int waited = 0; waited < timeoutMs && __atomic_load_n(&slot.done, __ATOMIC_ACQUIRE) == 0; ++waited) {
            struct timespec step = { 0, kStepNs };
            (void)nanosleep(&step, nullptr);
        }
    }
    (void)sigaction(sampleSignal, &previous, nullptr);
    if (__atomic_load_n(&slot.done, __ATOMIC_ACQUIRE) != 0) {
        result = slot.sample;
        result.valid = true;
        result.frameCount = WalkFramePointers(result.fp, result.frames, PcSample::kMaxFrames);
    }
    slot.target = 0;
    return result;
}
#endif // __linux__

} // namespace StwDiag
} // namespace MapleRuntime

#endif // MRT_STW_DIAGNOSTICS_H
