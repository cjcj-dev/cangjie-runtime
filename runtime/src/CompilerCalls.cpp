// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include "Heap/z/zAccess.hpp"
#include "Heap/Allocator/LocalObjectAllocator.h"
#include "Mutator/MutatorManager.h"
#include "Heap/z/zRootsIterator.hpp"
#include "CompilerCalls.h"
#include "Heap/shared/stringdedup/stringDedup.hpp"
#include "Heap/z/zBarrierSet.hpp"
#include "Mutator/ThreadLocal.h"
#include "Mutator/VMOperation.h"

#include "Base/CString.h"
#include "Heap/z/zStat.hpp"
#include "Base/Log.h"
#include "Base/LogFile.h"
#include "Common/BaseObject.h"
#include "ObjectModel/FieldInfo.h"

// module interfaces
#include "ObjectManager.inline.h"
#include "ObjectModel/MethodInfo.h"
#if defined(__linux__) || defined(hongmeng) || defined(__APPLE__)
#include "SignalManager.h"
#endif
#include "Common/ScopedObjectAccess.h"
#include "ExceptionManager.inline.h"
#include "Heap/z/zBarrier.hpp"
#include "Heap/z/zPage.hpp"
#include "Heap/z/zRememberedSet.hpp"
#include "Heap/z/zCollectedHeap.hpp"
#include "Heap/z/zDriver.hpp"
#include "Heap/z/zStat.hpp"
#include "Heap/z/zHeap.hpp"
#include "Heap/z/zJNICritical.hpp"
#include "Heap/z/zAddress.inline.hpp"
#include "Heap/z/zGenerationId.hpp"
#include "Loader/ElfUnloadQuiescence.h"
#include "Mutator/Mutator.h"
#include "HeapManager.inline.h"
#include "LoaderManager.h"
#include "TypeInfoManager.h"
#include "ObjectModel/Field.inline.h"
#include "ObjectModel/MArray.inline.h"
#include "ObjectModel/RefField.inline.h"
#include <atomic>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <algorithm>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
#include "Sync/Sync.h"
#include "UnwindStack/GcStackInfo.h"
#include "ThreadCreatorInfo.h"
#include "CpuProfiler/CpuProfiler.h"
#ifdef __OHOS__
#include "schedule.h"
#endif

