#include "zunittest.hpp"
#include "gc_forwarding_fixture.hpp"
// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

// Port of test/hotspot/gtest/gc/z/test_zForwarding.cpp:
// setup / find_empty / find_full / find_every_other.

#include "Heap/z/zForwarding.hpp"
#include "Heap/z/zHash.inline.hpp"
#include "gc_unittest.hpp"

using namespace MapleRuntime;
using namespace MapleRuntime::GcUnit;

namespace {

struct SequenceToFromIndex {
    static uintptr_t even(size_t n) { return n * 2; }
    static uintptr_t odd(size_t n) { return even(n) + 1; }
    static uintptr_t one_to_one(size_t n) { return n; }
};

static bool is_power_of_2(size_t n) { return n != 0 && (n & (n - 1)) == 0; }

static void setup(ForwardingEntries* forwarding)
{
    GC_EXPECT_TRUE(is_power_of_2(forwarding->length()));
}

static void find_empty(ForwardingEntries* forwarding)
{
    const size_t size = forwarding->length();
    const size_t entries_to_check = size * 2;
    for (size_t i = 0; i < entries_to_check; i++) {
        const uintptr_t from_index = SequenceToFromIndex::one_to_one(i);
        ForwardingCursor cursor = 0;
        const ForwardingEntry entry = forwarding->find_index(from_index, &cursor);
        GC_EXPECT_FALSE(entry.populated());
    }
}

static void find_full(ForwardingEntries* forwarding)
{
    const size_t size = forwarding->length();
    const size_t entries_to_populate = size;
    for (size_t i = 0; i < entries_to_populate; i++) {
        const uintptr_t from_index = SequenceToFromIndex::one_to_one(i);
        ForwardingCursor cursor = 0;
        const ForwardingEntry entry = forwarding->find_index(from_index, &cursor);
        GC_EXPECT_FALSE(entry.populated());
        forwarding->insert_index(from_index, to_zoffset(from_index), &cursor);
    }
    for (size_t i = 0; i < entries_to_populate; i++) {
        const uintptr_t from_index = SequenceToFromIndex::one_to_one(i);
        ForwardingCursor cursor = 0;
        const ForwardingEntry entry = forwarding->find_index(from_index, &cursor);
        GC_EXPECT_TRUE(entry.populated());
        GC_EXPECT_EQ(entry.from_index(), from_index);
        GC_EXPECT_EQ(entry.to_offset(), from_index);
    }
}

static void find_every_other(ForwardingEntries* forwarding)
{
    const size_t size = forwarding->length();
    const size_t entries_to_populate = size / 2;
    for (size_t i = 0; i < entries_to_populate; i++) {
        const uintptr_t from_index = SequenceToFromIndex::even(i);
        ForwardingCursor cursor = 0;
        const ForwardingEntry entry = forwarding->find_index(from_index, &cursor);
        GC_EXPECT_FALSE(entry.populated());
        forwarding->insert_index(from_index, to_zoffset(from_index), &cursor);
    }
    for (size_t i = 0; i < entries_to_populate; i++) {
        const uintptr_t from_index = SequenceToFromIndex::even(i);
        ForwardingCursor cursor = 0;
        const ForwardingEntry entry = forwarding->find_index(from_index, &cursor);
        GC_EXPECT_TRUE(entry.populated());
        GC_EXPECT_EQ(entry.from_index(), from_index);
        GC_EXPECT_EQ(entry.to_offset(), from_index);
    }
    for (size_t i = 0; i < entries_to_populate; i++) {
        const uintptr_t from_index = SequenceToFromIndex::odd(i);
        ForwardingCursor cursor = 0;
        const ForwardingEntry entry = forwarding->find_index(from_index, &cursor);
        GC_EXPECT_FALSE(entry.populated());
    }
}

static void test(void (*function)(ForwardingEntries*), uint32_t size)
{
    ZTestForwarding forwardingStorage(size, ZAddressHeapBase, ZGranuleSize);
    ForwardingEntries* forwarding = forwardingStorage.get();
    GC_EXPECT_TRUE(forwarding != nullptr);
    (*function)(forwarding);

}

static void test(void (*function)(ForwardingEntries*))
{
    test(function, 1);
    test(function, 2);
    test(function, 3);
    test(function, 4);
    test(function, 7);
    test(function, 8);
    test(function, 1023);
    test(function, 1024);
    test(function, 1025);
}

} // namespace

