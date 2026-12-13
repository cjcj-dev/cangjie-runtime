// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#ifndef MRT_CONCURRENCY_MODEL_H
#define MRT_CONCURRENCY_MODEL_H

#include <cstdint>
#include <list>
#include <mutex>
#include <sys/types.h>
#include <unistd.h>

#include "Mutator/Mutator.h"
#include "RuntimeConfig.h"
#include "CjScheduler.h"

namespace MapleRuntime {
/**
 * Data structure to save arguments when creating a thread.
 * There are three types of thread to be created.
 * 1. create the main thread;
 * 2. create a thread with a future;
 * 3. create a thread without a future,
 *    where a closure structure `{void *fnGeneric, void *fnInst, captured_var1, ..., captured_varN}` will be saved.
 */
using LWTData = struct {
    BaseObject* execute; // Managed execute closure (exclusive) or null; native fn lives in fn
    void* fn;  // Native entry or TypeInfo; never a managed root
    BaseObject* obj; // Pointer of a Cangjie object;
               // future or env of closure
    BaseObject* threadObject;   // Cangjie class Thread in std/core; never TypeInfo
    TypeInfo* futureTi; // Native generic environment for NoReturn; never a managed root
};
// CJThread COARGS_SIZE_MAX reserves at least five pointer-sized fields.
static_assert(sizeof(LWTData) == 5 * sizeof(void*), "Keep the CJThread argument capacity in sync");
// CJThread carrier counterpart of ZNMethod: iteration holds the carrier lock.
class CJThreadRoot {
public:
    CJThreadRoot(LWTData& data, uintptr_t& color) : data(data), color(color) {}
    bool is_armed() const;
    uintptr_t saved_color() const { return color; }
    void guard_with(uintptr_t value) { __atomic_store_n(&color, value, __ATOMIC_RELEASE); }
    void entry_barrier();
    void oops_do(const RootVisitor& visitor);
private:
    LWTData& data;
    uintptr_t& color;
};
void VisitCJThreadRoots(const std::function<void(CJThreadRoot&)>& visitor);
void CJThreadRootEntryBarrier();
void CJThreadRootEntryBarrier(void* thread);
void StoreCJThreadObject(void* object);
struct ConcurrencyTask; // Task depends on the implementation of ConcurrencyModel

// ConcurrencyModel is an abstraction for runtime to implement concurrency.
class ConcurrencyModel {
public:
    // Get thread-local mutator according to concurrency model
    static Mutator* GetMutator();
    static void SetMutator(Mutator* mutator);

    ConcurrencyModel() = default;
    virtual ~ConcurrencyModel() = default;

    virtual void Init(const ConcurrencyParam, ScheduleType) {}
    virtual void Fini() {}
    virtual void VisitGCRoots(RootVisitor* visitorHandle) = 0;
    virtual void* GetThreadScheduler() const
    {
        std::abort();
    }
    virtual size_t GetReservedStackSize() const { std::abort(); }
    virtual bool GetStackGuardCheckFlag() const { std::abort(); }
    virtual uint32_t GetProcessorNum() const { return 1; };

protected:
    void* scheduler{ nullptr };
    size_t reservedStackSize{ 0 };
    bool stackGuardCheck{ false };
};
} // namespace MapleRuntime
#endif // MRT_CONCURRENCY_MODEL_H
