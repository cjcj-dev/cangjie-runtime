// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

#ifndef MRT_Z_BARRIER_SET_HPP
#define MRT_Z_BARRIER_SET_HPP

#include "Common/BaseObject.h"
#include "Heap/z/zAddress.hpp"
#include "Heap/z/zAccessBackend.hpp"

namespace MapleRuntime {
class MArray;
class Mutator;
struct ThreadLocalData;
struct ThreadGCData;

class ZBarrierSet {
    static ZBarrierSet* _barrier_set;
public:
    static ZBarrierSet* barrier_set() { return _barrier_set; }
    static void set_barrier_set(ZBarrierSet* barrier_set);

    void on_thread_create(ThreadGCData& data);
    void on_thread_destroy(ThreadGCData& data);
    void on_slowpath_allocation_exit(BaseObject* new_obj);
    void on_thread_attach(ThreadGCData& data, Mutator* owner, ThreadLocalData* native);
    void on_thread_detach(ThreadGCData& data);

    template<DecoratorSet decorators>
    class AccessBarrier {
        using Raw = RawAccessBarrier<decorators>;
        template<DecoratorSet expected> static void verify_decorators_present();
        template<DecoratorSet expected> static void verify_decorators_absent();
        static volatile zpointer* field_addr(BaseObject* base, ptrdiff_t offset);
        static zaddress load_barrier(volatile zpointer* p, zpointer observed);
        static zaddress load_barrier_on_unknown_oop_ref(BaseObject* base, ptrdiff_t offset,
                                                       volatile zpointer* p, zpointer observed);
        static void store_barrier_heap_with_healing(volatile zpointer* p);
        static void store_barrier_heap_without_healing(volatile zpointer* p);
        static void no_keep_alive_store_barrier_heap(volatile zpointer* p);
        static void store_barrier_native_with_healing(volatile zpointer* p);
        static void store_barrier_native_without_healing(volatile zpointer* p);
    public:
        static BaseObject* oop_load_in_heap(volatile zpointer* p);
        static BaseObject* oop_load_in_heap_at(BaseObject* base, ptrdiff_t offset);
        static BaseObject* oop_load_not_in_heap(volatile zpointer* p);
        static void oop_store_in_heap(volatile zpointer* p, BaseObject* value);
        static void oop_store_in_heap_at(BaseObject* base, ptrdiff_t offset, BaseObject* value);
        static void oop_store_not_in_heap(volatile zpointer* p, BaseObject* value);
        static BaseObject* oop_atomic_cmpxchg_in_heap(volatile zpointer* p, BaseObject* compare, BaseObject* value);
        static BaseObject* oop_atomic_cmpxchg_in_heap_at(BaseObject* base, ptrdiff_t offset, BaseObject* compare, BaseObject* value);
        static BaseObject* oop_atomic_cmpxchg_not_in_heap(volatile zpointer* p, BaseObject* compare, BaseObject* value);
        static BaseObject* oop_atomic_xchg_in_heap(volatile zpointer* p, BaseObject* value);
        static BaseObject* oop_atomic_xchg_in_heap_at(BaseObject* base, ptrdiff_t offset, BaseObject* value);
        static BaseObject* oop_atomic_xchg_not_in_heap(volatile zpointer* p, BaseObject* value);
        static zaddress oop_copy_one_barriers(volatile zpointer* dst, volatile zpointer* src);
        static void oop_copy_one(volatile zpointer* dst, volatile zpointer* src);
        static void oop_clear_one(volatile zpointer* dst);
        static void oop_arraycopy_in_heap_no_check_cast(zpointer* dst, zpointer* src, size_t length);
        static void oop_arraycopy_in_heap(zpointer* src, zpointer* dst, size_t length);
        static void value_copy_in_heap(const ValuePayload& src, const ValuePayload& dst);
        static void oop_arraycopy_in_heap(BaseObject* srcObj, std::byte* src,
                                         BaseObject* dstObj, std::byte* dst, size_t length);
        static void value_arraycopy_in_heap(MArray* layout, std::byte* src, std::byte* dst, size_t length,
                                            size_t stride, bool srcHeap, bool dstHeap);
        static bool try_copy_pairs(TypeInfo* component, uintptr_t dst, uintptr_t src, size_t bytes);
        static void struct_copy_one(MArray* layout, std::byte* dst, std::byte* src);
        static void struct_arraycopy_in_heap_no_check_cast(MArray* layout, std::byte* dst, std::byte* src,
                                                      size_t length, size_t stride);
    };
};

class ZBarrierSetRuntime {
public:
    static BaseObject* load_barrier_on_oop_field_preloaded(BaseObject* o, volatile zpointer* p);
    static BaseObject* load_barrier_on_weak_oop_field_preloaded(BaseObject* o, volatile zpointer* p);
    static void store_barrier_on_oop_field_without_healing(volatile zpointer* p);
    static void store_barrier_on_oop_field_without_healing_no_keep_alive(volatile zpointer* p);
};
} // namespace MapleRuntime

#endif
