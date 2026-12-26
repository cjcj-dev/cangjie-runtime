// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#ifndef MRT_TYPE_INFO_MANAGER_H
#define MRT_TYPE_INFO_MANAGER_H

#include <array>
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "ObjectModel/MClass.h"
#include "Base/SysCall.h"
#include "Base/RwLock.h"
#if defined(__linux__) || defined(hongmeng) || defined(__APPLE__)
#include <sys/mman.h>
#endif
#include "Base/HashUtils.h"
#include "Base/ImmortalWrapper.h"
#include "Loader/ElfUnloadQuiescence.h"

namespace MapleRuntime {
class TypeGCInfo {
public:
    CString GetGCTibStr(TypeInfo* ti);
private:
    void FillTypeGCInfo(TypeInfo* ti, CString &gcTibStr, U32 &curSize);
    void FillArrayTypeGCInfo(TypeInfo* ti, CString &gcTibStr, U32 &curSize);
};
class TypeInfoManager {
    friend class TypeInfo;
    friend class CJFileLoader;
    friend class GenericPublicationTestAccess;
    friend class TypeInfoManagerTestAccess;
public:
    // 1024: number of buckets for the hash map.
    explicit TypeInfoManager() : genericTypeInfoDescMap(1024), genericTypeInfoFastMap(4096) {}
    ~TypeInfoManager() = default;

    void Init();
    void Fini();
    void NewMMap(size_t size);
    void FreeMMap(uintptr_t address, size_t size);
    static TypeInfoManager& GetTypeInfoManager();

    TypeInfo* GetOrCreateTypeInfo(TypeTemplate* tt, U32 argSize, TypeInfo* args[]);
    void InvalidateGenericTypeInfoFastMap();
    void AddTypeInfo(TypeInfo* ti);
    // Registers ti and returns its UUID. A recursive creator or cycle partner
    // can resolve a reserved identity. The static alias is bound at publication.
    U32 ResolveTypeInfoUUID(TypeInfo* ti);
    void RemoveTypeInfosInRange(uintptr_t begin, size_t size);
    void RemoveTypeInfosForImage(uintptr_t begin, size_t size, uintptr_t imageAddress);
    bool ContainsTypeInfo(TypeInfo* ti);
    std::pair<size_t, size_t> GetTypeInfoIndexShape();
    static U32 GetTypeSize(TypeInfo* ti);
    void ParseEnumInfo(TypeTemplate* tt, U32 argSize, TypeInfo* args[], TypeInfo* ti);
    void RecordMTableDesc(U32 uuid, MTableDesc* mTableDesc) { mTableList.emplace(uuid, mTableDesc); }
    MTableDesc* GetMTableDesc(U32 uuid)
    {
        ElfUnloadQuiescence::ReadScope reader;
        std::lock_guard<std::recursive_mutex> lock(tiMutex);
        auto it = mTableList.find(uuid);
        if (it != mTableList.end()) {
            return it->second;
        }
        return nullptr;
    }
    U16 GetTypeTemplateUUID(TypeTemplate* tt);
    void FillReflectInfo(TypeTemplate* tt, TypeInfo* ti);
    void InitAnyAndObjectType();
    TypeInfo* GetAnyTypeInfo() { return anyTi; }
    TypeInfo* GetObjectTypeInfo() { return objectTi; }
    void FillOffsets(TypeInfo* newTypeInfo, TypeTemplate* tt, U32 argSize, TypeInfo* args[]);
    void CalculateGCTib(TypeInfo* typeInfo);
    // Wait-free range test for TypeInfo pointers allocated by this manager (generic TI mmap).
    // Static TypeInfos live in load modules and are outside these ranges — callers must
    // also accept non-heap addresses (see VerifyHeap / VerifyRoots).
    bool ContainsAddress(uintptr_t addr) const
    {
        return ContainsAddressInSnapshot(activeMmapRanges.load(std::memory_order_acquire), addr, 1);
    }
    // Wait-free product-path TypeInfo residence: TIM mmap arena or a loaded
    // file's TYPE_INFO_TABLE section (plus registered runtime/test TypeInfo
    // images). Arbitrary .rodata / payload pointers are outside both. Safe to
    // call during ZStackWatermark, STW verification, and concurrent metadata
    // loading without taking locks or dereferencing addr.
    bool IsResidentTypeInfoAddress(uintptr_t addr) const
    {
        const AddressRangeSnapshot* mmapSnap = activeMmapRanges.load(std::memory_order_acquire);
        if (ContainsAddressInSnapshot(mmapSnap, addr, sizeof(TypeInfo))) {
            return true;
        }
        const AddressRangeSnapshot* imageSnap = activeImageRanges.load(std::memory_order_acquire);
        return ContainsAddressInSnapshot(imageSnap, addr, sizeof(TypeInfo));
    }
    void NoteTypeInfoImage(uintptr_t base, size_t size);
    void ForgetTypeInfoImage(uintptr_t base, size_t size);
private:
    // Bump allocator over the mmap'd arena: never freed before Fini(), no alignment done
    // (callers round the returned address up themselves).
    uintptr_t Allocate(size_t size);
    // Allocate and construct an MTableDesc in the same arena (see the definition) so that a real
    // MTableDesc* never carries a HWASan/TBI top-byte tag, which would look like the compiler's
    // inline short-bitmap marker kept in TypeInfo::mTableDesc.
    MTableDesc* AllocateMTableDesc(ArchUInt bitmap);
    CString GetGCTibStr(TypeInfo* typeInfo);
    void AddMTable(TypeTemplate* tt, TypeInfo* newTypeInfo, U32 argSize, TypeInfo* args[]);
    // Helper methods for copying method and parameter information
    void CopyParameterInfos(MethodInfo* ttMethodInfo, MethodInfo* tiMethodInfo);
    void CopyMethodInfo(MethodInfo* ttMethodInfo, MethodInfo* tiMethodInfo, TypeInfo* ti);

