// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

#include "Cangjie.h"
#include "ObjectModel/MObject.h"
#include "Sync/Sync.h"
#include "TypeInfoManager.h"
#include <cstdio>

using namespace MapleRuntime;

namespace {
template<class T> T* NewCarrier()
{
    alignas(TypeInfo) static unsigned char metadata[sizeof(TypeInfo)]{};
    auto* type = reinterpret_cast<TypeInfo*>(metadata);
    type->SetType(TypeKind::TYPE_KIND_CLASS);
    type->SetInstanceSize(sizeof(T) - TYPEINFO_PTR_SIZE);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(reinterpret_cast<uintptr_t>(metadata), sizeof(metadata));
    return reinterpret_cast<T*>(MObject::NewObject(type, sizeof(T), AllocType::MOVEABLE_OBJECT));
}

void* CheckWaitAllocation(void* result)
{
    auto* mutex = NewCarrier<CJMutex>();
    auto* monitor = NewCarrier<CJMonitor>();
    auto* queue = NewCarrier<CJWaitQueue>();
    if (mutex == nullptr || monitor == nullptr || queue == nullptr) {
        return nullptr;
    }

    auto& storage = SyncWeakOopStorage();
    const size_t initial = storage.AllocationCount();
    if (MCC_MutexInit(mutex) != 0 || MCC_WaitQueueForMonitorInit(monitor) != 0) {
        return nullptr;
    }
    MCC_MutexLock(mutex);
    MCC_MonitorNotify(monitor);
    MCC_MonitorNotifyAll(monitor);
    MCC_MutexUnlock(mutex);
    const size_t uncontended = storage.AllocationCount();
    const bool control = MCC_WaitQueueInit(queue) == 0 && storage.AllocationCount() == uncontended + 1;
    std::printf("initial=%zu uncontended=%zu explicit_queue_allocated=%d\n", initial, uncontended, control);
    *static_cast<bool*>(result) = initial == uncontended && control;
    return nullptr;
}
} // namespace

int main()
{
    RuntimeParam params{};
    params.heapParam.heapSize = 64 * 1024;
    params.coParam.processorNum = 4;
    if (InitCJRuntime(&params) != E_OK) {
        return 2;
    }
    bool passed = false;
    auto task = RunCJTask(CheckWaitAllocation, &passed);
    void* result = nullptr;
    const bool completed = task != nullptr && GetTaskRet(task, &result) == E_OK;
    if (task != nullptr) {
        ReleaseHandle(task);
    }
    const bool stopped = FiniCJRuntime() == E_OK;
    return completed && stopped && passed ? 0 : 1;
}
