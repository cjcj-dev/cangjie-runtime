// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include <algorithm>
#include <limits>
#include <cstddef>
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

#ifdef CJCJ_SELFHOST_LOADER_ELF
extern "C" uint64_t _CN9rt_loader13tiRangesBuildHmmm(uint64_t src, uint64_t count, uint64_t dst);
#endif

#ifdef CJCJ_SELFHOST_LOADER
extern "C" {
uint64_t _CN9rt_loader10tiTypeSizeHm(uint64_t ti);
uint64_t _CN9rt_loader11tiLayoutAddHmmjm(uint64_t state, uint64_t ti, uint32_t index, uint64_t field);
uint64_t _CN9rt_loader12tiLayoutArgsHmmjm(uint64_t state, uint64_t ti, uint32_t count, uint64_t args);
uint64_t _CN9rt_loader14tiLayoutFinishHmmj(uint64_t state, uint64_t ti, uint32_t syncPayload);
uint32_t _CN9rt_loader12tiGcTibSlotsHm(uint64_t ti);
uint64_t _CN9rt_loader12tiGcTibBuildHmm(uint64_t ti, uint64_t bits);
uint32_t _CN9rt_loader9tiKeyHashHjmj(uint32_t templateUuid, uint64_t ids, uint32_t count);
uint32_t _CN9rt_loader13tiKeyIdsEqualHmmj(uint64_t lhs, uint64_t rhs, uint32_t count);
uint64_t _CN9rt_loader16tiMethodInfoCopyHmmm(uint64_t dst, uint64_t src, uint64_t declaringTi);
uint64_t _CN9rt_loader20tiParameterInfosCopyHmmm(uint64_t dst, uint64_t src, uint64_t infos);
}
#endif

