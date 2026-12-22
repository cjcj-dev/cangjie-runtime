// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#ifndef MRT_CJFILE_META_H
#define MRT_CJFILE_META_H
#include "ObjectModel/ExtensionData.h"
#include "ObjectModel/TypeExt.h"
namespace MapleRuntime {
enum CFileTable {
    // RW Section
    FUNC_DESC_TABLE,
    GLOBAL_INIT_FUNC_TABLE,
    STRING_POOL_DICT_TABLE,
    STRING_POOL_TABLE,
    STACK_MAP_TABLE, // StackMap Table
    GC_TIB_TABLE,
    GC_ROOT_TABLE,
    TYPE_TEMPLATE_TABLE,
    TYPE_INFO_TABLE,
    TYPE_FIELDS_TABLE,
    EXTENSION_DATA_TABLE,
    INNER_TYPE_EXTENSIONS_TABLE,
    OUTER_TYPE_EXTENSIONS_TABLE,
    STATIC_GI_TABLE,
    GC_FLAGS_TABLE,
    PACKINFO_TABLE,
    REFLECT_GV_TABLE,
    REFLECT_GI_TABLE,
    TYPE_EXT_TABLE,
    C_FILE_MAX
};

static constexpr U32 CJ_METADATA_MAGIC = 0x12345678u;
static constexpr U32 CJ_METADATA_VERSION_V2 = 0x80000001u;

struct TableRangeV2 {
    Uptr begin;
    Uptr end;
};

// Unified native linker-boundary metadata header (ELF __start_/__stop_,
// Mach-O section$start$/section$end$, COFF grouped $a/$z sentinels).
struct CJFileHeaderV2 {
    U32 magic;
    U32 version;
    // Formerly an unused checksum slot: legacy startup objects always emit 0.
    // Bits advertise optional trailing data appended after the V2 header.
    U64 flags;
    TableRangeV2 sdkVersion;
    TableRangeV2 tables[C_FILE_MAX];
};
static_assert(offsetof(CJFileHeaderV2, flags) == 8, "CJFileHeaderV2 flags offset");
// Fixed TableRangeV2 slots after the header, even when only slot 1 is advertised.
constexpr U64 CJ_HEADER_FLAG_MANAGED_CODE_MAP = 1ULL << 0;
constexpr U64 CJ_HEADER_FLAG_COMPACT_FUNC_MAP = 1ULL << 1;

// Both signed displacements are relative to the beginning of the record.
struct alignas(8) CompactFuncMapEntryV3 {
    I32 startRel;
    I32 descRel;
};
static_assert(sizeof(CompactFuncMapEntryV3) == 8, "V3 compact function map ABI");

static_assert(offsetof(CJFileHeaderV2, sdkVersion) == 16, "CJFileHeaderV2 sdkVersion offset");
static_assert(offsetof(CJFileHeaderV2, tables) == 16 + sizeof(TableRangeV2), "CJFileHeaderV2 tables offset");

using CJStackMapTable = struct {
    U32 stackMapTotalSize;
    void* stackMapBasePtr;
};

using CJTypeInfoTable = struct {
    U32 typeInfoTotalSize;
    TypeInfo* typeInfoBasePtr;
};

using CJTypeExtTable = struct {
    U32 typeExtTotalSize;
    TypeExt* typeExtBasePtr;
};

using CJFuncDescTable = struct {
    U32 funcDescTotalSize;
    FuncDescRef funcDescBasePtr;
};

using CJGlobalInitFuncTable = struct {
    U32 globalInitFuncTotalSize;
    Uptr* globalInitFuncBasePtr;
};

using CJGcTibTable = struct {
    U32 gcTibTotalSize;
    void* gcTibBasePtr;
};

using CJExtensionDataTable = struct {
    U32 extensionDataTotalSize;
    ExtensionData* extensionDataBasePtr;
};

using CJInnerTypeExtensionTable = struct {
    U32 innerTyExtensionTotalSize;
    void *innerTyExtensionBasePtr;
};

using CJOuterTypeExtensionTable = struct {
    U32 outerTyExtensionTotalSize;
    void *outerTyExtensionBasePtr;
};

using CJStaticGITable = struct {
    U32 staticGITotalSize;
    void* staticGIBasePtr;
};

struct CJGCFlagsTable {
    U8 withSafepoint;
    U8 withBarrier;
    U8 hasStackPointerMap;
    U8 stackGrowConfig = 0; // 0: off, 1: on
};

using CJPackageInfoTable = struct {
    U32 packageInfoTotalSize;
    Uptr packageInfoBasePtr;
};

using CJFileMeta = struct CJFileMetadata {
    CJStackMapTable stackMapTbl;
    CJTypeInfoTable typeInfoTbl;
    CJFuncDescTable funcDescTbl;
    CJGlobalInitFuncTable globalInitFuncTbl;
    CJGcTibTable gcTibTbl;
    CJExtensionDataTable extensionDataTbl;
    CJInnerTypeExtensionTable innerTyExtensionTbl;
    CJOuterTypeExtensionTable outerTyExtensionTbl;
    CJStaticGITable staticGITbl;
    CJGCFlagsTable gcFlagsTbl;
    CJPackageInfoTable packageInfoTbl;
    Uptr gcRootsAddr;
    U32 gcRootSize;
    CJTypeExtTable typeExtTbl;
};
} // namespace MapleRuntime
#endif // MRT_CJFILE_META_H
