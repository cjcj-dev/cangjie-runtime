#include "Heap/z/zAddress.hpp"
#include <cstdio>
#include <cstdlib>
using namespace MapleRuntime;

// Storage definitions for standalone header-only harness (run_colour_predicates_unit.sh).
extern "C" {
uintptr_t g_cjLoadGoodMask = 0;
uintptr_t g_cjLoadBadMask = 0;
uintptr_t g_cjMarkGoodMask = 0;
uintptr_t g_cjMarkBadMask = 0;
uintptr_t g_cjStoreGoodMask = 0;
uintptr_t g_cjStoreBadMask = 0;
size_t g_cjLoadShift = ZPointerFixedAddressShift;
uint32_t g_cjFixedLoadShift16 = ZPointerFixedAddressShift;
uintptr_t g_cjHeapStart = 0;
uintptr_t g_cjHeapEnd = 0;
uintptr_t g_cjHeapRangeCount = 0;
uintptr_t g_cjHeapRangeStart[kCjHeapRangeCap] = {};
uintptr_t g_cjHeapRangeEnd[kCjHeapRangeCap] = {};
}
namespace MapleRuntime {
const bool ZVerifyOops = false;
uintptr_t ZAddressHeapBase = 0;
uintptr_t ZAddressHeapBaseShift = 0;
size_t ZAddressOffsetBits = 0;
uintptr_t ZAddressOffsetMask = 0;
size_t ZAddressOffsetMax = 0;
size_t ZBackingOffsetMax = 0;
uint32_t ZBackingIndexMax = 0;
uintptr_t ZPointerRemapped = 0;
uintptr_t ZPointerRemappedYoungMask = 0;
uintptr_t ZPointerRemappedOldMask = 0;
uintptr_t ZPointerMarkedYoung = 0;
uintptr_t ZPointerMarkedOld = 0;
uintptr_t ZPointerFinalizable = 0;
uintptr_t ZPointerRemembered = 0;
} // namespace MapleRuntime

static_assert(ZPointerReservedShift == 0, "reserved low");
static_assert(ZPointerRememberedShift == 4, "rr");
static_assert(ZPointerMarkedShift == 6, "FFmmMM");
static_assert(ZPointerRemappedShift == 12, "RRRR");
static_assert(ZPointerLoadMetadataMask == ZPointerRemappedMask, "load meta");
static_assert(ZPointerAllMetadataMask == ZPointerStoreMetadataMask, "all meta");
static_assert(ZPointerFixedAddressShift == 16, "fixed shift must be 16");
static_assert((ZPointerAllMetadataMask >> ZPointerFixedAddressShift) == 0, "metadata fits below shift=16");
static_assert(ZPointer::load_shift_lookup(0) == 16, "null shift");
static_assert(ZPointer::load_shift_lookup(ZPointerRemapped00) == 16, "remap00 shift");
static_assert(ZPointer::load_shift_lookup(ZPointerRemapped01) == 16, "remap01 shift");
static_assert(ZPointer::load_shift_lookup(ZPointerRemapped10) == 16, "remap10 shift");
static_assert(ZPointer::load_shift_lookup(ZPointerRemapped11) == 16, "remap11 shift");
static_assert(ZPointerLoadShiftTable[1] == 16, "remap00 table shift");
static_assert(ZPointerLoadShiftTable[2] == 16, "remap01 table shift");
static_assert(ZPointerLoadShiftTable[4] == 16, "remap10 table shift");
static_assert(ZPointerLoadShiftTable[8] == 16, "remap11 table shift");

static void Require(bool cond, const char* msg)
{
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        std::exit(1);
    }
}

int main()
{
    // Verify lossless color/uncolor/uncolor_unsafe/is_valid across all 4 Remapped phases
    // at the maximum 64-bit address domain (ZAddressOffsetBits = 44 -> top bit 60 < 64).
    ZAddressOffsetBits = 44;
    ZAddressOffsetMax = uintptr_t(1) << ZAddressOffsetBits;
    ZAddressOffsetMask = ZAddressOffsetMax - 1;
    ZAddressHeapBaseShift = ZAddressOffsetBits;
    ZAddressHeapBase = uintptr_t(1) << ZAddressHeapBaseShift;

    const uintptr_t remapPhases[4] = {
        ZPointerRemapped00,
        ZPointerRemapped01,
        ZPointerRemapped10,
        ZPointerRemapped11,
    };
    const uintptr_t testOffsets[4] = {
        0,
        8,
        0x1000,
        ZAddressOffsetMax - 8,
    };

    for (size_t p = 0; p < 4; ++p) {
        const uintptr_t remap = remapPhases[p];
        const uintptr_t loadGood = ZPointer::remap_bits(remap);
        const uintptr_t storeGood = loadGood | ZPointerMarkedYoung0 | ZPointerMarkedOld0 | ZPointerRemembered0;
        g_cjLoadGoodMask = loadGood;
        g_cjLoadBadMask = loadGood ^ ZPointerLoadMetadataMask;
        g_cjStoreGoodMask = storeGood;
        g_cjStoreBadMask = storeGood ^ ZPointerStoreMetadataMask;

        Require(ZPointer::load_shift_lookup(loadGood) == 16, "load_shift_lookup(loadGood) == 16");
        Require(ZPointer::load_shift_lookup(storeGood) == 16, "load_shift_lookup(storeGood) == 16");

        for (size_t i = 0; i < 4; ++i) {
            const zaddress addr = to_zaddress(ZAddressHeapBase | testOffsets[i]);
            Require(is_valid(addr), "zaddress must be valid");
            const zpointer colored = ZAddress::color(addr, storeGood);
            Require(is_valid(colored), "colored zpointer must be valid");
            Require(raw(colored) == ((raw(addr) << 16) | storeGood), "colored encoding must use fixed shift=16");
            Require(raw(ZPointer::uncolor(colored)) == raw(addr), "uncolor round-trip");

            // Flip phase so colored pointer is store-bad and verify uncolor_unsafe.
            const uintptr_t nextLoadGood = ZPointer::remap_bits(remapPhases[(p + 1) % 4]);
            const uintptr_t nextStoreGood = nextLoadGood | ZPointerMarkedYoung0 | ZPointerMarkedOld0 | ZPointerRemembered0;
            g_cjLoadGoodMask = nextLoadGood;
            g_cjLoadBadMask = nextLoadGood ^ ZPointerLoadMetadataMask;
            g_cjStoreGoodMask = nextStoreGood;
            g_cjStoreBadMask = nextStoreGood ^ ZPointerStoreMetadataMask;
            Require(ZPointer::is_store_bad(colored), "flipped pointer must be store-bad");
            Require(raw(ZPointer::uncolor_unsafe(colored)) == raw(addr), "uncolor_unsafe round-trip");
            g_cjLoadGoodMask = loadGood;
            g_cjLoadBadMask = loadGood ^ ZPointerLoadMetadataMask;
            g_cjStoreGoodMask = storeGood;
            g_cjStoreBadMask = storeGood ^ ZPointerStoreMetadataMask;
        }

        // Colored null must also round-trip cleanly to zaddress::null.
        const zpointer cnull = color_null();
        Require(is_valid(cnull), "color_null must be valid");
        Require(is_null_any(cnull), "color_null must be null_any");
        Require(raw(ZPointer::uncolor(cnull)) == 0, "color_null uncolor == 0");
    }

    std::puts("layout_ok");
    return 0;
}
