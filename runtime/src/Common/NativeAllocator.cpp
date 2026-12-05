// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include <new>
#ifdef _WIN64
#include <windows.h>
#else
#include <sys/mman.h>
#endif

#include "NativeAllocator.h"
#include "Mutator/ThreadLocal.h"

namespace MapleRuntime {
void* NativeAllocator::MapPages(size_t bytes)
{
#ifdef _WIN64
    void* pages = VirtualAlloc(nullptr, bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    CHECK_DETAIL(pages != nullptr, "VirtualAlloc native pages failed");
#else
    void* pages = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK_DETAIL(pages != MAP_FAILED, "mmap native pages failed: %d", errno);
#endif
    return pages;
}

void NativeAllocator::UnmapPages(void* address, size_t bytes)
{
#ifdef _WIN64
    CHECK_DETAIL(VirtualFree(address, 0, MEM_RELEASE), "VirtualFree native pages failed");
#else
    CHECK_DETAIL(munmap(address, bytes) == 0, "munmap native pages failed: %d", errno);
#endif
}

void* NativeAllocator::NativeAlloc(size_t bytes)
{
    // SizeManager::Index(0) underflows to SIZE_MAX (BUG-24). A 0-byte request
    // has no size class; return null. NativeFree(nullptr, 0) is the pair.
    if (bytes == 0) {
        return nullptr;
    }
    if (bytes > MAX_BYTES) {
        return MapPages(bytes);
    }
    MapleRuntime::ThreadLocalData* tlData = MapleRuntime::ThreadLocal::GetThreadLocalData();
    if (tlData->threadCache == nullptr) {
        tlData->threadCache = new (std::nothrow) ThreadCache();
        CHECK_DETAIL(tlData->threadCache != nullptr, "new alloc threadCache failed");
        // Arm the TLS dtor so a raw pthread that only NativeAlloc's still flushes.
        ThreadLocal::InitializeCleaner();
    }
    return reinterpret_cast<ThreadCache*>(tlData->threadCache)->Allocate(bytes);
}

void NativeAllocator::NativeFree(void* ptr, size_t bytes)
{
    if (ptr == nullptr || bytes == 0) {
        return;
    }
    if (bytes > MAX_BYTES) {
        UnmapPages(ptr, bytes);
        return;
    }
    MapleRuntime::ThreadLocalData* tlData = MapleRuntime::ThreadLocal::GetThreadLocalData();
    if (tlData->threadCache == nullptr) {
        tlData->threadCache = new (std::nothrow) ThreadCache();
        CHECK_DETAIL(tlData->threadCache != nullptr, "new alloc threadCache failed");
        ThreadLocal::InitializeCleaner();
    }
    reinterpret_cast<ThreadCache*>(tlData->threadCache)->Deallocate(ptr, bytes);
}
}