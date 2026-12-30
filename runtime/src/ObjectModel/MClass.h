// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#ifndef MRT_MCLASS_H
#define MRT_MCLASS_H

#include <climits>
#include <new>

#include <atomic>
#include <cstring>
#include <functional>
#include <mutex>
#include <thread>
#include <unordered_map>

#include "Base/AtomicSpinLock.h"
#include "Common/TypeDef.h"
#include "Interpreter/Options.h"
#include "MethodInfo.h"
#include "FieldInfo.h"
#include "Flags.h"
#include "PackageInfo.h"

// Clang targets other Linux libcs and ILP32 on x86-64 too. Use the target
// libc/ABI, and never bypass the stable reader rendezvous in a hook build.
#if defined(MRT_PAIRED_FUSED_LOOKUP_RELEASE) && defined(__linux__) && defined(__ELF__) && \
    defined(__x86_64__) && defined(__LP64__) && defined(__GLIBC__) && !defined(__ANDROID__) && \
    !defined(__OHOS__) && !defined(MRT_STABLE_HIT_TEST_HOOK) && !defined(MRT_BROKEN_STABLE_WAIT)
#define MRT_HAS_FUSED_LOOKUP_CACHE 1
#endif

namespace MapleRuntime {
#if defined(MRT_STABLE_HIT_TEST_HOOK)
extern "C" __attribute__((weak)) void MRT_TestStableMutationAttempt();
extern "C" __attribute__((weak)) void MRT_TestStableInvalidationWait(const void* desc);
inline void StableMutationTestObserveInline()
{
    if (MRT_TestStableMutationAttempt != nullptr) {
        MRT_TestStableMutationAttempt();
    }
}
inline void StableInvalidationWaitTestObserveInline(const void* desc)
{
    if (MRT_TestStableInvalidationWait != nullptr) {
        MRT_TestStableInvalidationWait(desc);
    }
}
#endif

class ExtensionData;
class BaseFile;
constexpr U8 BITS_FOR_REF = 1;
constexpr U8 REF_BIT_MASK = 1;
// for arm32: 1 << 31. for aarch64 or x86_64: 1 << 63.
constexpr ArchUInt SIGN_BIT =  (ArchUInt)1 << (sizeof(void*) * 8 - 1);
constexpr U16 INVALID_INHERIT_NUM = (1 << 15) - 1;

extern const size_t TYPEINFO_PTR_SIZE;

union MTableBitmap {
    using LargeBitmap = std::pair<U32, U8[]>;
    ArchUInt shortBitmap;
    LargeBitmap* largeBitmap;
    ArchUInt tag;

    void ForEachBit(const std::function<void(ExtensionData*)>& visitor, ExtensionData** vExtensionPtr)
    {
        bool isSmallBitmap = tag & SIGN_BIT;
        if (isSmallBitmap) {
            ArchUInt bitInfo = shortBitmap & (~SIGN_BIT);
            while (LIKELY(bitInfo != 0)) {
                if (bitInfo & 0x1) {
                    visitor(*vExtensionPtr);
                }
                bitInfo >>= 1;
                ++vExtensionPtr;
            }
        } else {
            U8* bitmaps = largeBitmap->second;
            for (U32 i = 0; i < largeBitmap->first; ++i) {
                U8 bitInfo = bitmaps[i];
                ExtensionData** byteStart = vExtensionPtr + i * sizeof(U8) * 8;
                while (LIKELY(bitInfo != 0)) {
                    U32 bitIndex = static_cast<U32>(__builtin_ctz(static_cast<unsigned int>(bitInfo)));
                    visitor(*(byteStart + bitIndex));
                    bitInfo &= static_cast<U8>(bitInfo - 1);
                }
            }
        }
    }
};

class InheritFuncTable {
public:
    InheritFuncTable() = delete;
    InheritFuncTable(const InheritFuncTable& other)
        : superExtensionData(other.superExtensionData),
          superTypeInfo(other.superTypeInfo),
          cachedTypeInfos(other.cachedTypeInfos)
    {}
    InheritFuncTable& operator=(const InheritFuncTable& other)
    {
        if (this == &other) {
            return *this;
        }
        superExtensionData = other.superExtensionData;
        superTypeInfo = other.superTypeInfo;
        cachedTypeInfos = other.cachedTypeInfos;
        return *this;
    }

    InheritFuncTable(InheritFuncTable&& other)
    {
        superExtensionData = other.superExtensionData;
        superTypeInfo = other.superTypeInfo;
        cachedTypeInfos = std::move(other.cachedTypeInfos);
        other.superExtensionData = nullptr;
        other.superTypeInfo = nullptr;
    }
    InheritFuncTable& operator=(InheritFuncTable&& other)
    {
        if (this == &other) {
            return *this;
        }
        superExtensionData = other.superExtensionData;
        superTypeInfo = other.superTypeInfo;
        cachedTypeInfos = std::move(other.cachedTypeInfos);
        other.superExtensionData = nullptr;
        other.superTypeInfo = nullptr;
        return *this;
    }
    InheritFuncTable(ExtensionData* ed, TypeInfo* super, size_t sz)
        : superExtensionData(ed), superTypeInfo(super), cachedTypeInfos(sz) {}
    ExtensionData* GetExtensionData() const { return superExtensionData; }
    TypeInfo* GetSuperTi() const { return superTypeInfo; }
    // Hold mTableMutex and retire the stable snapshot before replacing the array.
    void ResetAtomicInfoArray(size_t size) { cachedTypeInfos = AtomicTypeInfoArray(size); }
    size_t GetCachedTypeInfoSize() const { return cachedTypeInfos.Size(); }
    TypeInfo* GetCachedTypeInfo(size_t index) const { return cachedTypeInfos.Get(index); }
    void SetCachedTypeInfo(size_t index, TypeInfo* ti) { cachedTypeInfos.Set(index, ti); }
    void ClearCachedTypeInfos() { cachedTypeInfos.Clear(); }
private:
    class AtomicTypeInfoArray {
    public:
        AtomicTypeInfoArray() = default;
        void Clear() {
            for (size_t i = 0; i < cacheSize; ++i) { typeInfos[i].store(nullptr, std::memory_order_release); }
        }
        AtomicTypeInfoArray(const AtomicTypeInfoArray& other) : cacheSize(other.cacheSize)
        {
            if (cacheSize == 0) {
                typeInfos = nullptr;
                return;
            }
            typeInfos = new (std::nothrow) std::atomic<TypeInfo*>[cacheSize];
            if (UNLIKELY(typeInfos == nullptr)) {
                LOG(RTLOG_FATAL, "copy construct func table memory failed, size %zu", cacheSize);
            }
            for (size_t i = 0; i < cacheSize; ++i) {
                TypeInfo* ti = other.typeInfos[i].load(std::memory_order_relaxed);
                typeInfos[i].store(ti, std::memory_order_relaxed);
            }
        }

        AtomicTypeInfoArray& operator=(const AtomicTypeInfoArray& other)
        {
            if (this == &other) {
                return *this;
            }
            delete[] typeInfos;
            cacheSize = other.cacheSize;
            if (cacheSize == 0) {
                typeInfos = nullptr;
                return *this;
            }
            typeInfos = new (std::nothrow) std::atomic<TypeInfo*>[cacheSize];
            if (UNLIKELY(typeInfos == nullptr)) {
                LOG(RTLOG_FATAL, "copy assign func table memory failed, size %zu", cacheSize);
            }
            for (size_t i = 0; i < cacheSize; ++i) {
                TypeInfo* ti = other.typeInfos[i].load(std::memory_order_relaxed);
                typeInfos[i].store(ti, std::memory_order_relaxed);
            }
            return *this;
        }

        AtomicTypeInfoArray(AtomicTypeInfoArray&& other)
        {
            cacheSize = other.cacheSize;
            typeInfos = other.typeInfos;
            other.cacheSize = 0;
            other.typeInfos = nullptr;
        }

        AtomicTypeInfoArray& operator=(AtomicTypeInfoArray&& other)
        {
            if (this == &other) {
                return *this;
            }
            delete[] typeInfos;
            cacheSize = other.cacheSize;
            typeInfos = other.typeInfos;
            other.cacheSize = 0;
            other.typeInfos = nullptr;
            return *this;
        }

