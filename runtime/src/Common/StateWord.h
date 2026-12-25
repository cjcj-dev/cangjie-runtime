// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#ifndef MRT_STATE_WORD_H
#define MRT_STATE_WORD_H
#include <atomic>

#include "Base/Log.h"
#include "Common/TypeDef.h"

namespace MapleRuntime {
class TypeInfo;
class ObjectState {
public:
    static constexpr uint16_t NORMAL = 0;
    static constexpr uint16_t INVISIBLE_OBJECT_BIT = 1U << 2;

    ObjectState() = default;
    explicit ObjectState(uint16_t bits) : stateBits(bits) {}
    ObjectState AtomicGetObjectState() const { return ObjectState(AtomicGetStateBits()); }

    bool IsInvisibleObject() const { return (AtomicGetStateBits() & INVISIBLE_OBJECT_BIT) != 0; }

    void SetInvisibleObject(bool invisible)
    {
        if (invisible) {
            __atomic_fetch_or(&stateBits, INVISIBLE_OBJECT_BIT, __ATOMIC_RELEASE);
        } else {
            __atomic_fetch_and(&stateBits, static_cast<uint16_t>(~INVISIBLE_OBJECT_BIT), __ATOMIC_RELEASE);
        }
    }

    uint16_t GetStateBits() const { return stateBits; }

private:
    uint16_t AtomicGetStateBits() const { return __atomic_load_n(&stateBits, __ATOMIC_ACQUIRE); }
    uint16_t stateBits = NORMAL;
};

class StateWord {
public:
    static constexpr size_t ADDRESS_BIT_COUNT = 48;
    static constexpr uint64_t ADDRESS_ALIGN_MASK = 8 - 1;

    static constexpr size_t LOW_ADDRESS_BIT_COUNT = 32;
    static constexpr uint64_t LOW_ADDRESS_SHIFT = 0;
    static constexpr uint64_t LOW_ADDRESS_MASK = (1ull << LOW_ADDRESS_BIT_COUNT) - 1;

    static constexpr size_t HIGH_ADDRESS_BIT_COUNT = 16;
    static constexpr uint64_t HIGH_ADDRESS_SHIFT = 32;
    static constexpr uint64_t HIGH_ADDRESS_MASK = (1ull << HIGH_ADDRESS_BIT_COUNT) - 1;

    TypeInfo* GetTypeInfo() const
    {
#ifdef __arm__
        uint32_t address = this->typeInfo;
#elif defined(__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
        uint64_t bits = __atomic_load_n(reinterpret_cast<const uint64_t*>(this), __ATOMIC_RELAXED);
        uintptr_t address = static_cast<uintptr_t>(bits & ((1ULL << ADDRESS_BIT_COUNT) - 1));
#else
        uintptr_t low = this->typeInfoLow32;
        uintptr_t high = this->typeInfoHigh16;
        uintptr_t address = (high << HIGH_ADDRESS_SHIFT) | low;
#endif
        return reinterpret_cast<TypeInfo*>(address);
    }

    void SetTypeInfo(TypeInfo* newTypeInfo)
    {
        uintptr_t address = reinterpret_cast<uintptr_t>(newTypeInfo);
#ifdef __arm__
        this->typeInfo = reinterpret_cast<uint32_t>(address);
#else
        this->typeInfoLow32 = (address >> LOW_ADDRESS_SHIFT) & LOW_ADDRESS_MASK;
        this->typeInfoHigh16 = (address >> HIGH_ADDRESS_SHIFT) & HIGH_ADDRESS_MASK;
#endif
    }

    // ZGC compact object headers publish klass and mark together with release.
    void InitTypeInfoAndState(TypeInfo* newTypeInfo, bool invisible = false)
    {
        // This value is private until the whole header is published below.
        const ObjectState state(static_cast<uint16_t>(ObjectState::NORMAL |
            (invisible ? ObjectState::INVISIBLE_OBJECT_BIT : 0)));
#ifdef __arm__
        const StateWord header(reinterpret_cast<uintptr_t>(newTypeInfo), state);
#else
        const uintptr_t address = reinterpret_cast<uintptr_t>(newTypeInfo);
        const StateWord header(address & LOW_ADDRESS_MASK,
                               (address >> HIGH_ADDRESS_SHIFT) & HIGH_ADDRESS_MASK, state);
#endif
        uint64_t bits;
        __builtin_memcpy(&bits, &header, sizeof(bits));
        __atomic_store_n(reinterpret_cast<uint64_t*>(this), bits, __ATOMIC_RELEASE);
    }

    bool IsValidStateWord() const { return GetTypeInfo() != nullptr; }
    StateWord GetStateWord() const
    {
#ifdef __arm__
        return StateWord(typeInfo, GetObjectState());
#else
        return StateWord(typeInfoLow32, typeInfoHigh16, GetObjectState());
#endif
    }

    ObjectState GetObjectState() const { return objectState.AtomicGetObjectState(); }
    bool IsInvisibleObject() const { return objectState.IsInvisibleObject(); }
    void SetInvisibleObject(bool invisible) { objectState.SetInvisibleObject(invisible); }

private:
#ifdef __arm__
    explicit StateWord(uint32_t typeInfoValue, ObjectState state)
        : typeInfo(typeInfoValue), padding(0), objectState(state)
    {
        (void)padding;
    }
#else
    explicit StateWord(uint32_t low32, uint16_t hi16, ObjectState state)
        : typeInfoLow32(low32), typeInfoHigh16(hi16), objectState(state)
    {}
#endif

    // for type info.
#ifdef __arm__
    uint32_t typeInfo;
    uint16_t padding;
    ObjectState objectState;
#else
    uint32_t typeInfoLow32;
    uint16_t typeInfoHigh16;
    ObjectState objectState;
#endif
};

static_assert(sizeof(StateWord) == sizeof(uint64_t), "illegal size of StateBits");
} // namespace MapleRuntime
#endif // MRT_STATE_WORD_H
