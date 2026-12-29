// Linux x86-64 static rt_net probes for tcp_raw_deadline.cj.
#include <stdint.h>

typedef struct {
    int64_t sec;
    int64_t nanosec;
} NativeClock;

extern NativeClock __real_CJ_TIME_MonotonicNow(void);
extern int32_t __real__CN6rt_net19netSockSendNonBlockHlmji(int64_t, uint64_t, uint32_t, int32_t);
extern int32_t __real__CN6rt_net18netSockRecvTimeoutHlmjim(int64_t, uint64_t, uint32_t, int32_t, uint64_t);

static int32_t clocks;
static int32_t receives;
static int32_t sends;
static int32_t partial;

void resetProbe(int32_t shortWrites)
{
    partial = shortWrites;
    clocks = receives = sends = 0;
}

int32_t clockCalls(void) { return clocks; }
int32_t recvCalls(void) { return receives; }
int32_t sendCalls(void) { return sends; }

NativeClock __wrap_CJ_TIME_MonotonicNow(void)
{
    ++clocks;
    // Each short send advances time by more than the entire 1 ms budget.
    if (partial) {
        return (NativeClock){1, sends * 2000000};
    }
    return __real_CJ_TIME_MonotonicNow();
}

int32_t __wrap__CN6rt_net19netSockSendNonBlockHlmji(int64_t sock, uint64_t buf, uint32_t len, int32_t flags)
{
    ++sends;
    if (partial) {
        return 1;
    }
    return __real__CN6rt_net19netSockSendNonBlockHlmji(sock, buf, len, flags);
}

int32_t __wrap__CN6rt_net18netSockRecvTimeoutHlmjim(
    int64_t sock, uint64_t buf, uint32_t len, int32_t flags, uint64_t timeout)
{
    ++receives;
    return __real__CN6rt_net18netSockRecvTimeoutHlmjim(sock, buf, len, flags, timeout);
}
