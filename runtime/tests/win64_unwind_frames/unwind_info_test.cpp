// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

// Decodes hand-built UNWIND_INFO records with the runtime's own decoder.
#include "Win64UnwindInfo.h"

#include <cstdio>
#include <cstring>
#include <initializer_list>

using namespace MapleRuntime;

namespace {
int failures = 0;
alignas(4) uint8_t image[4096];

uint16_t Op(unsigned op, unsigned info) { return static_cast<uint16_t>((op | (info << 4)) << 8); }

// Writes one record at rva; a nonzero parent appends the chained RUNTIME_FUNCTION.
void Put(uint32_t rva, std::initializer_list<uint16_t> codes, uint32_t parent = 0, uint8_t version = 1)
{
    image[rva] = static_cast<uint8_t>(version | (parent != 0 ? 4 << 3 : 0));
    image[rva + 1] = 0;
    image[rva + 2] = static_cast<uint8_t>(codes.size());
    image[rva + 3] = 0;
    uint32_t at = rva + 4;
    for (uint16_t code : codes) {
        std::memcpy(image + at, &code, sizeof(code));
        at += sizeof(code);
    }
    if (parent != 0) {
        at = (at + 3) & ~3u;
        const RuntimeFunction chained{0x100, 0x200, parent};
        std::memcpy(image + at, &chained, sizeof(chained));
    }
}

void Expect(const char* name, uint32_t rva, bool valid, uint32_t expected)
{
    uint32_t actual = 0;
    const bool ok = DecodeStackOffset(*reinterpret_cast<const UnwindInfo*>(image + rva),
                                      reinterpret_cast<uintptr_t>(image), actual);
    const bool pass = ok == valid && (!valid || actual == expected);
    std::printf("%s %s: valid=%d offset=%u, expected valid=%d offset=%u\n", pass ? "PASS" : "FAIL", name, ok,
                actual, valid, expected);
    failures += !pass;
}

void ExpectAddress(const char* name, uintptr_t actual, uintptr_t expected)
{
    std::printf("%s %s: 0x%llx, expected 0x%llx\n", actual == expected ? "PASS" : "FAIL", name,
                static_cast<unsigned long long>(actual), static_cast<unsigned long long>(expected));
    failures += actual != expected;
}

// push rbp; push rbx; sub rsp, 0x1000; lea rbp, [rsp + 0x80]
void CheckManagedFrame()
{
    constexpr uintptr_t entrySP = 0x700000;
    constexpr uintptr_t savedRbpSlot = entrySP - 8;
    constexpr uintptr_t savesSP = savedRbpSlot - 8;
    constexpr uintptr_t lowSP = savesSP - 0x1000;
    constexpr uintptr_t rbp = lowSP + 0x80;
    constexpr uint32_t stackMapOffset = savedRbpSlot - rbp;
    ExpectAddress("frame address from established rbp", Win64ManagedFrameAddress(rbp, stackMapOffset), savedRbpSlot);

    // The probed prologue calls the stub before allocating: the stub's frame is
    // the return address and RBP pushed below savesSP.
    constexpr uintptr_t stubFrame = savesSP - 16;
    constexpr uint32_t allocated = entrySP + 8 - savesSP;
    const uintptr_t callerFA = Win64StackGrowCallerFrameAddress(stubFrame, allocated);
    ExpectAddress("frame address from stack growth", callerFA, savedRbpSlot);
    Put(0x400, {Op(ALLOC_LARGE, 0), 0x200, Op(PUSH_NON_VOL, 3), Op(PUSH_NON_VOL, 5)});
    uint32_t stackOffset = 0;
    failures += !DecodeStackOffset(*reinterpret_cast<const UnwindInfo*>(image + 0x400),
                                   reinterpret_cast<uintptr_t>(image), stackOffset);
    ExpectAddress("lowest sp the growing frame needs", Win64FrameLowSP(callerFA, stackOffset), lowSP);
}
} // namespace

int main()
{
    Put(0x100, {Op(ALLOC_SMALL, 3), Op(PUSH_NON_VOL, 5)});
    Expect("single alloc", 0x100, true, 32 + 8);
    Put(0x140, {Op(ALLOC_SMALL, 3), Op(ALLOC_LARGE, 0), 0x200, Op(PUSH_NON_VOL, 3), Op(PUSH_NON_VOL, 5)});
    Expect("small + large16", 0x140, true, 32 + 0x200 * 8 + 16);
    Put(0x180, {Op(ALLOC_LARGE, 1), 0x0010, 0x0002, Op(ALLOC_LARGE, 0), 0x20, Op(ALLOC_SMALL, 0),
                Op(PUSH_NON_VOL, 5)});
    Expect("large32 + large16 + small", 0x180, true, 0x20010 + 0x20 * 8 + 8 + 8);
    Put(0x1c0, {Op(SAVE_NON_VOL, 3), 4, Op(SET_FP_REG, 0), Op(ALLOC_SMALL, 3), Op(PUSH_NON_VOL, 5)});
    Expect("saves and frame register do not move rsp", 0x1c0, true, 32 + 8);
    Put(0x200, {Op(ALLOC_SMALL, 1)}, 0x140);
    Expect("chained, odd code count", 0x200, true, 16 + 32 + 0x200 * 8 + 16);
    Put(0x240, {Op(SAVE_NON_VOL, 3), 4}, 0x200);
    Expect("chained twice, even code count", 0x240, true, 16 + 32 + 0x200 * 8 + 16);
    Put(0x280, {Op(ALLOC_SMALL, 0)}, 0x280);
    Expect("chain cycle is rejected", 0x280, false, 0);
    Put(0x2c0, {Op(ALLOC_SMALL, 3), Op(PUSH_MACH_FRAME, 1)});
    Expect("machine frame error code", 0x2c0, true, 32 + 8);
    Put(0x300, {Op(EPILOG, 1), Op(EPILOG, 0), Op(ALLOC_SMALL, 3), Op(PUSH_NON_VOL, 5)}, 0, 2);
    Expect("version 2 epilog codes", 0x300, true, 32 + 8);
    CheckManagedFrame();
    return failures == 0 ? 0 : 1;
}