namespace MapleRuntime {
#ifdef CJCJ_SELFHOST_LOADER
struct ParameterInfoLayout {
    static_assert(offsetof(ParameterInfo, name) == 0, "ParameterInfo name offset must match PI_OFF_NAME");
};

namespace {
// State of one `FillOffsets` walk, shared with `rt_loader/src/type_layout.cj`.
struct TypeLayoutState {
    U32 offset = 0;
    U32 align = 1; // If the field is empty, align is 1.
    U32 hasRefField = 0;
};
static_assert(offsetof(TypeLayoutState, offset) == 0 && offsetof(TypeLayoutState, align) == 4 &&
    offsetof(TypeLayoutState, hasRefField) == 8, "TypeLayoutState offsets");
static_assert(sizeof(MethodInfo) == 64 && sizeof(ParameterInfo) == 32, "method metadata sizes");
static_assert(sizeof(TypeInfo*) == 8 && sizeof(U32) == 4, "type layout units");

// `type_layout.cj` reports failures as values with the top bit set.
constexpr uint64_t TYPE_LAYOUT_ERROR = 1ULL << 63;

void CheckTypeLayout(uint64_t result)
{
    if (UNLIKELY(result >= TYPE_LAYOUT_ERROR)) {
        LOG(RTLOG_FATAL, "TypeInfoManager::GetTypeSize no type matched type: %d", static_cast<I8>(result));
    }
}
} // namespace
#else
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
    // fieldNum is only 16 bits. Advance by the complete ABI extent even
    // when there are no references to visit.
    curSize = MRT_ALIGN(curSize, ti->GetAlign());
    const U32 bytes = ti->GetInstanceSize();
    if (!ti->HasRefField() || bytes == 0) {
        curSize += bytes;
        return;
    }
    TypeInfo* componentTi = ti->GetComponentTypeInfo();
    const U32 stride = TypeInfoManager::GetTypeSize(componentTi);
    CHECK_DETAIL(stride != 0 && bytes % stride == 0, "Invalid VArray component size");
    for (U32 idx = 0; idx < bytes / stride; ++idx) {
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
    gcTibStr = CString((static_cast<size_t>(ti->GetInstanceSize()) + ptrSize - 1) / ptrSize, '0');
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
#endif // CJCJ_SELFHOST_LOADER

void TypeInfoManager::GenericTiDesc::ResolveKey()
{
    auto& manager = TypeInfoManager::GetTypeInfoManager();
    templateUUID = manager.GetTypeTemplateUUID(tt);
#ifndef CJCJ_SELFHOST_LOADER
    hash = 31U + templateUUID;
#endif
    if (argSize > inlineUUIDs.size()) {
        extraUUIDs.resize(argSize);
    }
    U32* ids = extraUUIDs.empty() ? inlineUUIDs.data() : extraUUIDs.data();
    for (U32 i = 0; i < argSize; ++i) {
        ids[i] = args[i]->GetUUIDInReadScope();
#ifndef CJCJ_SELFHOST_LOADER
        hash = 31U * hash + ids[i];
#endif
    }
#ifdef CJCJ_SELFHOST_LOADER
    hash = _CN9rt_loader9tiKeyHashHjmj(templateUUID, reinterpret_cast<uint64_t>(ids), argSize);
#endif
}

bool TypeInfoManager::GenericTiDesc::operator==(const GenericTiDesc& other) const
{
    return hash == other.hash && templateUUID == other.templateUUID && argSize == other.argSize &&
#ifdef CJCJ_SELFHOST_LOADER
           _CN9rt_loader13tiKeyIdsEqualHmmj(reinterpret_cast<uint64_t>(ArgUUIDs()),
               reinterpret_cast<uint64_t>(other.ArgUUIDs()), argSize) != 0;
#else
           std::equal(ArgUUIDs(), ArgUUIDs() + argSize, other.ArgUUIDs());
#endif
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
    std::lock_guard<std::recursive_mutex> tiLock(tiMutex);
    std::lock_guard<std::mutex> lock(allocationMutex);
    // release resources
    activeMmapRanges.store(nullptr, std::memory_order_release);
    activeImageRanges.store(nullptr, std::memory_order_release);
    registeredTypeInfos.clear();
    imageList.clear();
    retiredImageSnapshots.clear();
    for (const auto& mTable : mTableList) {
        mTable.second->~MTableDesc();
    }
    mTableList.clear();
    for (const auto& m : mmapList) {
        FreeMMap(m.first, m.second);
    }
    mmapList.clear();
    retiredMmapSnapshots.clear();
}

TypeInfoManager::AddressRangeSnapshot* TypeInfoManager::BuildRangeSnapshot(
    const std::vector<std::pair<uintptr_t, size_t>>& list)
{
    auto* snap = new (std::nothrow) AddressRangeSnapshot();
    CHECK_DETAIL(snap != nullptr, "fail to allocate TypeInfo range snapshot");
#ifdef CJCJ_SELFHOST_LOADER_ELF
    using MappedRange = std::pair<uintptr_t, size_t>;
    static_assert(sizeof(MappedRange) == 16 && offsetof(MappedRange, first) == 0 && offsetof(MappedRange, second) == 8,
        "mapped range layout");
    static_assert(sizeof(AddressRange) == 16 && offsetof(AddressRange, start) == 0 && offsetof(AddressRange, end) == 8,
        "AddressRange layout");
    snap->ranges.resize(list.size());
    const size_t out = _CN9rt_loader13tiRangesBuildHmmm(reinterpret_cast<uint64_t>(list.data()), list.size(),
        reinterpret_cast<uint64_t>(snap->ranges.data()));
#else
    snap->ranges.reserve(list.size());
    for (const auto& m : list) {
        if (m.second == 0 || m.first > UINTPTR_MAX - m.second) {
            continue;
        }
        snap->ranges.push_back(AddressRange { m.first, m.first + m.second });
    }
    std::sort(snap->ranges.begin(), snap->ranges.end(),
              [](const AddressRange& a, const AddressRange& b) {
                  return a.start < b.start || (a.start == b.start && a.end < b.end);
              });
    size_t out = 0;
    for (size_t i = 0; i < snap->ranges.size(); ++i) {
        if (out > 0 && snap->ranges[i].start < snap->ranges[out - 1].end) {
            if (snap->ranges[i].end > snap->ranges[out - 1].end) {
                snap->ranges[out - 1].end = snap->ranges[i].end;
            }
        } else {
            snap->ranges[out++] = snap->ranges[i];
        }
    }
#endif
    snap->ranges.resize(out);
    return snap;
}

void TypeInfoManager::PublishMmapRangesLocked()
{
    AddressRangeSnapshot* snap = BuildRangeSnapshot(mmapList);
    retiredMmapSnapshots.emplace_back(snap);
    activeMmapRanges.store(snap, std::memory_order_release);
}

void TypeInfoManager::PublishImageRangesLocked()
{
    AddressRangeSnapshot* snap = BuildRangeSnapshot(imageList);
    retiredImageSnapshots.emplace_back(snap);
    activeImageRanges.store(snap, std::memory_order_release);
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
    PublishMmapRangesLocked();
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

#ifndef CJCJ_SELFHOST_LOADER
void TypeInfoManager::CopyLayoutExceptUUID(TypeInfo* dst, TypeInfo* src)
{
    // NeedRefresh is class-only: the super slot here is never an array component.
    dst->instanceSize = src->instanceSize;
    dst->align = src->align;
    dst->fieldNum = src->fieldNum;
    dst->fieldOffsets = src->fieldOffsets;
    dst->fields = src->fields;
    dst->gctib = src->gctib;
    dst->superTypeInfo = src->superTypeInfo;
    dst->flag = src->flag;
}
#endif // CJCJ_SELFHOST_LOADER

void TypeInfoManager::BindAliasNoLock(TypeInfo* alias, TypeInfo* canonical)
{
    if (UNLIKELY(alias->NeedRefresh())) {
        CHECK(alias->IsObjectType());
        CopyLayoutExceptUUID(alias, canonical);
    }
    alias->SetReflectInfo(canonical->GetReflectInfo());
    alias->SetMTableDesc(canonical->GetMTableDesc());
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
                createdTi->TryInitMTableNoLock(createdUUID);
                ti->SetMTableDesc(createdTi->GetMTableDesc());
                ti->SetUUID(createdUUID);
            }
            return __atomic_load_n(&ti->uuid, __ATOMIC_ACQUIRE);
        }
        nonGenericTypeInfos[typeInfoName] = ti;
        ti->SetUUID(tiMaxUUID.fetch_add(1));
        return __atomic_load_n(&ti->uuid, __ATOMIC_ACQUIRE);
    }
    // A non-creator must not bind fields of an in-progress instance. Release
    // tiMutex while waiting so the creator can finish and publish INITED.
    if (tiDesc->IsIniting()) {
        lock.unlock();
        WaitOrBreakCycle(tiDesc, WaitKind::UUID);
        lock.lock();
        if (!ti->IsInitialUUID()) {
            return __atomic_load_n(&ti->uuid, __ATOMIC_ACQUIRE);
        }
    }
    if (tiDesc->IsIniting()) {
        // Recursive owner or cohort participant. Only the reserved identity
        // is available on an alias until coordinated publication.
        TypeInfo* canonical = tiDesc->typeInfo;
        CHECK(canonical != nullptr);
        if (canonical == ti) {
            // TryInitMTable may be running in another member's AddMTable callback.
            // Initialize the canonical under tiMutex before returning its private identity.
            canonical->TryInitMTableNoLock(tiDesc->pendingUuid);
            return tiDesc->pendingUuid;
        }
        // Keep the alias unchanged until the creator publishes INITED.
        if (tiDesc->pendingAliases == nullptr) {
            tiDesc->pendingAliases = new (std::nothrow) std::vector<TypeInfo*>();
            CHECK_DETAIL(tiDesc->pendingAliases != nullptr, "fail to allocate pending alias list");
        }
        std::vector<TypeInfo*>& pending = *tiDesc->pendingAliases;
        if (std::find(pending.begin(), pending.end(), ti) == pending.end()) {
            pending.push_back(ti);
        }
        return tiDesc->pendingUuid;
    }
    if (tiDesc->IsInited()) {
        // Completed canonical: copy every field before release-storing the UUID.
        if (tiDesc->typeInfo != ti) {
            BindAliasNoLock(ti, tiDesc->typeInfo);
        }
        return __atomic_load_n(&ti->uuid, __ATOMIC_ACQUIRE);
    }
    // First registration of this key: `ti` becomes the canonical.
    tiDesc->pendingUuid = tiMaxUUID.fetch_add(1);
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
        tiDesc->owner = OwnerToken();
        tiDesc->SetTypeInfoStatus(TypeInfoStatus::TYPEINFO_INITING);
        lock.unlock();
        {
            TypeInfoLookupCache::ConstructionScope construction;
            OwnedCreation creation(tiDesc);
            FillOffsets(ti, tt, ti->GetTypeArgNum(), ti->GetTypeArgs());
            CalculateGCTib(ti);
            tiDesc->layoutDone.store(true, std::memory_order_release);
            // Static class images already name their instantiated superclass.
            if (!ti->IsEnum() && !ti->IsTempEnum() && ti->ReflectInfoIsNull() &&
                tt != nullptr && !tt->ReflectInfoIsNull()) {
                FillReflectInfo(tt, ti);
            }
            FinishCreation(tiDesc);
        }
        if (!tiDesc->IsInited()) {
            WaitOrBreakCycle(tiDesc, WaitKind::UUID);
        }
        return tiDesc->pendingUuid;
    }
    CompleteTypeInfosNoLock(&tiDesc, 1);
    return tiDesc->pendingUuid;
}

