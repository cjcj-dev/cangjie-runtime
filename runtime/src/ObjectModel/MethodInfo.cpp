// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include "Heap/z/zAccess.hpp"
#include "Heap/z/zRootsIterator.hpp"
#include <cinttypes>
#include <cstddef>

#include "Base/Log.h"
#include "Heap/z/zHeap.hpp"
#include "ObjectManager.inline.h"
#include "ObjectModel/FieldInfo.h"
#include "ExceptionManager.inline.h"
#include "Mutator/Mutator.h"
#include "schedule.h"

#ifdef CJCJ_SELFHOST_LOADER
extern "C" uint32_t _CN9rt_loader19miArrayViewInBoundsHmmm(uint64_t start, uint64_t length, uint64_t arrayLength);
extern "C" uint32_t _CN9rt_loader19miKnownEnumReceiverHmj(uint64_t typeInfo, uint32_t unknownSize);
extern "C" uint32_t _CN9rt_loader21miPassesValueReceiverHmj(uint64_t typeInfo, uint32_t unknownSize);
#endif

namespace MapleRuntime {
CJRawArray* CJArray::GetRawArray()
{
    auto* slot = &rawPtr;
    BaseObject* array = Heap::IsHeapAddress(slot) ?
        HeapAccess<>::oop_load(&(HeapSlotAt<false>(slot))) :
        to_object(safe(RootSlotAt(slot).LoadPlain()));
    return reinterpret_cast<CJRawArray*>(array);
}

static bool IsValidArrayView(const CJArray* view, const CJRawArray* rawArray)
{
    // Subtract after checking start so a forged start + length cannot wrap around.
#ifdef CJCJ_SELFHOST_LOADER
    return rawArray != nullptr && _CN9rt_loader19miArrayViewInBoundsHmmm(view->start, view->length, rawArray->len) != 0;
#else
    return rawArray != nullptr && view->start <= rawArray->len && view->length <= rawArray->len - view->start;
#endif
}

static bool IsKnownLayoutStruct(TypeInfo* type)
{
    // Version 0 does not describe whether a generic struct has a fixed layout.
    return type->IsStruct() && type->GetReflectionVersion() != 0 && !type->IsUnknownSize();
}

ScopedAllocBuffer::~ScopedAllocBuffer()
{
    // Free the malloc'd snapshots created by CopyNativeStruct.
    for (void* buf : argBuffers) {
        if (buf != nullptr) {
            free(buf);
        }
    }
    argBuffers.clear();
}

// Headerless Cangjie values are native records, unlike HotSpot oop values.
// Preserve each reference using the same thread-private Handle storage, then
// refresh the plain record before passing it to managed code or copying it.
void* ScopedAllocBuffer::CopyNativeStruct(TypeInfo* type, MAddress source)
{
    const size_t size = type->GetInstanceSize();
    if (size == 0) { return nullptr; }
    void* copy = malloc(size);
    CHECK_DETAIL(copy != nullptr, "native value snapshot allocation failed");
    argBuffers.push_back(copy);
    CHECK_DETAIL(memcpy_s(copy, size, reinterpret_cast<void*>(source), size) == EOK,
                 "native value snapshot copy failed");
    if (type->HasRefField()) {
        type->GetGCTib().ForEachBitmapWordInRange(source, [&](RefField<>& field) {
            BaseObject* value = Heap::IsHeapAddress(&field) ? HeapAccess<>::oop_load(&(field)) :
                to_object(safe(RootSlotAt(reinterpret_cast<void*>(&field)).LoadPlain()));
            const size_t offset = reinterpret_cast<MAddress>(&field) - source;
            StorePlain(RootSlotAt(reinterpret_cast<MAddress>(copy) + offset), from_object(value));
        }, source, source + size);
    }
    HoldNativeStruct(type, copy);
    return copy;
}

void ScopedAllocBuffer::HoldNativeStruct(TypeInfo* type, void* value)
{
    if (value == nullptr || !type->HasRefField()) { return; }
    type->GetGCTib().ForEachRootSlot(reinterpret_cast<MAddress>(value), [&](RootSlot& field) {
        nativeFields.emplace_back(&field, Handle(Mutator::GetMutator(), to_object(safe(field.LoadPlain()))));
    });
}

void ScopedAllocBuffer::RefreshNativeStructs()
{
    for (const auto& field : nativeFields) {
        StorePlain(*field.first, from_object(field.second()));
    }
}

// A by-value parameter is a pointer to a plain record that the caller owns:
// cjc passes its own alloca, and the callee loads the references without a
// barrier (CJBarrierLowering.cpp hasProvenNonHeapDestination, address space 0).
// The GC expands a root that names such a record only on the CJThread stack
// (Mutator::VisitHeapRootSlots, IsStackAddr), and ZStackWatermark heals the
// native-held fields that head roots reach. A reflective call is the caller,
// so the record lives in its native frame and HoldValueRecord names each of
// its references with a native frame root; a heap box payload (coloured
// words) or malloc'd memory (never expanded) is not such a record.
#ifndef CJCJ_SELFHOST_LOADER
size_t ScopedAllocBuffer::ValueRecordFootprint(size_t size)
{
    constexpr size_t alignment = alignof(std::max_align_t);
    if (size > SIZE_MAX - (alignment - 1)) { return SIZE_MAX; }
    return MRT_ALIGN(size, alignment);
}
#endif

void ScopedAllocBuffer::AttachValueRecords(void* storage, size_t size)
{
    CHECK_DETAIL(valueRecordsLeft == 0 && (size == 0 || storage != nullptr), "value records attached twice");
    valueRecords = reinterpret_cast<uintptr_t>(storage);
    valueRecordsLeft = size;
}

void* ScopedAllocBuffer::TakeValueRecord(size_t size)
{
    const size_t footprint = ValueRecordFootprint(size);
    CHECK_DETAIL(footprint <= valueRecordsLeft, "value record %zu exceeds the reserved %zu bytes", footprint,
                 valueRecordsLeft);
    void* record = reinterpret_cast<void*>(valueRecords);
    CHECK_DETAIL(memset_s(record, footprint, 0, footprint) == EOK, "value record clear failed");
    valueRecords += footprint;
    valueRecordsLeft -= footprint;
    return record;
}

// Head processing heals each named field in place, before the call and while
// the callee runs (zStackWatermark.cpp process_head, 8bf7d1a6ee), as it does
// for any native-held stack field; a Handle to the referent would leave the
// record itself stale after a relocation inside the callee.
void ScopedAllocBuffer::HoldValueRecord(TypeInfo* type, void* record)
{
    if (record == nullptr || !type->HasRefField()) { return; }
    type->GetGCTib().ForEachRootSlot(reinterpret_cast<MAddress>(record), [&](RootSlot& field) {
        (void)Handle(Mutator::GetMutator(), reinterpret_cast<BaseObject*>(&field));
    });
}

// CJ_MCC_C2NStub checks that the stack arguments it copies end above
// CJThreadStackGuardGet() before it enters native code, and raises the ordinary
// StackOverflowError otherwise (MCC_ThrowStackOverflowError). The value records
// are the same kind of caller-owned stack area and get the same check before
// any of them is touched. This frame starts just below the caller's stack pointer.
__attribute__((noinline)) bool ScopedAllocBuffer::ValueRecordsFitStack(size_t bytes)
{
    const uintptr_t guard = reinterpret_cast<uintptr_t>(CJThreadStackGuardGet());
    if (guard == 0) { return true; } // the OS thread stack of an exclusive schedule is not checked
    const uintptr_t sp = reinterpret_cast<uintptr_t>(__builtin_frame_address(0));
    return sp > guard && sp - guard > bytes;
}

// The highest guard ValueRecordsFitStack(bytes) accepts at the same call depth
// (guard < sp - bytes), or zero when no stack can hold the records.
__attribute__((noinline)) uintptr_t ScopedAllocBuffer::ValueRecordsLowestAddress(size_t bytes)
{
    const uintptr_t sp = reinterpret_cast<uintptr_t>(__builtin_frame_address(0));
    return sp > bytes ? sp - bytes - 1 : 0;
}

// Copy a boxed value's payload into a value record in its uncolored form
// (ValuePayload::Kind::Uncolored) and root its references in place.
void* ScopedAllocBuffer::StageValueRecord(TypeInfo* type, BaseObject* box)
{
    const MSize capacity = type->GetInstanceSize();
    if (type->IsEnum() || type->IsTempEnum()) {
        // A reflected box can be shorter than its parent enum. Only the
        // selected constructor describes readable bytes and live roots.
        auto* parent = type->IsEnumCtor() ? type->GetSuperTypeInfo() : type;
        auto* info = parent == nullptr ? nullptr : parent->GetEnumInfo();
        CHECK_DETAIL(info != nullptr, "Missing enum receiver metadata");
        const I32 tag = FieldInitializer::GetEnumTag(static_cast<MObject*>(box), type);
        CHECK_DETAIL(tag >= 0 && static_cast<U32>(tag) < info->GetNumOfEnumCtor(), "Invalid enum receiver tag");
        type = info->GetCtorTypeInfo(static_cast<U32>(tag));
        CHECK_DETAIL(type != nullptr && type->GetInstanceSize() <= capacity, "Invalid enum receiver layout");
    }
    const MSize size = type->GetInstanceSize();
    void* record = TakeValueRecord(capacity);
    const MAddress payload = reinterpret_cast<MAddress>(box) + TYPEINFO_PTR_SIZE;
    HeapAccess<>::value_copy(ValuePayload(reinterpret_cast<std::byte*>(payload), size, box, reinterpret_cast<std::byte*>(payload)),
                             ValuePayload(reinterpret_cast<std::byte*>(record), size));
    HoldValueRecord(type, record);
    return record;
}

void* ParameterInfo::GetAnnotations(TypeInfo* arrayTi)
{
    HandleMark handleMark(*Mutator::GetMutator());
    CHECK_DETAIL(arrayTi != nullptr, "arrayTi is nullptr");
    U32 size = arrayTi->GetInstanceSize();
    MSize objSize = MRT_ALIGN(size + TYPEINFO_PTR_SIZE, TYPEINFO_PTR_SIZE);
    MObject* obj = ObjectManager::NewObject(arrayTi, objSize, AllocType::MOVEABLE_OBJECT);
    if (obj == nullptr) {
        ExceptionManager::OutOfMemory();
        return nullptr;
    }
    if (annotationMethod == 0) {
        return obj;
    }
    Handle objectHandle(Mutator::GetMutator(), obj);
    ArgValue values;
    uintptr_t structRet[ARRAY_STRUCT_SIZE];
    values.AddReference(as_abi_ref_slot(structRet));
    uintptr_t threadData = MapleRuntime::MRT_GetThreadLocalData();
#if defined(__aarch64__)
    ApplyCangjieMethodStub(values.GetData(), reinterpret_cast<void*>(values.GetStackSize()),
                           reinterpret_cast<void*>(annotationMethod), reinterpret_cast<void*>(threadData), structRet);
#else
    ApplyCangjieMethodStub(values.GetData(), values.GetStackSize(), annotationMethod, threadData);
#endif

    obj = static_cast<MObject*>(objectHandle());
    HeapAccess<>::value_copy(ValuePayload(reinterpret_cast<std::byte*>(structRet), size),
        ValuePayload(reinterpret_cast<std::byte*>(obj) + TYPEINFO_PTR_SIZE, size, obj, reinterpret_cast<std::byte*>(obj) + TYPEINFO_PTR_SIZE));
    return obj;
}

#ifndef CJCJ_SELFHOST_LOADER
void ParameterInfo::SetName(const char* paraName)
{
    name.refOffset = reinterpret_cast<Uptr>(paraName) - reinterpret_cast<Uptr>(&name);
}
#endif

void* MethodInfo::MemoryAlloc(size_t cnt, size_t size)
{
    if (size == 0) {
        return nullptr;
    }
    void* mem = calloc(cnt, size);
    CHECK_DETAIL(mem != nullptr, "MethodInfo::MemoryAlloc failed");
    return mem;
}

void MethodInfo::MemoryFree(void* ptr)
{
    // `rt_loader/src/type_layout.cj` copies method metadata by offset.
    static_assert(sizeof(MethodInfo) == 64 && offsetof(MethodInfo, name) == 0 &&
        offsetof(MethodInfo, actualParametersCnt) == 12 && offsetof(MethodInfo, declaringTi) == 40 &&
        offsetof(MethodInfo, actualParameterInfos) == 48 && offsetof(MethodInfo, genericParameterInfos) == 56,
        "MethodInfo offsets");
    if (ptr != nullptr) {
        free(ptr);
        ptr = nullptr;
    }
}

#ifndef CJCJ_SELFHOST_LOADER
void* MethodInfo::GetEntryPoint()
{
    void* funcEntryPoint = reinterpret_cast<void*>(entryPoint);
    return funcEntryPoint;
}

void MethodInfo::SetMethodName(const char* methodName)
{
    name.refOffset = reinterpret_cast<Uptr>(methodName) - reinterpret_cast<Uptr>(&name);
}

void MethodInfo::SetActualParameterInfos(Uptr actualParaInfosAddr)
{
    actualParameterInfos.refOffset = actualParaInfosAddr - reinterpret_cast<Uptr>(&actualParameterInfos);
}

void MethodInfo::SetGenericParameterInfos(Uptr genericParamInfosAddr)
{
    genericParameterInfos.refOffset = genericParamInfosAddr - reinterpret_cast<Uptr>(&genericParameterInfos);
}
#endif

void* MethodInfo::GetAnnotations(TypeInfo* arrayTi)
{
    HandleMark handleMark(*Mutator::GetMutator());
    CHECK_DETAIL(arrayTi != nullptr, "arrayTi is nullptr");
    U32 size = arrayTi->GetInstanceSize();
    MSize objSize = MRT_ALIGN(size + TYPEINFO_PTR_SIZE, TYPEINFO_PTR_SIZE);
    MObject* obj = ObjectManager::NewObject(arrayTi, objSize, AllocType::MOVEABLE_OBJECT);
    if (obj == nullptr) {
        ExceptionManager::OutOfMemory();
        return nullptr;
    }
    if (annotationMethod == 0) {
        return obj;
    }
    Handle objectHandle(Mutator::GetMutator(), obj);
    ArgValue values;
    uintptr_t structRet[ARRAY_STRUCT_SIZE];
    values.AddReference(as_abi_ref_slot(structRet));
    uintptr_t threadData = MapleRuntime::MRT_GetThreadLocalData();
#if defined(__aarch64__)
    ApplyCangjieMethodStub(values.GetData(), reinterpret_cast<void*>(values.GetStackSize()),
                           reinterpret_cast<void*>(annotationMethod), reinterpret_cast<void*>(threadData), structRet);
#else
    ApplyCangjieMethodStub(values.GetData(), values.GetStackSize(), annotationMethod, threadData);
#endif

    obj = static_cast<MObject*>(objectHandle());
    HeapAccess<>::value_copy(ValuePayload(reinterpret_cast<std::byte*>(structRet), size),
        ValuePayload(reinterpret_cast<std::byte*>(obj) + TYPEINFO_PTR_SIZE, size, obj, reinterpret_cast<std::byte*>(obj) + TYPEINFO_PTR_SIZE));
    return obj;
}

// class CA<T> {}
// class A<T> {
//     public foo0(x: T) { 1 }
//     public foo0(x: CA<T>) { 1 }
// }
// The type of the generic parameter is determined when the CA instantiates
ParameterInfoRef MethodInfo::GetActualParameterInfo(U32 index, bool isFromTypeTemplate)
{
    if (index >= GetNumOfActualParameterInfos()) {
        return nullptr;
    }
    ParameterInfoRef pi = actualParameterInfos.GetDataRef() + index;
    if (declaringTi == nullptr || isFromTypeTemplate) {
        return pi;
    }
    TypeInfo* actualParameterType = pi->GetType();
    if (!actualParameterType->IsGeneric()) {
        return pi;
    }
    GenericTypeInfo* genericTi = reinterpret_cast<GenericTypeInfo*>(actualParameterType);
    TypeInfo* ti = GetActualTypeFromGenericType(genericTi, nullptr);
    if (ti != nullptr) {
        // A bare type parameter still uses the boxed ABI, even when instantiated
        // with a fixed-layout struct. Composite fixed-layout structs use payloads.
        if (genericTi->IsGeneric() || !IsKnownLayoutStruct(ti)) {
            pi->SetGeneric();
        }
        pi->SetType(ti);
    }
    return pi;
}

#ifndef CJCJ_SELFHOST_LOADER
bool MethodInfo::HasSRet()
{
    return (static_cast<bool>(modifier & MODIFIER_HAS_SRET0) ||
            static_cast<bool>(modifier & MODIFIER_HAS_SRET1) ||
            static_cast<bool>(modifier & MODIFIER_HAS_SRET2) ||
            static_cast<bool>(modifier & MODIFIER_HAS_SRET3));
}

GenericTypeInfo* MethodInfo::GetGenericParameterInfo(U32 index)
{
    if (index >= GetNumOfGenericParameterInfos()) {
        return nullptr;
    }
    GenericParameterInfo* genericParameterInfo = genericParameterInfos.GetDataRef() + index;
    return genericParameterInfo->GetType();
}
#endif

bool MethodInfo::CheckGenericConstraint(GenericTypeInfo* genericTi, TypeInfo* ti, void* genericArgsArray)
{
    if (ti == nullptr) {
        return false;
    }
    U32 genericConstraintCnt = genericTi->GetGenericConstraintNum();
    for (U32 idx = 0; idx < genericConstraintCnt; ++idx) {
        TypeInfo* genericConstraintTi = genericTi->GetGenericConstraint(idx);
        if (genericConstraintTi != nullptr && genericConstraintTi->IsGeneric()) {
            genericConstraintTi =
                GetActualTypeFromGenericType(reinterpret_cast<GenericTypeInfo*>(genericConstraintTi), genericArgsArray);
        }
        if (genericConstraintTi == nullptr || !ti->IsGenericConstraintSatisfied(genericConstraintTi)) {
            return false;
        }
    }
    return true;
}

bool MethodInfo::CheckMethodActualArgs(void* genericArgsArray, void* actualArgsArray)
{
    // check Generic Constrains
    U16 genericArgCnt = GetNumOfGenericParameterInfos();
    if (genericArgCnt > 0) {
        if (genericArgsArray == nullptr) {
            return false;
        }
        CJArray* genericView = static_cast<CJArray*>(genericArgsArray);
        CJRawArray* genericRawArray = genericView->GetRawArray();
        if (!IsValidArrayView(genericView, genericRawArray) || genericView->length < genericArgCnt) {
            return false;
        }
    }
    for (U16 genericIdx = 0; genericIdx < genericArgCnt; ++genericIdx) {
        GenericTypeInfo* genericTi = GetGenericParameterInfo(genericIdx);
        if (genericTi == nullptr) {
            return false;
        }
        TypeInfo* ti = GetActualTypeFromGenericType(genericTi, genericArgsArray);
        // Compiled methods require concrete types, not unbound generic metadata.
        if (ti == nullptr || ti->IsGeneric()) {
            return false;
        }
        if (genericTi->GetGenericConstraintNum() > 0 && !CheckGenericConstraint(genericTi, ti, genericArgsArray)) {
            return false;
        }
    }

    CJArray* actualArgs = static_cast<CJArray*>(actualArgsArray);
    CJRawArray* cjRawArray = actualArgs->GetRawArray();
    if (!IsValidArrayView(actualArgs, cjRawArray)) {
        return false;
    }
    // Array slices share raw storage; only the view's range holds actual arguments.
    U64 actualArgCnt = actualArgs->length;
    if (actualArgCnt != GetNumOfActualParameterInfos()) {
        return false;
    }
    HeapSlot<false>* refField = &HeapSlotAt<false>(&(cjRawArray->data)) + actualArgs->start;
    for (U64 actualArgIdx = 0; actualArgIdx < actualArgCnt; ++actualArgIdx) {
        ObjRef argObj = static_cast<ObjRef>(HeapAccess<>::oop_load(&(*refField)));
        ParameterInfo* actualParameterInfo = GetActualParameterInfo(actualArgIdx);
        TypeInfo* argType = actualParameterInfo->GetType();
        if (argType->IsGeneric()) {
            argType = GetActualTypeFromGenericType(reinterpret_cast<GenericTypeInfo*>(argType), genericArgsArray);
        }
        if (argType == nullptr) {
            return false;
        }
        refField++;
        if (!argObj->GetTypeInfo()->IsSubType(argType)) {
            return false;
        }
    }
    return true;
}

TypeInfo* MethodInfo::GetActualTypeFromGenericTypeImpl(GenericTypeInfo* genericTi, void* genericArgs)
{
    TypeTemplate* tt = genericTi->GetSourceGeneric();
    U8 argsCnt = genericTi->GetGenericArgsNum();
    void* tmp = MemoryAlloc(argsCnt, TYPEINFO_PTR_SIZE);
    TypeInfo** args = static_cast<TypeInfo**>(tmp);

    CHECK_DETAIL(argsCnt <= 0 || args != nullptr,
                 "GetActualTypeFromGenericType: allocate type args failed");

    for (U8 idx = 0; idx < argsCnt; ++idx) {
        TypeInfo* ti = reinterpret_cast<TypeInfo*>(genericTi->GetGenericArg(idx));
        if (ti->IsGeneric()) {
            TypeInfo* argTi = GetActualTypeFromGenericType(reinterpret_cast<GenericTypeInfo*>(ti), genericArgs);
            if (argTi == nullptr) {
                argTi = GetActualTypeFromGenericType(reinterpret_cast<GenericTypeInfo*>(ti), nullptr);
            }
            if (argTi == nullptr || argTi->IsGeneric()) {
                free(tmp);
                return nullptr;
            }
            args[idx] = argTi;
        } else {
            args[idx] = ti;
        }
    }
    TypeInfo* actualTi = TypeInfoManager::GetTypeInfoManager().GetOrCreateTypeInfo(tt, argsCnt, args);
    free(tmp);
    return actualTi;
}

TypeInfo* MethodInfo::GetReturnType()
{
    if (!returnType->IsGeneric()) {
        return returnType;
    }
    GenericTypeInfo* genericTi = reinterpret_cast<GenericTypeInfo*>(returnType);
    TypeInfo* actualTypeInfo = GetActualTypeFromGenericType(genericTi, nullptr);
    if (actualTypeInfo != nullptr) {
        return actualTypeInfo;
    }
    return returnType;
}

TypeInfo* MethodInfo::GetActualTypeFromGenericType(GenericTypeInfo* genericTi, void* genericArgs)
{
    if (genericTi->IsGeneric() && genericArgs != nullptr) {
        CJArray* genericView = static_cast<CJArray*>(genericArgs);
        CJRawArray* genericRawArray = genericView->GetRawArray();
        if (!IsValidArrayView(genericView, genericRawArray)) {
            return nullptr;
        }
        U64 available = genericView->length;
        for (U32 idx = 0; idx < genericParametersCnt; ++idx) {
            GenericTypeInfo* genericParamType = GetGenericParameterInfo(idx);
            if (genericTi == genericParamType) {
                if (idx >= available) {
                    return nullptr;
                }
                Uptr base = reinterpret_cast<Uptr>(&(genericRawArray->data)) + genericView->start * TYPEINFO_PTR_SIZE;
                TypeInfo* ti = *reinterpret_cast<TypeInfo**>(base + idx * TYPEINFO_PTR_SIZE);
                return ti;
            }
        }
    }

    if (genericTi->IsGeneric() && genericArgs == nullptr) {
        if (declaringTi == nullptr) {
            return nullptr;
        }
        // genericTi is not generic parameter
        ReflectInfo* reflectInfo = declaringTi->GetReflectInfo();
        if (!declaringTi->IsGenericTypeInfo()) {
            return nullptr;
        }
        GenericTypeInfo* genericTypeInfo =
            reinterpret_cast<GenericTypeInfo*>(reflectInfo->GetDeclaringGenericTypeInfo());
        for (U8 idx = 0; idx < genericTypeInfo->GetGenericArgsNum(); ++idx) {
            GenericTypeInfo* genericArg = static_cast<GenericTypeInfo*>(genericTypeInfo->GetGenericArg(idx));
            if (genericArg == genericTi) {
                TypeInfo** typeArgs = declaringTi->GetTypeArgs();
                TypeInfo* ti = typeArgs[idx];
                return ti;
            }
        }
    }

    if (genericTi->IsGenericCustom()) {
        TypeInfo* ti = GetActualTypeFromGenericTypeImpl(genericTi, genericArgs);
        return ti;
    }
    return nullptr;
}

#ifndef CJCJ_SELFHOST_LOADER
MSize MethodInfo::ValueRecordSize(TypeInfo* argType)
{
    switch (argType->GetType()) {
        case TypeKind::TYPE_KIND_TUPLE:
        case TypeKind::TYPE_KIND_STRUCT:
        case TypeKind::TYPE_KIND_VARRAY:
            return argType->GetInstanceSize();
        default:
            return 0;
    }
}
#endif

static bool HasUnknownReceiverSize(TypeInfo* type, U8 reflectVersion)
{
    // For backward compatibility, version 0 uses IsGenericTypeInfo() instead of IsUnknownSize().
    return (reflectVersion == 0) ? type->IsGenericTypeInfo() : type->IsUnknownSize();
}

// Generic enum metadata lacks the receiver's unknown-size ABI flag. Except for tag-only enums, its
// methods take the managed object, so their type-dependent layout can be read through the header.
static bool HasKnownEnumReceiverLayout(TypeInfo* type, U8 reflectVersion)
{
#ifdef CJCJ_SELFHOST_LOADER
    return _CN9rt_loader19miKnownEnumReceiverHmj(reinterpret_cast<Uptr>(type), HasUnknownReceiverSize(type, reflectVersion)) != 0;
#else
    return (type->IsEnum() || type->IsTempEnum()) && !HasUnknownReceiverSize(type, reflectVersion) &&
        (!type->IsGenericTypeInfo() || type->IsEnumKind0());
#endif
}

// The receiver branches of ApplyCJMethod.
bool MethodInfo::PassesValueReceiver(U8 reflectVersion)
{
    // When a struct is passed as 'this' parameter and its size is unknown at compile time,
    // passed 'this' is a struct object itself
#ifdef CJCJ_SELFHOST_LOADER
    return _CN9rt_loader21miPassesValueReceiverHmj(reinterpret_cast<Uptr>(declaringTi), HasUnknownReceiverSize(declaringTi, reflectVersion)) != 0;
#else
    if (declaringTi->IsStruct()) {
        return !HasUnknownReceiverSize(declaringTi, reflectVersion);
    }
    return HasKnownEnumReceiverLayout(declaringTi, reflectVersion) && !declaringTi->IsZeroSizedEnum() &&
        !declaringTi->IsEnumKind0() && !declaringTi->IsOptionLikeRefEnum() && !declaringTi->IsEnumKind1();
#endif
}

bool MethodInfo::ConstructsValueReceiver(U8 reflectVersion)
{
    return IsInitializer() && declaringTi != nullptr && declaringTi->IsStruct() &&
        !((reflectVersion == 0) ? declaringTi->IsGenericTypeInfo() : declaringTi->IsUnknownSize());
}

// Bytes of every value record ApplyCJMethod passes: its receiver and each
// non-generic value argument that AddCJArg stages.
size_t MethodInfo::ValueRecordBytes(bool hasReceiver, U8 reflectVersion, const void* actualArgs)
{
    size_t bytes = 0;
    if (hasReceiver ? PassesValueReceiver(reflectVersion) : ConstructsValueReceiver(reflectVersion)) {
        const MSize size = declaringTi->GetInstanceSize();
        if (size != 0) {
            const size_t footprint = ScopedAllocBuffer::ValueRecordFootprint(size);
            if (footprint > SIZE_MAX - bytes) { return SIZE_MAX; }
            bytes += footprint;
        }
    }
    if (actualArgs == nullptr) { return bytes; }
    const U64 actualArgCnt = static_cast<const CJArray*>(actualArgs)->length;
    for (U64 actualArgIdx = 0; actualArgIdx < actualArgCnt; ++actualArgIdx) {
        ParameterInfo* actualParameterInfo = GetActualParameterInfo(actualArgIdx);
        TypeInfo* argType = actualParameterInfo->GetType();
        if (argType->IsGeneric() || actualParameterInfo->IsGeneric()) { continue; }
        const MSize size = ValueRecordSize(argType);
        if (size != 0) {
            const size_t footprint = ScopedAllocBuffer::ValueRecordFootprint(size);
            if (footprint > SIZE_MAX - bytes) { return SIZE_MAX; }
            bytes += footprint;
        }
    }
    return bytes;
}

void MethodInfo::AddCJArg(ArgValue *argValues, TypeInfo *argType, ObjRef argObj,
                          ScopedAllocBuffer& allocBuffer)
{
    Handle argumentHandle(Mutator::GetMutator(), argObj);
    I8 type = argType->GetType();
    size_t offset = 8;
    switch (type) {
        case TypeKind::TYPE_KIND_NOTHING:
        case TypeKind::TYPE_KIND_UNIT: {
            argValues->AddInt64(0);
            break;
        }
        case TypeKind::TYPE_KIND_BOOL:
        case TypeKind::TYPE_KIND_RUNE:
        case TypeKind::TYPE_KIND_UINT8:
        case TypeKind::TYPE_KIND_UINT16:
        case TypeKind::TYPE_KIND_UINT32:
        case TypeKind::TYPE_KIND_UINT64:
        case TypeKind::TYPE_KIND_UINT_NATIVE:
        case TypeKind::TYPE_KIND_INT8:
        case TypeKind::TYPE_KIND_INT16:
        case TypeKind::TYPE_KIND_INT32:
        case TypeKind::TYPE_KIND_INT64:
        case TypeKind::TYPE_KIND_INT_NATIVE:
        case TypeKind::TYPE_KIND_CSTRING:
        case TypeKind::TYPE_KIND_CPOINTER:
        case TypeKind::TYPE_KIND_CFUNC: {
            argValues->AddInt64(argObj->Load<I64>(offset));
            break;
        }
        case TypeKind::TYPE_KIND_FLOAT16:
        case TypeKind::TYPE_KIND_FLOAT32:
        case TypeKind::TYPE_KIND_FLOAT64: {
            argValues->AddFloat64(argObj->Load<F64>(offset));
            break;
        }
        case TypeKind::TYPE_KIND_CLASS:
        case TypeKind::TYPE_KIND_EXPORTED_REF:
        case TypeKind::TYPE_KIND_FOREIGN_PROXY:
        case TypeKind::TYPE_KIND_FINALREF_CLASS:
        case TypeKind::TYPE_KIND_WEAKREF_CLASS:
        case TypeKind::TYPE_KIND_INTERFACE:
        case TypeKind::TYPE_KIND_TEMP_ENUM:
        case TypeKind::TYPE_KIND_RAWARRAY:
        case TypeKind::TYPE_KIND_FUNC: {
            argValues->AddHandle(Handle(Mutator::GetMutator(), argObj));
            break;
        }
        case TypeKind::TYPE_KIND_ENUM: {
            if (argType->IsZeroSizedEnum()) {
                // Zero-sized enum same as Unit and Nothing, its payload is empty.
                argValues->AddInt64(0);
            } else if (argType->IsEnumKind0()) {
                // When enumkind0, except zero-sized enum, is used as a function parameter,
                // the actual argument passed is the tag value of the enum.
                argValues->AddInt64(argObj->Load<I32>(offset));
            } else if (argType->IsOptionLikeRefEnum()) {
                // When option-like-ref is used as a function parameter,
                // the actual argument passed is the object pointed to by the ref.
                ObjRef innerRef = argObj->LoadRef(offset);
                argValues->AddHandle(Handle(Mutator::GetMutator(), innerRef));
            } else {
                argValues->AddHandle(argumentHandle, TYPEINFO_PTR_SIZE);
            }
            break;
        }
        case TypeKind::TYPE_KIND_TUPLE:
        case TypeKind::TYPE_KIND_STRUCT:
        case TypeKind::TYPE_KIND_VARRAY: {
            if (ValueRecordSize(argType) == 0) {
                argValues->AddInt64(0);
                break;
            }
            // A value parameter is a pointer to the caller's uncolored record,
            // never to the coloured payload of a heap box (ScopedAllocBuffer::ValueRecordFootprint).
            argValues->AddInt64(reinterpret_cast<Uptr>(allocBuffer.StageValueRecord(argType, argObj)));
            break;
        }
        default:
            LOG(RTLOG_FATAL, "MethodInfo::AddCJArg no type matched");
    }
    return;
}

void MethodInfo::PrepareCJMethodActualArgs(ArgValue* argValues, void* actualArgsArray, void *genericArgsArray,
                                           ScopedAllocBuffer& allocBuffer)
{
    // Read rawPtr (ref to CJRawArray) through the GC read barrier instead of a raw
    // cast: if GC concurrently moves the CJRawArray, the raw read would return a
    // stale pointer and all downstream argObj reads would be garbage.
    CJArray* actualArgs = static_cast<CJArray*>(actualArgsArray);
    CJRawArray* cjRawArray = actualArgs->GetRawArray();
    CHECK_DETAIL(IsValidArrayView(actualArgs, cjRawArray), "PrepareCJMethodActualArgs: invalid argument view");
    // Array slices share raw storage; only the view's range holds actual arguments.
    const U64 viewStart = actualArgs->start;
    U64 actualArgCnt = actualArgs->length;
    ObjRef rawArray = reinterpret_cast<ObjRef>(cjRawArray);
    Handle arrayHandle(Mutator::GetMutator(), rawArray);
    for (U64 actualArgIdx = 0; actualArgIdx < actualArgCnt; ++actualArgIdx) {
        rawArray = static_cast<MObject*>(arrayHandle());
        auto& refField = HeapSlotAt<false>(reinterpret_cast<Uptr>(rawArray) +
            offsetof(CJRawArray, data) + (viewStart + actualArgIdx) * sizeof(Uptr));
        ObjRef argObj = static_cast<ObjRef>(HeapAccess<>::oop_load(&(refField)));
        ParameterInfo* actualParameterInfo = GetActualParameterInfo(actualArgIdx);
        TypeInfo* argType = actualParameterInfo->GetType();
        if (argType->IsGeneric()) {
            auto* genericTi = reinterpret_cast<GenericTypeInfo*>(argType);
            if (genericTi->IsGeneric()) {
                argValues->AddHandle(Handle(Mutator::GetMutator(), argObj));
                continue;
            }
            TypeInfo* resolvedType = GetActualTypeFromGenericType(genericTi, genericArgsArray);
            CHECK_DETAIL(resolvedType != nullptr, "PrepareCJMethodActualArgs: unresolved parameter type");
            if (!IsKnownLayoutStruct(resolvedType)) {
                argValues->AddHandle(Handle(Mutator::GetMutator(), argObj));
                continue;
            }
            argType = resolvedType;
        } else if (actualParameterInfo->IsGeneric()) {
            argValues->AddHandle(Handle(Mutator::GetMutator(), argObj));
            continue;
        }
        if (argType->IsVArray()) {
            LOG(RTLOG_FATAL, "not support varray now!!!!\n");
        }
        AddCJArg(argValues, argType, argObj, allocBuffer);
        if (ExceptionManager::HasPendingException()) { return; }
    }
}

void MethodInfo::PrepareCJMethodGenericArgs(ArgValue* argValues, void* genericArgsArray)
{
    CJArray* genericArgs = static_cast<CJArray*>(genericArgsArray);
    CJRawArray* genericRawArray = genericArgs->GetRawArray();
    CHECK_DETAIL(IsValidArrayView(genericArgs, genericRawArray), "PrepareCJMethodGenericArgs: invalid argument view");
    Uptr base = reinterpret_cast<Uptr>(&(genericRawArray->data)) + genericArgs->start * TYPEINFO_PTR_SIZE;
    U64 genericArgCnt = genericArgs->length;
    for (U64 idx = 0; idx < genericArgCnt; ++idx) {
        TypeInfo* ti = *reinterpret_cast<TypeInfo**>(base + idx * TYPEINFO_PTR_SIZE);
        argValues->AddInt64(reinterpret_cast<Uptr>(ti));
    }
}

void* MethodInfo::RetValueToAny(Value ret, void* sret, TypeInfo* retType)
{
    HandleMark handleMark(*Mutator::GetMutator());
    ScopedAllocBuffer valueRoots;
    void* valueSnapshot = nullptr;
    if (retType->IsStruct() || retType->IsTuple() || retType->IsEnum() || retType->IsVArray()) {
        MAddress source = reinterpret_cast<MAddress>(ret.ref);
        // A known-layout result is written through the sret buffer; the return
        // register does not carry its address on every ABI.
        if (HasSRetNotGeneric() || HasSRetWithKnowGenericStruct()) {
            source = reinterpret_cast<MAddress>(sret);
        } else if (retType->IsEnum()) {
            source = reinterpret_cast<MAddress>(&ret);
        }
        valueSnapshot = valueRoots.CopyNativeStruct(retType, source);
    }
    if (retType->IsRef()) {
        return ret.ref;
    } else if (retType->IsStruct() || retType->IsTuple() || retType->IsEnum()) {
        MSize typeSize = retType->GetInstanceSize();
        MSize size = MRT_ALIGN(typeSize + TYPEINFO_PTR_SIZE, TYPEINFO_PTR_SIZE);
        MObject* obj = ObjectManager::NewObject(retType, size, AllocType::MOVEABLE_OBJECT);
        valueRoots.RefreshNativeStructs();
        if (typeSize == 0) {
            return obj;
        }
        if (HasSRetNotGeneric()) {
            HeapAccess<>::value_copy(ValuePayload(reinterpret_cast<std::byte*>(valueSnapshot), typeSize),
        ValuePayload(reinterpret_cast<std::byte*>(obj) + TYPEINFO_PTR_SIZE, typeSize, obj, reinterpret_cast<std::byte*>(obj) + TYPEINFO_PTR_SIZE));
        } else if (retType->IsEnum() && !HasSRetWithKnowGenericStruct()) {
            // Return type is enum type, and don't have sret, function actually returns the object body.
            HeapAccess<>::value_copy(ValuePayload(reinterpret_cast<std::byte*>(valueSnapshot), typeSize),
        ValuePayload(reinterpret_cast<std::byte*>(obj) + TYPEINFO_PTR_SIZE, typeSize, obj, reinterpret_cast<std::byte*>(obj) + TYPEINFO_PTR_SIZE));
        } else {
            HeapAccess<>::value_copy(ValuePayload(reinterpret_cast<std::byte*>(valueSnapshot), typeSize),
        ValuePayload(reinterpret_cast<std::byte*>(obj) + TYPEINFO_PTR_SIZE, typeSize, obj, reinterpret_cast<std::byte*>(obj) + TYPEINFO_PTR_SIZE));
        }
        return obj;
    } else if (retType->IsPrimitiveType()) {
        MSize size = MRT_ALIGN(retType->GetInstanceSize() + TYPEINFO_PTR_SIZE, TYPEINFO_PTR_SIZE);
        MObject* obj = ObjectManager::NewObject(retType, size, AllocType::MOVEABLE_OBJECT);
        valueRoots.RefreshNativeStructs();
        if (retType->IsUnit()) {
            return obj;
        }
        if (memcpy_s(reinterpret_cast<void*>(reinterpret_cast<Uptr>(obj) + TYPEINFO_PTR_SIZE),
                     retType->GetInstanceSize(), &ret, retType->GetInstanceSize()) != EOK) {
            LOG(RTLOG_ERROR, "RetValueToAny memcpy_s fail");
        }
        return obj;
    } else if (retType->IsVArray()) {
        // An allocation may land non-young; ref-bearing VArray uses WriteStruct (G-C3).
        MSize vArraySize = retType->GetInstanceSize();
        MSize size = MRT_ALIGN(vArraySize + TYPEINFO_PTR_SIZE, TYPEINFO_PTR_SIZE);
        MObject* obj = ObjectManager::NewObject(retType, size, AllocType::MOVEABLE_OBJECT);
        valueRoots.RefreshNativeStructs();
        if (vArraySize == 0) {
            return obj;
        }
        MAddress dst = reinterpret_cast<Uptr>(obj) + TYPEINFO_PTR_SIZE;
        if (retType->HasRefField()) {
            HeapAccess<>::value_copy(ValuePayload(reinterpret_cast<std::byte*>(valueSnapshot), vArraySize),
        ValuePayload(reinterpret_cast<std::byte*>(dst), vArraySize, obj, reinterpret_cast<std::byte*>(dst)));
        } else if (memcpy_s(reinterpret_cast<void*>(dst), vArraySize,
                            valueSnapshot, vArraySize) != EOK) {
            LOG(RTLOG_ERROR, "RetValueToAny memcpy_s fail");
        }
        return obj;
    } else {
        LOG(RTLOG_FATAL, "%s not to supported", retType->GetName());
    }
    return nullptr;
}

bool MethodInfo::InitializerReturnsReceiver(TypeInfo* resolvedReturnType)
{
    // CR01 class constructors return their receiver. GenerateMethodMetadata
    // records the actual CHIR return type (with Ref stripped); FOREIGN
    // constructors still record Unit. Do not infer this ABI from "init" alone
    // or change value-type/static calling conventions.
    if (IsStaticMethod() || !IsInitializer() || declaringTi == nullptr || !declaringTi->IsClass()) {
        return false;
    }
    // Resolve generic-custom metadata before invoking managed code. An
    // unresolved/mismatched signature is not a legacy Unit constructor.
    CHECK_DETAIL(resolvedReturnType->IsUnit() || resolvedReturnType == declaringTi,
                 "class initializer return type does not match its declaring type");
    return resolvedReturnType == declaringTi;
}

Value MethodInfo::ApplyCJMethodImpl(ArgValue* argValues, void** sretSlot, Handle& receiver,
                                   bool returnsReceiver, bool returnsUnit)
{
    Value ret;
    ret.ref = nullptr;
    uintptr_t threadData = MapleRuntime::MRT_GetThreadLocalData();
    if (returnType->IsFloat16() || returnType->IsFloat32()) {
        ret.f = ApplyCangjieMethodStubFloat32(argValues->GetData(), reinterpret_cast<void*>(argValues->GetStackSize()),
            GetEntryPoint(), reinterpret_cast<void*>(threadData));
    } else if (returnType->IsFloat64()) {
        ret.d = ApplyCangjieMethodStubFloat64(argValues->GetData(), reinterpret_cast<void*>(argValues->GetStackSize()),
            GetEntryPoint(), reinterpret_cast<void*>(threadData));
#if defined(__aarch64__)
    } else if (HasSRetWithGeneric()) {
        ret.l = reinterpret_cast<Uptr>(ApplyCangjieMethodStub(argValues->GetData(),
            reinterpret_cast<void*>(argValues->GetStackSize()), GetEntryPoint(),
            reinterpret_cast<void*>(threadData), sretSlot));
    } else {
        ret.l = reinterpret_cast<Uptr>(ApplyCangjieMethodStub(argValues->GetData(),
            reinterpret_cast<void*>(argValues->GetStackSize()), GetEntryPoint(),
            reinterpret_cast<void*>(threadData), sretSlot == nullptr ? nullptr : *sretSlot));
    }
#else
    } else {
        ret.l = reinterpret_cast<Uptr>(ApplyCangjieMethodStub(argValues->GetData(), argValues->GetStackSize(),
            GetEntryPoint(), threadData));
    }
#endif
    if (ExceptionManager::HasPendingException()) {
        // ThrowPendingException redirects the managed return edge; it is not
        // a C++ noreturn function. No return-register bits are an object on
        // this path, even if this method's normal return type is a class.
        ExceptionManager::ThrowPendingException();
        ret.ref = nullptr;
        return ret;
    }
    if (returnsReceiver) {
        // Only the normal edge has a result. Register it before any subsequent
        // metadata resolution/cleanup, using the existing thread-private root
        // representation (HotSpot handles.inline.hpp at ZGC 5b2d6991).
        // Object.init may have forwarded a different receiver through super/this.
        receiver = Handle(Mutator::GetMutator(), ret.ref);
    } else if (returnsUnit) {
        ret.ref = nullptr;
    }
    return ret;
}

