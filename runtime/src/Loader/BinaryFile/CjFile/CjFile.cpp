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
    usesMetaSections = true;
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
    cJFileMetaEnd = cJFileMetaBegin + sizeof(CJFileHeaderV2);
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

#if defined(_WIN64) || defined(__APPLE__)
void CJFile::RecordMetaSections(const CJFileHeader* header)
{
    metaSectionCount = 0;
    usesMetaSections = true;
    metaSections[metaSectionCount++] = { cJFileMetaBegin, cJFileMetaBegin + sizeof(CJFileHeader) };
    for (size_t i = 0; i < C_FILE_MAX; ++i) {
        if (header->tables[i].tableAddr == nullptr || header->tables[i].tableSize == nullptr) {
            continue;
        }
        const Uptr base = static_cast<Uptr>(*header->tables[i].tableAddr);
        const U32 size = *header->tables[i].tableSize;
        if (base != 0 && size != 0) {
            metaSections[metaSectionCount++] = { base, base + size };
        }
    }
}
#endif

#if defined(_WIN64)
void CJFile::LoadWinCJFileMeta()
{
    Uptr begin = GetFileMetaAddr();
    CJFileHeader* header = reinterpret_cast<CJFileHeader*>(begin);
    // Init TablePtrs
    cJFileMetaEnd = cJFileMetaBegin + *header->cJFileSize;
    RecordMetaSections(header);
    cJFileMeta.stackMapTbl.stackMapBasePtr = reinterpret_cast<void*>(*header->tables[STACK_MAP_TABLE].tableAddr);
    cJFileMeta.typeInfoTbl.typeInfoBasePtr = reinterpret_cast<TypeInfo*>(*header->tables[TYPE_INFO_TABLE].tableAddr);
    cJFileMeta.typeInfoTbl.typeInfoTotalSize = *header->tables[TYPE_INFO_TABLE].tableSize;
    cJFileMeta.funcDescTbl.funcDescBasePtr = reinterpret_cast<FuncDescRef>(*header->tables[FUNC_DESC_TABLE].tableAddr);
    cJFileMeta.globalInitFuncTbl.globalInitFuncTotalSize = *header->tables[GLOBAL_INIT_FUNC_TABLE].tableSize;
    cJFileMeta.globalInitFuncTbl.globalInitFuncBasePtr =
        reinterpret_cast<Uptr*>(*header->tables[GLOBAL_INIT_FUNC_TABLE].tableAddr);
    cJFileMeta.gcTibTbl.gcTibBasePtr = reinterpret_cast<void*>(*header->tables[GC_TIB_TABLE].tableAddr);
    cJFileMeta.extensionDataTbl.extensionDataTotalSize = *header->tables[EXTENSION_DATA_TABLE].tableSize;
    cJFileMeta.extensionDataTbl.extensionDataBasePtr =
        reinterpret_cast<ExtensionData*>(*header->tables[EXTENSION_DATA_TABLE].tableAddr);
    cJFileMeta.innerTyExtensionTbl.innerTyExtensionTotalSize = *header->tables[INNER_TYPE_EXTENSIONS_TABLE].tableSize;
    cJFileMeta.innerTyExtensionTbl.innerTyExtensionBasePtr =
        reinterpret_cast<void*>(*header->tables[INNER_TYPE_EXTENSIONS_TABLE].tableAddr);
    cJFileMeta.outerTyExtensionTbl.outerTyExtensionTotalSize =
        *header->tables[OUTER_TYPE_EXTENSIONS_TABLE].tableSize;
    cJFileMeta.outerTyExtensionTbl.outerTyExtensionBasePtr =
        reinterpret_cast<void*>(*header->tables[OUTER_TYPE_EXTENSIONS_TABLE].tableAddr);
    cJFileMeta.staticGITbl.staticGITotalSize = *header->tables[STATIC_GI_TABLE].tableSize;
    cJFileMeta.staticGITbl.staticGIBasePtr =
        reinterpret_cast<void*>(*header->tables[STATIC_GI_TABLE].tableAddr);
    const auto& gcFlags = header->tables[GC_FLAGS_TABLE];
    cJFileMeta.gcFlagsTbl = ReadGCFlags(*gcFlags.tableAddr, gcFlags.tableSize != nullptr ? *gcFlags.tableSize : 0);
    cJFileMeta.gcRootsAddr = *header->tables[GC_ROOT_TABLE].tableAddr;
    cJFileMeta.gcRootSize = *header->tables[GC_ROOT_TABLE].tableSize / sizeof(U64);
    cJFileMeta.packageInfoTbl.packageInfoBasePtr = *header->tables[PACKINFO_TABLE].tableAddr;
    cJFileMeta.packageInfoTbl.packageInfoTotalSize = *header->tables[PACKINFO_TABLE].tableSize;
    cJFileMeta.typeExtTbl.typeExtBasePtr = reinterpret_cast<TypeExt*>(*header->tables[TYPE_EXT_TABLE].tableAddr);
    cJFileMeta.typeExtTbl.typeExtTotalSize = *header->tables[TYPE_EXT_TABLE].tableSize;
    LoaderManager::GetInstance()->RegisterStaticRoots(cJFileMeta.gcRootsAddr, cJFileMeta.gcRootSize);
}
#elif defined(__APPLE__)
void CJFile::LoadMacCJFileMeta()
{
    Uptr begin = GetFileMetaAddr();
    CJFileHeader* header = reinterpret_cast<CJFileHeader*>(begin);
    // Init TablePtrs
    cJFileMetaEnd = cJFileMetaBegin + *header->cJFileSize;
    RecordMetaSections(header);
    cJFileMeta.stackMapTbl.stackMapBasePtr = reinterpret_cast<void*>(*header->tables[STACK_MAP_TABLE].tableAddr);
    cJFileMeta.typeInfoTbl.typeInfoBasePtr = reinterpret_cast<TypeInfo*>(*header->tables[TYPE_INFO_TABLE].tableAddr);
    cJFileMeta.typeInfoTbl.typeInfoTotalSize = *header->tables[TYPE_INFO_TABLE].tableSize;
    cJFileMeta.funcDescTbl.funcDescBasePtr = reinterpret_cast<FuncDescRef>(*header->tables[FUNC_DESC_TABLE].tableAddr);
    cJFileMeta.globalInitFuncTbl.globalInitFuncTotalSize = *header->tables[GLOBAL_INIT_FUNC_TABLE].tableSize;
    cJFileMeta.globalInitFuncTbl.globalInitFuncBasePtr =
        reinterpret_cast<Uptr*>(*header->tables[GLOBAL_INIT_FUNC_TABLE].tableAddr);
    cJFileMeta.gcTibTbl.gcTibBasePtr = reinterpret_cast<void*>(*header->tables[GC_TIB_TABLE].tableAddr);
    cJFileMeta.extensionDataTbl.extensionDataTotalSize = *header->tables[EXTENSION_DATA_TABLE].tableSize;
    cJFileMeta.extensionDataTbl.extensionDataBasePtr =
        reinterpret_cast<ExtensionData*>(*header->tables[EXTENSION_DATA_TABLE].tableAddr);
    cJFileMeta.innerTyExtensionTbl.innerTyExtensionTotalSize = *header->tables[INNER_TYPE_EXTENSIONS_TABLE].tableSize;
    cJFileMeta.innerTyExtensionTbl.innerTyExtensionBasePtr =
        reinterpret_cast<void*>(*header->tables[INNER_TYPE_EXTENSIONS_TABLE].tableAddr);
    cJFileMeta.outerTyExtensionTbl.outerTyExtensionTotalSize =
        *header->tables[OUTER_TYPE_EXTENSIONS_TABLE].tableSize;
    cJFileMeta.outerTyExtensionTbl.outerTyExtensionBasePtr =
        reinterpret_cast<void*>(*header->tables[OUTER_TYPE_EXTENSIONS_TABLE].tableAddr);
    cJFileMeta.staticGITbl.staticGITotalSize = *header->tables[STATIC_GI_TABLE].tableSize;
    cJFileMeta.staticGITbl.staticGIBasePtr =
        reinterpret_cast<void*>(*header->tables[STATIC_GI_TABLE].tableAddr);
    const auto& gcFlags = header->tables[GC_FLAGS_TABLE];
    cJFileMeta.gcFlagsTbl = ReadGCFlags(*gcFlags.tableAddr, gcFlags.tableSize != nullptr ? *gcFlags.tableSize : 0);
    cJFileMeta.gcRootsAddr = *header->tables[GC_ROOT_TABLE].tableAddr;
    cJFileMeta.gcRootSize = *header->tables[GC_ROOT_TABLE].tableSize / sizeof(U64);
    cJFileMeta.packageInfoTbl.packageInfoBasePtr = *header->tables[PACKINFO_TABLE].tableAddr;
    cJFileMeta.packageInfoTbl.packageInfoTotalSize = *header->tables[PACKINFO_TABLE].tableSize;
    cJFileMeta.typeExtTbl.typeExtBasePtr = reinterpret_cast<TypeExt*>(*header->tables[TYPE_EXT_TABLE].tableAddr);
    cJFileMeta.typeExtTbl.typeExtTotalSize = *header->tables[TYPE_EXT_TABLE].tableSize;
    LoaderManager::GetInstance()->RegisterStaticRoots(cJFileMeta.gcRootsAddr, cJFileMeta.gcRootSize);
}
#else
void CJFile::LoadLinuxCJFileMeta()
{
    Uptr begin = GetFileMetaAddr();
    CJFileHeader* header = reinterpret_cast<CJFileHeader*>(begin);

    // Init TablePtrs
    cJFileMetaEnd = cJFileMetaBegin + header->cJFileSize;
    cJFileMeta.stackMapTbl.stackMapBasePtr =
        reinterpret_cast<void*>(begin + header->tables[STACK_MAP_TABLE].tableOffset);
    cJFileMeta.typeInfoTbl.typeInfoBasePtr =
        reinterpret_cast<TypeInfo*>(begin + header->tables[TYPE_INFO_TABLE].tableOffset);
    cJFileMeta.typeInfoTbl.typeInfoTotalSize = header->tables[TYPE_INFO_TABLE].tableSize;
    cJFileMeta.funcDescTbl.funcDescBasePtr =
        reinterpret_cast<FuncDescRef>(begin + header->tables[FUNC_DESC_TABLE].tableOffset);
    cJFileMeta.globalInitFuncTbl.globalInitFuncTotalSize = header->tables[GLOBAL_INIT_FUNC_TABLE].tableSize;
    cJFileMeta.globalInitFuncTbl.globalInitFuncBasePtr =
        reinterpret_cast<Uptr*>(begin + header->tables[GLOBAL_INIT_FUNC_TABLE].tableOffset);
    cJFileMeta.gcTibTbl.gcTibBasePtr = reinterpret_cast<void*>(begin + header->tables[GC_TIB_TABLE].tableOffset);
    cJFileMeta.extensionDataTbl.extensionDataTotalSize = header->tables[EXTENSION_DATA_TABLE].tableSize;
    cJFileMeta.extensionDataTbl.extensionDataBasePtr =
        reinterpret_cast<ExtensionData*>(begin + header->tables[EXTENSION_DATA_TABLE].tableOffset);
    cJFileMeta.innerTyExtensionTbl.innerTyExtensionTotalSize = header->tables[INNER_TYPE_EXTENSIONS_TABLE].tableSize;
    cJFileMeta.innerTyExtensionTbl.innerTyExtensionBasePtr =
        reinterpret_cast<void*>(begin + header->tables[INNER_TYPE_EXTENSIONS_TABLE].tableOffset);
    cJFileMeta.outerTyExtensionTbl.outerTyExtensionTotalSize =
        header->tables[OUTER_TYPE_EXTENSIONS_TABLE].tableSize;
    cJFileMeta.outerTyExtensionTbl.outerTyExtensionBasePtr =
        reinterpret_cast<void*>(begin + header->tables[OUTER_TYPE_EXTENSIONS_TABLE].tableOffset);
    cJFileMeta.staticGITbl.staticGITotalSize = header->tables[STATIC_GI_TABLE].tableSize;
    cJFileMeta.staticGITbl.staticGIBasePtr =
        reinterpret_cast<void*>(begin + header->tables[STATIC_GI_TABLE].tableOffset);
    const auto& gcFlags = header->tables[GC_FLAGS_TABLE];
    cJFileMeta.gcFlagsTbl = ReadGCFlags(begin + gcFlags.tableOffset, gcFlags.tableSize);
    cJFileMeta.gcRootsAddr = begin + header->tables[GC_ROOT_TABLE].tableOffset;
    cJFileMeta.gcRootSize = header->tables[GC_ROOT_TABLE].tableSize / sizeof(ArchUInt);
    cJFileMeta.packageInfoTbl.packageInfoBasePtr = begin + header->tables[PACKINFO_TABLE].tableOffset;
    cJFileMeta.packageInfoTbl.packageInfoTotalSize = header->tables[PACKINFO_TABLE].tableSize;
    cJFileMeta.typeExtTbl.typeExtBasePtr =
        reinterpret_cast<TypeExt*>(begin + header->tables[TYPE_EXT_TABLE].tableOffset);
    cJFileMeta.typeExtTbl.typeExtTotalSize = header->tables[TYPE_EXT_TABLE].tableSize;
    LoaderManager::GetInstance()->RegisterStaticRoots(cJFileMeta.gcRootsAddr, cJFileMeta.gcRootSize);
}
#endif