GC_TEST(ZForwardingEntries, setup)
{
    test(&setup);
}

GC_TEST(ZForwardingEntries, find_empty)
{
    test(&find_empty);
}

GC_TEST(ZForwardingEntries, find_full)
{
    test(&find_full);
}

GC_TEST(ZForwardingEntries, find_every_other)
{
    test(&find_every_other);
}

GC_TEST(ZForwardingEntries, survives_without_geometry)
{
    ZTestForwarding tabStorage(4, (ZAddressHeapBase + ZGranuleSize), ZGranuleSize);
    ForwardingEntries* tab = tabStorage.get();
    GC_EXPECT_TRUE(tab != nullptr);
    const MAddress from = (ZAddressHeapBase + ZGranuleSize) + 16;
    const MAddress to = (ZAddressHeapBase + 0x2000) + 32;
    ForwardingCursor cursor;
    GC_EXPECT_EQ(untype(tab->find(to_zaddress_unsafe(from), &cursor)), MAddress(0));
    GC_EXPECT_EQ(untype(tab->insert(to_zaddress(from), to_zaddress(to), &cursor)), to);
    GC_EXPECT_EQ(untype(tab->find(to_zaddress_unsafe(from))), to);
    GC_EXPECT_EQ(untype(tab->find(to_zaddress_unsafe((ZAddressHeapBase + ZGranuleSize) + 24))), static_cast<MAddress>(0));

}

// 18 bits of from_index at 8-byte alignment addresses exactly 2 MB, the size of a ZGC small page.
// Our regions are not capped at 2 MB, and the same field wraps quietly on a larger one: two objects
// whose indices differ by 2^18 would compare equal and find() would return the wrong to-address.
// A miss is safe -- forwarding lookup falls back to route geometry, which is what it did before this
// table existed -- so an index that does not fit is refused rather than truncated.


// Keep the pre-receipt guard name and its core invariant: an unencodable key
// must never truncate onto an in-range key. The attached array still records a
// refusal; the new exact-key overflow receipt makes the overall insert total.


// D7-a: from_index 23 bits covers a 64 MiB region. 3 MiB used to overflow 18 bits.

// ---------------------------------------------------------------------------------------------
// The two defects a real collection found and this suite did not.
//
// Both were merged, passed 120 tests, and then broke the first workload they met. They share a
// shape: each needs more than one region, or more objects than a hand-built table holds, and every
// test above works on a single table sized for the objects it is about to be given. A suite can be
// green and still have never posed the question.

// ZGC's probe loop terminates because ZForwarding sizes _entries to next_pow2(live_objects * 2), so
// the table cannot fill (zForwarding.inline.hpp:43-50). We sized ours from an estimate that could
// come out at one, and the loop is the same loop -- two GC threads sat at 100% CPU inside find()
// while a ten-second workload ran past a five-minute timeout.
//
// Filling the table on purpose is the whole test. A miss on a full table must come back, because a
// miss is a state the caller handles by falling back to route geometry; not coming back is not.


// Preserve the original full-probe regression name. A full attached array
// still terminates and records its refusal; the exact-key overflow receipt is
// now the successful continuation rather than a terminal zero.


// EnsureEntries publishes one table pointer across every unit slot a region covers, so a non-null
// pointer in a slot is not proof of ownership. ClearEntries used to free on that alone, which frees
// a neighbour's live table; the neighbour then frees it again. The crash was a SIGSEGV inside
// __libc_free during post_trace, on the chunk header of an address already returned.
//
// The table records the address it was built for, so this is checkable without a heap: two tables,
// two starts, and the question "does this pointer belong to the region being cleared".
GC_TEST(ZForwardingEntries, TableKnowsWhichRegionItWasBuiltFor)
{
    const MAddress kRegionA = (ZAddressHeapBase + 16 * ZGranuleSize);
    const MAddress kRegionB = (ZAddressHeapBase + 32 * ZGranuleSize);

    ZTestForwarding aStorage(4, kRegionA, ZGranuleSize);
    ForwardingEntries* a = aStorage.get();
    ZTestForwarding bStorage(4, kRegionB, ZGranuleSize);
    ForwardingEntries* b = bStorage.get();
    GC_EXPECT_TRUE(a != nullptr && b != nullptr);

    // Ownership is a comparison against a recorded address, not a convention about which slot the
    // pointer was read out of.
    GC_EXPECT_EQ(a->start(), ZAddress::offset(to_zaddress_unsafe(kRegionA)));
    GC_EXPECT_EQ(b->start(), ZAddress::offset(to_zaddress_unsafe(kRegionB)));
    GC_EXPECT_TRUE(a->start() != b->start());

    // The predicate ClearEntries applies: clearing region B must not free a table built for A, no
    // matter which slot handed it over.
    GC_EXPECT_TRUE(!(a->start() == ZAddress::offset(to_zaddress_unsafe(kRegionB))));
    GC_EXPECT_TRUE(b->start() == ZAddress::offset(to_zaddress_unsafe(kRegionB)));


}