thread_local const TypeInfoManager::CreationFrame* TypeInfoManager::OwnedCreation::current = nullptr;

TypeInfoManager::OwnedCreation::OwnedCreation(GenericTiDesc* desc) : frame {desc, current}
{
    current = &frame;
}

TypeInfoManager::OwnedCreation::~OwnedCreation()
{
    current = frame.parent;
}

U64 TypeInfoManager::OwnerToken()
{
    static std::atomic<U64> next { 1 };
    static thread_local const U64 token = next.fetch_add(1, std::memory_order_relaxed);
    CHECK(token != 0);
    return token;
}

void TypeInfoManager::JoinCohort(Cohort& cohort, GenericTiDesc* desc)
{
    Cohort* old = desc->cohort.load(std::memory_order_relaxed);
    if (old == &cohort) {
        return;
    }
    if (old == nullptr) {
        cohort.push_back(desc);
        desc->cohort.store(&cohort, std::memory_order_release);
        return;
    }
    for (auto* member : *old) {
        cohort.push_back(member);
        member->cohort.store(&cohort, std::memory_order_release);
    }
    delete old;
}

bool TypeInfoManager::InCohort(const WaitEdge& edge)
{
    Cohort* cohort = edge.target->cohort.load(std::memory_order_relaxed);
    if (cohort != nullptr) {
        for (auto* frame = edge.stack; frame != nullptr; frame = frame->parent) {
            if (frame->desc->cohort.load(std::memory_order_relaxed) == cohort) {
                return true;
            }
        }
    }
    return false;
}

