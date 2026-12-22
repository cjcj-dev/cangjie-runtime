// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

#ifndef GC_UNIT_MANAGED_CODE_FIXTURE_HPP
#define GC_UNIT_MANAGED_CODE_FIXTURE_HPP

// Synthetic managed code for stack-walk fixtures.
//
// The runtime only treats a PC as managed when a linked image advertises it in
// its managed code map (CJ_HEADER_FLAG_MANAGED_CODE_MAP): each {startPC,
// descriptor} record must name a PC inside an executable segment of that image
// and a descriptor whose codeSize bounds the function. Fixtures therefore take
// their start PCs from a reserved, never-executed block in .text and register
// them in one process-wide map, exactly like an LLVM-produced image would.

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>

#include "Loader/BinaryFile/CjFile/CjFileMeta.h"
#include "Loader/ElfUnloadQuiescence.h"

#if !defined(__linux__)
#error "gc_unit synthetic managed code is only provided for Linux ELF targets"
#endif

namespace GcUnitManagedCode {
constexpr std::size_t SYNTHETIC_MANAGED_CODE_SLOTS = 256;
constexpr std::size_t SYNTHETIC_MANAGED_CODE_SLOT_SIZE = 256;
} // namespace GcUnitManagedCode

// One COMDAT copy per link: every including TU emits the same weak block.
asm(".pushsection .text.gc_unit_synthetic_managed_code,\"axG\",%progbits,gc_unit_synthetic_managed_code,comdat\n"
    ".balign 4096\n"
    ".weak gc_unit_synthetic_managed_code\n"
    ".type gc_unit_synthetic_managed_code, %function\n"
    "gc_unit_synthetic_managed_code:\n"
    ".fill 65536, 1, 0\n"
    ".size gc_unit_synthetic_managed_code, 65536\n"
    ".popsection\n");
extern "C" const unsigned char gc_unit_synthetic_managed_code[];

namespace GcUnitManagedCode {
static_assert(SYNTHETIC_MANAGED_CODE_SLOTS * SYNTHETIC_MANAGED_CODE_SLOT_SIZE == 65536,
              "synthetic managed code block size");

struct SyntheticManagedImage {
    using Function = MapleRuntime::ElfUnloadQuiescence::ImageAddressMap::Function;
    // LinkImage reads the TableRangeV2 immediately after the V2 header.
    MapleRuntime::CJFileHeaderV2 header {};
    MapleRuntime::TableRangeV2 managedCodeMap {};
    Function functions[SYNTHETIC_MANAGED_CODE_SLOTS] {};
    std::size_t count { 0 };
    bool linked { false };
    std::mutex mutex;
};

inline SyntheticManagedImage& SyntheticManagedCodeImage()
{
    static SyntheticManagedImage image;
    return image;
}

// Publishes {startPC, descriptor} in the process-wide synthetic managed code
// map. startPC must be executable code of the test binary and descriptor an
// MFuncDesc in its static storage whose codeSize (at +4) is already set.
inline void LinkManagedFunctionLocked(SyntheticManagedImage& image, MapleRuntime::Uptr startPC,
                                      MapleRuntime::Uptr descriptor)
{
    using MapleRuntime::ElfUnloadQuiescence;
    using MapleRuntime::Uptr;
    static_assert(offsetof(SyntheticManagedImage, managedCodeMap) ==
                      offsetof(SyntheticManagedImage, header) + sizeof(MapleRuntime::CJFileHeaderV2),
                  "managed code map must follow the V2 header");
    if (image.count == SYNTHETIC_MANAGED_CODE_SLOTS) { __builtin_trap(); }
    const Uptr metadata = reinterpret_cast<Uptr>(&image.header);
    if (image.linked) {
        ElfUnloadQuiescence::UnlinkImage(metadata);
        image.linked = false;
    }
    image.functions[image.count++] = { startPC, descriptor };
    image.header.magic = MapleRuntime::CJ_METADATA_MAGIC;
    image.header.version = MapleRuntime::CJ_METADATA_VERSION_V2;
    image.header.flags = MapleRuntime::CJ_HEADER_FLAG_MANAGED_CODE_MAP;
    image.managedCodeMap = { reinterpret_cast<Uptr>(&image.functions[0]),
                             reinterpret_cast<Uptr>(&image.functions[image.count]) };
    ElfUnloadQuiescence::LinkImage(metadata);
    image.linked = true;
    ElfUnloadQuiescence::ReadScope reader;
    const auto function = ElfUnloadQuiescence::FindFunctionByPC(startPC, false);
    if (function.startPC != startPC || function.descriptor != descriptor) { __builtin_trap(); }
}

// Registers a real (hand-written) managed function whose descriptor already
// carries its exact codeSize. Idempotent.
inline void LinkManagedFunction(const void* startPC, const void* descriptor)
{
    using MapleRuntime::Uptr;
    auto& image = SyntheticManagedCodeImage();
    std::lock_guard<std::mutex> lock(image.mutex);
    const Uptr pc = reinterpret_cast<Uptr>(startPC);
    const Uptr desc = reinterpret_cast<Uptr>(descriptor);
    for (std::size_t i = 0; i < image.count; ++i) {
        if (image.functions[i].startPC == pc && image.functions[i].descriptor == desc) { return; }
    }
    LinkManagedFunctionLocked(image, pc, desc);
}

// Registers |descriptor| (an MFuncDesc: stackMap at +0, codeSize at +4) as the
// descriptor of a synthetic managed function and returns its start PC, a
// dedicated slot of the never-executed .text block. The descriptor must have
// static storage in the test binary. Registering the same descriptor again
// returns the same PC and refreshes codeSize, so fixtures may rebuild their
// descriptor before every test.
template<typename T = std::uint32_t>
T* LinkSyntheticManagedCode(void* descriptor,
                            std::uint32_t codeSize = static_cast<std::uint32_t>(SYNTHETIC_MANAGED_CODE_SLOT_SIZE))
{
    using MapleRuntime::Uptr;
    if (codeSize == 0 || codeSize > SYNTHETIC_MANAGED_CODE_SLOT_SIZE) { __builtin_trap(); }
    const Uptr desc = reinterpret_cast<Uptr>(descriptor);
    std::memcpy(reinterpret_cast<void*>(desc + sizeof(std::uint32_t)), &codeSize, sizeof(codeSize));
    auto& image = SyntheticManagedCodeImage();
    std::lock_guard<std::mutex> lock(image.mutex);
    const Uptr base = reinterpret_cast<Uptr>(gc_unit_synthetic_managed_code);
    std::size_t synthetic = 0;
    for (std::size_t i = 0; i < image.count; ++i) {
        const Uptr pc = image.functions[i].startPC;
        const bool inBlock = pc >= base && pc - base < SYNTHETIC_MANAGED_CODE_SLOTS * SYNTHETIC_MANAGED_CODE_SLOT_SIZE;
        if (inBlock && image.functions[i].descriptor == desc) { return reinterpret_cast<T*>(pc); }
        synthetic += inBlock ? 1 : 0;
    }
    const Uptr startPC = base + synthetic * SYNTHETIC_MANAGED_CODE_SLOT_SIZE;
    LinkManagedFunctionLocked(image, startPC, desc);
    return reinterpret_cast<T*>(startPC);
}
} // namespace GcUnitManagedCode

#endif // GC_UNIT_MANAGED_CODE_FIXTURE_HPP