        explicit AtomicTypeInfoArray(size_t size) : cacheSize(size)
        {
            if (size == 0) {
                typeInfos = nullptr;
                return;
            }
            typeInfos = new (std::nothrow) std::atomic<TypeInfo*>[size];
            if (UNLIKELY(typeInfos == nullptr)) {
                LOG(RTLOG_FATAL, "allocation func table memory failed, cache size %zu", size);
            }
            for (size_t i = 0; i < size; ++i) {
                typeInfos[i].store(nullptr, std::memory_order_relaxed);
            }
        }

        ~AtomicTypeInfoArray()
        {
            if (typeInfos != nullptr) {
                delete[] typeInfos;
            }
        }
        size_t Size() const { return cacheSize; }
        TypeInfo* Get(size_t index) const
        {
            if (UNLIKELY(index >= cacheSize)) {
                return nullptr;
            }
            return typeInfos[index].load(std::memory_order_acquire);
        }
        void Set(size_t index, TypeInfo* ti)
        {
            if (UNLIKELY(index >= cacheSize)) {
                return;
            }
            typeInfos[index].store(ti, std::memory_order_release);
        }
    private:
        size_t cacheSize{ 0 };
        std::atomic<TypeInfo*>* typeInfos{ nullptr };
    };

    ExtensionData* superExtensionData { nullptr };
    TypeInfo* superTypeInfo { nullptr };
    // The size of this array is the same as the virtual function count in this extension data.
    AtomicTypeInfoArray cachedTypeInfos;
};
// Linux/glibc keeps every native image mapped for the life of the process
// (ElfUnloadQuiescence::RetainsNativeImages), so a TypeInfo, its interface
// tables and its generic instantiations keep one address until an explicit
// unload retires them. Stable-table hook builds must observe every stable hit
// and keep the uncached paths.
#if defined(__linux__) && defined(__GLIBC__) && !defined(__ANDROID__) && !defined(__OHOS__) && \
    !defined(MRT_STABLE_HIT_TEST_HOOK) && !defined(MRT_BROKEN_STABLE_WAIT)
#define MRT_HAS_TYPEINFO_LOOKUP_CACHE 1
#endif

class TypeInfo;
class TypeTemplate;

// Direct-mapped memo of the metadata lookups that compiled code
// reaches on every generic allocation, interface call and checked cast:
//   generic instantiation (template, args[0..2])  -> TypeInfo*
//   interface table       (receiver, interface)   -> FuncPtr*
//   method outer TI       (receiver, itf, index)  -> TypeInfo*
//   subtype test          (sub, super)            -> bool
// Each entry carries the epoch sampled before its value was computed and hits
// only while the global epoch is unchanged. Every mutation that can change one
// of these answers advances the epoch: changing the mapping of a published
// MTable (InvalidateStableTable, under the table lock), generic fast-map
// invalidation on image unload, and TypeInfoManager init/fini.
// Instantiating a generic TypeInfo is not such a mutation. No entry can depend
// on it before TypeInfo::IsSuperReady(): other threads wait for that release
// before they read its super, and its creators never fill (ConstructionScope).
// Entries hold only API results that live as long
// as their image, never pointers into map storage.
// Pair lookups share the first result for each slot in an epoch. Collisions,
// generic instantiations and method outer types use a per-thread block allocated
// on demand and released by a pthread key destructor.
class TypeInfoLookupCache final {
public:
    static constexpr U32 MAX_GENERIC_ARGS = 3;
    static constexpr U32 GENERIC_BITS = 8;
    static constexpr U32 MTABLE_BITS = 7;
    static constexpr U32 OUTER_BITS = 7;
    static constexpr U32 SUBTYPE_BITS = 7;

    struct GenericEntry {
        U64 epoch;
        TypeTemplate* tt;
        U64 argSize;
        TypeInfo* args[MAX_GENERIC_ARGS];
        TypeInfo* result;
    };
    struct MTableEntry {
        U64 epoch;
        TypeInfo* receiver;
        TypeInfo* itf;
        FuncPtr* result;
    };
    struct OuterEntry {
        U64 epoch;
        TypeInfo* receiver;
        TypeInfo* itf;
        U64 index;
        TypeInfo* result;
    };
    struct SubTypeEntry {
        U64 epoch;
        TypeInfo* sub;
        TypeInfo* super;
        U64 result;
    };
    struct Block {
        GenericEntry generic[size_t { 1 } << GENERIC_BITS];
        MTableEntry mtable[size_t { 1 } << MTABLE_BITS];
        OuterEntry outer[size_t { 1 } << OUTER_BITS];
        SubTypeEntry subtype[size_t { 1 } << SUBTYPE_BITS];
    };

    // Sampled before the lookup whose result will be filled.
    static U64 Epoch() { return epoch.load(std::memory_order_acquire); }
    // Called once the mutation is visible to readers that synchronize with it.
    static void Advance() { (void)epoch.fetch_add(1, std::memory_order_seq_cst); }

    // Lookups never allocate; a miss is nullptr (or -1
    // for subtype). `sampled` must be the Epoch() read before the source
    // lookup started; a fill with a stale epoch never hits. The compiler
    // probes only the shared slot for pairs; TypeInfo also checks overflow.
    static TypeInfo* LookupGeneric(TypeTemplate* tt, U32 argSize, TypeInfo* args[]);
    static FuncPtr* LookupMTable(TypeInfo* receiver, TypeInfo* itf);
    static TypeInfo* LookupOuter(TypeInfo* receiver, TypeInfo* itf, U64 index);
    static int LookupSubType(TypeInfo* sub, TypeInfo* super);
    static void FillGeneric(TypeTemplate* tt, U32 argSize, TypeInfo* args[], TypeInfo* result, U64 sampled);
    static void FillMTable(TypeInfo* receiver, TypeInfo* itf, FuncPtr* result, U64 sampled);
    static void FillOuter(TypeInfo* receiver, TypeInfo* itf, U64 index, TypeInfo* result, U64 sampled);
    static void FillSubType(TypeInfo* sub, TypeInfo* super, bool result, U64 sampled);

    // The same operations on an explicit block and epoch.
    static TypeInfo* FindGeneric(const Block& block, U64 current, TypeTemplate* tt, U32 argSize, TypeInfo* args[]);
    static FuncPtr* FindMTable(const Block& block, U64 current, TypeInfo* receiver, TypeInfo* itf);
    static TypeInfo* FindOuter(const Block& block, U64 current, TypeInfo* receiver, TypeInfo* itf, U64 index);
    static int FindSubType(const Block& block, U64 current, TypeInfo* sub, TypeInfo* super);
    static void StoreGeneric(Block& block, U64 sampled, TypeTemplate* tt, U32 argSize, TypeInfo* args[],
                             TypeInfo* result);
    static void StoreMTable(Block& block, U64 sampled, TypeInfo* receiver, TypeInfo* itf, FuncPtr* result);
    static void StoreOuter(Block& block, U64 sampled, TypeInfo* receiver, TypeInfo* itf, U64 index,
                           TypeInfo* result);
    static void StoreSubType(Block& block, U64 sampled, TypeInfo* sub, TypeInfo* super, bool result);

    // Marks a thread that is resolving MTable state or creating a generic
    // TypeInfo. Answers computed meanwhile can be partial (pending tables,
    // unpublished TypeInfos), so no subtype result is filled until it ends.
    class ConstructionScope final {
    public:
        ConstructionScope();
        ~ConstructionScope();
        ConstructionScope(const ConstructionScope&) = delete;
        ConstructionScope& operator=(const ConstructionScope&) = delete;
    };
    static bool InConstruction();

#if defined(MRT_TESTABLE_INTERNALS)
    enum class Path : U32 { GENERIC = 0, MTABLE, OUTER, SUBTYPE, COUNT };
    // Calling-thread count of uncached (slow-path) lookups per kind.
    static U64 SlowPathCountForTest(Path path);
    static void CountSlowPath(Path path);
#endif

private:
    static std::atomic<U64> epoch;
#if defined(MRT_HAS_TYPEINFO_LOOKUP_CACHE)
    // The default TLS model supports late dlopen but requires a resolver call
    // even on a hit. Keep the common pair probe independent of the worker.
    static constexpr U32 SHARED_BITS = 9;
    template <class Result>
    struct SharedPair {
        std::atomic<U64> stamp {0};
        std::atomic<TypeInfo*> first {nullptr};
        std::atomic<TypeInfo*> second {nullptr};
        std::atomic<Result> value {};

