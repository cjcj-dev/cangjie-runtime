// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

#include "gc_unittest.hpp"
#include "Cangjie.h"
#include "Interpreter/RuntimeTypes.h"
#include "Loader/BinaryFile/CjFile/CjFile.h"
#include "Loader/CjFileLoader/CjFileLoader.h"
#include "LoaderManager.h"
#include "ObjectModel/ExtensionData.h"

namespace MapleRuntime {
extern "C" void CJ_MCC_UpdateVMT(TypeInfo* ti, TypeInfo* itf, ExtensionData* extensionData);
}

using namespace MapleRuntime;

namespace {
void OverrideMethod(void*) {}
void DefaultMethod(void*) {}
void AppendedMethod(void*) {}
void OverrideAppendedMethod(void*) {}

struct TestType {
    TestType(const char* name, TypeKind kind, U32 uuid, bool resolveOuter = false)
    {
        metadata.typeInfoName = name;
        Ti()->SetType(kind);
        Ti()->SetUUID(uuid);
        Ti()->SetMTableDesc(&desc);
        desc.MarkInnerResolved();
        if (!resolveOuter) {
            desc.MarkOuterResolved();
        }
    }

    TypeInfo* Ti() { return reinterpret_cast<TypeInfo*>(&metadata); }

    void Install(TestType& target, ExtensionData* ed)
    {
        std::lock_guard<std::recursive_mutex> lock(desc.mTableMutex);
        desc.InvalidateStableTable();
        desc.mTable.emplace(target.metadata.uuid, InheritFuncTable(ed, target.Ti(), ed->GetFuncTableSize()));
        desc.PublishStableTable();
    }

    InheritFuncTable& Entry(TestType& target) { return desc.mTable.at(target.metadata.uuid); }

    DYN_TypeInfo metadata{};
    MTableDesc desc{0};
};

struct TestExtension {
    TestExtension(TestType& target, TestType& itf, U8 flags, U16 size = 0, FuncPtr* table = nullptr)
    {
        metadata.ti = &target.metadata;
        metadata.isInterfaceTypeInfo = 1;
        metadata.interfaceTypeInfo = &itf.metadata;
        metadata.flag = flags;
        metadata.funcTableSize = size;
        metadata.funcTable = reinterpret_cast<DYN_FuncPtr*>(table);
    }

    ExtensionData* Ed() { return reinterpret_cast<ExtensionData*>(&metadata); }

    DYN_ExtensionData metadata{};
};

struct UpdateFixture {
    UpdateFixture(bool fastOuter, U16 oldSize = 1) : oldSize(oldSize)
    {
        RuntimeParam param{};
        param.coParam.processorNum = 1;
        param.heapParam.heapSize = 32 * 1024;
        GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);

        sub.Ti()->SetSuperTypeInfo(super.Ti());
        oldTable.outer.outerTypeInfo = super.Ti();
        definition.ti = &itf.metadata;
        definition.flag = 0x06;
        definition.funcTableSize = oldSize + 1;
        definition.funcTable = reinterpret_cast<DYN_FuncPtr*>(defaults);
        definitionPtr = reinterpret_cast<ExtensionData*>(&definition);
        itf.Ti()->SetvExtensionDataStart(&definitionPtr);

        inherited.ti = &super.metadata;
        inherited.flag = fastOuter ? 0x81 : 0x80;
        inherited.funcTableSize = oldSize;
        inherited.funcTable = reinterpret_cast<DYN_FuncPtr*>(&oldTable.method);
        superEntry.ti = &sub.metadata;
        superEntry.flag = 0x80;
        sub.Install(super, reinterpret_cast<ExtensionData*>(&superEntry));
    }

    void InstallSubclassEntry() { sub.Install(itf, Ed()); }
    void InstallSuperclassEntry() { super.Install(itf, Ed()); }
    void InstallInterfaceEntry() { itf.Install(itf, definitionPtr); }
    ExtensionData* Ed() { return reinterpret_cast<ExtensionData*>(&inherited); }

