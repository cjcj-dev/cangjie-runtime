// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
#include <cstdio>
#include "Loader/BinaryFile/CjFile/CjFileMeta.h"
using namespace MapleRuntime;
extern "C" void MRT_LibraryOnLoad(uint64_t, bool);
extern "C" void MRT_LibraryUnLoad(uint64_t);
// The same public slot as the normally produced Section.cpp object. Its value
// and its native owner are both checked by product retention, not a pathname.
extern "C" { __attribute__((visibility("default"))) uintptr_t _CJMetadataStart = 0; }
namespace {
CJFileHeaderV2 header {};
const char* sdkVersion = "0.0.1";
CJGCFlagsTable flags { 1, 1, 0 };
unsigned initializations = 0, finalizations = 0;
struct NativeLifecycle {
    NativeLifecycle()
    {
        header.magic = CJ_METADATA_MAGIC;
        header.version = CJ_METADATA_VERSION_V2;
        header.sdkVersion = {
            reinterpret_cast<Uptr>(&sdkVersion), reinterpret_cast<Uptr>(&sdkVersion) + sizeof(sdkVersion) };
        header.tables[GC_FLAGS_TABLE] = {
            reinterpret_cast<Uptr>(&flags), reinterpret_cast<Uptr>(&flags) + sizeof(flags) };
        _CJMetadataStart = reinterpret_cast<uintptr_t>(&header);
        MRT_LibraryOnLoad(_CJMetadataStart, true);
        ++initializations;
        std::fprintf(stderr, "APPLE_FIXTURE_INIT count=%u\n", initializations);
    }
    ~NativeLifecycle()
    {
        ++finalizations;
        std::fprintf(stderr, "APPLE_FIXTURE_FINI count=%u\n", finalizations);
        MRT_LibraryUnLoad(_CJMetadataStart);
    }
} lifecycle;
}
extern "C" unsigned ReadScopeInitCount() { return initializations; }
extern "C" unsigned ReadScopeFiniCount() { return finalizations; }
extern "C" int ReadScopeValue() { return 37; }
