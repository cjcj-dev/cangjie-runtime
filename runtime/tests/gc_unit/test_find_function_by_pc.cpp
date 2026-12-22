// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

// Interior-PC lookup over the {startPC, descriptor} map: the containing function
// is found from the PC and codeSize alone, never from a stack slot.

#include <atomic>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <thread>

#include <sys/wait.h>
#include <unistd.h>

#include "Common/StackType.h"
#include "Loader/BinaryFile/CjFile/CjFileMeta.h"
#include "Loader/ElfUnloadQuiescence.h"
#include "UnwindStack/StackInfo.h"
#include "gc_unittest.hpp"

using namespace MapleRuntime;

// Never executed. Offsets below are carved out of this block.
asm(".pushsection .text.gc_unit_find_function,\"ax\",%progbits\n"
    ".balign 4096\n"
    ".type gc_unit_find_function_code, %function\n"
    "gc_unit_find_function_code:\n"
    ".fill 4096, 1, 0\n"
    ".size gc_unit_find_function_code, 4096\n"
    ".popsection\n");
extern "C" const unsigned char gc_unit_find_function_code[] __attribute__((visibility("hidden")));

namespace {
using Function = ElfUnloadQuiescence::ImageAddressMap::Function;
using Resolved = ElfUnloadQuiescence::ResolvedFunction;

struct alignas(Uptr) Descriptor {
    U32 words[16] {}; // MFuncDesc: stackMap at word 0, codeSize at word 1
    Uptr Address() const { return reinterpret_cast<Uptr>(this); }
};

template<size_t N>
struct ImageFixture {
    CJFileHeaderV2 header {};
    TableRangeV2 managedCodeMap {}; // LinkImage reads it right after the header.
    Function map[N] {};
    size_t count { 0 };

    void Add(Uptr startPC, const Descriptor& descriptor) { map[count++] = { startPC, descriptor.Address() }; }
    Uptr Metadata() const { return reinterpret_cast<Uptr>(&header); }
    void Link()
    {
        header.magic = CJ_METADATA_MAGIC;
        header.version = CJ_METADATA_VERSION_V2;
        header.flags = CJ_HEADER_FLAG_MANAGED_CODE_MAP;
        managedCodeMap = { reinterpret_cast<Uptr>(&map[0]), reinterpret_cast<Uptr>(&map[count]) };
        ElfUnloadQuiescence::LinkImage(Metadata());
    }
};

// Layout: first [0x000,0x040) | second [0x040,0x080) | gap | third [0x100,0x140)
//         | zero-size at 0x180 | duplicated [0x200,0x240) with two descriptors.
// |second| belongs to another image, so the two image spans overlap.
struct Layout {
    Descriptor first;
    Descriptor second;
    Descriptor third;
    Descriptor zeroSize;
    Descriptor duplicated[2];
    ImageFixture<8> outer;
    ImageFixture<1> inner;

    static Uptr Pc(Uptr offset) { return reinterpret_cast<Uptr>(gc_unit_find_function_code) + offset; }

    void Link()
    {
        first.words[1] = second.words[1] = third.words[1] = 0x40;
        zeroSize.words[1] = 0;
        duplicated[0].words[1] = duplicated[1].words[1] = 0x40;
        // Out of order on purpose, with one exact duplicate record.
        outer.Add(Pc(0x200), duplicated[1]);
        outer.Add(Pc(0x180), zeroSize);
        outer.map[outer.count++] = { Pc(0x190), ~static_cast<Uptr>(0) };
        outer.Add(Pc(0x100), third);
        outer.Add(Pc(0x000), first);
        outer.Add(Pc(0x100), third);
        outer.Add(Pc(0x200), duplicated[0]);
        inner.Add(Pc(0x040), second);
        outer.Link();
        inner.Link();
    }
    void Unlink()
    {
        ElfUnloadQuiescence::UnlinkImage(inner.Metadata());
        ElfUnloadQuiescence::UnlinkImage(outer.Metadata());
    }
};

Layout layout; // static storage: LinkImage requires metadata inside the image

class LinkedLayout {
public:
    LinkedLayout()
    {
        layout = {};
        layout.Link();
    }
    ~LinkedLayout() { layout.Unlink(); }
};

void ExpectFunction(Resolved actual, Uptr startOffset, const Descriptor& descriptor)
{
    GC_EXPECT_EQ(actual.startPC, Layout::Pc(startOffset));
    GC_EXPECT_EQ(actual.descriptor, descriptor.Address());
}

void ExpectNone(Resolved actual)
{
    GC_EXPECT_EQ(actual.startPC, static_cast<Uptr>(0));
    GC_EXPECT_EQ(actual.descriptor, static_cast<Uptr>(0));
}
} // namespace

