// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#ifndef MRT_EXTENSION_DATA_H
#define MRT_EXTENSION_DATA_H

#include "Common/TypeDef.h"
#include "MClass.inline.h"

namespace MapleRuntime {
union OuterTiUnion {
    using OuterTiFunc = TypeInfo* (*)(TypeInfo* childTi);
    TypeInfo* outerTypeInfo;
    OuterTiFunc outerTiFunc;
};

class ATTR_PACKED(4) ExtensionData {
#ifdef INTERPRETER_ENABLED
    friend struct ExtensionDataLayoutCheck;
#endif
public:
    bool TargetIsTypeInfo() const { return argNum == 0; }
    void* GetTargetType() const
    {
        if (argNum == 0) {
            return ti;
        }
        return tt;
    }
    TypeInfo* GetInterfaceTypeInfo(U32 argsNum = 0U, TypeInfo** args = nullptr) const;
    TypeInfo* GetFixedInterfaceTypeInfo() const { return isInterfaceTypeInfo ? interfaceTypeInfo : nullptr; }
    FuncPtr GetWhereCondFn() const { return whereCondFn; }
    FuncPtr* GetFuncTable() const
    {
        if (auto* storage = GetAlignedFuncTableAddress()) {
            return __atomic_load_n(storage, __ATOMIC_ACQUIRE);
        }
        std::lock_guard<std::mutex> lock(UnalignedFuncTableMutex());
        return funcTable;
    }
    void UpdateFuncTable(U16 ftSize, FuncPtr* newFt)
    {
        if (auto* storage = GetAlignedFuncTableAddress()) {
            __atomic_store_n(const_cast<FuncPtr**>(storage), newFt, __ATOMIC_RELEASE);
        } else {
            std::lock_guard<std::mutex> lock(UnalignedFuncTableMutex());
            funcTable = newFt;
        }
        __atomic_store_n(&funcTableSize, ftSize, __ATOMIC_RELEASE);
    }
    // A subclass can size its cache while the owner is updating the table.
    U16 GetFuncTableSize() const { return __atomic_load_n(&funcTableSize, __ATOMIC_ACQUIRE); }
    bool IsDirect() const { return __atomic_load_n(&flag, __ATOMIC_RELAXED) & 0b10000000; }
    bool IsFuncTableUpdated() const
    {
        return (__atomic_load_n(&flag, __ATOMIC_ACQUIRE) & 0b00000110) ==
               0b00000110; // "bit-1&2 is 11" means updated already
    }
    bool TryLockFuncTable()
    {
        U8 expectedFlag = __atomic_load_n(&flag, __ATOMIC_RELAXED) & 0b11111001;
        U8 lockedFlag = expectedFlag | 0b00000100;
        return __atomic_compare_exchange_n(&flag, &expectedFlag,
                                           lockedFlag,    // "bit-1&2 is 10" means funcTable is locked
                                           false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
    }
    void SetFuncTableUpdated()
    {
        U8 currentFlag = __atomic_load_n(&flag, __ATOMIC_RELAXED);
        __atomic_store_n(
            &flag, currentFlag | 0b00000110,    // "bit-1&2 is 11" means updated already
            __ATOMIC_RELEASE);
    }

    // "bit-0 is 1" means codegen has computed the outer ti.
    bool HasOuterTiFastPath() const { return (__atomic_load_n(&flag, __ATOMIC_RELAXED) & 0b1) != 0; }
    TypeInfo* GetOuterTi(TypeInfo* childTi, U64 index) const
    {
        MTableDesc* desc = childTi->GetMTableDesc();
        CHECK(desc != nullptr);
        if (!HasOuterTiFastPath()) {
            return nullptr;
        }
        if (!IsTargetHasSameSourceWith(childTi)) {
            for (auto [superTi, extension] : desc->SnapshotSupers()) {
                if (IsTargetHasSameSourceWith(superTi) && MatchesWhereCondition(superTi)) {
                    childTi = superTi;
                    break;
                }
            }
        }
        bool isConcrete = (childTi->GetTypeArgNum() == 0);
        OuterTiUnion outer;
        {
            std::lock_guard<std::recursive_mutex> lock(desc->mTableMutex);
            auto ftSize = GetFuncTableSize();
            CHECK(index < ftSize);
            auto* entries = reinterpret_cast<OuterTiUnion*>(GetFuncTable() + ftSize);
            outer = entries[index];
        }
        return isConcrete ? outer.outerTypeInfo : outer.outerTiFunc == nullptr ? nullptr : outer.outerTiFunc(childTi);
    }

    bool IsTargetHasSameSourceWith(TypeInfo *ti) const
    {
        if (TargetIsTypeInfo()) {
            return ti->GetUUID() == static_cast<TypeInfo*>(GetTargetType())->GetUUID();
        } else if (ti->IsGenericTypeInfo()) {
            return ti->GetSourceGeneric()->GetUUID() == static_cast<TypeTemplate*>(GetTargetType())->GetUUID();
        }
        return false;
    }

    bool MatchesWhereCondition(TypeInfo* type) const
    {
        if (whereCondFn == nullptr) {
            return true;
        }
        // Generic CPointer and Array metadata store their argument in the component TypeInfo.
        const bool hasComponentArg = type->IsCPointer() || type->IsArrayType();
        auto* component = type->GetComponentTypeInfo();
        auto* result = TypeTemplate::ExecuteGenericFunc(reinterpret_cast<void*>(whereCondFn),
            hasComponentArg ? 1 : type->GetTypeArgNum(), hasComponentArg ? &component : type->GetTypeArgs());
        return (reinterpret_cast<uintptr_t>(result) & 0x1) != 0;
    }

private:
    FuncPtr* const* GetAlignedFuncTableAddress() const
    {
        const auto* storage = reinterpret_cast<const char*>(this) + offsetof(ExtensionData, funcTable);
        if (reinterpret_cast<uintptr_t>(storage) % alignof(FuncPtr*) != 0) {
            return nullptr;
        }
        return reinterpret_cast<FuncPtr* const*>(storage);
    }

    // The metadata ABI permits four-byte alignment even when a pointer atomic needs eight.
    static std::mutex& UnalignedFuncTableMutex()
    {
        static std::mutex lock;
        return lock;
    }

    U32 argNum;
    U8 isInterfaceTypeInfo;
    // optimization: use 1 byte to speed up the search of mtable.
    // bit-0: codegen has computed the outer ti as the fast path.
    // bit-1&2: funcTable updated, bit-7: direct supertype.
    U8 flag;
    U16 funcTableSize;
    union {
        TypeTemplate* tt;
        TypeInfo* ti;
    };
    union {
        FuncPtr interfaceFn;
        TypeInfo* interfaceTypeInfo;
    };
    FuncPtr whereCondFn;
    FuncPtr* funcTable;
    // The OuterTiUnion array is behind funcTable in memory, the offset depends on funcTableSize.
};
} // namespace MapleRuntime
#endif // MRT_EXTENSION_DATA_H