void MethodInfo::PrepareSRet(ArgValue* argValues, void**& sretSlot, TypeInfo* retType)
{
    U32 size = retType->GetInstanceSize();
    sretSlot = static_cast<void**>(MemoryAlloc(1, sizeof(void*)));
    CHECK_DETAIL(sretSlot != nullptr, "PrepareSRet: allocate native sret slot failed");
    if (sretSlot == nullptr) {
        return;
    }
    if (HasSRetNotGeneric() || HasSRetWithKnowGenericStruct()) {
        *sretSlot = MemoryAlloc(1, size);
        CHECK_DETAIL(size == 0 || *sretSlot != nullptr, "PrepareSRet: allocate native sret buffer failed");
#if defined(__aarch64__)
#else
        argValues->AddReference(static_cast<BaseObject*>(*sretSlot));
#endif
        return;
    } else if (HasSRetWithGeneric()) {
        U32 objSize = MRT_ALIGN(size + TYPEINFO_PTR_SIZE, TYPEINFO_PTR_SIZE);
        *sretSlot = ObjectManager::NewObject(retType, objSize, AllocType::MOVEABLE_OBJECT);
        if (*sretSlot == nullptr) {
            ExceptionManager::CheckAndThrowPendingException("PrepareSRet: allocate sret object failed");
            return;
        }
#if defined(__aarch64__)
#else
        argValues->AddInt64(reinterpret_cast<Uptr>(sretSlot));
#endif
        return;
    } else if (HasSRetWithUnknowGenericStruct()) {
        U32 objSize = MRT_ALIGN(size + TYPEINFO_PTR_SIZE, TYPEINFO_PTR_SIZE);
        *sretSlot = ObjectManager::NewObject(retType, objSize, AllocType::MOVEABLE_OBJECT);
        if (*sretSlot == nullptr) {
            ExceptionManager::CheckAndThrowPendingException("PrepareSRet: allocate sret object failed");
            return;
        }
#if defined(__aarch64__)
#else
        argValues->AddHandle(Handle(Mutator::GetMutator(), static_cast<BaseObject*>(*sretSlot)));
#endif
        return;
    }
    LOG(RTLOG_FATAL, "unreachable!!!");
}

