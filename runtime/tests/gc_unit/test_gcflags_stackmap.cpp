// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

#include "gc_unittest.hpp"

#if defined(__linux__) || defined(__APPLE__)
#include <cstddef>
#include <sys/wait.h>
#include <unistd.h>

#include "Loader/BinaryFile/CjFile/CjFile.h"
#include "StackMap/CompressedStackMap.h"
#include "stack_map_config_scope.hpp"

using namespace MapleRuntime;

namespace {
struct Image {
    CJFileHeader header {};
    CJGCFlagsTable flags;
    alignas(Uptr) U8 map[32] {};
#if defined(__APPLE__)
    U32 fileSize = sizeof(Image);
    U32 tableSizes[C_FILE_MAX] {};
    U64 tableAddresses[C_FILE_MAX] {};
#endif

    Image(CJGCFlagsTable flags, bool wide = false, U32 flagSize = sizeof(CJGCFlagsTable)) : flags(flags)
    {
        // Both layouts have two records and a one-bit register bitmap.
        // The second record in the wide layout also sets SPRegIdx.
        constexpr U8 wideMap[] = {
            0x00, 0x20, 0x12, 0x11, 0x12, 0x04, // prologue and six widths
            0x10, 0x00, 0x00, 0x00, 0x01,
            0x24, 0x00, 0x00, 0x00, 0x21,       // PC and packed indices
            0x11, 0x01, 0x03, 0x02, 0x00,       // register, slot, line and derived tables
        };
        constexpr U8 legacyMap[] = {
            0x00, 0x20, 0x01, 0x70, 0x04,       // prologue and four widths
            0x10, 0x00, 0x00, 0x00, 0x01,
            0x24, 0x00, 0x00, 0x00, 0x01,
            0x11, 0x01, 0x03, 0x02, 0x00,
        };
        if (wide) {
            std::memcpy(map, wideMap, sizeof(wideMap));
        } else {
            std::memcpy(map, legacyMap, sizeof(legacyMap));
        }
#if defined(__APPLE__)
        header.cJFileSize = &fileSize;
        for (size_t i = 0; i < C_FILE_MAX; ++i) {
            header.tables[i] = { &tableAddresses[i], &tableSizes[i] };
        }
        tableSizes[GC_FLAGS_TABLE] = flagSize;
        tableAddresses[GC_FLAGS_TABLE] = reinterpret_cast<Uptr>(&this->flags);
        tableAddresses[STACK_MAP_TABLE] = reinterpret_cast<Uptr>(map);
        tableAddresses[GC_ROOT_TABLE] = reinterpret_cast<Uptr>(&header);
#else
        header.cJFileSize = sizeof(*this);
        header.tables[GC_FLAGS_TABLE] = { offsetof(Image, flags), flagSize };
        header.tables[STACK_MAP_TABLE] = { offsetof(Image, map), sizeof(map) };
#endif
    }
};

void ResetABI()
{
    CangjieRuntime::stackGrowConfig = StackGrowConfig::UNDEF;
    CangjieRuntime::stackPtrMapConfig = StackPtrMapConfig::UNDEF;
}

void CheckImage(CJGCFlagsTable flags, bool wide, StackGrowConfig grow, U32 flagSize = sizeof(CJGCFlagsTable))
{
    const GcUnit::StackMapConfigScope saved;
    ResetABI();
    Image image(flags, wide, flagSize);
    CJFile file(CString("gcflags-image"), reinterpret_cast<Uptr>(&image));
    file.LoadCJFileMeta();
    file.UnregisterFile();

    GC_EXPECT_EQ(CangjieRuntime::stackGrowConfig, grow);
    GC_EXPECT_EQ(CangjieRuntime::stackPtrMapConfig,
        wide ? StackPtrMapConfig::STACK_PTR_MAP_ON : StackPtrMapConfig::STACK_PTR_MAP_OFF);
    GC_EXPECT_EQ(CangjieRuntime::HasStackPointerMap(), wide);

    const auto* map = static_cast<const Uptr*>(file.GetCJFileMeta().stackMapTbl.stackMapBasePtr);
    constexpr Uptr startPC = 0x1000;
    constexpr Uptr sitePC = startPC + 36;
    const FramePrologue prologue(map, false);
    const StackMapTable table(prologue.GetNextTable(), prologue.GetSlotFormat());
    const auto result = table.GetLookupResult(startPC, sitePC);
    if (result == StackMapLookupResult::PC_MISS) {
        GcUnit::Fail(__FILE__, __LINE__, "exact stackmap PC lookup returned PC_MISS");
    }
    GC_EXPECT_EQ(result, StackMapLookupResult::FOUND);
    GC_EXPECT_EQ(table.GetLookupResult(startPC, startPC + 16), StackMapLookupResult::FOUND);
    GC_EXPECT_EQ(table.GetLookupResult(startPC, sitePC - 1), StackMapLookupResult::PC_MISS);
    const auto row = table.GetIdxSet(startPC, sitePC);
    GC_EXPECT_EQ(row.regIdx, 1U);
    GC_EXPECT_EQ(row.stackRegIdx, wide ? 1U : 0U);
    GC_EXPECT_EQ(row.stackSlotIdx, 0U);
    GC_EXPECT_TRUE(CompressedStackMapHead(map, false).GetStackMapEntry(startPC, sitePC).IsValid());
}

void CheckRejected(CJGCFlagsTable flags, const char* diagnostic, bool registerFirst = false)
{
    int output[2];
    GC_EXPECT_EQ(pipe(output), 0);
    const pid_t child = fork();
    if (child < 0) {
        close(output[0]);
        close(output[1]);
        GC_EXPECT_TRUE(child >= 0);
    }
    if (child == 0) {
        close(output[0]);
        if (dup2(output[1], STDERR_FILENO) < 0) {
            _exit(126);
        }
        close(output[1]);
        signal(SIGABRT, SIG_DFL);
        ResetABI();
        Image first({1, 1, 1, 1});
        CJFile firstFile(CString("gcflags-first"), reinterpret_cast<Uptr>(&first));
        if (registerFirst) {
            firstFile.LoadCJFileMeta();
        }
        Image image(flags);
        CJFile file(CString("gcflags-rejected"), reinterpret_cast<Uptr>(&image));
        file.LoadCJFileMeta();
        _exit(0);
    }
    close(output[1]);
    std::string transcript;
    char buffer[512];
    ssize_t count;
    while ((count = read(output[0], buffer, sizeof(buffer))) > 0) {
        transcript.append(buffer, count);
    }
    close(output[0]);
    int status = 0;
    GC_EXPECT_EQ(waitpid(child, &status, 0), child);
    std::fputs(transcript.c_str(), stderr);
    GC_EXPECT_TRUE(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
    GC_EXPECT_TRUE(transcript.find(diagnostic) != std::string::npos);
    GC_EXPECT_TRUE(transcript.find("gcflags-rejected") != std::string::npos);
}
} // namespace

GC_TEST(GCFlagsStackMap, MapOnGrowthOff) { CheckImage({1, 1, 1, 1}, true, StackGrowConfig::STACK_GROW_OFF); }
GC_TEST(GCFlagsStackMap, MapOnGrowthOn) { CheckImage({1, 1, 1, 2}, true, StackGrowConfig::STACK_GROW_ON); }
GC_TEST(GCFlagsStackMap, LegacyMapOff) { CheckImage({1, 1, 0, 0}, false, StackGrowConfig::STACK_GROW_OFF); }
GC_TEST(GCFlagsStackMap, LegacyMapOn) { CheckImage({1, 1, 1, 0}, true, StackGrowConfig::STACK_GROW_ON); }
GC_TEST(GCFlagsStackMap, LegacyThreeByteTable) { CheckImage({1, 1, 1, 3}, true, StackGrowConfig::STACK_GROW_ON, 3); }

GC_TEST(GCFlagsStackMap, RejectGrowthMismatch)
{
    CheckRejected({1, 1, 1, 2}, "The stack growth config is inconsistent", true);
}

GC_TEST(GCFlagsStackMap, RejectLayoutMismatch)
{
    CheckRejected({1, 1, 0, 0}, "The stackmap config is inconsistent", true);
}

GC_TEST(GCFlagsStackMap, RejectInvalidLayout)
{
    CheckRejected({1, 1, 2, 1}, "Invalid hasStackPointerMap byte");
}

GC_TEST(GCFlagsStackMap, RejectInvalidGrowth)
{
    CheckRejected({1, 1, 1, 3}, "Invalid stackGrowConfig byte");
}
#endif
