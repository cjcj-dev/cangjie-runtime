// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include "CString.h"
#if defined(CJCJ_SELFHOST_CORE_API) && defined(CJCJ_SELFHOST_BASE_TARGET)
#include "CjcjSelfhost/CoreApiBridge.h"
#endif

#include <cerrno>
#include <libgen.h>
#include <limits>

namespace MapleRuntime {
// NOTE: this file is also compiled into the standalone demangler library,
// which has no Logger implementation; only self-contained macros from
// Print.h may be used here. PRINT_FATAL_IF aborts on every platform, so an
// allocation failure terminates the process here instead of leaving a null
// pointer that callers could dereference.

// The last two characters are units, such as "kb" or "ms".
constexpr int8_t LAST_CHARACTERS_SIZE = 2;
// nDecimal = ceil(sizeof(int32_t) * 8 * log(2)) = ceil(2.41 * sizeof(int32_t))
// consider overhead for sign & '\0' and alignment, replace 2.41 by 4
constexpr int8_t MIN_ALIGN_SPACE = 4;

CString::CString()
{
    str = reinterpret_cast<char*>(malloc(capacity));
    PRINT_FATAL_IF(str == nullptr, "CString::Init failed");
    *str = '\0';
    length = 0;
}

// A null argument yields an *empty* CString, not a null one: the buffer is allocated and
// Str() returns a valid pointer to "". Callers wrapping getenv() must therefore test
// IsEmpty(), never Str() == nullptr -- three sites had the latter and none of their guards
// ever fired (CjScheduler.cpp cjProcessorNum, LogFile.cpp MRT_REPORT and MRT_LOG_LEVEL).
CString::CString(const char* initStr)
{
    if (initStr == nullptr) {
        str = reinterpret_cast<char*>(malloc(capacity));
        PRINT_FATAL_IF(str == nullptr, "CString::Init failed");
        *str = '\0';
        length = 0;
        return;
    }
    size_t initLen = strlen(initStr);
    while (capacity < initLen + 1) {
        capacity <<= 1;
    }
    str = reinterpret_cast<char*>(malloc(capacity));
    PRINT_FATAL_IF(str == nullptr, "CString::Init failed");
    if (*initStr != '\0') {
        PRINT_FATAL_IF(memcpy_s(str, capacity, initStr, initLen) != EOK, "CString::CString memcpy_s failed");
    }
    length = initLen;
    str[length] = '\0';
}

CString::CString(char c)
{
    str = reinterpret_cast<char*>(malloc(capacity));
    PRINT_FATAL_IF(str == nullptr, "CString::Init failed");
    str[0] = c;
    str[1] = '\0';
    length = 1;
}

// nDecimal = ceil(sizeof(int32_t) * 8 * log(2)) = ceil(2.41 * sizeof(int32_t))
// consider overhead for sign & '\0' and alignment, replace 2.41 by 4
CString::CString(int32_t number)
{
    capacity = sizeof(int32_t) * MIN_ALIGN_SPACE;
    str = reinterpret_cast<char*>(malloc(capacity));
    PRINT_FATAL_IF(str == nullptr, "CString::Init failed");
    int ret = sprintf_s(str, capacity, "%d", number);
    PRINT_FATAL_IF(ret == -1, "CString::Init failed");
    length = ret;
}

CString::CString(int64_t number)
{
    capacity = sizeof(int64_t) * MIN_ALIGN_SPACE;
    str = reinterpret_cast<char*>(malloc(capacity));
    PRINT_FATAL_IF(str == nullptr, "CString::Init failed");
    int ret = sprintf_s(str, capacity, "%lld", number);
    PRINT_FATAL_IF(ret == -1, "CString::Init failed");
    length = ret;
}

CString::CString(uint32_t number)
{
    capacity = sizeof(uint32_t) * MIN_ALIGN_SPACE;
    str = reinterpret_cast<char*>(malloc(capacity));
    PRINT_FATAL_IF(str == nullptr, "CString::Init failed");
    int ret = sprintf_s(str, capacity, "%u", number);
    PRINT_FATAL_IF(ret == -1, "CString::Init failed");
    length = ret;
}

CString::CString(uint64_t number)
{
    capacity = sizeof(uint64_t) * MIN_ALIGN_SPACE;
    str = reinterpret_cast<char*>(malloc(capacity));
    PRINT_FATAL_IF(str == nullptr, "CString::Init failed");
    int ret = sprintf_s(str, capacity, "%llu", number);
    PRINT_FATAL_IF(ret == -1, "CString::Init failed");
    length = ret;
}

CString::CString(const CString& other)
{
    size_t initLen = other.Length();
    while (capacity < initLen + 1) {
        capacity <<= 1;
    }
    str = reinterpret_cast<char*>(malloc(capacity));
    PRINT_FATAL_IF(str == nullptr, "CString::Init failed");
    if (!other.IsEmpty()) {
        PRINT_FATAL_IF(memcpy_s(str, capacity, other.Str(), initLen) != EOK,
                       "CString::CString memcpy_s failed");
    }
    length = initLen;
    str[length] = '\0';
}

CString::CString(const FixedCString& other)
{
    size_t initLen = other.Length();
    while (capacity < initLen + 1) {
        capacity <<= 1;
    }
    str = reinterpret_cast<char*>(malloc(capacity));
    PRINT_FATAL_IF(str == nullptr, "CString::Init failed");
    if (!other.IsEmpty()) {
        PRINT_FATAL_IF(memcpy_s(str, capacity, other.Str(), initLen) != EOK,
                       "CString::CString memcpy_s failed");
    }
    length = initLen;
    str[length] = '\0';
}

CString::CString(size_t number, char ch)
{
    while (capacity < number + 1) {
        capacity <<= 1;
    }
    str = reinterpret_cast<char*>(malloc(capacity));
    PRINT_FATAL_IF(str == nullptr, "CString::Init failed");
    PRINT_FATAL_IF(memset_s(str, capacity, ch, number) != EOK, "CString::CString memset_s failed");
    length = number;
    str[length] = '\0';
}

CString& CString::operator=(const CString& other)
{
    if (this == &other) {
        return *this;
    }
    size_t initLen = other.Length();
    size_t newCapacity = capacity;
    while (newCapacity < initLen + 1) {
        newCapacity <<= 1;
    }
    char* newStr = static_cast<char*>(malloc(newCapacity));
    PRINT_FATAL_IF(newStr == nullptr, "CString::operator= malloc failed");
    if (!other.IsEmpty()) {
        PRINT_FATAL_IF(memcpy_s(newStr, newCapacity, other.Str(), initLen) != EOK,
                       "CString::operator= memcpy_s failed");
    }
    if (str != nullptr) {
        free(str);
    }
    str = newStr;
    capacity = newCapacity;
    length = initLen;
    str[length] = '\0';
    return *this;
}

CString::~CString()
{
    if (str != nullptr) {
        free(str);
        str = nullptr;
    }
}

void CString::EnsureSpace(size_t addLen)
{
    if (addLen == 0 || capacity >= length + addLen + 1) {
        return;
    }
    size_t newCapacity = capacity;
    while (newCapacity < length + addLen + 1) {
        newCapacity <<= 1;
    }
    char* newStr = static_cast<char*>(malloc(newCapacity));
    PRINT_FATAL_IF(newStr == nullptr, "CString::EnsureSpace malloc failed");
    if (length != 0) {
        PRINT_FATAL_IF(memcpy_s(newStr, newCapacity, str, length) != EOK, "CString::EnsureSpace memcpy_s failed");
    }
    if (str != nullptr) {
        free(str);
    }
    str = newStr;
    capacity = newCapacity;
}

CString& CString::Append(const CString& addStr, size_t addLen)
{
    if (addStr.IsEmpty()) {
        return *this;
    }
    if (addLen == 0) {
        addLen = strlen(addStr.str);
    }
    EnsureSpace(addLen);
    PRINT_FATAL_IF(memcpy_s(str + length, capacity - length, addStr.str, addLen) != EOK,
                   "CString::Append memcpy_s failed");
    length += addLen;
    str[length] = '\0';
    return *this;
}

CString& CString::Append(const char* addStr, size_t addLen)
{
    if (addStr == nullptr || *addStr == '\0') {
        return *this;
    }
    if (addLen == 0) {
        addLen = strlen(addStr);
    }
    EnsureSpace(addLen);
    PRINT_FATAL_IF(memcpy_s(str + length, capacity - length, addStr, addLen) != EOK,
                   "CString::Append memcpy_s failed");
    length += addLen;
    str[length] = '\0';
    return *this;
}

CString CString::Combine(const char* addStr) const
{
    CString newStr;
    newStr.Append(*this);
    newStr.Append(addStr);
    return newStr;
}

CString CString::Combine(const CString& addStr) const
{
    CString newStr;
    newStr.Append(*this);
    newStr.Append(addStr);
    return newStr;
}

size_t CString::Length() const { return length; }

const char* CString::Str() const noexcept { return str; }

char* CString::GetStr() const noexcept { return str; }

CString& CString::Truncate(size_t index)
{
    PRINT_ERROR_RETURN_IF(index >= length, *this, "CString::Truncate input parameter error");
    length = index;
    str[index] = '\0';
    return *this;
}

CString& CString::Insert(size_t index, const char* addStr)
{
    PRINT_ERROR_RETURN_IF(index >= length || *addStr == '\0', *this, "CString::Insert input parameter error");
    CString subStr = SubStr(index);
    Truncate(index);
    Append(addStr);
    Append(subStr);
    return *this;
}

int CString::Find(const char* subStr, size_t begin) const
{
    PRINT_ERROR_RETURN_IF(begin >= length, -1, "CString::Find input parameter error");
#if defined(CJCJ_SELFHOST_CORE_API) && defined(CJCJ_SELFHOST_BASE_TARGET)
    return static_cast<int>(_CN6rt_api19rtApiCStrFindSubstrHmmmm(
        reinterpret_cast<uint64_t>(str), static_cast<uint64_t>(length),
        reinterpret_cast<uint64_t>(subStr), static_cast<uint64_t>(begin)));
#else
    char* ret = strstr(str + begin, subStr);
    return ret != nullptr ? ret - str : -1;
#endif
}

int CString::Find(const char chr, size_t begin) const
{
    PRINT_ERROR_RETURN_IF(begin >= length, -1, "CString::Find input parameter error");
#if defined(CJCJ_SELFHOST_CORE_API) && defined(CJCJ_SELFHOST_BASE_TARGET)
    return static_cast<int>(_CN6rt_api17rtApiCStrFindCharHmmhm(
        reinterpret_cast<uint64_t>(str), static_cast<uint64_t>(length),
        static_cast<uint8_t>(chr), static_cast<uint64_t>(begin)));
#else
    char* ret = strchr(str + begin, chr);
    return ret != nullptr ? ret - str : -1;
#endif
}

int CString::RFind(const char* subStr) const
{
#if defined(CJCJ_SELFHOST_CORE_API) && defined(CJCJ_SELFHOST_BASE_TARGET)
    return static_cast<int>(_CN6rt_api20rtApiCStrRFindSubstrHmmm(
        reinterpret_cast<uint64_t>(str), static_cast<uint64_t>(length),
        reinterpret_cast<uint64_t>(subStr)));
#else
    int index = -1;
    int ret = Find(subStr);
    while (ret != -1) {
        index = ret;
        if (ret + strlen(subStr) == length) {
            break;
        }
        ret = Find(subStr, ret + strlen(subStr));
    }
    return index;
#endif
}

CString CString::SubStr(size_t index, size_t len) const
{
    CString newStr;
    PRINT_ERROR_RETURN_IF(index + len > length, newStr, "CString::SubStr input parameter error\n");
    newStr.EnsureSpace(len);
    PRINT_ERROR_RETURN_IF(memcpy_s(newStr.str, newStr.capacity, str + index, len) != EOK, newStr,
                          "CString::SubStr memcpy_s failed");
    newStr.length = len;
    newStr.str[newStr.length] = '\0';
    return newStr;
}

CString CString::SubStr(size_t index) const
{
    PRINT_ERROR_RETURN_IF(index >= length, CString(), "CString::SubStr input parameter error\n");
    return SubStr(index, length - index);
}

CString CString::RemoveBlankSpace() const
{
    CString noBlankSpaceStr(this->Str());
    if (length == 0) {
        return noBlankSpaceStr;
    }
#if defined(CJCJ_SELFHOST_CORE_API) && defined(CJCJ_SELFHOST_BASE_TARGET)
    noBlankSpaceStr.length = static_cast<size_t>(_CN6rt_api21rtApiCStrRemoveSpacesHmmm(
        reinterpret_cast<uint64_t>(str), static_cast<uint64_t>(length),
        reinterpret_cast<uint64_t>(noBlankSpaceStr.str)));
    return noBlankSpaceStr;
#else
    size_t index = 0;
    for (size_t i = 0; i < length; i++) {
        if (str[i] != ' ') {
            noBlankSpaceStr.str[index++] = str[i];
        }
    }
    noBlankSpaceStr.str[index] = '\0';
    noBlankSpaceStr.length = index;
    return noBlankSpaceStr;
#endif
}

void CString::Replace(size_t pos, CString cStr)
{
    size_t repLen = cStr.Length();
    if (pos + repLen > length) {
        // PRINT_FATAL only logs on mobile platforms; return early instead of
        // writing past the end of the buffer.
        PRINT_FATAL("CString::Replace failed, input is too long");
        return;
    }
    PRINT_FATAL_IF(memcpy_s(str + pos, repLen, cStr.Str(), repLen) != EOK, "CString::Replace memcpy_s failed");
}

#ifdef __OHOS__
void CString::ReplaceAll(CString replacement, CString target)
{
    int index = -1;
    int ret = Find(target.Str());
    while (ret != -1) {
        index = ret;
        Replace(index, replacement);
        ret = Find(target.Str(), ret + target.length);
    }
    return;
}
#endif

std::vector<CString> CString::Split(CString& source, char separator)
{
    std::vector<CString> tokens;
    const char s[2] = { separator, '\0' };
    char* tmpSave = nullptr;

    CString tmp = source;
    CString token = strtok_s(tmp.str, s, &tmpSave);
    while (!token.IsEmpty()) {
        tokens.push_back(token);
        token = strtok_s(nullptr, s, &tmpSave);
    }
    return tokens;
}

char* CString::BaseName(const CString& path) { return basename(path.str); }

CString CString::FormatString(const char* format, ...)
{
    constexpr size_t defaultBufferSize = 256;
    char buf[defaultBufferSize];

    va_list argList;
    va_start(argList, format);
    if (vsprintf_s(buf, sizeof(buf), format, argList) == -1) {
        return "invalid arguments for FormatString";
    }
    va_end(argList);

    return CString(buf);
}

size_t CString::ParseSizeFromEnv(const CString& env)
{
#if defined(CJCJ_SELFHOST_CORE_API) && defined(CJCJ_SELFHOST_BASE_TARGET)
    return static_cast<size_t>(_CN6rt_api21rtApiParseSizeFromEnvHm(reinterpret_cast<uint64_t>(env.Str())));
#else
    CString noBlankStr = env.RemoveBlankSpace();
    size_t len = noBlankStr.Length();
    if (len <= LAST_CHARACTERS_SIZE) {
        return 0;
    }
    // Split size and unit.
    CString num = noBlankStr.SubStr(0, len - 2);
    CString unit = noBlankStr.SubStr(len - 2, 2);

    if (!IsPosNumber(num)) {
        return 0;
    }
    char* end = nullptr;
    errno = 0;
    const auto parsed = std::strtoull(num.Str(), &end, 0);
    if (errno == ERANGE || *end != '\0') {
        return 0;
    }

    unit.ToLowerCase();
    size_t multiplier = 1;
    if (unit == "mb") {
        multiplier = 1024;
    } else if (unit == "gb") {
        multiplier = 1024UL * 1024;
    } else if (unit != "kb") {
        return 0;
    }
    if (parsed > std::numeric_limits<size_t>::max() / multiplier) {
        return 0;
    }
    return static_cast<size_t>(parsed) * multiplier;
#endif
}

uint64_t CString::ParseTimeFromEnv(const CString& env)
{
#if defined(CJCJ_SELFHOST_CORE_API) && defined(CJCJ_SELFHOST_BASE_TARGET)
    return _CN6rt_api21rtApiParseTimeFromEnvHm(reinterpret_cast<uint64_t>(env.Str()));
#else
    uint64_t tempTime = 0;
    CString noBlankStr = env.RemoveBlankSpace();
    size_t len = noBlankStr.Length();
    if (len <= 1) { // The last one characters are units, such as "s".
        return 0;
    }
    // Split size and unit.
    CString num = noBlankStr.SubStr(0, len - 1);
    CString unit = noBlankStr.SubStr(len - 1, 1);
    if (unit == "s" && IsPosNumber(num)) {
        tempTime = std::strtoul(num.Str(), nullptr, 0);
        tempTime *= 1000UL * 1000 * 1000; // unit: 1000 * 1000 * 1000 * 1ns= 1s
        return tempTime;
    }
    num = noBlankStr.SubStr(0, len - LAST_CHARACTERS_SIZE); // The last two characters are units, such as "ms".
    unit = noBlankStr.SubStr(len - LAST_CHARACTERS_SIZE, LAST_CHARACTERS_SIZE);
    if (IsPosNumber(num)) {
        tempTime = std::strtoul(num.Str(), nullptr, 0);
    } else {
        return 0;
    }

    unit.ToLowerCase();

    if (unit == "ns") {
        return tempTime;
    } else if (unit == "us") {
        tempTime *= 1000; // unit: 1000 *  1ns= 1us
    } else if (unit == "ms") {
        tempTime *= 1000 * 1000; // unit: 1000 * 1000 * 1ns= 1ms
    } else {
        return 0;
    }

    return tempTime;
#endif
}

int CString::ParseNumFromEnv(const CString& env)
{
#if defined(CJCJ_SELFHOST_CORE_API) && defined(CJCJ_SELFHOST_BASE_TARGET)
    return static_cast<int>(_CN6rt_api20rtApiParseNumFromEnvHm(reinterpret_cast<uint64_t>(env.Str())));
#else
    int temp = 0;
    CString noBlankStr = env.RemoveBlankSpace();
    if (IsNumber(noBlankStr)) {
        temp = std::atoi(noBlankStr.Str());
    } else {
        return 0;
    }

    return temp;
#endif
}

size_t CString::ParsePosNumFromEnv(const CString& env)
{
#if defined(CJCJ_SELFHOST_CORE_API) && defined(CJCJ_SELFHOST_BASE_TARGET)
    return static_cast<size_t>(_CN6rt_api23rtApiParsePosNumFromEnvHm(reinterpret_cast<uint64_t>(env.Str())));
#else
    size_t temp = 0;
    CString noBlankStr = env.RemoveBlankSpace();
    if (IsPosNumber(noBlankStr)) {
        temp = std::atoi(noBlankStr.Str());
    } else {
        return 0;
    }

    return temp;
#endif
}

// If `s` is "1" or "true" or "TRUE", return true.
// Otherwise return false.
bool CString::ParseFlagFromEnv(const CString& s)
{
#if defined(CJCJ_SELFHOST_CORE_API) && defined(CJCJ_SELFHOST_BASE_TARGET)
    return _CN6rt_api21rtApiParseFlagFromEnvHm(reinterpret_cast<uint64_t>(s.Str()));
#else
    return s == "1" || s == "true" || s == "TRUE";
#endif
}

bool CString::IsPosNumber(const CString& s)
{
#if defined(CJCJ_SELFHOST_CORE_API) && defined(CJCJ_SELFHOST_BASE_TARGET)
    return _CN6rt_api16rtApiIsPosNumberHmm(reinterpret_cast<uint64_t>(s.Str()), static_cast<uint64_t>(s.Length()));
#else
    if (s.Length() == 0 || s == "+" || s == "0") {
        return false;
    }
    size_t i = 0;
    char it = s.Str()[i];
    if (it == '+') {
        i++;
    }
    for (; i < s.Length(); ++i) {
        it = s.Str()[i];
        if (it < '0' || it > '9') {
            return false;
        }
    }
    return true;
#endif
}

bool CString::IsNumber(const CString& s)
{
#if defined(CJCJ_SELFHOST_CORE_API) && defined(CJCJ_SELFHOST_BASE_TARGET)
    return _CN6rt_api13rtApiIsNumberHmm(reinterpret_cast<uint64_t>(s.Str()), static_cast<uint64_t>(s.Length()));
#else
    if (s.Length() == 0) {
        return false;
    }
    size_t i = 0;
    char it = s.Str()[i];
    if (it == '-') {
        i++;
    }
    for (; i < s.Length(); ++i) {
        it = s.Str()[i];
        if (it < '0' || it > '9') {
            return false;
        }
    }
    return true;
#endif
}
} // namespace MapleRuntime
