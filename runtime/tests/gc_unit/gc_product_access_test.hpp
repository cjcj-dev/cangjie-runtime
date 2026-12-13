// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
#pragma once
#include "Heap/z/zCollectedHeap.hpp"
#include "Mutator/MutatorManager.h"
#include "Common/OopStorage.h"
namespace MapleRuntime {
class ZCollectedHeapTest {
public:
    static ZBarrierSet* BarrierOwner() { return &ZCollectedHeap::heap()->_barrier_set; }
    static void SetWorkers(int32_t count) { ZCollectedHeap::heap()->_concurrent_gc_threads = count; }
};
class MutatorManagerTest {
public:
    // Resume an optimistic admission after its first gate check. Select the
    // occupied slot explicitly so the collision is independent of TLS placement.
    static bool TryPublishCollidingReader(MutatorManager& manager, ThreadLocalData* outer)
    {
        return manager.TryPublishReader(manager.CarrierReaderSlot(outer), ThreadLocal::GetThreadLocalData());
    }
    static void ParkOnCarrier(Mutator& owner) { MutatorManager::CacheCarrierMutator(&owner); }
    static size_t RegistrySize(MutatorManager& manager) {
        size_t nativeThreads = 0;
        manager.VisitAllMutators([&](Mutator& mutator) {
            if (mutator.GetCjthreadPtr() == nullptr) { ++nativeThreads; }
        });
        return nativeThreads;
    }
};
class OopStorageTest {
public:
    static size_t BlockCount(const OopStorage& storage) {
        std::lock_guard<std::mutex> lock(storage.mutex);
        return storage.activeArray->blocks.size();
    }
    static size_t ConcurrentIterations(const OopStorage& storage) {
        std::lock_guard<std::mutex> lock(storage.mutex);
        return storage.concurrentIterationCount;
    }
};
}