    bool IsEnumInfoReady(TypeTemplate* tt, TypeInfo* ti);
    EnumInfo* AllocateEnumInfo(EnumInfo* ttEnumInfo);
    EnumDebugInfo* AllocateEnumDebugInfo(EnumInfo* ttEnumInfo);
    void SetEnumConstructors(EnumDebugInfo* enumDebugInfo, EnumInfo* ttEnumInfo, U32 argSize, TypeInfo* args[]);
    void SetMethodInfos(EnumInfo* enumInfo, EnumInfo* ttEnumInfo, TypeInfo* ti);

    enum TypeInfoStatus : uint8_t {
        TYPEINFO_NOT_CREATED = 0,
        TYPEINFO_INITING,
        TYPEINFO_INITED,
    };
    class GenericTiDesc;
    using Cohort = std::vector<GenericTiDesc*>;
    class GenericTiDesc {
    public:
        GenericTiDesc(TypeTemplate* pTypeTemplate, U32 pArgSize, TypeInfo* pArgs[])
            : tt(pTypeTemplate), argSize(pArgSize), args(pArgs) {
            ResolveKey();
        }

        GenericTiDesc(GenericTiDesc &desc)
        {
            tt = desc.tt;
            argSize = desc.argSize;
            hash = desc.hash;
            templateUUID = desc.templateUUID;
            inlineUUIDs = desc.inlineUUIDs;
            extraUUIDs = desc.extraUUIDs;
            argsVector.assign(desc.args, desc.args + desc.argSize);
            args = argsVector.data();
        }
        ~GenericTiDesc() { delete pendingAliases; }

        GenericTiDesc& operator=(const GenericTiDesc& other) = delete;
        bool operator==(const GenericTiDesc &other) const;

        U32 GetHash() const { return hash; }