namespace {
// Keep the records between two executable ranges and two descriptors so
// both displacements exercise both signs, independent of linker layout.
asm(".pushsection .text.gc_unit_compact,\"ax\",%progbits\n"
    ".balign 8\n"
    "gc_unit_compact_first: .zero 64\n"
    "gc_unit_compact_desc1: .long 0, 64\n"
    ".zero 56\n"
    "gc_unit_compact_map:\n"
    ".long gc_unit_compact_first - gc_unit_compact_map, gc_unit_compact_desc1 - gc_unit_compact_map\n"
    ".long 0, 0\n"
    ".Lcompact_last:\n"
    ".long gc_unit_compact_last - .Lcompact_last, gc_unit_compact_desc2 - .Lcompact_last\n"
    "gc_unit_compact_desc2: .long 0, 64\n"
    ".zero 56\n"
    "gc_unit_compact_last: .zero 64\n"
    ".popsection\n");
extern "C" {
extern const unsigned char gc_unit_compact_first[], gc_unit_compact_last[];
extern const Descriptor gc_unit_compact_desc1, gc_unit_compact_desc2;
extern const CompactFuncMapEntryV3 gc_unit_compact_map[3];
}

struct DualMapFixture {
    CJFileHeaderV2 header {};
    TableRangeV2 legacy {};
    TableRangeV2 compact {};
    Function records[2] {};
    Descriptor descriptor {};
};

void CheckFunctionMaps(U64 flags, bool populateLegacy, TableRangeV2 compact, bool expectCompact)
{
    static DualMapFixture image;
    image = {};
    image.header.magic = CJ_METADATA_MAGIC;
    image.header.version = CJ_METADATA_VERSION_V2;
    image.header.flags = flags;
    const Uptr first = reinterpret_cast<Uptr>(gc_unit_compact_first);
    const Uptr last = reinterpret_cast<Uptr>(gc_unit_compact_last);
    const Uptr legacyPC = Layout::Pc(0x300);
    image.descriptor.words[1] = 16;
    if (populateLegacy) {
        image.records[0] = { legacyPC, image.descriptor.Address() };
        image.records[1] = { first, gc_unit_compact_desc1.Address() }; // duplicate across formats
        image.legacy = { reinterpret_cast<Uptr>(image.records), reinterpret_cast<Uptr>(image.records + 2) };
    }
    image.compact = compact;
    const Uptr metadata = reinterpret_cast<Uptr>(&image.header);
    auto linked = ElfUnloadQuiescence::LinkImage(metadata);
    const bool expectLegacy = populateLegacy && (flags & CJ_HEADER_FLAG_MANAGED_CODE_MAP);
    {
        ElfUnloadQuiescence::ReadScope reader;
        GC_EXPECT_EQ(linked->functionRanges.size(), expectCompact && expectLegacy ? 3u : 2u);
        GC_EXPECT_EQ(ElfUnloadQuiescence::IsManagedAddress(legacyPC), expectLegacy);
        GC_EXPECT_EQ(ElfUnloadQuiescence::FindFunctionDescriptor(legacyPC),
                     expectLegacy ? image.descriptor.Address() : 0);
        GC_EXPECT_EQ(ElfUnloadQuiescence::FindFunctionByPC(first + 64).descriptor, gc_unit_compact_desc1.Address());
        GC_EXPECT_EQ(ElfUnloadQuiescence::IsManagedAddress(last + 63), expectCompact);
        GC_EXPECT_EQ(ElfUnloadQuiescence::FindFunctionDescriptor(last),
                     expectCompact ? gc_unit_compact_desc2.Address() : 0);
        GC_EXPECT_EQ(ElfUnloadQuiescence::FindFunctionByPC(last, false).startPC, expectCompact ? last : 0);
        ExpectNone(ElfUnloadQuiescence::FindFunctionByPC(last + 64, false));
    }
    ElfUnloadQuiescence::UnlinkImage(metadata);
}

TableRangeV2 CompactTable()
{
    return { reinterpret_cast<Uptr>(gc_unit_compact_map), reinterpret_cast<Uptr>(gc_unit_compact_map + 3) };
}
} // namespace

GC_TEST(FindFunctionByPC, CompactSignedOffsetsAndPadding)
{
    CheckFunctionMaps(2, true, CompactTable(), true); // unadvertised slot 0 must be ignored
    CheckFunctionMaps(3, false, CompactTable(), true);
}

