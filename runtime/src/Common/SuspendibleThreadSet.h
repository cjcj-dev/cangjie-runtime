#ifndef MRT_SUSPENDIBLE_THREAD_SET_H
#define MRT_SUSPENDIBLE_THREAD_SET_H

#include <atomic>
#include <cstdint>
#include "Heap/z/zBarrier.hpp"
#include "Mutator/VMOperation.h"

namespace MapleRuntime {
class SuspendibleThreadSet : public AllStatic {
    friend class SuspendibleThreadSetJoiner;
    friend class SuspendibleThreadSetLeaver;
private:
    static uint32_t nthreads;
    static uint32_t nthreadsStopped;
    static std::atomic<bool> suspendAll;
    static double suspendAllStart;
    static bool is_synchronized();
    static void join();
    static void leave();
    static void yield_slow();
public:
#if defined(MRT_DEBUG) && (MRT_DEBUG == 1)
    static bool is_suspendible_thread();
#endif
    static bool should_yield() { return suspendAll.load(std::memory_order_relaxed); }
    static void yield()
    {
#if defined(MRT_TESTABLE_INTERNALS)
        NoteYieldForTest();
#endif
        if (should_yield()) {
            yield_slow();
        }
    }
    static void synchronize();
    static void desynchronize();
#if defined(MRT_TESTABLE_INTERNALS)
    // Observe a published request after dropping stsLock; never changes STS state.
    static void SetRequestPublishedCallback(void (*callback)());
    // Count yield() calls on the calling thread; never changes STS state.
    static void NoteYieldForTest();
    static size_t YieldCallsForTest();
#endif
};

class SuspendibleThreadSetJoiner {
private:
    bool active;
public:
    explicit SuspendibleThreadSetJoiner(bool active = true) : active(active)
    {
        if (this->active) {
            SuspendibleThreadSet::join();
        }
    }
    ~SuspendibleThreadSetJoiner()
    {
        if (active) {
            SuspendibleThreadSet::leave();
        }
    }
    bool should_yield()
    {
        return active && SuspendibleThreadSet::should_yield();
    }
    void yield() { SuspendibleThreadSet::yield(); }
};

class SuspendibleThreadSetLeaver {
private:
    bool active;
public:
    explicit SuspendibleThreadSetLeaver(bool active = true) : active(active)
    {
        if (this->active) {
            SuspendibleThreadSet::leave();
        }
    }
    ~SuspendibleThreadSetLeaver()
    {
        if (active) {
            SuspendibleThreadSet::join();
        }
    }
};

class ZRendezvousGCThreads : public VMOperation {
public:
    const char* name() const override { return "ZRendezvousGCThreads"; }
    bool evaluate_at_safepoint() const override { return false; }
    bool is_gc_operation() const override { return true; }
    bool skip_thread_oop_barriers() const override;
    void doit() override;
};
} // namespace MapleRuntime
#endif
