// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

#include <atomic>
#include <cstring>
#include <thread>

#include "Loader/BinaryFile/CjFile/CjFileMeta.h"
#include "Loader/ElfUnloadQuiescence.h"
#include "gc_unittest.hpp"

using namespace MapleRuntime;

namespace {
__attribute__((noinline)) void ManagedEntry() {}
__attribute__((noinline)) void NativeEntry() {}

struct ImageFixture {
    // Separate, always-zero MFuncDesc: its codeSize (offset sizeof(U32)) is 0
    // independent of where the image is loaded, unlike any word adjacent to map[].
    alignas(Uptr) unsigned char zeroSizeDescriptor[32] {};
    alignas(Uptr) unsigned char descriptor[32] {};
    ElfUnloadQuiescence::ImageAddressMap::Function map[1] {};
    CJFileHeaderV2 header {};
    TableRangeV2 managedCodeMap {};

    ImageFixture()
    {
        const U32 size = 1;
        std::memcpy(descriptor + sizeof(U32), &size, sizeof(size));
        map[0] = { reinterpret_cast<Uptr>(&ManagedEntry), reinterpret_cast<Uptr>(descriptor) };
        header.magic = CJ_METADATA_MAGIC;
        header.version = CJ_METADATA_VERSION_V2;
        header.flags = CJ_HEADER_FLAG_MANAGED_CODE_MAP;
        managedCodeMap = { reinterpret_cast<Uptr>(&map[0]), reinterpret_cast<Uptr>(&map[1]) };
    }
};
} // namespace

GC_TEST(ForwardManagedPc, ExactMapAndSameImageNativeMiss)
{
    static ImageFixture fixture;
    const Uptr metadata = reinterpret_cast<Uptr>(&fixture.header);
    ElfUnloadQuiescence::LinkImage(metadata);
    GC_EXPECT_TRUE(ElfUnloadQuiescence::IsManagedAddress(reinterpret_cast<Uptr>(&ManagedEntry)));
    GC_EXPECT_FALSE(ElfUnloadQuiescence::IsManagedAddress(reinterpret_cast<Uptr>(&NativeEntry)));
    ElfUnloadQuiescence::UnlinkImage(metadata);
    GC_EXPECT_FALSE(ElfUnloadQuiescence::IsManagedAddress(reinterpret_cast<Uptr>(&ManagedEntry)));
}

GC_TEST(ForwardManagedPc, MapAdvertisementIsRequired)
{
    static ImageFixture fixture;
    const Uptr metadata = reinterpret_cast<Uptr>(&fixture.header);
    fixture.header.flags = 0;
    ElfUnloadQuiescence::LinkImage(metadata);
    GC_EXPECT_FALSE(ElfUnloadQuiescence::IsManagedAddress(reinterpret_cast<Uptr>(&ManagedEntry)));
    ElfUnloadQuiescence::UnlinkImage(metadata);
    fixture.header.flags = CJ_HEADER_FLAG_MANAGED_CODE_MAP;
}

GC_TEST(ForwardManagedPc, MapDescriptorPairingIsExact)
{
    // Each {startPC, descriptor} record (LLVM CJMetadata.cpp FunctionMapSection)
    // is bounded by its own descriptor's codeSize: [startPC, startPC + codeSize).
    // Two independent images, each linked once, so no re-registration state is involved.
    static ImageFixture exact;
    static ImageFixture zeroSize;
    zeroSize.map[0].descriptor = reinterpret_cast<Uptr>(zeroSize.zeroSizeDescriptor);
    const Uptr managedPc = reinterpret_cast<Uptr>(&ManagedEntry);

    const Uptr exactMetadata = reinterpret_cast<Uptr>(&exact.header);
    ElfUnloadQuiescence::LinkImage(exactMetadata);
    GC_EXPECT_TRUE(ElfUnloadQuiescence::IsManagedAddress(managedPc));
    GC_EXPECT_FALSE(ElfUnloadQuiescence::IsManagedAddress(managedPc + 1));
    {
        ElfUnloadQuiescence::ReadScope reader;
        const auto result = ElfUnloadQuiescence::FindFunctionByPC(managedPc + 1);
        GC_EXPECT_EQ(result.startPC, managedPc);
        GC_EXPECT_EQ(result.descriptor, reinterpret_cast<Uptr>(exact.descriptor));
    }
    ElfUnloadQuiescence::UnlinkImage(exactMetadata);

    const Uptr zeroSizeMetadata = reinterpret_cast<Uptr>(&zeroSize.header);
    ElfUnloadQuiescence::LinkImage(zeroSizeMetadata);
    GC_EXPECT_FALSE(ElfUnloadQuiescence::IsManagedAddress(managedPc));
    ElfUnloadQuiescence::UnlinkImage(zeroSizeMetadata);
}

GC_TEST(ForwardManagedPc, ConcurrentReadDuringUnregister)
{
    static ImageFixture fixture;
    const Uptr metadata = reinterpret_cast<Uptr>(&fixture.header);
    ElfUnloadQuiescence::LinkImage(metadata);
    std::atomic<bool> stop { false };
    std::atomic<bool> sawManaged { false };
    std::thread reader([&]() {
        while (!stop.load(std::memory_order_relaxed)) {
            sawManaged.store(ElfUnloadQuiescence::IsManagedAddress(reinterpret_cast<Uptr>(&ManagedEntry)),
                             std::memory_order_relaxed);
        }
    });
    ElfUnloadQuiescence::UnlinkImage(metadata);
    stop.store(true, std::memory_order_relaxed);
    reader.join();
    GC_EXPECT_FALSE(ElfUnloadQuiescence::IsManagedAddress(reinterpret_cast<Uptr>(&ManagedEntry)));
    (void)sawManaged;
}
