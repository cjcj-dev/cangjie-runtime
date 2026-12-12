// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
#include "Heap/z/zRuntimeWorkers.hpp"
#include "Heap/z/zGlobals.hpp"

namespace MapleRuntime {
// zRuntimeWorkers.cpp:29-41: keep a separate safepoint pool. Hosts that
// never request a safepoint task need no pthreads in this pool.
ZRuntimeWorkers::ZRuntimeWorkers()
    : _workers("RuntimeWorker", ParallelGCThreads)
{}

WorkerThreads* ZRuntimeWorkers::workers()
{
    std::call_once(_initialize, [this] { _workers.initialize_workers(); });
    return &_workers;
}
}
