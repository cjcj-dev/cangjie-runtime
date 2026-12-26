// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include "MangleNameHelper.h"

#include <cctype>

#ifdef CJCJ_SELFHOST_EH
#include <cstdlib>
// Pure-Cangjie `rt_eh` demangler (`packages/rt_eh/src/demangler.cj`).
extern "C" uint64_t _CN5rt_eh10ehDemangleHmmmmmm(
    uint64_t name, uint64_t len, uint64_t flags, uint64_t scratch, uint64_t cap, uint64_t out);
#else
#include "Utils/Demangler.h"
#endif

namespace MapleRuntime {
#ifdef CJCJ_SELFHOST_EH
namespace {
constexpr uint64_t DEMANGLE_SIMPLIFY_GENERICS = 1;
constexpr uint64_t DEMANGLE_CLASS_TYPE = 2;
constexpr size_t DEMANGLE_SCRATCH_BASE = 4096;
constexpr size_t DEMANGLE_SCRATCH_PER_CHAR = 16;
constexpr size_t DEMANGLE_SCRATCH_MAX = 64 * 1024 * 1024;

CString ToCString(uint64_t addr, uint64_t len)
{
    CString text;
    if (len != 0) { // CString::Append takes length 0 as "use strlen".
        text.Append(reinterpret_cast<const char*>(addr), static_cast<size_t>(len));
    }
    return text;
}

// The scratch buffer comes from malloc, never from the managed heap. A name that does not fit in
// DEMANGLE_SCRATCH_MAX (or malloc failure) is reported undemangled.
void SelfhostDemangle(const CString& mangled, uint64_t flags, CString& name, CString& pkg)
{
    const char* begin = mangled.Str();
    size_t len = mangled.Length();
#ifdef __APPLE__
    if (len > 0 && begin[0] == '_') {
        ++begin;
        --len;
    }
#endif
    for (size_t cap = DEMANGLE_SCRATCH_BASE + len * DEMANGLE_SCRATCH_PER_CHAR; cap <= DEMANGLE_SCRATCH_MAX; cap *= 4) {
        void* scratch = malloc(cap);
        if (scratch == nullptr) {
            break;
        }
        uint64_t out[4] = { 0 };
        uint64_t done = _CN5rt_eh10ehDemangleHmmmmmm(reinterpret_cast<uint64_t>(begin), len, flags,
            reinterpret_cast<uint64_t>(scratch), cap, reinterpret_cast<uint64_t>(out));
        if (done != 0) {
            name = ToCString(out[0], out[1]);
            pkg = ToCString(out[2], out[3]);
        }
        free(scratch);
        if (done != 0) {
            return;
        }
    }
    name = mangled;
    pkg = CString();
}
} // namespace
#endif

CString MangleNameHelper::RemoveGenericTypeName(const MapleRuntime::CString& rawName)
{
    MapleRuntime::CString name;
    int preBracketNum = 0;
    for (size_t i = 0; i < rawName.Length(); ++i) {
        if (preBracketNum == 0) {
            if (rawName[i] == '<') {
                ++preBracketNum;
            }
            name.Append(CString(rawName[i]));
        } else {
            if (rawName[i] == '<') {
                ++preBracketNum;
            } else if (rawName[i] == '>' && --preBracketNum == 0) {
                name.Append("...>");
            }
        }
    }
    return name;
}

void MangleNameHelper::Demangle()
{
#ifndef CJCJ_SELFHOST_EH
    std::function<MapleRuntime::CString(const MapleRuntime::CString&)> genericTypefilter;
    if (stackTraceFormat == StackTraceFormatFlag::ALL) {
        genericTypefilter = [](const MapleRuntime::CString& str) { return str; };
    } else {
        genericTypefilter = [](const MapleRuntime::CString& str) { return RemoveGenericTypeName(str); };
    }
#endif
    const char POSTFIX_WITHOUT_TI[] = "$withoutTI";
    if (mangleName.EndsWith(POSTFIX_WITHOUT_TI)) {
        mangleName.Truncate(mangleName.Length() - strlen(POSTFIX_WITHOUT_TI));
    }
#ifdef CJCJ_SELFHOST_EH
    SelfhostDemangle(mangleName, stackTraceFormat == StackTraceFormatFlag::ALL ? 0 : DEMANGLE_SIMPLIFY_GENERICS,
        methodName, className);
#else
    auto demangler = CreateNativeDemangler(mangleName.Str(), "::", genericTypefilter);
    auto functionDemangleInfo = demangler.Demangle();
    methodName = functionDemangleInfo.GetFullName(demangler.ScopeResolution());
    className = functionDemangleInfo.GetPkgName();
#endif
    demangleName = className + (className.Length() > 0 ? "." : "") + methodName;
}

CString MangleNameHelper::GetSimpleClassName() const
{
#ifdef CJCJ_SELFHOST_EH
    CString name;
    CString pkg;
    SelfhostDemangle(mangleName, DEMANGLE_CLASS_TYPE, name, pkg);
    return name;
#else
    auto demangler = CreateNativeDemangler(mangleName.Str());
    return demangler.DemangleClassType();
#endif
}

bool MangleNameHelper::IsNeedFilt() const
{
    if (mangleName.IsEmpty()) {
        return false;
    }

    for (const auto& filtMangleName : filtMangleNameSet) {
        if (mangleName.Find(filtMangleName.Str()) == 0) {
            return true;
        }
    }
    return false;
}
} // namespace MapleRuntime