GC_TEST(FindFunctionByPC, MixedMapsMergeAndDeduplicate)
{
    CheckFunctionMaps(1, true, CompactTable(), false);
    CheckFunctionMaps(3, true, CompactTable(), true);
}

GC_TEST(FindFunctionByPC, InvalidCompactRangePreservesLegacy)
{
    const auto table = CompactTable();
    CheckFunctionMaps(3, true, { table.end, table.begin }, false);
    CheckFunctionMaps(3, true, { table.begin, table.end - 1 }, false);
    CheckFunctionMaps(3, true, { table.begin + 4, table.end + 4 }, false);
    CheckFunctionMaps(3, true, { 8, 16 }, false);
    CheckFunctionMaps(3, true, { table.begin, table.begin }, false);
}

GC_TEST(FindFunctionByPC, InteriorPcResolvesToContainingFunction)
{
    LinkedLayout linked;
    ElfUnloadQuiescence::ReadScope reader;
    for (Uptr offset : { 0x000, 0x001, 0x020, 0x03f }) {
        ExpectFunction(ElfUnloadQuiescence::FindFunctionByPC(Layout::Pc(offset), false), 0x000, layout.first);
    }
    // Interleaved image: its span lies inside the outer image's span.
    ExpectFunction(ElfUnloadQuiescence::FindFunctionByPC(Layout::Pc(0x060), false), 0x040, layout.second);
    for (Uptr offset : { 0x100, 0x120, 0x13f }) {
        ExpectFunction(ElfUnloadQuiescence::FindFunctionByPC(Layout::Pc(offset), false), 0x100, layout.third);
    }
}

GC_TEST(FindFunctionByPC, ReturnAddressAtEndResolvesToCaller)
{
    LinkedLayout linked;
    ElfUnloadQuiescence::ReadScope reader;
    // |first| ends in a call; its return address is the entry of |second|.
    ExpectFunction(ElfUnloadQuiescence::FindFunctionByPC(Layout::Pc(0x040)), 0x000, layout.first);
    ExpectFunction(ElfUnloadQuiescence::FindFunctionByPC(Layout::Pc(0x041)), 0x040, layout.second);
    // The same with nothing managed behind the caller.
    ExpectFunction(ElfUnloadQuiescence::FindFunctionByPC(Layout::Pc(0x140)), 0x100, layout.third);
}

GC_TEST(FindFunctionByPC, ExactPcAtEntryResolvesToEnteredFunction)
{
    LinkedLayout linked;
    ElfUnloadQuiescence::ReadScope reader;
    ExpectFunction(ElfUnloadQuiescence::FindFunctionByPC(Layout::Pc(0x040), false), 0x040, layout.second);
}

GC_TEST(FindFunctionByPC, PcOutsideEveryFunctionIsNotFound)
{
    LinkedLayout linked;
    ElfUnloadQuiescence::ReadScope reader;
    for (Uptr offset : { 0x080, 0x0c0, 0x0ff, 0x140, 0x240, 0xfff }) {
        ExpectNone(ElfUnloadQuiescence::FindFunctionByPC(Layout::Pc(offset), false));
    }
    ExpectNone(ElfUnloadQuiescence::FindFunctionByPC(Layout::Pc(0x081)));
    ExpectNone(ElfUnloadQuiescence::FindFunctionByPC(0));
    ExpectNone(ElfUnloadQuiescence::FindFunctionByPC(0, false));
    ExpectNone(ElfUnloadQuiescence::FindFunctionByPC(~static_cast<Uptr>(0)));
}

GC_TEST(FindFunctionByPC, ZeroCodeSizeIsRejected)
{
    LinkedLayout linked;
    ElfUnloadQuiescence::ReadScope reader;
    for (Uptr offset : { 0x180, 0x181, 0x190, 0x191 }) {
        ExpectNone(ElfUnloadQuiescence::FindFunctionByPC(Layout::Pc(offset), false));
        ExpectNone(ElfUnloadQuiescence::FindFunctionByPC(Layout::Pc(offset)));
        GC_EXPECT_FALSE(ElfUnloadQuiescence::IsManagedAddress(Layout::Pc(offset)));
        GC_EXPECT_EQ(ElfUnloadQuiescence::FindFunctionDescriptor(Layout::Pc(offset)), static_cast<Uptr>(0));
    }
}

