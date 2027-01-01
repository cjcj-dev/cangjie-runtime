// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include "CjTimer.h"

#include "Base/Log.h"
#include "Base/Panic.h"
#include "CjScheduler.h"
#include "timer.h"
#include "schedule.h"

namespace MapleRuntime {
#if !defined(CJCJ_SELFHOST_SYNC) || !defined(CJCJ_SELFHOST_SCHED)
static void SleepOrReport(int64_t ns)
{
    int error = TimerSleep(ns);
    if (error != 0) {
        // For example, no timer can be created while the schedule is suspended.
        LOG(RTLOG_ERROR, "sleep failed because the timer could not be created, error: %d", error);
    }
}
#endif

#ifdef __cplusplus
extern "C" {
#endif
#if !defined(CJCJ_SELFHOST_SYNC) // cjcj-runtime rt_sync/sync_live.cj provides these
void MRT_Sleep(int64_t ns)
{
    if (ns <= 0) {
        CJThreadTryResched();
        return;
    }
    SleepOrReport(ns);
}
#elif !defined(CJCJ_SELFHOST_SCHED)
// Scheduler services for syncLiveSleep when pure-Cangjie rt_sched is disabled.
// When CJCJ_SELFHOST_SCHED=1, rt_sync calls rt_sched.schedLiveTimerSleep /
// schedLiveTryResched directly with zero C++ hook overhead.
uint64_t CJCJ_SyncHookSleep(uint64_t ns, uint64_t, uint64_t)
{
    SleepOrReport(static_cast<int64_t>(ns));
    return 0;
}
uint64_t CJCJ_SyncHookResched(uint64_t, uint64_t, uint64_t)
{
    CJThreadTryResched();
    return 0;
}
#endif // !CJCJ_SELFHOST_SYNC / !CJCJ_SELFHOST_SCHED
#ifdef __cplusplus
};
#endif
} // namespace MapleRuntime
