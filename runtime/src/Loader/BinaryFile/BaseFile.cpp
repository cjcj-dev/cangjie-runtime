// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include <new>

#include "BaseFile.h"
#include "CjFile/CjFile.h"
namespace MapleRuntime {
BaseFile* BaseFile::CreateCJFile(CString filePath, Uptr cfileMetaAddr)
{
    CHECK(cfileMetaAddr != 0);
    BaseFile* baseFile = new (std::nothrow) CJFile(filePath, cfileMetaAddr);
    CHECK_DETAIL(baseFile != nullptr, "CreateFile fail");
    return baseFile;
}

const CString& BaseFile::GetRealPath() const { return realPath; }

const CString& BaseFile::GetBaseName() const { return baseName; }
} // namespace MapleRuntime