        Result Find(TypeInfo* a, TypeInfo* b, Result miss) const;
        bool Publish(TypeInfo* a, TypeInfo* b, Result result, U64 sampled);
    };
    static size_t SharedSlot(TypeInfo* first, TypeInfo* second);
    static SharedPair<FuncPtr*> sharedTables[1U << SHARED_BITS];
    static SharedPair<int> sharedSubTypes[1U << SHARED_BITS];
#endif
};

#if defined(MRT_TESTABLE_INTERNALS)
#define MRT_TYPEINFO_LOOKUP_SLOW_PATH(kind) \
    TypeInfoLookupCache::CountSlowPath(TypeInfoLookupCache::Path::kind)
#else
#define MRT_TYPEINFO_LOOKUP_SLOW_PATH(kind) ((void)0)
#endif

#if defined(MRT_HAS_TYPEINFO_LOOKUP_CACHE)
// Owned by MClass.cpp. Trivial initialization avoids a C++ TLS wrapper.
extern __thread TypeInfoLookupCache::Block* typeInfoLookupBlock MRT_TLS_INITIAL_EXEC;
#endif

namespace TypeInfoLookupDetail {
inline bool EpochMatches(U64 entryEpoch, U64 current)
{
#if defined(MRT_BROKEN_TYPEINFO_CACHE_EPOCH)
    // Test-only fault injection: accept an entry from any epoch.
    (void)current;
    return entryEpoch != 0;
#else
    return entryEpoch == current;
#endif
}

constexpr U64 MIX_A = 0x9E3779B97F4A7C15ULL;
constexpr U64 MIX_B = 0xC2B2AE3D27D4EB4FULL;
constexpr U64 MIX_C = 0x165667B19E3779F9ULL;
constexpr U64 MIX_D = 0x27D4EB2F165667C5ULL;

inline U64 Bits(const void* pointer) { return static_cast<U64>(reinterpret_cast<uintptr_t>(pointer)); }

// Multiplication carries every key bit into the top bits used as the slot.
template <U32 BITS>
inline size_t Slot(U64 mixed)
{
    return static_cast<size_t>(mixed >> (64 - BITS));
}

inline U64 PairMix(const TypeInfo* first, const TypeInfo* second, U64 extra)
{
    return Bits(first) * MIX_A ^ Bits(second) * MIX_B ^ extra * MIX_C;
}

inline size_t GenericSlot(const TypeTemplate* tt, U32 argSize, TypeInfo* const key[])
{
    const U64 mixed = (Bits(tt) + argSize) * MIX_A ^ Bits(key[0]) * MIX_B ^ Bits(key[1]) * MIX_C ^
        Bits(key[2]) * MIX_D;
    return Slot<TypeInfoLookupCache::GENERIC_BITS>(mixed);
}

// Arguments past argSize are compared as nullptr, so one fixed-width compare
// covers 0..MAX_GENERIC_ARGS arguments without reading past the caller array.
inline bool GenericKey(U32 argSize, TypeInfo* args[], TypeInfo* key[])
{
    if (argSize > TypeInfoLookupCache::MAX_GENERIC_ARGS) {
        return false;
    }
    for (U32 idx = 0; idx < TypeInfoLookupCache::MAX_GENERIC_ARGS; ++idx) {
        key[idx] = idx < argSize ? args[idx] : nullptr;
    }
    return true;
}
} // namespace TypeInfoLookupDetail

inline TypeInfo* TypeInfoLookupCache::FindGeneric(const Block& block, U64 current, TypeTemplate* tt, U32 argSize,
                                                  TypeInfo* args[])
{
    TypeInfo* key[MAX_GENERIC_ARGS];
    if (!TypeInfoLookupDetail::GenericKey(argSize, args, key)) {
        return nullptr;
    }
    const GenericEntry& entry = block.generic[TypeInfoLookupDetail::GenericSlot(tt, argSize, key)];
    if (TypeInfoLookupDetail::EpochMatches(entry.epoch, current) && entry.tt == tt && entry.argSize == argSize &&
        entry.args[0] == key[0] && entry.args[1] == key[1] && entry.args[2] == key[2]) {
        return entry.result;
    }
    return nullptr;
}

inline FuncPtr* TypeInfoLookupCache::FindMTable(const Block& block, U64 current, TypeInfo* receiver, TypeInfo* itf)
{
    const MTableEntry& entry =
        block.mtable[TypeInfoLookupDetail::Slot<MTABLE_BITS>(TypeInfoLookupDetail::PairMix(receiver, itf, 0))];
    if (TypeInfoLookupDetail::EpochMatches(entry.epoch, current) && entry.receiver == receiver && entry.itf == itf) {
        return entry.result;
    }
    return nullptr;
}

inline TypeInfo* TypeInfoLookupCache::FindOuter(const Block& block, U64 current, TypeInfo* receiver, TypeInfo* itf,
                                                U64 index)
{
    const OuterEntry& entry =
        block.outer[TypeInfoLookupDetail::Slot<OUTER_BITS>(TypeInfoLookupDetail::PairMix(receiver, itf, index + 1))];
    if (TypeInfoLookupDetail::EpochMatches(entry.epoch, current) && entry.receiver == receiver && entry.itf == itf &&
        entry.index == index) {
        return entry.result;
    }
    return nullptr;
}

inline int TypeInfoLookupCache::FindSubType(const Block& block, U64 current, TypeInfo* sub, TypeInfo* super)
{
    const SubTypeEntry& entry =
        block.subtype[TypeInfoLookupDetail::Slot<SUBTYPE_BITS>(TypeInfoLookupDetail::PairMix(sub, super, 0))];
    if (TypeInfoLookupDetail::EpochMatches(entry.epoch, current) && entry.sub == sub && entry.super == super) {
        return entry.result != 0 ? 1 : 0;
    }
    return -1;
}

#if defined(MRT_HAS_TYPEINFO_LOOKUP_CACHE)
inline size_t TypeInfoLookupCache::SharedSlot(TypeInfo* first, TypeInfo* second)
{
    // One scaled add and a 32-bit Fibonacci hash. Both full addresses are
    // compared on a hit, including for equal offsets in different images.
    const U32 key = static_cast<U32>(TypeInfoLookupDetail::Bits(first) + 2 * TypeInfoLookupDetail::Bits(second));
    return (key * 0x9E3779B9U) >> (32 - SHARED_BITS);
}

template <class Result>
inline Result TypeInfoLookupCache::SharedPair<Result>::Find(TypeInfo* a, TypeInfo* b, Result miss) const
{
    const U64 published = stamp.load(std::memory_order_acquire);
    if (!TypeInfoLookupDetail::EpochMatches(published, Epoch()) ||
        first.load(std::memory_order_relaxed) != a || second.load(std::memory_order_relaxed) != b) {
        return miss;
    }
    const Result result = value.load(std::memory_order_relaxed);
    // Seeing any field from a replacement synchronizes with its release
    // fence, so the final stamp check must see the claim or a newer epoch.
    std::atomic_thread_fence(std::memory_order_acquire);
    return stamp.load(std::memory_order_relaxed) == published ? result : miss;
}

inline TypeInfo* TypeInfoLookupCache::LookupGeneric(TypeTemplate* tt, U32 argSize, TypeInfo* args[])
{
    const Block* block = typeInfoLookupBlock;
    return LIKELY(block != nullptr) ? FindGeneric(*block, Epoch(), tt, argSize, args) : nullptr;
}

inline FuncPtr* TypeInfoLookupCache::LookupMTable(TypeInfo* receiver, TypeInfo* itf)
{
    return sharedTables[SharedSlot(receiver, itf)].Find(receiver, itf, nullptr);
}

inline TypeInfo* TypeInfoLookupCache::LookupOuter(TypeInfo* receiver, TypeInfo* itf, U64 index)
{
    const Block* block = typeInfoLookupBlock;
    return LIKELY(block != nullptr) ? FindOuter(*block, Epoch(), receiver, itf, index) : nullptr;
}

inline int TypeInfoLookupCache::LookupSubType(TypeInfo* sub, TypeInfo* super)
{
    return sharedSubTypes[SharedSlot(sub, super)].Find(sub, super, -1);
}
#else
inline TypeInfo* TypeInfoLookupCache::LookupGeneric(TypeTemplate*, U32, TypeInfo*[]) { return nullptr; }
inline FuncPtr* TypeInfoLookupCache::LookupMTable(TypeInfo*, TypeInfo*) { return nullptr; }
inline TypeInfo* TypeInfoLookupCache::LookupOuter(TypeInfo*, TypeInfo*, U64) { return nullptr; }
inline int TypeInfoLookupCache::LookupSubType(TypeInfo*, TypeInfo*) { return -1; }
#endif


struct MTableDesc {
    using StableTable = std::unordered_map<U32, const InheritFuncTable*>;