    void CheckTable(FuncPtr* table)
    {
        GC_EXPECT_TRUE(Ed()->IsFuncTableUpdated());
        GC_EXPECT_EQ(Ed()->GetFuncTableSize(), oldSize + 1);
        GC_EXPECT_TRUE(table == Ed()->GetFuncTable());
        if (oldSize > 0) {
            GC_EXPECT_TRUE(table[0] == OverrideMethod);
        }
        GC_EXPECT_TRUE(table[oldSize] == defaults[oldSize]);
    }

    TestType itf{"interfaces:Comparable", TypeKind::TYPE_KIND_INTERFACE, 0x1120};
    TestType super{"classes:ClassLikeDecl", TypeKind::TYPE_KIND_CLASS, 0x1121};
    TestType sub{"classes:InterfaceDecl", TypeKind::TYPE_KIND_CLASS, 0x1122};
    struct {
        FuncPtr method = OverrideMethod;
        OuterTiUnion outer{};
    } oldTable;
    FuncPtr defaults[2]{DefaultMethod, AppendedMethod};
    DYN_ExtensionData definition{};
    DYN_ExtensionData inherited{};
    DYN_ExtensionData superEntry{};
    ExtensionData* definitionPtr = nullptr;
    const U16 oldSize;
};

struct OverrideFixture : UpdateFixture {
    OverrideFixture() : UpdateFixture(false)
    {
        InstallInterfaceEntry();
        mid.Install(itf, midItf.Ed());
    }

    void CheckOverride(TestType& receiver, ExtensionData* ed)
    {
        auto* table = receiver.Ti()->GetMTable(itf.Ti());
        GC_EXPECT_TRUE(table == ed->GetFuncTable());
        GC_EXPECT_EQ(ed->GetFuncTableSize(), 2);
        GC_EXPECT_TRUE(table[0] == OverrideMethod);
        GC_EXPECT_TRUE(table[1] == OverrideAppendedMethod);
    }

    TestType mid{"interfaces:MidItf", TypeKind::TYPE_KIND_INTERFACE, 0x1123};
    FuncPtr midTable[2]{DefaultMethod, OverrideAppendedMethod};
    TestExtension midItf{mid, itf, 0x86, 2, midTable};
};

void* IsIntArgument(U32 count, TypeInfo** args)
{
    return reinterpret_cast<void*>(static_cast<Uptr>(count == 1 && args[0]->GetType() == TypeKind::TYPE_KIND_INT64));
}

void CheckInheritedUpdate(bool fastOuter, TypeTemplate* ownerTemplate = nullptr)
{
    UpdateFixture f(fastOuter);
    if (ownerTemplate != nullptr) {
        f.super.Ti()->SetTypeArgNum(1);
        f.super.Ti()->SetSourceGeneric(ownerTemplate);
        f.inherited.argNum = 1;
        f.inherited.tt = ownerTemplate;
    }
    f.InstallSuperclassEntry();
    f.InstallSubclassEntry();
    // The interface definition is available through vExtensionDataStart. Leaving its
    // descriptor empty forces lookup through the shared entry in either hash iteration order.
    GC_EXPECT_TRUE(f.sub.Entry(f.itf).GetExtensionData() == f.super.Entry(f.itf).GetExtensionData());
    auto* table = f.sub.Ti()->GetMTable(f.itf.Ti());
    f.CheckTable(table);

    // The update on behalf of the subclass grows both caches before an outer lookup.
    for (auto* receiver : {&f.super, &f.sub}) {
        auto& entry = receiver->Entry(f.itf);
        entry.SetCachedTypeInfo(f.oldSize, f.itf.Ti());
        GC_EXPECT_TRUE(entry.GetCachedTypeInfo(f.oldSize) == f.itf.Ti());
    }
    if (fastOuter) {
        GC_EXPECT_TRUE(f.Ed()->GetOuterTi(f.super.Ti(), 0) == f.super.Ti());
        GC_EXPECT_TRUE(f.Ed()->GetOuterTi(f.super.Ti(), f.oldSize) == nullptr);
    }
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}
} // namespace