void CJFile::LoadCJFileMeta()
{
    const auto* probe = reinterpret_cast<const CJFileHeaderV2*>(GetFileMetaAddr());
    if (probe->magic == CJ_METADATA_MAGIC && probe->version == CJ_METADATA_VERSION_V2) {
        LoadNativeCJFileMeta();
    } else {
#if defined(_WIN64)
        LoadWinCJFileMeta();
#elif defined(__APPLE__)
        LoadMacCJFileMeta();
#else
        LoadLinuxCJFileMeta();
#endif
    }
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
    if (usesMetaSections) {
        for (size_t i = 0; i < metaSectionCount; ++i) {
            if (metaSections[i].begin <= addr && addr < metaSections[i].end) {
                return true;
            }
        }
        return false;
    }
    return cJFileMetaBegin <= addr && addr < cJFileMetaEnd;
}

void CJFile::GetGlobalInitFunc(std::vector<Uptr> &globalInitFuncs) const
{
    CString globalInitFuncName = "_CGP";
    const CJFileMeta& cFileMeta = GetCJFileMeta();
    Uptr* globalInitPtr = cFileMeta.globalInitFuncTbl.globalInitFuncBasePtr;
    size_t sectionSize = cFileMeta.globalInitFuncTbl.globalInitFuncTotalSize;
#ifdef __APPLE__
    size_t offset = 0;
    while (offset < sectionSize) {
        uint8_t* funcPtrField = reinterpret_cast<uint8_t*>(globalInitPtr) + offset;
        offset += sizeof(void*);
        char* funcNamePtr = reinterpret_cast<char*>(globalInitPtr) + offset;
        offset += strlen(funcNamePtr) + 1; // 1: '\0\' takes one charactor length.
        offset = AlignUp(offset, static_cast<size_t>(8)); // 8: apple xcode needs aligment.
        CString funcName(funcNamePtr);
        if (funcName.Find(globalInitFuncName.Str()) != -1) {
            Uptr globalInitFunc = *reinterpret_cast<Uptr*>(funcPtrField);
            globalInitFuncs.emplace_back(globalInitFunc);
        }
    }
#else
    U32 cnt = sectionSize / sizeof(Uptr);
    for (U32 i = 0; i < cnt; ++i) {
        auto func = reinterpret_cast<Uptr>(*(globalInitPtr + i));
        CHECK_DETAIL(func != 0, "global init func could not be null");
        globalInitFuncs.emplace_back(func);
    }
#endif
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
    Uptr begin = GetFileMetaAddr();
    const auto* v2 = reinterpret_cast<const CJFileHeaderV2*>(begin);
    if (v2->magic == CJ_METADATA_MAGIC && v2->version == CJ_METADATA_VERSION_V2) {
        if (v2->sdkVersion.begin == 0 || v2->sdkVersion.end <= v2->sdkVersion.begin ||
            (v2->sdkVersion.end - v2->sdkVersion.begin) < sizeof(const char*)) {
            return CString("");
        }
        const char* ver = *reinterpret_cast<const char* const*>(v2->sdkVersion.begin);
        return ver != nullptr ? CString(ver) : CString("");
    }
    CJFileHeader* header = reinterpret_cast<CJFileHeader*>(begin);
#if defined(__APPLE__)
    return CString(reinterpret_cast<char*>(*reinterpret_cast<U64*>(*header->cJSDKVersionPtr)));
#elif defined(_WIN64)
    return CString(reinterpret_cast<char*>(*reinterpret_cast<U64*>(*header->cJSDKVersionPtr)));
#else
    return CString(reinterpret_cast<char*>(*reinterpret_cast<Uptr*>(begin + header->cJSDKVersionOffset)));
#endif
}
} // namespace MapleRuntime
