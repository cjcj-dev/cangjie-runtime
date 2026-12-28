// Linux link-time probe for tcp_read_wait.cj. Only the test thread reads.
#include <errno.h>
#include <stdint.h>
#include <sys/socket.h>

static int calls;
static int callsBeforeWait;

#ifdef DIRECT_RT_NET
// Linux x86-64 selfhost uses the rt_net entry points. EINTR retries happen
// inside netSockRecvNonBlock, which issues a raw syscall instead of libc recv.
extern int32_t __real__CN6rt_net19netSockRecvNonBlockHlmji(int64_t, uint64_t, uint32_t, int32_t);
extern int32_t __real__CN6rt_net22netSockWaitRecvTimeoutHlm(int64_t, uint64_t);

int32_t __wrap__CN6rt_net19netSockRecvNonBlockHlmji(int64_t handle, uint64_t buf, uint32_t len, int32_t flags)
{
    ++calls;
    return __real__CN6rt_net19netSockRecvNonBlockHlmji(handle, buf, len, flags);
}

int32_t __wrap__CN6rt_net22netSockWaitRecvTimeoutHlm(int64_t handle, uint64_t timeout)
{
    if (callsBeforeWait == 0) {
        callsBeforeWait = calls;
    }
    return __real__CN6rt_net22netSockWaitRecvTimeoutHlm(handle, timeout);
}
#else
extern ssize_t __real_recv(int fd, void* buf, size_t size, int flags);
extern int __real_CJ_MRT_SockWaitRecvTimeout(int64_t handle, uint64_t timeout);

ssize_t __wrap_recv(int fd, void* buf, size_t size, int flags)
{
    // An interrupted probe must be retried. An empty socket must instead
    // enter the timed wait before another probe.
    if (++calls == 1) {
        errno = EINTR;
        return -1;
    }
    return __real_recv(fd, buf, size, flags);
}

int __wrap_CJ_MRT_SockWaitRecvTimeout(int64_t handle, uint64_t timeout)
{
    if (callsBeforeWait == 0) {
        callsBeforeWait = calls;
    }
    return __real_CJ_MRT_SockWaitRecvTimeout(handle, timeout);
}

#endif

int32_t recvCallsBeforeWait(void)
{
    return callsBeforeWait;
}