    // Stable-snapshot readers announce themselves on one of these stripes
    // before loading stableTable, and InvalidateStableTable() waits until every
    // stripe has drained once after detaching the snapshot. A single per-table
    // counter put all threads reading the same hot table on one cache line.
    // The stripes are shared by all tables, so a writer may also wait for
    // unrelated readers; a guard only spans one snapshot lookup and no table is
    // ever invalidated while the same thread holds a guard.
    struct alignas(64) StableReaderStripe {
        std::atomic<U32> readers { 0 };
    };
    static constexpr U32 STABLE_READER_STRIPE_BITS = 6;
    static constexpr size_t STABLE_READER_STRIPES = size_t { 1 } << STABLE_READER_STRIPE_BITS;
    static StableReaderStripe stableReaderStripes[STABLE_READER_STRIPES];
    // Keyed by the guard's stack address: no thread-local access, and different
    // threads (or cjthread stacks) spread across stripes. Inc and dec of one
    // guard always use the stripe it recorded.
    static StableReaderStripe& StableReaderStripeFor(const void* guard)
    {
        const U64 key = static_cast<U64>(reinterpret_cast<uintptr_t>(guard)) >> 12;
        return stableReaderStripes[(key * 0x9E3779B97F4A7C15ULL) >> (64 - STABLE_READER_STRIPE_BITS)];
    }

    class StableReadGuard {
    public:
        explicit StableReadGuard(const MTableDesc& owner) : stripe(StableReaderStripeFor(this))
        {
            stripe.readers.fetch_add(1, std::memory_order_seq_cst);
            table = owner.stableTable.load(std::memory_order_seq_cst);
            if (table == nullptr) {
                stripe.readers.fetch_sub(1, std::memory_order_seq_cst);
            }
        }
        StableReadGuard(const StableReadGuard&) = delete;
        StableReadGuard& operator=(const StableReadGuard&) = delete;
        ~StableReadGuard()
        {
            if (table != nullptr) {
                stripe.readers.fetch_sub(1, std::memory_order_seq_cst);
            }
        }
        StableTable* Get() const { return table; }

    private:
        StableReaderStripe& stripe;
        StableTable* table { nullptr };
    };

    std::unordered_map<U32, InheritFuncTable> mTable;
    MTableBitmap mTableBitmap;
    std::recursive_mutex mTableMutex;
    std::atomic<bool> pending { false };
    // Snapshot metadata identities before invoking callbacks that can initialize other types.
    std::vector<std::pair<TypeInfo*, ExtensionData*>> SnapshotSupers();
    std::atomic<bool> needsResolveInner { true };
    std::atomic<bool> needsResolveOuter { true };
    // Published after both resolution passes. Ordinary table updates first
    // detach the snapshot and wait for StableReadGuard users before replacing
    // mutable cache/function-table storage. Unload uses the same retirement
    // rule after ElfUnloadQuiescence has drained readers.
    std::atomic<StableTable*> stableTable { nullptr };
    std::atomic<U64> tablePublication { 0 };
#if defined(MRT_HAS_FUSED_LOOKUP_CACHE)
    // Retiring a snapshot invalidates values sampled from it. The generation
    // cannot drain a reader that has already accepted a hit. Cache hits are
    // allowed only in the paired configuration where ReadScope is trivial:
    // exact native images are retained before publication and registered TIs
    // keep their backing arena. Snapshot storage still waits for its stripe
    // readers. Platforms that can unmap use only the old path: a State writer
    // bit closes admission, slots and counted readers drain before purge, and
    // reopening uses a release RMW. The slot reader's seq_cst State load or
    // the counted reader's acquire CAS observes that reopen (or its release
    // sequence). This handoff does not use the generation.
    static std::atomic<U64> stableGeneration;
    static U64 LoadStableGeneration() { return stableGeneration.load(std::memory_order_acquire); }
    static void AdvanceStableGeneration() { (void)stableGeneration.fetch_add(1, std::memory_order_seq_cst); }
#endif
    explicit MTableDesc(ArchUInt bitmap_);
    MTableDesc() = delete;
    bool IsFullyHandled() const { return !NeedResolveInner() && !NeedResolveOuter(); };
    inline bool NeedResolveInner() const { return needsResolveInner.load(std::memory_order_acquire); }
    inline bool NeedResolveOuter() const { return needsResolveOuter.load(std::memory_order_acquire); }
    inline void MarkInnerResolved() { needsResolveInner.store(false, std::memory_order_release); }
    inline void MarkOuterResolved() { needsResolveOuter.store(false, std::memory_order_release); }
    ~MTableDesc()
    {
        InvalidateStableTable();
    }
    void PublishStableTable();
    // Resizing an entry's outer-type cache replaces snapshot storage but keeps
    // every interface -> extension mapping, so no lookup result changes.
    enum class TableChange { MAPPING, OUTER_CACHE_STORAGE };
    void InvalidateStableTable(TableChange change = TableChange::MAPPING)
    {
        tablePublication.store(0, std::memory_order_release);
        auto* old = stableTable.exchange(nullptr, std::memory_order_seq_cst);
#if defined(MRT_HAS_FUSED_LOOKUP_CACHE)
        // Retire every generation-tagged result derived from a snapshot (of
        // any table) loaded before this point. Ordered after the exchange, so a
        // reader whose acquire load of the generation observes this advance
        // also observes the detached table and cannot read `old`.
        //
        // This must precede the lookup epoch advance below. A reader
        // samples the lookup epoch before probing the fused cache and tags
        // any subsequent fill with that sample; if it observes the new epoch it
        // also observes this generation and cannot hit a fused entry for `old`,
        // and a fill tagged with the old epoch is stale once the advance lands.
        if (old != nullptr) {
            AdvanceStableGeneration();
        }
#endif
        // Callers mutate the table under mTableMutex right after this call.
        // Retire every lookup result filled from `old` and every
        // subtype answer read from a fully handled table before the mutation.
        // A table that is neither published nor fully handled has no cached
        // dependants: lookups first resolve it fully under the same lock.
        if (change == TableChange::MAPPING && (old != nullptr || IsFullyHandled())) {
            TypeInfoLookupCache::Advance();
        }
        if (old == nullptr) {
            return;
        }
#if defined(MRT_STABLE_HIT_TEST_HOOK)
        // The test rendezvous is after snapshot detachment and immediately
        // before the reader-quiescence wait.  It therefore proves that this
        // exact descriptor has a retired table and that the writer reached
        // the safety point, rather than merely having been scheduled.
        StableInvalidationWaitTestObserveInline(this);
#endif
#if !defined(MRT_BROKEN_STABLE_WAIT)
        // A reader that loaded `old` incremented its stripe before that load,
        // so the increment precedes the exchange above in the seq_cst order;
        // a stripe seen at zero afterwards has no such reader left.
        for (auto& stripe : stableReaderStripes) {
            while (stripe.readers.load(std::memory_order_seq_cst) != 0) {
                std::this_thread::yield();
            }
        }
#endif
        delete old;
    }
};

typedef TypeInfo* (*GenericFunc)(TypeInfo**);
struct ShortGCTib {
    ArchUInt bitmap; // lower 63 bits are valid, each bit indicates 8-byte width, 1:ref, 0:no-ref