GC_COMPONENT_OTHER_VM_TEST(ExtensionDataUpdate, InheritedTableWithOuterFastPath)
{
    CheckInheritedUpdate(true);
}

GC_COMPONENT_OTHER_VM_TEST(ExtensionDataUpdate, InheritedTableWithoutOuterFastPath)
{
    CheckInheritedUpdate(false);
}

GC_COMPONENT_OTHER_VM_TEST(ExtensionDataUpdate, InheritedGenericTable)
{
    alignas(TypeTemplate) unsigned char metadata[sizeof(TypeTemplate)]{};
    auto* ownerTemplate = reinterpret_cast<TypeTemplate*>(metadata);
    ownerTemplate->SetUUID(0x112a);
    CheckInheritedUpdate(false, ownerTemplate);
}

GC_COMPONENT_OTHER_VM_TEST(ExtensionDataUpdate, DirectTableWithoutOuterFastPath)
{
    UpdateFixture f(false);
    f.InstallInterfaceEntry();
    f.InstallSuperclassEntry();
    f.CheckTable(f.super.Ti()->GetMTable(f.itf.Ti()));
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_COMPONENT_OTHER_VM_TEST(ExtensionDataUpdate, SubclassCacheCreatedBeforeSuperclassUpdate)
{
    // A zero-sized old table makes the stale cache an empty allocation.
    UpdateFixture f(true, 0);
    f.InstallInterfaceEntry();
    f.InstallSuperclassEntry();
    f.InstallSubclassEntry();
    f.CheckTable(f.super.Ti()->GetMTable(f.itf.Ti()));

    auto* outer = f.sub.Ti()->GetMethodOuterTI(f.itf.Ti(), f.oldSize);
    GC_EXPECT_TRUE(outer == f.itf.Ti());
    GC_EXPECT_TRUE(f.sub.Entry(f.itf).GetCachedTypeInfo(f.oldSize) == outer);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_COMPONENT_OTHER_VM_TEST(ExtensionDataUpdate, SubclassCacheCreatedAfterSuperclassUpdate)
{
    UpdateFixture f(true);
    f.InstallInterfaceEntry();
    f.InstallSuperclassEntry();
    auto* table = f.super.Ti()->GetMTable(f.itf.Ti());
    f.CheckTable(table);
    f.InstallSubclassEntry();

    TypeInfo* outer = nullptr;
    GC_EXPECT_TRUE(f.sub.Ti()->GetMTableAndOuterTI(f.itf.Ti(), f.oldSize, &outer) == table);
    GC_EXPECT_TRUE(outer == f.itf.Ti());
    GC_EXPECT_TRUE(f.sub.Entry(f.itf).GetCachedTypeInfo(f.oldSize) == outer);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_COMPONENT_OTHER_VM_TEST(ExtensionDataUpdate, UpdateAlreadyPublishedTableRepairsSubclassCache)
{
    UpdateFixture f(true, 0);
    f.InstallInterfaceEntry();
    f.InstallSuperclassEntry();
    f.InstallSubclassEntry();
    f.CheckTable(f.super.Ti()->GetMTable(f.itf.Ti()));

    f.sub.Ti()->TryUpdateExtensionData(f.itf.Ti(), f.Ed());
    auto& entry = f.sub.Entry(f.itf);
    entry.SetCachedTypeInfo(f.oldSize, f.itf.Ti());
    GC_EXPECT_TRUE(entry.GetCachedTypeInfo(f.oldSize) == f.itf.Ti());
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_COMPONENT_OTHER_VM_TEST(ExtensionDataUpdate, UpdateVMTWithoutReceiverEntry)
{
    UpdateFixture f(true);
    f.InstallInterfaceEntry();
    CJ_MCC_UpdateVMT(f.super.Ti(), f.itf.Ti(), f.Ed());
    f.CheckTable(f.Ed()->GetFuncTable());
    GC_EXPECT_TRUE(f.super.desc.mTable.empty());
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_COMPONENT_OTHER_VM_TEST(ExtensionDataUpdate, DirectSuperInterfaceOverridesAppendedDefault)
{
    OverrideFixture f;
    for (bool installMidFirst : {true, false}) {
        TestType foo{"classes:Foo", TypeKind::TYPE_KIND_CLASS, 0x1124};
        TestExtension fooMid{foo, f.mid, 0x80};
        TestExtension fooItf{foo, f.itf, 0x80, 1, &f.oldTable.method};
        if (installMidFirst) {
            foo.Install(f.mid, fooMid.Ed());
            foo.Install(f.itf, fooItf.Ed());
        } else {
            foo.Install(f.itf, fooItf.Ed());
            foo.Install(f.mid, fooMid.Ed());
        }
        f.CheckOverride(foo, fooItf.Ed());
    }
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_COMPONENT_OTHER_VM_TEST(ExtensionDataUpdate, OuterSuperInterfaceOverridesAppendedDefault)
{
    OverrideFixture f;
    TestType foo{"classes:Foo<Int64>", TypeKind::TYPE_KIND_CLASS, 0x1124, true};
    TestType integer{"Int64", TypeKind::TYPE_KIND_INT64, 0x1125};
    TypeInfo* args[]{integer.Ti()};
    alignas(TypeTemplate) unsigned char metadata[sizeof(TypeTemplate)]{};
    auto* fooTemplate = reinterpret_cast<TypeTemplate*>(metadata);
    fooTemplate->SetUUID(0x112a);
    foo.Ti()->SetTypeArgNum(1);
    foo.Ti()->SetSourceGeneric(fooTemplate);
    foo.Ti()->SetGenericArgs(args);

    // Register a relative outer-extension record through the native loader.
    struct Image {
        Image(TestType& target, TestType& itf) : extension(target, itf, 0x80) {}

        CJFileHeaderV2 header{};
        CJGCFlagsTable flags{1, 1, 0};
#if defined(__APPLE__)
        I32 ref = offsetof(Image, ref) - offsetof(Image, extension);
#else
        I32 ref = offsetof(Image, extension) - offsetof(Image, ref);
#endif
        TestExtension extension;
    };
    static Image image(foo, f.mid);
    image.header.magic = CJ_METADATA_MAGIC;
    image.header.version = CJ_METADATA_VERSION_V2;
    image.header.tables[GC_FLAGS_TABLE] = {
        reinterpret_cast<Uptr>(&image.flags), reinterpret_cast<Uptr>(&image.flags) + sizeof(image.flags)};
    image.header.tables[OUTER_TYPE_EXTENSIONS_TABLE] = {
        reinterpret_cast<Uptr>(&image.ref), reinterpret_cast<Uptr>(&image.ref) + sizeof(image.ref)};
    image.header.tables[EXTENSION_DATA_TABLE] = {
        reinterpret_cast<Uptr>(&image.extension), reinterpret_cast<Uptr>(&image.extension) + sizeof(image.extension)};
    image.extension.metadata.argNum = 1;
    image.extension.metadata.tt = fooTemplate;
    auto* loader = static_cast<CJFileLoader*>(LoaderManager::GetInstance()->GetLoader());
    auto address = reinterpret_cast<Uptr>(&image);
    loader->AddLoadedFiles(new CJFile(CString("extension-data-update"), address));
    loader->RegisterLoadFile(address);

    // The compiler can request an update before the receiver's outer defs have been resolved.
    TestExtension fooItf{foo, f.itf, 0x80, 1, &f.oldTable.method};
    foo.Install(f.itf, fooItf.Ed());
    GC_EXPECT_TRUE(foo.desc.NeedResolveOuter());
    GC_EXPECT_EQ(foo.desc.mTable.count(f.mid.metadata.uuid), 0U);
    CJ_MCC_UpdateVMT(foo.Ti(), f.itf.Ti(), fooItf.Ed());
    f.CheckOverride(foo, fooItf.Ed());
    GC_EXPECT_TRUE(foo.Entry(f.mid).GetExtensionData() == image.extension.Ed());
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_COMPONENT_OTHER_VM_TEST(ExtensionDataUpdate, GenericSuperInterfaceOwnsInheritedTable)
{
    OverrideFixture f;
    TestType gen{"interfaces:GenItf<Int64>", TypeKind::TYPE_KIND_INTERFACE, 0x1124};
    TestType integer{"Int64", TypeKind::TYPE_KIND_INT64, 0x1125};
    TestType receiver{"classes:C", TypeKind::TYPE_KIND_CLASS, 0x1126};
    TypeInfo* args[]{integer.Ti()};
    alignas(TypeTemplate) unsigned char metadata[sizeof(TypeTemplate)]{};
    auto* genTemplate = reinterpret_cast<TypeTemplate*>(metadata);
    genTemplate->SetUUID(0x112a);
    gen.Ti()->SetTypeArgNum(1);
    gen.Ti()->SetSourceGeneric(genTemplate);
    gen.Ti()->SetGenericArgs(args);

    TestExtension genMid{gen, f.mid, 0x80};
    TestExtension genItf{gen, f.itf, 0, 1, &f.oldTable.method};
    genItf.metadata.argNum = 1;
    genItf.metadata.tt = genTemplate;
    genItf.metadata.whereCondFn = reinterpret_cast<DYN_FuncPtr>(&IsIntArgument);
    gen.Install(f.mid, genMid.Ed());
    gen.Install(f.itf, genItf.Ed());

    TestExtension receiverGen{receiver, gen, 0x80};
    TestExtension receiverMid{receiver, f.mid, 0};
    receiver.Install(gen, receiverGen.Ed());
    receiver.Install(f.mid, receiverMid.Ed());
    receiver.Install(f.itf, genItf.Ed());
    f.CheckOverride(receiver, genItf.Ed());
    GC_EXPECT_EQ(gen.Entry(f.itf).GetCachedTypeInfoSize(), 2U);
    GC_EXPECT_EQ(receiver.Entry(f.itf).GetCachedTypeInfoSize(), 2U);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_COMPONENT_OTHER_VM_TEST(ExtensionDataUpdate, MultilevelConcreteInheritance)
{
    UpdateFixture f(true);
    TestType sub2{"classes:Sub2", TypeKind::TYPE_KIND_CLASS, 0x1123};
    sub2.Ti()->SetSuperTypeInfo(f.sub.Ti());
    TestExtension sub2Sub{sub2, f.sub, 0x80};
    sub2.Install(f.sub, sub2Sub.Ed());
    sub2.Install(f.itf, f.Ed());
    f.InstallInterfaceEntry();
    f.InstallSuperclassEntry();
    f.InstallSubclassEntry();

    auto* table = sub2.Ti()->GetMTable(f.itf.Ti());
    f.CheckTable(table);
    GC_EXPECT_EQ(f.super.Entry(f.itf).GetCachedTypeInfoSize(), 2U);
    GC_EXPECT_EQ(sub2.Entry(f.itf).GetCachedTypeInfoSize(), 2U);
    TypeInfo* outer = nullptr;
    GC_EXPECT_TRUE(f.sub.Ti()->GetMTableAndOuterTI(f.itf.Ti(), f.oldSize, &outer) == table);
    GC_EXPECT_TRUE(outer == f.itf.Ti());
    GC_EXPECT_EQ(f.sub.Entry(f.itf).GetCachedTypeInfoSize(), 2U);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}
