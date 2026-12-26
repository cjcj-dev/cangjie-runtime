#include "LoaderManager.h"
// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include "CjFile.h"

#include "Base/Types.h"
#include "CjFileMeta.h"
#include "Common/TypeDef.h"
#include <cstddef>
#include <type_traits>

#include "Heap/z/zHeap.hpp"
#include "Utils/Demangler.h"
#ifdef CJCJ_SELFHOST_LOADER_EH_LEAF
extern "C" {
bool _CN9rt_loader15cjHeaderIsValidHm(uint64_t hdrAddr);
uint64_t _CN9rt_loader18cjHeaderTableBeginHml(uint64_t hdrAddr, int64_t idx);
uint32_t _CN9rt_loader17cjHeaderTableSizeHml(uint64_t hdrAddr, int64_t idx);
uint32_t _CN9rt_loader25cjHeaderReadGcFlagsPackedHm(uint64_t hdrAddr);
int32_t _CN9rt_loader23cjHeaderValidateGcFlagsHm(uint64_t hdrAddr);
const char* _CN9rt_loader22cjHeaderSdkVersionCStrHm(uint64_t hdrAddr);
#ifdef CJCJ_SELFHOST_LOADER_ELF
uint64_t _CN9rt_loader14cjFileMetaLoadHmm(uint64_t hdrAddr, uint64_t metaAddr);
uint64_t _CN9rt_loader24cjFileRecordMetaSectionsHmm(uint64_t hdrAddr, uint64_t sectionsAddr);
uint32_t _CN9rt_loader25cjFileMetaSectionsContainHmmm(uint64_t sectionsAddr, uint64_t count, uint64_t addr);
#endif
}
#endif

#ifdef CJCJ_SELFHOST_LOADER
extern "C" {
uint32_t _CN9rt_loader21cjFileGlobalInitCountHm(uint64_t metaAddr);
uint32_t _CN9rt_loader20cjFileGlobalInitCopyHmm(uint64_t metaAddr, uint64_t outAddr);
uint32_t _CN9rt_loader17cjFileMergeConfigHjjjj(uint32_t current, uint32_t flag, uint32_t undef, uint32_t off);
}
#endif

