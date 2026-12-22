// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#ifndef MRT_AARCH64_FRAME_LAYOUT_H
#define MRT_AARCH64_FRAME_LAYOUT_H

#include <cstddef>
#include <cstdint>

namespace MapleRuntime {
// AArch64 managed frames keep the {x29, x30} record at [x29] and [x29 + 8].
//   ELF:    the other callee-saved registers are above the record.
//   Darwin: they are below it, and the caller SP is always x29 + 16.
// Stackmaps store the distance from x29 in slots without its sign, so x30 and the
// first register below the record both have offset 1. Only the register index
// (x19-x28 = 0-9, x29 = 10, x30 = 11, d8-d15 = 12-19) tells them apart.
// This header has no platform conditionals, so tests can run both layouts anywhere.
constexpr uint32_t AARCH64_CALLEE_SAVED_FP = 10;
constexpr uint32_t AARCH64_CALLEE_SAVED_LR = 11;

// Byte offset from x29. slotFactor is the signed slot size of the registers outside the record.
constexpr int64_t AArch64CalleeSavedByteOffset(uint32_t regIdx, uint32_t slotOffset, int64_t slotFactor)
{
    const bool inFrameRecord = regIdx == AARCH64_CALLEE_SAVED_FP || regIdx == AARCH64_CALLEE_SAVED_LR;
    return (inFrameRecord ? static_cast<int64_t>(sizeof(uint64_t)) : slotFactor) * static_cast<int64_t>(slotOffset);
}

// savedOutsideRecord counts the callee-saved registers other than x29 and x30.
constexpr uintptr_t AArch64ManagedCallerSP(uintptr_t fp, size_t savedOutsideRecord, bool savedBelowRecord)
{
    const size_t savedAbove = savedBelowRecord ? 0 : savedOutsideRecord;
    return fp + 2 * sizeof(uint64_t) + ((savedAbove + 1) & ~static_cast<size_t>(1)) * sizeof(uint64_t);
}
} // namespace MapleRuntime

#endif // MRT_AARCH64_FRAME_LAYOUT_H