GC_TEST(FindFunctionByPC, SharedStartPcSelectsLowestDescriptorAndHonoursHint)
{
    LinkedLayout linked;
    ElfUnloadQuiescence::ReadScope reader;
    ExpectFunction(ElfUnloadQuiescence::FindFunctionByPC(Layout::Pc(0x220)), 0x200, layout.duplicated[0]);
    GC_EXPECT_EQ(ElfUnloadQuiescence::FindFunctionDescriptor(Layout::Pc(0x200)), layout.duplicated[0].Address());
    GC_EXPECT_EQ(ElfUnloadQuiescence::FindFunctionDescriptor(Layout::Pc(0x200), layout.duplicated[1].Address()),
                 layout.duplicated[1].Address());
    // Exact-start lookup does not accept an interior PC.
    GC_EXPECT_EQ(ElfUnloadQuiescence::FindFunctionDescriptor(Layout::Pc(0x201)), static_cast<Uptr>(0));
    GC_EXPECT_EQ(ElfUnloadQuiescence::FindFunctionDescriptor(Layout::Pc(0x040)), layout.second.Address());
}

GC_TEST(FindFunctionByPC, FrameResolutionIgnoresTheStackSlots)
{
    LinkedLayout linked;
    ElfUnloadQuiescence::ReadScope reader;
    // Poisoned words where compiled frames used to store the descriptor and start PC.
    struct { Uptr descriptorSlot; Uptr startSlot; FrameAddress frame; } stack { 0xdead0001, 0xdead0002, {} };
    MachineFrame machine;
    machine.SetFA(&stack.frame);
    machine.SetIP(reinterpret_cast<const uint32_t*>(Layout::Pc(0x040)));
    FrameInfo frame(machine, FrameType::MANAGED);
    frame.ResolveProcInfo();
    GC_EXPECT_EQ(reinterpret_cast<Uptr>(frame.GetFuncStartPC()), Layout::Pc(0x000));
    GC_EXPECT_EQ(reinterpret_cast<Uptr>(frame.GetFuncDesc()), layout.first.Address());
    // The cached pair survives copies into the signal frame type.
    SigHandlerFrameinfo copied;
    copied = frame;
    GC_EXPECT_EQ(reinterpret_cast<Uptr>(copied.GetFuncDesc()), layout.first.Address());
    // An interrupted entry instruction belongs to the entered function.
    copied.ResolveProcInfo(false);
    GC_EXPECT_EQ(reinterpret_cast<Uptr>(copied.GetFuncStartPC()), Layout::Pc(0x040));
    GC_EXPECT_EQ(reinterpret_cast<Uptr>(copied.GetFuncDesc()), layout.second.Address());
    copied.Reset();
    GC_EXPECT_TRUE(copied.GetFuncDesc() == nullptr && copied.GetFuncStartPC() == nullptr);
}

GC_TEST(FindFunctionByPC, UnlinkedImageIsNotFound)
{
    { LinkedLayout linked; }
    ElfUnloadQuiescence::ReadScope reader;
    ExpectNone(ElfUnloadQuiescence::FindFunctionByPC(Layout::Pc(0x020)));
    GC_EXPECT_EQ(ElfUnloadQuiescence::FindFunctionDescriptor(Layout::Pc(0x000)), static_cast<Uptr>(0));
}

