// Linux link-time probe for tcp_read_wait.cj. Only the test thread reads.
#include <errno.h>
#include <stdint.h>
#include <sys/socket.h>

extern ssize_t __real_recv(int fd, void* buf, size_t size, int flags);
extern int __real_CJ_MRT_SockWaitRecvTimeout(int64_t handle, uint64_t timeout);

static int calls;
static int callsBeforeWait;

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

int32_t recvCallsBeforeWait(void)
{
    return callsBeforeWait;
}