    template<typename Visitor>
    void ForEachBitmapWord(MAddress fieldAddr, const Visitor& visitor) const
    {
        ArchUInt gcInfo = bitmap & (~SIGN_BIT);
        while (LIKELY(gcInfo != 0)) {
            U32 bitIndex = static_cast<U32>(__builtin_ctzll(static_cast<unsigned long long>(gcInfo)));
            visitor(HeapSlotAt<>(fieldAddr + bitIndex * sizeof(HeapSlot<>)));
            gcInfo &= gcInfo - 1;
        }
    }
    template<typename Visitor>
    void ForEachBitmapWordInRange(MAddress baseAddr, const Visitor& visitor, MAddress rangeStart,
                                  MAddress rangeEnd) const
    {
        ArchUInt gcInfo = bitmap & (~SIGN_BIT);
        const size_t startPos = (rangeStart - baseAddr) / sizeof(RefField<>);
        if (startPos >= sizeof(gcInfo) * CHAR_BIT) { return; }
        gcInfo >>= startPos;

        MAddress fieldAddr = rangeStart;
        while (LIKELY(gcInfo != 0)) {
            if (fieldAddr >= rangeEnd) {
                return;
            }
            if (gcInfo & REF_BIT_MASK) {
                visitor(HeapSlotAt<>(fieldAddr));
            }
            gcInfo >>= BITS_FOR_REF;
            fieldAddr += sizeof(RefField<>);
        }
    }
};

struct StdGCTib {
    static constexpr U32 BITS_PER_BYTE = 8;
    static constexpr U32 REFS_PER_BIT_WORD = ((sizeof(U8) * BITS_PER_BYTE) / BITS_FOR_REF);
    // Number of bitmap words.
    U32 nBitmapWords;

    // An array of bitmap words. Length is `nBitmapWords`.
    U8 bitmapWords[];

    template<typename Visitor>
    void VisitRefField(U8& bitmapWord, MAddress& fieldAddr, const Visitor& visitor) const
    {
        U8 wordBits = bitmapWord & REF_BIT_MASK;
        if (wordBits != 0) {
            visitor(HeapSlotAt<>(fieldAddr));
        }
        // go next ref word.
        bitmapWord >>= BITS_FOR_REF;
        fieldAddr += sizeof(RefField<>);
    }
    template<typename Visitor>
    void VisitAllField(U8 &bitmapWord, MAddress &fieldAddr, const Visitor& visitor) const
    {
        visitor(HeapSlotAt<>(fieldAddr));

        // go next ref word.
        bitmapWord >>= BITS_FOR_REF;
        fieldAddr += sizeof(RefField<>);
    }
    template<typename Visitor>
    void ForEachBitmapWord(MAddress contentAddr, const Visitor& visitor) const
    {
        const U8* bitmaps = bitmapWords;
        MAddress baseAddr = contentAddr;
        U32 i = 0;
        constexpr U32 bitmapWordsPerBatch = sizeof(ArchUInt);
        constexpr U32 refsPerBatch = bitmapWordsPerBatch * REFS_PER_BIT_WORD;
        for (; i + bitmapWordsPerBatch <= nBitmapWords; i += bitmapWordsPerBatch) {
            ArchUInt bitmapBatch;
            std::memcpy(&bitmapBatch, bitmaps + i, sizeof(bitmapBatch));
            if (LIKELY(bitmapBatch == 0)) {
                baseAddr += sizeof(RefField<>) * refsPerBatch;
                continue;
            }
            for (U32 j = 0; j < bitmapWordsPerBatch; ++j) {
                U8 bitmapWord = bitmaps[i + j];
                MAddress wordBaseAddr = baseAddr + sizeof(RefField<>) * j * REFS_PER_BIT_WORD;
                while (LIKELY(bitmapWord != 0)) {
                    U32 bitIndex = static_cast<U32>(__builtin_ctz(static_cast<unsigned int>(bitmapWord)));
                    visitor(HeapSlotAt<>(wordBaseAddr + bitIndex * sizeof(HeapSlot<>)));
                    bitmapWord &= static_cast<U8>(bitmapWord - 1);
                }
            }
            baseAddr += sizeof(RefField<>) * refsPerBatch;
        }
        for (; i < nBitmapWords; ++i) {
            U8 bitmapWord = bitmaps[i];
            while (LIKELY(bitmapWord != 0)) {
                U32 bitIndex = static_cast<U32>(__builtin_ctz(static_cast<unsigned int>(bitmapWord)));
                visitor(HeapSlotAt<>(baseAddr + bitIndex * sizeof(HeapSlot<>)));
                bitmapWord &= static_cast<U8>(bitmapWord - 1);
            }
            baseAddr += sizeof(RefField<>) * REFS_PER_BIT_WORD;
        }
    }
    template<typename Visitor>
    void ForEachBitmapWordInRange(MAddress contentAddr, const Visitor& visitor, MAddress rangeStart,
                                  MAddress rangeEnd) const
    {
        const U8* bitmaps = bitmapWords;
        size_t mapWordSize = (sizeof(RefField<>) * REFS_PER_BIT_WORD);
        U32 startIndex = (rangeStart - contentAddr) / mapWordSize;
        // start address of fields.
        MAddress baseAddr = startIndex * mapWordSize + contentAddr;
        // for each bitmap word.
        for (U32 i = startIndex; i < nBitmapWords && baseAddr < rangeEnd; ++i) {
            U8 bitmapWord = bitmaps[i];
            MAddress fieldAddr = baseAddr;
            // Make sure each fieldAddr visited is no less then rangeStart addr
            if (i == startIndex && bitmapWord != 0) {
                bitmapWord >>= ((rangeStart - baseAddr) / sizeof(RefField<>));
                fieldAddr = rangeStart;
            }
            // for each bit in bitmap.
            while (LIKELY(bitmapWord != 0)) {
                if (fieldAddr >= rangeEnd) {
                    return;
                }
                VisitRefField(bitmapWord, fieldAddr, visitor);
            }

            // go next bitmap word.
            baseAddr += (sizeof(RefField<>) * REFS_PER_BIT_WORD);
        }
    }
};

union GCTib {
    ArchUInt tag;           // 1: bitmap, 0: gctib
    ShortGCTib bitmap; // each bit indicates 8-byte width, 1:ref, 0:no-ref
    StdGCTib* gctib;   // valid only when highest bit is 0.

    bool IsGCTibWord() const
    {
#ifdef __arm__
        // arm32 only use gctib pointer.
        return false;
#else
        return static_cast<bool>(tag & SIGN_BIT); // 63: Use 64-bit sign bit as flag.
#endif
    }

    template<typename Visitor>
    void ForEachBitmapWord(MAddress contentAddr, const Visitor& visitor) const
    {
        if (IsGCTibWord()) {
            bitmap.ForEachBitmapWord(contentAddr, visitor);
        } else {
            CHECK_DETAIL(gctib != nullptr, "GCTib::ForEachBitmapWord: null StdGCTib for contentAddr %#zx",
                         static_cast<size_t>(contentAddr));
            gctib->ForEachBitmapWord(contentAddr, visitor);
        }
    }

    // STACK_ROOTS_STAY_PLAIN: a non-heap destination (static/global storage) is a *root*,
    // not a heap field. StaticRootTable registers those words as RootSlot and
    // Plain root visitors heal them with StorePlain, so a coloured write there is
    // both pointless (the next root enumeration overwrites it plain) and hazardous (relroroot:
    // static slots can sit on RELRO read-only pages where lock cmpxchg faults).
    // Yielding RootSlot makes the coloured spelling not compile: RootSlot has no
    // CompareExchange / StoreColoured / GetFieldValue, and StorePlain only accepts zaddress.
    // The bitmap walk itself is unchanged -- this only re-types what it hands out.
    template<typename Visitor>
    void ForEachRootSlot(MAddress contentAddr, const Visitor& visitor) const
    {
        ForEachBitmapWord(contentAddr, [&visitor](HeapSlot<>& word) {
            visitor(RootSlotAt(reinterpret_cast<void*>(&word)));
        });
    }

