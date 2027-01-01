// Copyright (c) Huawei Technologies Co., Ltd. 2027. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

// Link against a --testable-internals runtime with CJCJ_SELFHOST_RUNTIME=OFF.
#include "Base/CString.h"
#include "Interpreter/RuntimeTypes.h"
#include "ObjectManager.inline.h"
#include "Sanitizer/GwpAddressSanitizer/GwpAsanInterface.h"
#include "TypeInfoManager.h"
#include <cassert>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>

using namespace MapleRuntime;

static void SizeConfiguration()
{
    const auto max = std::numeric_limits<size_t>::max();
    assert(CString::ParseSizeFromEnv(" 3 GB ") == 3 * 1024 * 1024);
    for (const auto& unit : {"kb", "mb", "gb"}) {
        const size_t scale = unit[0] == 'k' ? 1 : unit[0] == 'm' ? 1024 : 1024 * 1024;
        const size_t limit = max / scale;
        assert(CString::ParseSizeFromEnv((std::to_string(limit) + unit).c_str()) == limit * scale);
        const std::string overflow = scale == 1 ? std::to_string(max) + "0" : std::to_string(limit + 2);
        assert(CString::ParseSizeFromEnv((overflow + unit).c_str()) == 0);
    }
}

static void ArrayLayout()
{
    DYN_TypeInfo types[4] {};
    auto& byte = *reinterpret_cast<TypeInfo*>(&types[0]);
    auto& array = *reinterpret_cast<TypeInfo*>(&types[1]);
    auto& ref = *reinterpret_cast<TypeInfo*>(&types[2]);
    auto& outer = *reinterpret_cast<TypeInfo*>(&types[3]);
    byte.SetType(TypeKind::TYPE_KIND_UINT8);
    byte.SetAlign(1);
    byte.SetInstanceSize(1);
    array.SetType(TypeKind::TYPE_KIND_VARRAY);
    array.SetAlign(1);
    array.SetComponentTypeInfo(&byte);
    array.SetFieldNum(1);
    array.SetInstanceSize(65537);
    assert(TypeInfoManager::GetTypeSize(&array) == 65537);
    ref.SetType(TypeKind::TYPE_KIND_CLASS);
    TypeInfo* fields[] = {&array, &ref};
    outer.SetType(TypeKind::TYPE_KIND_STRUCT);
    outer.SetFieldAddr(fields);
    outer.SetFieldNum(2);
    outer.SetFlagHasRefField();
    outer.SetInstanceSize(65552);
    auto bitmap = TypeGCInfo().GetGCTibStr(&outer);
    assert(bitmap[1] == '0' && bitmap[8193] == '1');
}

static void EnumReceiver()
{
    DYN_TypeInfo types[3] {};
    auto& parent = *reinterpret_cast<TypeInfo*>(&types[0]);
    auto& small = *reinterpret_cast<TypeInfo*>(&types[1]);
    auto& large = *reinterpret_cast<TypeInfo*>(&types[2]);
    EnumCtorInfo ctors[2] {};
    EnumInfo info {};
    small.SetInstanceSize(8);
    large.SetInstanceSize(24);
    ctors[0].SetTypeInfo(&small);
    ctors[1].SetTypeInfo(&large);
    info.SetCtorInfoNum(2);
    info.GetEnumDebugInfo()->SetEnumCtors(ctors);
    parent.SetType(TypeKind::TYPE_KIND_ENUM);
    parent.SetInstanceSize(24);
    parent.SetEnumInfo(&info);
    // The first constructor stores a zero tag and one 32-bit value. The
    // sentinel words beyond it must not be copied into the ABI record.
    alignas(16) uint64_t box[] = {reinterpret_cast<uintptr_t>(&parent), 42ULL << 32, 123, 456};
    alignas(16) uint64_t storage[4] {};
    ScopedAllocBuffer buffer;
    buffer.AttachValueRecords(storage, sizeof(storage));
    buffer.StageValueRecord(&parent, reinterpret_cast<BaseObject*>(box));
    assert(storage[0] == box[1] && storage[1] == 0 && storage[2] == 0);
}

int main()
{
    SizeConfiguration();
    ArrayLayout();
    EnumReceiver();
    setenv("cjGwpAsanSampleRate", "2147483647", 1);
    setenv("cjGwpAsanHelp", "true", 1);
    Sanitizer::SetupGwpAsanAsNeeded();
}
