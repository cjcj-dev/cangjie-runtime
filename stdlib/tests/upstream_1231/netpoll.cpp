// Licensed under Apache-2.0 with Runtime Library Exception.

#include <cassert>
#include "linux/netpoll.cpp"

static void CheckCloseOnExec()
{
    int fd = g_epollRegister.epoll.createFn(1);
    assert(fd >= 0);
    int flags = fcntl(fd, F_GETFD);
    assert(flags >= 0 && (flags & FD_CLOEXEC));
    close(fd);
}

int main()
{
    CheckCloseOnExec();
    g_epollRegister.epoll.createFn = epoll_create;
    NetpollFnUnregister();
    CheckCloseOnExec();
}
