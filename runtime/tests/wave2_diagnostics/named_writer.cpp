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
sem_t completed, switchDirectory, switched;
const char* nextDirectory;
thread_local bool stopped = false;

void Wait(sem_t& event)
{
    while (sem_wait(&event) != 0) { if (errno != EINTR) { std::abort(); } }
}

const char* Leaf(const char* path)
{
    const char* slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

void Pause(const char* path)
{
    char resume;
    if (dprintf(control, "%s\n", path) < 0 || read(control, &resume, 1) != 1) { std::abort(); }
    if (nextDirectory) {
        sem_post(&switchDirectory);
        Wait(switched);
    }
}
}

// Interpose both API forms so the same observer runs on either runtime.
template<typename Publish>
int ObservePublish(const char* from, const char* to, Publish publish)
{
    if (control < 0 || strcmp(Leaf(to), "item_data.dat") != 0) { return publish(); }
    if (arm != 'A') { std::abort(); }
    Pause(from); // A has closed its complete profile.
    const int rc = publish();
    if (rc != 0 && !nextDirectory) { std::abort(); }
    // On failure the runtime still has to clean up its pending entry.
    if (rc == 0) { sem_post(&completed); }
    return rc;
}

extern "C" int rename(const char* from, const char* to)
{
    static const auto realRename = reinterpret_cast<decltype(&rename)>(dlsym(RTLD_NEXT, "rename"));
    return ObservePublish(from, to, [&]() { return realRename(from, to); });
}

extern "C" int renameat(int fromDir, const char* from, int toDir, const char* to)
{
    static const auto realRename = reinterpret_cast<decltype(&renameat)>(dlsym(RTLD_NEXT, "renameat"));
    return ObservePublish(from, to, [&]() { return realRename(fromDir, from, toDir, to); });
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

void ObserveCleanup(const char* path)
{
    if (control >= 0 && strncmp(Leaf(path), "item_data.dat.cache", strlen("item_data.dat.cache")) == 0) {
        sem_post(&completed);
    }
}

extern "C" int remove(const char* path)
{
    static const auto realRemove = reinterpret_cast<decltype(&remove)>(dlsym(RTLD_NEXT, "remove"));
    const int rc = realRemove(path);
    ObserveCleanup(path);
    return rc;
}

extern "C" int unlink(const char* path)
{
    static const auto realUnlink = reinterpret_cast<decltype(&unlink)>(dlsym(RTLD_NEXT, "unlink"));
    const int rc = realUnlink(path);
    ObserveCleanup(path);
    return rc;
}

extern "C" int unlinkat(int dir, const char* path, int flags)
{
    static const auto realUnlink = reinterpret_cast<decltype(&unlinkat)>(dlsym(RTLD_NEXT, "unlinkat"));
    const int rc = realUnlink(dir, path, flags);
    ObserveCleanup(path);
    return rc;
}

int main(int argc, char** argv)
{
    if ((argc != 3 && argc != 4) || sem_init(&completed, 0, 0) != 0 ||
        sem_init(&switchDirectory, 0, 0) != 0 || sem_init(&switched, 0, 0) != 0) { return 2; }
    RuntimeParam param {};
    param.coParam.processorNum = 2;
    if (InitCJRuntime(&param) != E_OK) { return 2; }
    arm = argv[1][0];
    nextDirectory = argc == 4 ? argv[3] : nullptr;
    control = atoi(argv[2]);
    if (kill(getpid(), SIGUSR1) != 0) { return 2; }
    if (nextDirectory) {
        Wait(switchDirectory); // The runtime signal thread is inside Pause().
        if (chdir(nextDirectory) != 0) { return 2; }
        sem_post(&switched);
    }
    Wait(completed);
    return FiniCJRuntime() == E_OK ? 0 : 2;
}