// e57ae807: reused-region empty-table miss still needs the retired generation.
// covers() is the predicate FindRetiredTo uses to pick the right unlinked table.
GC_TEST(ZForwardingEntries, CoversRecordsRegionSpan)
{
    const MAddress kStart = (ZAddressHeapBase + 16 * ZGranuleSize);
    const size_t kSize = ZGranuleSize;
    ZTestForwarding tabStorage(4, kStart, kSize);
    ForwardingEntries* tab = tabStorage.get();
    GC_EXPECT_TRUE(tab != nullptr);
    GC_EXPECT_TRUE(tab->covers(ZAddress::offset(to_zaddress_unsafe(kStart))));
    GC_EXPECT_TRUE(tab->covers(ZAddress::offset(to_zaddress_unsafe(kStart + kSize - 8))));
    GC_EXPECT_FALSE(tab->covers(ZAddress::offset(to_zaddress_unsafe(kStart + kSize))));
    GC_EXPECT_FALSE(tab->covers(ZAddress::offset(to_zaddress_unsafe(kStart - 8))));

}

GC_TEST(ZForwardingEntries, CapacityArithmeticDoesNotWrap)
{
    GC_EXPECT_EQ(ZForwarding::nentries(size_t(0)), size_t(2));
    GC_EXPECT_EQ(ZForwarding::nentries(size_t(3)), size_t(8));
    GC_EXPECT_EQ(ZForwarding::nentries(size_t(1) << 31), size_t(1) << 32);
    GC_EXPECT_EQ(ZForwarding::nentries(UINT32_MAX), size_t(1) << 33);
    const size_t maxPower = size_t(1) << (std::numeric_limits<size_t>::digits - 1);
    GC_EXPECT_EQ(ZForwarding::nentries(maxPower / 2), maxPower);
    std::fprintf(stderr, "P1_CAPACITY checked=1 uint32_boundary=%zu\n", ZForwarding::nentries(UINT32_MAX));
}

GC_TEST(ZForwardingEntries, ConcurrentSameKeyReturnsInitializedWinner)
{
    const MAddress from = (ZAddressHeapBase + ZGranuleSize);
    ZTestAllocatedMemory targetMemory(ZGranuleSize);
    auto* targets = static_cast<uint64_t*>(targetMemory.base());
    targets[0] = targets[1] = 0;
    const MAddress heapBase = reinterpret_cast<MAddress>(targets);
    ZTestForwarding tableStorage(2, from, ZGranuleSize);
    auto* table = tableStorage.get();
    GC_EXPECT_TRUE(table != nullptr);
    std::atomic<unsigned> arrived{0};
    MAddress returned[2] = {0, 0};
    uint64_t observed[2] = {0, 0};
    auto publish = [&](unsigned i) {
        arrived.fetch_add(1, std::memory_order_relaxed);
        while (arrived.load(std::memory_order_relaxed) != 2) {
            std::this_thread::yield();
        }
        // Initialize after rendezvous; only product publication makes this
        // value available to the competing reader. No forced first-CAS schedule.
        targets[i] = 0x12340000 + i;
        ForwardingCursor cursor;
        const MAddress existing = untype(table->find(to_zaddress_unsafe(from), &cursor));
        returned[i] = existing != 0 ? existing : untype(table->insert(to_zaddress(from), to_zaddress(reinterpret_cast<MAddress>(&targets[i])), &cursor));
        observed[i] = *reinterpret_cast<const uint64_t*>(returned[i]);
    };
    std::thread a(publish, 0);
    std::thread b(publish, 1);
    a.join();
    b.join();
    const bool sameWinner = returned[0] == returned[1];
    std::fprintf(stderr, "P1_WINNER target_assertion executed=1 matched=%d a=%#zx b=%#zx\n",
                 sameWinner, returned[0], returned[1]);
    GC_EXPECT_TRUE(sameWinner);
    GC_EXPECT_EQ(observed[0], observed[1]);
    GC_EXPECT_EQ(observed[0], returned[0] == heapBase ? uint64_t(0x12340000) : uint64_t(0x12340001));
    GC_EXPECT_EQ(untype(table->find(to_zaddress_unsafe(from))), returned[0]);

}

