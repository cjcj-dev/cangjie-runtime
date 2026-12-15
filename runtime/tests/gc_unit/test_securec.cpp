// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#include "securec.h"

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>

#ifdef SECUREC_TEST_STANDALONE
#include <cstdlib>
#define SEC_TEST(suite, name) static void test_##suite##_##name()
#define SEC_EXPECT_EQ(a, b)                                                                            \
    do {                                                                                               \
        auto _a = (a);                                                                                 \
        auto _b = (b);                                                                                 \
        if (!(_a == _b)) {                                                                             \
            std::fprintf(stderr, "FAIL %s:%d: %s != %s\n", __FILE__, __LINE__, #a, #b);               \
            std::exit(1);                                                                              \
        }                                                                                              \
    } while (0)
#define SEC_EXPECT_NE(a, b)                                                                            \
    do {                                                                                               \
        auto _a = (a);                                                                                 \
        auto _b = (b);                                                                                 \
        if (!(_a != _b)) {                                                                             \
            std::fprintf(stderr, "FAIL %s:%d: %s == %s\n", __FILE__, __LINE__, #a, #b);               \
            std::exit(1);                                                                              \
        }                                                                                              \
    } while (0)
#define SEC_EXPECT_TRUE(cond)                                                                          \
    do {                                                                                               \
        if (!(cond)) {                                                                                 \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                       \
            std::exit(1);                                                                              \
        }                                                                                              \
    } while (0)
#else
#include "gc_unittest.hpp"
#define SEC_TEST(suite, name) GC_TEST(suite, name)
#define SEC_EXPECT_EQ(a, b) GC_EXPECT_EQ(a, b)
#define SEC_EXPECT_NE(a, b) GC_EXPECT_NE(a, b)
#define SEC_EXPECT_TRUE(cond) GC_EXPECT_TRUE(cond)
#endif

namespace {

__attribute__((format(printf, 3, 4))) int CallVsprintfHelper(char* dst, size_t dstMax, const char* fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int rc = vsprintf_s(dst, dstMax, fmt, ap);
    va_end(ap);
    return rc;
}

__attribute__((format(printf, 4, 5))) int CallVsnprintfHelper(
    char* dst, size_t dstMax, size_t count, const char* fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int rc = vsnprintf_s(dst, dstMax, count, fmt, ap);
    va_end(ap);
    return rc;
}

} // namespace

SEC_TEST(SecureC, MemcpyNormalAndEdgeCases)
{
    unsigned char src[16] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
    unsigned char dst[16] = {};

    // Normal copy and zero-length copy.
    SEC_EXPECT_EQ(memcpy_s(dst, sizeof(dst), src, sizeof(src)), EOK);
    SEC_EXPECT_EQ(std::memcmp(dst, src, sizeof(src)), 0);
    SEC_EXPECT_EQ(memcpy_s(dst, sizeof(dst), src, 0), EOK);

    // Self-copy is a valid no-op in Huawei securec.
    SEC_EXPECT_EQ(memcpy_s(dst, sizeof(dst), dst, 8), EOK);

    // Adjacent non-overlapping slices succeed.
    unsigned char adj[8] = { 10, 20, 30, 40, 0, 0, 0, 0 };
    SEC_EXPECT_EQ(memcpy_s(adj + 4, 4, adj, 4), EOK);
    SEC_EXPECT_EQ(std::memcmp(adj, adj + 4, 4), 0);

    // Invalid dest / destMax.
    SEC_EXPECT_EQ(memcpy_s(nullptr, 8, src, 4), EINVAL);
    SEC_EXPECT_EQ(memcpy_s(dst, 0, src, 0), ERANGE);
    SEC_EXPECT_EQ(memcpy_s(dst, static_cast<size_t>(SECUREC_MEM_MAX_LEN) + 1, src, 4), ERANGE);

    // NULL src zeroes destination and returns EINVAL_AND_RESET.
    std::memset(dst, 0xAA, sizeof(dst));
    SEC_EXPECT_EQ(memcpy_s(dst, 8, nullptr, 4), EINVAL_AND_RESET);
    for (size_t i = 0; i < 8; ++i) {
        SEC_EXPECT_EQ(dst[i], 0u);
    }
    SEC_EXPECT_EQ(dst[8], 0xAAu);

    // count > destMax zeroes destination and returns ERANGE_AND_RESET.
    std::memset(dst, 0xBB, sizeof(dst));
    SEC_EXPECT_EQ(memcpy_s(dst, 6, src, 8), ERANGE_AND_RESET);
    for (size_t i = 0; i < 6; ++i) {
        SEC_EXPECT_EQ(dst[i], 0u);
    }
    SEC_EXPECT_EQ(dst[6], 0xBBu);

    // Overlapping regions (both directions) zero dest and return EOVERLAP_AND_RESET.
    unsigned char ov1[16];
    std::memset(ov1, 0xCC, sizeof(ov1));
    SEC_EXPECT_EQ(memcpy_s(ov1 + 2, 8, ov1, 6), EOVERLAP_AND_RESET);
    for (size_t i = 2; i < 10; ++i) {
        SEC_EXPECT_EQ(ov1[i], 0u);
    }

    unsigned char ov2[16];
    std::memset(ov2, 0xDD, sizeof(ov2));
    SEC_EXPECT_EQ(memcpy_s(ov2, 8, ov2 + 2, 6), EOVERLAP_AND_RESET);
    for (size_t i = 0; i < 8; ++i) {
        SEC_EXPECT_EQ(ov2[i], 0u);
    }
}

SEC_TEST(SecureC, MemmoveNormalOverlapAndErrors)
{
    char buf[16] = "abcdefgh";
    SEC_EXPECT_EQ(memmove_s(buf + 2, sizeof(buf) - 2, buf, 8), EOK);
    SEC_EXPECT_EQ(std::memcmp(buf + 2, "abcdefgh", 8), 0);

    SEC_EXPECT_EQ(memmove_s(buf, sizeof(buf), buf + 2, 8), EOK);
    SEC_EXPECT_EQ(std::memcmp(buf, "abcdefgh", 8), 0);

    SEC_EXPECT_EQ(memmove_s(nullptr, 8, buf, 4), EINVAL);
    SEC_EXPECT_EQ(memmove_s(buf, 0, buf, 0), ERANGE);
    SEC_EXPECT_EQ(memmove_s(buf, static_cast<size_t>(SECUREC_MEM_MAX_LEN) + 1, buf, 4), ERANGE);

    std::memset(buf, 0x55, sizeof(buf));
    SEC_EXPECT_EQ(memmove_s(buf, 5, nullptr, 3), EINVAL_AND_RESET);
    for (size_t i = 0; i < 5; ++i) {
        SEC_EXPECT_EQ(buf[i], '\0');
    }

    std::memset(buf, 0x66, sizeof(buf));
    SEC_EXPECT_EQ(memmove_s(buf, 4, buf + 4, 6), ERANGE_AND_RESET);
    for (size_t i = 0; i < 4; ++i) {
        SEC_EXPECT_EQ(buf[i], '\0');
    }
}

SEC_TEST(SecureC, MemsetNormalAndErrors)
{
    unsigned char buf[16];
    std::memset(buf, 0x11, sizeof(buf));

    SEC_EXPECT_EQ(memset_s(buf, sizeof(buf), 0x5A, 10), EOK);
    for (size_t i = 0; i < 10; ++i) {
        SEC_EXPECT_EQ(buf[i], 0x5Au);
    }
    SEC_EXPECT_EQ(buf[10], 0x11u);

    // Zero-length fill with zero destMax succeeds.
    SEC_EXPECT_EQ(memset_s(buf, 0, 0xFF, 0), EOK);
    // Non-zero count with zero destMax fails with ERANGE.
    SEC_EXPECT_EQ(memset_s(buf, 0, 0xFF, 1), ERANGE);
    SEC_EXPECT_EQ(memset_s(nullptr, 8, 0, 4), EINVAL);
    SEC_EXPECT_EQ(memset_s(buf, static_cast<size_t>(SECUREC_MEM_MAX_LEN) + 1, 0, 4), ERANGE);

    // count > destMax fills destMax bytes with c and returns ERANGE_AND_RESET.
    std::memset(buf, 0x22, sizeof(buf));
    SEC_EXPECT_EQ(memset_s(buf, 6, 0x77, 12), ERANGE_AND_RESET);
    for (size_t i = 0; i < 6; ++i) {
        SEC_EXPECT_EQ(buf[i], 0x77u);
    }
    SEC_EXPECT_EQ(buf[6], 0x22u);
}

SEC_TEST(SecureC, StrcpyStrncpyStrcatStrncat)
{
    char buf[16];

    SEC_EXPECT_EQ(strcpy_s(buf, sizeof(buf), "hello"), EOK);
    SEC_EXPECT_EQ(std::strcmp(buf, "hello"), 0);

    // Exact capacity fit (5 chars + NUL = 6).
    SEC_EXPECT_EQ(strcpy_s(buf, 6, "hello"), EOK);
    SEC_EXPECT_EQ(std::strcmp(buf, "hello"), 0);

    // Too small resets dest[0] = '\0'.
    SEC_EXPECT_EQ(strcpy_s(buf, 5, "hello"), ERANGE_AND_RESET);
    SEC_EXPECT_EQ(buf[0], '\0');

    // NULL src resets dest[0] = '\0'.
    buf[0] = 'X';
    SEC_EXPECT_EQ(strcpy_s(buf, sizeof(buf), nullptr), EINVAL_AND_RESET);
    SEC_EXPECT_EQ(buf[0], '\0');

    // Overlap detection in strcpy_s.
    SEC_EXPECT_EQ(strcpy_s(buf, sizeof(buf), "abcdef"), EOK);
    SEC_EXPECT_EQ(strcpy_s(buf + 2, 10, buf), EOVERLAP_AND_RESET);
    SEC_EXPECT_EQ(buf[2], '\0');

    // strncpy_s truncation & exact bounds.
    SEC_EXPECT_EQ(strncpy_s(buf, sizeof(buf), "abcdef", 3), EOK);
    SEC_EXPECT_EQ(std::strcmp(buf, "abc"), 0);

    // strncpy_s when count == destMax and source is not NUL-terminated within destMax.
    const char unterminated[4] = { 'a', 'b', 'c', 'd' };
    SEC_EXPECT_EQ(strncpy_s(buf, 4, unterminated, 4), ERANGE_AND_RESET);
    SEC_EXPECT_EQ(buf[0], '\0');

    // strcat_s & strncat_s.
    SEC_EXPECT_EQ(strcpy_s(buf, sizeof(buf), "foo"), EOK);
    SEC_EXPECT_EQ(strcat_s(buf, sizeof(buf), "bar"), EOK);
    SEC_EXPECT_EQ(std::strcmp(buf, "foobar"), 0);
    SEC_EXPECT_EQ(strncat_s(buf, sizeof(buf), "12345", 2), EOK);
    SEC_EXPECT_EQ(std::strcmp(buf, "foobar12"), 0);

    // strcat_s overflow resets dest[0].
    SEC_EXPECT_EQ(strcat_s(buf, 10, "xyz"), ERANGE_AND_RESET);
    SEC_EXPECT_EQ(buf[0], '\0');
}

SEC_TEST(SecureC, SprintfAndSnprintfSemantics)
{
    char buf[16];

    int n = sprintf_s(buf, sizeof(buf), "%s=%d", "val", 42);
    SEC_EXPECT_EQ(n, 6);
    SEC_EXPECT_EQ(std::strcmp(buf, "val=42"), 0);

    // Exact fit: 5 chars in 6-byte buffer.
    SEC_EXPECT_EQ(sprintf_s(buf, 6, "12345"), 5);
    SEC_EXPECT_EQ(std::strcmp(buf, "12345"), 0);

    // Overflow in sprintf_s clears dest[0] and returns -1.
    SEC_EXPECT_EQ(sprintf_s(buf, 5, "12345"), -1);
    SEC_EXPECT_EQ(buf[0], '\0');

    // vsprintf_s normal & error.
    SEC_EXPECT_EQ(CallVsprintfHelper(buf, sizeof(buf), "x=%u", 7u), 3);
    SEC_EXPECT_EQ(std::strcmp(buf, "x=7"), 0);
    SEC_EXPECT_EQ(CallVsprintfHelper(buf, 3, "abcd"), -1);
    SEC_EXPECT_EQ(buf[0], '\0');

    // snprintf_s normal.
    SEC_EXPECT_EQ(snprintf_s(buf, sizeof(buf), sizeof(buf) - 1, "hi %d", 9), 4);
    SEC_EXPECT_EQ(std::strcmp(buf, "hi 9"), 0);

    // snprintf_s truncation with destMax > count keeps truncated prefix and returns -1.
    SEC_EXPECT_EQ(snprintf_s(buf, sizeof(buf), 4, "abcdef"), -1);
    SEC_EXPECT_EQ(std::strcmp(buf, "abcd"), 0);

    // snprintf_s truncation with destMax <= count clears dest[0] and returns -1.
    SEC_EXPECT_EQ(snprintf_s(buf, 4, 8, "abcdef"), -1);
    SEC_EXPECT_EQ(buf[0], '\0');

    // snprintf_s / vsnprintf_s with _TRUNCATE ((size_t)-1) preserves truncated NUL-terminated prefix.
    SEC_EXPECT_EQ(snprintf_s(buf, 5, static_cast<size_t>(-1), "abcdef"), -1);
    SEC_EXPECT_EQ(std::strcmp(buf, "abcd"), 0);
    SEC_EXPECT_EQ(CallVsnprintfHelper(buf, 4, static_cast<size_t>(-1), "hello"), -1);
    SEC_EXPECT_EQ(std::strcmp(buf, "hel"), 0);
    // _TRUNCATE when output fits returns printed char count.
    SEC_EXPECT_EQ(snprintf_s(buf, sizeof(buf), static_cast<size_t>(-1), "ok"), 2);
    SEC_EXPECT_EQ(std::strcmp(buf, "ok"), 0);

    // vsnprintf_s truncation with destMax > count.
    SEC_EXPECT_EQ(CallVsnprintfHelper(buf, sizeof(buf), 3, "hello"), -1);
    SEC_EXPECT_EQ(std::strcmp(buf, "hel"), 0);

    // Non-literal format strings must compile cleanly under -Wformat=2 -Werror
    // (matching legacy Huawei libboundscheck, as used by std/convert/native/string.c).
    char dynFmt[16];
    SEC_EXPECT_EQ(snprintf_s(dynFmt, sizeof(dynFmt), sizeof(dynFmt) - 1, "%%.%df", 2), 4);
    SEC_EXPECT_EQ(snprintf_s(buf, sizeof(buf), sizeof(buf) - 1, dynFmt, 3.25), 4);
    SEC_EXPECT_EQ(std::strcmp(buf, "3.25"), 0);
    const char* dynSprintfFmt = dynFmt;
    SEC_EXPECT_EQ(sprintf_s(buf, sizeof(buf), dynSprintfFmt, 1.5), 4);
    SEC_EXPECT_EQ(std::strcmp(buf, "1.50"), 0);

    // Invalid parameters.
    SEC_EXPECT_EQ(sprintf_s(nullptr, 8, "a"), -1);
    SEC_EXPECT_EQ(sprintf_s(buf, 0, "a"), -1);
    SEC_EXPECT_EQ(snprintf_s(buf, sizeof(buf), sizeof(buf) - 1, nullptr), -1);
    SEC_EXPECT_EQ(buf[0], '\0');
}

SEC_TEST(SecureC, StrtokAndSscanf)
{
    char text[] = ",,alpha,:beta;;gamma,";
    char* save = nullptr;
    char* t1 = strtok_s(text, ",:;", &save);
    SEC_EXPECT_TRUE(t1 != nullptr);
    SEC_EXPECT_EQ(std::strcmp(t1, "alpha"), 0);
    char* t2 = strtok_s(nullptr, ",:;", &save);
    SEC_EXPECT_TRUE(t2 != nullptr);
    SEC_EXPECT_EQ(std::strcmp(t2, "beta"), 0);
    char* t3 = strtok_s(nullptr, ",:;", &save);
    SEC_EXPECT_TRUE(t3 != nullptr);
    SEC_EXPECT_EQ(std::strcmp(t3, "gamma"), 0);
    SEC_EXPECT_TRUE(strtok_s(nullptr, ",:;", &save) == nullptr);
    SEC_EXPECT_TRUE(strtok_s(text, ",", nullptr) == nullptr);
    SEC_EXPECT_TRUE(strtok_s(text, nullptr, &save) == nullptr);

    // sscanf_s numeric parsing (matches process_impl_linux.c usage), including non-literal format.
    long bootTime = 0;
    SEC_EXPECT_EQ(sscanf_s("btime 1700000000\n", "btime %ld", &bootTime), 1);
    char dynScanFmt[16];
    SEC_EXPECT_EQ(strcpy_s(dynScanFmt, sizeof(dynScanFmt), "btime %ld"), EOK);
    long bootTime2 = 0;
    SEC_EXPECT_EQ(sscanf_s("btime 1700000001\n", dynScanFmt, &bootTime2), 1);
    SEC_EXPECT_EQ(bootTime2, 1700000001L);
    SEC_EXPECT_EQ(bootTime, 1700000000L);

    unsigned long long utime = 0;
    unsigned long long stime = 0;
    unsigned long long starttime = 0;
    const char* statTail = " S 1 2 3 4 5 6 7 8 9 10 111 222 13 14 15 16 17 18 333";
    SEC_EXPECT_EQ(
        sscanf_s(statTail, " %*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %llu %llu %*d %*d %*d %*d %*d %*d %llu",
                 &utime, &stime, &starttime),
        3);
    SEC_EXPECT_EQ(utime, 111ULL);
    SEC_EXPECT_EQ(stime, 222ULL);
    SEC_EXPECT_EQ(starttime, 333ULL);

    // Fail-closed on unsuppressed buffer specifiers (%s/%c/%[, %ms, %1$s) and NULL inputs.
    char dummy[8] = {};
    char* allocDummy = nullptr;
    SEC_EXPECT_EQ(sscanf_s(nullptr, "%ld", &bootTime), -1);
    SEC_EXPECT_EQ(sscanf_s("123", nullptr), -1);
    SEC_EXPECT_EQ(sscanf_s("abc", "%s", dummy), -1);
    SEC_EXPECT_EQ(sscanf_s("a", "%c", dummy), -1);
    SEC_EXPECT_EQ(sscanf_s("abc", "%[a-z]", dummy), -1);
    SEC_EXPECT_EQ(sscanf_s("abc", "%ms", &allocDummy), -1);
    SEC_EXPECT_EQ(sscanf_s("abc", "%1$s", dummy), -1);
}

#ifdef SECUREC_TEST_STANDALONE
int main()
{
    test_SecureC_MemcpyNormalAndEdgeCases();
    test_SecureC_MemmoveNormalOverlapAndErrors();
    test_SecureC_MemsetNormalAndErrors();
    test_SecureC_StrcpyStrncpyStrcatStrncat();
    test_SecureC_SprintfAndSnprintfSemantics();
    test_SecureC_StrtokAndSscanf();
    std::printf("SECUREC_STANDALONE_PASS tests=6\n");
    return 0;
}
#endif
