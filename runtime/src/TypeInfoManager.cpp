// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include <algorithm>
#include <new>

#include "TypeInfoManager.h"
#include <new>
#include "Base/CString.h"
#include "Base/MemUtils.h"
#include "Common/ColourEncoding.h"
#include "Common/StateWord.h"
#include "Heap/z/zHeap.hpp"
#include "ObjectModel/MClass.h"
#include "ObjectModel/RefField.h"
#include "ObjectManager.inline.h"
#include "Sync/Sync.h"

namespace MapleRuntime {
void TypeGCInfo::FillTypeGCInfo(TypeInfo* ti, CString &gcTibStr, U32 &curSize)
{
    U32 ptrSize = sizeof(void*);
    U16 tiAlign = ti->IsRef() ? sizeof(BaseObject*) : ti->GetAlign();
    curSize = MRT_ALIGN(curSize, tiAlign);
    if (ti->IsRef()) {
        gcTibStr[curSize / ptrSize] = '1';
    } else {
        if (ti->HasRefField()) {
            CString fieldGCTibStr = GetGCTibStr(ti);
            gcTibStr.Replace(curSize / ptrSize, fieldGCTibStr);
        }
    }
    curSize += TypeInfoManager::GetTypeSize(ti);
}

void TypeGCInfo::FillArrayTypeGCInfo(TypeInfo* ti, CString &gcTibStr, U32 &curSize)
{
    U16 eleNum = ti->GetFieldNum();
    TypeInfo* componentTi = ti->GetComponentTypeInfo();
    U16 idx = 0;
    while (idx < eleNum) {
        idx++;
        if (componentTi->IsVArray()) {
            FillArrayTypeGCInfo(componentTi, gcTibStr, curSize);
            continue;
        }
        FillTypeGCInfo(componentTi, gcTibStr, curSize);
    }
}

CString TypeGCInfo::GetGCTibStr(TypeInfo* ti)
{
    U32 ptrSize = sizeof(void*);
    CString gcTibStr;
    U32 curSize = 0;
    gcTibStr = CString((ti->GetInstanceSize() + ptrSize - 1) / ptrSize, '0');
    if (!ti->HasRefField()) {
        return gcTibStr;
    }
    U16 fieldNum = ti->GetFieldNum();
    for (U16 idx = 0; idx < fieldNum; ++idx) {
        TypeInfo* fieldTi = ti->GetFieldType(idx);
        // Nothing and Unit type, size is 0
        // does not need to calculate gctib
        if (fieldTi->IsNothing() || fieldTi->IsUnit()) {
            continue;
        }
        if (fieldTi->IsVArray()) {
            FillArrayTypeGCInfo(fieldTi, gcTibStr, curSize);
        } else {
            FillTypeGCInfo(fieldTi, gcTibStr, curSize);
        }
    }
    return gcTibStr;
}

U32 TypeInfoManager::GenericTiDesc::computeHash()
{
    TypeInfoManager& mgr = TypeInfoManager::GetTypeInfoManager();
    U32 H = 1;
    auto update = [&H](U32 val) {
        H = 31 * H + val;
    };
    U32 uuidOfTT = tt->GetUUID();
    if (uuidOfTT == 0) {
        uuidOfTT = mgr.GetTypeTemplateUUID(tt);
    }
    update(uuidOfTT);

    for (U32 idx = 0; idx < argSize; idx++) {
        TypeInfo* ti = args[idx];
        U32 argUUID = __atomic_load_n(&ti->uuid, __ATOMIC_ACQUIRE);
        if (argUUID == 0) {
            argUUID = mgr.ResolveTypeInfoUUID(ti);
        }
        CHECK(argUUID != 0);
        update(argUUID);
    }
    return H;
}

bool TypeInfoManager::GenericTiDesc::operator==(const GenericTiDesc &other) const
{
    if (hash != other.hash) {
        return false;
    }

    if (argSize != other.argSize) {
        return false;
    }

    TypeInfoManager& mgr = TypeInfoManager::GetTypeInfoManager();
    if (tt != other.tt) {
        U16 ttUUID = tt->GetUUID();
        U16 otherTtUUID = other.tt->GetUUID();
        if (ttUUID == 0) {
            ttUUID = mgr.GetTypeTemplateUUID(tt);
        }
        if (otherTtUUID == 0) {
            otherTtUUID = mgr.GetTypeTemplateUUID(other.tt);
        }
        if (ttUUID != otherTtUUID) {
            return false;
        }
    }

    for (U32 idx = 0; idx < argSize; idx++) {
        TypeInfo* ti = argsVector[idx];
        TypeInfo* otherTi = other.args[idx];
        U32 tiUUID = __atomic_load_n(&ti->uuid, __ATOMIC_ACQUIRE);
        if (tiUUID == 0) {
            tiUUID = mgr.ResolveTypeInfoUUID(ti);
        }
        U32 otherTiUUID = __atomic_load_n(&otherTi->uuid, __ATOMIC_ACQUIRE);
        if (otherTiUUID == 0) {
            otherTiUUID = mgr.ResolveTypeInfoUUID(otherTi);
        }
        if (tiUUID != otherTiUUID) {
            return false;
        }
    }
    return true;
}

static ImmortalWrapper<TypeInfoManager> typeInfoManager;
TypeInfoManager& TypeInfoManager::GetTypeInfoManager() { return *typeInfoManager; }

void TypeInfoManager::Init()
{
    // Per-thread lookup results never outlive one TypeInfoManager lifetime.
    TypeInfoLookupCache::Advance();
    std::lock_guard<std::mutex> lock(allocationMutex);
    NewMMap(mapMemory);
    static_assert(sizeof(HeapSlot<>) == sizeof(uintptr_t),
                  "HeapSlot carrier must remain one 64-bit word");
    static_assert(sizeof(StateWord) == sizeof(uintptr_t),
                  "StateWord carrier must remain one 64-bit word");
    static_assert(StateWord::ADDRESS_BIT_COUNT == kPointerAddressBits,
                  "StateWord and HeapSlot must agree on address width");

    const HeapSlotAddressRange heapRange{ Heap::GetHeap().GetStartAddress(),
                                          Heap::GetHeap().GetSpaceEndAddress() };
    const StateWordTypeInfoRange typeInfoRange{ startAddress, endAddress };
    CHECK_DETAIL(IsAddressLayoutSealValid(heapRange, typeInfoRange),
                 "pointer address layout seal failed: heapStart=%#zx heapEnd=%#zx "
                 "typeinfoStart=%#zx typeinfoEnd=%#zx addressBits=%u",
                 static_cast<size_t>(heapRange.start), static_cast<size_t>(heapRange.end),
                 static_cast<size_t>(typeInfoRange.start), static_cast<size_t>(typeInfoRange.end),
                 kPointerAddressBits);
    VLOG(REPORT,
         "[ptrcolour][seal] heapStart=%p heapEnd=%p addressBits=48 typeinfoArena=%p..%p",
         reinterpret_cast<void*>(heapRange.start), reinterpret_cast<void*>(heapRange.end),
         reinterpret_cast<void*>(typeInfoRange.start), reinterpret_cast<void*>(typeInfoRange.end));
}

void TypeInfoManager::Fini()
{
    TypeInfoLookupCache::Advance();
    // Published method tables and generated TypeInfos contain image metadata
    // pointers, and image TypeInfos in turn retain pointers into this arena.
    // Native image retention alone cannot preserve that dependency closure.
    // The manager is immortal and runtime reinitialization is forbidden, so
    // leave the published closure intact through native process finalization.
    if (ElfUnloadQuiescence::RetainsNativeImages()) {
        return;
    }
    std::lock_guard<std::mutex> lock(allocationMutex);
    // release resources
    registeredTypeInfos.clear();
    imageList.clear();
    for (const auto& mTable : mTableList) {
        mTable.second->~MTableDesc();
    }
    mTableList.clear();
    for (const auto& m : mmapList) {
        FreeMMap(m.first, m.second);
    }
    mmapList.clear();
}

void TypeInfoManager::NewMMap(size_t size)
{
#ifdef _WIN64
    void* start = VirtualAlloc(NULL, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (start == NULL) {
        LOG(RTLOG_FATAL, "failed to initialize TypeInfoManager");
    }
#else
    void* start = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (start == MAP_FAILED) {
        LOG(RTLOG_FATAL, "failed to initialize TypeInfoManager");
    } else {
#ifndef __APPLE__
    MRT_PRCTL(start, size, "TypeInfoManager");
#endif
    }
#endif
    const uintptr_t mappedStart = reinterpret_cast<uintptr_t>(start);
    uintptr_t mappedEnd = 0;
    if (IsRepresentableLow48Range(mappedStart, size)) {
        mappedEnd = mappedStart + size;
    }
    CHECK_DETAIL(mappedEnd != 0,
                 "TypeInfo arena exceeds the 48-bit StateWord address carrier: start=%#zx end=%#zx size=%zu",
                 static_cast<size_t>(mappedStart), static_cast<size_t>(mappedEnd), size);
    startAddress = mappedStart;
    endAddress = startAddress + size;
    position = startAddress;
    mmapList.push_back(std::make_pair(startAddress, size));
}

void TypeInfoManager::FreeMMap(uintptr_t address, size_t size)
{
#ifdef _WIN64
    if (!VirtualFree(reinterpret_cast<void*>(address), 0, MEM_RELEASE)) {
        LOG(RTLOG_ERROR, "VirtualFree error for TypeInfoManager");
    }
#else
    if (munmap(reinterpret_cast<void*>(address), size) != 0) {
        LOG(RTLOG_ERROR, "munmap error for TypeInfoManager");
    }
#endif
}

void TypeInfoManager::AddTypeInfo(TypeInfo* ti)
{
    (void)ResolveTypeInfoUUID(ti);
}

void TypeInfoManager::CopyLayoutExceptUUID(TypeInfo* dst, TypeInfo* src)
{
    // The refreshed prefix includes `uuid`; copy around it so the UUID is only
    // ever published by the release store in BindAliasNoLock.
    const size_t total = sizeof(TypeInfo) - 16U;
    const size_t uuidOff = static_cast<size_t>(reinterpret_cast<uintptr_t>(&dst->uuid) -
                                               reinterpret_cast<uintptr_t>(dst));
    const size_t tailOff = uuidOff + sizeof(dst->uuid);
    CHECK(tailOff <= total);
    CHECK(memcpy_s(reinterpret_cast<void*>(dst), uuidOff, reinterpret_cast<void*>(src), uuidOff) == EOK);
    CHECK(memcpy_s(reinterpret_cast<char*>(dst) + tailOff, total - tailOff,
                   reinterpret_cast<char*>(src) + tailOff, total - tailOff) == EOK);
}

void TypeInfoManager::BindAliasNoLock(TypeInfo* alias, TypeInfo* canonical)
{
    if (UNLIKELY(alias->NeedRefresh())) {
        CHECK(alias->IsObjectType());
        CopyLayoutExceptUUID(alias, canonical);
    }
    canonical->TryInitMTableNoLock();
    alias->SetMTableDesc(canonical->GetMTableDesc());
    alias->SetReflectInfo(canonical->GetReflectInfo());
    // Last: a thread that acquires the non-zero UUID sees everything above.
    alias->SetUUID(__atomic_load_n(&canonical->uuid, __ATOMIC_ACQUIRE));
}

void TypeInfoManager::BindPendingAliasesNoLock(GenericTiDesc* tiDesc)
{
    std::vector<TypeInfo*>* pending = tiDesc->pendingAliases;
    if (LIKELY(pending == nullptr)) {
        return;
    }
    TypeInfo* canonical = tiDesc->typeInfo;
    for (TypeInfo* alias : *pending) {
        if (alias->IsInitialUUID()) {
            BindAliasNoLock(alias, canonical);
        }
    }
    tiDesc->pendingAliases = nullptr;
    delete pending;
}

U32 TypeInfoManager::ResolveTypeInfoUUID(TypeInfo* ti)
{
    ElfUnloadQuiescence::ReadScope reader;
    if (!ti->IsInitialUUID()) {
        std::lock_guard<std::recursive_mutex> lock(tiMutex);
        registeredTypeInfos.insert(ti);
        return __atomic_load_n(&ti->uuid, __ATOMIC_ACQUIRE);
    }
    // Let tiDesc/typeInfoName before lock to reduce tiMutex hold time.
    const bool isGeneric = ti->IsGenericTypeInfo() && !ti->IsVArray();
    GenericTiDesc* tiDesc = nullptr;
    const char* typeInfoName = nullptr;
    if (isGeneric) {
        if (ti->IsRawArray() || ti->IsCPointer()) {
            TypeInfo* args[] = { ti->GetComponentTypeInfo() };
            tiDesc = GetTypeInfo(ti->GetSourceGeneric(), 1, args);
        } else {
            tiDesc = GetTypeInfo(ti->GetSourceGeneric(), ti->GetTypeArgNum(), ti->GetTypeArgs());
        }
    } else {
        typeInfoName = ti->GetName();
    }
    std::unique_lock<std::recursive_mutex> lock(tiMutex);
    registeredTypeInfos.insert(ti);
    if (!ti->IsInitialUUID()) {
        return __atomic_load_n(&ti->uuid, __ATOMIC_ACQUIRE);
    }
    // Some typeinfo generated by compiler have a validInheritNum field of 0,
    // and their mTableDesc is also 0.
    if (reinterpret_cast<uintptr_t>(ti->GetMTableDesc()) == 0) {
        // 15: The most significant bit indicates whether the mTable is initialized.
        ti->MarkMTableUninitialized();
    }
    if (!isGeneric) {
        auto it = nonGenericTypeInfos.find(typeInfoName);
        if (it != nonGenericTypeInfos.end()) {
            TypeInfo* createdTi = it->second;
            // To avoid repeated hashmap overhead, set mTable in advance.
            if (createdTi != ti) {
                const U32 createdUUID = __atomic_load_n(&createdTi->uuid, __ATOMIC_ACQUIRE);
                CHECK(createdUUID != 0);
                createdTi->TryInitMTableNoLock();
                ti->SetMTableDesc(createdTi->GetMTableDesc());
                ti->SetUUID(createdUUID);
            }
            return __atomic_load_n(&ti->uuid, __ATOMIC_ACQUIRE);
        }
        nonGenericTypeInfos[typeInfoName] = ti;
        ti->SetUUID(tiMaxUUID.fetch_add(1));
        return __atomic_load_n(&ti->uuid, __ATOMIC_ACQUIRE);
    }
    const U32 currentTid = static_cast<U32>(GetTid());
    // A non-creator must not bind fields of an in-progress instance. Release
    // tiMutex while waiting so the creator can finish and publish INITED.
    if (tiDesc->IsIniting() && tiDesc->tid.load(std::memory_order_acquire) != currentTid) {
        lock.unlock();
        while (!tiDesc->IsInited()) {
            sched_yield();
        }
        lock.lock();
        if (!ti->IsInitialUUID()) {
            return __atomic_load_n(&ti->uuid, __ATOMIC_ACQUIRE);
        }
    }
    if (tiDesc->IsIniting()) {
        // Only the creator of this key gets here (see zForwarding.inline.hpp:338:
        // the owner of an in-progress copy is the only reader of its contents).
        TypeInfo* canonical = tiDesc->typeInfo;
        CHECK(canonical != nullptr);
        if (canonical == ti) {
            if (tiDesc->pendingUuid != 0) {
                return tiDesc->pendingUuid;
            }
            if (!canonical->IsInitialUUID()) {
                return __atomic_load_n(&canonical->uuid, __ATOMIC_ACQUIRE);
            }
            canonical->SetUUID(tiMaxUUID.fetch_add(1));
            canonical->TryInitMTableNoLock();
            return __atomic_load_n(&canonical->uuid, __ATOMIC_ACQUIRE);
        }
        if (canonical->IsInitialUUID()) {
            AddTypeInfo(canonical);
        }
        // Do not publish the alias UUID or table before INITED: another thread
        // holding the alias address would take the UUID fast path. The creator
        // binds the alias right before it publishes INITED.
        if (tiDesc->pendingAliases == nullptr) {
            tiDesc->pendingAliases = new (std::nothrow) std::vector<TypeInfo*>();
            CHECK_DETAIL(tiDesc->pendingAliases != nullptr, "fail to allocate pending alias list");
        }
        std::vector<TypeInfo*>& pending = *tiDesc->pendingAliases;
        if (std::find(pending.begin(), pending.end(), ti) == pending.end()) {
            pending.push_back(ti);
        }
        return tiDesc->pendingUuid != 0 ? tiDesc->pendingUuid
                                        : __atomic_load_n(&canonical->uuid, __ATOMIC_ACQUIRE);
    }
    if (tiDesc->typeInfo != nullptr && !tiDesc->typeInfo->IsInitialUUID()) {
        // Completed canonical: copy every field before release-storing the UUID.
        if (tiDesc->typeInfo != ti) {
            BindAliasNoLock(ti, tiDesc->typeInfo);
        }
        return __atomic_load_n(&ti->uuid, __ATOMIC_ACQUIRE);
    }
    // First registration of this key: `ti` becomes the canonical.
    const U32 pendingUuid = tiMaxUUID.fetch_add(1);
    tiDesc->typeInfo = ti;
    if (UNLIKELY(ti->NeedRefresh())) {
        CHECK(ti->IsObjectType());
        TypeTemplate* tt = ti->sourceGeneric;
        U16 fieldNum = tt->GetFieldNum();
        ti->SetFieldNum(fieldNum);
        U32* offsets = reinterpret_cast<U32*>(Allocate(fieldNum * sizeof(U32)));
        ti->SetOffsets(offsets);
        ti->SetFieldAddr(reinterpret_cast<TypeInfo**>(Allocate(fieldNum * TYPEINFO_PTR_SIZE)));
        // Claim the key, then run the compiler field callbacks without tiMutex:
        // they may wait for another creator that needs tiMutex to publish
        // (zForwarding.cpp:285: never hold what the completing party needs).
        tiDesc->pendingUuid = pendingUuid;
        tiDesc->tid.store(currentTid, std::memory_order_release);
        tiDesc->SetTypeInfoStatus(TypeInfoStatus::TYPEINFO_INITING);
        lock.unlock();
        {
            TypeInfoLookupCache::ConstructionScope construction;
            FillOffsets(ti, tt, ti->GetTypeArgNum(), ti->GetTypeArgs());
            CalculateGCTib(ti);
        }
        lock.lock();
        // Publish the canonical UUID only after the unlocked layout refresh;
        // readers that observe INITING must continue waiting on the descriptor.
        ti->SetUUID(pendingUuid);
        ti->TryInitMTableNoLock();
    } else {
        ti->SetUUID(pendingUuid);
        ti->TryInitMTableNoLock();
    }
    BindPendingAliasesNoLock(tiDesc);
    LoaderManager::GetInstance()->RecordTypeInfo(ti);
    tiDesc->SetTypeInfoStatus(TypeInfoStatus::TYPEINFO_INITED);
    return __atomic_load_n(&ti->uuid, __ATOMIC_ACQUIRE);
}

bool TypeInfoManager::ContainsTypeInfo(TypeInfo* ti)
{
    ElfUnloadQuiescence::ReadScope reader;
    std::lock_guard<std::recursive_mutex> lock(tiMutex);
    return registeredTypeInfos.count(ti) != 0;
}

void TypeInfoManager::NoteTypeInfoImage(uintptr_t base, size_t size)
{
    if (base == 0 || size == 0) {
        return;
    }
    uintptr_t end = 0;
    if (IsRepresentableLow48Range(base, size)) {
        end = base + size;
    }
    CHECK_DETAIL(end != 0,
                 "TypeInfo image exceeds the 48-bit StateWord address carrier: start=%#zx end=%#zx size=%zu",
                 static_cast<size_t>(base), static_cast<size_t>(end), size);
    std::lock_guard<std::recursive_mutex> lock(tiMutex);
    for (const auto& m : imageList) {
        if (m.first == base && m.second == size) {
            return;
        }
    }
    imageList.push_back(std::make_pair(base, size));
}

void TypeInfoManager::ForgetTypeInfoImage(uintptr_t base, size_t size)
{
    if (base == 0 || size == 0) {
        return;
    }
    std::lock_guard<std::recursive_mutex> lock(tiMutex);
    for (auto it = imageList.begin(); it != imageList.end(); ++it) {
        if (it->first == base && it->second == size) {
            imageList.erase(it);
            return;
        }
    }
}

void TypeInfoManager::RemoveTypeInfosInRange(uintptr_t begin, size_t size)
{
    ElfUnloadQuiescence::ReadScope reader;
    RemoveTypeInfosForImage(begin, size, 0);
}

void TypeInfoManager::RemoveTypeInfosForImage(uintptr_t begin, size_t size, uintptr_t imageAddress)
{
    if (size == 0 && imageAddress == 0) {
        return;
    }
    CHECK_DETAIL(!ElfUnloadQuiescence::RetainsNativeImages(),
                 "published TypeInfo purge conflicts with process-lifetime image retention");
    std::lock_guard<std::recursive_mutex> lock(tiMutex);
    auto inRange = [begin, size, imageAddress](const void* ptr) {
        uintptr_t address = reinterpret_cast<uintptr_t>(ptr);
        if (imageAddress != 0) { return ElfUnloadQuiescence::IsAddressInImage(address, imageAddress); }
        return address >= begin && address - begin < size;
    };
    // The loader calls this after reader drain and before unmapping the image.
    // Generic TIs live in the runtime arena: remove the dependency closure,
    // rather than testing only the address of each instantiated TI itself.
    std::unordered_set<TypeInfo*> removed;
    bool changed;
    do {
        changed = false;
        for (TypeInfo* ti : registeredTypeInfos) {
            if (removed.count(ti) != 0) { continue; }
            bool remove = inRange(ti);
            if (!remove && ti->IsGenericTypeInfo() && !ti->IsVArray()) {
                remove = inRange(ti->GetSourceGeneric());
                if (ti->IsRawArray() || ti->IsCPointer()) {
                    auto* arg = ti->GetComponentTypeInfo();
                    remove = remove || inRange(arg) || removed.count(arg) != 0;
                } else {
                    for (U32 i = 0; !remove && i < ti->GetTypeArgNum(); ++i) {
                        auto* arg = ti->GetTypeArgs()[i];
                        remove = inRange(arg) || removed.count(arg) != 0;
                    }
                }
            }
            if (remove) { removed.insert(ti); changed = true; }
        }
    } while (changed);
    std::unordered_set<U32> removedUUIDs;
    for (auto it = registeredTypeInfos.begin(); it != registeredTypeInfos.end();) {
        TypeInfo* ti = *it;
        if (removed.count(ti) != 0) {
            removedUUIDs.insert(ti->GetUUID());
            it = registeredTypeInfos.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = imageList.begin(); it != imageList.end();) {
        if (imageAddress != 0 ? inRange(reinterpret_cast<const void*>(it->first)) :
            (it->first == begin && it->second == size)) {
            it = imageList.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = nonGenericTypeInfos.begin(); it != nonGenericTypeInfos.end();) {
        if (inRange(it->first) || removed.count(it->second) != 0) {
            it = nonGenericTypeInfos.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = genericTypeInfos.begin(); it != genericTypeInfos.end();) {
        if (inRange(it->first) || removed.count(it->second) != 0) {
            it = genericTypeInfos.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = typeTemplates.begin(); it != typeTemplates.end();) {
        if (inRange(it->first) || inRange(it->second)) {
            it = typeTemplates.erase(it);
        } else {
            ++it;
        }
    }
    if (inRange(anyTi)) {
        anyTi = nullptr;
    }
    if (inRange(objectTi)) {
        objectTi = nullptr;
    }
    for (TypeInfo* ti : registeredTypeInfos) {
        removedUUIDs.erase(ti->GetUUID());
    }
    for (U32 uuid : removedUUIDs) {
        auto mTableIt = mTableList.find(uuid);
        if (mTableIt != mTableList.end()) {
            mTableIt->second->~MTableDesc();
            mTableList.erase(mTableIt);
        }
    }
    if (imageAddress != 0) {
        // Surviving types can own tables containing extensions from this image.
        // Admission is still closed; no catalog lock is held while taking the
        // table lock, so the normal table -> catalog publication order remains.
        for (auto& entry : mTableList) {
            MTableDesc* desc = entry.second;
            std::lock_guard<std::recursive_mutex> tableLock(desc->mTableMutex);
            desc->InvalidateStableTable();
            for (auto it = desc->mTable.begin(); it != desc->mTable.end();) {
                if (inRange(it->second.GetExtensionData()) || removed.count(it->second.GetSuperTi()) != 0) {
                    it = desc->mTable.erase(it);
                    desc->needsResolveInner.store(true, std::memory_order_release);
                    desc->needsResolveOuter.store(true, std::memory_order_release);
                } else {
                    it->second.ClearCachedTypeInfos();
                    ++it;
                }
            }
        }
    }
    genericTypeInfoFastMap.Invalidate();
    genericTypeInfoDescMap.RemoveForImage(begin, size, imageAddress, removed);
}

std::pair<size_t, size_t> TypeInfoManager::GetTypeInfoIndexShape()
{
    std::lock_guard<std::recursive_mutex> lock(tiMutex);
    return { registeredTypeInfos.size(), registeredTypeInfos.bucket_count() };
}

U16 TypeInfoManager::GetTypeTemplateUUID(TypeTemplate* tt)
{
    ElfUnloadQuiescence::ReadScope reader;
    U16 ttUUID = tt->GetUUID();
    if (ttUUID != 0) {
        return ttUUID;
    }
    std::lock_guard<std::mutex> lock(ttMutex);
    ttUUID = tt->GetUUID();
    if (ttUUID != 0) {
        return ttUUID;
    }
    auto res = typeTemplates.emplace(tt->GetName(), tt);
    if (!res.second) {
        ttUUID = res.first->second->GetUUID();
        tt->SetUUID(ttUUID);
        return ttUUID;
    }

    ttUUID = ttMaxUUID.fetch_add(1);
    tt->SetUUID(ttUUID);
    return ttUUID;
}
TypeInfoManager::GenericTiDesc* TypeInfoManager::InsertGenericTiDesc(GenericTiDesc& desc)
{
    return genericTypeInfoDescMap.InsertGenericTiDesc(desc);
}
TypeInfoManager::GenericTiDesc* TypeInfoManager::GetGenericTiDesc(GenericTiDesc& desc)
{
    return genericTypeInfoDescMap.GetGenericTiDesc(desc);
}

TypeInfoManager::GenericTiDesc* TypeInfoManager::GenericTiDescHashMap::GetGenericTiDesc(GenericTiDesc &desc)
{
    const U32 h = desc.GetHash();
    const size_t bucketIdx = h % buckets.size();
    auto &bucket = buckets[bucketIdx];
    bucket.rwLock.LockRead();
    auto it = bucket.maps.find(h);
    if (it != bucket.maps.end()) {
        for (auto descIt = it->second.begin(); descIt != it->second.end(); ++descIt) {
            if (**descIt == desc) {
                // Copy under the lock: the vector may be reallocated after unlock (UAF).
                GenericTiDesc* result = *descIt;
                bucket.rwLock.UnlockRead();
                return result;
            }
        }
    }
    bucket.rwLock.UnlockRead();
    return nullptr;
}

TypeInfoManager::GenericTiDesc* TypeInfoManager::GenericTiDescHashMap::InsertGenericTiDesc(GenericTiDesc &desc)
{
    const U32 h = desc.GetHash();
    const size_t bucketIdx = h % buckets.size();
    auto &bucket = buckets[bucketIdx];
    // Prepare the descriptor and its owned argument vector before taking the
    // bucket lock. Recheck under the lock because another creator may win.
    GenericTiDesc* newDesc = new (std::nothrow) GenericTiDesc(desc);
    CHECK_DETAIL(newDesc != nullptr, "fail to allocate GenericTiDesc");
    bucket.rwLock.LockWrite();
    auto it = bucket.maps.find(h);
    if (it != bucket.maps.end()) {
        for (auto descIt = it->second.begin(); descIt != it->second.end(); ++descIt) {
            if (**descIt == desc) {
                // Same as GetGenericTiDesc: copy under the lock to avoid UAF.
                GenericTiDesc* result = *descIt;
                bucket.rwLock.UnlockWrite();
                delete newDesc;
                return result;
            }
        }
    }
    bucket.maps[h].push_back(newDesc);
    bucket.rwLock.UnlockWrite();
    return newDesc;
}

void TypeInfoManager::GenericTiDescHashMap::RemoveInRange(uintptr_t begin, size_t size)
{
    RemoveForImage(begin, size, 0, {});
}

void TypeInfoManager::GenericTiDescHashMap::RemoveForImage(
    uintptr_t begin, size_t size, uintptr_t imageAddress, const std::unordered_set<TypeInfo*>& removed)
{
    CHECK_DETAIL(!ElfUnloadQuiescence::RetainsNativeImages(),
                 "published GenericDesc purge conflicts with process-lifetime image retention");
    auto inRange = [begin, size, imageAddress](const void* ptr) {
        uintptr_t address = reinterpret_cast<uintptr_t>(ptr);
        if (imageAddress != 0) { return ElfUnloadQuiescence::IsAddressInImage(address, imageAddress); }
        return address >= begin && address - begin < size;
    };
    for (auto& bucket : buckets) {
        bucket.rwLock.LockWrite();
        for (auto mapIt = bucket.maps.begin(); mapIt != bucket.maps.end();) {
            auto& descriptions = mapIt->second;
            for (auto descIt = descriptions.begin(); descIt != descriptions.end();) {
                GenericTiDesc* desc = *descIt;
                bool remove = inRange(desc->tt) || inRange(desc->typeInfo) || removed.count(desc->typeInfo) != 0;
                for (U32 idx = 0; !remove && idx < desc->argSize; ++idx) {
                    remove = inRange(desc->args[idx]) || removed.count(desc->args[idx]) != 0;
                }
                if (remove) {
                    delete desc;
                    descIt = descriptions.erase(descIt);
                } else {
                    ++descIt;
                }
            }
            if (descriptions.empty()) {
                mapIt = bucket.maps.erase(mapIt);
            } else {
                ++mapIt;
            }
        }
        bucket.rwLock.UnlockWrite();
    }
}

TypeInfoManager::GenericTiDescFastMap::Entry::Entry(
    U64 keyHash, TypeTemplate* keyTT, U32 keyArgSize, TypeInfo* keyArgs[], GenericTiDesc* value)
    : hash(keyHash), tt(keyTT), argSize(keyArgSize), args {}, desc(value)
{
    for (U32 idx = 0; idx < argSize; ++idx) {
        args[idx] = keyArgs[idx];
    }
}

bool TypeInfoManager::GenericTiDescFastMap::Entry::Matches(
    U64 keyHash, TypeTemplate* keyTT, U32 keyArgSize, TypeInfo* keyArgs[]) const
{
    if (hash != keyHash || tt != keyTT || argSize != keyArgSize) {
        return false;
    }
    for (U32 idx = 0; idx < argSize; ++idx) {
        if (args[idx] != keyArgs[idx]) {
            return false;
        }
    }
    return true;
}

TypeInfoManager::GenericTiDescFastMap::Table::Table(size_t tableCapacity)
    : capacity(tableCapacity), slots(new std::atomic<Entry*>[tableCapacity])
{
    CHECK_DETAIL(slots != nullptr, "fail to allocate generic TypeInfo fast map");
    for (size_t idx = 0; idx < capacity; ++idx) {
        slots[idx].store(nullptr, std::memory_order_relaxed);
    }
}

TypeInfoManager::GenericTiDescFastMap::Table::~Table()
{
    delete[] slots;
}

size_t TypeInfoManager::GenericTiDescFastMap::NormalizeCapacity(size_t capacity)
{
    size_t normalized = 8;
    while (normalized < capacity) {
        normalized <<= 1;
    }
    return normalized;
}

U64 TypeInfoManager::GenericTiDescFastMap::ComputeHash(
    TypeTemplate* tt, U32 argSize, TypeInfo* args[])
{
    constexpr U64 offsetBasis = 1469598103934665603ULL;
    constexpr U64 prime = 1099511628211ULL;
    U64 hash = offsetBasis;
    auto mix = [&hash](Uptr value) {
        hash ^= static_cast<U64>(value);
        hash *= prime;
    };
    mix(reinterpret_cast<Uptr>(tt));
    mix(argSize);
    for (U32 idx = 0; idx < argSize; ++idx) {
        mix(reinterpret_cast<Uptr>(args[idx]));
    }
    // FNV-1a ends in a multiply, so bit k of the result depends only on bits <= k of the mixed
    // values. TypeTemplate and TypeInfo addresses are 8-byte aligned, which kept the low three
    // bits constant for a given argSize: only one slot in eight could be a home slot and lookups
    // walked long linear-probe runs. Fold the high bits down (murmur3 fmix64) before the
    // power-of-two slot mask is applied.
    hash ^= hash >> 33;
    hash *= 0xff51afd7ed558ccdULL;
    hash ^= hash >> 33;
    hash *= 0xc4ceb9fe1a85ec53ULL;
    hash ^= hash >> 33;
    return hash;
}

TypeInfoManager::GenericTiDescFastMap::Entry* TypeInfoManager::GenericTiDescFastMap::FindInTable(
    Table* table, U64 hash, TypeTemplate* tt, U32 argSize, TypeInfo* args[])
{
    size_t slot = hash & (table->capacity - 1);
    for (size_t probe = 0; probe < table->capacity; ++probe) {
        Entry* entry = table->slots[slot].load(std::memory_order_acquire);
        if (entry == nullptr) {
            return nullptr;
        }
        if (entry->Matches(hash, tt, argSize, args)) {
            return entry;
        }
        slot = (slot + 1) & (table->capacity - 1);
    }
    return nullptr;
}

void TypeInfoManager::GenericTiDescFastMap::InsertIntoTable(Table* table, Entry* entry)
{
    size_t slot = entry->hash & (table->capacity - 1);
    for (size_t probe = 0; probe < table->capacity; ++probe) {
        if (table->slots[slot].load(std::memory_order_relaxed) == nullptr) {
            table->slots[slot].store(entry, std::memory_order_release);
            ++table->size;
            return;
        }
        slot = (slot + 1) & (table->capacity - 1);
    }
    CHECK_DETAIL(false, "generic TypeInfo fast map has no empty slot");
}

TypeInfoManager::GenericTiDescFastMap::GenericTiDescFastMap(size_t initialCapacity)
{
    Table* table = new (std::nothrow) Table(NormalizeCapacity(initialCapacity));
    CHECK_DETAIL(table != nullptr, "fail to allocate initial generic TypeInfo fast map");
    tables.push_back(table);
    activeTable.store(table, std::memory_order_release);
}

TypeInfoManager::GenericTiDescFastMap::~GenericTiDescFastMap()
{
    for (Table* table : tables) {
        delete table;
    }
    for (Entry* entry : entries) {
        delete entry;
    }
}

TypeInfoManager::GenericTiDesc* TypeInfoManager::GenericTiDescFastMap::Get(
    TypeTemplate* tt, U32 argSize, TypeInfo* args[], U64& observedGeneration) const
{
    if (argSize > MAX_INLINE_ARGS) {
        return nullptr;
    }
    observedGeneration = generation.load(std::memory_order_acquire);
    Table* table = activeTable.load(std::memory_order_acquire);
    U64 hash = ComputeHash(tt, argSize, args);
    Entry* entry = FindInTable(table, hash, tt, argSize, args);
    if (generation.load(std::memory_order_acquire) != observedGeneration) {
        return nullptr;
    }
    return entry == nullptr ? nullptr : entry->desc;
}

void TypeInfoManager::GenericTiDescFastMap::PublishResizedTable(size_t capacity)
{
    Table* oldTable = activeTable.load(std::memory_order_relaxed);
    Table* newTable = new (std::nothrow) Table(NormalizeCapacity(capacity));
    CHECK_DETAIL(newTable != nullptr, "fail to resize generic TypeInfo fast map");
    for (size_t idx = 0; idx < oldTable->capacity; ++idx) {
        Entry* entry = oldTable->slots[idx].load(std::memory_order_relaxed);
        if (entry != nullptr) {
            InsertIntoTable(newTable, entry);
        }
    }
    tables.push_back(newTable);
    activeTable.store(newTable, std::memory_order_release);
}

void TypeInfoManager::GenericTiDescFastMap::Insert(
    TypeTemplate* tt, U32 argSize, TypeInfo* args[], GenericTiDesc* desc, U64 expectedGeneration)
{
    if (argSize > MAX_INLINE_ARGS) {
        return;
    }
    std::lock_guard<std::mutex> lock(writerMutex);
    if (generation.load(std::memory_order_relaxed) != expectedGeneration) {
        return;
    }
    Table* table = activeTable.load(std::memory_order_relaxed);
    U64 hash = ComputeHash(tt, argSize, args);
    if (FindInTable(table, hash, tt, argSize, args) != nullptr) {
        return;
    }
    if ((table->size + 1) * 10 >= table->capacity * 7) {
        PublishResizedTable(table->capacity * 2);
        table = activeTable.load(std::memory_order_relaxed);
    }
    Entry* entry = new (std::nothrow) Entry(hash, tt, argSize, args, desc);
    CHECK_DETAIL(entry != nullptr, "fail to allocate generic TypeInfo fast map entry");
    entries.push_back(entry);
    InsertIntoTable(table, entry);
}

void TypeInfoManager::GenericTiDescFastMap::Invalidate()
{
    std::lock_guard<std::mutex> lock(writerMutex);
    Table* oldTable = activeTable.load(std::memory_order_relaxed);
    Table* emptyTable = new (std::nothrow) Table(oldTable->capacity);
    CHECK_DETAIL(emptyTable != nullptr, "fail to invalidate generic TypeInfo fast map");
    tables.push_back(emptyTable);
    activeTable.store(emptyTable, std::memory_order_release);
    generation.fetch_add(1, std::memory_order_acq_rel);
    // Unload invalidates the fast map; per-thread generic results go with it.
    TypeInfoLookupCache::Advance();
}

void TypeInfoManager::InvalidateGenericTypeInfoFastMap()
{
    genericTypeInfoFastMap.Invalidate();
}

TypeInfoManager::GenericTiDesc* TypeInfoManager::GetTypeInfo(TypeTemplate* tt, U32 argSize, TypeInfo* args[])
{
    GenericTiDesc desc(tt, argSize, args);
    GenericTiDesc* genericTiDesc = genericTypeInfoDescMap.GetGenericTiDesc(desc);
    if (genericTiDesc == nullptr) {
        genericTiDesc = genericTypeInfoDescMap.InsertGenericTiDesc(desc);
    }
    return genericTiDesc;
}

TypeInfo* TypeInfoManager::GetOrCreateTypeInfo(TypeTemplate* tt, U32 argSize, TypeInfo* args[])
{
#if defined(MRT_HAS_TYPEINFO_LOOKUP_CACHE)
    TypeInfo* cached = TypeInfoLookupCache::LookupGeneric(tt, argSize, args);
    if (LIKELY(cached != nullptr)) {
        return cached;
    }
#endif
    return GetOrCreateTypeInfoSlow(tt, argSize, args);
}

// Only published (INITED) instantiations are remembered per thread; the owner
// of an in-progress creation still gets its unpublished TypeInfo uncached.
ATTR_NO_INLINE TypeInfo* TypeInfoManager::GetOrCreateTypeInfoSlow(TypeTemplate* tt, U32 argSize, TypeInfo* args[])
{
    MRT_TYPEINFO_LOOKUP_SLOW_PATH(GENERIC);
    // Sampled before the fast map is read; see TypeInfoLookupCache.
    const U64 lookupEpoch = TypeInfoLookupCache::Epoch();
    ElfUnloadQuiescence::ReadScope reader;
    U64 fastMapGeneration = 0;
    GenericTiDesc* fastTypeInfoDesc = genericTypeInfoFastMap.Get(tt, argSize, args, fastMapGeneration);
    if (fastTypeInfoDesc != nullptr) {
        TypeInfoLookupCache::FillGeneric(tt, argSize, args, fastTypeInfoDesc->typeInfo, lookupEpoch);
        return fastTypeInfoDesc->typeInfo;
    }
    auto typeInfoDesc = GetTypeInfo(tt, argSize, args);
    if (typeInfoDesc->IsInited()) {
        genericTypeInfoFastMap.Insert(tt, argSize, args, typeInfoDesc, fastMapGeneration);
        TypeInfoLookupCache::FillGeneric(tt, argSize, args, typeInfoDesc->typeInfo, lookupEpoch);
        return typeInfoDesc->typeInfo;
    }
    const U32 currentTid = static_cast<U32>(GetTid());
    // NOTE: currentTid is used as a "who owns this creation" token. GetTid() returns the OS
    // thread id, which the OS can recycle after a thread exits; in principle a recycled id could
    // match the `IsIniting() && tid == currentTid` branch for an unrelated new thread and let it
    // observe a half-initialized typeInfo (offsets/fieldAddr not yet filled). This is not
    // reachable under the current model because runtime creation aborts on failure and threads
    // are never force-killed. If this is ever hardened, replace the token with a non-recyclable
    // one (a thread-local monotonic id, or the Mutator*).
    do {
        if (typeInfoDesc->IsInited()) {
            genericTypeInfoFastMap.Insert(tt, argSize, args, typeInfoDesc, fastMapGeneration);
            TypeInfoLookupCache::FillGeneric(tt, argSize, args, typeInfoDesc->typeInfo, lookupEpoch);
            return typeInfoDesc->typeInfo;
        }
        if (typeInfoDesc->IsIniting() && typeInfoDesc->tid.load() == currentTid) {
            return typeInfoDesc->typeInfo;
        }
        if (typeInfoDesc->tid.load() == currentTid && typeInfoDesc->IsNotCreated()) {
            CreatedTypeInfo(typeInfoDesc, tt, argSize, args);
            continue;
        }
        // Only the owning thread reads an unpublished typeInfo. Other threads
        // wait for the release/acquire INITED publication without busy-spinning.
        sched_yield();
    } while (true);
}

void TypeInfoManager::CreatedTypeInfoImpl(GenericTiDesc* &tiDesc, TypeTemplate* tt, U32 argSize, TypeInfo* args[])
{
    CString typeInfoName = tt->GetTypeInfoName(argSize, args);
    TypeInfo* newTypeInfo = reinterpret_cast<TypeInfo*>(Allocate(sizeof(TypeInfo)));
    size_t nameSize = typeInfoName.Length() + 1;
    uintptr_t nameAddr = Allocate(nameSize);
    MapleRuntime::MemoryCopy(nameAddr, nameSize, reinterpret_cast<uintptr_t>(typeInfoName.Str()), nameSize);
    newTypeInfo->SetName(reinterpret_cast<const char*>(nameAddr));

    newTypeInfo->SetType(tt->GetType());
    newTypeInfo->SetFlag(tt->GetFlag());
    newTypeInfo->SetValidInheritNum(tt->GetValidInheritNum());
    newTypeInfo->SetvExtensionDataStart(tt->GetvExtensionDataStart());
    newTypeInfo->SetSourceGeneric(tt);
    // genericArgs
    size_t genericArgsSize = argSize * sizeof(TypeInfo*);
    uintptr_t genericArgsAddr = Allocate(genericArgsSize);
    MapleRuntime::MemoryCopy(genericArgsAddr, genericArgsSize, reinterpret_cast<uintptr_t>(args), genericArgsSize);
    newTypeInfo->SetGenericArgs(reinterpret_cast<TypeInfo**>(genericArgsAddr));
    tiDesc->typeInfo = newTypeInfo;
    tiDesc->SetTypeInfoStatus(TypeInfoStatus::TYPEINFO_INITING);

    U16 fieldNum = tt->GetFieldNum();
    U16 typeArgNum = tt->GetTypeArgNum();
    if (tt->IsCFunc()) {
        typeArgNum = argSize;
    } else if (tt->IsTuple() || tt->IsFunc() || tt->IsRawArray()) {
        fieldNum = argSize;
        typeArgNum = argSize;
    } else if (tt->IsVArray()) {
        LOG(RTLOG_FATAL, "Instantiate TypeInfo for VArray is not supported");
    }

    U32 ptrSize = sizeof(void*);
    newTypeInfo->SetFieldNum(fieldNum);
    newTypeInfo->SetTypeArgNum(typeArgNum);
    if (tt->IsArrayType() || tt->IsCPointer()) {
        // args stores the component typeInfo of the array or cpointer.
        TypeInfo* componentTypeTi = args[0];
        newTypeInfo->SetComponentTypeInfo(componentTypeTi);
        newTypeInfo->SetInstanceSize(ptrSize);
        newTypeInfo->SetAlign(ptrSize);
        AddTypeInfo(newTypeInfo);
        return;
    } else if (tt->IsCFunc()) {
        newTypeInfo->SetInstanceSize(ptrSize);
        newTypeInfo->SetAlign(ptrSize);
        AddTypeInfo(newTypeInfo);
        return;
    }
    U32* offsets = reinterpret_cast<U32*>(Allocate(fieldNum * sizeof(U32)));
    newTypeInfo->SetOffsets(offsets);
    newTypeInfo->SetFieldAddr(reinterpret_cast<TypeInfo**>(Allocate(fieldNum * TYPEINFO_PTR_SIZE)));
}

void TypeInfoManager::PublishSuperTypeInfo(TypeInfo* ti, TypeInfo* super)
{
    ti->SetSuperTypeInfo(super);
    // A thread that reached `ti` before this store may have remembered a
    // subtype answer computed from the empty super chain. Advancing the epoch
    // after the store retires that answer: its next query recomputes, and a
    // reader that observes the new epoch also observes the super written here.
    TypeInfoLookupCache::Advance();
}

void TypeInfoManager::FillRemainingField(GenericTiDesc* &tiDesc, TypeTemplate* tt, U32 argSize, TypeInfo* args[])
{
    TypeInfo* newTypeInfo = tiDesc->typeInfo;
    FillOffsets(newTypeInfo, tt, argSize, args);
    CalculateGCTib(newTypeInfo);
    TypeInfo* super = tt->GetSuperTypeInfo(argSize, args);
    PublishSuperTypeInfo(newTypeInfo, super);
    AddTypeInfo(newTypeInfo);
    AddMTable(tt, newTypeInfo, argSize, args);
    if (tt->ReflectInfoIsNull()) {
        return;
    }
    if (tt->IsEnum() || tt->IsTempEnum()) {
        ParseEnumInfo(tt, argSize, args, newTypeInfo);
    } else {
        FillReflectInfo(tt, newTypeInfo);
    }
}

// Helper method to copy parameter information
void TypeInfoManager::CopyParameterInfos(MethodInfo* ttMethodInfo, MethodInfo* tiMethodInfo)
{
    U16 actualParamNum = ttMethodInfo->GetNumOfActualParameterInfos();
    if (actualParamNum == 0) {
        return;
    }
    uintptr_t paramInfosAddr = Allocate(sizeof(ParameterInfo) * actualParamNum);
    Uptr ttParamInfoStart = ttMethodInfo->GetActualParameterInfos();
    MapleRuntime::MemoryCopy(paramInfosAddr, sizeof(ParameterInfo) * actualParamNum,
        ttParamInfoStart, sizeof(ParameterInfo) * actualParamNum);
    ParameterInfo* tiParamInfos = reinterpret_cast<ParameterInfo*>(paramInfosAddr);
    tiMethodInfo->SetActualParameterInfos(reinterpret_cast<Uptr>(tiParamInfos));
    for (U32 paraIdx = 0; paraIdx < actualParamNum; ++paraIdx) {
        ParameterInfo* ttParamInfo = ttMethodInfo->GetActualParameterInfo(paraIdx, true);
        ParameterInfo* tiParamInfo = tiMethodInfo->GetActualParameterInfo(paraIdx, true);
        tiParamInfo->SetName(ttParamInfo->GetName());
    }
}

// Helper method to copy method information
void TypeInfoManager::CopyMethodInfo(MethodInfo* ttMethodInfo, MethodInfo* tiMethodInfo, TypeInfo* ti)
{
    MapleRuntime::MemoryCopy(reinterpret_cast<uintptr_t>(tiMethodInfo), sizeof(MethodInfo),
        reinterpret_cast<uintptr_t>(ttMethodInfo), sizeof(MethodInfo));
    tiMethodInfo->SetDeclaringTypeInfo(ti);
    tiMethodInfo->SetMethodName(ttMethodInfo->GetMethodName());
    tiMethodInfo->SetGenericParameterInfos(reinterpret_cast<Uptr>(ttMethodInfo->GetGenericParameterInfos()));
    CopyParameterInfos(ttMethodInfo, tiMethodInfo);
}

void TypeInfoManager::FillReflectInfo(TypeTemplate *tt, TypeInfo *ti)
{
    ReflectInfo* ttReflectInfo = tt->GetReflectInfo();
    if (!tt->ReflectIsEnable()) {
        ti->SetReflectInfo(ttReflectInfo);
        return;
    }
    if (ttReflectInfo == nullptr) {
        return;
    }
    size_t reflectInfoSize = sizeof(ReflectInfo);
    reflectInfoSize += ttReflectInfo->GetNumOfInstanceFieldInfos() * sizeof(DataRefOffset64<InstanceFieldInfo>);
    reflectInfoSize += ttReflectInfo->GetNumOfStaticFieldInfos() * sizeof(DataRefOffset64<StaticFieldInfo>);
    reflectInfoSize += ttReflectInfo->GetNumOfInstanceMethodInfos() * sizeof(DataRefOffset64<MethodInfo>);
    reflectInfoSize += ttReflectInfo->GetNumOfStaticMethodInfos() * sizeof(DataRefOffset64<MethodInfo>);
    uintptr_t reflectInfoAddr = Allocate(reflectInfoSize);
    MapleRuntime::MemoryCopy(reflectInfoAddr, reflectInfoSize,
        reinterpret_cast<uintptr_t>(ttReflectInfo), reflectInfoSize);
    // The fieldInfo does not need to be copied,
    // and the fieldInfo obtained directly from the reflectInfo in TypeTemplate
    ReflectInfo* tiReflectInfo = reinterpret_cast<ReflectInfo*>(reflectInfoAddr);
    tiReflectInfo->SetFieldNames(ttReflectInfo->GetFieldNames());
    tiReflectInfo->SetDeclaringGenericTypeInfo(reinterpret_cast<GenericTypeInfo*>(
            ttReflectInfo->GetDeclaringGenericTypeInfo()));
    for (U32 idx = 0; idx < ttReflectInfo->GetNumOfInstanceMethodInfos(); ++idx) {
        uintptr_t methodInfoAddr = Allocate(sizeof(MethodInfo));
        MethodInfo* ttMethodInfo = ttReflectInfo->GetInstanceMethodInfo(idx);
        MethodInfo* tiMethodInfo = reinterpret_cast<MethodInfo*>(methodInfoAddr);
        CopyMethodInfo(ttMethodInfo, tiMethodInfo, ti);
        tiReflectInfo->SetInstanceMethodInfo(idx, tiMethodInfo);
    }

    for (U32 idx = 0; idx < ttReflectInfo->GetNumOfStaticMethodInfos(); ++idx) {
        uintptr_t methodInfoAddr = Allocate(sizeof(MethodInfo));
        MethodInfo* ttMethodInfo = ttReflectInfo->GetStaticMethodInfo(idx);
        MethodInfo* tiMethodInfo = reinterpret_cast<MethodInfo*>(methodInfoAddr);
        CopyMethodInfo(ttMethodInfo, tiMethodInfo, ti);
        tiReflectInfo->SetStaticMethodInfo(idx, tiMethodInfo);
    }
    ti->SetReflectInfo(tiReflectInfo);
}

void TypeInfoManager::InitAnyAndObjectType()
{
    std::lock_guard<std::recursive_mutex> lock(tiMutex);
    if (anyTi == nullptr) {
        auto it = nonGenericTypeInfos.find(CString("std.core:Any").Str());
        if (it != nonGenericTypeInfos.end()) {
            anyTi = it->second;
        }
    }

    if (objectTi == nullptr) {
        auto it = nonGenericTypeInfos.find(CString("std.core:Object").Str());
        if (it != nonGenericTypeInfos.end()) {
            objectTi = it->second;
        }
    }
}

void TypeInfoManager::CreatedTypeInfo(GenericTiDesc* &tiDesc, TypeTemplate* tt, U32 argSize, TypeInfo* args[])
{
    // Subtype answers involving the unpublished TypeInfo are not remembered.
    TypeInfoLookupCache::ConstructionScope construction;
    {
        // A static registration can claim the key before the creator installs
        // its header; then the caller waits for that registration's INITED.
        std::lock_guard<std::recursive_mutex> lock(tiMutex);
        if (!tiDesc->IsNotCreated()) {
            return;
        }
        CreatedTypeInfoImpl(tiDesc, tt, argSize, args);
    }
    if (!tt->IsArrayType() && !tt->IsCPointer() && !tt->IsCFunc()) {
        FillRemainingField(tiDesc, tt, argSize, args);
    }
    std::lock_guard<std::recursive_mutex> lock(tiMutex);
    BindPendingAliasesNoLock(tiDesc);
    if (tiDesc->typeInfo->IsGenericTypeInfo()) {
        LoaderManager::GetInstance()->RecordTypeInfo(tiDesc->typeInfo);
    }
    tiDesc->SetTypeInfoStatus(TypeInfoStatus::TYPEINFO_INITED);
}

bool TypeInfoManager::IsEnumInfoReady(TypeTemplate* tt, TypeInfo* ti)
{
    if (ti->GetEnumInfo() != nullptr && ti->GetEnumInfo()->IsParsed()) {
        return true;
    }
    return false;
}

EnumInfo* TypeInfoManager::AllocateEnumInfo(EnumInfo* ttEnumInfo)
{
    size_t enumInfoSize = sizeof(EnumInfo);
    enumInfoSize += ttEnumInfo->GetNumOfInstanceMethodInfos() * sizeof(DataRefOffset64<MethodInfo>);
    enumInfoSize += ttEnumInfo->GetNumOfStaticMethodInfos() * sizeof(DataRefOffset64<MethodInfo>);
    // In early versions of enumInfo, there was no enum constructor's annotations field.
    // To ensure compatibility, enum constructor's annotations are processed only when
    // the reflect version is >= 2.
    if (ttEnumInfo->GetReflectVersion() >= 2) {
        enumInfoSize += ttEnumInfo->GetNumOfEnumCtor() * sizeof(Uptr);
    }
    uintptr_t enumInfoAddr = Allocate(enumInfoSize);
    MapleRuntime::MemoryCopy(enumInfoAddr, enumInfoSize,
        reinterpret_cast<uintptr_t>(ttEnumInfo), enumInfoSize);
    return reinterpret_cast<EnumInfo*>(enumInfoAddr);
}

EnumDebugInfo* TypeInfoManager::AllocateEnumDebugInfo(EnumInfo* ttEnumInfo)
{
    size_t enumDebugInfoSize = sizeof(EnumDebugInfo);
    uintptr_t enumDebugInfoAddr = Allocate(enumDebugInfoSize);
    MapleRuntime::MemoryCopy(enumDebugInfoAddr, enumDebugInfoSize,
        reinterpret_cast<uintptr_t>(ttEnumInfo), enumDebugInfoSize);
    return reinterpret_cast<EnumDebugInfo*>(enumDebugInfoAddr);
}

void TypeInfoManager::SetEnumConstructors(EnumDebugInfo* enumDebugInfo, EnumInfo* ttEnumInfo,
                                          U32 argSize, TypeInfo* args[])
{
    U32 enumCtorNum = ttEnumInfo->GetNumOfEnumCtor();
    size_t sizeOfEnumCtors = enumCtorNum * sizeof(EnumCtorInfo);
    uintptr_t enumCtorInfoAddr = Allocate(sizeOfEnumCtors);
    MapleRuntime::MemoryCopy(enumCtorInfoAddr, sizeOfEnumCtors,
        reinterpret_cast<uintptr_t>(ttEnumInfo->GetEnumCtor(0)), sizeOfEnumCtors);
    enumDebugInfo->SetEnumCtors(reinterpret_cast<void*>(enumCtorInfoAddr));

    for (U32 idx = 0; idx < enumCtorNum; ++idx) {
        EnumCtorInfo* ctor = enumDebugInfo->GetEnumCtor(idx);
        ctor->SetName(ttEnumInfo->GetEnumCtor(idx)->GetName());
        void* fn = reinterpret_cast<void*>(ctor->GetCtorFn());
        if (fn == nullptr) {
            continue;
        }
        TypeInfo* enumTi = reinterpret_cast<TypeInfo*>(TypeTemplate::ExecuteGenericFunc(fn, argSize, args));
        ctor->SetTypeInfo(enumTi);
    }
}

void TypeInfoManager::SetMethodInfos(EnumInfo* enumInfo, EnumInfo* ttEnumInfo, TypeInfo* ti)
{
    for (U32 idx = 0; idx < ttEnumInfo->GetNumOfInstanceMethodInfos(); ++idx) {
        uintptr_t methodInfoAddr = Allocate(sizeof(MethodInfo));
        MethodInfo* ttMethodInfo = ttEnumInfo->GetInstanceMethodInfo(idx);
        MethodInfo* tiMethodInfo = reinterpret_cast<MethodInfo*>(methodInfoAddr);
        CopyMethodInfo(ttMethodInfo, tiMethodInfo, ti);
        enumInfo->SetInstanceMethodInfo(idx, tiMethodInfo);
    }

    for (U32 idx = 0; idx < ttEnumInfo->GetNumOfStaticMethodInfos(); ++idx) {
        uintptr_t methodInfoAddr = Allocate(sizeof(MethodInfo));
        MethodInfo* ttMethodInfo = ttEnumInfo->GetStaticMethodInfo(idx);
        MethodInfo* tiMethodInfo = reinterpret_cast<MethodInfo*>(methodInfoAddr);
        CopyMethodInfo(ttMethodInfo, tiMethodInfo, ti);
        enumInfo->SetStaticMethodInfo(idx, tiMethodInfo);
    }
}

void TypeInfoManager::ParseEnumInfo(TypeTemplate* tt, U32 argSize, TypeInfo* args[], TypeInfo* ti)
{
#ifdef __arm__
    return;
#endif
    EnumInfo* ttEnumInfo = tt->GetEnumInfo();
    if (ttEnumInfo == nullptr || IsEnumInfoReady(tt, ti) || tt->IsEnumCtor()) {
        return;
    }
    if (!tt->ReflectIsEnable()) {
        EnumDebugInfo* enumDebugInfo = AllocateEnumDebugInfo(ttEnumInfo);
        ti->SetEnumDebugInfo(enumDebugInfo);
        SetEnumConstructors(enumDebugInfo, ttEnumInfo, argSize, args);
        return;
    }
    EnumInfo* enumInfo = AllocateEnumInfo(ttEnumInfo);
    SetEnumConstructors(enumInfo->GetEnumDebugInfo(), ttEnumInfo, argSize, args);
    if (!tt->ReflectIsEnable() || ttEnumInfo->GetReflectVersion() == 0) {
        enumInfo->SetParsed();
        ti->SetEnumInfo(enumInfo);
        return;
    }
    enumInfo->SetDeclaringGenericTypeInfo(reinterpret_cast<GenericTypeInfo*>(
        ttEnumInfo->GetDeclaringGenericTypeInfo()));
    SetMethodInfos(enumInfo, ttEnumInfo, ti);
    enumInfo->SetParsed();
    ti->SetEnumInfo(enumInfo);
}

void TypeInfoManager::AddMTable(TypeTemplate* tt, TypeInfo* newTypeInfo, U32 argSize, TypeInfo* args[])
{
    LoaderManager::GetInstance()->GetLoader()->VisitExtensionData(newTypeInfo,
        [argSize, args, newTypeInfo, this](ExtensionData* extensionData) {
        void* whereCondFn = reinterpret_cast<void*>(extensionData->GetWhereCondFn());
        uintptr_t matched = false;
        if (whereCondFn == nullptr) {
            matched = true;
        } else {
            // &0x1: The compiler returns the lower byte of rax, but the runtime must accept it using 64 bits.
            matched = reinterpret_cast<uintptr_t>(TypeTemplate::ExecuteGenericFunc(whereCondFn, argSize, args)) & 0x1;
        }
        if (matched) {
            TypeInfo* itf = extensionData->GetInterfaceTypeInfo(argSize, args);
            AddTypeInfo(itf);
            newTypeInfo->AddMTable(itf, extensionData);
        }
        return false;
        }, tt);
}

#ifdef __arm__
void TypeInfoManager::CalculateGCTib(TypeInfo* typeInfo)
{
    CString gcTibStr = typeGCInfo.GetGCTibStr(typeInfo);
    size_t len = gcTibStr.Length();
    GCTib gcTib;
    constexpr uint8_t alignSize = sizeof(uint64_t);
    // create StdGCTib
    U16 num = MRT_ALIGN(gcTibStr.Length(), alignSize) / alignSize;
    U16 needSpace = sizeof(U32) + sizeof(U8) * num;
    StdGCTib* stdGCTib = reinterpret_cast<StdGCTib*>(Allocate(needSpace));
    stdGCTib->nBitmapWords = num;
    U8 value = 0;
    size_t curIdx = 0;
    for (size_t idx = 0; idx < len; ++idx) {
        if (gcTibStr[idx] == '1') {
            value |= 1 << (idx % alignSize);
        }
        if ((idx + 1) % alignSize == 0) {
            stdGCTib->bitmapWords[curIdx++] = value;
            value = 0;
        }
    }
    if (len % alignSize != 0) {
        stdGCTib->bitmapWords[curIdx] = value;
    }
    gcTib.gctib = stdGCTib;
    typeInfo->SetGCTib(gcTib);
}
#else
void TypeInfoManager::CalculateGCTib(TypeInfo* typeInfo)
{
    CString gcTibStr = typeGCInfo.GetGCTibStr(typeInfo);
    size_t len = gcTibStr.Length();
    GCTib gcTib;
    constexpr uint8_t bitmapWordLength = 64;
    constexpr uint8_t alignSize = sizeof(uint64_t);
    if (len < bitmapWordLength) {
        U64 value = 0;
        for (size_t idx = 0; idx < len; ++idx) {
            if (gcTibStr[idx] == '1') {
                value |= (U64)1 << idx;
            }
        }
        value |= (U64)1 << (bitmapWordLength - 1);
        gcTib.tag = value;
        typeInfo->SetGCTib(gcTib);
    } else {
        // create StdGCTib
        // NOTE: If length is not divided by alignSize, special processing
        // is required for the assignment of num and bitmapWords.
        U16 num = MRT_ALIGN(gcTibStr.Length(), alignSize) / alignSize;
        U16 needSpace = sizeof(U32) + sizeof(U8) * num;
        StdGCTib* stdGCTib = reinterpret_cast<StdGCTib*>(Allocate(needSpace));
        stdGCTib->nBitmapWords = num;
        U8 value = 0;
        size_t curIdx = 0;
        for (size_t idx = 0; idx < len; ++idx) {
            if (gcTibStr[idx] == '1') {
                value |= 1 << (idx % alignSize);
            }
            if ((idx + 1) % alignSize == 0) {
                stdGCTib->bitmapWords[curIdx++] = value;
                value = 0;
            }
        }
        if (len % alignSize != 0) {
            stdGCTib->bitmapWords[curIdx] = value;
        }
        gcTib.gctib = stdGCTib;
        typeInfo->SetGCTib(gcTib);
    }
}
#endif

void TypeInfoManager::FillOffsets(TypeInfo* newTypeInfo, TypeTemplate* tt, U32 argSize, TypeInfo* args[])
{
    U32 instanceSize = 0;
    U8 align = 1; // If the field is empty, align is 1.
    bool hasRefField = false;
    U32 offset = 0;
    U32* offsets = newTypeInfo->GetFieldOffsets();
    if (tt->IsTuple() || tt->IsFunc()) {
        for (U32 fieldIdx = 0; fieldIdx < argSize; ++fieldIdx) {
            TypeInfo* fieldTi = args[fieldIdx];
            newTypeInfo->SetFieldType(fieldIdx, fieldTi);
            // Nothing and Unit type, size is 0
            if (fieldTi->IsNothing() || fieldTi->IsUnit()) {
                continue;
            }
            if (fieldTi->IsRef() || fieldTi->HasRefField()) {
                hasRefField = true;
            }
            U8 fieldTiAlign = fieldTi->IsRef() ? sizeof(BaseObject*) : fieldTi->GetAlign();
            offset = MRT_ALIGN(offset, fieldTiAlign);
            offsets[fieldIdx] = offset;
            align = align > fieldTiAlign ? align : fieldTiAlign;
            offset += TypeInfoManager::GetTypeSize(fieldTi);
        }
    } else {
        U32 fieldNum = tt->GetFieldNum();
        for (U16 fieldIdx = 0; fieldIdx < fieldNum; ++fieldIdx) {
            TypeInfo* fieldTi = tt->GetFieldType(fieldIdx, argSize, args);
            newTypeInfo->SetFieldType(fieldIdx, fieldTi);
            // Nothing and Unit type, size is 0
            if (fieldTi->IsNothing() || fieldTi->IsUnit()) {
                continue;
            }
            if (fieldTi->IsRef() || fieldTi->HasRefField()) {
                hasRefField = true;
            }
            U8 fieldTiAlign = fieldTi->IsRef() ? sizeof(BaseObject*) : fieldTi->GetAlign();
            offset = MRT_ALIGN(offset, fieldTiAlign);
            offsets[fieldIdx] = offset;
            align = align > fieldTiAlign ? align : fieldTiAlign;
            offset += TypeInfoManager::GetTypeSize(fieldTi);
        }
    }
    if (hasRefField) {
        newTypeInfo->SetFlagHasRefField();
    }
    if (newTypeInfo->IsRef()) {
        newTypeInfo->SetAlign(TYPEINFO_PTR_SIZE);
    } else {
        newTypeInfo->SetAlign(align);
    }
    instanceSize = MRT_ALIGN(offset, align);
    if (newTypeInfo->IsSyncClass()) {
        newTypeInfo->SetInstanceSize(CJFuture::SYNC_OBJECT_SIZE - 8); // the size of sync object payload
    } else {
        newTypeInfo->SetInstanceSize(instanceSize);
    }
}

U32 TypeInfoManager::GetTypeSize(TypeInfo* ti)
{
    I8 type = ti->GetType();
    switch (type) {
        case TypeKind::TYPE_KIND_NOTHING:
        case TypeKind::TYPE_KIND_UNIT:
            return 0;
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
        case TypeKind::TYPE_KIND_FLOAT16:
        case TypeKind::TYPE_KIND_FLOAT32:
        case TypeKind::TYPE_KIND_FLOAT64:
        case TypeKind::TYPE_KIND_CSTRING:
        case TypeKind::TYPE_KIND_CPOINTER:
        case TypeKind::TYPE_KIND_CFUNC: {
            return ti->GetInstanceSize();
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
            return sizeof(BaseObject*);
        }
        case TypeKind::TYPE_KIND_ENUM: {
            U16 fieldNum = ti->GetFieldNum();
            // The FE is to record the empty struct, and set instanceSize to 1.
            if (fieldNum == 0) {
                return ti->GetInstanceSize();
            }
            U32 totalSize = 0;
            for (U16 idx = 0; idx < fieldNum; ++idx) {
                TypeInfo* fieldTi = ti->GetFieldType(idx);
                // skip Nothing and Unit type, because size is 0
                if (fieldTi->IsNothing() || fieldTi->IsUnit()) {
                    continue;
                }
                U8 fieldTiAlign = fieldTi->IsRef() ? sizeof(BaseObject*) : fieldTi->GetAlign();
                totalSize = MRT_ALIGN(totalSize, fieldTiAlign);
                totalSize += GetTypeSize(fieldTi);
            }
            return MRT_ALIGN(totalSize, ti->GetAlign());
        }
        case TypeKind::TYPE_KIND_TUPLE:
        case TypeKind::TYPE_KIND_STRUCT: {
            U16 fieldNum = ti->GetFieldNum();
            U32 totalSize = 0;
            for (U16 idx = 0; idx < fieldNum; ++idx) {
                TypeInfo* fieldTi = ti->GetFieldType(idx);
                // skip Nothing and Unit type, because size is 0
                if (fieldTi->IsNothing() || fieldTi->IsUnit()) {
                    continue;
                }
                U8 fieldTiAlign = fieldTi->IsRef() ? sizeof(BaseObject*) : fieldTi->GetAlign();
                totalSize = MRT_ALIGN(totalSize, fieldTiAlign);
                totalSize += GetTypeSize(fieldTi);
            }
            return MRT_ALIGN(totalSize, ti->GetAlign());
        }
        case TypeKind::TYPE_KIND_VARRAY: {
            U16 fieldNum = ti->GetFieldNum();
            TypeInfo* componentTi = ti->GetComponentTypeInfo();
            U16 align = componentTi->GetAlign();
            U32 totalSize = 0;
            for (U16 idx = 0; idx < fieldNum; ++idx) {
                totalSize = MRT_ALIGN(totalSize, align);
                totalSize += GetTypeSize(componentTi);
            }
            return MRT_ALIGN(totalSize, align);
        }
        default:
            LOG(RTLOG_FATAL, "TypeInfoManager::GetTypeSize no type matched type: %d", type);
    }
    return 0;
}

uintptr_t TypeInfoManager::Allocate(size_t size)
{
    // ATTR_PACKED(4) documents 4-byte layout; StateWord
    // require tip & (ADDRESS_ALIGN_MASK=7) == 0 (8-byte). Align arena steps to 8 on all
    // platforms so tip addresses stay gate-plausible (tipwho: mis8≈908/920 without this).
    // 8 also satisfies 4. sizeof(TypeInfo)=96 is already 8-aligned; name/args pads ≤7 B each.
    size = MRT_ALIGN(size, 8);
    // position, endAddress and mmapList describe one allocator state. Keep
    // the fit check, optional growth, and cursor advance in one transaction so
    // concurrent TypeInfo creators cannot publish overlapping arena ranges or
    // reset the cursor into a segment installed by another thread.
    std::lock_guard<std::mutex> lock(allocationMutex);
    uintptr_t current = position.load(std::memory_order_relaxed);
    if (current > endAddress || size > endAddress - current) {
        // A single metadata object may exceed the normal 1 MiB segment.
        NewMMap(size > mapMemory ? size : mapMemory);
        current = position.load(std::memory_order_relaxed);
    }
    position.store(current + size, std::memory_order_relaxed);
    return current;
}
MTableDesc* TypeInfoManager::AllocateMTableDesc(ArchUInt bitmap)
{
    // The arena's low-48-bit seal keeps the short-bitmap marker clear.
    // Retire member resources in place on unload/Fini; storage remains in the arena.
    constexpr size_t alignment = alignof(MTableDesc);
    uintptr_t address = MRT_ALIGN(Allocate(sizeof(MTableDesc) + alignment - 1), alignment);
    return new (reinterpret_cast<void*>(address)) MTableDesc(bitmap);
}
} // namespace MapleRuntime