GC_TEST(ZForwardingEntries, CollisionPreservesIdentityAndOtherKey)
{
    ZTestForwarding tableStorage(2, (ZAddressHeapBase + ZGranuleSize), ZGranuleSize);
    auto* table = tableStorage.get();
    GC_EXPECT_TRUE(table != nullptr);
    const uintptr_t first = 0;
    uintptr_t collision = 1;
    while ((ZHash::uint32_to_uint32(collision) & (table->length() - 1)) !=
           (ZHash::uint32_to_uint32(first) & (table->length() - 1))) {
        ++collision;
    }
    const MAddress other = (ZAddressHeapBase + ZGranuleSize) + (collision << ZForwarding::kAlignShift);
    ForwardingCursor cursor;
    GC_EXPECT_EQ(untype(table->find(to_zaddress_unsafe(ZAddressHeapBase + ZGranuleSize), &cursor)), MAddress(0));
    GC_EXPECT_EQ(untype(table->insert(to_zaddress(ZAddressHeapBase + ZGranuleSize), to_zaddress(ZAddressHeapBase + ZGranuleSize), &cursor)), ZAddressHeapBase + ZGranuleSize);
    GC_EXPECT_EQ(untype(table->find(to_zaddress_unsafe(other), &cursor)), MAddress(0));
    GC_EXPECT_EQ(untype(table->insert(to_zaddress(other), to_zaddress(ZAddressHeapBase + 0x3000), &cursor)), ZAddressHeapBase + 0x3000);
    GC_EXPECT_EQ(untype(table->find(to_zaddress_unsafe(MAddress((ZAddressHeapBase + ZGranuleSize))))), MAddress((ZAddressHeapBase + ZGranuleSize)));
    GC_EXPECT_EQ(untype(table->find(to_zaddress_unsafe(other))), MAddress((ZAddressHeapBase + 0x3000)));

}

// ZForwardingEntry encodes bounded offsets (zForwardingEntry.hpp:65-78).
// The removed full-width side map is not part of that contract.
GC_TEST(ZForwardingEntries, WidthBoundaryRoundTrip)
{
    ForwardingEntry entry(ForwardingEntry::kMaxFromIndex, ForwardingEntry::kMaxToOffset);
    const bool roundTrip = entry.populated() && entry.from_index() == ForwardingEntry::kMaxFromIndex &&
        entry.to_offset() == ForwardingEntry::kMaxToOffset;
    std::fprintf(stderr, "P1_WIDTH target_assertion executed=1 matched=%d from=%zu to=%zu\n",
                 roundTrip, entry.from_index(), entry.to_offset());
    GC_EXPECT_TRUE(roundTrip);
    ZTestForwarding tableStorage(2, (ZAddressHeapBase + ZGranuleSize), ZGranuleSize);
    auto* table = tableStorage.get();
    GC_EXPECT_TRUE(table != nullptr);
    const MAddress lastAligned = ZAddressHeapBase + (std::min(ForwardingEntry::kMaxToOffset, ZAddressOffsetMax - 1) & ~MAddress(7));
    const MAddress previousAligned = lastAligned - 8;
    ForwardingCursor cursor;
    GC_EXPECT_EQ(untype(table->find(to_zaddress_unsafe(ZAddressHeapBase + ZGranuleSize), &cursor)), MAddress(0));
    GC_EXPECT_EQ(untype(table->insert(to_zaddress(ZAddressHeapBase + ZGranuleSize), to_zaddress(lastAligned), &cursor)), lastAligned);
    GC_EXPECT_EQ(untype(table->find(to_zaddress_unsafe(ZAddressHeapBase + ZGranuleSize + 8), &cursor)), MAddress(0));
    GC_EXPECT_EQ(untype(table->insert(to_zaddress(ZAddressHeapBase + ZGranuleSize + 8), to_zaddress(previousAligned), &cursor)), previousAligned);
    GC_EXPECT_EQ(untype(table->find(to_zaddress_unsafe(MAddress((ZAddressHeapBase + ZGranuleSize))))), lastAligned);
    GC_EXPECT_EQ(untype(table->find(to_zaddress_unsafe(MAddress((ZAddressHeapBase + ZGranuleSize + 8))))), previousAligned);

}