        TypeInfo* typeInfo { nullptr };
        bool IsNotCreated() { return GetTypeInfoStatus() == TypeInfoStatus::TYPEINFO_NOT_CREATED; }
        bool IsIniting() { return status.load(std::memory_order_acquire) == TypeInfoStatus::TYPEINFO_INITING; }
        bool IsInited() { return status.load(std::memory_order_acquire) == TypeInfoStatus::TYPEINFO_INITED; }
        void SetTypeInfoStatus(TypeInfoStatus tiStatus) { status.store(tiStatus, std::memory_order_release); }
        TypeInfoStatus GetTypeInfoStatus() { return status.load(std::memory_order_acquire); }
        // Immutable from the INITING release store until descriptor retirement.
        U64 owner { 0 };
        std::atomic<bool> layoutDone { false };
        std::atomic<bool> fillDone { false };
        // Only dereference under waitGraphMutex. Owners can cheaply test for membership.
        std::atomic<Cohort*> cohort { nullptr };
        TypeTemplate* tt;
        U32 argSize;
        TypeInfo** args;
        U32 hash;
        // Reserved at claim for recursive and cohort-local UUID resolution.
        U32 pendingUuid { 0 };
        // Same-key static aliases awaiting publication of the canonical.
        // Guarded by tiMutex; allocated only on that re-entrant path.
        std::vector<TypeInfo*>* pendingAliases { nullptr };
    private:
        // Resolve only while constructing a lookup key, before visiting a bucket.
        void ResolveKey();
        const U32* ArgUUIDs() const { return extraUUIDs.empty() ? inlineUUIDs.data() : extraUUIDs.data(); }
        U16 templateUUID;
        std::array<U32, 2> inlineUUIDs {};
        std::vector<U32> extraUUIDs;
        std::vector<TypeInfo*> argsVector = { };
        std::atomic<TypeInfoStatus> status { TypeInfoStatus::TYPEINFO_NOT_CREATED };
    };
    struct CreationFrame {
        GenericTiDesc* desc;
        const CreationFrame* parent;
    };
    struct OwnedCreation {
        explicit OwnedCreation(GenericTiDesc* desc);
        ~OwnedCreation();
        OwnedCreation(const OwnedCreation&) = delete;
        OwnedCreation& operator=(const OwnedCreation&) = delete;
        const CreationFrame frame;
        static thread_local const CreationFrame* current;
    };
    enum class WaitKind { POINTER_ONLY, UUID };
    enum class WaitResult { PUBLISHED, CYCLE_BROKEN };
    struct WaitEdge {
        GenericTiDesc* target;
        const CreationFrame* stack;
        WaitKind kind;
        bool released { false };
    };
    static U64 OwnerToken();
    static void JoinCohort(Cohort& cohort, GenericTiDesc* desc);
    static bool InCohort(const WaitEdge& edge);
    bool ReleaseCycle(std::vector<WaitEdge*>::iterator first, std::vector<WaitEdge*>::iterator end);
    bool BreakWaitCycle(U64 caller);
    WaitResult WaitOrBreakCycle(GenericTiDesc* target, WaitKind kind);
    void FinishCreation(GenericTiDesc* desc);
    void WakePublicationWaiters();

    // Leaf lock. Frames are exposed to other threads only while their owner
    // has installed a wait edge and cannot unwind its stack.
    std::mutex waitGraphMutex;
    std::condition_variable waitGraphCv;
    std::unordered_map<U64, WaitEdge*> waitingOn;
    class GenericTiDescHashMap {
    public:
        explicit GenericTiDescHashMap(size_t numBuckets)
            : buckets(numBuckets) {}
        ~GenericTiDescHashMap()
        {
            for (auto &bucket : buckets) {
                for (auto &vec : bucket.maps) {
                    for (auto desc : vec.second) {
                        delete desc;
                        desc = nullptr;
                    }
                }
            }
            buckets.clear();
        }
        GenericTiDesc* InsertGenericTiDesc(GenericTiDesc& desc);
        GenericTiDesc* GetGenericTiDesc(GenericTiDesc& desc);
        void RemoveInRange(uintptr_t begin, size_t size);
        void RemoveForImage(uintptr_t begin, size_t size, uintptr_t imageAddress,
                            const std::unordered_set<TypeInfo*>& removed);
    private:
        struct Bucket {
            std::unordered_map<U32, std::vector<GenericTiDesc*>> maps;
            RwLock rwLock;
        };

