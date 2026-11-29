// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
#include "Cangjie.h"
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <fcntl.h>
#include <semaphore.h>
#include <unistd.h>

namespace {
std::atomic<int> control{-1};
char arm;
sem_t completed;
thread_local bool stopped = false;

void Pause(const char* path)
{
    char resume;
    if (dprintf(control, "%s\n", path) < 0 || read(control, &resume, 1) != 1) { std::abort(); }
}
}

// A has closed its complete profile. B pauses at its first record, with
// its file open but empty. The parent is the observer of the published path.
extern "C" int rename(const char* from, const char* to)
{
    static const auto realRename = reinterpret_cast<decltype(&rename)>(dlsym(RTLD_NEXT, "rename"));
    if (control < 0 || strcmp(to, "item_data.dat") != 0) { return realRename(from, to); }
    if (arm != 'A') { std::abort(); }
    Pause(from);
    const int rc = realRename(from, to);
    if (rc != 0) { std::abort(); }
    sem_post(&completed);
    return rc;
}

extern "C" size_t fwrite(const void* data, size_t size, size_t count, FILE* stream)
{
    static const auto realWrite = reinterpret_cast<decltype(&fwrite)>(dlsym(RTLD_NEXT, "fwrite"));
    if (control >= 0 && arm == 'B' && !stopped) {
        char proc[64], path[4096];
        snprintf(proc, sizeof(proc), "/proc/self/fd/%d", fileno(stream));
        const auto len = readlink(proc, path, sizeof(path) - 1);
        if (len > 0) {
            path[len] = 0;
            const char* base = strrchr(path, '/');
            if (base && strncmp(base + 1, "item_data.dat.cache", strlen("item_data.dat.cache")) == 0) {
                stopped = true;
                Pause(path);
                int full = open("/dev/full", O_WRONLY);
                if (full < 0 || dup2(full, fileno(stream)) < 0) { std::abort(); }
                close(full);
            }
        }
    }
    return realWrite(data, size, count, stream);
}

extern "C" int remove(const char* path)
{
    static const auto realRemove = reinterpret_cast<decltype(&remove)>(dlsym(RTLD_NEXT, "remove"));
    int rc = realRemove(path);
    if (control >= 0 && arm == 'B' && stopped && strncmp(path, "item_data.dat.cache", strlen("item_data.dat.cache")) == 0) {
        sem_post(&completed);
    }
    return rc;
}

int main(int argc, char** argv)
{
    if (argc != 3 || sem_init(&completed, 0, 0) != 0) { return 2; }
    RuntimeParam param {};
    param.coParam.processorNum = 2;
    if (InitCJRuntime(&param) != E_OK) { return 2; }
    arm = argv[1][0];
    control = atoi(argv[2]);
    if (kill(getpid(), SIGUSR1) != 0) { return 2; }
    while (sem_wait(&completed) != 0) { if (errno != EINTR) { return 2; } }
    return FiniCJRuntime() == E_OK ? 0 : 2;
}
