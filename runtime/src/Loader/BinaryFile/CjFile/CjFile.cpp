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
namespace MapleRuntime {
namespace {
CJGCFlagsTable ReadGCFlags(Uptr address, U32 size)
{
    if (address == 0 || size < 3) {
        return { 0, 0, 0, 0 };
    }
    const auto* flags = reinterpret_cast<const U8*>(address);
    return { flags[0], flags[1], flags[2], size >= sizeof(CJGCFlagsTable) ? flags[3] : U8 {0} };
}

U32 RangeSize(const TableRangeV2& range)
{
    return (range.begin != 0 && range.end > range.begin) ? static_cast<U32>(range.end - range.begin) : 0u;
}
} // namespace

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
    for (size_t i = 0; i < C_FILE_MAX; ++i) {
        const Uptr base = header->tables[i].begin;
        const Uptr end = header->tables[i].end;
        if (base != 0 && end > base) {
            metaSections[metaSectionCount++] = { base, end };
        }
    }
}

void CJFile::LoadNativeCJFileMeta()
{
    Uptr begin = GetFileMetaAddr();
    const auto* header = reinterpret_cast<const CJFileHeaderV2*>(begin);
    RecordNativeMetaSections(header);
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
    if (cJFileMeta.gcRootsAddr != 0 && cJFileMeta.gcRootSize != 0) {
        LoaderManager::GetInstance()->RegisterStaticRoots(cJFileMeta.gcRootsAddr, cJFileMeta.gcRootSize);
    }
}

void CJFile::LoadCJFileMeta()
{
    const auto* probe = reinterpret_cast<const CJFileHeaderV2*>(GetFileMetaAddr());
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
    const auto fileStackPtrMap = flags.hasStackPointerMap == 0 ? StackPtrMapConfig::STACK_PTR_MAP_OFF
                                                               : StackPtrMapConfig::STACK_PTR_MAP_ON;
    if (flags.stackGrowConfig > static_cast<U8>(StackGrowConfig::STACK_GROW_ON)) {
        LOG(RTLOG_FATAL, "Invalid stackGrowConfig byte in file %s: %u", GetBaseName().Str(),
            static_cast<unsigned>(flags.stackGrowConfig));
    }
    const auto fileStackGrow = flags.stackGrowConfig == 0
        ? (flags.hasStackPointerMap == 0 ? StackGrowConfig::STACK_GROW_OFF : StackGrowConfig::STACK_GROW_ON)
        : static_cast<StackGrowConfig>(flags.stackGrowConfig);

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
    const auto* v2 = reinterpret_cast<const CJFileHeaderV2*>(GetFileMetaAddr());
    if (v2->magic != CJ_METADATA_MAGIC || v2->version != CJ_METADATA_VERSION_V2 ||
        v2->sdkVersion.begin == 0 || v2->sdkVersion.end <= v2->sdkVersion.begin ||
        (v2->sdkVersion.end - v2->sdkVersion.begin) < sizeof(const char*)) {
        return CString("");
    }
    const char* ver = *reinterpret_cast<const char* const*>(v2->sdkVersion.begin);
    return ver != nullptr ? CString(ver) : CString("");
}
} // namespace MapleRuntime