namespace MapleRuntime {


// ZGC zBarrierSetRuntime.cpp:29-39: the slow tier consumes the value
// already observed by the compiled load, even if another store changed *p.
extern "C" MRT_EXPORT ObjectPtr CJ_MCC_LoadBarrierOnOopFieldPreloaded(ObjectPtr o, volatile zpointer* p)
{
    return ZBarrierSetRuntime::load_barrier_on_oop_field_preloaded(o, p);
}

extern "C" MRT_EXPORT ObjectPtr CJ_MCC_LoadBarrierOnWeakOopFieldPreloaded(ObjectPtr o, volatile zpointer* p)
{
    return ZBarrierSetRuntime::load_barrier_on_weak_oop_field_preloaded(o, p);
}

// ZGC zBarrierSetRuntime.cpp: store-only slow tiers return before the store.
extern "C" MRT_EXPORT void CJ_MCC_StoreBarrierOnHeapField(volatile zpointer* slot)
{
    ZBarrierSetRuntime::store_barrier_on_oop_field_without_healing(slot);
}

extern "C" MRT_EXPORT void CJ_MCC_StoreBarrierOnHeapFieldNoKeepAlive(volatile zpointer* slot)
{
    ZBarrierSetRuntime::store_barrier_on_oop_field_without_healing_no_keep_alive(slot);
}

// Keep all buffer layout exports for old objects and targets without the fixed
// x86_64 Linux GNU LP64 table checked in zStoreBarrierBuffer.hpp. Thread, mask,
// and the thread-to-buffer offset are compile-time constants, checked in
// ThreadLocal.h and zThreadLocalData.hpp against ThreadGCDataABI
// (ZGC zThreadLocalData.hpp:115-133; zBarrierSetAssembler_x86.cpp:478).
extern "C" MRT_EXPORT const uintptr_t g_cjStoreBarrierBufferCurrentOffset = StoreBarrierBuffer::current_offset();
extern "C" MRT_EXPORT const uintptr_t g_cjStoreBarrierBufferBufferOffset = StoreBarrierBuffer::buffer_offset();
extern "C" MRT_EXPORT const uintptr_t g_cjStoreBarrierEntrySize = sizeof(StoreBarrierEntry);
extern "C" MRT_EXPORT const uintptr_t g_cjStoreBarrierEntryPOffset = StoreBarrierEntry::p_offset();
extern "C" MRT_EXPORT const uintptr_t g_cjStoreBarrierEntryPrevOffset = StoreBarrierEntry::prev_offset();

static bool IsGlobalStruct(const ObjectPtr basePtr, MAddress field)
{
#if defined(__aarch64__) && !defined(__ANDROID__)
    // On aarch64, flag of the global variable is recorded on the highest bit of "field".
    // This has no impact on the consistency of versions.
    constexpr uintptr_t globalFlag = 1ULL << 63;
    return (static_cast<uintptr_t>(field) & globalFlag) != 0;
#else
    // On other platforms, base pointer of the field with value "1" means it's a global struct.
    constexpr uintptr_t globalFlag = 0x1;
    return (reinterpret_cast<uintptr_t>(basePtr) & globalFlag) != 0;
#endif
}
// runtime interfaces provided to compiler for code generation.
// The compiler should only call MCC_* to access runtime functions.
// MCC_* calls follows C standard calling convention.

extern "C" ObjRef MCC_NewObject(const TypeInfo* klass, MSize size)
{
    DCHECK(size == (AlignUp<size_t>(klass->GetInstanceSize(), 8) + TYPEINFO_PTR_SIZE)); // 8-byte alignment
    ObjRef obj = ObjectManager::NewObject(klass, size);
    if (obj == nullptr) {
        VLOG(REPORT, "Allocating object %s (%" PRIu32 " B) failed and throw OutOfMemoryError", klass->GetName(), size);
        ExceptionManager::CheckAndThrowPendingException("ObjectManager::NewObject return nullptr");
        return {};
    }
    ZBarrierSet::barrier_set()->on_slowpath_allocation_exit(obj);
    return obj;
}

extern "C" ObjRef MCC_NewWeakRefObject(const TypeInfo* klass, MSize size)
{
    DCHECK(size == (AlignUp<size_t>(klass->GetInstanceSize(), 8) + TYPEINFO_PTR_SIZE)); // 8-byte alignment
    ObjRef obj = ObjectManager::NewWeakRefObject(klass, size);
    if (obj == nullptr) {
        VLOG(REPORT, "Allocating weak reference %s (%" PRIu32 " B) failed and throw OutOfMemoryError",
             klass->GetName(), size);
        ExceptionManager::CheckAndThrowPendingException("ObjectManager::NewWeakRefObject return nullptr");
        return {};
    }
    return obj;
}

extern "C" ObjRef MCC_NewPinnedObject(const TypeInfo* klass, MSize size)
{
    DCHECK(size == (AlignUp<size_t>(klass->GetInstanceSize(), 8) + TYPEINFO_PTR_SIZE)); // 8-byte alignment
    ObjRef obj = ObjectManager::NewPinnedObject(klass, size);
    if (obj == nullptr) {
        VLOG(REPORT, "Allocating object %s (%" PRIu32 " B) failed and throw OutOfMemoryError", klass->GetName(), size);
        ExceptionManager::CheckAndThrowPendingException("ObjectManager::NewPinnedObject return nullptr");
        return nullptr;
    }
    ZBarrierSet::barrier_set()->on_slowpath_allocation_exit(obj);
    return obj;
}


// Register on normal return from the root Object.init, before a derived init continues.
extern "C" ObjRef MCC_OnFinalizerCreated(ObjRef ref)
{
    return static_cast<ObjRef>(ref->OnFinalizerCreated());
}
extern "C" ArrayRef MCC_NewArray(const TypeInfo* arrayInfo, MIndex nElems)
{
    ArrayRef array = ObjectManager::NewArray(static_cast<MIndex>(nElems), arrayInfo);
    if (array == nullptr) {
        VLOG(REPORT, "Allocating array %s length %zu failed and throw OutOfMemoryError", arrayInfo->GetName(), nElems);
        ExceptionManager::CheckAndThrowPendingException("ObjectManager::NewArray return nullptr");
        return {};
    }
    // Only bounded arrays are allocation dominators in the AOT compiler.
    if (array->GetMArraySize() <= MArray::LARGE_ARRAY_INIT_SEGMENT_SIZE) {
        ZBarrierSet::barrier_set()->on_slowpath_allocation_exit(array);
    }
    return array;
}

extern "C" ArrayRef MCC_NewObjArray(const TypeInfo* arrayInfo, MIndex nElems)
{
    ArrayRef array = ObjectManager::NewObjArray(nElems, arrayInfo);
    if (array == nullptr) {
        VLOG(REPORT, "Allocating array %s length %zu failed and throw OutOfMemoryError", arrayInfo->GetName(), nElems);
        ExceptionManager::CheckAndThrowPendingException("ObjectManager::NewObjArray return nullptr");
        return {};
    }
    // Only bounded arrays are allocation dominators in the AOT compiler.
    if (array->GetMArraySize() <= MArray::LARGE_ARRAY_INIT_SEGMENT_SIZE) {
        ZBarrierSet::barrier_set()->on_slowpath_allocation_exit(array);
    }
    return array;
}

extern "C" ArrayRef MCC_NewArray8(const TypeInfo* arrayInfo, MIndex nElems)
{
    ArrayRef array = ObjectManager::NewKnownWidthArray(nElems, arrayInfo, ObjectManager::ArrayElemBits::ELEM_8B);
    if (array == nullptr) {
        VLOG(REPORT, "Allocating array %s length %zu failed and throw OutOfMemoryError", arrayInfo->GetName(), nElems);
        ExceptionManager::CheckAndThrowPendingException("ObjectManager::NewKnownWidthArray return nullptr");
        return {};
    }
    // Only bounded arrays are allocation dominators in the AOT compiler.
    if (array->GetMArraySize() <= MArray::LARGE_ARRAY_INIT_SEGMENT_SIZE) {
        ZBarrierSet::barrier_set()->on_slowpath_allocation_exit(array);
    }
    return array;
}

extern "C" ArrayRef MCC_NewArray16(const TypeInfo* arrayInfo, MIndex nElems)
{
    ArrayRef array = ObjectManager::NewKnownWidthArray(nElems, arrayInfo, ObjectManager::ArrayElemBits::ELEM_16B);
    if (array == nullptr) {
        VLOG(REPORT, "Allocating array %s length %zu failed and throw OutOfMemoryError", arrayInfo->GetName(), nElems);
        ExceptionManager::CheckAndThrowPendingException("ObjectManager::NewKnownWidthArray(16B) return nullptr");
        return {};
    }
    // Only bounded arrays are allocation dominators in the AOT compiler.
    if (array->GetMArraySize() <= MArray::LARGE_ARRAY_INIT_SEGMENT_SIZE) {
        ZBarrierSet::barrier_set()->on_slowpath_allocation_exit(array);
    }
    return array;
}

extern "C" ArrayRef MCC_NewArray32(const TypeInfo* arrayInfo, MIndex nElems)
{
    ArrayRef array = ObjectManager::NewKnownWidthArray(nElems, arrayInfo, ObjectManager::ArrayElemBits::ELEM_32B);
    if (array == nullptr) {
        VLOG(REPORT, "Allocating array %s length %zu failed and throw OutOfMemoryError", arrayInfo->GetName(), nElems);
        ExceptionManager::CheckAndThrowPendingException("ObjectManager::NewKnownWidthArray(32B) return nullptr");
        return {};
    }
    // Only bounded arrays are allocation dominators in the AOT compiler.
    if (array->GetMArraySize() <= MArray::LARGE_ARRAY_INIT_SEGMENT_SIZE) {
        ZBarrierSet::barrier_set()->on_slowpath_allocation_exit(array);
    }
    return array;
}

extern "C" ArrayRef MCC_NewArray64(const TypeInfo* arrayInfo, MIndex nElems)
{
    ArrayRef array = ObjectManager::NewKnownWidthArray(nElems, arrayInfo, ObjectManager::ArrayElemBits::ELEM_64B);
    if (array == nullptr) {
        VLOG(REPORT, "Allocating array %s length %zu failed and throw OutOfMemoryError", arrayInfo->GetName(), nElems);
        ExceptionManager::CheckAndThrowPendingException("ObjectManager::NewKnownWidthArray(64B) return nullptr");
        return {};
    }
    // Only bounded arrays are allocation dominators in the AOT compiler.
    if (array->GetMArraySize() <= MArray::LARGE_ARRAY_INIT_SEGMENT_SIZE) {
        ZBarrierSet::barrier_set()->on_slowpath_allocation_exit(array);
    }
    return array;
}

// Non-heap destination of a reference store, once the caller has classified
// the slot as outside every heap reservation.  ZGC selects the in-heap or
// not-in-heap store barrier exactly once (zBarrierSet.inline.hpp:245-266);
// callers must not re-run Heap::IsHeapAddress on this path.
static inline void WriteNonHeapRefField(const ObjectPtr ref, const ObjectPtr obj, RefField<false>* field)
{
    if (IsGlobalStruct(obj, reinterpret_cast<MAddress>(field))) {
        NativeAccess<>::oop_store(&(NativeSlotAt(static_cast<void*>(field))), ref); // Global field is root storage.
        return;
    }
    // The remaining value-type field is a stack/plain slot ($BP == 0).
    // ZUncoloredRoot's carrier stays uncolored; global storage was selected above.
    StorePlain(RootSlotAt(static_cast<void*>(field)), from_object(ref));
}

template<bool weak>
static void WriteRefField(const ObjectPtr ref, const ObjectPtr obj, RefField<false>* field)
{
    // arrayinit2: compiler GEP of coloured base yields coloured field place; strip before use.
    ObjectPtr plainObj = obj;
    RefField<false>* plainField = field;
    ObjectPtr plainRef = ref;
    // Storage class is determined by the destination slot.  The compiler may
    // pass a null/opaque holder for a GEP into a managed object; classifying by
    // that holder would misroute a heap slot through RootSlot::StorePlain.
    // IsGlobalStruct cannot overlap this branch for a valid compiler call:
    // x86_64/Android use base==1 only for a global-var struct argument, while
    // non-Android AArch64 tags that global field address itself.  Both storage
    // forms are outside Heap.  Keeping the heap-slot decision authoritative
    // also fails safe for a malformed contradictory pair.
    if (Heap::IsHeapAddress(plainField)) {
        if constexpr (weak) {
            HeapAccess<ON_WEAK_OOP_REF>::oop_store(&(*plainField), plainRef);
        } else {
            HeapAccess<>::oop_store(&(*plainField), plainRef);
        }
        return;
    }
    WriteNonHeapRefField(plainRef, plainObj, plainField);
}

// ZGC zBarrierSet.inline.hpp:232-242: known-strength accessors select statically.
extern "C" void MCC_WriteRefField_Strong(const ObjectPtr ref, const ObjectPtr obj, RefField<false>* field)
{
    WriteRefField<false>(ref, obj, field);
}

extern "C" void MCC_WriteRefField_Weak(const ObjectPtr ref, const ObjectPtr obj, RefField<false>* field)
{
    WriteRefField<true>(ref, obj, field);
}

// ZGC zBarrierSet.inline.hpp:211-255: only unknown-strength access resolves
// the referent property at runtime, before selecting a barrier entry.
extern "C" void MCC_WriteRefField(const ObjectPtr ref, const ObjectPtr obj, RefField<false>* field)
{
    if (Heap::IsHeapAddress(field)) {
        HeapAccess<ON_UNKNOWN_OOP_REF>::oop_store_at(obj,
            reinterpret_cast<uintptr_t>(field) - reinterpret_cast<uintptr_t>(obj), ref);
    } else {
        // Already classified as non-heap; skip WriteRefField's second range scan.
        WriteNonHeapRefField(ref, obj, field);
    }
}

static constexpr size_t kObjHeaderSize = sizeof(BaseObject);

static ALWAYS_INLINE TypeInfo* ReadTypeInfoFast(const ObjectPtr obj)
{
#if !defined(__arm__) && defined(__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
    // BaseObject::stateWord sits at offset 0 with TypeInfo* in the low 48 bits.
    // Reading the 64-bit header directly avoids out-of-line BaseObject::GetTypeInfo().
    uint64_t header;
    __builtin_memcpy(&header, obj, sizeof(header));
    return reinterpret_cast<TypeInfo*>(header & ((uint64_t{1} << StateWord::ADDRESS_BIT_COUNT) - 1));
#else
    return obj->GetTypeInfo();
#endif
}

static ALWAYS_INLINE bool TryExtractObjectInlineMask(const ObjectPtr layoutObj, TypeInfo* layoutTi,
                                                     uintptr_t rangeStart, size_t size,
                                                     uint64_t& outMask, size_t& outLeadBytes)
{
    if (!layoutTi->HasRefField()) {
        outMask = 0;
        outLeadBytes = 0;
        return true;
    }
    if (LIKELY(!layoutTi->IsRawArray())) {
        const GCTib tib = layoutTi->GetGCTib();
        if (UNLIKELY(!tib.IsGCTibWord())) {
            return false;
        }
        outMask = ZValueCopy::ExtractInlineTibMask(
            tib, reinterpret_cast<uintptr_t>(layoutObj) + kObjHeaderSize, rangeStart, size, outLeadBytes);
        return true;
    }
    TypeInfo* component = layoutTi->GetComponentTypeInfo();
    if (UNLIKELY(!component->IsStructType())) {
        return false;
    }
    if (!component->HasRefField()) {
        outMask = 0;
        outLeadBytes = 0;
        return true;
    }
    const GCTib tib = component->GetGCTib();
    if (UNLIKELY(!tib.IsGCTibWord())) {
        return false;
    }
    const auto* mArray = reinterpret_cast<const MArray*>(layoutObj);
    const MIndex arrayLen = mArray->GetLength();
    const uintptr_t contentAddr = reinterpret_cast<uintptr_t>(layoutObj) + MArray::GetContentOffset();
    const size_t elemSize = MArray::GetElementSize(component);
    if (UNLIKELY(elemSize == 0 || rangeStart < contentAddr)) {
        return false;
    }
    const size_t elemIdx = (rangeStart - contentAddr) / elemSize;
    if (UNLIKELY(elemIdx >= static_cast<size_t>(arrayLen))) {
        return false;
    }
    const uintptr_t elemStart = contentAddr + elemIdx * elemSize;
    if (UNLIKELY(rangeStart + size > elemStart + elemSize)) {
        return false;
    }
    outMask = ZValueCopy::ExtractInlineTibMask(tib, elemStart, rangeStart, size, outLeadBytes);
    return true;
}

static ATTR_NO_INLINE void WriteStructFieldSlow(ObjectPtr plainObj, MAddress plainDst, size_t dstLen,
                                                MAddress plainSrc, size_t srcLen, GCTib gctib)
{
    if (Heap::IsHeapAddress(plainDst)) {
        HeapAccess<>::value_copy(ValuePayload(reinterpret_cast<std::byte*>(plainSrc), srcLen),
        ValuePayload(reinterpret_cast<std::byte*>(plainDst), dstLen, gctib, ValuePayload::Kind::Heap));
        return;
    }
    if (IsGlobalStruct(plainObj, plainDst)) {
        NativeAccess<>::value_copy(ValuePayload(reinterpret_cast<std::byte*>(plainSrc), srcLen),
        ValuePayload(reinterpret_cast<std::byte*>(plainDst), dstLen, gctib, ValuePayload::Kind::Native));
        return;
    }
    CHECK_DETAIL(memmove_s(reinterpret_cast<void*>(plainDst), dstLen,
                           reinterpret_cast<const void*>(plainSrc), srcLen) == EOK,
                 "plain value struct write failed");
}

extern "C" void MCC_WriteStructField(ObjectPtr obj, MAddress dst, size_t dstLen, MAddress src, size_t srcLen,
                                     GCTib gctib)
{
    ObjectPtr plainObj = obj;
    MAddress plainDst = dst;
    MAddress plainSrc = src;
    CHECK_DETAIL((plainDst != 0u && plainSrc != 0u), "MCC_WriteStructField wrong parameter, dst: %p src: %p", plainDst,
                 plainSrc);
    if (LIKELY(g_cjHeapRangeCount == 1)) {
        const uintptr_t base = g_cjHeapRangeStart[0];
        const uintptr_t span = g_cjHeapRangeEnd[0] - base;
        if (LIKELY((plainDst - base) < span)) {
            if (LIKELY(srcLen <= dstLen && gctib.IsGCTibWord())) {
                size_t leadBytes = 0;
                const uint64_t mask = ZValueCopy::ExtractInlineTibMask(gctib, plainDst, plainDst, srcLen, leadBytes);
                if (LIKELY(!((plainSrc - base) < span))) {
                    ZValueCopy::copy_inline_bitmap<ValuePayload::Kind::Uncolored, ValuePayload::Kind::Heap>(
                        reinterpret_cast<std::byte*>(plainDst), reinterpret_cast<std::byte*>(plainSrc),
                        srcLen, mask, leadBytes);
                } else {
                    ZValueCopy::copy_inline_bitmap<ValuePayload::Kind::Heap, ValuePayload::Kind::Heap>(
                        reinterpret_cast<std::byte*>(plainDst), reinterpret_cast<std::byte*>(plainSrc),
                        srcLen, mask, leadBytes);
                }
                return;
            }
        } else if (IsGlobalStruct(plainObj, plainDst)) {
            if (LIKELY(srcLen <= dstLen && gctib.IsGCTibWord())) {
                size_t leadBytes = 0;
                const uint64_t mask = ZValueCopy::ExtractInlineTibMask(gctib, plainDst, plainDst, srcLen, leadBytes);
                if (LIKELY(!((plainSrc - base) < span))) {
                    ZValueCopy::copy_inline_bitmap<ValuePayload::Kind::Uncolored, ValuePayload::Kind::Native>(
                        reinterpret_cast<std::byte*>(plainDst), reinterpret_cast<std::byte*>(plainSrc),
                        srcLen, mask, leadBytes);
                } else {
                    ZValueCopy::copy_inline_bitmap<ValuePayload::Kind::Heap, ValuePayload::Kind::Native>(
                        reinterpret_cast<std::byte*>(plainDst), reinterpret_cast<std::byte*>(plainSrc),
                        srcLen, mask, leadBytes);
                }
                return;
            }
        } else {
            CHECK_DETAIL(srcLen <= dstLen, "plain value struct write failed");
            ZValueCopy::copy_primitive_fast(reinterpret_cast<std::byte*>(plainDst),
                                            reinterpret_cast<const std::byte*>(plainSrc), srcLen);
            return;
        }
    }
    WriteStructFieldSlow(plainObj, plainDst, dstLen, plainSrc, srcLen, gctib);
}

extern "C" void MCC_WriteStaticRef(const ObjectPtr ref, NativeSlot* field)
{
    MAddress address = reinterpret_cast<MAddress>(field);
    NativeAccess<>::oop_store(&(NativeSlotAt(address)), ref);
}

extern "C" void MCC_WriteStaticStruct(MAddress dst, size_t dstLen, MAddress src, size_t srcLen, const GCTib gcTib)
{
    MAddress plainDst = dst;
    MAddress plainSrc = src;
    CHECK_DETAIL((plainDst != 0u && plainSrc != 0u), "MCC_WriteStaticStruct wrong parameter, dst: %p src: %p", plainDst,
                 plainSrc);
    NativeAccess<>::value_copy(ValuePayload(reinterpret_cast<std::byte*>(plainSrc), srcLen),
        ValuePayload(reinterpret_cast<std::byte*>(plainDst), dstLen, gcTib, ValuePayload::Kind::Native));
}

#ifndef CJCJ_SELFHOST_TYPEINFO_LEAF // cjcj-runtime rt_obj defines these via Pure-Cangjie ABI (CjcjSelfhost.cmake)
extern "C" TypeInfo* MCC_GetObjClass(const ObjectPtr obj)
{
    // it may be better by installing load barrier.
    return obj->GetTypeInfo();
}

extern "C" TypeInfo* MCC_GetTypeForAny(const ObjectPtr obj) { return obj->GetTypeInfo(); }

extern "C" bool MCC_IsWrapperClassForAutoEnv(const TypeInfo* ti)
{
    const char* tiName = ti->GetName();
    const char* targetPattern = ":$Cw$";
    const char *p = strchr(tiName, ':');
    if (p == nullptr) {
        return false;
    } else if (strncmp(p, targetPattern, strlen(targetPattern)) == 0) {
        return true;
    } else {
        return false;
    }
}
#else
extern "C" bool _CN6rt_obj29rtObjIsWrapperClassForAutoEnvHPu(const TypeInfo* ti);
#endif // CJCJ_SELFHOST_TYPEINFO_LEAF

static bool IsLocalAddress(const void* address);
static void StoreMaybeLocalRef(ObjectPtr value, ObjectPtr owner, RefField<false>* field);
static void CopyMaybeLocalStruct(ObjectPtr owner, MAddress dst, size_t dstLen, ObjectPtr srcOwner,
                                 MAddress src, size_t srcLen, GCTib gctib);

static ALWAYS_INLINE TypeInfo* ReadArrayComponentTypeFast(const ObjectPtr array)
{
#if !defined(__arm__) && defined(__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
    // BaseObject::stateWord sits at offset 0 with TypeInfo* in the low 48 bits.
    // Reading the 64-bit header directly avoids GetStateWord()'s unused acquire load of objectState.
    uint64_t header;
    __builtin_memcpy(&header, array, sizeof(header));
    auto* arrayTi = reinterpret_cast<TypeInfo*>(header & ((uint64_t{1} << StateWord::ADDRESS_BIT_COUNT) - 1));
    return arrayTi->GetComponentTypeInfo();
#else
    return static_cast<MArray*>(array)->GetComponentTypeInfo();
#endif
}

static ATTR_NO_INLINE void ArrayCopyRefSlow(const ObjectPtr dstObj, MAddress dstField, size_t dstSize,
                                            const ObjectPtr srcObj, MAddress srcField, size_t srcSize)
{
    const size_t length = std::min(srcSize, dstSize) / sizeof(zpointer);
    // RefArrayKlass::copy_array: establish the nonempty precondition before access barriers.
    if (length == 0) {
        return;
    }
    if (IsLocalAddress(dstObj) || IsLocalAddress(srcObj)) {
        const bool backward = dstField > srcField && dstField - srcField < length * sizeof(RootSlot);
        for (size_t i = 0; i < length; ++i) {
            const size_t offset = (backward ? length - 1 - i : i) * sizeof(RootSlot);
            auto* from = reinterpret_cast<RefField<false>*>(srcField + offset);
            auto* to = reinterpret_cast<RefField<false>*>(dstField + offset);
            StoreMaybeLocalRef(CJ_MCC_ReadRefField(srcObj, from), dstObj, to);
        }
        return;
    }
    HeapAccess<>::oop_arraycopy(srcObj, reinterpret_cast<std::byte*>(srcField), dstObj, reinterpret_cast<std::byte*>(dstField), length);
}

extern "C" void CJ_MCC_ArrayCopyRef(const ObjectPtr dstObj, MAddress dstField, size_t dstSize, const ObjectPtr srcObj,
                                    MAddress srcField, size_t srcSize)
{
    MRT_ASSERT(dstSize <= SECUREC_MEM_MAX_LEN, "size too big in CJ_MCC_ArrayCopy");
    const size_t length = (srcSize < dstSize ? srcSize : dstSize) / sizeof(zpointer);
    if (UNLIKELY(length == 0 || srcField == dstField)) {
        return;
    }
    if (LIKELY(!ZVerifyOops && g_cjHeapRangeCount == 1)) {
        const uintptr_t base = g_cjHeapRangeStart[0];
        const uintptr_t span = g_cjHeapRangeEnd[0] - base;
        const bool dstInHeap = (dstField - base) < span;
        const bool srcInHeap = (srcField - base) < span;
        const bool dstObjNotLocal = dstObj == nullptr || (reinterpret_cast<uintptr_t>(dstObj) - base) < span;
        const bool srcObjNotLocal = srcObj == nullptr || (reinterpret_cast<uintptr_t>(srcObj) - base) < span;
        if (LIKELY(dstInHeap && srcInHeap && dstObjNotLocal && srcObjNotLocal &&
                   ((srcField | dstField) % alignof(zpointer)) == 0)) {
            using CopyBarrier = ZBarrierSet::AccessBarrier<IN_HEAP | ON_STRONG_OOP_REF>;
            const uintptr_t dist = dstField >= srcField ? dstField - srcField : srcField - dstField;
            if (LIKELY(dist >= length * sizeof(zpointer) || dstField < srcField)) {
                return ZArrayCopy::Disjoint<1, 0>(reinterpret_cast<std::byte*>(dstField),
                                                  reinterpret_cast<std::byte*>(srcField),
                                                  length, CopyBarrier::oop_copy_one);
            }
            return ZArrayCopy::Backward<1, 0>(reinterpret_cast<std::byte*>(dstField),
                                              reinterpret_cast<std::byte*>(srcField),
                                              length, CopyBarrier::oop_copy_one);
        }
    }
    ArrayCopyRefSlow(dstObj, dstField, dstSize, srcObj, srcField, srcSize);
}

static ATTR_NO_INLINE void ArrayCopyStructSlow(const ObjectPtr dstObj, MAddress dstField, size_t dstSize,
                                               const ObjectPtr srcObj, MAddress srcField, size_t srcSize)
{
    CHECK(srcSize <= dstSize);
    const bool dstHeap = Heap::IsHeapAddress(dstField);
    const bool srcHeap = Heap::IsHeapAddress(srcField);
    const bool dstLocal = !dstHeap && IsLocalAddress(dstObj);
    auto* layout = static_cast<MArray*>(dstHeap || dstLocal ? dstObj : srcObj);
    // Headerless native payloads have no array metadata; retain their byte-sized elements.
    const auto component = layout == nullptr ? nullptr : layout->GetComponentTypeInfo();
    const size_t stride = layout == nullptr ? 1 : MArray::GetElementSize(component);
    using CopyBarrier = ZBarrierSet::AccessBarrier<IN_HEAP | ON_STRONG_OOP_REF>;
    if (srcHeap && dstHeap && stride == 2 * sizeof(zpointer) &&
        CopyBarrier::try_copy_pairs(component, dstField, srcField, srcSize)) {
        return;
    }
    CHECK(stride != 0 && srcSize % stride == 0);
    const size_t length = srcSize / stride;
    if (length == 0) {
        return;
    }
    if (dstLocal || (!srcHeap && IsLocalAddress(srcObj))) {
        auto* array = static_cast<MArray*>(dstObj != nullptr ? dstObj : srcObj);
        CHECK_DETAIL(array != nullptr, "modal array copy has no layout");
        GCTib tib = array->GetTypeInfo()->GetComponentTypeInfo()->GetGCTib();
        const bool backward = dstField > srcField && dstField - srcField < srcSize;
        for (size_t i = 0; i < length; ++i) {
            const size_t offset = (backward ? length - 1 - i : i) * stride;
            CopyMaybeLocalStruct(dstObj, dstField + offset, stride, srcObj, srcField + offset, stride, tib);
        }
        return;
    }
    HeapAccess<>::value_arraycopy(layout, reinterpret_cast<std::byte*>(srcField), reinterpret_cast<std::byte*>(dstField),
                                  length, stride, srcHeap, dstHeap);
}

extern "C" void CJ_MCC_ArrayCopyStruct(const ObjectPtr dstObj, MAddress dstField, size_t dstSize,
                                       const ObjectPtr srcObj, MAddress srcField, size_t srcSize)
{
    MRT_ASSERT(dstSize <= SECUREC_MEM_MAX_LEN, "size too big in CJ_MCC_ArrayCopy");
    // Fast leaf/tail-call entry for in-heap two-word {ref, prim}/{prim, ref}
    // struct arrays (e.g. String, Option<Ref>) across all lengths and element-aligned
    // overlaps. Everything else falls through to ArrayCopyStructSlow without
    // forcing callee-saved register spills onto the hot path.
    if (LIKELY(srcSize <= dstSize && dstObj != nullptr && !ZVerifyOops && g_cjHeapRangeCount == 1)) {
        const uintptr_t base = g_cjHeapRangeStart[0];
        const uintptr_t span = g_cjHeapRangeEnd[0] - base;
        if (LIKELY((dstField - base) < span && (srcField - base) < span)) {
            TypeInfo* component = ReadArrayComponentTypeFast(dstObj);
            // TYPE_KIND_TUPLE/STRUCT/ENUM are > TYPE_KIND_VARRAY; ref types are < 0.
            if (LIKELY(component->GetType() > TypeKind::TYPE_KIND_VARRAY &&
                       (component->GetFlags() & FLAG_HAS_REF_FIELD) != 0 &&
                       component->GetComponentSize() == 2 * sizeof(zpointer) &&
                       (((srcField | dstField) & (alignof(zpointer) - 1)) | (srcSize & (2 * sizeof(zpointer) - 1))) == 0)) {
                const uintptr_t tag = component->GetGCTib().tag;
                using CopyBarrier = ZBarrierSet::AccessBarrier<IN_HEAP | ON_STRONG_OOP_REF>;
                if (LIKELY(tag == (SIGN_BIT | 1u))) {
                    if (UNLIKELY(srcSize == 0)) { return; }
                    const size_t words = srcSize / sizeof(zpointer);
                    // Both addresses lie in reservation 0 (span << 2^63), so unsigned
                    // differences >= srcSize simultaneously check disjointness and src != dst.
                    if (LIKELY((dstField - srcField) >= srcSize && (srcField - dstField) >= srcSize)) {
                        return ZArrayCopy::Disjoint<2, 0>(reinterpret_cast<std::byte*>(dstField),
                                                          reinterpret_cast<std::byte*>(srcField),
                                                          words, CopyBarrier::oop_copy_one);
                    }
                    if (UNLIKELY(srcField == dstField)) { return; }
                    const uintptr_t dist = dstField > srcField ? dstField - srcField : srcField - dstField;
                    if (LIKELY((dist & (2 * sizeof(zpointer) - 1)) == 0)) {
                        if (dstField < srcField) {
                            return ZArrayCopy::Disjoint<2, 0>(reinterpret_cast<std::byte*>(dstField),
                                                              reinterpret_cast<std::byte*>(srcField),
                                                              words, CopyBarrier::oop_copy_one);
                        }
                        return ZArrayCopy::Backward<2, 0>(reinterpret_cast<std::byte*>(dstField),
                                                          reinterpret_cast<std::byte*>(srcField),
                                                          words, CopyBarrier::oop_copy_one);
                    }
                } else if (tag == (SIGN_BIT | 2u)) {
                    if (UNLIKELY(srcSize == 0 || srcField == dstField)) { return; }
                    const size_t words = srcSize / sizeof(zpointer);
                    const uintptr_t dist = dstField > srcField ? dstField - srcField : srcField - dstField;
                    if (LIKELY(dist >= srcSize || (dstField < srcField && (dist & (2 * sizeof(zpointer) - 1)) == 0))) {
                        return ZArrayCopy::Disjoint<2, 1>(reinterpret_cast<std::byte*>(dstField),
                                                          reinterpret_cast<std::byte*>(srcField),
                                                          words, CopyBarrier::oop_copy_one);
                    }
                    if (LIKELY((dist & (2 * sizeof(zpointer) - 1)) == 0)) {
                        return ZArrayCopy::Backward<2, 1>(reinterpret_cast<std::byte*>(dstField),
                                                          reinterpret_cast<std::byte*>(srcField),
                                                          words, CopyBarrier::oop_copy_one);
                    }
                }
            }
        }
    }
    ArrayCopyStructSlow(dstObj, dstField, dstSize, srcObj, srcField, srcSize);
}

template<typename Operation>
static auto ReferenceAccessOrder(MemoryOrder order, Operation operation)
{
    switch (order) {
        case std::memory_order_relaxed: return operation(std::integral_constant<DecoratorSet, MO_RELAXED>{});
        case std::memory_order_consume:
        case std::memory_order_acquire: return operation(std::integral_constant<DecoratorSet, MO_ACQUIRE>{});
        case std::memory_order_release: return operation(std::integral_constant<DecoratorSet, MO_RELEASE>{});
        default: return operation(std::integral_constant<DecoratorSet, MO_SEQ_CST>{});
    }
}

extern "C" void MCC_AtomicWriteReference(const ObjectPtr ref, const ObjectPtr obj, RefField<true>* field,
                                         MemoryOrder order)
{
    ReferenceAccessOrder(order, [&](auto mo) {
        if (Heap::IsHeapAddress(field)) { HeapAccess<decltype(mo)::value>::oop_store(field, ref); }
        else { NativeAccess<decltype(mo)::value>::oop_store(field, ref); }
    });
}

extern "C" ObjectPtr MCC_AtomicReadReference(const ObjectPtr obj, RefField<true>* field, MemoryOrder order)
{
    return ReferenceAccessOrder(order, [&](auto mo) {
        if (Heap::IsHeapAddress(field)) { return HeapAccess<decltype(mo)::value>::oop_load(field); }
        return NativeAccess<decltype(mo)::value>::oop_load(field);
    });
}

extern "C" ObjectPtr MCC_AtomicSwapReference(const ObjectPtr ref, const ObjectPtr obj, RefField<true>* field,
                                             MemoryOrder order)
{
    return ReferenceAccessOrder(order, [&](auto mo) {
        if (Heap::IsHeapAddress(field)) { return HeapAccess<decltype(mo)::value>::oop_atomic_xchg(field, ref); }
        return NativeAccess<decltype(mo)::value>::oop_atomic_xchg(field, ref);
    });
}

extern "C" bool MCC_AtomicCompareSwapReference(const ObjectPtr oldRef, const ObjectPtr newRef, const ObjectPtr obj,
                                               RefField<true>* field, MemoryOrder succOrder, MemoryOrder failOrder)
{
    // ZGC atomic access has one ordering decorator; seq_cst also covers the
    // Cangjie ABI's separate success/failure orders.
    if (Heap::IsHeapAddress(field)) {
        return HeapAccess<MO_SEQ_CST>::oop_atomic_cmpxchg(field, oldRef, newRef) == oldRef;
    }
    return NativeAccess<MO_SEQ_CST>::oop_atomic_cmpxchg(field, oldRef, newRef) == oldRef;
}

extern "C" void MCC_InvokeGCImpl(bool) { HeapManager::RequestGC(GC_REASON_USER); }

extern "C" ssize_t MCC_GetRealHeapSize() { return Heap::GetHeap().GetHeapPhysicalMemorySize(); }

extern "C" size_t MCC_GetAllocatedHeapSize() { return Heap::GetHeap().GetAllocatedSize(); }

extern "C" size_t MCC_GetMaxHeapSize() { return Heap::GetHeap().GetMaxCapacity(); }

extern "C" bool MCC_IsGCRunning() { return Heap::GetHeap().IsGcStarted(); }

extern "C" bool MCC_DumpCJHeapData(int fd)
{
    ScopedEnterSaferegion enterSaferegion(false);
    CjHeapData* cjHeapData = new CjHeapData();
    CHECK_DETAIL(cjHeapData != nullptr, "new cjHeapData fail");
    bool result = cjHeapData->DumpHeap(fd);
    delete cjHeapData;
    return result;
}

extern "C" size_t MCC_GetCJThreadNumber() { return ScheduleCJThreadCountPublic(CJTHREAD_PSTATE_ALL); }

extern "C" size_t MCC_GetBlockingCJThreadNumber() { return ScheduleCJThreadCountPublic(CJTHREAD_PSTATE_BLOCKING); }

extern "C" size_t MCC_GetNativeThreadNumber() { return ScheduleRunningOSThreadCount(); }

extern "C" size_t MCC_GetGCCount() { return ZCollectedHeap::heap()->total_collections(); }

extern "C" uint64_t MCC_GetGCTimeUs()
{
    auto& heap = Heap::GetHeap();
    return heap.serviceability_cycle_memory_manager(true)->gc_time_us() +
           heap.serviceability_cycle_memory_manager(false)->gc_time_us();
}

extern "C" size_t MCC_GetGCFreedSize()
{
    auto& heap = Heap::GetHeap();
    return heap.serviceability_cycle_memory_manager(true)->gc_freed_size() +
           heap.serviceability_cycle_memory_manager(false)->gc_freed_size();
}

#ifndef CJCJ_SELFHOST_CORE_API // cjcj-runtime rt_api provides CPU profiling & GC threshold entrypoints
extern "C" bool MCC_StartCpuProfiling()
{
    return CpuProfiler::GetInstance().StartCpuProfilerForFile();
}

extern "C" bool MCC_StopCpuProfiling(int fd)
{
    return CpuProfiler::GetInstance().StopCpuProfilerForFile(fd);
}

extern "C" void MCC_SetGCThreshold(uint64_t GCThreshold) { Runtime::Current().SetGCThreshold(GCThreshold); }
#endif // !CJCJ_SELFHOST_CORE_API

extern "C" void* MCC_PostThrowException(ExceptionWrapper* mExceptionWrapper)
{
    return ExceptionManager::BeginCatch(mExceptionWrapper);
}

#ifndef CJCJ_SELFHOST_EH_FRAME // `rt_eh/src/exception_throw.cj`
extern "C" void MCC_ThrowException(ExceptionRef exception) { ExceptionManager::ThrowException(exception); }
#endif

extern "C" void MCC_RegisterImplicitExceptionRaisers(void* raiser)
{
    ExceptionManager& exceptionManager = Runtime::Current().GetExceptionManager();
    exceptionManager.RegisterExceptionRaiser(raiser);
}

extern "C" void* MCC_GetExceptionWrapper() { return ExceptionManager::GetExceptionWrapper(); }

extern "C" uint32_t MCC_GetExceptionTypeID() { return ExceptionManager::GetExceptionTypeID(); }

#ifndef CJCJ_SELFHOST_LOADER_EH_LEAF // cjcj-runtime rt_eh defines ehEndCatch via Pure-Cangjie ABI
extern "C" void MCC_EndCatch(){};
#endif // CJCJ_SELFHOST_LOADER_EH_LEAF

#ifndef CJCJ_SELFHOST_EH_FRAME // `rt_eh/src/stack_stream.cj`
extern "C" MRT_OPTIONAL_DISABLE_TAIL_CALL void MCC_ThrowStackOverflowError(uint32_t size = 0)
{
    void* ip = __builtin_return_address(0);
#ifndef _WIN64
    // The managed entry adds a saving frame. The C2N failure path calls this
    // implementation directly and still needs its own return PC.
    if (MachineFrame(nullptr, static_cast<const uint32_t*>(ip)).IsC2RStubFrame()) {
        auto* frame = static_cast<FrameAddress*>(__builtin_frame_address(0));
        ip = const_cast<uint32_t*>(frame->callerFrameAddress->returnAddress);
    }
#endif
    // Preserve a signed managed LR: EHFrameInfo keeps it signed until authentication.
    ExceptionManager::StackOverflow(size, ip);
}
#endif

#if !defined(_WIN64) && !defined(CJCJ_SELFHOST_CORE_API) // cjcj-runtime rt_api provides signal leaf entrypoints
extern "C" sighandler_t CJ_MCC_SignalRegister(int sig, sighandler_t handler)
{
    return signal(sig, handler);
}
extern "C" int CJ_MCC_SignalProcMask(int how, const sigset_t* newSet, sigset_t* oldSet)
{
    return sigprocmask(how, newSet, oldSet);
}
extern "C" void CJ_MCC_SignalKill(pid_t pid, int sig)
{
    kill(pid, sig);
}
extern "C" void CJ_MCC_SignalRaise(int sig)
{
    std::raise(sig);
}
extern "C" void CJ_MCC_AddSignalHandler(int signal, struct SignalAction* sa)
{
    // By default, block the SIGPIPE signal, and take no action on the SIGPIPE signal;
    // when the user registers a handler, unblock the SIGPIPE signal,
    // allowing the user to take action on the SIGPIPE signal.
    if (signal == SIGPIPE) {
        sigset_t set;
        CHECK_SIGNAL_CALL(sigemptyset, (&set), "sigemptyset failed in AddHandlerToSignalStack");
        CHECK_SIGNAL_CALL(sigaddset, (&set, SIGPIPE), "sigaddset failed in AddHandlerToSignalStack");
        CHECK_SIGNAL_CALL(pthread_sigmask, (SIG_UNBLOCK, &set, nullptr),
                          "pthread_sigmask failed in AddHandlerToSignalStack");
    }

    AddHandlerToSignalStack(signal, sa);
}
extern "C" void CJ_MCC_RemoveSignalHandler(int signal, bool (*fn)(int, siginfo_t*, void*))
{
    RemoveHandlerFromSignalStack(signal, fn);
}
#endif // !_WIN64 && !CJCJ_SELFHOST_CORE_API

extern "C" ArrayRef MCC_FillInStackTraceImpl(const TypeInfo* arrayInfo, const ArrayRef excepMsg)
{
    Mutator* mutator = Mutator::GetMutator();
    CHECK_DETAIL(mutator != nullptr, "cannot fill stack trace without mutator");
    ExceptionWrapper& eWrapper = mutator->GetExceptionWrapper();
    MIndex msgLength = excepMsg->GetLength();
    if (msgLength != 0) {
        eWrapper.SetExceptionMessage(reinterpret_cast<const char*>(excepMsg->ConvertToCArray()), msgLength);
    }
    std::vector<uint64_t>& liteFrameInfos = eWrapper.GetLiteFrameInfos();
    liteFrameInfos.clear();
    StackManager::RecordLiteFrameInfos(liteFrameInfos);
#if defined(__OHOS__) && (__OHOS__ == 1)
    auto callback = ExceptionManager::GetExceptionCallback();
    if (callback != nullptr) {
        callback();
    }
#endif
    constexpr int frameInfoPairLen = 3; // function PC and startpc form one pair in liteFrameInfos
    if (eWrapper.IsThrowingSOFE()) {
        constexpr int defaultSize = 32;
        // Frames from std::core and to be filtered out, 2 in total
        //     std$core::StackOverflowError::<init>() ()
        //     rt$ThrowStackOverflowError$real ()
        constexpr int coreOrFiltFuncSize = 2 * frameInfoPairLen;
        // 2 frames need to be filtered at top
        //     user[main]
        //     cj_entry$
        constexpr int topFiltFrameSize = 2 * frameInfoPairLen;
        auto env = std::getenv("CJ_SOF_SIZE");
        CString s(env);
        int64_t sofSize = CString::ParseNumFromEnv(s.Str());
        if (s.Str() == nullptr || (sofSize == 0 && s != "0")) {
            sofSize = defaultSize;
        }
        sofSize *= frameInfoPairLen;
        // When a stack is folded, an additional element is added behind liteFrameInfos to record the folding.
        // At this time, the size of liteFrameInfos is changed to 3n+1.
        if (sofSize > 0 &&
            liteFrameInfos.size() > static_cast<size_t>(sofSize + coreOrFiltFuncSize + topFiltFrameSize)) {
            liteFrameInfos.erase(liteFrameInfos.begin() + sofSize + coreOrFiltFuncSize, liteFrameInfos.end());
            liteFrameInfos.push_back(static_cast<uint64_t>(SofStackFlag::BOTTOM_FOLDED));
        } else if (sofSize < 0 &&
                   liteFrameInfos.size() > static_cast<size_t>(coreOrFiltFuncSize + topFiltFrameSize - sofSize)) {
            sofSize -= topFiltFrameSize;
            liteFrameInfos.erase(liteFrameInfos.begin(), liteFrameInfos.end() + sofSize);
            liteFrameInfos.push_back(static_cast<uint64_t>(SofStackFlag::TOP_FOLDED));
        }
    }
    const CreatorFrameInfo creator = CJThreadGetCreatorFrame();
    std::vector<uint64_t> withCreator;
    if (creator.ip != 0) {
        withCreator = liteFrameInfos;
        const bool folded = withCreator.size() % frameInfoPairLen == 1;
        withCreator.insert(withCreator.end() - (folded ? 1 : 0),
                           {creator.ip, creator.funcStart, creator.funcDesc});
    }
    // Keep ExceptionWrapper's physical frames unchanged for crash and platform reporting.
    const auto& result = creator.ip != 0 ? withCreator : liteFrameInfos;
    MIndex size = result.size();
#if defined(MRT_DEBUG) && (MRT_DEBUG == 1)
    if (UNLIKELY(ENABLE_LOG(EXCEPTION))) {
        MIndex arraySize = size;
        if (arraySize % frameInfoPairLen == 1) {
            --arraySize;
        }
        DLOG(EXCEPTION, "fill in stack info");
        DLOG(EXCEPTION, "layer\tframePC\t\tframeFuncStart\tsize : %zu", (arraySize / frameInfoPairLen));
        for (MIndex i = 0; i < arraySize; i += frameInfoPairLen) {
            DLOG(EXCEPTION, "#%" PRIx64 "\t0x%" PRIx64 "\t0x%" PRIx64,
                 i / frameInfoPairLen, result[i], result[i + 1]);
        }
    }
#endif

    // framePCs contains the following five Cangjie method pcs in sequence.
    // #0 core::Throwable::init()
    // #1 core::Exception::init()
    // #2 default::Func()
    // #3 user.main()
    // #4 cj_entry()
    // In the call stack visible to the user, #0 #1 #4 should be removed.
    ArrayRef array =
        ObjectManager::NewKnownWidthArray(size, arrayInfo, ObjectManager::ObjectManager::ArrayElemBits::ELEM_64B);
    if (array == nullptr) {
#if defined(MRT_DEBUG) && (MRT_DEBUG == 1)
        DLOG(EXCEPTION, "BuildEHFrameInfo");
#endif
        VLOG(REPORT, "Fill in stack trace %s length %zu failed and throw OutOfMemoryError",
            arrayInfo->GetName(), size);
        ExceptionManager::CheckAndThrowPendingException("ObjectManager::NewKnownWidthArray return nullptr");
        return nullptr;
    }
    for (MIndex i = 0; i < size; ++i) {
        array->SetPrimitiveElement(i, static_cast<int64_t>(result[i]));
    }
    return array;
}

extern "C" ArrayRef MCC_StringDedupCanonicalImpl(const TypeInfo* arrayInfo, ArrayRef candidate)
{
    return StringDedup::Canonical(arrayInfo, candidate);
}

extern "C" StackTraceData MCC_DecodeStackTraceImpl(const uint64_t ip, const uint64_t pc, const uint64_t funcDesc,
                                                   const TypeInfo* charArray)
{
    StackTraceElement stackTrace;
    {
        ScopedEnterSaferegion checkpoint(true);
        StackManager::GetStackTraceByLiteFrameInfo(ip, pc, funcDesc, stackTrace);
    }
#if defined(MRT_DEBUG) && (MRT_DEBUG == 1)
    DLOG(EXCEPTION, "get stack frame info");
    DLOG(EXCEPTION, "   framePc:0x%lx\t frameFuncStart:0x%lx", ip, pc);
    DLOG(EXCEPTION, "get stack frame metainfo");
    DLOG(EXCEPTION, "   ClassName  \t : \t%s", stackTrace.className.Str());
    DLOG(EXCEPTION, "   MethodName  \t : \t%s", stackTrace.methodName.Str());
    DLOG(EXCEPTION, "   FileName  \t : \t%s", stackTrace.fileName.Str());
    DLOG(EXCEPTION, "   LineNumber  \t : \t%lu", stackTrace.lineNumber);
#endif
    HandleMark handleMark(*Mutator::GetMutator());
    StackTraceData std;
    std.className = ObjectManager::NewKnownWidthArray(
        stackTrace.className.Length(), charArray, ObjectManager::ArrayElemBits::ELEM_8B, AllocType::MOVEABLE_OBJECT);
    if (std.className != nullptr) {
        for (MIndex i = 0; i < stackTrace.className.Length(); ++i) {
            std.className->SetPrimitiveElement(i, static_cast<int8_t>(stackTrace.className[i]));
        }
    } else {
        VLOG(REPORT, "Decoding stack trace class name %s length %zu failed and throw OutOfMemoryError",
            charArray->GetName(), stackTrace.className.Length());
        ExceptionManager::CheckAndThrowPendingException("ObjectManager::NewKnownWidthArray return nullptr");
        return {};
    }

    Handle classHandle(Mutator::GetMutator(), std.className);
    std.fileName = ObjectManager::NewKnownWidthArray(
        stackTrace.fileName.Length(), charArray, ObjectManager::ArrayElemBits::ELEM_8B, AllocType::MOVEABLE_OBJECT);
    if (std.fileName != nullptr) {
        for (MIndex i = 0; i < stackTrace.fileName.Length(); ++i) {
            std.fileName->SetPrimitiveElement(i, static_cast<int8_t>(stackTrace.fileName[i]));
        }
    } else {
        VLOG(REPORT, "Decoding stack trace file name %s length %zu failed and throw OutOfMemoryError",
            charArray->GetName(), stackTrace.fileName.Length());
        ExceptionManager::CheckAndThrowPendingException("ObjectManager::NewKnownWidthArray return nullptr");
        return {};
    }

    Handle fileHandle(Mutator::GetMutator(), std.fileName);
    std.methodName =
        ObjectManager::NewKnownWidthArray(stackTrace.methodName.Length(), charArray,
                                          ObjectManager::ArrayElemBits::ELEM_8B, AllocType::MOVEABLE_OBJECT);
    if (std.methodName != nullptr) {
        for (MIndex i = 0; i < stackTrace.methodName.Length(); ++i) {
            std.methodName->SetPrimitiveElement(i, static_cast<int8_t>(stackTrace.methodName[i]));
        }
    } else {
        VLOG(REPORT, "Decoding stack trace method name %s length %zu failed and throw OutOfMemoryError",
            charArray->GetName(), stackTrace.methodName.Length());
        ExceptionManager::CheckAndThrowPendingException("ObjectManager::NewKnownWidthArray return nullptr");
        return {};
    }

    std.lineNumber = stackTrace.lineNumber;
    std.className = static_cast<MArray*>(classHandle());
    std.fileName = static_cast<MArray*>(fileHandle());
    return std;
}

static ArrayRef CreateCharArrayFromCString(const TypeInfo* charArray, CString name)
{
    ArrayRef array = ObjectManager::NewKnownWidthArray(
        name.Length(), charArray, ObjectManager::ArrayElemBits::ELEM_8B, AllocType::MOVEABLE_OBJECT);
    if (array == nullptr) {
        ExceptionManager::CheckAndThrowPendingException("CreateCharArrayFromCString: nullptr array");
        return {};
    }
    for (MIndex i = 0; i < name.Length(); ++i) {
        array->SetPrimitiveElement(i, static_cast<int8_t>(name[i]));
    }
    return array;
}

static ArrayRef CreateStackTrace(const TypeInfo* arrayStackTrace, const TypeInfo* charArray,
                                 const std::vector<FrameInfo*> &srcSracks)
{
    // fix size after discard native frame
    MSize size = 0;
    for (auto frame : srcSracks) {
        // skip native frame
        if (frame->GetFrameType() == FrameType::NATIVE) {
            continue;
        }
        size++;
    }

    auto* mutator = Mutator::GetMutator();
    HandleMark handleMark(*mutator);
    ArrayRef trace = ObjectManager::NewArray(size, arrayStackTrace, AllocType::MOVEABLE_OBJECT);
    if (trace == nullptr) {
        ExceptionManager::CheckAndThrowPendingException("CreateStackTrace: nullptr array");
        return {};
    }
    Handle traceHandle(mutator, trace);
    MIndex stackIndex = 0;
    for (auto frame : srcSracks) {
        // skip native frame
        if (frame->GetFrameType() == FrameType::NATIVE) {
            continue;
        }

        CString className = frame->GetPackClassName();
        CString fileName = frame->GetFileNameForTrace();
        CString methodName = frame->GetMethodName();
        uint32_t lineNumber = frame->GetLineNum();

        HandleMark frameMark(*mutator);
        StackTraceData frameData;
        // fill frame
        Handle classHandle(mutator, CreateCharArrayFromCString(charArray, className));
        if (ExceptionManager::HasPendingException()) { return nullptr; }
        Handle fileHandle(mutator, CreateCharArrayFromCString(charArray, fileName));
        if (ExceptionManager::HasPendingException()) { return nullptr; }
        frameData.methodName = CreateCharArrayFromCString(charArray, methodName);
        if (ExceptionManager::HasPendingException()) { return nullptr; }
        frameData.className = static_cast<MArray*>(classHandle());
        frameData.fileName = static_cast<MArray*>(fileHandle());
        frameData.lineNumber = lineNumber;

        // push frame to stack array
        trace = static_cast<MArray*>(traceHandle());
        MSize elementSize = trace->GetElementSize();
        MAddress dstAddr = reinterpret_cast<Uptr>(trace) + MArray::GetContentOffset() + elementSize * stackIndex;
        HeapAccess<>::value_copy(ValuePayload(reinterpret_cast<std::byte*>(&frameData), elementSize),
        ValuePayload(reinterpret_cast<std::byte*>(dstAddr), elementSize, trace, reinterpret_cast<std::byte*>(dstAddr)));
        stackIndex++;
    }
    return static_cast<MArray*>(traceHandle());
}

static void CollectThreadSnapshots(std::vector<std::unique_ptr<RecordStackInfo>>& records)
{
    MutatorManager::Instance().VisitAllMutatorsExceptFinalizer([&records](Mutator &mutator) {
        if (!mutator.IsVaildCJThread()) {
            return;
        }
        int state = mutator.GetCJThreadState();
        if (state == 0) {  // 0: IDLE
            return;
        }

        // 4: syscall which we treat as 2:running
        state = state == 4 ? 2 : state;
        uint32_t threadId = static_cast<uint32_t>(mutator.GetCJThreadId());
        CString threadName;
        if (mutator.GetCJThreadName() != nullptr) {
            threadName = CString(mutator.GetCJThreadName());
        }

        // Skip the walk for contexts that are uninitialized or have no usable top frame. The record
        // still takes this mutator's context: a null context means the current thread, and the VM
        // thread that runs this operation has no mutator.
        const UnwindContext& unwindContext = mutator.GetUnwindContext();
        const bool canWalkStack = unwindContext.GetUnwindContextStatus() != UnwindContextStatus::UNKNOWN &&
            unwindContext.frameInfo.mFrame.GetIP() != nullptr && unwindContext.frameInfo.mFrame.GetFA() != nullptr;
        auto record = std::make_unique<RecordStackInfo>(
            RecordStackInfo(&unwindContext, threadId, threadName, state));
        if (canWalkStack) {
            record->FillInStackTrace();
        }
        records.emplace_back(std::move(record));
    });

}

static ArrayRef GetAllThreadSnapshot(const TypeInfo* arraySnapshot, const TypeInfo* arrayStackTrace,
                                    const TypeInfo* charArray,
                                    const std::vector<std::unique_ptr<RecordStackInfo>>& records)
{
    auto* mutator = Mutator::GetMutator();
    HandleMark handleMark(*mutator);
    ArrayRef allRecords = ObjectManager::NewArray(records.size(), arraySnapshot, AllocType::MOVEABLE_OBJECT);
    if (allRecords == nullptr) {
        ExceptionManager::CheckAndThrowPendingException("GetAllThreadSnapshot: nullptr array");
        return {};
    }
    Handle recordsHandle(mutator, allRecords);
    MIndex recordIndex = 0;
    for (const auto &record : records) {
        HandleMark recordMark(*mutator);
        ThreadSnapshot snapshot;
        // fill thread snapshot
        Handle nameHandle(mutator, CreateCharArrayFromCString(charArray, record->GetThreadName()));
        if (ExceptionManager::HasPendingException()) { return nullptr; }
        snapshot.id = record->GetStackTid();
        snapshot.stackTrace = CreateStackTrace(arrayStackTrace, charArray, record->stacks);
        if (ExceptionManager::HasPendingException()) { return nullptr; }
        snapshot.name = static_cast<MArray*>(nameHandle());
        snapshot.state = record->GetThreadState();

        // push snapshot to record array
        allRecords = static_cast<MArray*>(recordsHandle());
        MSize elementSize = allRecords->GetElementSize();
        MAddress dstAddr =
            reinterpret_cast<Uptr>(allRecords) + MArray::GetContentOffset() + elementSize * recordIndex;
        HeapAccess<>::value_copy(ValuePayload(reinterpret_cast<std::byte*>(&snapshot), elementSize),
        ValuePayload(reinterpret_cast<std::byte*>(dstAddr), elementSize, allRecords, reinterpret_cast<std::byte*>(dstAddr)));
        recordIndex++;
    }

    return static_cast<MArray*>(recordsHandle());
}

// HotSpot vmOperations.hpp:212: results outlive the stack-owned operation.
class VM_ThreadDump final : public VMOperation {
public:
    explicit VM_ThreadDump(std::vector<std::unique_ptr<RecordStackInfo>>& output) : records(output) {}
    const char* name() const override { return "dump all thread"; }
    void doit() override { CollectThreadSnapshots(records); }
private:
    std::vector<std::unique_ptr<RecordStackInfo>>& records;
};

extern "C" ArrayRef MCC_GetAllThreadSnapshotImpl(const TypeInfo* arraySnapshot, const TypeInfo* arrayStackTrace,
                                                 const TypeInfo* charArray)
{
    std::vector<std::unique_ptr<RecordStackInfo>> records;
    {
        VM_ThreadDump operation(records);
        VMThread::execute(&operation);
    }
    return GetAllThreadSnapshot(arraySnapshot, arrayStackTrace, charArray, records);
}

extern "C" ThreadSnapshot MCC_GetCurrentThreadSnapshotImpl(const TypeInfo* arrayStackTrace, const TypeInfo* charArray)
{
    Mutator* mutator = Mutator::GetMutator();
    CHECK_DETAIL(mutator != nullptr, "Can not get mutator");
    CHECK_DETAIL(mutator->IsVaildCJThread(), "Get invalid mutator");
    if (mutator->GetTid() == Heap::GetHeap().GetFinalizerProcessor().GetTid()) {
        LOG(RTLOG_WARNING, "Current thread is an internal finalizer thread, not a user thread. "
                           "Thread snapshot output may be difficult to interpret.");
    }
    std::optional<RecordStackInfo> record;
    {
        ScopedEnterSaferegion saferegion(false);
        uint32_t threadId = static_cast<uint32_t>(mutator->GetCJThreadId());
        CString threadName;
        if (mutator->GetCJThreadName() != nullptr) {
            threadName = CString(mutator->GetCJThreadName());
        }
        int state = mutator->GetCJThreadState();
        CHECK_DETAIL(state != 0, "Get invalid thread state idle");
        // 4: syscall which we treat as 2:running
        state = state == 4 ? 2 : state;

        record.emplace(&mutator->GetUnwindContext(), threadId, threadName, state);
        record->SetProcessingOwner(mutator);
        record->FillInStackTrace();
    }

    HandleMark handleMark(*mutator);
    ThreadSnapshot snapshot = {nullptr, 0, nullptr, 0};
    // fill thread snapshot
    Handle nameHandle(mutator, CreateCharArrayFromCString(charArray, record->GetThreadName()));
    if (ExceptionManager::HasPendingException()) { return {}; }
    snapshot.id = record->GetStackTid();
    snapshot.stackTrace = CreateStackTrace(arrayStackTrace, charArray, record->stacks);
    if (ExceptionManager::HasPendingException()) { return {}; }
    snapshot.name = static_cast<MArray*>(nameHandle());
    snapshot.state = record->GetThreadState();

    return snapshot;
}

// ZGC jni.cpp:2868-2886: every heap array, including an empty array, is held in
// place and its content address is returned without copying. ZJNICritical keeps
// the page of a held array out of every relocation set until it is released.
extern "C" void* MCC_AcquireRawData(const ArrayRef array, bool* isCopy)
{
    // Cangjie stack arrays and null do not participate in heap pinning.
    ArrayRef plain = array;
    if (!Heap::IsHeapAddress(plain)) {
        return plain == nullptr ? nullptr : plain->ConvertToCArray();
    }
    MRT_ASSERT(plain->IsPrimitiveArray(), "Expect primitive array in MCC_AcquireRawData");
    if (isCopy != nullptr) {
        *isCopy = false;
    }
    Mutator* mutator = Mutator::GetMutator();
    CHECK_DETAIL(mutator != nullptr, "Mutator has not initialized or has been fini: %p", mutator);
    CHECK_DETAIL(!mutator->InSaferegion(), "Mutator to be fini should not be in saferegion");
    // ZGC jni.cpp:2870-2881: entering may wait across a safepoint. Keep the
    // decoded array in a root slot and reload it after every wait.
    HandleMark handleMark(*mutator);
    Handle arrayHandle(mutator, plain);
    (void)CJThreadPreemptOffCntAdd();
    for (;;) {
        ArrayRef current = static_cast<ArrayRef>(arrayHandle());
        if (ZJNICritical::enter(*mutator, reinterpret_cast<uintptr_t>(current))) {
            return current->ConvertToCArray();
        }
    }
}

// Release the raw pointer
extern "C" void MCC_ReleaseRawData(ArrayRef array, void* rawPtr)
{
    // ZGC jni.cpp:2890-2896 / zCollectedHeap.cpp:279-281: release never
    // dereferences the object header. A held array has not moved, so the caller's
    // reference is the address that was acquired.
    ArrayRef plain = array;
    if (!Heap::IsHeapAddress(plain)) {
        return;
    }
    ZJNICritical::exit(*Mutator::GetMutator(), reinterpret_cast<uintptr_t>(plain));
    (void)CJThreadPreemptOffCntSub();
    (void)rawPtr;
}

enum LoadPackageStatus {
    LOAD_FAIL = 0,
    HAS_MULTI_PACKAGE = 1,
    // file with the same package name is loaded multiple times.
    LOAD_PACKAGE_REPEATED = 2,
    // file with the same name is loaded multiple times.
    LOAD_FILENAME_REPEATED = 3
};

namespace {
struct PackageInfoSnapshot {
    std::string packageName;
    std::string version;
    std::vector<TypeInfo*> typeInfos;
    std::vector<MethodInfo*> globalMethods;
    std::vector<StaticFieldInfo*> globalFields;
    PackageInfo* related { nullptr };
    std::vector<PackageInfo*> subPackages;
};

std::mutex& PackageInfoSnapshotMutex()
{
    static std::mutex mutex;
    return mutex;
}

std::unordered_map<PackageInfo*, std::unique_ptr<PackageInfoSnapshot>>& PackageInfoSnapshots()
{
    static std::unordered_map<PackageInfo*, std::unique_ptr<PackageInfoSnapshot>> snapshots;
    return snapshots;
}

PackageInfoSnapshot* FindPackageInfoSnapshot(PackageInfo* packageInfo)
{
    std::lock_guard<std::mutex> lock(PackageInfoSnapshotMutex());
    auto& snapshots = PackageInfoSnapshots();
    auto it = snapshots.find(packageInfo);
    return it == snapshots.end() ? nullptr : it->second.get();
}

bool CopyPackageInfoSnapshotSubPackages(PackageInfo* packageInfo, std::vector<PackageInfo*>& subPackages)
{
    std::lock_guard<std::mutex> lock(PackageInfoSnapshotMutex());
    auto& snapshots = PackageInfoSnapshots();
    auto it = snapshots.find(packageInfo);
    if (it == snapshots.end()) {
        return false;
    }
    subPackages = it->second->subPackages;
    return true;
}

bool IsStrictPackageAncestor(const std::string& ancestor, const std::string& descendant)
{
    return descendant.size() > ancestor.size() && descendant.compare(0, ancestor.size(), ancestor) == 0 &&
        descendant[ancestor.size()] == '.';
}

void AppendSnapshotDescendant(std::unordered_map<PackageInfo*, std::unique_ptr<PackageInfoSnapshot>>& snapshots,
                              PackageInfoSnapshot& ancestor, PackageInfo* descendantHandle)
{
    auto descendant = snapshots.find(descendantHandle);
    if (descendant == snapshots.end()) {
        return;
    }
    const std::string& descendantName = descendant->second->packageName;
    for (PackageInfo* currentHandle : ancestor.subPackages) {
        auto current = snapshots.find(currentHandle);
        if (current != snapshots.end() && current->second->packageName == descendantName) {
            return;
        }
    }
    ancestor.subPackages.push_back(descendantHandle);
}

void ReconcilePublishedSubPackages(
    std::unordered_map<PackageInfo*, std::unique_ptr<PackageInfoSnapshot>>& snapshots,
    const std::vector<PackageInfo*>& publishedHandles)
{
    // Package discovery and snapshot construction happen under the loader reader/catalog
    // protocol before this function is entered.  Reconcile only immutable snapshot names
    // while holding the snapshot mutex, so this publication never calls back into the loader.
    for (PackageInfo* publishedHandle : publishedHandles) {
        auto published = snapshots.find(publishedHandle);
        if (published == snapshots.end()) {
            continue;
        }
        PackageInfoSnapshot& publishedSnapshot = *published->second;
        for (auto& entry : snapshots) {
            PackageInfo* existingHandle = entry.first;
            PackageInfoSnapshot& existingSnapshot = *entry.second;
            if (existingHandle == publishedHandle) {
                continue;
            }
            if (IsStrictPackageAncestor(existingSnapshot.packageName, publishedSnapshot.packageName)) {
                AppendSnapshotDescendant(snapshots, existingSnapshot, publishedHandle);
            }
            if (IsStrictPackageAncestor(publishedSnapshot.packageName, existingSnapshot.packageName)) {
                AppendSnapshotDescendant(snapshots, publishedSnapshot, existingHandle);
            }
        }
    }
}

class PackageInfoSnapshotBuilder final {
public:
    PackageInfo* Build(PackageInfo* source)
    {
        PackageInfo* root = BuildOne(source);
        if (root == nullptr) {
            return nullptr;
        }
        std::lock_guard<std::mutex> lock(PackageInfoSnapshotMutex());
        auto& snapshots = PackageInfoSnapshots();
        std::vector<PackageInfo*> publishedHandles;
        publishedHandles.reserve(pending.size());
        for (auto& entry : pending) {
            PackageInfo* handle = reinterpret_cast<PackageInfo*>(entry.get());
            publishedHandles.push_back(handle);
            snapshots.emplace(handle, std::move(entry));
        }
        ReconcilePublishedSubPackages(snapshots, publishedHandles);
        return root;
    }

private:
    PackageInfo* BuildOne(PackageInfo* source)
    {
        if (source == nullptr) {
            return nullptr;
        }
        auto found = handles.find(source);
        if (found != handles.end()) {
            return found->second;
        }
        auto snapshot = std::make_unique<PackageInfoSnapshot>();
        PackageInfo* handle = reinterpret_cast<PackageInfo*>(snapshot.get());
        handles.emplace(source, handle);
        PackageInfoSnapshot* value = snapshot.get();
        pending.push_back(std::move(snapshot));

        const char* packageName = source->GetPackageName();
        const char* version = source->GetVersion();
        value->packageName = packageName == nullptr ? "" : packageName;
        value->version = version == nullptr ? "" : version;
        value->typeInfos.reserve(source->GetNumOfTypeInfos());
        for (U32 i = 0; i < source->GetNumOfTypeInfos(); ++i) {
            value->typeInfos.push_back(source->GetTypeInfo(i));
        }
        value->globalMethods.reserve(source->GetNumOfGlobalMethodInfos());
        for (U32 i = 0; i < source->GetNumOfGlobalMethodInfos(); ++i) {
            value->globalMethods.push_back(source->GetGlobalMethodInfo(i));
        }
        value->globalFields.reserve(source->GetNumOfGlobalFieldInfos());
        for (U32 i = 0; i < source->GetNumOfGlobalFieldInfos(); ++i) {
            value->globalFields.push_back(source->GetGlobalFieldInfo(i));
        }
        value->related = BuildOne(source->GetRelatedPackageInfo());
        std::vector<PackageInfo*> subPackages;
        LoaderManager::GetInstance()->GetSubPackages(source, subPackages);
        value->subPackages.reserve(subPackages.size());
        for (PackageInfo* subPackage : subPackages) {
            value->subPackages.push_back(BuildOne(subPackage));
        }
        return handle;
    }