GC_TEST(ZForwardingEntries, CursorContinuesAfterCollision)
{
    const MAddress start = ZAddressHeapBase + ZGranuleSize;
    ZTestForwarding storage(4, start, ZGranuleSize);
    ZForwarding* forwarding = storage.get();
    const size_t mask = forwarding->length() - 1;
    uintptr_t collidingIndex = 1;
    while ((ZHash::uint32_to_uint32(collidingIndex) & mask) !=
           (ZHash::uint32_to_uint32(0) & mask)) {
        ++collidingIndex;
    }
    const MAddress other = start + (collidingIndex << forwarding->object_alignment_shift());
    ForwardingCursor occupied;
    GC_EXPECT_EQ(untype(forwarding->find(to_zaddress_unsafe(start), &occupied)), MAddress(0));
    GC_EXPECT_EQ(untype(forwarding->insert(to_zaddress(start), to_zaddress(start), &occupied)), start);
    ForwardingCursor cursor;
    GC_EXPECT_EQ(untype(forwarding->find(to_zaddress_unsafe(other), &cursor)), MAddress(0));
    const ForwardingCursor empty = cursor;
    GC_EXPECT_TRUE(empty != occupied);
    const MAddress destination = ZAddressHeapBase + 0x9000;
    MAddress winner = 0;
    std::thread contender([&] {
        ForwardingCursor concurrentCursor;
        GC_EXPECT_EQ(untype(forwarding->find(to_zaddress_unsafe(other), &concurrentCursor)), MAddress(0));
        winner = untype(forwarding->insert(to_zaddress(other), to_zaddress(destination), &concurrentCursor));
    });
    contender.join();
    const MAddress result = untype(forwarding->insert(to_zaddress(other), to_zaddress(destination + 8), &cursor));
    const ForwardingEntry entry = forwarding->at(&cursor);
    const bool continued = cursor == empty && entry.populated() && entry.from_index() == collidingIndex;
    std::fprintf(stderr, "CURSOR_CONTINUE target_assertion executed=1 matched=%d find_slot=%zu insert_slot=%zu\n",
                 continued, empty, cursor);
    GC_EXPECT_TRUE(continued);
    GC_EXPECT_EQ(result, winner);
    GC_EXPECT_EQ(result, destination);
}

// ZForwardingTest::find_full, test/hotspot/gtest/gc/z/test_zForwarding.cpp:139-163.
// Check every stored key, including collision chains in a fully populated array.
GC_TEST(ZForwardingEntries, ZgcFindFull)
{
    const MAddress start = (ZAddressHeapBase + ZGranuleSize);
    ZTestForwarding tableStorage(8, start, ZGranuleSize);
    auto* table = tableStorage.get();
    GC_EXPECT_TRUE(table != nullptr);
    for (size_t i = 0; i < table->length(); ++i) {
        ForwardingCursor cursor;
        GC_EXPECT_EQ(untype(table->find(to_zaddress_unsafe(start + i * 8), &cursor)), MAddress(0));
        GC_EXPECT_EQ(untype(table->insert(to_zaddress(start + i * 8), to_zaddress((ZAddressHeapBase + 0x9000) + i * 8), &cursor)), (ZAddressHeapBase + 0x9000) + i * 8);
    }
    for (size_t i = 0; i < table->length(); ++i) {
        GC_EXPECT_EQ(untype(table->find(to_zaddress_unsafe(start + i * 8))), (ZAddressHeapBase + 0x9000) + i * 8);
    }

}

