// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#include <type_traits>
#include "Heap/z/zMarkStack.hpp"
#include "gc_unittest.hpp"

namespace MapleRuntime {
class BaseObject;
}
using namespace MapleRuntime;

static_assert(sizeof(MarkStackEntry) == sizeof(uint64_t), "entry cost must stay one word");
static_assert(!std::is_convertible<MarkStackEntry, BaseObject*>::value,
              "a typed continuation must not silently become an object pointer");
static_assert(!std::is_convertible<BaseObject*, MarkStackEntry>::value,
              "zMarkStackEntry.hpp:95-107: an entry is built from a heap offset and explicit flags");

// zMarkStackEntry.hpp:95-140: the two constructors and the eight decoders.
GC_TEST(MarkStackEntry, ObjectPoliciesAreIndependent)
{
    const uintptr_t objectAddress = 0x12345678u;

    const MarkStackEntry both(objectAddress, true, true, true, false);
    GC_EXPECT_EQ(both.object_address(), objectAddress);
    GC_EXPECT_FALSE(both.partial_array());
    GC_EXPECT_TRUE(both.mark());
    GC_EXPECT_TRUE(both.inc_live());
    GC_EXPECT_TRUE(both.follow());
    GC_EXPECT_FALSE(both.finalizable());

    const MarkStackEntry markOnly(objectAddress, true, true, false, true);
    GC_EXPECT_TRUE(markOnly.mark());
    GC_EXPECT_TRUE(markOnly.inc_live());
    GC_EXPECT_FALSE(markOnly.follow());
    GC_EXPECT_TRUE(markOnly.finalizable());

    const MarkStackEntry followOnly(objectAddress, false, false, true, false);
    GC_EXPECT_FALSE(followOnly.mark());
    GC_EXPECT_FALSE(followOnly.inc_live());
    GC_EXPECT_TRUE(followOnly.follow());
    GC_EXPECT_FALSE(followOnly.finalizable());
    GC_EXPECT_EQ(followOnly.object_address(), objectAddress);

    // 59-bit address field round trip (zMarkStackEntry.hpp:81).
    const uintptr_t wide = (uintptr_t(1) << 59) - 8;
    const MarkStackEntry wideEntry(wide, true, false, true, false);
    GC_EXPECT_EQ(wideEntry.object_address(), wide);
    GC_EXPECT_TRUE(wideEntry.mark());
    GC_EXPECT_FALSE(wideEntry.inc_live());
}

GC_TEST(MarkStackEntry, PartialArrayIsASeparateKind)
{
    constexpr size_t offset = 0x12345;
    constexpr size_t length = 0x23456;
    const MarkStackEntry entry(offset, length, true);

    GC_EXPECT_TRUE(entry.partial_array());
    GC_EXPECT_TRUE(entry.finalizable());
    GC_EXPECT_EQ(entry.partial_array_offset(), offset);
    GC_EXPECT_EQ(entry.partial_array_length(), length);
}

GC_TEST(MarkStackEntry, TransferredStackPreservesPolicy)
{
    MarkStripeSet stripes(1);
    MarkThreadLocalStacks producer(1);
    producer.Push(stripes, stripes.At(0), MarkStackEntry(0x2000, false, false, true, false), false);
    auto* stack = producer.StealLocal(stripes, stripes.At(0));
    GC_EXPECT_TRUE(producer.IsEmpty());
    GC_EXPECT_TRUE(stack != nullptr);
    const MarkStackEntry transferred = stack->Pop();
    GC_EXPECT_TRUE(transferred.follow());
    GC_EXPECT_FALSE(transferred.mark());
    GC_EXPECT_EQ(transferred.object_address(), uintptr_t(0x2000));
    MarkStripeStack::Destroy(stack);
}
