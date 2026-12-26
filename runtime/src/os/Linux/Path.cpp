// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include "os/Path.h"
#include "CjcjSelfhost/CoreApiBridge.h"

#include <climits>
#include <libgen.h>
namespace MapleRuntime {
namespace Os {
CString Path::GetBaseName(const char* path)
{
    if (path == nullptr) {
        return nullptr;
    }
#ifdef CJCJ_SELFHOST_CORE_API
    char buf[PATH_MAX + 1];
    if (_CN6rt_api19rtApiOsPathBaseNameHmmm(
            reinterpret_cast<uint64_t>(path), reinterpret_cast<uint64_t>(buf), sizeof(buf)) >= 0) {
        return CString(buf);
    }
#endif
    // POSIX basename() may overwrite its argument (and some libcs return a
    // pointer into that buffer). Copy first so callers' CString / literals stay intact.
    CString copy(path);
    return CString(basename(copy.GetStr()));
}

bool Path::GetRealPath(const char* path, char* resolvedPath) { return (realpath(path, resolvedPath) != nullptr); }
} // namespace Os
} // namespace MapleRuntime
