#ifndef SHARE_GC_Z_ZDIRECTOR_HPP
#define SHARE_GC_Z_ZDIRECTOR_HPP

#include "Heap/z/zThread.hpp"
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#if defined(MRT_TESTABLE_INTERNALS)
#include <functional>
#endif
#include <mutex>
#include "Base/Macros.h"

namespace MapleRuntime {
// The director owns this state. Each distinct completed cycle supplies at
// most one sample to the live envelope and shrink hysteresis.
class ZSoftMaxPolicy {
public:
    static size_t warmup_threshold(size_t soft, size_t max_capacity, uint32_t completed);
    static size_t warmup_allowance(size_t soft, size_t maximum, size_t large_bytes);
    static double proactive_time(double average, double deviation);
    size_t update(size_t soft, size_t maximum, size_t used, size_t live, size_t headroom,
                  double allocation_rate, double gc_cpu_time, double gc_cpu_load, uint32_t active_cpus,
                  bool warm, bool stalling, bool completed_cycle, bool major_completed = false);

private:
    double live_envelope = 0;
    unsigned stable_cycles = 0;
    unsigned high_cpu_cycles = 0;
    bool stall_expanded_this_cycle = false;
};

class ZDirector : public ZThread {
public:
    static constexpr uint64_t DecisionHz = 100;

private:
    static ZDirector* _director;
    std::mutex monitor;
    std::condition_variable condition;
    bool stopped = false;

    bool wait_for_tick();

public:
    void run_thread() override;
    void terminate() override;

public:
    ZDirector();

    static void evaluate_rules();
};

#if defined(MRT_TESTABLE_INTERNALS)
class ZDriverRequest;
struct ZWave1DirectorTestAccess {
    static ZDriverRequest SoftMinorAllocationRate(size_t capacity, size_t used, size_t medium, double rate);
    static void SetTestAfterEpochSample(std::function<void()> callback);
    static void SetTestBeforeMinorDispatch(std::function<void()> callback);
    static uint64_t TestTickCount();
};
#endif
} // namespace MapleRuntime

#endif