bool TypeInfoManager::ReleaseCycle(std::vector<WaitEdge*>::iterator first, std::vector<WaitEdge*>::iterator end)
{
    WaitEdge* safe = nullptr;
    for (auto it = first; it != end; ++it) {
        WaitEdge* edge = *it;
        auto* target = edge->target;
        if (target->fillDone.load(std::memory_order_acquire)) {
            safe = edge;
            break;
        }
        if (target->typeInfo->IsRef() || target->layoutDone.load(std::memory_order_acquire)) {
            // Let ParseEnumInfo install the constructor before the constructor
            // uses its superclass in AddMTable. Only the template is immutable here.
            if (target->tt->IsEnumCtor()) {
                safe = edge;
                break;
            }
            if (safe == nullptr) {
                safe = edge;
            }
        }
    }
    // A compiler callback can recursively request its own unfinished ancestor.
    if (end - first == 1 && (*first)->target->owner == (*first)->stack->desc->owner &&
        !(*first)->target->fillDone.load(std::memory_order_acquire)) {
        safe = *first;
    }
    if (safe == nullptr) {
        return false;
    }
    auto* cohort = safe->target->cohort.load(std::memory_order_relaxed);
    if (cohort == nullptr) {
        cohort = new Cohort;
    }
    for (auto it = first; it != end; ++it) {
        WaitEdge* edge = *it;
        JoinCohort(*cohort, edge->target);
        // Include suspended outer creations. A nested fill can then return
        // to its caller while an outside observer still waits for the cohort.
        for (auto* frame = edge->stack; frame != nullptr; frame = frame->parent) {
            JoinCohort(*cohort, frame->desc);
        }
    }
    safe->released = true;
    waitGraphCv.notify_all();
    return true;
}

bool TypeInfoManager::BreakWaitCycle(U64 caller)
{
    // Tarjan DFS. A back edge can first close a value-only path while
    // another branch of the same component contains the layout-safe edge.
    // Only owners in a mutually blocked component can borrow from it.
    struct Visit {
        size_t index;
        size_t low;
        bool active;
    };
    std::unordered_map<U64, Visit> visited;
    std::vector<WaitEdge*> active;
    auto visit = [&](auto& self, U64 owner, WaitEdge* edge) -> bool {
        const size_t index = visited.size();
        auto& node = visited.emplace(owner, Visit{index, index, true}).first->second;
        size_t start = active.size();
        active.push_back(edge);
        bool selfLoop = false;
        auto follow = [&](GenericTiDesc* member) {
            if (member->fillDone.load(std::memory_order_acquire)) {
                return false;
            }
            U64 blocker = member->owner;
            auto wait = waitingOn.find(blocker);
            if (wait == waitingOn.end() || wait->second->released || wait->second->target->IsInited()) {
                return false;
            }
            selfLoop |= blocker == owner;
            auto seen = visited.find(blocker);
            if (seen == visited.end()) {
                if (self(self, blocker, wait->second)) {
                    return true;
                }
                node.low = std::min(node.low, visited.at(blocker).low);
            } else if (seen->second.active) {
                node.low = std::min(node.low, seen->second.index);
            }
            return false;
        };

        auto* cohort = edge->target->cohort.load(std::memory_order_relaxed);
        if (cohort != nullptr && !InCohort(*edge)) {
            // An outsider needs publication of every unfinished member.
            for (auto* member : *cohort) {
                if (follow(member)) {
                    return true;
                }
            }
        } else if ((cohort == nullptr || edge->kind != WaitKind::UUID) && follow(edge->target)) {
            return true;
        }

        if (node.low == index) {
            auto first = active.begin() + start;
            if ((selfLoop || active.size() - start > 1) && ReleaseCycle(first, active.end())) {
                return true;
            }
            for (auto it = first; it != active.end(); ++it) {
                visited.at((*it)->stack->desc->owner).active = false;
            }
            active.resize(start);
        }
        return false;
    };
    return visit(visit, caller, waitingOn.at(caller));
}