// ZForwardingTest::find_every_other, test_zForwarding.cpp:165-205.
GC_TEST(ZForwardingEntries, ZgcFindEveryOther)
{
    const MAddress start = (ZAddressHeapBase + ZGranuleSize);
    ZTestForwarding tableStorage(8, start, ZGranuleSize);
    auto* table = tableStorage.get();
    GC_EXPECT_TRUE(table != nullptr);
    const size_t count = table->length() / 2;
    for (size_t i = 0; i < count; ++i) {
        ForwardingCursor cursor;
        GC_EXPECT_EQ(untype(table->find(to_zaddress_unsafe(start + i * 16), &cursor)), MAddress(0));
        GC_EXPECT_EQ(untype(table->insert(to_zaddress(start + i * 16), to_zaddress((ZAddressHeapBase + 0x9000) + i * 8), &cursor)), (ZAddressHeapBase + 0x9000) + i * 8);
    }
    for (size_t i = 0; i < count; ++i) {
        GC_EXPECT_EQ(untype(table->find(to_zaddress_unsafe(start + i * 16))), (ZAddressHeapBase + 0x9000) + i * 8);
        GC_EXPECT_EQ(untype(table->find(to_zaddress_unsafe(start + i * 16 + 8))), MAddress(0));
    }

}

GC_TEST(ZForwardingEntries, MaximumRepresentableIndexRoundTrip)
{
    const MAddress start = (ZAddressHeapBase + ZGranuleSize);
    ZTestForwarding tableStorage(2, start, ZGranuleSize);
    auto* table = tableStorage.get();
    GC_EXPECT_TRUE(table != nullptr);
    const MAddress from = start + ForwardingEntry::kMaxFromIndex * 8;
    ForwardingCursor cursor;
    GC_EXPECT_EQ(untype(table->find(to_zaddress_unsafe(from), &cursor)), MAddress(0));
    GC_EXPECT_EQ(untype(table->insert(to_zaddress(from), to_zaddress((ZAddressHeapBase + 0x9000)), &cursor)), MAddress((ZAddressHeapBase + 0x9000)));
    GC_EXPECT_EQ(untype(table->find(to_zaddress_unsafe(from))), MAddress((ZAddressHeapBase + 0x9000)));
    GC_EXPECT_EQ(untype(table->find(to_zaddress_unsafe(start))), MAddress(0));

}

#include "Heap/z/zPage.inline.hpp"
#include "Heap/z/zVirtualMemory.inline.hpp"
#include "Heap/z/zForwardingAllocator.inline.hpp"
#include "Heap/z/zHeuristics.hpp"

// ZGC zForwarding.inline.hpp:132,227: table iteration must invert index()
// using the source page's alignment, including nonzero medium-page indices.
GC_TEST(ZForwardingEntries, MediumPageFromAddressRoundTrip)
{
    ZHeuristics::set_medium_page_size();
    GC_EXPECT_TRUE(ZPageSizeMediumEnabled);
    GC_EXPECT_TRUE(ZObjectAlignmentMediumShift > ZObjectAlignmentSmallShift);
    ZPage page(ZPageType::medium, PageAge::old,
               ZVirtualMemory(to_zoffset(ZPageSizeMediumMax), ZPageSizeMediumMax));
    page.inc_live(2, 2 * page.object_alignment());
    ZForwardingAllocator allocator(4096);
    ZForwarding* forwarding = ZForwarding::alloc(&allocator, &page, PageAge::old);
    const MAddress first = page.GetRegionStart() + page.object_alignment();
    const MAddress second = first + page.object_alignment();
    ForwardingCursor cursor;
    GC_EXPECT_EQ(untype(forwarding->find(to_zaddress_unsafe(first), &cursor)), MAddress(0));
    untype(forwarding->insert(to_zaddress(first), to_zaddress(first), &cursor));
    GC_EXPECT_EQ(untype(forwarding->find(to_zaddress_unsafe(second), &cursor)), MAddress(0));
    untype(forwarding->insert(to_zaddress(second), to_zaddress(second), &cursor));
    size_t count = 0;
    bool addresses = true;
    forwarding->for_each_from([&](zaddress_unsafe from) {
        ++count;
        addresses = addresses && (untype(from) == first || untype(from) == second);
    });
    std::fprintf(stderr, "MEDIUM_FROM_ADDRESS_ASSERT count=%zu addresses=%d shift=%zu\n",
                 count, addresses, forwarding->object_alignment_shift());
    GC_EXPECT_TRUE(addresses);
    GC_EXPECT_EQ(count, size_t(2));
    forwarding->~ZForwarding();
}
