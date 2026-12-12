// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

#include <cstdint>
#include <cstdio>
#include <dlfcn.h>
#include <thread>

int main(int argc, char** argv)
{
    if (argc != 2) {
        return 2;
    }
    // Run with GLIBC_TUNABLES=glibc.rtld.optional_static_tls=0 to exhaust
    // the optional static surplus and exercise the dynamic descriptor.
    void* base = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    void* other = dlmopen(LM_ID_NEWLM, argv[1], RTLD_NOW | RTLD_LOCAL);
    if (base == nullptr || other == nullptr) {
        std::fprintf(stderr, "load failed: %s\n", dlerror());
        return 3;
    }
    using Getter = uintptr_t (*)();
    auto getBase = reinterpret_cast<Getter>(dlsym(base, "MRT_GetThreadLocalData"));
    auto getOther = reinterpret_cast<Getter>(dlsym(other, "MRT_GetThreadLocalData"));
    if (getBase == nullptr || getOther == nullptr) {
        return 4;
    }
    const auto baseMain = getBase();
    const auto otherMain = getOther();
    bool isolated = false;
    std::thread worker([&] {
        const auto baseWorker = getBase();
        const auto otherWorker = getOther();
        isolated = baseWorker != 0 && otherWorker != 0 && baseWorker != otherWorker &&
                   baseWorker != baseMain && baseWorker != otherMain &&
                   otherWorker != otherMain && otherWorker != baseMain &&
                   getBase() == baseWorker && getOther() == otherWorker;
    });
    worker.join();
    const bool passed = isolated && baseMain != 0 && otherMain != 0 && baseMain != otherMain &&
                        getBase() == baseMain && getOther() == otherMain;
    std::printf("thread and namespace TLS isolation=%d\n", passed);
    dlclose(other);
    dlclose(base);
    return passed ? 0 : 1;
}
