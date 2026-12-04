// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

// Regression tests for Mutator::VisitHeapRootSlots / IsHeaderedStackObject:
// headerless stack ABI records (e.g., String { .rodata_ptr, start, len }) must
// never be classified as headered objects when their first word points into
// unregistered non-heap memory, even if bytes at +8/+9/+16 resemble a TypeInfo.
// Genuine registered static TypeInfos (imageList) and dynamic arena TypeInfos
// (mmapList) must continue to expand their reference fields accurately.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include "Cangjie.h"
#include "Common/BaseObject.h"
#include "Interpreter/RuntimeTypes.h"
#include "Mutator/Mutator.h"
#include "ObjectModel/Flags.h"
#include "ObjectModel/MClass.h"
#include "ObjectModel/MClass.inline.h"
#include "ObjectModel/RefField.inline.h"
#include "TypeInfoManager.h"
#include "gc_unittest.hpp"

using namespace MapleRuntime;
using namespace MapleRuntime::GcUnit;

namespace {
void SetRootWord(RootSlot& slot, uintptr_t word)
{
    std::memcpy(&slot, &word, sizeof(word));
}

void InitMinimalRuntime()
{
    RuntimeParam param {};
    param.coParam.processorNum = 1;
    param.heapParam.heapSize = 32 * 1024;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
}

struct TestTypeTemplateLayout {
    const char* name;
    I8 type;
    I8 flag;
    U16 fieldNum;
    U16 typeArgsNum;
    std::atomic<U16> uuid;
    const GenericFunc* fieldFns;
    GenericFunc superFn;
    FuncRef finalizerMethod;
    ReflectInfo* reflectInfo;
    ExtensionData** vExtensionDataStart;
    U16 validInheritNum;
};

static_assert(sizeof(TestTypeTemplateLayout) == sizeof(TypeTemplate));

void* ReturnClassArgTypeInfo(U32, TypeInfo* args[])
{
    return args[0];
}

TypeTemplate* MakeStructTemplate(std::byte (&storage)[sizeof(TypeTemplate)], const char* name, U16 uuid,
                                 const GenericFunc* fieldFns)
{
    std::memset(storage, 0, sizeof(TestTypeTemplateLayout));
    auto* layout = reinterpret_cast<TestTypeTemplateLayout*>(storage);
    layout->name = name;
    layout->type = TypeKind::TYPE_KIND_STRUCT;
    layout->flag = FLAG_HAS_REF_FIELD;
    layout->fieldNum = 1;
    layout->typeArgsNum = 1;
    layout->uuid.store(uuid, std::memory_order_relaxed);
    layout->fieldFns = fieldFns;
    return reinterpret_cast<TypeTemplate*>(storage);
}
} // namespace