void* MethodInfo::ApplyCJMethod(ObjRef instanceObj, void* genericArgs, void* actualArgs, TypeInfo* thisTypeInfo,
                                bool entryGrowArmed)
{
    HandleMark handleMark(*Mutator::GetMutator());
    Handle receiver(Mutator::GetMutator(), instanceObj);
    Handle actualArray;
    Handle genericArray;
    CJArray actualSnapshot{};
    CJArray genericSnapshot{};
    if (actualArgs != nullptr) {
        actualSnapshot = *static_cast<CJArray*>(actualArgs);
        actualArray = Handle(Mutator::GetMutator(), reinterpret_cast<BaseObject*>(static_cast<CJArray*>(actualArgs)->GetRawArray()));
        actualArgs = &actualSnapshot;
    }
    if (genericArgs != nullptr) {
        genericSnapshot = *static_cast<CJArray*>(genericArgs);
        genericArray = Handle(Mutator::GetMutator(), reinterpret_cast<BaseObject*>(static_cast<CJArray*>(genericArgs)->GetRawArray()));
        genericArgs = &genericSnapshot;
    }
    ScopedAllocBuffer scopedAllocBuffer;
    ArgValue argValues;
    void** sretSlot = nullptr;
    const auto returnPending = [&]() -> void* {
        // ThrowPendingException schedules a managed transfer, but returns in
        // C++. Release native storage before the outer boundary transfers;
        // generic sret objects and class receivers belong to the managed heap.
        if (sretSlot != nullptr) {
            if (HasSRetNotGeneric() || HasSRetWithKnowGenericStruct()) { MemoryFree(*sretSlot); }
            MemoryFree(sretSlot);
        }
        return nullptr;
    };
    TypeInfo* retType = GetReturnType();
    const bool returnsReceiver = InitializerReturnsReceiver(retType);
    const bool returnsUnit = retType->IsUnit();
    U8 reflectVersion = 0;
    if (declaringTi != nullptr) {
        reflectVersion = declaringTi->GetReflectionVersion();
    }
    // The value records stay in this frame until ApplyCJMethodImpl returns,
    // like the alloca a compiled caller passes (ScopedAllocBuffer::ValueRecordFootprint).
    const size_t valueRecordBytes = ValueRecordBytes(instanceObj != nullptr, reflectVersion, actualArgs);
    if (valueRecordBytes != 0 && !ScopedAllocBuffer::ValueRecordsFitStack(valueRecordBytes)) {
        // Return the current entry before guarded reentry. Outer native frames
        // may remain alive: fixed-address capacity growth preserves their addresses.
        // That second entry is unarmed and keeps this guard as its final check.
        const uintptr_t requiredLow =
            entryGrowArmed ? ScopedAllocBuffer::ValueRecordsLowestAddress(valueRecordBytes) : 0;
        if (requiredLow != 0) {
            Mutator::GetMutator()->RequestEntryStackGrow(requiredLow, receiver());
            return returnPending();
        }
        ExceptionManager::StackOverflow(valueRecordBytes > UINT32_MAX ? UINT32_MAX : static_cast<uint32_t>(valueRecordBytes),
                                        __builtin_return_address(0));
        return returnPending();
    }
    scopedAllocBuffer.AttachValueRecords(valueRecordBytes == 0 ? nullptr : __builtin_alloca(valueRecordBytes),
                                         valueRecordBytes);
    if (HasSRet()) {
        if (retType->IsGeneric()) {
            retType = GetActualTypeFromGenericType(reinterpret_cast<GenericTypeInfo*>(retType), genericArgs);
        }
        PrepareSRet(&argValues, sretSlot, retType);
        if (ExceptionManager::HasPendingException()) { return returnPending(); }
    }
    Handle sretHandle;
    if (sretSlot != nullptr && (HasSRetWithGeneric() || HasSRetWithUnknowGenericStruct())) {
        sretHandle = Handle(Mutator::GetMutator(), static_cast<BaseObject*>(*sretSlot));
    }
    instanceObj = static_cast<MObject*>(receiver());
    if (instanceObj != nullptr) {
        if (PassesValueReceiver(reflectVersion)) {
            MSize thisSize = declaringTi->GetInstanceSize();
            if (thisSize == 0) {
                argValues.AddInt64(0);
            } else {
                argValues.AddInt64(reinterpret_cast<Uptr>(scopedAllocBuffer.StageValueRecord(declaringTi, instanceObj)));
            }
            if (declaringTi->IsStruct() && (modifier & MODIFIER_MUT) != 0) {
                // A mutable value receiver is followed by its base pointer; the record is not in a heap object.
                argValues.AddReference(nullptr);
            }
        } else if (HasKnownEnumReceiverLayout(declaringTi, reflectVersion) && declaringTi->IsZeroSizedEnum()) {
            argValues.AddInt64(0);
        } else if (HasKnownEnumReceiverLayout(declaringTi, reflectVersion) && declaringTi->IsEnumKind0()) {
            argValues.AddInt64(instanceObj->Load<I32>(TYPEINFO_PTR_SIZE));
        } else if (HasKnownEnumReceiverLayout(declaringTi, reflectVersion) && declaringTi->IsOptionLikeRefEnum()) {
            // The receiver is the object the enum refers to, not its box.
            argValues.AddHandle(Handle(Mutator::GetMutator(), instanceObj->LoadRef(TYPEINFO_PTR_SIZE)));
        } else {
            argValues.AddHandle(receiver);
        }
    } else {
        if (IsInitializer() && (declaringTi->IsClass() || (declaringTi->IsStruct() &&
            ((reflectVersion == 0) ? declaringTi->IsGenericTypeInfo() : declaringTi->IsUnknownSize())))) {
            U32 size = declaringTi->GetInstanceSize();
            MSize objSize = MRT_ALIGN(size + TYPEINFO_PTR_SIZE, TYPEINFO_PTR_SIZE);
            instanceObj = ObjectManager::NewObject(declaringTi, objSize, AllocType::MOVEABLE_OBJECT);
            if (instanceObj == nullptr) {
                ExceptionManager::CheckAndThrowPendingException("failed to allocate reflected receiver");
                return returnPending();
            }
            receiver = Handle(Mutator::GetMutator(), instanceObj);
            argValues.AddHandle(receiver);
        } else if (ConstructsValueReceiver(reflectVersion)) {
            const MSize size = declaringTi->GetInstanceSize();
            instanceObj = size == 0 ? nullptr : reinterpret_cast<ObjRef>(scopedAllocBuffer.TakeValueRecord(size));
            // The initializer stores references into this record before it returns.
            scopedAllocBuffer.HoldValueRecord(declaringTi, instanceObj);
            argValues.AddInt64(reinterpret_cast<Uptr>(instanceObj));
            argValues.AddReference(nullptr); // add bp
        }
    }

    if (actualArgs != nullptr) {
        StorePlain(RootSlotAt(&actualSnapshot.rawPtr), from_object(actualArray()));
        PrepareCJMethodActualArgs(&argValues, actualArgs, genericArgs, scopedAllocBuffer);
        if (ExceptionManager::HasPendingException()) { return returnPending(); }
    }
    if (genericArgs != nullptr) {
        StorePlain(RootSlotAt(&genericSnapshot.rawPtr), from_object(genericArray()));
        PrepareCJMethodGenericArgs(&argValues, genericArgs);
    }

    if (IsStaticMethod()) {
        argValues.AddInt64(reinterpret_cast<I64>(declaringTi));
        argValues.AddInt64(reinterpret_cast<I64>(thisTypeInfo));
    } else {
        argValues.AddInt64(reinterpret_cast<I64>(declaringTi));
    }
    // The stack parameters are increased by 8 bytes each time,
    // guaranteed $rbp 16-byte alignment, keep stackIdx is even
    if (argValues.GetStackIdx() % 2 != 0) {
        argValues.AddReference(nullptr);
    }
    scopedAllocBuffer.RefreshNativeStructs();
    if (sretSlot != nullptr && (HasSRetWithGeneric() || HasSRetWithUnknowGenericStruct())) {
        *sretSlot = sretHandle();
    }
    // A callee that grows the CJThread stack copies this frame with its value
    // records (Mutator::FixExtendedStack), and the native frame roots follow the
    // copy. A raw record address this frame reads afterwards moves by the copy
    // offset, which is the stack-base delta (CJThreadStackAdjust, MRT_FreeOldStack).
    const uintptr_t stackBaseBefore = Mutator::GetMutator()->GetStackBaseAddr();
    Value ret = ApplyCJMethodImpl(&argValues, sretSlot, receiver, returnsReceiver, returnsUnit);
    const uintptr_t stackMoved = Mutator::GetMutator()->GetStackBaseAddr() - stackBaseBefore;

    if (ExceptionManager::HasPendingException()) {
        // Let native argument/receiver roots unwind normally before the
        // redirected managed edge resumes. A throwing constructor has no
        // instance result; never publish the pre-construction receiver.
        return returnPending();
    }
    if (HasSRetWithGeneric()) {
        CHECK_DETAIL(sretSlot != nullptr, "ApplyCJMethod: sret slot is null");
        void* retObj = *sretSlot;
        MemoryFree(sretSlot);
        return retObj;
    }
    if (HasSRetWithUnknowGenericStruct()) {
        *sretSlot = sretHandle();
#if defined(__aarch64__)
        CHECK_DETAIL(sretSlot != nullptr, "ApplyCJMethod: sret slot is null");
        void* retObj = *sretSlot;
        MemoryFree(sretSlot);
        return retObj;
#else
        MemoryFree(sretSlot);
        return ret.ref;
#endif
    }
    if (IsInitializer() && declaringTi != nullptr && (declaringTi->IsClass() || (declaringTi->IsStruct() &&
        ((reflectVersion == 0) ? declaringTi->IsGenericTypeInfo() : declaringTi->IsUnknownSize())))) {
        return receiver();
    } else if (IsInitializer() && declaringTi != nullptr && declaringTi->IsStruct()) {
        ret.ref = instanceObj == nullptr ? nullptr :
            reinterpret_cast<ObjRef>(reinterpret_cast<uintptr_t>(instanceObj) + stackMoved);
        void* any = RetValueToAny(ret, sretSlot == nullptr ? nullptr : *sretSlot, declaringTi);
        MemoryFree(sretSlot == nullptr ? nullptr : *sretSlot);
        MemoryFree(sretSlot);
        return any;
    }
    void* any = RetValueToAny(ret, sretSlot == nullptr ? nullptr : *sretSlot, retType);
    MemoryFree(sretSlot == nullptr ? nullptr : *sretSlot);
    MemoryFree(sretSlot);
    return any;
}

