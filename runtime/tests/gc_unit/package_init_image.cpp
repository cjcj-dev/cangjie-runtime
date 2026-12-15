// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
#if defined(__linux__)
#include <cstddef>
#include <dlfcn.h>
#include "Loader/BinaryFile/CjFile/CjFileMeta.h"
#include "ObjectModel/RefField.h"
#include "Interpreter/RuntimeTypes.h"
using namespace MapleRuntime;
extern "C" void PackageInitImagePackage() {}
extern "C" void PackageInitImageUnit() {}
namespace {
struct ImageMetadata {
    CJFileHeaderV2 header {};
    CJGCFlagsTable flags { 1, 1, 0 };
    Uptr entries[1] { reinterpret_cast<Uptr>(&PackageInitImagePackage) };
    // A static root published by the library image itself. The product
    // registration entry (CjFileLoader.cpp:44 -> CJFile::LoadNativeCJFileMeta)
    // must hand this table to the root enumeration. The GC root table holds
    // slot addresses, as LoaderManager.h:25-27 declares.
    NativeSlot root { MAddress { 0 } };
    NativeSlot* roots[1] { nullptr };
    alignas(16) DYN_TypeInfo namedType {};
    DYN_ExtensionData extension {};
} metadata;
}
namespace {
unsigned int retainCalls = 0;
}
// The call must return through this image: namespace selection uses its PC.
extern "C" __attribute__((visibility("protected")))
void* __CJ_ImageRetainV1(const char* path, int flags)
{
    void* result = dlopen(path, flags);
    ++retainCalls;
    return result;
}
extern "C" unsigned int PackageInitImageRetainCalls() { return retainCalls; }
extern "C" void* PackageInitImageWrongInstance(const char*, int)
{
    return dlopen("libm.so.6", RTLD_NOW | RTLD_LOCAL);
}
extern "C" MAddress* PackageInitImageRootSlot() { return reinterpret_cast<MAddress*>(&metadata.root); }
extern "C" void PackageInitImageSetRoot(uintptr_t value)
{
    (void)metadata.root.Exchange(to_zpointer(static_cast<MAddress>(value)));
}
extern "C" void* PackageInitImageMetadata()
{
    metadata.roots[0] = &metadata.root;
    metadata.header.magic = CJ_METADATA_MAGIC;
    metadata.header.version = CJ_METADATA_VERSION_V2;
    metadata.header.tables[GC_FLAGS_TABLE] = {
        reinterpret_cast<Uptr>(&metadata.flags), reinterpret_cast<Uptr>(&metadata.flags) + sizeof(metadata.flags) };
    metadata.header.tables[GLOBAL_INIT_FUNC_TABLE] = {
        reinterpret_cast<Uptr>(metadata.entries), reinterpret_cast<Uptr>(metadata.entries) + sizeof(metadata.entries) };
    metadata.header.tables[GC_ROOT_TABLE] = {
        reinterpret_cast<Uptr>(metadata.roots), reinterpret_cast<Uptr>(metadata.roots) + sizeof(metadata.roots) };
    metadata.header.tables[EXTENSION_DATA_TABLE] = {
        reinterpret_cast<Uptr>(&metadata.extension),
        reinterpret_cast<Uptr>(&metadata.extension) + sizeof(metadata.extension) };
    return &metadata;
}

// Opt in only for the publication/unlink test; existing image cases retain
// their empty TI table. The type and name really belong to this unloadable DSO.
extern "C" DYN_TypeInfo* PackageInitImageNamedType()
{
    metadata.namedType.typeInfoName = "gc.lock:UnloadedPublication";
    metadata.header.tables[TYPE_INFO_TABLE] = {
        reinterpret_cast<Uptr>(&metadata.namedType),
        reinterpret_cast<Uptr>(&metadata.namedType) + sizeof(metadata.namedType) };
    return &metadata.namedType;
}
extern "C" DYN_ExtensionData* PackageInitImageExtension() { return &metadata.extension; }

namespace {
void (*unloadNotice)() = nullptr;
}
extern "C" void MRT_LibraryUnLoad(uint64_t);
extern "C" void PackageInitImageArmUnload(void (*notice)()) { unloadNotice = notice; }
__attribute__((destructor)) static void UnloadImage()
{
    if (unloadNotice != nullptr) {
        unloadNotice();
        MRT_LibraryUnLoad(reinterpret_cast<uintptr_t>(&metadata));
    }
}

#endif