TypeInfoManager::WaitResult TypeInfoManager::WaitOrBreakCycle(GenericTiDesc* target, WaitKind kind)
{
    if (target->IsInited()) {
        return WaitResult::PUBLISHED;
    }
    auto* stack = OwnedCreation::current;
    const U64 caller = OwnerToken();
    if (stack != nullptr && stack->desc == target) {
        return WaitResult::CYCLE_BROKEN;
    }

    std::unique_lock<std::mutex> lock(waitGraphMutex);
    WaitEdge edge {target, stack, kind};
    if (stack != nullptr) {
        waitingOn.emplace(caller, &edge);
    }
    while (!target->IsInited() && !edge.released) {
        // A merge while asleep can make the reserved identity available.
        // Only pointer lookups within that cohort still require a finished fill.
        if (InCohort(edge) && (kind == WaitKind::UUID || target->fillDone.load(std::memory_order_acquire))) {
            auto* cohort = target->cohort.load(std::memory_order_relaxed);
            for (auto* frame = stack; frame != nullptr; frame = frame->parent) {
                JoinCohort(*cohort, frame->desc);
            }
            edge.released = true;
            waitGraphCv.notify_all();
            break;
        }
        if (stack != nullptr && BreakWaitCycle(caller)) {
            continue; // The merge may also have satisfied our own edge.
        }
        waitGraphCv.wait(lock);
    }
    if (stack != nullptr) {
        waitingOn.erase(caller);
    }
    return edge.released ? WaitResult::CYCLE_BROKEN : WaitResult::PUBLISHED;
}

void TypeInfoManager::WakePublicationWaiters()
{
    std::lock_guard<std::mutex> lock(waitGraphMutex);
    waitGraphCv.notify_all();
}

void TypeInfoManager::FinishCreation(GenericTiDesc* desc)
{
    std::unique_ptr<Cohort> completed;
    // A creator can first join a cohort only while its stack is waiting.
    // Once enrolled, all fill transitions and group merges use the leaf lock.
    if (desc->cohort.load(std::memory_order_acquire) != nullptr) {
        std::lock_guard<std::mutex> lock(waitGraphMutex);
        Cohort* cohort = desc->cohort.load(std::memory_order_relaxed);
        desc->fillDone.store(true, std::memory_order_release);
        if (!std::all_of(cohort->begin(), cohort->end(), [](GenericTiDesc* member) {
                return member->fillDone.load(std::memory_order_acquire);
            })) {
            waitGraphCv.notify_all();
            return;
        }
        completed.reset(cohort);
        for (auto* member : *completed) {
            member->cohort.store(nullptr, std::memory_order_release);
        }
    } else {
        desc->fillDone.store(true, std::memory_order_release);
    }

    {
        std::lock_guard<std::recursive_mutex> lock(tiMutex);
        if (completed == nullptr) {
            CompleteTypeInfosNoLock(&desc, 1);
        } else {
            CompleteTypeInfosNoLock(completed->data(), completed->size());
        }
    }
    WakePublicationWaiters();
}

