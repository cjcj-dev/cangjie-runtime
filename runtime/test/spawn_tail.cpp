// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

// Link against the global-export runtime. One processor keeps the child
// queued until its parent's exit transaction has completed.
#include "Cangjie.h"
#include "Mutator/Mutator.h"
#include "Mutator/ThreadSMR.h"
#include "ObjectModel/MObject.h"
#include "TypeInfoManager.h"
#include <cstdio>

using namespace MapleRuntime;

namespace {
struct Transfer {
    CJThreadHandle child = nullptr;
    Mutator* donor = nullptr;
    uintptr_t next = 0;
    size_t available = 0;
    bool passed = false;
};

constexpr size_t bytes = 64;

uintptr_t Allocate()
{
    alignas(TypeInfo) static unsigned char metadata[sizeof(TypeInfo)]{};
    auto* type = reinterpret_cast<TypeInfo*>(metadata);
    type->SetType(TypeKind::TYPE_KIND_CLASS);
    type->SetInstanceSize(bytes - TYPEINFO_PTR_SIZE);
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(reinterpret_cast<uintptr_t>(metadata), sizeof(metadata));
    return reinterpret_cast<uintptr_t>(MObject::NewObject(type, bytes, AllocType::MOVEABLE_OBJECT));
}

void* Child(void* arg)
{
    auto& transfer = *static_cast<Transfer*>(arg);
    auto* buffer = Mutator::GetMutator()->tlab();
    const auto available = buffer->TLABFree();
    const auto address = Allocate();
    ThreadsListHandle list;
    transfer.passed = list.includes(transfer.donor) && transfer.donor->IsGCDetached() &&
        buffer != transfer.donor->tlab() && transfer.donor->tlab()->TLABSize() == 0 &&
        available == transfer.available && available >= bytes && address == transfer.next &&
        buffer->TLABFree() == available - bytes;
    std::printf("parent tail=%zu child tail=%zu contiguous=%d\n",
                transfer.available, available, address == transfer.next);
    return nullptr;
}

void* Parent(void* arg)
{
    auto& transfer = *static_cast<Transfer*>(arg);
    transfer.next = Allocate() + bytes;
    transfer.donor = Mutator::GetMutator();
    transfer.available = transfer.donor->tlab()->TLABFree();
    transfer.child = RunCJTask(Child, arg);
    return nullptr;
}

bool Join(CJThreadHandle task)
{
    if (!task) { return false; }
    void* result = nullptr;
    bool ok = GetTaskRet(task, &result) == E_OK;
    ReleaseHandle(task);
    return ok;
}
} // namespace

int main()
{
    RuntimeParam params{};
    params.heapParam.heapSize = 64 * 1024;
    params.coParam.processorNum = 1;
    if (InitCJRuntime(&params) != E_OK) { return 2; }
    Transfer transfer;
    bool completed = Join(RunCJTask(Parent, &transfer)) && Join(transfer.child);
    return FiniCJRuntime() == E_OK && completed && transfer.passed ? 0 : 1;
}
