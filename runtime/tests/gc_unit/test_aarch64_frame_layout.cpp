// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

// Darwin and ELF AArch64 save-slot arithmetic used by RestoreToCallerContext,
// RecordCalleeSaved and FrameInfo::CallerSP. Runs on every host.
#include "StackMap/AArch64FrameLayout.h"
#include "gc_unittest.hpp"

using namespace MapleRuntime;

namespace {
constexpr int64_t DARWIN_SLOT = -8;
constexpr int64_t ELF_SLOT = 8;
constexpr uint32_t X19 = 0;
constexpr uint32_t D8 = 12;

struct Frame {
    // [1]: first register below the record, [2]: x29, [3]: x30, [4]: first register above it.
    uint64_t words[6] {0xb2, 0xb1, 0xf9, 0xf0, 0xa1, 0xa2};
    uint64_t Load(uint32_t regIdx, uint32_t offset, int64_t slot) const
    {
        const auto fp = reinterpret_cast<uintptr_t>(&words[2]);
        return *reinterpret_cast<const uint64_t*>(fp + AArch64CalleeSavedByteOffset(regIdx, offset, slot));
    }
};
}

GC_TEST(AArch64FrameLayout, DarwinSlotBelowRecordSharesOffsetWithLR)
{
    const Frame frame;
    GC_EXPECT_EQ(frame.Load(X19, 1, DARWIN_SLOT), uint64_t(0xb1));
    GC_EXPECT_EQ(frame.Load(D8, 1, DARWIN_SLOT), uint64_t(0xb1));
    GC_EXPECT_EQ(frame.Load(X19, 2, DARWIN_SLOT), uint64_t(0xb2));
    GC_EXPECT_EQ(frame.Load(AARCH64_CALLEE_SAVED_FP, 0, DARWIN_SLOT), uint64_t(0xf9));
    GC_EXPECT_EQ(frame.Load(AARCH64_CALLEE_SAVED_LR, 1, DARWIN_SLOT), uint64_t(0xf0));
}

GC_TEST(AArch64FrameLayout, ElfSlotsAreAboveRecord)
{
    const Frame frame;
    GC_EXPECT_EQ(frame.Load(AARCH64_CALLEE_SAVED_FP, 0, ELF_SLOT), uint64_t(0xf9));
    GC_EXPECT_EQ(frame.Load(AARCH64_CALLEE_SAVED_LR, 1, ELF_SLOT), uint64_t(0xf0));
    GC_EXPECT_EQ(frame.Load(X19, 2, ELF_SLOT), uint64_t(0xa1));
    GC_EXPECT_EQ(frame.Load(D8, 3, ELF_SLOT), uint64_t(0xa2));
}

GC_TEST(AArch64FrameLayout, CallerSPIgnoresRegistersBelowRecord)
{
    constexpr uintptr_t fp = 0x10000;
    for (size_t saved = 0; saved < 19; ++saved) {
        GC_EXPECT_EQ(AArch64ManagedCallerSP(fp, saved, true), fp + 16);
    }
    GC_EXPECT_EQ(AArch64ManagedCallerSP(fp, 0, false), fp + 16);
    GC_EXPECT_EQ(AArch64ManagedCallerSP(fp, 1, false), fp + 32);
    GC_EXPECT_EQ(AArch64ManagedCallerSP(fp, 2, false), fp + 32);
    GC_EXPECT_EQ(AArch64ManagedCallerSP(fp, 3, false), fp + 48);
}