void TypeInfoManager::CompleteTypeInfosNoLock(GenericTiDesc* const* members, size_t count)
{
    // Name, UUID and cache hits can bypass tiMutex. Finish every method table
    // before exposing any UUID, and every identity before releasing a lookup.
    for (size_t i = 0; i < count; ++i) {
        members[i]->typeInfo->TryInitMTableNoLock(members[i]->pendingUuid);
    }
    for (size_t i = 0; i < count; ++i) {
        members[i]->typeInfo->SetUUID(members[i]->pendingUuid);
    }
    for (size_t i = 0; i < count; ++i) {
        auto* member = members[i];
        LoaderManager::GetInstance()->RecordTypeInfo(member->typeInfo);
        member->SetTypeInfoStatus(TypeInfoStatus::TYPEINFO_INITED);
        BindPendingAliasesNoLock(member);
    }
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
    PublishImageRangesLocked();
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
            PublishImageRangesLocked();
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
            removedUUIDs.insert(__atomic_load_n(&ti->uuid, __ATOMIC_ACQUIRE));
            it = registeredTypeInfos.erase(it);
        } else {
            ++it;
        }
    }
    bool imageListChanged = false;
    for (auto it = imageList.begin(); it != imageList.end();) {
        if (imageAddress != 0 ? inRange(reinterpret_cast<const void*>(it->first)) :
            (it->first == begin && it->second == size)) {
            it = imageList.erase(it);
            imageListChanged = true;
        } else {
            ++it;
        }
    }
    if (imageListChanged) {
        PublishImageRangesLocked();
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
        removedUUIDs.erase(__atomic_load_n(&ti->uuid, __ATOMIC_ACQUIRE));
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

#ifndef CJCJ_SELFHOST_LOADER_ELF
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
#endif // CJCJ_SELFHOST_LOADER_ELF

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

#ifndef CJCJ_SELFHOST_LOADER_ELF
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

bool TypeInfoManager::GenericTiDescFastMap::InsertIntoTable(Table* table, Entry* entry)
{
    size_t slot = entry->hash & (table->capacity - 1);
    for (size_t probe = 0; probe < table->capacity; ++probe) {
        if (table->slots[slot].load(std::memory_order_relaxed) == nullptr) {
            table->slots[slot].store(entry, std::memory_order_release);
            ++table->size;
            return true;
        }
        slot = (slot + 1) & (table->capacity - 1);
    }
    return false;
}
#endif // CJCJ_SELFHOST_LOADER_ELF

TypeInfoManager::GenericTiDescFastMap::GenericTiDescFastMap(size_t initialCapacity)
{
#if defined(__LP64__)
    // `rt_loader/src/type_info_fast_map.cj` reads these by offset.
    static_assert(sizeof(std::atomic<Table*>) == 8 && sizeof(std::atomic<Entry*>) == 8 &&
        sizeof(std::atomic<U64>) == 8, "fast map atomics are plain words");
    static_assert(offsetof(GenericTiDescFastMap, activeTable) == 0, "fast map activeTable offset");
    static_assert(offsetof(GenericTiDescFastMap, generation) == 8, "fast map generation offset");
    static_assert(MAX_INLINE_ARGS == 3, "fast map inline arity");
    static_assert(std::is_standard_layout<Table>::value && sizeof(Table) == 24, "fast map Table size");
    static_assert(offsetof(Table, capacity) == 0, "fast map Table capacity offset");
    static_assert(offsetof(Table, size) == 8, "fast map Table size offset");
    static_assert(offsetof(Table, slots) == 16, "fast map Table slots offset");
    static_assert(std::is_standard_layout<Entry>::value && sizeof(Entry) == 56, "fast map Entry size");
    static_assert(offsetof(Entry, hash) == 0, "fast map Entry hash offset");
    static_assert(offsetof(Entry, tt) == 8, "fast map Entry tt offset");
    static_assert(offsetof(Entry, argSize) == 16, "fast map Entry argSize offset");
    static_assert(offsetof(Entry, args) == 24, "fast map Entry args offset");
    static_assert(offsetof(Entry, desc) == 48, "fast map Entry desc offset");
#endif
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

#ifndef CJCJ_SELFHOST_LOADER_ELF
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
#endif // CJCJ_SELFHOST_LOADER_ELF

void TypeInfoManager::GenericTiDescFastMap::PublishResizedTable(size_t capacity)
{
    Table* oldTable = activeTable.load(std::memory_order_relaxed);
    Table* newTable = new (std::nothrow) Table(NormalizeCapacity(capacity));
    CHECK_DETAIL(newTable != nullptr, "fail to resize generic TypeInfo fast map");
    for (size_t idx = 0; idx < oldTable->capacity; ++idx) {
        Entry* entry = oldTable->slots[idx].load(std::memory_order_relaxed);
        if (entry != nullptr) {
            CHECK_DETAIL(InsertIntoTable(newTable, entry), "generic TypeInfo fast map has no empty slot");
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
    CHECK_DETAIL(InsertIntoTable(table, entry), "generic TypeInfo fast map has no empty slot");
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

// Cache only INITED instantiations. A recursive or cycle-breaking lookup
// returns its dependency directly to the construction callback.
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
    while (!typeInfoDesc->IsInited()) {
        if (typeInfoDesc->IsNotCreated()) {
            CreatedTypeInfo(typeInfoDesc, tt, argSize, args);
        } else if (WaitOrBreakCycle(typeInfoDesc, WaitKind::POINTER_ONLY) == WaitResult::CYCLE_BROKEN) {
            return typeInfoDesc->typeInfo;
        }
    }
    genericTypeInfoFastMap.Insert(tt, argSize, args, typeInfoDesc, fastMapGeneration);
    TypeInfoLookupCache::FillGeneric(tt, argSize, args, typeInfoDesc->typeInfo, lookupEpoch);
    return typeInfoDesc->typeInfo;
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
    registeredTypeInfos.insert(newTypeInfo);
    tiDesc->pendingUuid = tiMaxUUID.fetch_add(1);
    tiDesc->typeInfo = newTypeInfo;

    U16 fieldNum = tt->GetFieldNum();
    U16 typeArgNum = tt->GetTypeArgNum();
    // TypeInfo stores the type argument count in a U8.
    constexpr U32 maxTypeArgNum = std::numeric_limits<U8>::max();
    if (tt->IsCFunc() || tt->IsTuple() || tt->IsFunc() || tt->IsRawArray()) {
        CHECK_DETAIL(argSize <= maxTypeArgNum, "type argument count %u exceeds TypeInfo limit", argSize);
    }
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
    CHECK_DETAIL(typeArgNum <= maxTypeArgNum, "type argument count %u exceeds TypeInfo limit", typeArgNum);
    newTypeInfo->SetTypeArgNum(static_cast<U8>(typeArgNum));
    if (tt->IsArrayType() || tt->IsCPointer()) {
        // args stores the component typeInfo of the array or cpointer.
        TypeInfo* componentTypeTi = args[0];
        newTypeInfo->SetComponentTypeInfo(componentTypeTi);
        newTypeInfo->SetInstanceSize(ptrSize);
        newTypeInfo->SetAlign(ptrSize);
        return;
    } else if (tt->IsCFunc()) {
        newTypeInfo->SetInstanceSize(ptrSize);
        newTypeInfo->SetAlign(ptrSize);
        return;
    }
    U32* offsets = reinterpret_cast<U32*>(Allocate(fieldNum * sizeof(U32)));
    newTypeInfo->SetOffsets(offsets);
    newTypeInfo->SetFieldAddr(reinterpret_cast<TypeInfo**>(Allocate(fieldNum * TYPEINFO_PTR_SIZE)));
}

void TypeInfoManager::PublishSuperTypeInfo(TypeInfo* ti, TypeInfo* super)
{
    // HotSpot finishes a klass's supers (klass.cpp:492 initialize_supers) before
    // the klass is reachable, so is_subtype_of (klass.inline.hpp:121) needs no
    // global invalidation. The UUID release in CompleteTypeInfosNoLock is that
    // publication point here: until then a non-creator waits in GetUUID, and a
    // creator is in a ConstructionScope and remembers no subtype answer. No
    // cached lookup can therefore depend on the super written here.
    CHECK_DETAIL(!ti->IsSuperReady(), "super must be written before %s is published", ti->GetName());
    ti->SetSuperTypeInfo(super);
}

void TypeInfoManager::FillRemainingField(GenericTiDesc* &tiDesc, TypeTemplate* tt, U32 argSize, TypeInfo* args[])
{
    TypeInfo* newTypeInfo = tiDesc->typeInfo;
    FillOffsets(newTypeInfo, tt, argSize, args);
    CalculateGCTib(newTypeInfo);
    tiDesc->layoutDone.store(true, std::memory_order_release);
    TypeInfo* super = tt->GetSuperTypeInfo(argSize, args);
    PublishSuperTypeInfo(newTypeInfo, super);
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
#ifdef CJCJ_SELFHOST_LOADER
    _CN9rt_loader20tiParameterInfosCopyHmmm(reinterpret_cast<uint64_t>(tiMethodInfo),
        reinterpret_cast<uint64_t>(ttMethodInfo), paramInfosAddr);
#else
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
#endif
}

// Helper method to copy method information
void TypeInfoManager::CopyMethodInfo(MethodInfo* ttMethodInfo, MethodInfo* tiMethodInfo, TypeInfo* ti)
{
#ifdef CJCJ_SELFHOST_LOADER
    _CN9rt_loader16tiMethodInfoCopyHmmm(reinterpret_cast<uint64_t>(tiMethodInfo),
        reinterpret_cast<uint64_t>(ttMethodInfo), reinterpret_cast<uint64_t>(ti));
#else
    MapleRuntime::MemoryCopy(reinterpret_cast<uintptr_t>(tiMethodInfo), sizeof(MethodInfo),
        reinterpret_cast<uintptr_t>(ttMethodInfo), sizeof(MethodInfo));
    tiMethodInfo->SetDeclaringTypeInfo(ti);
    tiMethodInfo->SetMethodName(ttMethodInfo->GetMethodName());
    tiMethodInfo->SetGenericParameterInfos(reinterpret_cast<Uptr>(ttMethodInfo->GetGenericParameterInfos()));
#endif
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
        // Static and dynamic creators race to install the canonical header.
        std::lock_guard<std::recursive_mutex> lock(tiMutex);
        if (!tiDesc->IsNotCreated()) {
            return;
        }
        CreatedTypeInfoImpl(tiDesc, tt, argSize, args);
        tiDesc->owner = OwnerToken();
        tiDesc->SetTypeInfoStatus(TypeInfoStatus::TYPEINFO_INITING);
    }
    OwnedCreation creation(tiDesc);
    if (!tt->IsArrayType() && !tt->IsCPointer() && !tt->IsCFunc()) {
        FillRemainingField(tiDesc, tt, argSize, args);
    }
    FinishCreation(tiDesc);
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
    if (enumCtorNum == 0) {
        return;
    }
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
        SetEnumConstructors(enumDebugInfo, ttEnumInfo, argSize, args);
        enumDebugInfo->SetParsed();
        ti->SetEnumDebugInfo(enumDebugInfo);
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

#ifdef CJCJ_SELFHOST_LOADER
void TypeInfoManager::CalculateGCTib(TypeInfo* typeInfo)
{
    const auto ti = reinterpret_cast<uint64_t>(typeInfo);
    const U32 slots = _CN9rt_loader12tiGcTibSlotsHm(ti);
    GCTib gcTib;
#ifndef __arm__
    constexpr U32 bitmapWordLength = 64;
    if (slots < bitmapWordLength) {
        U64 value = 0;
        CheckTypeLayout(_CN9rt_loader12tiGcTibBuildHmm(ti, reinterpret_cast<uint64_t>(&value)));
        gcTib.tag = value | (static_cast<U64>(1) << (bitmapWordLength - 1));
        typeInfo->SetGCTib(gcTib);
        return;
    }
#endif
    // One `StdGCTib` bitmap byte describes 8 slots.
    const U32 num = static_cast<U32>((static_cast<U64>(slots) + 7) / 8);
    auto* stdGCTib = reinterpret_cast<StdGCTib*>(Allocate(sizeof(U32) + sizeof(U8) * num));
    stdGCTib->nBitmapWords = num;
    CheckTypeLayout(_CN9rt_loader12tiGcTibBuildHmm(ti, reinterpret_cast<uint64_t>(stdGCTib->bitmapWords)));
    gcTib.gctib = stdGCTib;
    typeInfo->SetGCTib(gcTib);
}
#else
#ifdef __arm__
void TypeInfoManager::CalculateGCTib(TypeInfo* typeInfo)
{
    CString gcTibStr = typeGCInfo.GetGCTibStr(typeInfo);
    size_t len = gcTibStr.Length();
    GCTib gcTib;
    constexpr uint8_t alignSize = sizeof(uint64_t);
    // create StdGCTib
    size_t num = len / alignSize + (len % alignSize != 0);
    CHECK_DETAIL(num <= std::numeric_limits<U32>::max(), "GCTib bitmap is too large");
    size_t needSpace = sizeof(U32) + sizeof(U8) * num;
    StdGCTib* stdGCTib = reinterpret_cast<StdGCTib*>(Allocate(needSpace));
    stdGCTib->nBitmapWords = static_cast<U32>(num);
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
        size_t num = len / alignSize + (len % alignSize != 0);
        CHECK_DETAIL(num <= std::numeric_limits<U32>::max(), "GCTib bitmap is too large");
        size_t needSpace = sizeof(U32) + sizeof(U8) * num;
        StdGCTib* stdGCTib = reinterpret_cast<StdGCTib*>(Allocate(needSpace));
        stdGCTib->nBitmapWords = static_cast<U32>(num);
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
#endif // CJCJ_SELFHOST_LOADER

#ifdef CJCJ_SELFHOST_LOADER
void TypeInfoManager::FillOffsets(TypeInfo* newTypeInfo, TypeTemplate* tt, U32 argSize, TypeInfo* args[])
{
    TypeLayoutState layout;
    const auto state = reinterpret_cast<uint64_t>(&layout);
    const auto ti = reinterpret_cast<uint64_t>(newTypeInfo);
    (void)newTypeInfo->GetFieldOffsets(); // checks that the offset table exists
    if (tt->IsTuple() || tt->IsFunc()) {
        CheckTypeLayout(_CN9rt_loader12tiLayoutArgsHmmjm(state, ti, argSize, reinterpret_cast<uint64_t>(args)));
    } else {
        U32 fieldNum = tt->GetFieldNum();
        for (U32 fieldIdx = 0; fieldIdx < fieldNum; ++fieldIdx) {
            TypeInfo* fieldTi = tt->GetFieldType(static_cast<U16>(fieldIdx), argSize, args);
            CheckTypeLayout(_CN9rt_loader11tiLayoutAddHmmjm(state, ti, fieldIdx, reinterpret_cast<uint64_t>(fieldTi)));
        }
    }
    _CN9rt_loader14tiLayoutFinishHmmj(state, ti, CJFuture::SYNC_OBJECT_SIZE - 8); // the size of sync object payload
}
#else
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
#endif // CJCJ_SELFHOST_LOADER

#ifdef CJCJ_SELFHOST_LOADER
U32 TypeInfoManager::GetTypeSize(TypeInfo* ti)
{
    const uint64_t size = _CN9rt_loader10tiTypeSizeHm(reinterpret_cast<uint64_t>(ti));
    CheckTypeLayout(size);
    return static_cast<U32>(size);
}
#else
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
        case TypeKind::TYPE_KIND_VARRAY:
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
        default:
            LOG(RTLOG_FATAL, "TypeInfoManager::GetTypeSize no type matched type: %d", type);
    }
    return 0;
}
#endif // CJCJ_SELFHOST_LOADER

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