// Variant 1: unregistered non-heap target with type=0xe8 (-24), flag=0x01
// (FLAG_HAS_REF_FIELD), and gctib=0. Before the fix, IsHeaderedStackObject
// accepted -24 < 24 and dereferenced null StdGCTib* in ForEachBitmapWord.
GC_RUNTIME_OTHER_VM_TEST(StackObjectTypeInfoMembership, HeaderlessRecordFakeTypeInfoNullGctib)
{
    InitMinimalRuntime();

    alignas(16) uint8_t fakeTypeInfo[sizeof(TypeInfo)] {};
    fakeTypeInfo[8] = 0xe8; // signed I8 = -24 (invalid TypeKind, < TYPE_KIND_MAX)
    fakeTypeInfo[9] = FLAG_HAS_REF_FIELD;
    // offset 0x10 (gctib) stays 0.

    alignas(16) uintptr_t fakeStack[16] {};
    // Headerless record at fakeStack[2..4]: word 0 points to fakeTypeInfo.
    fakeStack[2] = reinterpret_cast<uintptr_t>(fakeTypeInfo);
    fakeStack[3] = 0x112233445566ULL;
    fakeStack[4] = 12;

    Mutator mutator;
    mutator.SetStackTopAddr(reinterpret_cast<uintptr_t>(fakeStack));
    mutator.SetStackSize(sizeof(fakeStack));

    RootSlot root;
    SetRootWord(root, reinterpret_cast<uintptr_t>(&fakeStack[2]));

    std::vector<void*> visited;
    mutator.VisitHeapRootSlots(root, [&](ObjectRef& slot) {
        visited.push_back(static_cast<void*>(&slot));
    });

    GC_EXPECT_EQ(visited.size(), static_cast<size_t>(1));
    GC_EXPECT_TRUE(visited[0] == static_cast<void*>(&fakeStack[2]));
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

// Variant 2: unregistered non-heap target with type=0xe8 (-24), flag=0x01,
// and non-zero inline ShortGCTib bitmap (SIGN_BIT | 1). A null-gctib guard
// alone would still misclassify this record and report fakeStack[3] as a root.
GC_RUNTIME_OTHER_VM_TEST(StackObjectTypeInfoMembership, HeaderlessRecordFakeTypeInfoInlineBitmap)
{
    InitMinimalRuntime();

    alignas(16) uint8_t fakeTypeInfo[sizeof(TypeInfo)] {};
    fakeTypeInfo[8] = 0xe8; // signed I8 = -24
    fakeTypeInfo[9] = FLAG_HAS_REF_FIELD;
    const uint64_t fakeInlineGctib = SIGN_BIT | 1ULL;
    std::memcpy(fakeTypeInfo + 16, &fakeInlineGctib, sizeof(fakeInlineGctib));

    alignas(16) uintptr_t fakeStack[16] {};
    fakeStack[2] = reinterpret_cast<uintptr_t>(fakeTypeInfo);
    fakeStack[3] = 0xdeadbeef0000ULL;

    Mutator mutator;
    mutator.SetStackTopAddr(reinterpret_cast<uintptr_t>(fakeStack));
    mutator.SetStackSize(sizeof(fakeStack));

    RootSlot root;
    SetRootWord(root, reinterpret_cast<uintptr_t>(&fakeStack[2]));

    std::vector<void*> visited;
    mutator.VisitHeapRootSlots(root, [&](ObjectRef& slot) {
        visited.push_back(static_cast<void*>(&slot));
    });

    GC_EXPECT_EQ(visited.size(), static_cast<size_t>(1));
    GC_EXPECT_TRUE(visited[0] == static_cast<void*>(&fakeStack[2]));
    GC_EXPECT_TRUE(std::find(visited.begin(), visited.end(), static_cast<void*>(&fakeStack[3])) == visited.end());
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

// Variant 2b: unregistered non-heap target with a genuinely valid TypeKind
// (TYPE_KIND_CLASS = -128) and inline ShortGCTib bitmap. Tightening
// IsVaildType() alone would still misclassify this; exact residency rejects it.
GC_RUNTIME_OTHER_VM_TEST(StackObjectTypeInfoMembership, HeaderlessRecordValidTypeKindOutsideRegistry)
{
    InitMinimalRuntime();

    alignas(16) uint8_t fakeTypeInfo[sizeof(TypeInfo)] {};
    auto* fakeTi = reinterpret_cast<TypeInfo*>(fakeTypeInfo);
    fakeTi->SetType(TypeKind::TYPE_KIND_CLASS);
    fakeTi->SetFlagHasRefField();
    GCTib inlineTib {};
    inlineTib.tag = SIGN_BIT | 1ULL;
    fakeTi->SetGCTib(inlineTib);

    alignas(16) uintptr_t fakeStack[16] {};
    fakeStack[2] = reinterpret_cast<uintptr_t>(fakeTypeInfo);
    fakeStack[3] = 0xcafebabe0000ULL;

    Mutator mutator;
    mutator.SetStackTopAddr(reinterpret_cast<uintptr_t>(fakeStack));
    mutator.SetStackSize(sizeof(fakeStack));

    RootSlot root;
    SetRootWord(root, reinterpret_cast<uintptr_t>(&fakeStack[2]));

    std::vector<void*> visited;
    mutator.VisitHeapRootSlots(root, [&](ObjectRef& slot) {
        visited.push_back(static_cast<void*>(&slot));
    });

    GC_EXPECT_EQ(visited.size(), static_cast<size_t>(1));
    GC_EXPECT_TRUE(visited[0] == static_cast<void*>(&fakeStack[2]));
    GC_EXPECT_TRUE(std::find(visited.begin(), visited.end(), static_cast<void*>(&fakeStack[3])) == visited.end());
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

// Variant 3 (positive control): genuine headered stack objects backed by either
// a registered static TypeInfo image (imageList) or a dynamic generic TypeInfo
// in the TypeInfoManager arena (mmapList) must expand their exact ref fields.
GC_RUNTIME_OTHER_VM_TEST(StackObjectTypeInfoMembership, PositiveControlRegisteredStaticAndArenaTypeInfo)
{
    InitMinimalRuntime();
    auto& manager = TypeInfoManager::GetTypeInfoManager();

    // 3a. Registered static TypeInfo image with ref fields at payload offsets +0 and +16.
    alignas(16) uint8_t staticTiStorage[sizeof(TypeInfo)] {};
    auto* staticTi = reinterpret_cast<TypeInfo*>(staticTiStorage);
    staticTi->SetName("test.StaticStackObj");
    staticTi->SetType(TypeKind::TYPE_KIND_CLASS);
    staticTi->SetInstanceSize(3 * sizeof(void*));
    staticTi->SetAlign(sizeof(void*));
    staticTi->SetFlagHasRefField();
    GCTib staticTib {};
    staticTib.tag = SIGN_BIT | 0x5ULL; // payload slots 0 (+8) and 2 (+24)
    staticTi->SetGCTib(staticTib);
    manager.NoteTypeInfoImage(reinterpret_cast<uintptr_t>(staticTiStorage), sizeof(staticTiStorage));
    GC_EXPECT_TRUE(manager.IsResidentTypeInfoAddress(reinterpret_cast<uintptr_t>(staticTi)));

    alignas(16) uintptr_t fakeStack[16] {};
    auto* staticStackObj = reinterpret_cast<BaseObject*>(&fakeStack[2]);
    staticStackObj->SetClassInfo(staticTi);
    fakeStack[3] = 0x100000001000ULL; // ref field 0
    fakeStack[4] = 0x200000002000ULL; // non-ref scalar
    fakeStack[5] = 0x300000003000ULL; // ref field 2

    Mutator mutator;
    mutator.SetStackTopAddr(reinterpret_cast<uintptr_t>(fakeStack));
    mutator.SetStackSize(sizeof(fakeStack));

    RootSlot root;
    SetRootWord(root, reinterpret_cast<uintptr_t>(staticStackObj));
    std::vector<void*> visited;
    mutator.VisitHeapRootSlots(root, [&](ObjectRef& slot) {
        visited.push_back(static_cast<void*>(&slot));
    });
    GC_EXPECT_EQ(visited.size(), static_cast<size_t>(2));
    GC_EXPECT_TRUE(std::find(visited.begin(), visited.end(), static_cast<void*>(&fakeStack[3])) != visited.end());
    GC_EXPECT_TRUE(std::find(visited.begin(), visited.end(), static_cast<void*>(&fakeStack[5])) != visited.end());
    GC_EXPECT_TRUE(std::find(visited.begin(), visited.end(), static_cast<void*>(&fakeStack[2])) == visited.end());
    GC_EXPECT_TRUE(std::find(visited.begin(), visited.end(), static_cast<void*>(&fakeStack[4])) == visited.end());

    // 3b. Dynamic generic TypeInfo instantiated in TypeInfoManager's mmap arena.
    DYN_TypeInfo refArg {};
    refArg.typeInfoName = "test.RefArg";
    refArg.type = TypeKind::TYPE_KIND_CLASS;
    refArg.instanceSize = sizeof(void*);
    refArg.align = sizeof(void*);
    refArg.uuid = 1;
    TypeInfo* args[] = { reinterpret_cast<TypeInfo*>(&refArg) };

    alignas(TypeTemplate) std::byte ttStorage[sizeof(TypeTemplate)];
    const GenericFunc fieldFns[] = { reinterpret_cast<GenericFunc>(ReturnClassArgTypeInfo) };
    TypeTemplate* tt = MakeStructTemplate(ttStorage, "test.GenericStackStruct", 201, fieldFns);
    TypeInfo* arenaTi = manager.GetOrCreateTypeInfo(tt, 1, args);
    GC_EXPECT_TRUE(arenaTi != nullptr);
    GC_EXPECT_TRUE(manager.ContainsAddress(reinterpret_cast<uintptr_t>(arenaTi)));
    GC_EXPECT_TRUE(manager.IsResidentTypeInfoAddress(reinterpret_cast<uintptr_t>(arenaTi)));

    alignas(16) uintptr_t arenaStack[16] {};
    auto* arenaStackObj = reinterpret_cast<BaseObject*>(&arenaStack[2]);
    arenaStackObj->SetClassInfo(arenaTi);
    arenaStack[3] = 0x400000004000ULL;

    mutator.SetStackTopAddr(reinterpret_cast<uintptr_t>(arenaStack));
    mutator.SetStackSize(sizeof(arenaStack));
    SetRootWord(root, reinterpret_cast<uintptr_t>(arenaStackObj));
    visited.clear();
    mutator.VisitHeapRootSlots(root, [&](ObjectRef& slot) {
        visited.push_back(static_cast<void*>(&slot));
    });
    GC_EXPECT_EQ(visited.size(), static_cast<size_t>(1));
    GC_EXPECT_TRUE(visited[0] == static_cast<void*>(&arenaStack[3]));

    manager.ForgetTypeInfoImage(reinterpret_cast<uintptr_t>(staticTiStorage), sizeof(staticTiStorage));
    GC_EXPECT_FALSE(manager.IsResidentTypeInfoAddress(reinterpret_cast<uintptr_t>(staticTi)));
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

// Verify exact TypeKind enum coverage in TypeInfo::IsVaildType and boundary
// semantics of lock-free IsResidentTypeInfoAddress.
GC_RUNTIME_OTHER_VM_TEST(StackObjectTypeInfoMembership, TypeKindValidationAndResidencyBoundaries)
{
    InitMinimalRuntime();
    auto& manager = TypeInfoManager::GetTypeInfoManager();

    alignas(16) uint8_t probeStorage[sizeof(TypeInfo)] {};
    auto* probe = reinterpret_cast<TypeInfo*>(probeStorage);
    for (int v = -128; v <= 127; ++v) {
        probe->SetType(static_cast<I8>(v));
        const bool expected =
            (v >= TypeKind::TYPE_KIND_CLASS && v <= TypeKind::TYPE_KIND_FINALREF_CLASS) ||
            v == TypeKind::TYPE_KIND_GENERIC_CUSTOM ||
            v == TypeKind::TYPE_KIND_GENERIC_TI ||
            (v >= TypeKind::TYPE_KIND_NOTHING && v < TypeKind::TYPE_KIND_MAX);
        GC_EXPECT_EQ(probe->IsVaildType(), expected);
    }

    // Residency boundary: an address in the gap between two disjoint images or
    // whose [addr, addr + sizeof(TypeInfo)) straddles an image end must be rejected.
    alignas(16) uint8_t imgBuf[sizeof(TypeInfo) * 6] {};
    const uintptr_t baseA = reinterpret_cast<uintptr_t>(imgBuf);
    const uintptr_t baseB = baseA + sizeof(TypeInfo) * 4;
    manager.NoteTypeInfoImage(baseA, sizeof(TypeInfo) * 2);
    manager.NoteTypeInfoImage(baseB, sizeof(TypeInfo) * 2);
    GC_EXPECT_FALSE(manager.IsResidentTypeInfoAddress(baseA - 8));
    GC_EXPECT_TRUE(manager.IsResidentTypeInfoAddress(baseA));
    GC_EXPECT_TRUE(manager.IsResidentTypeInfoAddress(baseA + sizeof(TypeInfo)));
    GC_EXPECT_FALSE(manager.IsResidentTypeInfoAddress(baseA + sizeof(TypeInfo) + 8));
    GC_EXPECT_FALSE(manager.IsResidentTypeInfoAddress(baseA + sizeof(TypeInfo) * 2));
    GC_EXPECT_FALSE(manager.IsResidentTypeInfoAddress(baseA + sizeof(TypeInfo) * 3));
    GC_EXPECT_FALSE(manager.IsResidentTypeInfoAddress(baseB - 8));
    GC_EXPECT_TRUE(manager.IsResidentTypeInfoAddress(baseB));
    GC_EXPECT_TRUE(manager.IsResidentTypeInfoAddress(baseB + sizeof(TypeInfo)));
    GC_EXPECT_FALSE(manager.IsResidentTypeInfoAddress(baseB + sizeof(TypeInfo) + 8));
    GC_EXPECT_FALSE(manager.IsResidentTypeInfoAddress(baseB + sizeof(TypeInfo) * 2));

    // Adjacent registrations [baseA, baseA + 2*sizeof(TypeInfo)) and
    // [baseA + 2*sizeof(TypeInfo), baseA + 4*sizeof(TypeInfo)) are kept separate
    // so an address straddling the boundary is rejected while the exact start
    // of the second range is accepted.
    const uintptr_t baseAdj = baseA + sizeof(TypeInfo) * 2;
    manager.NoteTypeInfoImage(baseAdj, sizeof(TypeInfo) * 2);
    GC_EXPECT_FALSE(manager.IsResidentTypeInfoAddress(baseAdj - 8));
    GC_EXPECT_TRUE(manager.IsResidentTypeInfoAddress(baseAdj));
    GC_EXPECT_TRUE(manager.IsResidentTypeInfoAddress(baseAdj + sizeof(TypeInfo)));
    GC_EXPECT_FALSE(manager.IsResidentTypeInfoAddress(baseAdj + sizeof(TypeInfo) + 8));
    manager.ForgetTypeInfoImage(baseAdj, sizeof(TypeInfo) * 2);
    GC_EXPECT_FALSE(manager.IsResidentTypeInfoAddress(baseAdj));

    // Overlapping registration stays sound across binary search and removal.
    manager.NoteTypeInfoImage(baseA + 16, sizeof(TypeInfo));
    GC_EXPECT_TRUE(manager.IsResidentTypeInfoAddress(baseA));
    GC_EXPECT_TRUE(manager.IsResidentTypeInfoAddress(baseA + sizeof(TypeInfo)));
    manager.ForgetTypeInfoImage(baseA + 16, sizeof(TypeInfo));
    GC_EXPECT_TRUE(manager.IsResidentTypeInfoAddress(baseA));
    manager.ForgetTypeInfoImage(baseA, sizeof(TypeInfo) * 2);
    manager.ForgetTypeInfoImage(baseB, sizeof(TypeInfo) * 2);
    GC_EXPECT_FALSE(manager.IsResidentTypeInfoAddress(baseA));
    GC_EXPECT_FALSE(manager.IsResidentTypeInfoAddress(baseB));

    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}
