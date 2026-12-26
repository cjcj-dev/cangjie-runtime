// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#ifndef MRT_CPU_PROFILER_H
#define MRT_CPU_PROFILER_H

#ifdef CJCJ_SELFHOST_DIAG

#include <cstdint>
#include <vector>
#include "Common/StackType.h"

extern "C" bool _CN7rt_diag21diagStartCpuProfilingHv();
extern "C" bool _CN7rt_diag20diagStopCpuProfilingHi(int fd);

namespace MapleRuntime {
class SamplesRecord {
public:
    void Post(uint64_t, std::vector<uint64_t>&, std::vector<FrameType>&, std::vector<uint32_t>&) {}
};

class CpuProfiler {
public:
    static CpuProfiler& GetInstance()
    {
        static CpuProfiler instance;
        return instance;
    }
    bool StartCpuProfilerForFile() { return _CN7rt_diag21diagStartCpuProfilingHv(); }
    bool StopCpuProfilerForFile(const int fd) { return _CN7rt_diag20diagStopCpuProfilingHi(fd); }
    SamplesRecord& GetGenerator() { return generator; }
    void TryStopSampling() {}

private:
    SamplesRecord generator;
};
} // namespace MapleRuntime

#else

#include <thread>
#include "Base/ImmortalWrapper.h"
#include "SamplesRecord.h"

namespace MapleRuntime {
class CpuProfiler {
    friend class ImmortalWrapper<CpuProfiler>;
public:
    static CpuProfiler& GetInstance()
    {
        static ImmortalWrapper<CpuProfiler> instance;
        return *instance;
    }
    bool StartCpuProfilerForFile();
    bool StopCpuProfilerForFile(const int fd);
    SamplesRecord& GetGenerator() { return generator; }
    void TryStopSampling();

private:
    CpuProfiler() {}
    ~CpuProfiler();
    static void SamplingThread(SamplesRecord& generator);
    static void DoSampleStack();
    SamplesRecord generator;
    std::thread tid;
};
} // namespace MapleRuntime
#endif // CJCJ_SELFHOST_DIAG
#endif // MRT_CPU_PROFILER_H