namespace MapleRuntime {
#if defined(__LP64__)
// `rt_loader/src/cj_file_header.cj` writes `CJFileMeta` and reads `CJFileHeaderV2` by offset.
static_assert(std::is_standard_layout<CJFileMeta>::value && sizeof(CJFileMeta) == 200, "CJFileMeta size");
static_assert(offsetof(CJFileMeta, stackMapTbl.stackMapTotalSize) == 0 && offsetof(CJFileMeta, stackMapTbl.stackMapBasePtr) == 8,
    "CJFileMeta stackMapTbl offsets");
static_assert(offsetof(CJFileMeta, typeInfoTbl.typeInfoTotalSize) == 16 && offsetof(CJFileMeta, typeInfoTbl.typeInfoBasePtr) == 24,
    "CJFileMeta typeInfoTbl offsets");
static_assert(offsetof(CJFileMeta, funcDescTbl.funcDescTotalSize) == 32 && offsetof(CJFileMeta, funcDescTbl.funcDescBasePtr) == 40,
    "CJFileMeta funcDescTbl offsets");
static_assert(offsetof(CJFileMeta, globalInitFuncTbl.globalInitFuncTotalSize) == 48 && offsetof(CJFileMeta, globalInitFuncTbl.globalInitFuncBasePtr) == 56,
    "CJFileMeta globalInitFuncTbl offsets");
static_assert(offsetof(CJFileMeta, gcTibTbl.gcTibTotalSize) == 64 && offsetof(CJFileMeta, gcTibTbl.gcTibBasePtr) == 72,
    "CJFileMeta gcTibTbl offsets");
static_assert(offsetof(CJFileMeta, extensionDataTbl.extensionDataTotalSize) == 80 && offsetof(CJFileMeta, extensionDataTbl.extensionDataBasePtr) == 88,
    "CJFileMeta extensionDataTbl offsets");
static_assert(offsetof(CJFileMeta, innerTyExtensionTbl.innerTyExtensionTotalSize) == 96 && offsetof(CJFileMeta, innerTyExtensionTbl.innerTyExtensionBasePtr) == 104,
    "CJFileMeta innerTyExtensionTbl offsets");
static_assert(offsetof(CJFileMeta, outerTyExtensionTbl.outerTyExtensionTotalSize) == 112 && offsetof(CJFileMeta, outerTyExtensionTbl.outerTyExtensionBasePtr) == 120,
    "CJFileMeta outerTyExtensionTbl offsets");
static_assert(offsetof(CJFileMeta, staticGITbl.staticGITotalSize) == 128 && offsetof(CJFileMeta, staticGITbl.staticGIBasePtr) == 136,
    "CJFileMeta staticGITbl offsets");
static_assert(offsetof(CJFileMeta, packageInfoTbl.packageInfoTotalSize) == 152 && offsetof(CJFileMeta, packageInfoTbl.packageInfoBasePtr) == 160,
    "CJFileMeta packageInfoTbl offsets");
static_assert(offsetof(CJFileMeta, typeExtTbl.typeExtTotalSize) == 184 && offsetof(CJFileMeta, typeExtTbl.typeExtBasePtr) == 192,
    "CJFileMeta typeExtTbl offsets");
static_assert(sizeof(CJGCFlagsTable) == 4 && offsetof(CJFileMeta, gcFlagsTbl) == 144 &&
    offsetof(CJGCFlagsTable, withSafepoint) == 0 && offsetof(CJGCFlagsTable, withBarrier) == 1 &&
    offsetof(CJGCFlagsTable, hasStackPointerMap) == 2 && offsetof(CJGCFlagsTable, stackGrowConfig) == 3,
    "CJFileMeta gcFlagsTbl offsets");
static_assert(offsetof(CJFileMeta, gcRootsAddr) == 168, "CJFileMeta gcRootsAddr offset");
static_assert(offsetof(CJFileMeta, gcRootSize) == 176, "CJFileMeta gcRootSize offset");
static_assert(sizeof(ArchUInt) == 8, "GC root slot size");
static_assert(C_FILE_MAX == 19 && sizeof(TableRangeV2) == 16 && sizeof(CJFileHeaderV2) == 336, "CJFileHeaderV2 size");
#endif

#ifndef CJCJ_SELFHOST_LOADER_EH_LEAF
namespace {
CJGCFlagsTable ReadGCFlags(Uptr address, U32 size)
{
    if (address == 0 || size < sizeof(CJGCFlagsTable)) {
        return { 0, 0, 0, 0 };
    }
    const auto* flags = reinterpret_cast<const U8*>(address);
    return { flags[0], flags[1], flags[2], flags[3] };
}

U32 RangeSize(const TableRangeV2& range)
{
    return (range.begin != 0 && range.end > range.begin) ? static_cast<U32>(range.end - range.begin) : 0u;
}
} // namespace
#endif // CJCJ_SELFHOST_LOADER_EH_LEAF

void CJFile::RegisterFile() { LoadCJFileMeta(); }

void CJFile::UnregisterFile()
{
    // unregist gcroot
    if (cJFileMeta.gcRootsAddr != 0 && cJFileMeta.gcRootSize != 0) {
        LoaderManager::GetInstance()->UnregisterStaticRoots(cJFileMeta.gcRootsAddr, cJFileMeta.gcRootSize);
    }
}

#ifndef CJCJ_SELFHOST_LOADER_ELF
void CJFile::RecordNativeMetaSections(const CJFileHeaderV2* header)
{
    metaSectionCount = 0;
    metaSections[metaSectionCount++] = { cJFileMetaBegin, cJFileMetaBegin + sizeof(CJFileHeaderV2) };
    if (header->sdkVersion.begin != 0 && header->sdkVersion.end > header->sdkVersion.begin) {
        metaSections[metaSectionCount++] = { header->sdkVersion.begin, header->sdkVersion.end };
    }
#ifdef CJCJ_SELFHOST_LOADER_EH_LEAF
    const uint64_t hdr = static_cast<uint64_t>(cJFileMetaBegin);
    for (size_t i = 0; i < C_FILE_MAX; ++i) {
        const Uptr base = static_cast<Uptr>(_CN9rt_loader18cjHeaderTableBeginHml(hdr, static_cast<int64_t>(i)));
        const U32 sz = _CN9rt_loader17cjHeaderTableSizeHml(hdr, static_cast<int64_t>(i));
        if (base != 0 && sz != 0) {
            metaSections[metaSectionCount++] = { base, base + sz };
        }
    }
#else
    for (size_t i = 0; i < C_FILE_MAX; ++i) {
        const Uptr base = header->tables[i].begin;
        const Uptr end = header->tables[i].end;
        if (base != 0 && end > base) {
            metaSections[metaSectionCount++] = { base, end };
        }
    }
#endif
}
#endif // CJCJ_SELFHOST_LOADER_ELF

void CJFile::LoadNativeCJFileMeta()
{
    Uptr begin = GetFileMetaAddr();
#ifdef CJCJ_SELFHOST_LOADER_ELF
    static_assert(sizeof(MetaSectionRange) == 16 && offsetof(MetaSectionRange, begin) == 0 &&
        offsetof(MetaSectionRange, end) == 8, "MetaSectionRange layout");
    static_assert(sizeof(metaSections) == (C_FILE_MAX + 2) * sizeof(MetaSectionRange), "metaSections capacity");
    metaSectionCount = _CN9rt_loader24cjFileRecordMetaSectionsHmm(begin, reinterpret_cast<uint64_t>(metaSections));
    (void)_CN9rt_loader14cjFileMetaLoadHmm(begin, reinterpret_cast<uint64_t>(&cJFileMeta));
#else
    const auto* header = reinterpret_cast<const CJFileHeaderV2*>(begin);
    RecordNativeMetaSections(header);
#ifdef CJCJ_SELFHOST_LOADER_EH_LEAF
    const uint64_t hdr = static_cast<uint64_t>(begin);
    cJFileMeta.stackMapTbl.stackMapBasePtr =
        reinterpret_cast<void*>(_CN9rt_loader18cjHeaderTableBeginHml(hdr, STACK_MAP_TABLE));
    cJFileMeta.stackMapTbl.stackMapTotalSize = _CN9rt_loader17cjHeaderTableSizeHml(hdr, STACK_MAP_TABLE);
    cJFileMeta.typeInfoTbl.typeInfoBasePtr =
        reinterpret_cast<TypeInfo*>(_CN9rt_loader18cjHeaderTableBeginHml(hdr, TYPE_INFO_TABLE));
    cJFileMeta.typeInfoTbl.typeInfoTotalSize = _CN9rt_loader17cjHeaderTableSizeHml(hdr, TYPE_INFO_TABLE);
    cJFileMeta.funcDescTbl.funcDescBasePtr =
        reinterpret_cast<FuncDescRef>(_CN9rt_loader18cjHeaderTableBeginHml(hdr, FUNC_DESC_TABLE));
    cJFileMeta.funcDescTbl.funcDescTotalSize = _CN9rt_loader17cjHeaderTableSizeHml(hdr, FUNC_DESC_TABLE);
    cJFileMeta.globalInitFuncTbl.globalInitFuncBasePtr =
        reinterpret_cast<Uptr*>(_CN9rt_loader18cjHeaderTableBeginHml(hdr, GLOBAL_INIT_FUNC_TABLE));
    cJFileMeta.globalInitFuncTbl.globalInitFuncTotalSize =
        _CN9rt_loader17cjHeaderTableSizeHml(hdr, GLOBAL_INIT_FUNC_TABLE);
    cJFileMeta.gcTibTbl.gcTibBasePtr =
        reinterpret_cast<void*>(_CN9rt_loader18cjHeaderTableBeginHml(hdr, GC_TIB_TABLE));
    cJFileMeta.gcTibTbl.gcTibTotalSize = _CN9rt_loader17cjHeaderTableSizeHml(hdr, GC_TIB_TABLE);
    cJFileMeta.extensionDataTbl.extensionDataBasePtr =
        reinterpret_cast<ExtensionData*>(_CN9rt_loader18cjHeaderTableBeginHml(hdr, EXTENSION_DATA_TABLE));
    cJFileMeta.extensionDataTbl.extensionDataTotalSize =
        _CN9rt_loader17cjHeaderTableSizeHml(hdr, EXTENSION_DATA_TABLE);
    cJFileMeta.innerTyExtensionTbl.innerTyExtensionBasePtr =
        reinterpret_cast<void*>(_CN9rt_loader18cjHeaderTableBeginHml(hdr, INNER_TYPE_EXTENSIONS_TABLE));
    cJFileMeta.innerTyExtensionTbl.innerTyExtensionTotalSize =
        _CN9rt_loader17cjHeaderTableSizeHml(hdr, INNER_TYPE_EXTENSIONS_TABLE);
    cJFileMeta.outerTyExtensionTbl.outerTyExtensionBasePtr =
        reinterpret_cast<void*>(_CN9rt_loader18cjHeaderTableBeginHml(hdr, OUTER_TYPE_EXTENSIONS_TABLE));
    cJFileMeta.outerTyExtensionTbl.outerTyExtensionTotalSize =
        _CN9rt_loader17cjHeaderTableSizeHml(hdr, OUTER_TYPE_EXTENSIONS_TABLE);
    cJFileMeta.staticGITbl.staticGIBasePtr =
        reinterpret_cast<void*>(_CN9rt_loader18cjHeaderTableBeginHml(hdr, STATIC_GI_TABLE));
    cJFileMeta.staticGITbl.staticGITotalSize = _CN9rt_loader17cjHeaderTableSizeHml(hdr, STATIC_GI_TABLE);
    const uint32_t packedFlags = _CN9rt_loader25cjHeaderReadGcFlagsPackedHm(hdr);
    cJFileMeta.gcFlagsTbl = {
        static_cast<U8>(packedFlags & 0xFFu),
        static_cast<U8>((packedFlags >> 8) & 0xFFu),
        static_cast<U8>((packedFlags >> 16) & 0xFFu),
        static_cast<U8>((packedFlags >> 24) & 0xFFu),
    };
    cJFileMeta.gcRootsAddr = static_cast<Uptr>(_CN9rt_loader18cjHeaderTableBeginHml(hdr, GC_ROOT_TABLE));
    cJFileMeta.gcRootSize = _CN9rt_loader17cjHeaderTableSizeHml(hdr, GC_ROOT_TABLE) / sizeof(ArchUInt);
    cJFileMeta.packageInfoTbl.packageInfoBasePtr =
        static_cast<Uptr>(_CN9rt_loader18cjHeaderTableBeginHml(hdr, PACKINFO_TABLE));
    cJFileMeta.packageInfoTbl.packageInfoTotalSize = _CN9rt_loader17cjHeaderTableSizeHml(hdr, PACKINFO_TABLE);
    cJFileMeta.typeExtTbl.typeExtBasePtr =
        reinterpret_cast<TypeExt*>(_CN9rt_loader18cjHeaderTableBeginHml(hdr, TYPE_EXT_TABLE));
    cJFileMeta.typeExtTbl.typeExtTotalSize = _CN9rt_loader17cjHeaderTableSizeHml(hdr, TYPE_EXT_TABLE);
#else
    cJFileMeta.stackMapTbl.stackMapBasePtr = reinterpret_cast<void*>(header->tables[STACK_MAP_TABLE].begin);
    cJFileMeta.stackMapTbl.stackMapTotalSize = RangeSize(header->tables[STACK_MAP_TABLE]);
    cJFileMeta.typeInfoTbl.typeInfoBasePtr = reinterpret_cast<TypeInfo*>(header->tables[TYPE_INFO_TABLE].begin);
    cJFileMeta.typeInfoTbl.typeInfoTotalSize = RangeSize(header->tables[TYPE_INFO_TABLE]);
    cJFileMeta.funcDescTbl.funcDescBasePtr = reinterpret_cast<FuncDescRef>(header->tables[FUNC_DESC_TABLE].begin);
    cJFileMeta.funcDescTbl.funcDescTotalSize = RangeSize(header->tables[FUNC_DESC_TABLE]);
    cJFileMeta.globalInitFuncTbl.globalInitFuncBasePtr =
        reinterpret_cast<Uptr*>(header->tables[GLOBAL_INIT_FUNC_TABLE].begin);
    cJFileMeta.globalInitFuncTbl.globalInitFuncTotalSize = RangeSize(header->tables[GLOBAL_INIT_FUNC_TABLE]);
    cJFileMeta.gcTibTbl.gcTibBasePtr = reinterpret_cast<void*>(header->tables[GC_TIB_TABLE].begin);
    cJFileMeta.gcTibTbl.gcTibTotalSize = RangeSize(header->tables[GC_TIB_TABLE]);
    cJFileMeta.extensionDataTbl.extensionDataBasePtr =
        reinterpret_cast<ExtensionData*>(header->tables[EXTENSION_DATA_TABLE].begin);
    cJFileMeta.extensionDataTbl.extensionDataTotalSize = RangeSize(header->tables[EXTENSION_DATA_TABLE]);
    cJFileMeta.innerTyExtensionTbl.innerTyExtensionBasePtr =
        reinterpret_cast<void*>(header->tables[INNER_TYPE_EXTENSIONS_TABLE].begin);
    cJFileMeta.innerTyExtensionTbl.innerTyExtensionTotalSize = RangeSize(header->tables[INNER_TYPE_EXTENSIONS_TABLE]);
    cJFileMeta.outerTyExtensionTbl.outerTyExtensionBasePtr =
        reinterpret_cast<void*>(header->tables[OUTER_TYPE_EXTENSIONS_TABLE].begin);
    cJFileMeta.outerTyExtensionTbl.outerTyExtensionTotalSize = RangeSize(header->tables[OUTER_TYPE_EXTENSIONS_TABLE]);
    cJFileMeta.staticGITbl.staticGIBasePtr = reinterpret_cast<void*>(header->tables[STATIC_GI_TABLE].begin);
    cJFileMeta.staticGITbl.staticGITotalSize = RangeSize(header->tables[STATIC_GI_TABLE]);
    cJFileMeta.gcFlagsTbl = ReadGCFlags(header->tables[GC_FLAGS_TABLE].begin, RangeSize(header->tables[GC_FLAGS_TABLE]));
    cJFileMeta.gcRootsAddr = header->tables[GC_ROOT_TABLE].begin;
    cJFileMeta.gcRootSize = RangeSize(header->tables[GC_ROOT_TABLE]) / sizeof(ArchUInt);
    cJFileMeta.packageInfoTbl.packageInfoBasePtr = header->tables[PACKINFO_TABLE].begin;
    cJFileMeta.packageInfoTbl.packageInfoTotalSize = RangeSize(header->tables[PACKINFO_TABLE]);
    cJFileMeta.typeExtTbl.typeExtBasePtr = reinterpret_cast<TypeExt*>(header->tables[TYPE_EXT_TABLE].begin);
    cJFileMeta.typeExtTbl.typeExtTotalSize = RangeSize(header->tables[TYPE_EXT_TABLE]);
#endif
#endif // CJCJ_SELFHOST_LOADER_ELF
    if (cJFileMeta.gcRootsAddr != 0 && cJFileMeta.gcRootSize != 0) {
        LoaderManager::GetInstance()->RegisterStaticRoots(cJFileMeta.gcRootsAddr, cJFileMeta.gcRootSize);
    }
}

void CJFile::LoadCJFileMeta()
{
    const auto* probe = reinterpret_cast<const CJFileHeaderV2*>(GetFileMetaAddr());
#ifdef CJCJ_SELFHOST_LOADER_EH_LEAF
    const uint64_t hdr = static_cast<uint64_t>(GetFileMetaAddr());
    if (!_CN9rt_loader15cjHeaderIsValidHm(hdr)) {
        LOG(RTLOG_FATAL, "Unsupported metadata header in file %s: magic=0x%x version=0x%x\n",
            GetBaseName().Str(), probe->magic, probe->version);
    }
    LoadNativeCJFileMeta();
    const auto& flags = cJFileMeta.gcFlagsTbl;
    const int32_t gcCheck = _CN9rt_loader23cjHeaderValidateGcFlagsHm(hdr);
    if (gcCheck == 1) {
        LOG(RTLOG_FATAL, "no safepoint or barrier defined in file %s \n", GetBaseName().Str());
    } else if (gcCheck == 2) {
        LOG(RTLOG_FATAL, "Invalid hasStackPointerMap byte in file %s: %u", GetBaseName().Str(),
            static_cast<unsigned>(flags.hasStackPointerMap));
    } else if (gcCheck == 3) {
        LOG(RTLOG_FATAL, "Invalid stackGrowConfig byte in file %s: %u", GetBaseName().Str(),
            static_cast<unsigned>(flags.stackGrowConfig));
    }
#else
    if (probe->magic != CJ_METADATA_MAGIC || probe->version != CJ_METADATA_VERSION_V2) {
        LOG(RTLOG_FATAL, "Unsupported metadata header in file %s: magic=0x%x version=0x%x\n",
            GetBaseName().Str(), probe->magic, probe->version);
    }
    LoadNativeCJFileMeta();
    const auto& flags = cJFileMeta.gcFlagsTbl;
    if (flags.withSafepoint != 1 || flags.withBarrier != 1) {
        LOG(RTLOG_FATAL, "no safepoint or barrier defined in file %s \n", GetBaseName().Str());
    }
    if (flags.hasStackPointerMap > 1) {
        LOG(RTLOG_FATAL, "Invalid hasStackPointerMap byte in file %s: %u", GetBaseName().Str(),
            static_cast<unsigned>(flags.hasStackPointerMap));
    }
#endif
#ifdef CJCJ_SELFHOST_LOADER
    // `rt_loader/src/cj_file_access.cj` reads `cJFileMeta` of a `CJFile` and merges the settings by value.
    static_assert(offsetof(CJFile, cJFileMeta) == 448, "CJFile::cJFileMeta offset");
    static_assert(static_cast<uint32_t>(StackPtrMapConfig::UNDEF) == 0 &&
        static_cast<uint32_t>(StackPtrMapConfig::STACK_PTR_MAP_OFF) == 1 &&
        static_cast<uint32_t>(StackPtrMapConfig::STACK_PTR_MAP_ON) == 2, "StackPtrMapConfig values");
    static_assert(static_cast<uint32_t>(StackGrowConfig::STACK_GROW_OFF) == 0 &&
        static_cast<uint32_t>(StackGrowConfig::STACK_GROW_ON) == 1 &&
        static_cast<uint32_t>(StackGrowConfig::UNDEF) == 2, "StackGrowConfig values");
    constexpr uint32_t configConflict = 0xFFFFFFFFU;
    auto& stackPtrMap = CangjieRuntime::stackPtrMapConfig;
    const uint32_t mergedPtrMap = _CN9rt_loader17cjFileMergeConfigHjjjj(static_cast<uint32_t>(stackPtrMap), flags.hasStackPointerMap,
        static_cast<uint32_t>(StackPtrMapConfig::UNDEF), static_cast<uint32_t>(StackPtrMapConfig::STACK_PTR_MAP_OFF));
    if (mergedPtrMap == configConflict) {
        LOG(RTLOG_FATAL, "The stackmap config is inconsistent for file %s: hasStackPointerMap: %u, runtime: %u",
            GetBaseName().Str(), static_cast<unsigned>(flags.hasStackPointerMap),
            static_cast<unsigned>(stackPtrMap == StackPtrMapConfig::STACK_PTR_MAP_ON));
    }
    auto& stackGrow = CangjieRuntime::stackGrowConfig;
    const uint32_t mergedGrow = _CN9rt_loader17cjFileMergeConfigHjjjj(static_cast<uint32_t>(stackGrow), flags.stackGrowConfig,
        static_cast<uint32_t>(StackGrowConfig::UNDEF), static_cast<uint32_t>(StackGrowConfig::STACK_GROW_OFF));
    if (mergedGrow == configConflict) {
        LOG(RTLOG_FATAL, "The stack growth config is inconsistent for file %s: file: %u, runtime: %u",
            GetBaseName().Str(), static_cast<unsigned>(flags.stackGrowConfig), static_cast<unsigned>(stackGrow));
    }
    stackPtrMap = static_cast<StackPtrMapConfig>(mergedPtrMap);
    stackGrow = static_cast<StackGrowConfig>(mergedGrow);
#else
    const auto fileStackPtrMap = flags.hasStackPointerMap == 0 ? StackPtrMapConfig::STACK_PTR_MAP_OFF
                                                               : StackPtrMapConfig::STACK_PTR_MAP_ON;
#ifndef CJCJ_SELFHOST_LOADER_EH_LEAF
    if (flags.stackGrowConfig > 1) {
        LOG(RTLOG_FATAL, "Invalid stackGrowConfig byte in file %s: %u", GetBaseName().Str(),
            static_cast<unsigned>(flags.stackGrowConfig));
    }
#endif
    const auto fileStackGrow = flags.stackGrowConfig == 0 ? StackGrowConfig::STACK_GROW_OFF
                                                          : StackGrowConfig::STACK_GROW_ON;

    auto& stackPtrMap = CangjieRuntime::stackPtrMapConfig;
    if (stackPtrMap != StackPtrMapConfig::UNDEF && stackPtrMap != fileStackPtrMap) {
        LOG(RTLOG_FATAL, "The stackmap config is inconsistent for file %s: hasStackPointerMap: %u, runtime: %u",
            GetBaseName().Str(), static_cast<unsigned>(flags.hasStackPointerMap),
            static_cast<unsigned>(stackPtrMap == StackPtrMapConfig::STACK_PTR_MAP_ON));
    }
    auto& stackGrow = CangjieRuntime::stackGrowConfig;
    if (stackGrow != StackGrowConfig::UNDEF && stackGrow != fileStackGrow) {
        LOG(RTLOG_FATAL, "The stack growth config is inconsistent for file %s: file: %u, runtime: %u",
            GetBaseName().Str(), static_cast<unsigned>(fileStackGrow), static_cast<unsigned>(stackGrow));
    }
    if (stackPtrMap == StackPtrMapConfig::UNDEF) {
        stackPtrMap = fileStackPtrMap;
    }
    if (stackGrow == StackGrowConfig::UNDEF) {
        stackGrow = fileStackGrow;
    }
#endif // CJCJ_SELFHOST_LOADER
}

Uptr CJFile::GetFileMetaAddr() const { return cJFileMetaBegin; }

const CJFileMeta& CJFile::GetCJFileMeta() const { return cJFileMeta; }

bool CJFile::IsAddrInCJFile(Uptr addr) const
{
#ifdef CJCJ_SELFHOST_LOADER_ELF
    return _CN9rt_loader25cjFileMetaSectionsContainHmmm(
        reinterpret_cast<uint64_t>(metaSections), metaSectionCount, addr) != 0;
#else
    for (size_t i = 0; i < metaSectionCount; ++i) {
        if (metaSections[i].begin <= addr && addr < metaSections[i].end) {
            return true;
        }
    }
    return false;
#endif
}

void CJFile::GetGlobalInitFunc(std::vector<Uptr> &globalInitFuncs) const
{
#ifdef CJCJ_SELFHOST_LOADER
    const auto meta = reinterpret_cast<uint64_t>(&GetCJFileMeta());
    const size_t first = globalInitFuncs.size();
    const uint32_t count = _CN9rt_loader21cjFileGlobalInitCountHm(meta);
    globalInitFuncs.resize(first + count);
    const uint32_t copied = _CN9rt_loader20cjFileGlobalInitCopyHmm(meta, reinterpret_cast<uint64_t>(globalInitFuncs.data() + first));
    CHECK_DETAIL(copied == count, "global init func could not be null");
#else
    const CJFileMeta& cFileMeta = GetCJFileMeta();
    Uptr* globalInitPtr = cFileMeta.globalInitFuncTbl.globalInitFuncBasePtr;
    size_t sectionSize = cFileMeta.globalInitFuncTbl.globalInitFuncTotalSize;
    U32 cnt = sectionSize / sizeof(Uptr);
    for (U32 i = 0; i < cnt; ++i) {
        auto func = reinterpret_cast<Uptr>(*(globalInitPtr + i));
        CHECK_DETAIL(func != 0, "global init func could not be null");
        globalInitFuncs.emplace_back(func);
    }
#endif
}

#ifndef CJCJ_SELFHOST_LOADER
Uptr CJFile::GetPackageInfoBase()
{
    return cJFileMeta.packageInfoTbl.packageInfoBasePtr;
}

U32 CJFile::GetPackageInfoTotalSize()
{
    return cJFileMeta.packageInfoTbl.packageInfoTotalSize;
}

Uptr CJFile::GetExtensionDataBase()
{
    return reinterpret_cast<Uptr>(cJFileMeta.extensionDataTbl.extensionDataBasePtr);
}

U32 CJFile::GetExtensionDataSize()
{
    return cJFileMeta.extensionDataTbl.extensionDataTotalSize;
}

Uptr CJFile::GetInnerTypeExtensionsBase()
{
    return reinterpret_cast<Uptr>(cJFileMeta.innerTyExtensionTbl.innerTyExtensionBasePtr);
}

U32 CJFile::GetInnerTypeExtensionsSize() { return cJFileMeta.innerTyExtensionTbl.innerTyExtensionTotalSize; }

Uptr CJFile::GetOuterTypeExtensionsBase()
{
    return reinterpret_cast<Uptr>(cJFileMeta.outerTyExtensionTbl.outerTyExtensionBasePtr);
}

U32 CJFile::GetOuterTypeExtensionsSize() { return cJFileMeta.outerTyExtensionTbl.outerTyExtensionTotalSize; }

Uptr CJFile::GetStaticGIBase()
{
    return reinterpret_cast<Uptr>(cJFileMeta.staticGITbl.staticGIBasePtr);
}

U32 CJFile::GetStaticGISize()
{
    return cJFileMeta.staticGITbl.staticGITotalSize;
}

Uptr CJFile::GetTypeInfoBase()
{
    return reinterpret_cast<Uptr>(cJFileMeta.typeInfoTbl.typeInfoBasePtr);
}

U32 CJFile::GetTypeInfoTotalSize()
{
    return cJFileMeta.typeInfoTbl.typeInfoTotalSize;
}

Uptr CJFile::GetTypeExtBase()
{
    return reinterpret_cast<Uptr>(cJFileMeta.typeExtTbl.typeExtBasePtr);
}

U32 CJFile::GetTypeExtTotalSize()
{
    return cJFileMeta.typeExtTbl.typeExtTotalSize;
}
#endif // CJCJ_SELFHOST_LOADER

CString CJFile::GetSDKVersion() const
{
#ifdef CJCJ_SELFHOST_LOADER_EH_LEAF
    const char* ver = _CN9rt_loader22cjHeaderSdkVersionCStrHm(static_cast<uint64_t>(GetFileMetaAddr()));
    return ver != nullptr ? CString(ver) : CString("");
#else
    const auto* v2 = reinterpret_cast<const CJFileHeaderV2*>(GetFileMetaAddr());
    if (v2->magic != CJ_METADATA_MAGIC || v2->version != CJ_METADATA_VERSION_V2 ||
        v2->sdkVersion.begin == 0 || v2->sdkVersion.end <= v2->sdkVersion.begin ||
        (v2->sdkVersion.end - v2->sdkVersion.begin) < sizeof(const char*)) {
        return CString("");
    }
    const char* ver = *reinterpret_cast<const char* const*>(v2->sdkVersion.begin);
    return ver != nullptr ? CString(ver) : CString("");
#endif
}
} // namespace MapleRuntime
