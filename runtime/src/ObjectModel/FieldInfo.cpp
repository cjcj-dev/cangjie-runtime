// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include "Heap/z/zAccess.hpp"
#include "Heap/z/zRootsIterator.hpp"
#include "FieldInfo.h"
#include "Base/Log.h"
#include "Base/Globals.h"
#include "Loader/CjFileLoader/CjFileLoader.h"
#include "Heap/z/zHeap.hpp"
#include "ExceptionManager.inline.h"
#include "ObjectModel/MObject.inline.h"
#include "ObjectManager.inline.h"
#ifdef CJCJ_SELFHOST_LOADER
extern "C" {
uint64_t _CN9rt_loader13fiFieldOffsetHmm(uint64_t fieldInfo, uint64_t typeInfo);
uint64_t _CN9rt_loader11fiFieldTypeHmm(uint64_t fieldInfo, uint64_t typeInfo);
uint32_t _CN9rt_loader11fiValueKindHm(uint64_t typeInfo);
uint32_t _CN9rt_loader9fiBoxSizeHm(uint64_t typeInfo);
uint64_t _CN9rt_loader15fiArgFieldIndexHmm(uint64_t typeInfo, uint64_t index);
}
#endif

namespace MapleRuntime {
namespace {
// How a value is stored in a field; `rt_loader/src/field_info.cj` uses the same values.
enum class FieldKind : U32 { REF = 0, STRUCT_LIKE = 1, PRIMITIVE = 2, VARRAY = 3, UNSUPPORTED = 4 };

FieldKind GetFieldKind(TypeInfo* type)
{
#ifdef CJCJ_SELFHOST_LOADER
    return static_cast<FieldKind>(_CN9rt_loader11fiValueKindHm(reinterpret_cast<Uptr>(type)));
#else
    if (type->IsRef()) {
        return FieldKind::REF;
    }
    if (type->IsStruct() || type->IsTuple() || type->IsEnum()) {
        return FieldKind::STRUCT_LIKE;
    }
    if (type->IsPrimitiveType()) {
        return FieldKind::PRIMITIVE;
    }
    return type->IsVArray() ? FieldKind::VARRAY : FieldKind::UNSUPPORTED;
#endif
}

// Size of the heap object that boxes a value of `type`.
MSize GetBoxSize(TypeInfo* type)
{
#ifdef CJCJ_SELFHOST_LOADER
    return _CN9rt_loader9fiBoxSizeHm(reinterpret_cast<Uptr>(type));
#else
    return MRT_ALIGN(type->GetInstanceSize() + TYPEINFO_PTR_SIZE, TYPEINFO_PTR_SIZE);
#endif
}
} // namespace

// CompilerCalls.h also defines TU-local aliases; declare the shared accessor here.
extern "C" void MCC_WriteRefField(ObjectPtr ref, ObjectPtr obj, RefField<false>* field);

#ifndef CJCJ_SELFHOST_LOADER
U32 InstanceFieldInfo::GetModifier() const { return modifier; }
#endif

const char* InstanceFieldInfo::GetName(TypeInfo* declaringTypeInfo) const
{
    ReflectInfo* reflectInfo = declaringTypeInfo->GetReflectInfo();
    CHECK(reflectInfo != nullptr);
    U32 idx = fieldIdx;
    TypeInfo* superTi = declaringTypeInfo->GetSuperTypeInfo();
    if (superTi != nullptr) {
        idx = fieldIdx - superTi->GetFieldNum();
    }
    return reflectInfo->GetFieldName(idx);
}

inline U32 InstanceFieldInfo::GetOffset(TypeInfo* declaringTypeInfo) const
{
#ifdef CJCJ_SELFHOST_LOADER
    const uint64_t offset = _CN9rt_loader13fiFieldOffsetHmm(reinterpret_cast<Uptr>(this), reinterpret_cast<Uptr>(declaringTypeInfo));
    CHECK(offset != UINT64_MAX);
    return static_cast<U32>(offset);
#else
    CHECK(fieldIdx < declaringTypeInfo->GetFieldNum());
    return declaringTypeInfo->GetFieldOffset(fieldIdx);
#endif
}

TypeInfo* InstanceFieldInfo::GetFieldType(TypeInfo* declaringTypeInfo)
{
#ifdef CJCJ_SELFHOST_LOADER
    static_assert(offsetof(InstanceFieldInfo, fieldIdx) == 4, "InstanceFieldInfo::fieldIdx offset");
    const uint64_t type = _CN9rt_loader11fiFieldTypeHmm(reinterpret_cast<Uptr>(this), reinterpret_cast<Uptr>(declaringTypeInfo));
    CHECK(type != 0);
    return reinterpret_cast<TypeInfo*>(type);
#else
    CHECK(fieldIdx < declaringTypeInfo->GetFieldNum());
    return declaringTypeInfo->GetFieldType(fieldIdx);
#endif
}

void* InstanceFieldInfo::GetValue(TypeInfo* declaringTi, ObjRef instanceObj)
{
    CHECK(fieldIdx < declaringTi->GetFieldNum());
    TypeInfo* fieldTi = GetFieldType(declaringTi);
    const FieldKind kind = GetFieldKind(fieldTi);
    if (kind == FieldKind::REF) {
        return HeapAccess<>::oop_load(&(instanceObj->GetRefField(GetOffset(declaringTi) + TYPEINFO_PTR_SIZE)));
    }

    // Allocating the box can relocate the receiver, so reload it and derive the
    // field address only after the allocation.
    auto* mutator = Mutator::GetMutator();
    HandleMark handleMark(*mutator);
    Handle receiver(mutator, instanceObj);
    const Uptr fieldOffset = TYPEINFO_PTR_SIZE + GetOffset(declaringTi);
    auto reloadFieldAddr = [&instanceObj, &receiver, fieldOffset]() {
        instanceObj = static_cast<ObjRef>(receiver());
        return reinterpret_cast<Uptr>(instanceObj) + fieldOffset;
    };

    if (kind == FieldKind::STRUCT_LIKE) {
        MSize size = GetBoxSize(fieldTi);
        MSize fieldSize = fieldTi->GetInstanceSize();
        MObject* obj = ObjectManager::NewObject(fieldTi, size);
        if (obj == nullptr) {
            return nullptr;
        }
        const Uptr fieldAddr = reloadFieldAddr();
        if (fieldSize == 0) {
            return obj;
        }
        void* tmp = malloc(fieldSize);
        if (tmp == nullptr) {
            ExceptionManager::OutOfMemory();
            return nullptr;
        }
        HeapAccess<>::value_copy(ValuePayload(reinterpret_cast<std::byte*>(fieldAddr), fieldSize, instanceObj, reinterpret_cast<std::byte*>(fieldAddr)),
        ValuePayload(reinterpret_cast<std::byte*>(tmp), fieldSize));
        HeapAccess<>::value_copy(ValuePayload(reinterpret_cast<std::byte*>(tmp), fieldSize),
        ValuePayload(reinterpret_cast<std::byte*>(obj) + TYPEINFO_PTR_SIZE, fieldSize, obj, reinterpret_cast<std::byte*>(obj) + TYPEINFO_PTR_SIZE));
        free(tmp);
        return obj;
    } else if (kind == FieldKind::PRIMITIVE) {
        MSize size = GetBoxSize(fieldTi);
        MObject* obj = ObjectManager::NewObject(fieldTi, size);
        if (obj == nullptr) {
            return nullptr;
        }
        const Uptr fieldAddr = reloadFieldAddr();
        if (fieldTi->GetInstanceSize() == 0) {
            return obj;
        }
        if (memcpy_s(reinterpret_cast<void*>(reinterpret_cast<Uptr>(obj) + TYPEINFO_PTR_SIZE),
                     fieldTi->GetInstanceSize(),
                     reinterpret_cast<void*>(fieldAddr),
                     fieldTi->GetInstanceSize()) != EOK) {
            LOG(RTLOG_ERROR, "GetValue memcpy_s fail");
        }
        return obj;
    } else if (kind == FieldKind::VARRAY) {
        // VArray may embed managed refs; HasRefField is the authority (G-C3).
        MSize vArraySize = fieldTi->GetInstanceSize();
        MSize size = GetBoxSize(fieldTi);
        MObject* obj = ObjectManager::NewObject(fieldTi, size);
        if (obj == nullptr) {
            return nullptr;
        }
        const Uptr fieldAddr = reloadFieldAddr();
        if (vArraySize == 0) {
            return obj;
        }
        MAddress dst = reinterpret_cast<Uptr>(obj) + TYPEINFO_PTR_SIZE;
        if (fieldTi->HasRefField()) {
            HeapAccess<>::value_copy(ValuePayload(reinterpret_cast<std::byte*>(fieldAddr), vArraySize),
        ValuePayload(reinterpret_cast<std::byte*>(dst), vArraySize, obj, reinterpret_cast<std::byte*>(dst)));
        } else if (memcpy_s(reinterpret_cast<void*>(dst), vArraySize,
                            reinterpret_cast<void*>(fieldAddr), vArraySize) != EOK) {
            LOG(RTLOG_ERROR, "GetValue memcpy_s fail");
        }
        return obj;
    } else {
        LOG(RTLOG_FATAL, "%s not to supported", fieldTi->GetName());
    }
    return nullptr;
}

void InstanceFieldInfo::SetValue(TypeInfo* declaringTypeInfo, ObjRef instanceObj, ObjRef newValue)
{
    TypeInfo* fieldTi = GetFieldType(declaringTypeInfo);
    Uptr fieldAddr = reinterpret_cast<Uptr>(instanceObj) + TYPEINFO_PTR_SIZE + GetOffset(declaringTypeInfo);
    const FieldKind kind = GetFieldKind(fieldTi);
    if (kind == FieldKind::REF) {
        // ZGC jni.cpp:1928 uses unknown-strength access for reflective fields.
        MCC_WriteRefField(newValue, instanceObj,
            &instanceObj->GetRefField(TYPEINFO_PTR_SIZE + GetOffset(declaringTypeInfo)));
    } else if (kind == FieldKind::STRUCT_LIKE) {
        MSize fieldSize = fieldTi->GetInstanceSize();
        if (fieldSize == 0) {
            return;
        }
        void* tmp = malloc(fieldSize);
        if (tmp == nullptr) {
            ExceptionManager::OutOfMemory();
            return;
        }
        HeapAccess<>::value_copy(ValuePayload(reinterpret_cast<std::byte*>(newValue) + TYPEINFO_PTR_SIZE, fieldSize, newValue, reinterpret_cast<std::byte*>(newValue) + TYPEINFO_PTR_SIZE),
        ValuePayload(reinterpret_cast<std::byte*>(tmp), fieldSize));
        HeapAccess<>::value_copy(ValuePayload(reinterpret_cast<std::byte*>(tmp), fieldSize),
        ValuePayload(reinterpret_cast<std::byte*>(fieldAddr), fieldSize, instanceObj, reinterpret_cast<std::byte*>(fieldAddr)));
        free(tmp);
    } else if (kind == FieldKind::PRIMITIVE) {
        MSize size = fieldTi->GetInstanceSize();
        if (memcpy_s(reinterpret_cast<void*>(fieldAddr), size,
                     reinterpret_cast<void*>(reinterpret_cast<Uptr>(newValue) + TYPEINFO_PTR_SIZE), size) != EOK) {
            LOG(RTLOG_ERROR, "SetValue memcpy_s fail");
        }
    } else if (kind == FieldKind::VARRAY) {
        // VArray may embed managed refs; direct memcpy skips remset (G-C2).
        MSize vArraySize = fieldTi->GetInstanceSize();
        if (vArraySize == 0) {
            return;
        }
        MAddress src = reinterpret_cast<Uptr>(newValue) + TYPEINFO_PTR_SIZE;
        if (fieldTi->HasRefField()) {
            HeapAccess<>::value_copy(ValuePayload(reinterpret_cast<std::byte*>(src), vArraySize),
        ValuePayload(reinterpret_cast<std::byte*>(fieldAddr), vArraySize, instanceObj, reinterpret_cast<std::byte*>(fieldAddr)));
        } else if (memcpy_s(reinterpret_cast<void*>(fieldAddr), vArraySize,
                            reinterpret_cast<void*>(src), vArraySize) != EOK) {
            LOG(RTLOG_ERROR, "GetValue memcpy_s fail");
        }
    } else {
        LOG(RTLOG_FATAL, "%s not to supported", fieldTi->GetName());
    }
}

void* InstanceFieldInfo::GetAnnotations(TypeInfo* arrayTi)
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

void* StaticFieldInfo::GetValue()
{
    TypeInfo* fieldTi = GetFieldType();
    const FieldKind kind = GetFieldKind(fieldTi);
    if (kind == FieldKind::REF) {
        return NativeAccess<>::oop_load(&(NativeSlotAt(addr)));
    } else if (kind == FieldKind::STRUCT_LIKE) {
        MSize size = GetBoxSize(fieldTi);
        MSize fieldSize = fieldTi->GetInstanceSize();
        MObject* obj = ObjectManager::NewObject(fieldTi, size);
        if (fieldSize == 0) {
            return obj;
        }
        NativeAccess<>::value_copy(ValuePayload(reinterpret_cast<std::byte*>(addr), fieldSize, fieldTi->GetGCTib(), ValuePayload::Kind::Native),
        ValuePayload(reinterpret_cast<std::byte*>(obj) + TYPEINFO_PTR_SIZE, fieldSize));
        return obj;
    } else if (kind == FieldKind::PRIMITIVE) {
        MSize size = GetBoxSize(fieldTi);
        MObject* obj = ObjectManager::NewObject(fieldTi, size);
        if (memcpy_s(reinterpret_cast<void*>(reinterpret_cast<Uptr>(obj) + TYPEINFO_PTR_SIZE),
                     fieldTi->GetInstanceSize(),
                     reinterpret_cast<void*>(addr),
                     fieldTi->GetInstanceSize()) != EOK) {
            LOG(RTLOG_ERROR, "GetValue memcpy_s fail");
        }
        return obj;
    } else if (kind == FieldKind::VARRAY) {
        // VArray may embed managed refs; HasRefField is the authority (G-C3).
        MSize vArraySize = fieldTi->GetInstanceSize();
        MSize size = GetBoxSize(fieldTi);
        MObject* obj = ObjectManager::NewObject(fieldTi, size);
        if (vArraySize == 0) {
            return obj;
        }
        MAddress dst = reinterpret_cast<Uptr>(obj) + TYPEINFO_PTR_SIZE;
        if (fieldTi->HasRefField()) {
            NativeAccess<>::value_copy(ValuePayload(reinterpret_cast<std::byte*>(addr), vArraySize, fieldTi->GetGCTib(), ValuePayload::Kind::Native),
        ValuePayload(reinterpret_cast<std::byte*>(dst), vArraySize));
        } else if (memcpy_s(reinterpret_cast<void*>(dst), vArraySize,
                            reinterpret_cast<void*>(addr), vArraySize) != EOK) {
            LOG(RTLOG_ERROR, "GetValue memcpy_s fail");
        }
        return obj;
    } else {
        LOG(RTLOG_FATAL, "%s not to supported", fieldTi->GetName());
    }
    return nullptr;
}

void StaticFieldInfo::SetValue(ObjRef newValue)
{
    TypeInfo* fieldTi = GetFieldType();
    const FieldKind kind = GetFieldKind(fieldTi);
    if (kind == FieldKind::REF) {
        NativeAccess<>::oop_store(&(NativeSlotAt(addr)), newValue);
    } else if (kind == FieldKind::STRUCT_LIKE) {
        MSize fieldSize = fieldTi->GetInstanceSize();
        if (fieldSize == 0) {
            return;
        }
        NativeAccess<>::value_copy(ValuePayload(reinterpret_cast<std::byte*>(newValue) + TYPEINFO_PTR_SIZE, fieldSize),
        ValuePayload(reinterpret_cast<std::byte*>(addr), fieldSize, fieldTypeInfo->GetGCTib(), ValuePayload::Kind::Native));
    } else if (kind == FieldKind::PRIMITIVE) {
        MSize size = fieldTi->GetInstanceSize();
        if (memcpy_s(reinterpret_cast<void*>(addr), size,
                     reinterpret_cast<void*>(reinterpret_cast<Uptr>(newValue) + TYPEINFO_PTR_SIZE), size) != EOK) {
            LOG(RTLOG_ERROR, "SetValue memcpy_s fail");
        }
    } else if (kind == FieldKind::VARRAY) {
        // Native reference slots need old-value processing and store-good
        // publication, just like the other static aggregate payloads.
        MSize vArraySize = fieldTi->GetInstanceSize();
        if (vArraySize == 0) {
            return;
        }
        MAddress src = reinterpret_cast<Uptr>(newValue) + TYPEINFO_PTR_SIZE;
        if (fieldTi->HasRefField()) {
            NativeAccess<>::value_copy(ValuePayload(reinterpret_cast<std::byte*>(src), vArraySize),
        ValuePayload(reinterpret_cast<std::byte*>(addr), vArraySize, fieldTi->GetGCTib(), ValuePayload::Kind::Native));
        } else if (memcpy_s(reinterpret_cast<void*>(addr), vArraySize,
                            reinterpret_cast<void*>(src), vArraySize) != EOK) {
            LOG(RTLOG_ERROR, "GetValue memcpy_s fail");
        }
    } else {
        LOG(RTLOG_FATAL, "%s not to supported", fieldTi->GetName());
    }
}

void* StaticFieldInfo::GetAnnotations(TypeInfo* arrayTi)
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

// FieldInitializer namespace implementation
namespace FieldInitializer {
// Forward declarations for helper functions
BaseObject* FieldToAny(ObjRef obj, TypeInfo* fieldTi, U32 offset);
BaseObject* StructLikeToAny(ObjRef obj, TypeInfo* fieldTi, Uptr fieldAddr);
BaseObject* PrimitiveToAny(TypeInfo* fieldTi, Uptr fieldAddr);
BaseObject* VArrayToAny(TypeInfo* fieldTi, Uptr fieldAddr);

bool SetPrimitiveField(ObjRef obj, Uptr argAddr, TypeInfo* argType, ObjRef argObj)
{
    MSize fieldSize = argType->GetInstanceSize();
    if (fieldSize == 0) {
        return true;
    }
    if (memcpy_s(reinterpret_cast<void*>(argAddr), fieldSize,
                 reinterpret_cast<void*>(reinterpret_cast<Uptr>(argObj) + TYPEINFO_PTR_SIZE),
                 fieldSize) != EOK) {
        LOG(RTLOG_ERROR, "FieldInitializer: memcpy_s failed for primitive field");
        return false;
    }
    return true;
}

bool SetStructField(ObjRef obj, Uptr argAddr, TypeInfo* argType, ObjRef argObj)
{
    MSize fieldSize = argType->GetInstanceSize();
    if (fieldSize == 0) {
        return true;
    }

    void* tmp = malloc(fieldSize);
    if (tmp == nullptr) {
        LOG(RTLOG_ERROR, "FieldInitializer: malloc failed for struct field");
        return false;
    }

    HeapAccess<>::value_copy(ValuePayload(reinterpret_cast<std::byte*>(argObj) + TYPEINFO_PTR_SIZE, fieldSize, argObj, reinterpret_cast<std::byte*>(argObj) + TYPEINFO_PTR_SIZE),
        ValuePayload(reinterpret_cast<std::byte*>(tmp), fieldSize));
    HeapAccess<>::value_copy(ValuePayload(reinterpret_cast<std::byte*>(tmp), fieldSize),
        ValuePayload(reinterpret_cast<std::byte*>(argAddr), fieldSize, obj, reinterpret_cast<std::byte*>(argAddr)));

    free(tmp);
    return true;
}

bool SetVArrayField(ObjRef obj, Uptr argAddr, TypeInfo* argType, ObjRef argObj)
{
    MSize vArraySize = argType->GetInstanceSize();
    if (vArraySize == 0) {
        return true;
    }
    MAddress src = reinterpret_cast<Uptr>(argObj) + TYPEINFO_PTR_SIZE;
    // G-C2: ref-bearing VArray must post-record via WriteStruct, not bare memcpy.
    if (argType->HasRefField()) {
        HeapAccess<>::value_copy(ValuePayload(reinterpret_cast<std::byte*>(src), vArraySize),
        ValuePayload(reinterpret_cast<std::byte*>(argAddr), vArraySize, obj, reinterpret_cast<std::byte*>(argAddr)));
        return true;
    }
    if (memcpy_s(reinterpret_cast<void*>(argAddr), vArraySize,
                 reinterpret_cast<void*>(src), vArraySize) != EOK) {
        LOG(RTLOG_ERROR, "FieldInitializer: memcpy_s failed for VArray field");
        return false;
    }
    return true;
}

void SetFieldFromArgs(ObjRef obj, TypeInfo* ti, void* args)
{
    HandleMark handleMark(*Mutator::GetMutator());
    Handle objectHandle(Mutator::GetMutator(), obj);
    CJRawArray* cjRawArray = static_cast<CJArray*>(args)->GetRawArray();
    U64 argCnt = cjRawArray->len;
    ObjRef rawArray = reinterpret_cast<ObjRef>(cjRawArray);
    Handle arrayHandle(Mutator::GetMutator(), rawArray);

    for (U64 idx = 0; idx < argCnt; ++idx) {
        // For enum and temp enum, skip the first element (the tag).
        // For option-like-ref enum, the first element in the fields is a placeholder, so need skip too.
#ifdef CJCJ_SELFHOST_LOADER
        const U64 fieldIdx = _CN9rt_loader15fiArgFieldIndexHmm(reinterpret_cast<Uptr>(ti), idx);
#else
        const U64 fieldIdx = ((ti->IsEnum() || ti->IsTempEnum()) && !ti->IsZeroSizedEnum()) ? idx + 1 : idx;
#endif
        TypeInfo* argType = ti->GetFieldType(fieldIdx);
        U32 offset = ti->GetFieldOffset(fieldIdx);

        obj = static_cast<MObject*>(objectHandle());
        rawArray = static_cast<MObject*>(arrayHandle());
        auto& refField = HeapSlotAt<false>(reinterpret_cast<Uptr>(rawArray) + offsetof(CJRawArray, data) + idx * sizeof(Uptr));
        ObjRef argObj = static_cast<ObjRef>(HeapAccess<>::oop_load(&(refField)));
        Uptr argAddr = reinterpret_cast<Uptr>(obj) + TYPEINFO_PTR_SIZE + offset;

        bool success = true;
        const FieldKind kind = GetFieldKind(argType);
        if (kind == FieldKind::REF) {
            obj->StoreRef(offset + TYPEINFO_PTR_SIZE, argObj);
        } else if (kind == FieldKind::STRUCT_LIKE) {
            success = SetStructField(obj, argAddr, argType, argObj);
        } else if (kind == FieldKind::PRIMITIVE) {
            success = SetPrimitiveField(obj, argAddr, argType, argObj);
        } else if (kind == FieldKind::VARRAY) {
            // HasRefField branch handled inside SetVArrayField (G-C2).
            success = SetVArrayField(obj, argAddr, argType, argObj);
        } else {
            LOG(RTLOG_FATAL, "FieldInitializer: %s type not supported", argType->GetName());
        }

        if (!success) {
            LOG(RTLOG_ERROR, "FieldInitializer: failed to set field at index %zu", idx);
        }

    }
}

ObjRef CreateEnumObject(TypeInfo* ti, MSize size)
{
    TypeInfo* enumTi = ti->GetSuperTypeInfo();
    EnumInfo* enumInfo = enumTi->GetEnumInfo();
    CHECK_DETAIL(enumInfo != nullptr, "FieldInitializer: enumInfo is nullptr");

    // For EnumKind1, the object's TypeInfo should be the constructor's TypeInfo of the enum.
    // For other enum kind, the object's TypeInfo should be the enum's TypeInfo.
    ObjRef obj = nullptr;
    if (enumInfo->IsEnumKind1()) {
        obj = ObjectManager::NewObject(ti, size, AllocType::MOVEABLE_OBJECT);
    } else {
        obj = ObjectManager::NewObject(enumTi, size, AllocType::MOVEABLE_OBJECT);
    }
    if (obj == nullptr) {
        VLOG(REPORT, "FieldInitializer: new enum object failed and throw OutOfMemoryError");
        ExceptionManager::CheckAndThrowPendingException("ObjectManager::NewObject return nullptr");
    }

    // For zero-sized enum and option-like-ref enum, the object has no tag.
    if (obj != nullptr && !ti->IsZeroSizedEnum() && !ti->IsOptionLikeRefEnum()) {
        SetEnumTag(obj, ti);
    }

    return obj;
}

void SetElementFromObject(ArrayRef array, ObjRef obj, TypeInfo* ti, U16 fieldNum)
{
    HandleMark handleMark(*Mutator::GetMutator());
    Handle arrayHandle(Mutator::GetMutator(), array);
    Handle objectHandle(Mutator::GetMutator(), obj);
    for (int idx = 0; idx < fieldNum; idx++) {
        TypeInfo* fieldTi = ti->GetFieldType(idx);
        U32 offset = ti->GetFieldOffset(idx);

        // For enum and temp enum, skip the first element (the tag).
        // For option-like-ref enum, the first element in the fields is a placeholder, so need skip too.
        if ((ti->IsEnum() || ti->IsTempEnum()) && !ti->IsZeroSizedEnum()) {
            fieldTi = ti->GetFieldType(idx + 1);
            offset = ti->GetFieldOffset(idx + 1);
        }

        BaseObject* fieldObj = FieldToAny(static_cast<MObject*>(objectHandle()), fieldTi, offset);
        array = static_cast<MArray*>(arrayHandle());

        if (fieldObj != nullptr) {
            array->SetRefElement(idx, fieldObj);
        } else {
            LOG(RTLOG_ERROR, "FieldInitializer: Failed to create field object at index %d", idx);
        }
    }
}

BaseObject* FieldToAny(ObjRef obj, TypeInfo* fieldTi, U32 offset)
{
    Uptr fieldAddr = reinterpret_cast<Uptr>(obj) + TYPEINFO_PTR_SIZE + offset;
    const FieldKind kind = GetFieldKind(fieldTi);
    if (kind == FieldKind::REF) {
        return HeapAccess<>::oop_load(&(obj->GetRefField(offset + TYPEINFO_PTR_SIZE)));
    } else if (kind == FieldKind::STRUCT_LIKE) {
        return StructLikeToAny(obj, fieldTi, fieldAddr);
    } else if (kind == FieldKind::PRIMITIVE) {
        return PrimitiveToAny(fieldTi, fieldAddr);
    } else if (kind == FieldKind::VARRAY) {
        return VArrayToAny(fieldTi, fieldAddr);
    } else {
        LOG(RTLOG_FATAL, "FieldInitializer: %s type not supported", fieldTi->GetName());
        return nullptr;
    }
}

BaseObject* StructLikeToAny(ObjRef obj, TypeInfo* fieldTi, Uptr fieldAddr)
{
    HandleMark handleMark(*Mutator::GetMutator());
    ScopedAllocBuffer valueRoots;
    void* valueSnapshot = valueRoots.CopyNativeStruct(fieldTi, fieldAddr);
    MSize fieldSize = fieldTi->GetInstanceSize();
    MSize size = MRT_ALIGN(fieldSize + TYPEINFO_PTR_SIZE, TYPEINFO_PTR_SIZE);
    BaseObject* fieldObj = ObjectManager::NewObject(fieldTi, size, AllocType::MOVEABLE_OBJECT);
    valueRoots.RefreshNativeStructs();

    if (fieldSize == 0) {
        return fieldObj;
    }

    void* tmp = malloc(fieldSize);
    if (tmp == nullptr) {
        LOG(RTLOG_ERROR, "FieldInitializer: malloc failed for struct field");
        return nullptr;
    }

    CHECK_DETAIL(memcpy_s(tmp, fieldSize, valueSnapshot, fieldSize) == EOK, "field snapshot copy failed");
    (void)obj;
    HeapAccess<>::value_copy(ValuePayload(reinterpret_cast<std::byte*>(tmp), fieldSize),
        ValuePayload(reinterpret_cast<std::byte*>(fieldObj) + TYPEINFO_PTR_SIZE, fieldSize, fieldObj, reinterpret_cast<std::byte*>(fieldObj) + TYPEINFO_PTR_SIZE));

    free(tmp);
    return fieldObj;
}

BaseObject* PrimitiveToAny(TypeInfo* fieldTi, Uptr fieldAddr)
{
    HandleMark handleMark(*Mutator::GetMutator());
    ScopedAllocBuffer valueRoots;
    void* valueSnapshot = valueRoots.CopyNativeStruct(fieldTi, fieldAddr);
    MSize size = GetBoxSize(fieldTi);
    BaseObject* fieldObj = ObjectManager::NewObject(fieldTi, size, AllocType::MOVEABLE_OBJECT);
    valueRoots.RefreshNativeStructs();
    if (fieldTi->GetInstanceSize() == 0) {
        return fieldObj;
    }
    if (memcpy_s(reinterpret_cast<void*>(reinterpret_cast<Uptr>(fieldObj) + TYPEINFO_PTR_SIZE),
                 fieldTi->GetInstanceSize(),
                 valueSnapshot,
                 fieldTi->GetInstanceSize()) != EOK) {
        LOG(RTLOG_ERROR, "FieldInitializer: memcpy_s failed for primitive field");
    }

    return fieldObj;
}

BaseObject* VArrayToAny(TypeInfo* fieldTi, Uptr fieldAddr)
{
    HandleMark handleMark(*Mutator::GetMutator());
    ScopedAllocBuffer valueRoots;
    void* valueSnapshot = valueRoots.CopyNativeStruct(fieldTi, fieldAddr);
    // An allocation is not guaranteed young;
    // ref-bearing VArray must go through WriteStruct (G-C3).
    MSize vArraySize = fieldTi->GetInstanceSize();
    MSize size = GetBoxSize(fieldTi);
    BaseObject* fieldObj = ObjectManager::NewObject(fieldTi, size, AllocType::MOVEABLE_OBJECT);
    valueRoots.RefreshNativeStructs();
    if (vArraySize == 0) {
        return fieldObj;
    }
    MAddress dst = reinterpret_cast<Uptr>(fieldObj) + TYPEINFO_PTR_SIZE;
    if (fieldTi->HasRefField()) {
        HeapAccess<>::value_copy(ValuePayload(reinterpret_cast<std::byte*>(valueSnapshot), vArraySize),
        ValuePayload(reinterpret_cast<std::byte*>(dst), vArraySize, fieldObj, reinterpret_cast<std::byte*>(dst)));
    } else if (memcpy_s(reinterpret_cast<void*>(dst), vArraySize,
                        valueSnapshot, vArraySize) != EOK) {
        LOG(RTLOG_ERROR, "FieldInitializer: memcpy_s failed for VArray field");
    }

    return fieldObj;
}

I32 GetEnumTag(ObjRef obj, TypeInfo* ti)
{
    if (obj == nullptr || ti == nullptr) {
        return 0;
    }
    EnumInfo* enumInfo = ti->GetEnumInfo();
    if (ti->IsEnumCtor()) {
        TypeInfo* super = ti->GetSuperTypeInfo();
        enumInfo = super != nullptr ? super->GetEnumInfo() : nullptr;
    }
    if (enumInfo == nullptr) {
        // The type does not carry valid enum information: keep the default tag.
        return 0;
    }

    I32 tag = 0;
    if (ti->IsZeroSizedEnum()) {
        tag = 0;
    } else if (ti->IsOptionLikeRefEnum()) {
        U32 ctorNum = enumInfo->GetNumOfEnumCtor();
        auto field = obj->LoadRef(TYPEINFO_PTR_SIZE);
        for (U32 idx = 0; idx < ctorNum; idx++) {
            TypeInfo* ctorTi = enumInfo->GetCtorTypeInfo(idx);
            if (ctorTi == nullptr) {
                continue;
            }
            if ((ctorTi->IsOptionLikeUnassociatedCtor() && field == nullptr) ||
                (!ctorTi->IsOptionLikeUnassociatedCtor() && field != nullptr)) {
                tag = static_cast<I32>(idx);
                break;
            }
        }
    } else if (enumInfo->IsEnumKind2()) {
        // EnumKind2's tag type is bool.
        tag = obj->Load<I8>(TYPEINFO_PTR_SIZE);
    } else {
        tag = obj->Load<I32>(TYPEINFO_PTR_SIZE);
    }
    return tag;
}

void SetEnumTag(ObjRef obj, TypeInfo* typeInfo)
{
    TypeInfo* enumTi = typeInfo->GetSuperTypeInfo();
    EnumInfo* enumInfo = enumTi->GetEnumInfo();
    CHECK_DETAIL(enumInfo != nullptr, "FieldInitializer: enumInfo is nullptr");
    U32 num = enumInfo->GetNumOfEnumCtor();
    for (U32 idx = 0; idx < num; idx++) {
        TypeInfo* ctorTypeInfo = enumInfo->GetCtorTypeInfo(idx);
        if (typeInfo->GetUUID() == ctorTypeInfo->GetUUID()) {
            obj->Store(TYPEINFO_PTR_SIZE, static_cast<I32>(idx));
            break;
        }
    }
}
} // namespace FieldInitializer
} // namespace MapleRuntime
