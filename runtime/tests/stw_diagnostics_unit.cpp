// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.

// Host test for Mutator/StwDiagnostics.h: stat parsing, /proc task lines for a
// spinning and a blocked thread, and signal PC sampling with restoration of
// the previous signal disposition.
#include <atomic>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <thread>
#include <unistd.h>

#include "Mutator/StwDiagnostics.h"

namespace {
using namespace MapleRuntime::StwDiag;

int failures = 0;

void Expect(bool condition, const char* name)
{
    if (!condition) {
        std::fprintf(stderr, "FAIL %s\n", name);
        ++failures;
    }
}

std::atomic<long> spinnerTid { 0 };
std::atomic<long> blockedTid { 0 };
std::atomic<bool> stopSpinner { false };
std::atomic<unsigned long> spinCount { 0 };
int blockPipe[2] = { -1, -1 };

__attribute__((noinline)) void SpinLoop()
{
    while (!stopSpinner.load(std::memory_order_relaxed)) {
        spinCount.fetch_add(1, std::memory_order_relaxed);
    }
}

void Spinner()
{
    spinnerTid.store(static_cast<long>(syscall(SYS_gettid)));
    SpinLoop();
}

void Blocked()
{
    blockedTid.store(static_cast<long>(syscall(SYS_gettid)));
    char c = 0;
    while (read(blockPipe[0], &c, 1) < 0 && errno == EINTR) {}
}

unsigned long long RunNs(long tid)
{
    char buf[128];
    if (ReadTaskFile(tid, "schedstat", buf, sizeof(buf)) <= 0) { return 0; }
    return std::strtoull(buf, nullptr, 10);
}

char StateOf(long tid)
{
    char buf[1024];
    TaskStat ts;
    if (ReadTaskFile(tid, "stat", buf, sizeof(buf)) <= 0 || !ParseTaskStat(buf, ts)) { return '?'; }
    return ts.state;
}

void ParserCases()
{
    // comm with spaces and ')' must not shift field numbering.
    char line[512];
    int n = std::snprintf(line, sizeof(line), "4242 (cj c) (x)) S");
    for (int field = 4; field <= 45; ++field) {
        unsigned value = field == 14 ? 1234u : (field == 15 ? 56u : (field == 39 ? 3u : 0u));
        n += std::snprintf(line + n, sizeof(line) - static_cast<size_t>(n), " %u", value);
    }
    TaskStat ts;
    Expect(ParseTaskStat(line, ts), "parse-full-line");
    Expect(ts.state == 'S', "parse-state-after-last-paren");
    Expect(ts.utime == 1234u && ts.stime == 56u, "parse-utime-stime");
    Expect(ts.processor == 3, "parse-processor");
    Expect(!ParseTaskStat("4242 cjc R 1 2 3", ts), "parse-rejects-missing-paren");
    Expect(!ParseTaskStat("4242 (cjc) R 1 2 3", ts), "parse-rejects-truncated");
    Expect(!ParseTaskStat(nullptr, ts), "parse-rejects-null");

    // Corrupt frame pointers end the walk without faulting.
    uintptr_t frames[4] = {};
    Expect(WalkFramePointers(0, frames, 4) == 0, "walk-null-fp");
    Expect(WalkFramePointers(0x1003, frames, 4) == 0, "walk-misaligned-fp");
    Expect(WalkFramePointers(0x1000, frames, 4) == 0, "walk-unmapped-fp");
}

void LiveCases()
{
    Expect(pipe(blockPipe) == 0, "pipe");
    std::thread spinner(Spinner);
    std::thread blocked(Blocked);
    while (spinnerTid.load() == 0 || blockedTid.load() == 0 || spinCount.load() == 0) { std::this_thread::yield(); }
    usleep(100000);
    const long spin = spinnerTid.load();
    const long block = blockedTid.load();

    unsigned long long spinBefore = RunNs(spin);
    unsigned long long blockBefore = RunNs(block);
    usleep(300000);
    unsigned long long spinAfter = RunNs(spin);
    unsigned long long blockAfter = RunNs(block);
    Expect(spinAfter > spinBefore + 50000000ull, "spinner-accumulates-run-time");
    Expect(blockAfter - blockBefore < 20000000ull, "blocked-thread-does-not-run");
    Expect(StateOf(spin) == 'R', "spinner-state-R");
    Expect(StateOf(block) == 'S', "blocked-state-S");

    char line[2048];
    Expect(FormatTaskLine(block, line, sizeof(line)) > 0, "format-blocked");
    Expect(std::strstr(line, "state=S") != nullptr, "format-blocked-state");
    Expect(std::strstr(line, "syscall=[running]") == nullptr && std::strstr(line, "syscall=[?]") == nullptr,
           "format-blocked-syscall-has-registers");
    Expect(FormatTaskLine(spin, line, sizeof(line)) > 0, "format-spinner");
    Expect(std::strstr(line, "state=R") != nullptr, "format-spinner-state");
    Expect(FormatTaskLine(999999999, line, sizeof(line)) > 0 && std::strstr(line, "unavailable") != nullptr,
           "format-missing-thread");

    // A caller-owned SIGURG disposition must survive sampling.
    struct sigaction mine;
    std::memset(&mine, 0, sizeof(mine));
    mine.sa_handler = SIG_IGN;
    Expect(sigaction(SIGURG, &mine, nullptr) == 0, "install-caller-disposition");

    PcSample s = SamplePc(static_cast<pid_t>(spin));
    Expect(s.valid && s.pc != 0 && s.sp != 0, "sample-spinner-registers");
    Dl_info pcInfo;
    Dl_info mainInfo;
    Expect(s.valid && dladdr(reinterpret_cast<void*>(s.pc), &pcInfo) != 0 &&
               dladdr(reinterpret_cast<void*>(&SpinLoop), &mainInfo) != 0 && pcInfo.dli_fbase == mainInfo.dli_fbase,
           "sample-spinner-pc-in-test-image");
    Expect(s.frameCount >= 1, "sample-spinner-frame-chain");

    PcSample b = SamplePc(static_cast<pid_t>(block));
    Expect(b.valid && b.pc != 0, "sample-blocked-registers");

    struct sigaction now;
    std::memset(&now, 0, sizeof(now));
    Expect(sigaction(SIGURG, nullptr, &now) == 0 && now.sa_handler == SIG_IGN, "sample-restores-disposition");
    PcSample gone = SamplePc(static_cast<pid_t>(999999999), SIGURG, 20);
    Expect(!gone.valid, "sample-missing-thread-invalid");

    stopSpinner.store(true);
    char c = 'x';
    Expect(write(blockPipe[1], &c, 1) == 1, "unblock");
    spinner.join();
    blocked.join();
}
} // namespace

int main()
{
    ParserCases();
    LiveCases();
    if (failures != 0) {
        std::fprintf(stderr, "stw_diagnostics_unit: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("stw_diagnostics_unit: OK\n");
    return 0;
}