        std::vector<Bucket> buckets;
    };
    class GenericTiDescFastMap {
        friend class TypeInfoManagerTestAccess;
    public:
        explicit GenericTiDescFastMap(size_t initialCapacity);
        ~GenericTiDescFastMap();
        GenericTiDesc* Get(TypeTemplate* tt, U32 argSize, TypeInfo* args[], U64& observedGeneration) const;
        void Insert(TypeTemplate* tt, U32 argSize, TypeInfo* args[], GenericTiDesc* desc, U64 expectedGeneration);
        void Invalidate();
    private:
        static constexpr U32 MAX_INLINE_ARGS = 3;
        struct Entry {
            Entry(U64 keyHash, TypeTemplate* keyTT, U32 keyArgSize, TypeInfo* keyArgs[], GenericTiDesc* value);
            bool Matches(U64 keyHash, TypeTemplate* keyTT, U32 keyArgSize, TypeInfo* keyArgs[]) const;

            U64 hash;
            TypeTemplate* tt;
            U32 argSize;
            std::array<TypeInfo*, MAX_INLINE_ARGS> args;
            GenericTiDesc* desc;
        };
        struct Table {
            explicit Table(size_t tableCapacity);
            ~Table();

            size_t capacity;
            size_t size { 0 };
            std::atomic<Entry*>* slots;
        };

        static size_t NormalizeCapacity(size_t capacity);
        static U64 ComputeHash(TypeTemplate* tt, U32 argSize, TypeInfo* args[]);
        static Entry* FindInTable(Table* table, U64 hash, TypeTemplate* tt, U32 argSize, TypeInfo* args[]);
        // False when the table has no free slot.
        static bool InsertIntoTable(Table* table, Entry* entry);
        void PublishResizedTable(size_t capacity);

        std::atomic<Table*> activeTable { nullptr };
        std::atomic<U64> generation { 1 };
        std::mutex writerMutex;
        std::vector<Table*> tables;
        std::vector<Entry*> entries;
    };
    GenericTiDesc* InsertGenericTiDesc(GenericTiDesc& desc);
    GenericTiDesc* GetGenericTiDesc(GenericTiDesc& desc);
    GenericTiDesc* GetTypeInfo(TypeTemplate* tt, U32 argSize, TypeInfo* args[]);
    // Uncached body of GetOrCreateTypeInfo; the public entry tries the
    // per-thread TypeInfoLookupCache first.
    TypeInfo* GetOrCreateTypeInfoSlow(TypeTemplate* tt, U32 argSize, TypeInfo* args[]);
public:
    // Writes the super TypeInfo of an instantiation under construction and
    // retires per-thread subtype answers that may predate it.
    static void PublishSuperTypeInfo(TypeInfo* ti, TypeInfo* super);
private:
    void CreatedTypeInfo(GenericTiDesc* &tiDesc, TypeTemplate* tt, U32 argSize, TypeInfo* args[]);
    // Copy the refreshed layout of `src` into `dst`, leaving dst->uuid untouched.
    void CopyLayoutExceptUUID(TypeInfo* dst, TypeInfo* src);
    // Bind `alias` to the completed canonical; the UUID is release-stored last.
    void BindAliasNoLock(TypeInfo* alias, TypeInfo* canonical);
    void CompleteTypeInfosNoLock(GenericTiDesc* const* members, size_t count);
    // Called under tiMutex after publishing INITED.
    void BindPendingAliasesNoLock(GenericTiDesc* tiDesc);
    void CreatedTypeInfoImpl(GenericTiDesc* &tiDesc, TypeTemplate* tt, U32 argSize, TypeInfo* args[]);
    void FillRemainingField(GenericTiDesc* &tiDesc, TypeTemplate* tt, U32 argSize, TypeInfo* args[]);