DynamicMethodInfo::DynamicMethodInfo(ObjRef obj)
{
    this->instanceObj = obj;
    this->functionTi = obj->GetTypeInfo();
    TypeInfo* ti = nullptr;
    auto super = this->functionTi->GetSuperTypeInfo();
    if (this->functionTi->IsFunc()) {
        ti = this->functionTi;
    } else if (super != nullptr && super->IsFunc()) {
        ti = super;
    } else {
        LOG(RTLOG_FATAL, "DynamicMethodInfo: functionTi is not a function type");
    }

    TypeInfo* funcType = ti->GetTypeArgs()[0];
    this->parameterCount = funcType->GetTypeArgNum() - 1;
    this->entryPoint = *reinterpret_cast<Uptr*>(reinterpret_cast<Uptr>(obj) + TYPEINFO_PTR_SIZE);
    this->returnType = funcType->GetTypeArgs()[0];
    this->parameterTypes = &(funcType->GetTypeArgs()[1]);
}

void* DynamicMethodInfo::ApplyCangjieMethod(void* argsArray)
{
    if (argsArray == nullptr) {
        LOG(RTLOG_ERROR, "DynamicMethodInfo: argsArray is null");
        return nullptr;
    }
    HandleMark handleMark(*Mutator::GetMutator());
    ScopedAllocBuffer scopedAllocBuffer;
    ArgValue argValues;
    CJArray* args = static_cast<CJArray*>(argsArray);
    CJRawArray* cjRawArray = args->GetRawArray();
    CHECK_DETAIL(IsValidArrayView(args, cjRawArray), "ApplyCangjieMethod: invalid argument view");
    const U64 viewStart = args->start;
    U64 actualArgCount = args->length;
    if (actualArgCount != parameterCount) {
        LOG(RTLOG_FATAL, "DynamicMethodInfo: actualArgCount %" PRIu64 " != parameterCount %u",
            actualArgCount, parameterCount);
    }

    size_t retObjSize = MRT_ALIGN(returnType->GetInstanceSize() + TYPEINFO_PTR_SIZE, TYPEINFO_PTR_SIZE);
    ObjRef retObj = ObjectManager::NewObject(returnType, retObjSize, AllocType::MOVEABLE_OBJECT);
    if (retObj == nullptr) {
        VLOG(REPORT, "ApplyCangjieMethod: new object failed and throw OutOfMemoryError");
        ExceptionManager::CheckAndThrowPendingException("ObjectManager::NewObject return nullptr");
        return nullptr;
    }
    Handle retHandle(Mutator::GetMutator(), retObj);
#if defined(__aarch64__)
#else
    argValues.AddInt64(reinterpret_cast<I64>(&retObj));
#endif
    argValues.AddReference(instanceObj);

    // Official ABI (SUSPECT-01): this path is FunctionTypeInfo.apply, which
    // only ever receives Array<Any>. std.reflect already type-checks each
    // boxed element (checkArgsSizeAndType). The closure callee therefore
    // takes the boxed Any as a reference. Value-parameter unboxing lives on
    // MethodInfo::AddCJArg, used by the named-method apply path only.
    HeapSlot<false>* refField = &HeapSlotAt<false>(&(cjRawArray->data)) + viewStart;
    for (U64 actualArgIdx = 0; actualArgIdx < actualArgCount; ++actualArgIdx) {
        ObjRef argObj = static_cast<ObjRef>(HeapAccess<>::oop_load(&(*refField)));
        argValues.AddReference(argObj);
        refField++;
    }

    // add outerTi
    argValues.AddInt64(reinterpret_cast<I64>(functionTi));
    // The stack parameters are increased by 8 bytes each time,
    // guaranteed $rbp 16-byte alignment, keep stackIdx is even
    if (argValues.GetStackIdx() % 2 != 0) {
        argValues.AddReference(nullptr);
    }
    uintptr_t threadData = MapleRuntime::MRT_GetThreadLocalData();
#if defined(__aarch64__)
    ApplyCangjieMethodStub(argValues.GetData(), reinterpret_cast<void*>(argValues.GetStackSize()),
        reinterpret_cast<void*>(entryPoint), reinterpret_cast<void*>(threadData), &retObj);
#else
    ApplyCangjieMethodStub(argValues.GetData(), argValues.GetStackSize(), entryPoint, threadData);
#endif

    if (ExceptionManager::HasPendingException()) {
        ExceptionManager::ThrowPendingException();
    }
    return retHandle();
}
} // namespace MapleRuntime