    template<typename Visitor>
    void ForEachBitmapWordInRange(MAddress contentAddr, const Visitor& visitor, MAddress rangeStart,
                                  MAddress rangeEnd) const
    {
#ifdef __arm__
        rangeStart = ((rangeStart + 3) & (~3)); // 3: upper aligned to 4
#else
        rangeStart = ((rangeStart + 7) & (~7)); // 7: upper aligned to 8
#endif
        if (rangeStart >= rangeEnd) {
            return;
        }
        if (IsGCTibWord()) {
            bitmap.ForEachBitmapWordInRange(contentAddr, visitor, rangeStart, rangeEnd);
        } else {
            CHECK_DETAIL(gctib != nullptr, "GCTib::ForEachBitmapWordInRange: null StdGCTib for contentAddr %#zx",
                         static_cast<size_t>(contentAddr));
            gctib->ForEachBitmapWordInRange(contentAddr, visitor, rangeStart, rangeEnd);
        }
    }
};

struct FieldNames {
    I64 fieldNameOffset[0];
};

class ReflectInfo {
public:
    inline U32 GetModifier() const { return modifier; }
    char* GetFieldName(U32 idx) const;
    FieldNames* GetFieldNames() { return fieldNamesOffset.GetDataRef(); }
    void SetFieldNames(FieldNames* fieldNames);
    void SetInstanceMethodInfo(U32 idx, MethodInfo* methodInfo);
    void SetStaticMethodInfo(U32 idx, MethodInfo* methodInfo);

    inline U32 GetNumOfInstanceFieldInfos() const { return instanceFieldInfoCnt; }
    inline U32 GetNumOfStaticFieldInfos() const { return staticFieldInfoCnt; }
    inline U32 GetNumOfInstanceMethodInfos() const { return instanceMethodCnt; }
    inline U32 GetNumOfStaticMethodInfos() const { return staticMethodCnt; }

    InstanceFieldInfo* GetInstanceFieldInfo(U32 index);
    StaticFieldInfo* GetStaticFieldInfo(U32 index);
    MethodInfo* GetInstanceMethodInfo(U32 index) const;
    MethodInfo* GetStaticMethodInfo(U32 index);
    void* GetDeclaringGenericTypeInfo() { return genericTypeInfo; }

    void SetDeclaringGenericTypeInfo(GenericTypeInfo* ti) { genericTypeInfo = ti; }

    void* GetAnnotations(TypeInfo* arrayTi);
    U8 GetReflectVersion() const;
private:
    Uptr GetBaseAddr() const { return reinterpret_cast<Uptr>(base); }
    DataRefOffset64<FieldNames> fieldNamesOffset;
    U32 modifier;
    U16 instanceFieldInfoCnt;
    U16 staticFieldInfoCnt;
    U32 instanceMethodCnt;
    U32 staticMethodCnt;
    Uptr annotationMethod;
    void* genericTypeInfo;
    Uptr base[0];
};

class EnumCtorInfo {
    friend struct RtLoaderLayoutCheck;
public:
    const char* GetName() { return name.GetDataRef(); }
    FuncPtr* GetCtorFn() const { return enumCtorFn; }
    TypeInfo* GetTypeInfo() const { return typeInfo; }

    void SetName(const char* pName);
    void SetTypeInfo(TypeInfo* ti) { typeInfo = ti; }
private:
    DataRefOffset64<char> name;
    union {
        FuncPtr* enumCtorFn;
        TypeInfo* typeInfo;
    };
};

struct EnumDebugInfo {
    DataRefOffset64<EnumCtorInfo> enumCtorInfos;
    U32 modifier;
    U32 enumCtorInfoCnt;

    void SetParsed() { modifier |= MODIFIER_ENUM_PARSED; }
    EnumCtorInfo* GetEnumCtor(U32 idx) const;
    void SetEnumCtors(void* ctors);
};

class EnumInfo {
    friend struct RtLoaderLayoutCheck;
public:
    inline U32 GetModifier() const { return enumDebugInfo.modifier; }
    inline U32 GetNumOfEnumCtor() const { return enumDebugInfo.enumCtorInfoCnt; }
    inline U32 GetNumOfInstanceMethodInfos() const { return instanceMethodCnt; }
    inline U32 GetNumOfStaticMethodInfos() const { return staticMethodCnt; }
    EnumCtorInfo* GetEnumCtor(U32 idx) const;
    TypeInfo* GetCtorTypeInfo(U32 idx) const;
    void* GetAnnotations(TypeInfo* arrayTi);
    void* GetCtorAnnotations(U32 idx, TypeInfo* arrayTi);
    MethodInfo* GetInstanceMethodInfo(U32 index) const;
    MethodInfo* GetStaticMethodInfo(U32 index);
    Uptr GetCtorAnnotationMethod(U32 index) const;
    void SetInstanceMethodInfo(U32 idx, MethodInfo* methodInfo);
    void SetStaticMethodInfo(U32 idx, MethodInfo* methodInfo);

    void SetCtorInfoNum(U32 num) { enumDebugInfo.enumCtorInfoCnt = num; }
    void SetParsed() { enumDebugInfo.modifier |= MODIFIER_ENUM_PARSED; }
    bool IsParsed() const { return (enumDebugInfo.modifier & MODIFIER_ENUM_PARSED) != 0; }
    bool IsEnumKind0() const { return (enumDebugInfo.modifier & MODIFIER_ENUM_KIND0) != 0; }
    bool IsEnumKind1() const { return (enumDebugInfo.modifier & MODIFIER_ENUM_KIND1) != 0; }
    bool IsEnumKind2() const { return (enumDebugInfo.modifier & MODIFIER_ENUM_KIND2) != 0; }
    bool IsEnumCtor() const { return (enumDebugInfo.modifier & MODIFIER_ENUM_CTOR) != 0; }
    EnumDebugInfo* GetEnumDebugInfo() { return &enumDebugInfo; }
    void* GetDeclaringGenericTypeInfo() { return genericTypeInfo; }
    void SetDeclaringGenericTypeInfo(GenericTypeInfo* ti) { genericTypeInfo = ti; }
    U8 GetReflectVersion() const;
private:
    Uptr GetBaseAddr() const { return reinterpret_cast<Uptr>(base); }
    EnumDebugInfo enumDebugInfo;
    U32 instanceMethodCnt;
    U32 staticMethodCnt;
    Uptr annotationMethod;
    void* genericTypeInfo;
    Uptr base[0];
};

class TypeTemplate {
    friend struct RtLoaderLayoutCheck;
public:
    inline bool IsRawArray() const;
    inline bool IsVArray() const;
    inline bool IsArrayType() const;
    inline bool IsWeakRefType() const;
    inline bool IsObjectType() const;
    inline bool IsPrimitiveType() const;
    inline bool IsInterface() const;
    inline bool IsClass() const;
    inline bool IsStruct() const;
    inline bool IsNothing() const;
    inline bool IsTuple() const;
    inline bool IsEnum() const;
    inline bool IsTempEnum() const;
    inline bool IsCString() const;
    inline bool IsCPointer() const;
    inline bool IsCFunc() const;
    inline bool IsFunc() const;
    inline bool IsRef() const;
    inline bool HasRefField() const;
    inline bool HasFinalizer() const;
    inline bool HasExtPart() const;
    inline const char* GetName() const;
    inline I8 GetType() const { return type; }
    inline I8 GetFlag() const { return flag; }
    inline U16 GetFieldNum() const { return fieldNum; }
    inline U16 GetTypeArgNum() const { return typeArgsNum; }
    inline U16 GetValidInheritNum() const { return validInheritNum; }
    inline ExtensionData** GetvExtensionDataStart() const { return vExtensionDataStart; }
    inline U16 GetUUID() const { return uuid.load(); }
    inline void SetUUID(U16 id);
    inline EnumInfo* GetEnumInfo();
    inline EnumDebugInfo* GetEnumDebugInfo();
    inline bool ReflectInfoIsNull() const;
    bool ReflectIsEnable() const;
    bool IsEnumCtor() const;

