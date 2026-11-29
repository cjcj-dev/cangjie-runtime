// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
#include "Heap/z/concurrentGCBreakpoints.hpp"
#include "Heap/z/zDriver.hpp"
#include "Heap/z/zAbort.inline.hpp"
#include "Heap/z/zList.inline.hpp"
#include "Heap/z/zLock.inline.hpp"
#include <cstdio>
#include <cstdlib>
#include <thread>

using namespace MapleRuntime;

namespace MapleRuntime {
class ZDriverPortTest {
public:
    static bool has_waiter(ZDriverPort& port)
    {
        ZLocker<ZConditionLock> locker(&port._lock);
        return !port._queue.is_empty();
    }
};
}

extern "C" void awaitQueuedMajor()
{
    // Only the spawned gc() sends a synchronous request in this phase.
    // AcquireControl prevents the major from acknowledging it before RunTo.
    while (!ZDriverPortTest::has_waiter(ZDriver::major()->port())) { std::this_thread::yield(); }
    std::fprintf(stderr, "SYNC_MAJOR_QUEUED\n");
}

extern "C" bool shutdownStarted()
{
    return ZAbort::should_abort();
}

extern "C" void acquirePublicationCycle()
{
    ConcurrentGCBreakpoints::AcquireControl();
}

extern "C" void holdPublicationUntilStop(bool stopping)
{
    if (!ConcurrentGCBreakpoints::RunTo("AFTER CONCURRENT REFERENCE PROCESSING STARTED")) {
        std::abort();
    }
    std::fprintf(stderr, "OLD_BEFORE_PUBLICATION\n");
    if (!stopping) {
        ConcurrentGCBreakpoints::ReleaseControl();
        return;
    }
    // The held GC keeps the driver alive. Only the real stop request
    // releases this breakpoint, even if the managed main returns slowly.
    std::thread([] {
        auto* driver = ZDriver::major();
        while (!driver->should_terminate()) { std::this_thread::yield(); }
        std::fprintf(stderr, "MAJOR_STOP_BEFORE_PUBLICATION\n");
        ConcurrentGCBreakpoints::ReleaseControl();
    }).detach();
}