    std::unordered_map<PackageInfo*, PackageInfo*> handles;
    std::vector<std::unique_ptr<PackageInfoSnapshot>> pending;
};
} // namespace

extern "C" void* MCC_LoadPackage(const char* path)
{
    if (path == nullptr || *path == '\0') {
        return reinterpret_cast<void*>(LOAD_FAIL);
    }
    LoaderManager* loaderMgr = LoaderManager::GetInstance();
    if (loaderMgr->FileHasLoaded(path)) {
        return reinterpret_cast<void*>(LOAD_FILENAME_REPEATED);
    }
    if (LoadCJLibrary(path) != E_OK) {
        return reinterpret_cast<void*>(LOAD_FAIL);
    }
    if (!loaderMgr->VisitPackageInfoByPath(path, [](PackageInfo*) {})) {
        loaderMgr->RemovePackageInfo(path);
        return reinterpret_cast<void*>(LOAD_PACKAGE_REPEATED);
    }
    if (loaderMgr->FileHasMultiPackage(path)) {
        loaderMgr->RemovePackageInfo(path);
        return reinterpret_cast<void*>(HAS_MULTI_PACKAGE);
    }
    if (InitCJLibrary(path) != E_OK) {
        return reinterpret_cast<void*>(LOAD_FAIL);
    }
    PackageInfo* snapshot = nullptr;
    bool found = loaderMgr->VisitPackageInfoByPath(path, [&snapshot](PackageInfo* packageInfo) {
        snapshot = PackageInfoSnapshotBuilder().Build(packageInfo);
    });
    return found && snapshot != nullptr ? static_cast<void*>(snapshot) : reinterpret_cast<void*>(LOAD_FAIL);
}

extern "C" PackageInfo* MCC_GetPackageByQualifiedName(const char* packageName)
{
    if (packageName == nullptr || *packageName == '\0') {
        return nullptr;
    }
    return LoaderManager::GetInstance()->GetPackageInfoByName(packageName);
}

extern "C" const char* MCC_GetPackageVersion(PackageInfo* packageInfo)
{
    PackageInfoSnapshot* snapshot = FindPackageInfoSnapshot(packageInfo);
    if (snapshot != nullptr) {
        return snapshot->version.c_str();
    }
    return packageInfo->GetVersion();
}

extern "C" ObjectPtr MCC_GetSubPackages(PackageInfo* packageInfo, TypeInfo* arrayTi)
{
    HandleMark handleMark(*Mutator::GetMutator());
    std::vector<PackageInfo*> subPackages = {};
    if (!CopyPackageInfoSnapshotSubPackages(packageInfo, subPackages)) {
        LoaderManager::GetInstance()->GetSubPackages(packageInfo, subPackages);
    }
    size_t subPkgCnt = subPackages.size();
    // Array<CPointer<Unit>> layout likes { Rarray<CPointer<Unit>>, Int64, Int64 }
    TypeInfo* rawArrayTi = arrayTi->GetFieldType(0); // 0: first field type RawArray<CPointer<Unit>>.ti
    ArrayRef rawArrayObj = ObjectManager::NewKnownWidthArray(subPkgCnt, rawArrayTi,
        ObjectManager::ArrayElemBits::ELEM_64B, AllocType::MOVEABLE_OBJECT);
    for (size_t idx = 0; idx < subPkgCnt; ++idx) {
        rawArrayObj->SetPrimitiveElement(idx, reinterpret_cast<int64_t>(subPackages[idx]));
    }
    Handle rawHandle(Mutator::GetMutator(), rawArrayObj);
    U32 size = arrayTi->GetInstanceSize();
    MSize objSize = MRT_ALIGN(size + TYPEINFO_PTR_SIZE, TYPEINFO_PTR_SIZE);
    MObject* obj = ObjectManager::NewObject(arrayTi, objSize, AllocType::MOVEABLE_OBJECT);
    // set rawArray
    HeapAccess<>::oop_store(&(obj->GetRefField(TYPEINFO_PTR_SIZE)), rawHandle());
    CJArray* cjArray = reinterpret_cast<CJArray*>(reinterpret_cast<Uptr>(obj) + TYPEINFO_PTR_SIZE);
    cjArray->start = 0;
    cjArray->length = subPkgCnt;
    return obj;
}

// for package
extern "C" const char* MCC_GetPackageName(PackageInfo* packageInfo)
{
    PackageInfoSnapshot* snapshot = FindPackageInfoSnapshot(packageInfo);
    if (snapshot != nullptr) {
        return snapshot->packageName.c_str();
    }
    return packageInfo->GetPackageName();
}

extern "C" PackageInfo* MCC_GetRelatedPackageInfo(PackageInfo* packageInfo)
{
    PackageInfoSnapshot* snapshot = FindPackageInfoSnapshot(packageInfo);
    if (snapshot != nullptr) {
        return snapshot->related;
    }
    return packageInfo->GetRelatedPackageInfo(); // todo
}

extern "C" U32 MCC_GetNumOfTypeInfos(PackageInfo* packageInfo)
{
    PackageInfoSnapshot* snapshot = FindPackageInfoSnapshot(packageInfo);
    if (snapshot != nullptr) {
        return static_cast<U32>(snapshot->typeInfos.size());
    }
    return packageInfo->GetNumOfTypeInfos();
}

extern "C" TypeInfo* MCC_GetPackageTypeInfo(PackageInfo* packageInfo, U32 index)
{
    PackageInfoSnapshot* snapshot = FindPackageInfoSnapshot(packageInfo);
    if (snapshot != nullptr) {
        return index < snapshot->typeInfos.size() ? snapshot->typeInfos[index] : nullptr;
    }
    return packageInfo->GetTypeInfo(index);
}

extern "C" U32 MCC_GetPackageNumOfGlobalMethodInfos(PackageInfo* packageInfo)
{
    PackageInfoSnapshot* snapshot = FindPackageInfoSnapshot(packageInfo);
    if (snapshot != nullptr) {
        return static_cast<U32>(snapshot->globalMethods.size());
    }
    return packageInfo->GetNumOfGlobalMethodInfos();
}

extern "C" MethodInfo* MCC_GetPackageGlobalMethodInfo(PackageInfo* packageInfo, U32 index)
{
    PackageInfoSnapshot* snapshot = FindPackageInfoSnapshot(packageInfo);
    if (snapshot != nullptr) {
        return index < snapshot->globalMethods.size() ? snapshot->globalMethods[index] : nullptr;
    }
    return packageInfo->GetGlobalMethodInfo(index);
}

extern "C" U32 MCC_GetPackageNumOfGlobalFieldInfos(PackageInfo* packageInfo)
{
    PackageInfoSnapshot* snapshot = FindPackageInfoSnapshot(packageInfo);
    if (snapshot != nullptr) {
        return static_cast<U32>(snapshot->globalFields.size());
    }
    return packageInfo->GetNumOfGlobalFieldInfos();
}

extern "C" StaticFieldInfo* MCC_GetPackageGlobalFieldInfo(PackageInfo* packageInfo, U32 index)
{
    PackageInfoSnapshot* snapshot = FindPackageInfoSnapshot(packageInfo);
    if (snapshot != nullptr) {
        return index < snapshot->globalFields.size() ? snapshot->globalFields[index] : nullptr;
    }
    return packageInfo->GetGlobalFieldInfo(index);
}

// for reflection, method
#ifndef CJCJ_SELFHOST_LOADER_EH_LEAF // cjcj-runtime rt_loader defines these via Pure-Cangjie ABI
extern "C" const char* MCC_GetMethodName(MethodInfo* methodInfo) { return methodInfo->GetMethodName(); }
#endif // CJCJ_SELFHOST_LOADER_EH_LEAF

extern "C" TypeInfo* MCC_GetMethodReturnType(MethodInfo* methodInfo) { return methodInfo->GetReturnType(); }

#ifndef CJCJ_SELFHOST_LOADER_EH_LEAF
extern "C" U32 MCC_GetMethodModifier(MethodInfo* methodInfo) { return methodInfo->GetModifier(); }

extern "C" bool MCC_MethodEntryPointIsNull(MethodInfo* methodInfo) { return methodInfo->MethodEntryPointIsNull(); }
#endif // CJCJ_SELFHOST_LOADER_EH_LEAF

// The CJ_MCC_ApplyCJ* stubs that can grow the stack arm one attempt (MRT_ArmEntryStackGrow).
static bool TakeEntryStackGrowArm()
{
    Mutator* mutator = Mutator::GetMutator();
    return mutator != nullptr && mutator->TakeEntryStackGrowArm();
}

extern "C" void* MCC_ApplyCJInstanceMethod(MethodInfo* methodInfo, ObjRef obj, void* args)
{
    const bool entryGrowArmed = TakeEntryStackGrowArm();
    if (methodInfo == nullptr) {
        DynamicMethodInfo mthInfo(obj);
        return mthInfo.ApplyCangjieMethod(args);
    }
    return methodInfo->ApplyCJMethod(obj, nullptr, args, nullptr, entryGrowArmed);
}

extern "C" void* MCC_ApplyCJStaticMethod(MethodInfo* methodInfo, void* args, TypeInfo* thisTi)
{
    return methodInfo->ApplyCJMethod(nullptr, nullptr, args, thisTi, TakeEntryStackGrowArm());
}

extern "C" void* MCC_ApplyCJGenericInstanceMethod(MethodInfo* methodInfo, ObjRef obj, void* genericArgs, void* args)
{
    return methodInfo->ApplyCJMethod(obj, genericArgs, args, nullptr, TakeEntryStackGrowArm());
}

extern "C" void* MCC_ApplyCJGenericStaticMethod(MethodInfo* methodInfo, void* genericArgs,
                                                void* args, TypeInfo* thisTi)
{
    return methodInfo->ApplyCJMethod(nullptr, genericArgs, args, thisTi, TakeEntryStackGrowArm());
}

#ifndef CJCJ_SELFHOST_LOADER_EH_LEAF
extern "C" U32 MCC_GetNumOfActualParameters(MethodInfo* methodInfo)
{
    return methodInfo->GetNumOfActualParameterInfos();
}
extern "C" U32 MCC_GetNumOfGenericParameters(MethodInfo* methodInfo)
{
    return methodInfo->GetNumOfGenericParameterInfos();
}
#endif // CJCJ_SELFHOST_LOADER_EH_LEAF

extern "C" ParameterInfo* MCC_GetActualParameterInfo(MethodInfo* methodInfo, U32 index)
{
    return methodInfo->GetActualParameterInfo(index);
}

#ifndef CJCJ_SELFHOST_LOADER_EH_LEAF
extern "C" GenericTypeInfo* MCC_GetGenericParameterInfo(MethodInfo* methodInfo, U32 index)
{
    return methodInfo->GetGenericParameterInfo(index);
}
#endif // CJCJ_SELFHOST_LOADER_EH_LEAF

extern "C" bool MCC_CheckMethodActualArgs(MethodInfo* methodInfo, void* genericArgs, void* args)
{
    return methodInfo->CheckMethodActualArgs(genericArgs, args);
}

extern "C" void* MCC_GetMethodAnnotations(MethodInfo* methodInfo, TypeInfo* arrayTi)
{
    return methodInfo->GetAnnotations(arrayTi);
}

static void RepalceLastDot(char* str)
{
    char *ptr1 = str;
    char *ptr2 = str;

    while (*ptr2 != '\0') {
        if (*ptr2 == '.') {
            ptr1 = ptr2;
        }
        if ((*ptr2 == '<' || *ptr2 == ',' || *ptr2 == '>' || *(ptr2 + 1) == '\0') && *ptr1 == '.') {
            *ptr1 = ':';
            ptr1 = ptr2; // reset ptr1 to ptr2's position
        }
        ptr2++;
    }
}

extern "C" TypeInfo* MCC_GetTypeByQualifiedName(char* qualifiedName)
{
    if (qualifiedName == nullptr || *qualifiedName == '\0') {
        return nullptr;
    }
    RepalceLastDot(qualifiedName);
    return LoaderManager::GetInstance()->FindTypeInfoFromLoadedFiles(qualifiedName);
}

// class/struct/interface
extern "C" TypeInfo* MCC_GetTypeByMangledName(const char* mangledName)
{
    if (mangledName == nullptr || *mangledName == '\0') {
        return nullptr;
    }
    return LoaderManager::GetInstance()->FindTypeInfoFromLoadedFiles(mangledName);
}

extern "C" TypeTemplate* MCC_GetTypeTemplate(char* name)
{
    if (name == nullptr || *name == '\0') {
        return nullptr;
    }
    RepalceLastDot(name);
    return LoaderManager::GetInstance()->FindTypeTemplateFromLoadedFiles(name);
}

static TypeInfo* GetActualTypeFromGenericType(GenericTypeInfo* genericTi, void* args, GenericTypeInfo* genericArgs)
{
    CJArray* cjArray = static_cast<CJArray*>(args);
    TypeInfo** actualTypeInfos = reinterpret_cast<TypeInfo**>(&(cjArray->rawPtr->data));
    U64 len = genericTi->GetGenericArgsNum();
    if (len == 0) {
        return nullptr;
    }
    void* mem = calloc(len, TYPEINFO_PTR_SIZE);
    CHECK_DETAIL(mem != nullptr, "GetActualTypeFromGenericType calloc failed");
    TypeInfo** typeInfos = static_cast<TypeInfo**>(mem);
    for (U64 idx = 0; idx < len; ++idx) {
        GenericTypeInfo* genericArg = static_cast<GenericTypeInfo*>(genericTi->GetGenericArg(idx));
        if (genericArg == nullptr) {
            free(mem);
            return nullptr;
        }
        if (genericArg->IsGenericCustom()) {
            typeInfos[idx] = GetActualTypeFromGenericType(genericArg, args, genericArgs);
        } else if (genericArg->IsGeneric()) {
            for (U64 argIdx = 0; argIdx < cjArray->rawPtr->len; ++argIdx) {
                if (genericArg == genericArgs->GetGenericArg(argIdx)) {
                    typeInfos[idx] = actualTypeInfos[argIdx];
                    break;
                }
            }
        } else {
            typeInfos[idx] = reinterpret_cast<TypeInfo*>(genericArg);
        }
        if (typeInfos[idx] == nullptr) {
            free(mem);
            return nullptr;
        }
    }
    TypeInfo* ti = TypeInfoManager::GetTypeInfoManager().GetOrCreateTypeInfo(
        genericTi->GetSourceGeneric(), len, typeInfos);
    free(mem);
    mem = nullptr;
    return ti;
}

static bool CheckGenericConstraint(GenericTypeInfo* genericTi, TypeInfo* ti, void* args, GenericTypeInfo* genericArgs)
{
    for (U64 constraintIdx = 0; constraintIdx < genericTi->GetGenericConstraintNum(); ++constraintIdx) {
        TypeInfo* constraintTi = genericTi->GetGenericConstraint(constraintIdx);
        if (constraintTi->IsGeneric()) {
            constraintTi =
                GetActualTypeFromGenericType(reinterpret_cast<GenericTypeInfo*>(constraintTi), args, genericArgs);
        }
        if (ti == nullptr || !ti->IsGenericConstraintSatisfied(constraintTi)) {
            return false;
        }
    }
    return true;
}

extern "C" TypeInfo* MCC_GetOrCreateTypeInfoForReflect(TypeTemplate* tt, void* args)
{
    if (tt == nullptr || args == nullptr) {
        return nullptr;
    }
    CJArray* cjArray = static_cast<CJArray*>(args);
    U64 len = cjArray->rawPtr->len;
    if (len == 0) {
        return nullptr;
    }

    if (tt->IsRawArray() || tt->IsVArray() || tt->IsCPointer()) {
        if (len != 1) {
            return nullptr;
        }
    } else {
        if (tt->GetTypeArgNum() != len) {
            return nullptr;
        }
    }

    ReflectInfo* reflectInfo = tt->GetReflectInfo();
    if (reflectInfo == nullptr || reflectInfo->GetDeclaringGenericTypeInfo() == nullptr) {
        return nullptr;
    }
    GenericTypeInfo* genericArgs = reinterpret_cast<GenericTypeInfo*>(reflectInfo->GetDeclaringGenericTypeInfo());
    Uptr base = reinterpret_cast<Uptr>(&(cjArray->rawPtr->data));
    void* mem = calloc(len, TYPEINFO_PTR_SIZE);
    TypeInfo** typeInfos = static_cast<TypeInfo**>(mem);
    CHECK_DETAIL(mem != nullptr, "MCC_GetOrCreateTypeInfoForReflect calloc failed");
    for (U64 idx = 0; idx < len; ++idx) {
        typeInfos[idx] = *reinterpret_cast<TypeInfo**>(base + idx * TYPEINFO_PTR_SIZE);
        GenericTypeInfo* genericArg = static_cast<GenericTypeInfo*>(genericArgs->GetGenericArg(idx));
        if (!CheckGenericConstraint(genericArg, typeInfos[idx], args, genericArgs)) {
            free(mem);
            mem = nullptr;
            return nullptr;
        }
    }
    TypeInfo* ti = TypeInfoManager::GetTypeInfoManager().GetOrCreateTypeInfo(tt, len, typeInfos);
    free(mem);
    mem = nullptr;
    return ti;
}

#ifndef CJCJ_SELFHOST_TYPEINFO_LEAF // cjcj-runtime rt_obj defines these via Pure-Cangjie ABI (CjcjSelfhost.cmake)
extern "C" const char* MCC_GetTypeName(TypeInfo* ti) { return ti->GetName(); }

extern "C" bool MCC_IsInterface(TypeInfo* ti) { return ti->IsInterface(); }

extern "C" bool MCC_IsClass(TypeInfo* ti) { return ti->IsClass(); }

extern "C" bool MCC_IsStruct(TypeInfo* ti) { return ti->IsStruct(); }

extern "C" bool MCC_IsPrimitive(TypeInfo* ti) { return ti->IsPrimitiveType(); }

extern "C" bool MCC_IsGeneric(TypeInfo* ti) { return ti->IsGeneric(); }

extern "C" bool MCC_IsEnum(TypeInfo* ti) { return ti->IsEnum() || ti->IsTempEnum(); }

extern "C" bool MCC_IsFunction(TypeInfo* ti)
{
    if (ti->IsFunc()) {
        return true;
    }
    auto super = ti->GetSuperTypeInfo();
    if (super == nullptr) {
        return false;
    }
    return super->IsFunc();
}

extern "C" bool MCC_IsTuple(TypeInfo* ti) { return ti->IsTuple(); }

extern "C" bool MCC_IsReflectUnsupportedType(TypeInfo* ti) { return ti->IsReflectUnsupportedType(); }
#endif // CJCJ_SELFHOST_TYPEINFO_LEAF

// reflect support enum
#ifndef CJCJ_SELFHOST_LOADER_EH_LEAF
extern "C" U32 MCC_GetNumOfEnumConstructorInfos(TypeInfo* ti)
{
    if (!ti->IsEnum() && !ti->IsTempEnum()) {
        return 0;
    }
    return ti->GetNumOfEnumCtor();
}

extern "C" EnumCtorInfo* MCC_GetEnumConstructorInfo(TypeInfo* ti, U32 idx)
{
    return ti->GetEnumCtor(idx);
}

extern "C" const char* MCC_GetEnumConstructorName(EnumCtorInfo* ti)
{
    return ti->GetName();
}
#endif // CJCJ_SELFHOST_LOADER_EH_LEAF

extern "C" EnumCtorInfo* MCC_GetEnumConstructorInfoFromAny(ObjRef obj)
{
    if (obj == nullptr) {
        return nullptr;
    }
    TypeInfo* ti = obj->GetTypeInfo();
    if (ti == nullptr || (!ti->IsEnum() && !ti->IsTempEnum())) {
        return nullptr;
    }
    EnumInfo* enumInfo = ti->GetEnumInfo();
    if (ti->IsEnumCtor()) {
        TypeInfo* super = ti->GetSuperTypeInfo();
        enumInfo = super != nullptr ? super->GetEnumInfo() : nullptr;
    }
    if (enumInfo == nullptr) {
        return nullptr;
    }

    I32 tag = FieldInitializer::GetEnumTag(obj, ti);
    if (tag < 0 || static_cast<U32>(tag) >= enumInfo->GetNumOfEnumCtor()) {
        return nullptr;
    }
    return enumInfo->GetEnumCtor(static_cast<U32>(tag));
}

#ifndef CJCJ_SELFHOST_LOADER_EH_LEAF
extern "C" bool MCC_IsBox(TypeInfo* ti)
{
    return ti->IsBoxClass();
}
#endif // CJCJ_SELFHOST_LOADER_EH_LEAF

#ifndef CJCJ_SELFHOST_TYPEINFO_LEAF // cjcj-runtime rt_obj defines these via Pure-Cangjie ABI (CjcjSelfhost.cmake)
extern "C" TypeInfo** MCC_GetTypeArgs(TypeInfo* ti)
{
    return ti->GetTypeArgs();
}

// reflect support function
extern "C" U32 MCC_GetNumOfFunctionSignatureTypes(TypeInfo* funcTi)
{
    TypeInfo* ti = nullptr;
    auto super = funcTi->GetSuperTypeInfo();
    if (funcTi->IsFunc()) {
        ti = funcTi;
    } else if (super != nullptr && super->IsFunc()) {
        ti = super;
    } else {
        return 0;
    }

    // Now, `super` both are Closure type.
    // Get function type from Closure type, i.e., typeArgs[0]:
    TypeInfo* funcType = ti->GetTypeArgs()[0];
    U16 typeArgNum = funcType->GetTypeArgNum();

    return typeArgNum;
}

extern "C" TypeInfo** MCC_GetFunctionSignatureTypes(TypeInfo* funcTi)
{
    TypeInfo* ti = nullptr;
    auto super = funcTi->GetSuperTypeInfo();
    if (funcTi->IsFunc()) {
        ti = funcTi;
    } else if (super != nullptr && super->IsFunc()) {
        ti = super;
    } else {
        return nullptr;
    }

    // Now, `super` both are Closure type.
    // Get function type from Closure type, i.e., typeArgs[0]:
    TypeInfo* funcType = ti->GetTypeArgs()[0];

    TypeInfo** params = funcType->GetTypeArgs();
    return params;
}
#endif // CJCJ_SELFHOST_TYPEINFO_LEAF

// for tuple
extern "C" U32 MCC_GetNumOfFieldTypes(TypeInfo* ti)
{
    U32 num = ti->GetFieldNum();
    if ((ti->IsEnum() || ti->IsTempEnum()) && !ti->IsZeroSizedEnum()) {
        if (ti->IsOptionLikeUnassociatedCtor()) {
            return num - 2;
        }
        return num - 1;
    }
    return num;
}

extern "C" TypeInfo** MCC_GetFieldTypes(TypeInfo* ti)
{
    TypeInfo** fieldTypes = ti->GetFieldTypes();
    if ((ti->IsEnum() || ti->IsTempEnum()) && !ti->IsZeroSizedEnum()) {
        if (ti->IsOptionLikeUnassociatedCtor()) {
            // The unassociated constructor in option-like enum, don't have field,
            // but its fieldtypes has two placeholder, so return nullptr.
            return nullptr;
        }
        // skip the tag
        return fieldTypes + 1;
    }
    return fieldTypes;
}

// MCC_NewAndInitEnumTupleObject - Creates and initializes objects for enum and tuple types
// This function is specifically designed to handle object creation for:
// 1. Enum types (including temporary enums)
// 2. Tuple types
extern "C" ObjRef MCC_NewAndInitEnumTupleObject(TypeInfo* ti, void* args)
{
    if (args == nullptr) {
        return nullptr;
    }
    HandleMark handleMark(*Mutator::GetMutator());
    Handle arguments(Mutator::GetMutator(),
        reinterpret_cast<BaseObject*>(static_cast<CJArray*>(args)->GetRawArray()));
    CJArray argumentValue = *static_cast<CJArray*>(args);
    MSize size = MRT_ALIGN(ti->GetInstanceSize() + TYPEINFO_PTR_SIZE, TYPEINFO_PTR_SIZE);
    ObjRef obj = nullptr;

    if (ti->IsEnum() || ti->IsTempEnum()) {
        obj = FieldInitializer::CreateEnumObject(ti, size);
    } else if (ti->IsTuple()) {
        obj = ObjectManager::NewObject(ti, size, AllocType::MOVEABLE_OBJECT);
        if (obj == nullptr) {
            VLOG(REPORT, "MCC_NewAndInitEnumTupleObject new tuple object failed and throw OutOfMemoryError");
            ExceptionManager::CheckAndThrowPendingException("ObjectManager::NewObject return nullptr");
            return {};
        }
    } else {
        LOG(RTLOG_FATAL, "MCC_NewAndInitEnumTupleObject: unsupported type %s", ti->GetName());
    }

    if (obj == nullptr) {
        VLOG(REPORT, "Allocating object %s (%" PRIu32 " B) failed and throw OutOfMemoryError",
             ti->GetName(), size);
        ExceptionManager::CheckAndThrowPendingException("MCC_NewAndInitEnumTupleObject: Object creation failed");
        return nullptr;
    }

    // Parse fields from args and store them into obj.
    Handle objectHandle(Mutator::GetMutator(), obj);
    StorePlain(RootSlotAt(&argumentValue.rawPtr), from_object(arguments()));
    FieldInitializer::SetFieldFromArgs(obj, ti, &argumentValue);
    return static_cast<MObject*>(objectHandle());
}

extern "C" ObjRef MCC_GetAssociatedValues(ObjRef obj, TypeInfo* arrayTi)
{
    HandleMark handleMark(*Mutator::GetMutator());
    Handle objectHandle(Mutator::GetMutator(), obj);
    TypeInfo* ti = obj->GetTypeInfo();
    U16 fieldNum = ti->GetFieldNum();
    // For enum and temp enum, except zero-sized enum, fields include the tag,
    // but the tag is not part of associated values, need skip the tag.
    // Option-like-ref enum has no tag, but the first element in the fields is a placeholder, so need skip too.
    if (ti->IsEnum() || ti->IsTempEnum()) {
        if (!ti->IsEnumCtor()) {
            // The object's TypeInfo(ti) is the enum's TypeInfo.
            // Read the tag, and get constructor's TypeInfo based on the tag.
            EnumInfo* enumInfo = ti->GetEnumInfo();
            if (enumInfo == nullptr) {
                fieldNum = 0;
            } else {
                I32 tag = FieldInitializer::GetEnumTag(obj, ti);
                TypeInfo* ctorTi = (tag >= 0 && static_cast<U32>(tag) < enumInfo->GetNumOfEnumCtor())
                    ? enumInfo->GetCtorTypeInfo(static_cast<U32>(tag))
                    : nullptr;
                if (ctorTi == nullptr) {
                    fieldNum = 0;
                } else {
                    ti = ctorTi;
                    fieldNum = ti->GetFieldNum();
                }
            }
        }
        if (fieldNum > 0 && !ti->IsZeroSizedEnum()) {
            if (ti->IsOptionLikeUnassociatedCtor()) {
                // 2: the unassociated constructor in option-like enum, fieldtypes has two element,
                //    they are placeholder, not part of associatd values, need skip them.
                fieldNum = fieldNum >= 2 ? static_cast<U16>(fieldNum - 2) : 0;
            } else {
                fieldNum -= 1;
            }
        }
    }

    TypeInfo* rawArrayTi = arrayTi->GetFieldType(0);
    ArrayRef array = ObjectManager::NewArray(fieldNum, rawArrayTi, AllocType::MOVEABLE_OBJECT);
    if (array == nullptr) {
        VLOG(REPORT, "MCC_GetAssociatedValues new array failed and throw OutOfMemoryError");
        ExceptionManager::CheckAndThrowPendingException("ObjectManager::NewArray return nullptr");
        return {};
    }
    // Extract fields from obj and put them into array.
    Handle arrayHandle(Mutator::GetMutator(), array);
    FieldInitializer::SetElementFromObject(array, static_cast<MObject*>(objectHandle()), ti, fieldNum);

    U32 size = arrayTi->GetInstanceSize();
    MSize arrayObjSize = MRT_ALIGN(size + TYPEINFO_PTR_SIZE, TYPEINFO_PTR_SIZE);
    ObjRef arrayObj = ObjectManager::NewObject(arrayTi, arrayObjSize, AllocType::MOVEABLE_OBJECT);
    if (arrayObj == nullptr) {
        VLOG(REPORT, "MCC_GetAssociatedValues new object failed and throw OutOfMemoryError");
        ExceptionManager::CheckAndThrowPendingException("ObjectManager::NewObject return nullptr");
        return {};
    }
    HeapAccess<>::oop_store(&(arrayObj->GetRefField(TYPEINFO_PTR_SIZE)), arrayHandle());
    CJArray* cjArray = reinterpret_cast<CJArray*>(reinterpret_cast<Uptr>(arrayObj) + TYPEINFO_PTR_SIZE);
    cjArray->start = 0;
    cjArray->length = fieldNum;
    return arrayObj;
}

#ifndef CJCJ_SELFHOST_LOADER_EH_LEAF
// @deprecated
extern "C" U32 MCC_GetQualifiedNameLength(TypeInfo* ti) { return 0; }
// @deprecated
extern "C" void MCC_GetQualifiedName(TypeInfo* ti, char* qualifiedName) {}

// member functions
extern "C" U32 MCC_GetNumOfInstanceMethodInfos(TypeInfo* ti)
{
    return ti->GetNumOfInstanceMethodInfos();
}

extern "C" MethodInfo* MCC_GetInstanceMethodInfo(TypeInfo* ti, U32 index)
{
    return ti->GetInstanceMethodInfo(index);
}

// static member functions
extern "C" U32 MCC_GetNumOfStaticMethodInfos(TypeInfo* ti)
{
    return ti->GetNumOfStaticMethodInfos();
}

extern "C" MethodInfo* MCC_GetStaticMethodInfo(TypeInfo* ti, U32 index)
{
    return ti->GetStaticMethodInfo(index);
}

// member variables
extern "C" U32 MCC_GetNumOfInstanceFieldInfos(TypeInfo* ti)
{
    return ti->GetNumOfInstanceFieldInfos();
}

extern "C" InstanceFieldInfo* MCC_GetInstanceFieldInfo(TypeInfo* ti, U32 index)
{
    return ti->GetInstanceFieldInfo(index);
}

// static member functions
extern "C" U32 MCC_GetNumOfStaticFieldInfos(TypeInfo* ti)
{
    return ti->GetNumOfStaticFieldInfos();
}

extern "C" StaticFieldInfo* MCC_GetStaticFieldInfo(TypeInfo* ti, U32 index)
{
    return ti->GetStaticFieldInfo(index);
}

extern "C" U32 MCC_GetTypeInfoModifier(TypeInfo* ti) { return ti->GetModifier(); }
#endif // CJCJ_SELFHOST_LOADER_EH_LEAF


#ifndef CJCJ_SELFHOST_TYPEINFO_LEAF // cjcj-runtime rt_obj defines these via Pure-Cangjie ABI (CjcjSelfhost.cmake)
extern "C" TypeInfo* MCC_GetSuperTypeInfo(TypeInfo* ti) { return ti->GetSuperTypeInfo(); }
#endif // CJCJ_SELFHOST_TYPEINFO_LEAF

extern "C" U32 MCC_GetNumOfInterface(TypeInfo* ti)
{
    return LoaderManager::GetInstance()->GetNumOfInterface(ti);
}

extern "C" TypeInfo* MCC_GetInterface(TypeInfo* ti, U32 idx)
{
    return LoaderManager::GetInstance()->GetInterface(ti, idx);
}

// field
#ifndef CJCJ_SELFHOST_LOADER_EH_LEAF
extern "C" const char* MCC_GetInstanceFieldName(InstanceFieldInfo* fieldInfo, TypeInfo* declaringTypeInfo)
{
    return fieldInfo->GetName(declaringTypeInfo);
}

extern "C" const char* MCC_GetStaticFieldName(StaticFieldInfo* fieldInfo) { return fieldInfo->GetName(); }

extern "C" TypeInfo* MCC_GetInstanceFieldType(InstanceFieldInfo* fieldInfo, TypeInfo* declaringTypeInfo)
{
    return fieldInfo->GetFieldType(declaringTypeInfo);
}

extern "C" TypeInfo* MCC_GetStaticFieldType(StaticFieldInfo* fieldInfo) { return fieldInfo->GetFieldType(); }

extern "C" U32 MCC_GetInstanceFieldModifier(InstanceFieldInfo* fieldInfo) { return fieldInfo->GetModifier(); }

extern "C" U32 MCC_GetStaticFieldModifier(StaticFieldInfo* fieldInfo) { return fieldInfo->GetModifier(); }
#endif // CJCJ_SELFHOST_LOADER_EH_LEAF

extern "C" void* MCC_GetInstanceFieldValue(InstanceFieldInfo* fieldInfo, TypeInfo* declaringTypeInfo, ObjRef obj)
{
    return fieldInfo->GetValue(declaringTypeInfo, obj);
}

extern "C" void MCC_SetInstanceFieldValue(InstanceFieldInfo* fieldInfo, TypeInfo* declaringTypeInfo,
                                          ObjRef obj, ObjRef newValue)
{
    fieldInfo->SetValue(declaringTypeInfo, obj, newValue);
}

extern "C" void* MCC_GetStaticFieldValue(StaticFieldInfo* fieldInfo) { return fieldInfo->GetValue(); }

extern "C" void MCC_SetStaticFieldValue(StaticFieldInfo* fieldInfo, ObjRef newValue)
{
    fieldInfo->SetValue(newValue);
}

extern "C" void* MCC_GetInstanceFieldAnnotations(InstanceFieldInfo* fieldInfo, TypeInfo* arrayTi)
{
    return fieldInfo->GetAnnotations(arrayTi);
}

extern "C" void* MCC_GetStaticFieldAnnotations(StaticFieldInfo* fieldInfo, TypeInfo* arrayTi)
{
    return fieldInfo->GetAnnotations(arrayTi);
}

// for reflect, parameter
#ifndef CJCJ_SELFHOST_LOADER_EH_LEAF
extern "C" const char* MCC_GetParameterName(ParameterInfo* parameterInfo) { return parameterInfo->GetName(); }

extern "C" U32 MCC_GetParameterIndex(ParameterInfo* parameterInfo) { return parameterInfo->GetIndex(); }

extern "C" TypeInfo* MCC_GetParameterType(ParameterInfo* parameterInfo) { return parameterInfo->GetType(); }
#endif // CJCJ_SELFHOST_LOADER_EH_LEAF

extern "C" void* MCC_GetParameterAnnotations(ParameterInfo* parameterInfo, TypeInfo* arrayTi)
{
    return parameterInfo->GetAnnotations(arrayTi);
}

static bool IsLocalAddress(const void* address)
{
    if (address == nullptr || Heap::IsHeapAddress(address)) {
        return false;
    }

    // A running region belongs to the mutator bound to this thread. An
    // unattached native caller has no region to query, even before scheduler
    // initialization or after the logical mutator has been detached.
    const Mutator* mutator = ThreadLocal::GetMutator();
    return mutator != nullptr && mutator->IsLocalRegionAddress(reinterpret_cast<MAddress>(address));
}

static bool IsManagedStackAddress(const void* address)
{
    Mutator* mutator = ThreadLocal::GetMutator();
    return address != nullptr && mutator != nullptr && mutator->IsStackAddr(reinterpret_cast<MAddress>(address));
}

extern "C" ObjectPtr CJ_MCC_ReadRefField(const ObjectPtr obj, RefField<false>* field)
{
    // Existing compiled callers still use this entry until cjcj-llvm#18
    // switches their slow paths to the preloaded ZBarrierSetRuntime entries.
    if (Heap::IsHeapAddress(field)) {
        return HeapAccess<>::oop_load(&(*field));
    }
    if (IsGlobalStruct(obj, reinterpret_cast<MAddress>(field))) {
        return NativeAccess<>::oop_load(&(NativeSlotAt(static_cast<void*>(field))));
    }
    const zaddress_unsafe bits = RootSlotAt(static_cast<void*>(field)).LoadPlain();
    ObjectPtr plain = static_cast<ObjectPtr>(reinterpret_cast<void*>(raw(bits)));
    if (!Heap::IsHeapAddress(plain) &&
        (IsLocalAddress(field) || IsLocalAddress(plain) || IsManagedStackAddress(plain))) {
        return plain;
    }
    return to_object(safe(bits));
}

extern "C" ObjectPtr CJ_MCC_ReadWeakRef(const ObjectPtr obj, RefField<false>* field)
{
    return HeapAccess<ON_WEAK_OOP_REF>::oop_load(&(*field));
}
static ATTR_NO_INLINE void ReadStructFieldSlow(MAddress dstPtr, ObjectPtr obj, MAddress srcField,
                                               size_t size, GCTib gctib)
{
    if (Heap::IsHeapAddress(srcField)) {
        HeapAccess<>::value_copy(ValuePayload(reinterpret_cast<std::byte*>(srcField), size, gctib, ValuePayload::Kind::Heap),
        ValuePayload(reinterpret_cast<std::byte*>(dstPtr), size));
        return;
    }
    if (IsGlobalStruct(obj, srcField)) {
        NativeAccess<>::value_copy(ValuePayload(reinterpret_cast<std::byte*>(srcField), size, gctib, ValuePayload::Kind::Native),
        ValuePayload(reinterpret_cast<std::byte*>(dstPtr), size));
        return;
    }
    CHECK_DETAIL(memmove_s(reinterpret_cast<void*>(dstPtr), size,
                           reinterpret_cast<const void*>(srcField), size) == EOK,
                 "plain value struct read failed");
}

extern "C" void CJ_MCC_ReadStructField(MAddress dstPtr, ObjectPtr obj, MAddress srcField, size_t size, GCTib gctib)
{
#if defined(MRT_DEBUG) && (MRT_DEBUG == 1)
    if (Heap::IsHeapAddress((void*)dstPtr)) {
        LOG(RTLOG_FATAL, "dstPtr is in heap");
    }
#endif
    if (UNLIKELY(size == 0)) {
        return;
    }
    if (LIKELY(g_cjHeapRangeCount == 1)) {
        const uintptr_t base = g_cjHeapRangeStart[0];
        const uintptr_t span = g_cjHeapRangeEnd[0] - base;
        if (LIKELY((srcField - base) < span)) {
            if (LIKELY(!((dstPtr - base) < span) && gctib.IsGCTibWord())) {
                size_t leadBytes = 0;
                const uint64_t mask = ZValueCopy::ExtractInlineTibMask(gctib, srcField, srcField, size, leadBytes);
                ZValueCopy::copy_inline_bitmap<ValuePayload::Kind::Heap, ValuePayload::Kind::Uncolored>(
                    reinterpret_cast<std::byte*>(dstPtr), reinterpret_cast<std::byte*>(srcField),
                    size, mask, leadBytes);
                return;
            }
        } else if (IsGlobalStruct(obj, srcField)) {
            if (LIKELY(!((dstPtr - base) < span) && gctib.IsGCTibWord())) {
                size_t leadBytes = 0;
                const uint64_t mask = ZValueCopy::ExtractInlineTibMask(gctib, srcField, srcField, size, leadBytes);
                ZValueCopy::copy_inline_bitmap<ValuePayload::Kind::Native, ValuePayload::Kind::Uncolored>(
                    reinterpret_cast<std::byte*>(dstPtr), reinterpret_cast<std::byte*>(srcField),
                    size, mask, leadBytes);
                return;
            }
        } else {
            ZValueCopy::copy_primitive_fast(reinterpret_cast<std::byte*>(dstPtr),
                                            reinterpret_cast<const std::byte*>(srcField), size);
            return;
        }
    }
    ReadStructFieldSlow(dstPtr, obj, srcField, size, gctib);
}
extern "C" ObjectPtr CJ_MCC_ReadStaticRef(NativeSlot* field)
{
    return NativeAccess<>::oop_load(&(*field));
}
extern "C" void CJ_MCC_ReadStaticStruct(MAddress dstPtr, size_t dstSize, MAddress srcPtr, size_t srcSize, GCTib gctib)
{
    NativeAccess<>::value_copy(ValuePayload(reinterpret_cast<std::byte*>(srcPtr), dstSize, gctib, ValuePayload::Kind::Native),
        ValuePayload(reinterpret_cast<std::byte*>(dstPtr), dstSize));
}
extern "C" void* MCC_GetTypeInfoAnnotations(TypeInfo* cls, TypeInfo* arrayTi) { return cls->GetAnnotations(arrayTi); }

// for generic
// The CJ_MCC_* lookup entries below try the calling thread's
// TypeInfoLookupCache inline before entering the runtime lookup, which
// re-checks it and fills it on a miss.
extern "C" TypeInfo* CJ_MCC_GetOrCreateTypeInfo(TypeTemplate* typeTemplate, U32 argSize, TypeInfo* typeArgs[])
{
    TypeInfo* cached = TypeInfoLookupCache::LookupGeneric(typeTemplate, argSize, typeArgs);
    if (LIKELY(cached != nullptr)) {
        return cached;
    }
    return TypeInfoManager::GetTypeInfoManager().GetOrCreateTypeInfo(typeTemplate, argSize, typeArgs);
}

extern "C" bool CJ_MCC_IsSubType(TypeInfo* typeInfo, TypeInfo* superTypeInfo)
{
    if (typeInfo == nullptr || superTypeInfo == nullptr) {
        return false;
    }
    if (typeInfo == superTypeInfo) {
        return true;
    }
    const int cached = TypeInfoLookupCache::LookupSubType(typeInfo, superTypeInfo);
    if (LIKELY(cached >= 0)) {
        return cached != 0;
    }
    if (typeInfo->IsGenericTypeInfo() || superTypeInfo->IsGenericTypeInfo()) {
        return typeInfo->IsSubTypeSlowForLoader(superTypeInfo);
    }
    return typeInfo->IsSubType(superTypeInfo);
}

// Heap reservations are fixed once ZGC initializes them (zAddress.cpp:250), so
// each tuple level classifies its payload once instead of rescanning every heap
// range per reference field. An inline nested tuple lies inside its container's
// payload and inherits a known classification. Passed by value: an address-taken
// local would cost the entry point its tail call and a stack-protector canary.
enum class TuplePayload : U8 { UNCLASSIFIED, HEAP, NON_HEAP };

static bool IsTupleTypeOf(ObjectPtr obj, TypeInfo* typeInfo, TypeInfo* targetTypeInfo, TuplePayload payload)
{
    // targetTypeInfo may not be of the tuple type. In this case, false is returned.
    if (!targetTypeInfo->IsTuple()) {
        return false;
    }
    TypeInfo* ti = typeInfo;
    U32 base = 0;
    if (typeInfo == nullptr) {
        ti = obj->GetTypeInfo();
        // 8: typeInfo offset
        base = 8;
    }
    if (ti == nullptr) {
        LOG(RTLOG_FATAL, "IsTupleTypeOf: get typeInfo failed");
    }
    if (!ti->IsTuple()) {
        return false;
    }
    if (ti->GetUUID() == targetTypeInfo->GetUUID()) {
        return true;
    }
    const U16 fieldNum = ti->GetFieldNum();
    if (fieldNum != targetTypeInfo->GetFieldNum()) {
        return false;
    }
    for (U16 idx = 0; idx < fieldNum; ++idx) {
        TypeInfo* fieldTypeInfo = ti->GetFieldType(idx);
        TypeInfo* fieldTargetTI = targetTypeInfo->GetFieldType(idx);
        U32 offset = ti->GetFieldOffset(idx) + base;
        ObjectPtr curObj = nullptr;
        if (fieldTargetTI->IsRef()) {
            if (!fieldTypeInfo->IsClass() && !fieldTypeInfo->IsInterface() &&
                !(fieldTypeInfo->IsFunc() && fieldTargetTI->IsFunc())) {
                return false;
            }
            if (payload == TuplePayload::UNCLASSIFIED) {
                payload = Heap::IsHeapAddress(obj) ? TuplePayload::HEAP : TuplePayload::NON_HEAP;
            }
            if (payload == TuplePayload::HEAP) {
                curObj = HeapAccess<>::oop_load(&(obj->GetRefField(offset)));
            } else {
                // Non-heap tuple payloads contain uncolored stack roots, not
                // HeapSlot zpointer encodings. This gc-leaf call consumes the
                // caller's rooted record without introducing a safepoint.
                curObj = to_object(safe(RootSlotAt(reinterpret_cast<MAddress>(obj) + offset).LoadPlain()));
            }
            TypeInfo* curti = curObj->GetTypeInfo();
            if (!curti->IsSubType(fieldTargetTI)) {
                return false;
            }
        } else if (fieldTargetTI->IsTuple()) {
            curObj = reinterpret_cast<ObjectPtr>(reinterpret_cast<Uptr>(obj) + offset);
            if (!IsTupleTypeOf(curObj, fieldTypeInfo, fieldTargetTI, payload)) {
                return false;
            }
        } else if (!fieldTypeInfo->IsSubType(fieldTargetTI)) {
            return false;
        }
    }
    return true;
}

extern "C" bool CJ_MCC_IsTupleTypeOf(ObjectPtr obj, TypeInfo* typeInfo, TypeInfo* targetTypeInfo)
{
    if (obj == nullptr || targetTypeInfo == nullptr) {
        return false;
    }
    return IsTupleTypeOf(obj, typeInfo, targetTypeInfo, TuplePayload::UNCLASSIFIED);
}

static ATTR_NO_INLINE void CopyGenericFieldSlow(const ObjectPtr obj, void* fieldPtr, const ObjectPtr src, size_t size)
{
    if (src == nullptr || size == 0) {
        return;
    }
    ObjectPtr dst = obj;
    void* fp = fieldPtr;
    if ((dst != nullptr && !dst->HasRefField()) || (!Heap::IsHeapAddress(dst) && !Heap::IsHeapAddress(src))) {
        ZValueCopy::copy_primitive_fast(static_cast<std::byte*>(fp),
                                        reinterpret_cast<const std::byte*>(src) + TYPEINFO_PTR_SIZE, size);
        return;
    }
    if (!Heap::IsHeapAddress(dst) && Heap::IsHeapAddress(src)) {
        HeapAccess<>::value_copy(
            ValuePayload(reinterpret_cast<std::byte*>(src) + TYPEINFO_PTR_SIZE, size, src,
                         reinterpret_cast<std::byte*>(src) + TYPEINFO_PTR_SIZE),
            ValuePayload(reinterpret_cast<std::byte*>(fp), size));
        return;
    }
    HeapAccess<>::value_copy(
        ValuePayload(reinterpret_cast<std::byte*>(src) + TYPEINFO_PTR_SIZE, size),
        ValuePayload(reinterpret_cast<std::byte*>(fp), size, dst, reinterpret_cast<std::byte*>(fp)));
}

static void CopyMaybeLocalGeneric(ObjectPtr owner, void* field, ObjectPtr src, size_t size);

static ATTR_NO_INLINE void WriteGenericSlow(const ObjectPtr obj, void* fieldPtr, const ObjectPtr src, size_t size)
{
    if (IsLocalAddress(obj) || IsLocalAddress(src)) {
        CopyMaybeLocalGeneric(obj, fieldPtr, src, size);
        return;
    }
    CopyGenericFieldSlow(obj, fieldPtr, src, size);
}

static ATTR_NO_INLINE void WriteGenericMixed(const ObjectPtr obj, void* fieldPtr, const ObjectPtr src, size_t size)
{
    if (LIKELY(g_cjHeapRangeCount == 1)) {
        const uintptr_t base = g_cjHeapRangeStart[0];
        const uintptr_t span = g_cjHeapRangeEnd[0] - base;
        const uintptr_t dstObjAddr = reinterpret_cast<uintptr_t>(obj);
        const uintptr_t srcObjAddr = reinterpret_cast<uintptr_t>(src);
        const uintptr_t fpAddr = reinterpret_cast<uintptr_t>(fieldPtr);
        const uintptr_t srcPayloadAddr = srcObjAddr + kObjHeaderSize;
        const bool dstInHeap = (dstObjAddr - base) < span;
        const bool srcInHeap = (srcObjAddr - base) < span;
        if (dstInHeap) {
            TypeInfo* dstTi = ReadTypeInfoFast(obj);
            if (!dstTi->HasRefField()) {
                if (LIKELY(srcInHeap || !IsLocalAddress(src))) {
                    ZValueCopy::copy_primitive_fast(static_cast<std::byte*>(fieldPtr),
                                                    reinterpret_cast<const std::byte*>(srcPayloadAddr), size);
                    return;
                }
            } else if (LIKELY((fpAddr - base) < span)) {
                uint64_t mask = 0;
                size_t leadBytes = 0;
                if (LIKELY(TryExtractObjectInlineMask(obj, dstTi, fpAddr, size, mask, leadBytes))) {
                    if (srcInHeap) {
                        if (LIKELY((srcPayloadAddr - base) < span)) {
                            ZValueCopy::copy_inline_bitmap<ValuePayload::Kind::Heap, ValuePayload::Kind::Heap>(
                                static_cast<std::byte*>(fieldPtr), reinterpret_cast<std::byte*>(srcPayloadAddr),
                                size, mask, leadBytes);
                            return;
                        }
                    } else if (LIKELY(!IsLocalAddress(src) && !((srcPayloadAddr - base) < span))) {
                        ZValueCopy::copy_inline_bitmap<ValuePayload::Kind::Uncolored, ValuePayload::Kind::Heap>(
                            static_cast<std::byte*>(fieldPtr), reinterpret_cast<std::byte*>(srcPayloadAddr),
                            size, mask, leadBytes);
                        return;
                    }
                }
            }
        } else if (srcInHeap && !IsLocalAddress(obj)) {
            if (obj != nullptr && !ReadTypeInfoFast(obj)->HasRefField()) {
                ZValueCopy::copy_primitive_fast(static_cast<std::byte*>(fieldPtr),
                                                reinterpret_cast<const std::byte*>(srcPayloadAddr), size);
                return;
            }
            if (LIKELY(!((fpAddr - base) < span) && ((srcPayloadAddr - base) < span))) {
                uint64_t mask = 0;
                size_t leadBytes = 0;
                TypeInfo* srcTi = ReadTypeInfoFast(src);
                if (LIKELY(TryExtractObjectInlineMask(src, srcTi, srcPayloadAddr, size, mask, leadBytes))) {
                    ZValueCopy::copy_inline_bitmap<ValuePayload::Kind::Heap, ValuePayload::Kind::Uncolored>(
                        static_cast<std::byte*>(fieldPtr), reinterpret_cast<std::byte*>(srcPayloadAddr),
                        size, mask, leadBytes);
                    return;
                }
            }
        } else if (!srcInHeap && !IsLocalAddress(obj) && !IsLocalAddress(src)) {
            ZValueCopy::copy_primitive_fast(static_cast<std::byte*>(fieldPtr),
                                            reinterpret_cast<const std::byte*>(srcPayloadAddr), size);
            return;
        }
    }
    WriteGenericSlow(obj, fieldPtr, src, size);
}

extern "C" void CJ_MCC_WriteGeneric(const ObjectPtr obj, void* fieldPtr, const ObjectPtr src, size_t size)
{
    if (UNLIKELY(src == nullptr || size == 0)) {
        return;
    }
    if (LIKELY(g_cjHeapRangeCount == 1)) {
        const uintptr_t base = g_cjHeapRangeStart[0];
        const uintptr_t span = g_cjHeapRangeEnd[0] - base;
        const uintptr_t dstObjAddr = reinterpret_cast<uintptr_t>(obj);
        const uintptr_t srcObjAddr = reinterpret_cast<uintptr_t>(src);
        const uintptr_t fpAddr = reinterpret_cast<uintptr_t>(fieldPtr);
        const uintptr_t srcPayloadAddr = srcObjAddr + kObjHeaderSize;
        if (LIKELY((dstObjAddr - base) < span && (srcObjAddr - base) < span &&
                   (fpAddr - base) < span && (srcPayloadAddr - base) < span)) {
            TypeInfo* dstTi = ReadTypeInfoFast(obj);
            if (!dstTi->HasRefField()) {
                ZValueCopy::copy_primitive_fast(static_cast<std::byte*>(fieldPtr),
                                                reinterpret_cast<const std::byte*>(srcPayloadAddr), size);
                return;
            }
            if (LIKELY(!dstTi->IsRawArray())) {
                const GCTib tib = dstTi->GetGCTib();
                if (LIKELY(tib.IsGCTibWord())) {
                    size_t leadBytes = 0;
                    const uint64_t mask = ZValueCopy::ExtractInlineTibMask(
                        tib, dstObjAddr + kObjHeaderSize, fpAddr, size, leadBytes);
                    ZValueCopy::copy_inline_bitmap<ValuePayload::Kind::Heap, ValuePayload::Kind::Heap>(
                        static_cast<std::byte*>(fieldPtr), reinterpret_cast<std::byte*>(srcPayloadAddr),
                        size, mask, leadBytes);
                    return;
                }
            }
        }
    }
    WriteGenericMixed(obj, fieldPtr, src, size);
}

extern "C" void CJ_MCC_AssignGeneric(ObjectPtr dst, ObjectPtr src, TypeInfo* typeInfo)
{
    if (UNLIKELY(typeInfo == nullptr || src == nullptr)) {
        return;
    }
    const size_t instanceSize = typeInfo->GetInstanceSize();
    if (UNLIKELY(instanceSize == 0 || dst == src)) {
        return;
    }
    std::byte* const dstPayload = reinterpret_cast<std::byte*>(dst) + kObjHeaderSize;
    std::byte* const srcPayload = reinterpret_cast<std::byte*>(src) + kObjHeaderSize;
    if (!typeInfo->HasRefField()) {
        ZValueCopy::copy_primitive_fast(dstPayload, srcPayload, instanceSize);
        return;
    }
    if (LIKELY(g_cjHeapRangeCount == 1)) {
        const uintptr_t base = g_cjHeapRangeStart[0];
        const uintptr_t span = g_cjHeapRangeEnd[0] - base;
        const uintptr_t dstAddr = reinterpret_cast<uintptr_t>(dst);
        const uintptr_t srcAddr = reinterpret_cast<uintptr_t>(src);
        if (LIKELY((dstAddr - base) < span && (srcAddr - base) < span &&
                   (((dstAddr | srcAddr) & 7u) == 0))) {
            TypeInfo* dstTi = ReadTypeInfoFast(dst);
            if (LIKELY(!dstTi->IsRawArray())) {
                const GCTib tib = dstTi->GetGCTib();
                if (LIKELY(tib.IsGCTibWord())) {
                    uint64_t mask = static_cast<uint64_t>(tib.tag & ~SIGN_BIT);
                    const size_t endWords = (instanceSize + sizeof(RefField<>) - 1) / sizeof(RefField<>);
                    if (LIKELY(endWords < 64)) {
                        mask &= (uint64_t{1} << endWords) - 1;
                    }
                    ZValueCopy::copy_inline_bitmap<ValuePayload::Kind::Heap, ValuePayload::Kind::Heap>(
                        dstPayload, srcPayload, instanceSize, mask, 0);
                    return;
                }
            }
        }
    }
    WriteGenericMixed(dst, dstPayload, src, instanceSize);
}

static ALWAYS_INLINE size_t GenericPayloadLimit(ObjectPtr obj, TypeInfo* typeInfo)
{
    if (UNLIKELY(typeInfo->IsArrayType())) {
        const MArray* array = reinterpret_cast<const MArray*>(obj);
        return array->GetMArraySize() - TYPEINFO_PTR_SIZE;
    }
    return typeInfo->GetInstanceSize();
}

static ATTR_NO_INLINE void WriteGenericPayloadSlow(ObjectPtr dst, TypeInfo* typeInfo, MAddress dstAddr,
                                                   size_t limit, MAddress srcField, size_t srcSize)
{
    if (IsLocalAddress(dst)) {
        CopyMaybeLocalStruct(dst, dstAddr, limit, nullptr, srcField, srcSize, typeInfo->GetGCTib());
        return;
    }
    HeapAccess<>::value_copy(
        ValuePayload(reinterpret_cast<std::byte*>(srcField), srcSize),
        ValuePayload(reinterpret_cast<std::byte*>(dstAddr), srcSize, dst, reinterpret_cast<std::byte*>(dstAddr)));
}

extern "C" void CJ_MCC_WriteGenericPayload(ObjectPtr dst, MAddress srcField, size_t srcSize)
{
    TypeInfo* typeInfo = ReadTypeInfoFast(dst);
    if (UNLIKELY(srcSize == 0)) {
        return;
    }
    const size_t limit = GenericPayloadLimit(dst, typeInfo);
    if (UNLIKELY(srcSize > limit)) {
        const char* typeName = typeInfo->GetName();
        CHECK_DETAIL(false,
                     "generic payload size %zu exceeds object payload %zu type=%s",
                     srcSize, limit, typeName != nullptr ? typeName : "(null)");
    }

    const MAddress dstAddr = reinterpret_cast<MAddress>(dst) + kObjHeaderSize;
    if (!typeInfo->HasRefField()) {
        ZValueCopy::copy_primitive_fast(reinterpret_cast<std::byte*>(dstAddr),
                                        reinterpret_cast<const std::byte*>(srcField), srcSize);
        return;
    }
    if (LIKELY(g_cjHeapRangeCount == 1)) {
        const uintptr_t base = g_cjHeapRangeStart[0];
        const uintptr_t span = g_cjHeapRangeEnd[0] - base;
        if (LIKELY((reinterpret_cast<uintptr_t>(dst) - base) < span && (dstAddr - base) < span &&
                   !typeInfo->IsRawArray())) {
            const GCTib tib = typeInfo->GetGCTib();
            if (LIKELY(tib.IsGCTibWord())) {
                size_t leadBytes = 0;
                const uint64_t mask = ZValueCopy::ExtractInlineTibMask(tib, dstAddr, dstAddr, srcSize, leadBytes);
                if (LIKELY(!((srcField - base) < span))) {
                    ZValueCopy::copy_inline_bitmap<ValuePayload::Kind::Uncolored, ValuePayload::Kind::Heap>(
                        reinterpret_cast<std::byte*>(dstAddr), reinterpret_cast<std::byte*>(srcField),
                        srcSize, mask, leadBytes);
                } else {
                    ZValueCopy::copy_inline_bitmap<ValuePayload::Kind::Heap, ValuePayload::Kind::Heap>(
                        reinterpret_cast<std::byte*>(dstAddr), reinterpret_cast<std::byte*>(srcField),
                        srcSize, mask, leadBytes);
                }
                return;
            }
        }
    }
    WriteGenericPayloadSlow(dst, typeInfo, dstAddr, limit, srcField, srcSize);
}

static ATTR_NO_INLINE void ReadGenericPayloadSlow(void* dstNative, ObjectPtr obj, MAddress srcPayload, size_t size)
{
    HeapAccess<>::value_copy(
        ValuePayload(reinterpret_cast<std::byte*>(srcPayload), size, obj, reinterpret_cast<std::byte*>(srcPayload)),
        ValuePayload(reinterpret_cast<std::byte*>(dstNative), size));
}

extern "C" void CJ_MCC_ReadGenericPayload(void* dstNative, ObjectPtr obj, size_t size)
{
#if defined(MRT_DEBUG) && (MRT_DEBUG == 1)
    if (Heap::IsHeapAddress(dstNative)) {
        LOG(RTLOG_FATAL, "dstNative is in heap");
    }
#endif
    if (UNLIKELY(obj == nullptr || size == 0)) {
        return;
    }
    TypeInfo* typeInfo = ReadTypeInfoFast(obj);
    const size_t limit = GenericPayloadLimit(obj, typeInfo);
    if (UNLIKELY(size > limit)) {
        const char* typeName = typeInfo->GetName();
        CHECK_DETAIL(false,
                     "generic payload size %zu exceeds object payload %zu type=%s",
                     size, limit, typeName != nullptr ? typeName : "(null)");
    }
    const MAddress srcPayload = reinterpret_cast<MAddress>(obj) + kObjHeaderSize;
    if (!typeInfo->HasRefField()) {
        ZValueCopy::copy_primitive_fast(static_cast<std::byte*>(dstNative),
                                        reinterpret_cast<const std::byte*>(srcPayload), size);
        return;
    }
    if (LIKELY(g_cjHeapRangeCount == 1)) {
        const uintptr_t base = g_cjHeapRangeStart[0];
        const uintptr_t span = g_cjHeapRangeEnd[0] - base;
        if (LIKELY((srcPayload - base) < span && !((reinterpret_cast<uintptr_t>(dstNative) - base) < span) &&
                   !typeInfo->IsRawArray())) {
            const GCTib tib = typeInfo->GetGCTib();
            if (LIKELY(tib.IsGCTibWord())) {
                size_t leadBytes = 0;
                const uint64_t mask = ZValueCopy::ExtractInlineTibMask(tib, srcPayload, srcPayload, size, leadBytes);
                ZValueCopy::copy_inline_bitmap<ValuePayload::Kind::Heap, ValuePayload::Kind::Uncolored>(
                    static_cast<std::byte*>(dstNative), reinterpret_cast<std::byte*>(srcPayload),
                    size, mask, leadBytes);
                return;
            }
        }
    }
    ReadGenericPayloadSlow(dstNative, obj, srcPayload, size);
}

static void StoreMaybeLocalRef(ObjectPtr value, ObjectPtr owner, RefField<false>* field)
{
    const bool heapField = Heap::IsHeapAddress(field);
    const bool globalField = IsGlobalStruct(owner, reinterpret_cast<MAddress>(field));
    if (heapField || globalField) {
        CHECK_DETAIL(!IsLocalAddress(value), "local reference escapes to a heap or global field");
        WriteRefField<false>(value, owner, field);
        return;
    }

    RootSlot& slot = RootSlotAt(static_cast<void*>(field));
    if (IsLocalAddress(field)) {
        Mutator& mutator = *Mutator::GetMutator();
        CHECK_DETAIL(mutator.IsLocalRegionAddress(reinterpret_cast<MAddress>(owner)),
                     "local store without an active local owner");
        if (Heap::IsHeapAddress(value)) {
            LocalObjectAllocator::Instance().AddLocalRoot(mutator, owner, &slot);
        } else {
            CHECK_DETAIL(!mutator.IsStackAddr(reinterpret_cast<MAddress>(value)),
                         "stack reference escapes to the local region");
        }
    }
    if (IsLocalAddress(value) || IsManagedStackAddress(value)) {
        StoreNonHeapAlias(slot, value);
    } else {
        StorePlain(slot, from_object(value));
    }
}

extern "C" void CJ_MCC_MaybeLocalWriteRef(ObjectPtr value, ObjectPtr owner, RefField<false>* field)
{
    StoreMaybeLocalRef(value, owner, field);
}

extern "C" void CJ_MCC_DemodeWriteRef(ObjectPtr value, ObjectPtr owner, RefField<false>* field)
{
    CHECK_DETAIL(!IsLocalAddress(value), "demode store received a local reference");
    StoreMaybeLocalRef(value, owner, field);
}

static void CopyMaybeLocalStruct(ObjectPtr owner, MAddress dst, size_t dstLen, ObjectPtr srcOwner,
                                 MAddress src, size_t srcLen, GCTib gctib)
{
    if (srcLen == 0 || dst == src) {
        return;
    }
    CHECK_DETAIL(dst != 0 && src != 0 && srcLen <= dstLen, "invalid modal struct copy range");

    // Iterate metadata in address order but copy from the end for an overlapping
    // right shift. Each reference must take the source and destination barriers.
    std::vector<MAddress> offsets;
    // A component without reference fields carries a null GCTib (TypeInfo::HasRefField() is false),
    // which ForEachBitmapWordInRange would dereference as a StdGCTib*: such an element is plain bytes
    // and takes no reference barriers, as in TypeArrayKlass::copy_array (hotspot/share/oops/typeArrayKlass.cpp:177).
    if (gctib.tag != 0) {
        gctib.ForEachBitmapWordInRange(dst, [&](RefField<>& field) {
            offsets.push_back(reinterpret_cast<MAddress>(&field) - dst);
        }, dst, dst + srcLen);
    }
    std::sort(offsets.begin(), offsets.end());
    auto copyRange = [&](size_t begin, size_t end) {
        if (begin != end) {
            CHECK_DETAIL(memmove_s(reinterpret_cast<void*>(dst + begin), dstLen - begin,
                                   reinterpret_cast<void*>(src + begin), end - begin) == EOK,
                         "modal struct copy failed");
        }
    };
    auto copyRef = [&](size_t offset) {
        auto* from = reinterpret_cast<RefField<false>*>(src + offset);
        auto* to = reinterpret_cast<RefField<false>*>(dst + offset);
        StoreMaybeLocalRef(CJ_MCC_ReadRefField(srcOwner, from), owner, to);
    };

    if (dst > src && dst - src < srcLen) {
        size_t cursor = srcLen;
        for (auto it = offsets.rbegin(); it != offsets.rend(); ++it) {
            CHECK_DETAIL(*it <= cursor && cursor - *it >= sizeof(RootSlot), "invalid modal oop offset");
            copyRange(*it + sizeof(RootSlot), cursor);
            copyRef(*it);
            cursor = *it;
        }
        copyRange(0, cursor);
    } else {
        size_t cursor = 0;
        for (size_t offset : offsets) {
            CHECK_DETAIL(offset >= cursor && offset <= srcLen && srcLen - offset >= sizeof(RootSlot),
                         "invalid modal oop offset");
            copyRange(cursor, offset);
            copyRef(offset);
            cursor = offset + sizeof(RootSlot);
        }
        copyRange(cursor, srcLen);
    }
}

extern "C" void CJ_MCC_MaybeLocalWriteStruct(ObjectPtr owner, MAddress dst, size_t dstLen, MAddress src,
                                              size_t srcLen, GCTib gctib)
{
    CopyMaybeLocalStruct(owner, dst, dstLen, nullptr, src, srcLen, gctib);
}

static void CopyMaybeLocalGeneric(ObjectPtr owner, void* field, ObjectPtr src, size_t size)
{
    if (src != nullptr && size != 0) {
        CopyMaybeLocalStruct(owner, reinterpret_cast<MAddress>(field), size, src,
                             reinterpret_cast<MAddress>(src) + TYPEINFO_PTR_SIZE, size, src->GetGCTib());
    }
}

// The compiler intrinsic and its LLVM lowering pass an i32 byte count.
extern "C" void CJ_MCC_MaybeLocalWriteGeneric(ObjectPtr owner, void* field, ObjectPtr src, uint32_t size)
{
    CopyMaybeLocalGeneric(owner, field, src, size);
}

extern "C" void CJ_MCC_AssignLocalGeneric(ObjectPtr dst, ObjectPtr src, TypeInfo* typeInfo)
{
    if (typeInfo != nullptr) {
        CopyMaybeLocalGeneric(dst, reinterpret_cast<void*>(reinterpret_cast<MAddress>(dst) + TYPEINFO_PTR_SIZE),
                              src, typeInfo->GetInstanceSize());
    }
}

static ATTR_NO_INLINE void ReadGenericSlow(const ObjectPtr dstPtr, ObjectPtr obj, void* fieldPtr, size_t size)
{
    if (IsLocalAddress(dstPtr) || IsLocalAddress(fieldPtr)) {
        CopyMaybeLocalStruct(dstPtr, reinterpret_cast<MAddress>(dstPtr) + TYPEINFO_PTR_SIZE, size, obj,
                             reinterpret_cast<MAddress>(fieldPtr), size, dstPtr->GetGCTib());
        return;
    }
    if (IsGlobalStruct(obj, reinterpret_cast<MAddress>(fieldPtr))) {
        TypeInfo* dstTi = ReadTypeInfoFast(dstPtr);
        std::byte* const dstPayload = reinterpret_cast<std::byte*>(dstPtr) + TYPEINFO_PTR_SIZE;
        if (!dstTi->HasRefField()) {
            ZValueCopy::copy_primitive_fast(dstPayload, static_cast<const std::byte*>(fieldPtr), size);
            return;
        }
        const GCTib tib = dstTi->GetGCTib();
        if (LIKELY(tib.IsGCTibWord())) {
            size_t leadBytes = 0;
            const uint64_t mask = ZValueCopy::ExtractInlineTibMask(
                tib, reinterpret_cast<uintptr_t>(fieldPtr), reinterpret_cast<uintptr_t>(fieldPtr), size, leadBytes);
            if (Heap::IsHeapAddress(dstPayload)) {
                ZValueCopy::copy_inline_bitmap<ValuePayload::Kind::Native, ValuePayload::Kind::Heap>(
                    dstPayload, static_cast<std::byte*>(fieldPtr), size, mask, leadBytes);
            } else {
                ZValueCopy::copy_inline_bitmap<ValuePayload::Kind::Native, ValuePayload::Kind::Uncolored>(
                    dstPayload, static_cast<std::byte*>(fieldPtr), size, mask, leadBytes);
            }
            return;
        }
        const auto dstKind = Heap::IsHeapAddress(dstPayload) ? ValuePayload::Kind::Heap : ValuePayload::Kind::Uncolored;
        NativeAccess<>::value_copy(
            ValuePayload(reinterpret_cast<std::byte*>(fieldPtr), size, tib, ValuePayload::Kind::Native),
            ValuePayload(dstPayload, size, dstKind));
        return;
    }
    if (!Heap::IsHeapAddress(dstPtr) && !Heap::IsHeapAddress(obj)) {
        ZValueCopy::copy_primitive_fast(reinterpret_cast<std::byte*>(dstPtr) + TYPEINFO_PTR_SIZE,
                                        static_cast<const std::byte*>(fieldPtr), size);
        return;
    }
    if (!dstPtr->HasRefField()) {
        AccessInternal::value_copy_internal(static_cast<std::byte*>(fieldPtr),
            reinterpret_cast<std::byte*>(dstPtr) + TYPEINFO_PTR_SIZE, size);
        return;
    }
    if (!Heap::IsHeapAddress(dstPtr) && Heap::IsHeapAddress(obj)) {
        HeapAccess<>::value_copy(ValuePayload(reinterpret_cast<std::byte*>(fieldPtr), size, obj, reinterpret_cast<std::byte*>(fieldPtr)),
        ValuePayload(reinterpret_cast<std::byte*>(dstPtr) + TYPEINFO_PTR_SIZE, size));
        return;
    }
    HeapAccess<>::value_copy(ValuePayload(reinterpret_cast<std::byte*>(fieldPtr), size),
        ValuePayload(reinterpret_cast<std::byte*>(dstPtr) + TYPEINFO_PTR_SIZE, size, dstPtr, reinterpret_cast<std::byte*>(dstPtr) + TYPEINFO_PTR_SIZE));
}

static ATTR_NO_INLINE void ReadGenericMixed(const ObjectPtr dstPtr, ObjectPtr obj, void* fieldPtr, size_t size)
{
    if (LIKELY(g_cjHeapRangeCount == 1 && !IsGlobalStruct(obj, reinterpret_cast<MAddress>(fieldPtr)))) {
        const uintptr_t base = g_cjHeapRangeStart[0];
        const uintptr_t span = g_cjHeapRangeEnd[0] - base;
        const uintptr_t dstAddr = reinterpret_cast<uintptr_t>(dstPtr);
        const uintptr_t objAddr = reinterpret_cast<uintptr_t>(obj);
        const uintptr_t fieldAddr = reinterpret_cast<uintptr_t>(fieldPtr);
        std::byte* const dstPayload = reinterpret_cast<std::byte*>(dstPtr) + kObjHeaderSize;
        const uintptr_t dstPayloadAddr = reinterpret_cast<uintptr_t>(dstPayload);
        const bool dstInHeap = (dstAddr - base) < span;
        const bool objInHeap = (objAddr - base) < span;
        const bool fieldInHeap = (fieldAddr - base) < span;
        if (dstInHeap) {
            TypeInfo* dstTi = ReadTypeInfoFast(dstPtr);
            if (!dstTi->HasRefField()) {
                if (LIKELY(fieldInHeap || !IsLocalAddress(fieldPtr))) {
                    ZValueCopy::copy_primitive_fast(dstPayload, static_cast<const std::byte*>(fieldPtr), size);
                    return;
                }
            } else if (LIKELY((dstPayloadAddr - base) < span)) {
                uint64_t mask = 0;
                size_t leadBytes = 0;
                if (LIKELY(TryExtractObjectInlineMask(dstPtr, dstTi, dstPayloadAddr, size, mask, leadBytes))) {
                    if (fieldInHeap) {
                        ZValueCopy::copy_inline_bitmap<ValuePayload::Kind::Heap, ValuePayload::Kind::Heap>(
                            dstPayload, static_cast<std::byte*>(fieldPtr), size, mask, leadBytes);
                        return;
                    } else if (LIKELY(!IsLocalAddress(fieldPtr))) {
                        ZValueCopy::copy_inline_bitmap<ValuePayload::Kind::Uncolored, ValuePayload::Kind::Heap>(
                            dstPayload, static_cast<std::byte*>(fieldPtr), size, mask, leadBytes);
                        return;
                    }
                }
            }
        } else if (objInHeap && fieldInHeap && !IsLocalAddress(dstPtr)) {
            TypeInfo* dstTi = ReadTypeInfoFast(dstPtr);
            if (!dstTi->HasRefField()) {
                ZValueCopy::copy_primitive_fast(dstPayload, static_cast<const std::byte*>(fieldPtr), size);
                return;
            }
            if (LIKELY(!((dstPayloadAddr - base) < span))) {
                uint64_t mask = 0;
                size_t leadBytes = 0;
                TypeInfo* objTi = ReadTypeInfoFast(obj);
                if (LIKELY(TryExtractObjectInlineMask(obj, objTi, fieldAddr, size, mask, leadBytes))) {
                    ZValueCopy::copy_inline_bitmap<ValuePayload::Kind::Heap, ValuePayload::Kind::Uncolored>(
                        dstPayload, static_cast<std::byte*>(fieldPtr), size, mask, leadBytes);
                    return;
                }
            }
        } else if (!objInHeap && !IsLocalAddress(dstPtr) && !IsLocalAddress(fieldPtr)) {
            ZValueCopy::copy_primitive_fast(dstPayload, static_cast<const std::byte*>(fieldPtr), size);
            return;
        }
    }
    ReadGenericSlow(dstPtr, obj, fieldPtr, size);
}

extern "C" void CJ_MCC_ReadGeneric(const ObjectPtr dstPtr, ObjectPtr obj, void* fieldPtr, size_t size)
{
    if (UNLIKELY(size == 0)) {
        return;
    }
    if (LIKELY(g_cjHeapRangeCount == 1 && !IsGlobalStruct(obj, reinterpret_cast<MAddress>(fieldPtr)))) {
        const uintptr_t base = g_cjHeapRangeStart[0];
        const uintptr_t span = g_cjHeapRangeEnd[0] - base;
        const uintptr_t dstAddr = reinterpret_cast<uintptr_t>(dstPtr);
        const uintptr_t fieldAddr = reinterpret_cast<uintptr_t>(fieldPtr);
        std::byte* const dstPayload = reinterpret_cast<std::byte*>(dstPtr) + kObjHeaderSize;
        if (LIKELY((dstAddr - base) < span && (fieldAddr - base) < span && ((dstAddr & 7u) == 0))) {
            TypeInfo* dstTi = ReadTypeInfoFast(dstPtr);
            if (!dstTi->HasRefField()) {
                ZValueCopy::copy_primitive_fast(dstPayload, static_cast<const std::byte*>(fieldPtr), size);
                return;
            }
            if (LIKELY(!dstTi->IsRawArray())) {
                const GCTib tib = dstTi->GetGCTib();
                if (LIKELY(tib.IsGCTibWord())) {
                    uint64_t mask = static_cast<uint64_t>(tib.tag & ~SIGN_BIT);
                    const size_t endWords = (size + sizeof(RefField<>) - 1) / sizeof(RefField<>);
                    if (LIKELY(endWords < 64)) {
                        mask &= (uint64_t{1} << endWords) - 1;
                    }
                    ZValueCopy::copy_inline_bitmap<ValuePayload::Kind::Heap, ValuePayload::Kind::Heap>(
                        dstPayload, static_cast<std::byte*>(fieldPtr), size, mask, 0);
                    return;
                }
            }
        }
    }
    ReadGenericMixed(dstPtr, obj, fieldPtr, size);
}

extern "C" FuncPtr* CJ_MCC_GetMTable(TypeInfo* ti, TypeInfo* itf)
{
    FuncPtr* cached = TypeInfoLookupCache::LookupMTable(ti, itf);
    if (LIKELY(cached != nullptr)) {
        return cached;
    }
    auto* table = ti->GetMTable(itf);
    if (table == nullptr && (ti->IsGenericTypeInfo() || itf->IsGenericTypeInfo())) {
        return ti->GetMTableSlowForLoader(itf);
    }
    return table;
}

extern "C" TypeInfo* CJ_MCC_GetMethodOuterTI(TypeInfo* ti, TypeInfo* itf, U64 index)
{
    TypeInfo* cached = TypeInfoLookupCache::LookupOuter(ti, itf, index);
    if (LIKELY(cached != nullptr)) {
        return cached;
    }
    auto* outer = ti->GetMethodOuterTI(itf, index);
    if (outer == nullptr && (ti->IsGenericTypeInfo() || itf->IsGenericTypeInfo())) {
        return ti->GetMethodOuterTISlowForLoader(itf, index);
    }
    return outer;
}

extern "C" FuncPtr* CJ_MCC_GetMTableAndOuterTI(TypeInfo* ti, TypeInfo* itf, U64 index, TypeInfo** outerTI)
{
    FuncPtr* cachedTable = TypeInfoLookupCache::LookupMTable(ti, itf);
    if (LIKELY(cachedTable != nullptr)) {
        TypeInfo* cachedOuter = TypeInfoLookupCache::LookupOuter(ti, itf, index);
        if (LIKELY(cachedOuter != nullptr)) {
            *outerTI = cachedOuter;
            return cachedTable;
        }
    }
    auto* table = ti->GetMTableAndOuterTI(itf, index, outerTI);
    if (table == nullptr && (ti->IsGenericTypeInfo() || itf->IsGenericTypeInfo())) {
        return ti->GetMTableAndOuterTISlowForLoader(itf, index, outerTI);
    }
    return table;
}

extern "C" void CJ_MCC_UpdateVMT(TypeInfo* ti, TypeInfo* itf, ExtensionData* extensionData)
{
    if (UNLIKELY(!extensionData->IsFuncTableUpdated())) {
        return ti->TryUpdateExtensionData(itf, extensionData);
    }
}

extern "C" ObjRef MCC_NewGenericObject(const TypeInfo* klass, MSize size)
{
    ObjRef obj = ObjectManager::NewObject(klass, size);
    if (obj == nullptr) {
        VLOG(REPORT, "Allocation generic object %s (%" PRIu32 " B) failed and throw OutOfMemoryError",
             klass->GetName(), size);
        ExceptionManager::CheckAndThrowPendingException("ObjectManager::NewObject return nullptr");
        return {};
    }
    return obj;
}

extern "C" ArrayRef MCC_NewArrayGeneric(const TypeInfo* arrayInfo, MIndex nElems)
{
    ArrayRef array = nullptr;
    if (!arrayInfo->IsArrayType()) {
        return array;
    }
    TypeInfo* componentTypeInfo = arrayInfo->GetComponentTypeInfo();
    I8 type = componentTypeInfo->GetType();
    switch (type) {
        case TypeKind::TYPE_KIND_CLASS:
        case TypeKind::TYPE_KIND_EXPORTED_REF:
        case TypeKind::TYPE_KIND_FOREIGN_PROXY:
        case TypeKind::TYPE_KIND_FINALREF_CLASS:
        case TypeKind::TYPE_KIND_WEAKREF_CLASS:
        case TypeKind::TYPE_KIND_INTERFACE:
        case TypeKind::TYPE_KIND_TEMP_ENUM:
        case TypeKind::TYPE_KIND_RAWARRAY:
        case TypeKind::TYPE_KIND_FUNC: {
            array = ObjectManager::NewObjArray(nElems, arrayInfo);
            break;
        }
        case TypeKind::TYPE_KIND_UNIT:
        case TypeKind::TYPE_KIND_NOTHING:
        case TypeKind::TYPE_KIND_VARRAY:
        case TypeKind::TYPE_KIND_TUPLE:
        case TypeKind::TYPE_KIND_STRUCT:
        case TypeKind::TYPE_KIND_ENUM: {
            array = ObjectManager::NewArray(nElems, arrayInfo);
            break;
        }
        case TypeKind::TYPE_KIND_BOOL:
        case TypeKind::TYPE_KIND_UINT8:
        case TypeKind::TYPE_KIND_INT8: {
            array = ObjectManager::NewKnownWidthArray(nElems, arrayInfo, ObjectManager::ArrayElemBits::ELEM_8B);
            break;
        }
        case TypeKind::TYPE_KIND_UINT16:
        case TypeKind::TYPE_KIND_INT16:
        case TypeKind::TYPE_KIND_FLOAT16: {
            array = ObjectManager::NewKnownWidthArray(nElems, arrayInfo, ObjectManager::ArrayElemBits::ELEM_16B);
            break;
        }
        case TypeKind::TYPE_KIND_UINT32:
        case TypeKind::TYPE_KIND_INT32:
        case TypeKind::TYPE_KIND_RUNE:
        case TypeKind::TYPE_KIND_FLOAT32: {
            array = ObjectManager::NewKnownWidthArray(nElems, arrayInfo, ObjectManager::ArrayElemBits::ELEM_32B);
            break;
        }
        case TypeKind::TYPE_KIND_INT_NATIVE:
        case TypeKind::TYPE_KIND_UINT_NATIVE:
        case TypeKind::TYPE_KIND_UINT64:
        case TypeKind::TYPE_KIND_INT64:
        case TypeKind::TYPE_KIND_FLOAT64:
        case TypeKind::TYPE_KIND_CSTRING:
        case TypeKind::TYPE_KIND_CPOINTER:
        case TypeKind::TYPE_KIND_CFUNC: {
            array = ObjectManager::NewKnownWidthArray(nElems, arrayInfo, ObjectManager::ArrayElemBits::ELEM_64B);
            break;
        }
        default:
            break;
    }
    if (array == nullptr) {
        VLOG(REPORT, "Allocation generic array %s length %zu failed and throw OutOfMemoryError",
             arrayInfo->GetName(), nElems);
        ExceptionManager::CheckAndThrowPendingException("NewArrayGeneric return nullptr");
        return {};
    }
    return array;
}

extern "C" void CJ_MCC_ArrayCopyGeneric(const ObjectPtr dstObj, MAddress dstField, size_t dstSize,
                                        const ObjectPtr srcObj, MAddress srcField, size_t srcSize)
{
    if (dstSize == 0) {
        return;
    }
    MRT_ASSERT(dstSize <= SECUREC_MEM_MAX_LEN, "size too big in MCC_ArrayCopyGeneric");
    TypeInfo* arrayInfo = srcObj->GetTypeInfo();

    TypeInfo* componentTypeInfo = arrayInfo->GetComponentTypeInfo();
    I8 type = componentTypeInfo->GetType();
    if (componentTypeInfo->IsStructType() && !componentTypeInfo->HasRefField()) {
        CHECK_DETAIL(memmove_s(reinterpret_cast<void*>(dstField), dstSize,
                               reinterpret_cast<void*>(srcField), srcSize) == EOK,
                     "MCC_ArrayCopyGeneric memmove_s failed");
        return;
    }
    switch (type) {
        case TypeKind::TYPE_KIND_CLASS:
        case TypeKind::TYPE_KIND_EXPORTED_REF:
        case TypeKind::TYPE_KIND_FOREIGN_PROXY:
        case TypeKind::TYPE_KIND_FINALREF_CLASS:
        case TypeKind::TYPE_KIND_WEAKREF_CLASS:
        case TypeKind::TYPE_KIND_INTERFACE:
        case TypeKind::TYPE_KIND_TEMP_ENUM:
        case TypeKind::TYPE_KIND_RAWARRAY:
        case TypeKind::TYPE_KIND_FUNC: {
            CJ_MCC_ArrayCopyRef(dstObj, dstField, dstSize, srcObj, srcField, srcSize);
            break;
        }
        case TypeKind::TYPE_KIND_UNIT:
        case TypeKind::TYPE_KIND_BOOL:
        case TypeKind::TYPE_KIND_INT8:
        case TypeKind::TYPE_KIND_UINT8:
        case TypeKind::TYPE_KIND_NOTHING:
        case TypeKind::TYPE_KIND_UINT16:
        case TypeKind::TYPE_KIND_INT16:
        case TypeKind::TYPE_KIND_FLOAT16:
        case TypeKind::TYPE_KIND_UINT32:
        case TypeKind::TYPE_KIND_INT32:
        case TypeKind::TYPE_KIND_RUNE:
        case TypeKind::TYPE_KIND_FLOAT32:
        case TypeKind::TYPE_KIND_UINT64:
        case TypeKind::TYPE_KIND_INT64:
        case TypeKind::TYPE_KIND_FLOAT64:
        case TypeKind::TYPE_KIND_INT_NATIVE:
        case TypeKind::TYPE_KIND_UINT_NATIVE:
        case TypeKind::TYPE_KIND_CSTRING:
        case TypeKind::TYPE_KIND_CPOINTER:
        case TypeKind::TYPE_KIND_CFUNC: {
            CHECK_DETAIL(memmove_s(reinterpret_cast<void*>(dstField), dstSize,
                                   reinterpret_cast<void*>(srcField), srcSize) == EOK,
                         "MCC_ArrayCopyGeneric memmove_s failed");
            break;
        }
        case TypeKind::TYPE_KIND_VARRAY: {
            // VArray may embed managed refs (HasRefField recurses via component flag /
            // TypeGCInfo). Unconditional memmove skips remset post-record (G-C1).
            if (componentTypeInfo->HasRefField()) {
                CJ_MCC_ArrayCopyStruct(dstObj, dstField, dstSize, srcObj, srcField, srcSize);
            } else {
                CHECK_DETAIL(memmove_s(reinterpret_cast<void*>(dstField), dstSize,
                                       reinterpret_cast<void*>(srcField), srcSize) == EOK,
                             "MCC_ArrayCopyGeneric memmove_s failed");
            }
            break;
        }
        case TypeKind::TYPE_KIND_TUPLE:
        case TypeKind::TYPE_KIND_STRUCT:
        case TypeKind::TYPE_KIND_ENUM: {
            CJ_MCC_ArrayCopyStruct(dstObj, dstField, dstSize, srcObj, srcField, srcSize);
            break;
        }
        default:
            break;
    }
}

// LLVM lowers cj_copy_struct_field to this symbol (Windows export ordinal 134).
extern "C" void CJ_MCC_CopyStructField(BaseObject*, void*, size_t, BaseObject*, void*, size_t) {}

#ifndef CJCJ_SELFHOST_LOADER_EH_LEAF // cjcj-runtime rt_eh defines ehPersonalityV0 via Pure-Cangjie ABI
extern "C" int32_t __ccc_personality_v0() { return 0; }
#endif // CJCJ_SELFHOST_LOADER_EH_LEAF

void CJ_MCC_CrossAccessBarrier(U64 cjExport)
{
    Heap::GetHeap().cross_vm().CrossAccessBarrier(cjExport);
}

U64 CJ_MCC_CreateExportHandle(BaseObject *obj)
{
    U64 id = Heap::GetHeap().cross_vm().export_roots().RegisterExportRoot(obj);
    return id;
}

BaseObject* CJ_MCC_GetExportedRef(U64 id)
{
    return Heap::GetHeap().cross_vm().export_roots().GetExportRoot(id);
}
void CJ_MCC_RemoveExportedRef(U64 id)
{
    Heap::GetHeap().cross_vm().export_roots().RemoveExportRoot(id);
}

extern "C" uintptr_t CJ_MCC_GetJSLambdaAddr(const ObjectPtr obj)
{
    ObjectPtr currentObj = obj;
    // offset of realAutoEnvObj in instance data (func1: 8 bytes + func2: 8 bytes)
    constexpr size_t realAutoEnvObjOffset = 16;

    // Loop to check if it's a wrapper class, if so, get realAutoEnvObj until finding a non-wrapper class
#ifdef CJCJ_SELFHOST_TYPEINFO_LEAF
    while (_CN6rt_obj29rtObjIsWrapperClassForAutoEnvHPu(currentObj->GetTypeInfo())) {
#else
    while (MCC_IsWrapperClassForAutoEnv(currentObj->GetTypeInfo())) {
#endif
        currentObj = HeapAccess<>::oop_load(&(currentObj->GetRefField(TYPEINFO_PTR_SIZE + realAutoEnvObjOffset)));
    }

    // Access func1 directly from currentObj
    uintptr_t func1 = *reinterpret_cast<uintptr_t*>(reinterpret_cast<Uptr>(currentObj) + TYPEINFO_PTR_SIZE);
    return func1;
}

#if defined(__OHOS__)
extern "C" void CJ_MRT_RegisterExceptionCallback(void(*callback)())
{
    ExceptionManager::RegisterExceptionCallback(callback);
}
#endif
extern "C" void MCC_StartLocalRegion(FrameAddress* ownerFA)
{
    CHECK_DETAIL(ownerFA != nullptr, "local region requires a managed caller frame");
    Mutator* mutator = Mutator::GetMutator();
    CHECK_DETAIL(mutator != nullptr, "start local region without mutator");
    LocalObjectAllocator::Instance().StartRegion(*mutator, ownerFA);
}

extern "C" void MCC_EndLocalRegion(FrameAddress* ownerFA)
{
    Mutator* mutator = Mutator::GetMutator();
    CHECK_DETAIL(mutator != nullptr, "end local region without mutator");
    LocalObjectAllocator::Instance().EndRegion(*mutator, ownerFA);
}

extern "C" void MCC_AddLocalFinalizer(ObjectPtr obj)
{
    if (obj == nullptr) {
        return;
    }
    Mutator* mutator = Mutator::GetMutator();
    CHECK_DETAIL(mutator != nullptr, "add local finalizer without mutator");
    LocalObjectAllocator::Instance().AddFinalizer(*mutator, obj);
}

extern "C" void MCC_RemoveLocalFinalizer(ObjectPtr obj)
{
    if (obj == nullptr) {
        return;
    }
    Mutator* mutator = Mutator::GetMutator();
    CHECK_DETAIL(mutator != nullptr, "remove local finalizer without mutator");
    LocalObjectAllocator::Instance().RemoveFinalizer(*mutator, obj);
}

extern "C" size_t CJ_MCC_GetAllocatedLocalObjectSize()
{
    ScopedEnterSaferegion enterSaferegion(false);
    ScopedStopTheWorld stw("get allocated local object size");
    return LocalObjectAllocator::Instance().GetAllocatedObjectBytes();
}

static MAddress AllocateLocal(size_t size)
{
    MAddress address = LocalObjectAllocator::Instance().Allocate(*Mutator::GetMutator(), size);
    if (address == 0) {
        ExceptionManager::LocalRegionOutOfMemory();
        ExceptionManager::CheckAndThrowPendingException("local region allocation");
    }
    return address;
}

extern "C" ObjRef MCC_NewLocalObject(const TypeInfo* klass, MSize size)
{
    CHECK_DETAIL(size >= TYPEINFO_PTR_SIZE, "invalid local object size");
    const MAddress address = AllocateLocal(size);
    return address == 0 ? nullptr : static_cast<MObject*>(LocalObjectAllocator::InitializeObject(address, klass));
}

extern "C" ObjRef MCC_NewLocalFinalizer(const TypeInfo* klass, MSize size)
{
    // The compiler registers a local finalizer separately, after initialization.
    return MCC_NewLocalObject(klass, size);
}

extern "C" ObjRef MCC_NewLocalGenericObject(const TypeInfo* klass, MSize size)
{
    return MCC_NewLocalObject(klass, size);
}

extern "C" ObjRef MCC_NewLocalWeakRefObject(const TypeInfo* klass, MSize size)
{
    // Local weak references are not supported upstream either.
    return MCC_NewWeakRefObject(klass, size);
}

static ArrayRef NewLocalArray(const TypeInfo* klass, MIndex count, U32 width)
{
    const MIndex size = CalculateArraySize(count, width);
    if (size == MAX_ARRAY_SIZE || size > std::numeric_limits<size_t>::max() - (sizeof(uint64_t) - 1)) {
        ExceptionManager::LocalRegionOutOfMemory();
        ExceptionManager::CheckAndThrowPendingException("local array size");
        return nullptr;
    }
    MAddress address = AllocateLocal(static_cast<size_t>(size));
    if (address == 0) {
        return nullptr;
    }
    auto* array = reinterpret_cast<MArray*>(address);
    array->SetLength(count);
    return static_cast<MArray*>(LocalObjectAllocator::InitializeObject(address, klass));
}

extern "C" ArrayRef MCC_NewLocalObjArray(const TypeInfo* klass, MIndex count)
{
    return NewLocalArray(klass, count, sizeof(RootSlot));
}

extern "C" ArrayRef MCC_NewLocalArray(const TypeInfo* klass, MIndex count)
{
    if (klass->GetComponentTypeInfo()->IsObjectType()) {
        return MCC_NewLocalObjArray(klass, count);
    }
    auto* element = klass->GetSuperTypeInfo();
    CHECK_DETAIL(element != nullptr, "local array has no super type");
    if (element->IsRef()) {
        return MCC_NewLocalObjArray(klass, count);
    }
    return NewLocalArray(klass, count, element->GetComponentSize());
}

extern "C" ArrayRef MCC_NewLocalGenericArray(const TypeInfo* klass, MIndex count)
{
    return klass->IsArrayType() ? MCC_NewLocalArray(klass, count) : nullptr;
}

extern "C" ArrayRef MCC_NewLocalArray8(const TypeInfo* klass, MIndex count)
{
    return NewLocalArray(klass, count, 1);
}

extern "C" ArrayRef MCC_NewLocalArray16(const TypeInfo* klass, MIndex count)
{
    return NewLocalArray(klass, count, 2);
}

extern "C" ArrayRef MCC_NewLocalArray32(const TypeInfo* klass, MIndex count)
{
    return NewLocalArray(klass, count, 4);
}

extern "C" ArrayRef MCC_NewLocalArray64(const TypeInfo* klass, MIndex count)
{
    return NewLocalArray(klass, count, 8);
}

} // namespace MapleRuntime