    CString GetTypeInfoName(U32 argSize, TypeInfo* args[]);
    ReflectInfo* GetReflectInfo() const { return reflectInfo; }
    TypeInfo* GetFieldType(U16 fieldIdx, U32 argSize, TypeInfo* args[]);
    TypeInfo* GetSuperTypeInfo(U32 argSize, TypeInfo* args[]);
    FuncRef GetFinalizeMethod() const { return finalizerMethod; }
    static void* ExecuteGenericFunc(void* genericFunc, U32 argSize, TypeInfo* args[]);
private:
    GenericFunc GetFieldGenericFunc(U16 idx) const { return fieldFns[idx]; }
    GenericFunc GetSuperGenericFunc() const { return superFn; }
    TypeTemplate() = delete;
    ~TypeTemplate() = delete;
    const char* name;
    I8 type;
    I8 flag; // hasRefField, hasFinalize, future, mutex, monitor, waitQueue, reflection, use 0-6 bit
    U16 fieldNum;
    U16 typeArgsNum;
    // The member does not exist in the IR, use the alignment bits to record the UUID in runtime.
    std::atomic<U16> uuid;
    const GenericFunc* fieldFns;
    const GenericFunc superFn;
    FuncRef finalizerMethod;
    // This union stores different type information based on the type:
    // - For non-enum types: uses reflectInfo
    // - For enum types with reflection enabled: uses enumInfo
    // - For enum types with reflection disabled: uses enumDebugInfo
    union {
        ReflectInfo* reflectInfo;
        EnumInfo* enumInfo;
        EnumDebugInfo* enumDebugInfo;
    };
    ExtensionData **vExtensionDataStart;
    U16 validInheritNum;
};

// Class is a generalization of type information
//
// The alignment here is not cosmetic: the collector treats a tip whose low three
// bits are set as not-a-TypeInfo (StateWord::ADDRESS_ALIGN_MASK), softly at
// the colored-slot remapping path and fatally at Mutator.cpp:597 and :754. Declaring
// 4 while requiring 8 is what let TypeInfoManager's arena hand out addresses the
// collector then rejected. Raising 4 -> 8 costs nothing in layout: sizeof stays
// 96 (already a multiple of 8) and every field offset is unchanged, because
// offsets come from __packed__ and not from __aligned__.
//
// This must stay in step with TYPE_INFO_ATTRS in include/Interpreter/RuntimeTypes.h;
// MClass.cpp's TypeInfoLayoutCheck now asserts that, which it previously did not.
#ifdef __arm__
class TypeInfo {
#else
class ATTR_PACKED(8) TypeInfo {
#endif
    friend class TypeInfoManager;
    friend struct TypeInfoLayoutCheck;
public:
    // property/field query
    inline GCTib GetGCTib() const;
    inline MSize GetInstanceSize() const;     // for instance class, in Bytes
    inline MSize GetComponentSize() const;    // for array class, in Bytes

    // Type category query
    inline bool IsObjectType() const;
    inline bool IsRawArray() const;
    inline bool IsVArray() const;
    inline bool IsWeakRefType() const;
    inline bool IsFinalReferenceType() const;
    inline bool IsReferenceType() const;
    inline bool IsForeignType() const;
    inline bool IsExportedType() const;
    inline bool IsArrayType() const;
    inline bool IsStructType() const;
    inline bool IsPrimitiveType() const;
    inline bool IsVaildType() const;
    inline bool IsInterface() const;
    inline bool IsClass() const;
    inline bool IsSyncClass() const;
    inline bool IsStruct() const;
    inline bool IsNothing() const;
    inline bool IsUnit() const;
    inline bool IsBool() const;
    inline bool IsTuple() const;
    inline bool IsEnum() const;
    inline bool IsTempEnum() const;
    inline bool IsCString() const;
    inline bool IsCPointer() const;
    inline bool IsFunc() const;
    inline bool IsFloat16() const;
    inline bool IsFloat32() const;
    inline bool IsFloat64() const;
    inline bool IsCFunc() const;
    inline bool IsRef() const;
    inline bool IsUnknownSize() const; // mark structs with unknown compile-time size
    inline bool IsGenericTypeInfo() const; // mark generic instantiation TypeInfo
    inline bool IsGeneric() const; // mark a type of GenericTypeInfo, for reflect
    inline bool IsReflectUnsupportedType() const;
    inline bool HasRefField() const;
    inline bool HasFinalizer() const;
    inline bool IsInitialUUID() const;
    // The per-TypeInfo publication flag of the superclass and extension state.
    // A generic instance is filled first and its UUID is released last
    // (CompleteTypeInfosNoLock), so acquiring a UUID makes that state visible.
    bool IsSuperReady() const { return __atomic_load_n(&uuid, __ATOMIC_ACQUIRE) != 0; }
    inline I8 GetFlags() const;
    inline I8 GetType() const;
    inline U16 GetAlign() const;
    inline U16 GetFieldNum() const;
    inline U32* GetFieldOffsets() const;
    inline U16 GetValidInheritNum() const;

    inline TypeInfo** GetFieldTypes() const { return fields; }
    inline TypeInfo* GetFieldType(U16 idx) const;
    inline TypeInfo* GetComponentTypeInfo() const;
    inline U16 GetTypeArgNum() const { return typeArgsNum; }
    inline U32 GetFieldOffset(U16 idx) const { return fieldOffsets[idx]; }
    inline TypeInfo** GetTypeArgs() const { return typeArgs; }
    inline TypeTemplate* GetSourceGeneric() const;
    inline ExtensionData** GetvExtensionDataStart() const;

    inline bool IsFutureClass() const;
    inline bool IsMonitorClass() const;
    inline bool IsMutexClass() const;
    inline bool IsWaitQueueClass() const;
    inline bool HasExtPart() const;
    inline bool IsBoxClass() const;
    U32 GetModifier() const;
    bool IsEnumCtor() const;
    bool IsOptionLikeRefEnum();
    bool IsZeroSizedEnum();
    bool IsOptionLikeUnassociatedCtor();
    bool IsEnumKind0();
    bool IsEnumKind1();
    bool ReflectIsEnable() const;
    bool ReflectInfoIsNull() const;
    ReflectInfo* GetReflectInfo() const;
    U8 GetReflectionVersion() const;

    inline const char* GetName() const;
    FuncRef GetFinalizeMethod() const;

    // for reflection
    U32 GetNumOfInstanceMethodInfos();
    MethodInfo* GetInstanceMethodInfo(U32 index);

    U32 GetNumOfStaticMethodInfos();
    MethodInfo* GetStaticMethodInfo(U32 index);

    U32 GetNumOfInstanceFieldInfos();
    InstanceFieldInfo* GetInstanceFieldInfo(U32 index);

    U32 GetNumOfStaticFieldInfos();
    StaticFieldInfo* GetStaticFieldInfo(U32 index);

    U32 GetNumOfEnumCtor();
    EnumCtorInfo* GetEnumCtor(U32 idx);

