// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#ifndef MRT_WIN64_UNWIND_INFO_H
#define MRT_WIN64_UNWIND_INFO_H

// Win64 frame arithmetic over .pdata/.xdata records. Keep this header free of
// <windows.h> and runtime headers: runtime/tests/win64_unwind_frames runs it on
// any host.
#include <cstdint>

namespace MapleRuntime {
struct RuntimeFunction {
    uint32_t startAddress;
    uint32_t endAddress;
    uint32_t unwindInfoOffset;
};

enum UnwindOpCodes : uint32_t {
    PUSH_NON_VOL = 0,
    ALLOC_LARGE,
    ALLOC_SMALL,
    SET_FP_REG,
    SAVE_NON_VOL,
    SAVE_NON_VOL_FAR,
    EPILOG,
    SPARE_CODE,
    SAVE_XMM128,
    SAVE_XMM128_FAR,
    PUSH_MACH_FRAME
};

union UnwindCode {
    struct {
        uint8_t codeOffset;
        uint8_t unwindOpAndOpInfo;
    } u;
    uint16_t frameOffset;

    uint8_t GetUnwindOp() const
    {
        return u.unwindOpAndOpInfo & 0x0f; // 0f: 4bits for unwindOp
    }
    uint8_t GetOpInfo() const
    {
        return (u.unwindOpAndOpInfo >> 4) & 0x0f; // 4: 4bits for opInfo
    }
};

struct UnwindInfo {
    uint8_t versionAndFlags;
    uint8_t prologSize;
    uint8_t codesCount;
    uint8_t frameRegisterAndOffset;
    UnwindCode unwindCodes[1];

    uint8_t GetVersion() const
    {
        return versionAndFlags & 0x07; // 07: 5bits for flags
    }
    uint8_t GetFlags() const
    {
        return (versionAndFlags >> 3) & 0x1f; // 3: 3bits for version, 1f: 5bits for flags
    }
    uint8_t GetFrameRegister() const
    {
        return frameRegisterAndOffset & 0x0f; // 0f: 4bits for frameRegister
    }
    uint8_t GetFrameOffset() const
    {
        return (frameRegisterAndOffset >> 4) & 0x0f; // 4: 4bits for frameOffset
    }
};

inline uint32_t GetUnwindCodeSlots(const UnwindCode& unwindCode)
{
    switch (unwindCode.GetUnwindOp()) {
        case PUSH_NON_VOL:
        case ALLOC_SMALL:
        case SET_FP_REG:
        case PUSH_MACH_FRAME:
        case EPILOG: // version 2 records only
            return 1;
        case SAVE_NON_VOL:
        case SAVE_XMM128:
            return 2; // 2: unwindCode sizes
        case SAVE_NON_VOL_FAR:
        case SAVE_XMM128_FAR:
            return 3; // 3: unwindCode sizes
        case ALLOC_LARGE:
            return (unwindCode.GetOpInfo() == 0) ? 2 : 3; // 2: 3: unwindCode sizes
        default:
            return 0;
    }
}

// Bytes between the SP a finished prologue leaves and the return address slot.
// A prologue may allocate more than once, and a chained record describes only
// its own part of the frame; its parent's RVA is relative to imageBase. Returns
// false for a record this decoder does not understand.
inline bool DecodeStackOffset(const UnwindInfo& unwindInfo, uintptr_t imageBase, uint32_t& stackOffset)
{
    constexpr uint32_t slotSize = 8;
    constexpr uint8_t chainInfoFlag = 0x4;
    constexpr uint32_t maxChainDepth = 32;
    const UnwindInfo* info = &unwindInfo;
    stackOffset = 0;
    for (uint32_t depth = 0; depth < maxChainDepth; ++depth) {
        const UnwindCode* codes = info->unwindCodes;
        uint32_t slots = 0;
        for (uint32_t i = 0; i < info->codesCount; i += slots) {
            slots = GetUnwindCodeSlots(codes[i]);
            if (slots == 0 || i + slots > info->codesCount) {
                return false;
            }
            switch (codes[i].GetUnwindOp()) {
                case PUSH_NON_VOL:
                    stackOffset += slotSize;
                    break;
                case ALLOC_SMALL:
                    stackOffset += (codes[i].GetOpInfo() + 1) * slotSize;
                    break;
                case ALLOC_LARGE:
                    if (codes[i].GetOpInfo() == 0) {
                        stackOffset += codes[i + 1].frameOffset * slotSize;
                    } else {
                        stackOffset += codes[i + 1].frameOffset +
                            (static_cast<uint32_t>(codes[i + 2].frameOffset) << 16); // 2: idx, 16: high 16
                    }
                    break;
                case PUSH_MACH_FRAME:
                    // The interrupted RIP is the return address; only an error code lies below it.
                    stackOffset += codes[i].GetOpInfo() * slotSize;
                    break;
                default: // Register saves and SET_FP_REG leave SP alone.
                    break;
            }
        }
        if ((info->GetFlags() & chainInfoFlag) == 0) {
            return true;
        }
        // The parent entry follows the codes, padded to an even count.
        const uint32_t parentIndex = (info->codesCount + 1u) & ~1u;
        const RuntimeFunction* parent = reinterpret_cast<const RuntimeFunction*>(codes + parentIndex);
        info = reinterpret_cast<const UnwindInfo*>(imageBase + parent->unwindInfoOffset);
    }
    return false;
}

// A Win64 managed frame establishes RBP near its low end, so RBP is not the
// frame address. The stack map records the distance up to the saved RBP slot.
inline uintptr_t Win64ManagedFrameAddress(uintptr_t establishedRbp, uint32_t framePointerOffset)
{
    return establishedRbp + framePointerOffset;
}

// The stack check runs before the prologue establishes RBP, so the RBP that
// StackGrowStub saved belongs to an outer frame. The caller instead passes the
// bytes from its frame top, return address included, to its SP at the call.
inline uintptr_t Win64StackGrowCallerFrameAddress(uintptr_t stubFrameAddress, uint32_t allocatedSize)
{
    return stubFrameAddress + allocatedSize;
}

// The return address lies one slot above the saved RBP.
inline uintptr_t Win64FrameLowSP(uintptr_t frameAddress, uint32_t stackOffset)
{
    return frameAddress + 8 - stackOffset; // 8: saved RBP slot
}
} // namespace MapleRuntime
#endif // MRT_WIN64_UNWIND_INFO_H