    size_t mapMemory = 1 * MB; // dynamic scaling, 1mb each time.
    // Protects the current mmap segment, its bump pointer, and mmapList as one
    // allocator state. TypeInfo construction may run concurrently; only arena
    // growth and cursor advancement take this lock.
    mutable std::mutex allocationMutex;
    std::atomic<uintptr_t> position;
    std::mutex ttMutex; //  guaranteed typeTemplates insert and find atomic
    mutable std::recursive_mutex tiMutex; // guaranteed nonGenericTypeInfo insert and find atomic
    // Exact, current TypeInfo identities. Unlike an address-range heuristic, membership
    // cannot turn arbitrary module payload into an object header; image unload erases its range.
    std::unordered_set<TypeInfo*> registeredTypeInfos;
    std::unordered_map<const char*, TypeInfo*, HashString, EqualString> nonGenericTypeInfos;
    std::unordered_map<const char*, TypeInfo*, HashString, EqualString> genericTypeInfos;
    std::unordered_map<const char*, TypeTemplate*, HashString, EqualString> typeTemplates;
    GenericTiDescHashMap genericTypeInfoDescMap;
    GenericTiDescFastMap genericTypeInfoFastMap;
    uintptr_t startAddress;
    uintptr_t endAddress;
    std::atomic<U32> tiMaxUUID { 1 };
    std::atomic<U16> ttMaxUUID { 1 };
    TypeGCInfo typeGCInfo;
    struct AddressRange {
        uintptr_t start;
        uintptr_t end;
    };
    struct AddressRangeSnapshot {
        std::vector<AddressRange> ranges;
    };
    static AddressRangeSnapshot* BuildRangeSnapshot(const std::vector<std::pair<uintptr_t, size_t>>& list);
    static bool ContainsAddressInSnapshot(const AddressRangeSnapshot* snap, uintptr_t addr, size_t width)
    {
        if (snap == nullptr || snap->ranges.empty() || width == 0) {
            return false;
        }
        const auto& ranges = snap->ranges;
        size_t lo = 0;
        size_t hi = ranges.size();
        while (lo < hi) {
            size_t mid = lo + ((hi - lo) >> 1);
            if (ranges[mid].start <= addr) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        if (lo == 0) {
            return false;
        }
        const AddressRange& r = ranges[lo - 1];
        return addr >= r.start && addr < r.end && (r.end - addr) >= width;
    }
    void PublishMmapRangesLocked();
    void PublishImageRangesLocked();

    std::vector<std::pair<uintptr_t, size_t>> mmapList;
    std::vector<std::pair<uintptr_t, size_t>> imageList;
    std::atomic<const AddressRangeSnapshot*> activeMmapRanges { nullptr };
    std::atomic<const AddressRangeSnapshot*> activeImageRanges { nullptr };
    std::vector<std::unique_ptr<AddressRangeSnapshot>> retiredMmapSnapshots;
    std::vector<std::unique_ptr<AddressRangeSnapshot>> retiredImageSnapshots;
    std::unordered_map<U32, MTableDesc*> mTableList;
    // Record two special TypeInfo, Any is the subclass of all types,
    // and Object is the superclass of all classes.
    // Because these two classes have no special tags,
    // record these two classes during initialization.
    TypeInfo* anyTi = nullptr;
    TypeInfo* objectTi = nullptr;
};
} // namespace MapleRuntime
#endif // MRT_TYPE_INFO_MANAGER_H
