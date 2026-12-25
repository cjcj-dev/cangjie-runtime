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
}
#endif

namespace MapleRuntime {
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

void CJFile::LoadNativeCJFileMeta()
{
    Uptr begin = GetFileMetaAddr();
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
}

Uptr CJFile::GetFileMetaAddr() const { return cJFileMetaBegin; }

const CJFileMeta& CJFile::GetCJFileMeta() const { return cJFileMeta; }

bool CJFile::IsAddrInCJFile(Uptr addr) const
{
    for (size_t i = 0; i < metaSectionCount; ++i) {
        if (metaSections[i].begin <= addr && addr < metaSections[i].end) {
            return true;
        }
    }
    return false;
}

void CJFile::GetGlobalInitFunc(std::vector<Uptr> &globalInitFuncs) const
{
    const CJFileMeta& cFileMeta = GetCJFileMeta();
    Uptr* globalInitPtr = cFileMeta.globalInitFuncTbl.globalInitFuncBasePtr;
    size_t sectionSize = cFileMeta.globalInitFuncTbl.globalInitFuncTotalSize;
    U32 cnt = sectionSize / sizeof(Uptr);
    for (U32 i = 0; i < cnt; ++i) {
        auto func = reinterpret_cast<Uptr>(*(globalInitPtr + i));
        CHECK_DETAIL(func != 0, "global init func could not be null");
        globalInitFuncs.emplace_back(func);
    }
}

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