    PackageInfo* GetPackageInfo();
    void* GetAnnotations(TypeInfo* arrayTi);
    inline EnumInfo* GetEnumInfo() const;
    // for generic
    void SetName(const char* name) { this->typeInfoName = name; }
    void SetType(I8 kindType) { this->type = kindType; }
    void SetFlag(I8 f) { this->flag = f; }
    void SetFieldNum(U16 num) { this->fieldNum = num; }
    void SetTypeArgNum(U8 num) { this->typeArgsNum = num; }
    // Release: a reader that acquires a non-zero UUID also sees the table,
    // reflection and layout fields stored before it.
    void SetUUID(U32 id) { __atomic_store_n(&uuid, id, __ATOMIC_RELEASE); }
    void SetMTableDesc(MTableDesc* desc);
    void SetGenericArgs(TypeInfo** args) { this->typeArgs = args; }
    void SetFieldAddr(TypeInfo** types) { this->fields = types; }
    void SetFieldType(U16 idx, TypeInfo* fieldType) { this->fields[idx] = fieldType; }
    void SetSuperTypeInfo(TypeInfo* super) { __atomic_store_n(&superTypeInfo, super, __ATOMIC_RELEASE); }
    void SetOffsets(U32* offsets) { this->fieldOffsets = offsets; }
    void SetSourceGeneric(TypeTemplate* tt) { this->sourceGeneric = tt; }
    void SetAlign(U8 alignment) { this->align = alignment; }
    void SetInstanceSize(U32 size) { this->instanceSize = size; }
    void SetGCTib(GCTib gctib);
    void SetComponentTypeInfo(TypeInfo* ti) { this->componentTypeInfo = ti; }
    void SetValidInheritNum(U16 num)
    {
        U16 tagged = static_cast<U16>(num | (1U << 15));
        __atomic_store_n(&validInheritNum, tagged, __ATOMIC_RELEASE);
    }
    void MarkMTableUninitialized()
    {
        U16 inherit = __atomic_load_n(&validInheritNum, __ATOMIC_RELAXED);
        inherit = static_cast<U16>(inherit | (1U << 15));
        __atomic_store_n(&validInheritNum, inherit, __ATOMIC_RELEASE);
    }
    bool IsSubType(TypeInfo* superTypeInfo);
    bool IsGenericConstraintSatisfied(TypeInfo* upperBound);
    void SetFlagHasRefField();
    void SetReflectInfo(ReflectInfo* info) { this->reflectInfo = info; }
    void SetvExtensionDataStart(ExtensionData **ptr) { this->vExtensionDataStart = ptr; }
    void SetEnumInfo(EnumInfo* ei) { this->enumInfo = ei; }
    void SetEnumDebugInfo(EnumDebugInfo* enumDebugInfo);
    MTableDesc* GetMTableDesc() const
    {
        return __atomic_load_n(reinterpret_cast<MTableDesc* const*>(&mTableDesc), __ATOMIC_ACQUIRE);
    }
    void AddMTable(TypeInfo* ti, ExtensionData* extensionData);
    FuncPtr* GetMTable(TypeInfo* itf);
    TypeInfo* GetMethodOuterTI(TypeInfo* itf, U64 index);
    // GetMTable(itf) and GetMethodOuterTI(itf, index) for one interface
    // dispatch site. Writes the outer TypeInfo to *outerTI, returns the table.
    FuncPtr* GetMTableAndOuterTI(TypeInfo* itf, U64 index, TypeInfo** outerTI);
    // Generic interface records can carry compiler callbacks instead of a
    // fixed interface TypeInfo. The pure loader leaves handle fixed records;
    // these narrow helpers retain callback-backed parity without restoring the
    // replaced public lookup bodies.
    FuncPtr* GetMTableSlowForLoader(TypeInfo* itf);
    TypeInfo* GetMethodOuterTISlowForLoader(TypeInfo* itf, U64 index);
    FuncPtr* GetMTableAndOuterTISlowForLoader(TypeInfo* itf, U64 index, TypeInfo** outerTI);
    bool IsSubTypeSlowForLoader(TypeInfo* typeInfo);
    U32 GetUUID();
    // Same result as GetUUID() for a caller that already holds an
    // ElfUnloadQuiescence::ReadScope over its whole metadata walk; that
    // enclosing scope is what keeps this TypeInfo admitted.
    U32 GetUUIDInReadScope();
    inline U32 GetClassSize() const;
    inline TypeInfo* GetSuperTypeInfo() const;                     // it can be null
    struct RAIISpinLock {
        RAIISpinLock(AtomicSpinLock& pLock) : lock(pLock) { lock.Lock(); }
        ~RAIISpinLock() { lock.Unlock(); }
        AtomicSpinLock& lock;
    };
    void TryInitMTable();
    void TryInitMTableNoLock(U32 resolvedUUID);
    void GetInterfaces(std::vector<TypeInfo*> &itfs);
    bool NeedRefresh();
    void TryUpdateExtensionData(TypeInfo* itf, ExtensionData* extensionData);
private:
    TypeInfo() = delete;
    ~TypeInfo() = delete;

    // Called only by GetUUIDInReadScope while its caller holds read admission.
    U32 InitializeUUIDInReadScope();
    void AddResolvedMTable(TypeInfo* itf, U32 itfUUID, ExtensionData* extensionData);
    TypeInfo* FindExtensionDataOwner(ExtensionData* extensionData, U32 selfUUID, U32 itfUUID);
    void UpdateOwnedExtensionData(TypeInfo* itf, ExtensionData* extensionData);
    void TraverseInnerExtensionDefs(const std::function<void(TypeInfo*)> getInterface = nullptr);
    void TraverseOuterExtensionDefs(const std::function<void(TypeInfo*)> getInterface = nullptr);
    // find ExtensionData of this TypeInfo and itf
    ExtensionData* FindExtensionData(TypeInfo* itf, bool searchRecursively = false);
    ExtensionData* FindExtensionDataRecursively(TypeInfo* itf);
    // Uncached bodies of the public lookups; the public entries try the
    // TypeInfoLookupCache first.
    FuncPtr* GetMTableSlow(TypeInfo* itf);
    TypeInfo* GetMethodOuterTISlow(TypeInfo* itf, U64 index);
    FuncPtr* GetMTableAndOuterTISlow(TypeInfo* itf, U64 index, TypeInfo** outerTI);
    bool IsSubTypeSlow(TypeInfo* typeInfo);
    // 0: functable, 1: is_sub_type
    std::pair<FuncPtr*, bool> FindMTable(U32 itfUUID);

    // Acquire validInheritNum before mTableDesc to pair with SetMTableDesc's
    // release-mTableDesc then release-validInheritNum order. Returns the
    // validated real MTableDesc*, or nullptr if still uninitialized/tagged.
    inline MTableDesc* GetInitializedMTableDesc() const
    {
        U16 inherit = __atomic_load_n(&validInheritNum, __ATOMIC_ACQUIRE);
        if ((inherit >> 15) == 1) {
            return nullptr;
        }
        MTableDesc* desc =
            __atomic_load_n(reinterpret_cast<MTableDesc* const*>(&mTableDesc), __ATOMIC_ACQUIRE);
        if (desc == nullptr
        // mtable bitmap optimization will be enabled for non-ARM architectures.
#ifndef __arm__
            || (reinterpret_cast<uintptr_t>(desc) >> 63) == 1
#endif
        ) {
            return nullptr;
        }
        return desc;
    }

    inline bool IsMTableDescUnInitialized() const
    {
        return GetInitializedMTableDesc() == nullptr;
    }
    // This function must be called before mTableDesc is overwritten.
    inline ArchUInt GetResolveBitmapFromMTableDesc()
    {
        MTableDesc* desc =
            __atomic_load_n(reinterpret_cast<MTableDesc* const*>(&mTableDesc), __ATOMIC_ACQUIRE);
        return reinterpret_cast<uintptr_t>(desc);
    }

    const char* typeInfoName;
    I8 type;
    U8 flag; // hasRefField, hasFinalize, monitor, waitQueue, use 0-3 bit
    U16 fieldNum;
    union {
        MSize instanceSize;
        MSize componentSize;
    };
    GCTib gctib;
    U32 uuid;
    U8 align;
    U8 typeArgsNum;
    // During initialization, it indicates the number of valid classes in the virtual table. During running, it is
    // updated to calculate the start position of the interface extensiondef search.
    // INVALID_INHERIT_NUM: invalid value.
    U16 validInheritNum;
    U32* fieldOffsets;
    union {
        TypeTemplate* sourceGeneric;
        FuncRef finalizerMethod;
    };
    TypeInfo **typeArgs;
    TypeInfo **fields;
    union {
        TypeInfo* superTypeInfo;
        TypeInfo* componentTypeInfo;
    };
    ExtensionData **vExtensionDataStart;
    MTableDesc* mTableDesc;
    // This union stores different type information based on the type:
    // - For non-enum types: uses reflectInfo
    // - For enum types with reflection enabled: uses enumInfo
    // - For enum types with reflection disabled: uses enumDebugInfo
    union {
        ReflectInfo* reflectInfo;
        EnumInfo* enumInfo;
        EnumDebugInfo* enumDebugInfo;
    };
};

class GenericTypeInfo {
public:
    const char* GetName() const { return name; }
    inline const char* GetSourceGenericName();
    U8 GetGenericArgsNum() { return genericArgsNum; }
    U32 GetGenericConstraintNum() { return genericConstraintNum; }
    TypeInfo* GetGenericConstraint(U32 idx) { return genericConstraints[idx]; }
    void* GetGenericArg(U8 idx) { return genericArgs[idx]; }
    bool IsGenericCustom() { return type == TypeKind::TYPE_KIND_GENERIC_CUSTOM; }
    bool IsGeneric() { return type == TypeKind::TYPE_KIND_GENERIC_TI; }
    TypeTemplate* GetSourceGeneric() { return tt; }
private:
    const char* name;
    I8 type;
    U8 genericArgsNum;
    U16 __attribute__((unused)) slot;
    U32 genericConstraintNum;
    union {
        TypeInfo** genericArgs;
        TypeInfo** genericConstraints;
    };
    TypeTemplate* tt;
};
} // namespace MapleRuntime
#endif // MRT_MCLASS_H