GC_TEST(FindFunctionByPC, ReclaimableImagesRequireReader)
{
    LinkedLayout linked;
    if constexpr (ElfUnloadQuiescence::RetainsNativeImages()) {
        // Images are never unmapped here, so no admission is required.
        std::fprintf(stderr, "FIND_FUNCTION_READER_ASSERT not-applicable retains-native-images=1\n");
        ExpectFunction(ElfUnloadQuiescence::FindFunctionByPC(Layout::Pc(0x020)), 0x000, layout.first);
    } else {
        const pid_t child = fork();
        GC_EXPECT_TRUE(child >= 0);
        if (child == 0) {
            (void)ElfUnloadQuiescence::FindFunctionByPC(Layout::Pc(0x020));
            _exit(0);
        }
        int status = 0;
        GC_EXPECT_EQ(waitpid(child, &status, 0), child);
        GC_EXPECT_TRUE(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
        ElfUnloadQuiescence::ReadScope reader;
        ExpectFunction(ElfUnloadQuiescence::FindFunctionByPC(Layout::Pc(0x020)), 0x000, layout.first);
    }
}

GC_TEST(FindFunctionByPC, EmptyTableAndSingleImage)
{
    static ImageFixture<1> image;
    static Descriptor descriptor;
    image = {};
    const auto pc = Layout::Pc(0x300);
    image.Link();
    {
        ElfUnloadQuiescence::ReadScope reader;
        ExpectNone(ElfUnloadQuiescence::FindFunctionByPC(pc, false));
        GC_EXPECT_EQ(ElfUnloadQuiescence::FindFunctionDescriptor(pc), static_cast<Uptr>(0));
    }
    ElfUnloadQuiescence::UnlinkImage(image.Metadata());
    descriptor.words[1] = 16;
    image.Add(pc, descriptor);
    image.Link();
    {
        ElfUnloadQuiescence::ReadScope reader;
        ExpectNone(ElfUnloadQuiescence::FindFunctionByPC(pc));
        ExpectFunction(ElfUnloadQuiescence::FindFunctionByPC(pc, false), 0x300, descriptor);
        ExpectFunction(ElfUnloadQuiescence::FindFunctionByPC(pc + 16), 0x300, descriptor);
        ExpectNone(ElfUnloadQuiescence::FindFunctionByPC(pc + 16, false));
    }
    ElfUnloadQuiescence::UnlinkImage(image.Metadata());
}

GC_TEST(FindFunctionByPC, UnwindSlotFreeFramesAtBothKindsOfBoundary)
{
    LinkedLayout linked;
    ElfUnloadQuiescence::ReadScope reader;
    // Only the ordinary frame records exist. The first call returns to
    // another function's entry and the second returns into a native gap.
    FrameAddress chain[2] {};
    chain[0].callerFrameAddress = &chain[1];
    chain[0].returnAddress = reinterpret_cast<const uint32_t*>(Layout::Pc(0x140));
    UnwindContext context;
    context.anchorFA = nullptr;
    context.frameInfo.mFrame.SetFA(&chain[0]);
    context.frameInfo.mFrame.SetIP(reinterpret_cast<const uint32_t*>(Layout::Pc(0x040)));
    StackFrameStream stream(&context, StackFrameStream::UpdateMap::SKIP);
    stream.Start();
    GC_EXPECT_TRUE(stream.Current().GetFrameType() == FrameType::MANAGED);
    GC_EXPECT_EQ(reinterpret_cast<Uptr>(stream.Current().GetFuncDesc()), layout.first.Address());
    stream.Next();
    GC_EXPECT_TRUE(stream.Current().GetFrameType() == FrameType::MANAGED);
    GC_EXPECT_EQ(reinterpret_cast<Uptr>(stream.Current().GetFuncStartPC()), Layout::Pc(0x100));
    GC_EXPECT_EQ(reinterpret_cast<Uptr>(stream.Current().GetFuncDesc()), layout.third.Address());
    GC_EXPECT_EQ(reinterpret_cast<Uptr>(stream.Current().mFrame.GetIP()), Layout::Pc(0x140));
    stream.Next();
    GC_EXPECT_TRUE(stream.IsDone());
}

GC_TEST(FindFunctionByPC, ConcurrentLookupDuringRegistrationAndUnlink)
{
    static ImageFixture<1> image;
    static Descriptor descriptor;
    image = {};
    descriptor.words[1] = 16;
    const auto pc = Layout::Pc(0x300);
    image.Add(pc, descriptor);
    std::atomic<unsigned> phase { 0 };
    std::atomic<unsigned> observed { 0 };
    constexpr unsigned rounds = 64;
    bool valid = true;
    std::thread reader([&] {
        for (;;) {
            ElfUnloadQuiescence::ReadScope scope;
            const unsigned current = phase.load();
            const auto result = ElfUnloadQuiescence::FindFunctionByPC(pc + 16);
            const auto exact = ElfUnloadQuiescence::FindFunctionDescriptor(pc);
            const bool hit = result.startPC == pc && result.descriptor == descriptor.Address();
            const bool miss = result.startPC == 0 && result.descriptor == 0;
            valid &= (hit || miss) && (exact == 0 || exact == descriptor.Address());
            // Writer waits for this observation after each publication.
            // Between phases either complete snapshot is legal.
            if (current != observed.load()) {
                valid &= current % 2 ? hit && exact == descriptor.Address() : miss && exact == 0;
                observed.store(current);
                if (current == rounds * 2) { break; }
            }
        }
    });
    for (unsigned i = 1; i <= rounds * 2; ++i) {
        if (i % 2) {
            image.Link();
        } else if constexpr (ElfUnloadQuiescence::RetainsNativeImages()) {
            ElfUnloadQuiescence::UnlinkImage(image.Metadata());
        } else {
            ElfUnloadQuiescence::UnloadScope writer(image.Metadata());
            ElfUnloadQuiescence::UnlinkImage(image.Metadata());
            writer.Synchronize();
            writer.OpenAdmission();
        }
        phase.store(i);
        while (observed.load() != i) { std::this_thread::yield(); }
    }
    reader.join();
    GC_EXPECT_TRUE(valid);
}
