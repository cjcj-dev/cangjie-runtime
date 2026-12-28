// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

// Run with clang -std=c11 checked_buffer.c -o checked_buffer && ./checked_buffer
#include <assert.h>
#include "../libs/std/checked_buffer.h"

static void TestCopy(void)
{
    char buf[8] = "abcdefg";
    assert(CJStdCopy(buf, 4, buf + 4, 4));
    assert(memcmp(buf, "efg\0efg", 8) == 0);
    assert(CJStdCopy(buf, sizeof(buf), buf, sizeof(buf)));
    assert(CJStdCopy(buf, sizeof(buf), buf + 1, 0));
    assert(!CJStdCopy(NULL, 4, buf, 1));
    assert(!CJStdCopy(buf, 0, "a", 1));
    assert(!CJStdCopy(buf, (size_t)INT32_MAX + 1, "a", 1));
    assert(memcmp(buf, "efg\0efg", 8) == 0);

    assert(!CJStdCopy(buf, 4, "12345", 5));
    assert(memcmp(buf, "\0\0\0\0efg", 8) == 0);
    assert(!CJStdCopy(buf + 4, 4, NULL, 1));
    assert(memcmp(buf, (char[8]){0}, 8) == 0);

    memcpy(buf, "abcdefg", 8);
    assert(!CJStdCopy(buf + 1, 4, buf, 4));
    assert(memcmp(buf, "a\0\0\0\0fg", 8) == 0);
    assert(!CJStdCopy(buf, 4, buf + 1, 4));
    assert(memcmp(buf, "\0\0\0\0\0fg", 8) == 0);
}

static void TestFormat(void)
{
    char buf[5] = "abcd";
    assert(CJStdFormat(NULL, 4, "%d", 1) == -1);
    assert(CJStdFormat(buf, 0, "%d", 1) == -1);
    assert(CJStdFormat(buf, SIZE_MAX, "%d", 1) == -1);
    assert(strcmp(buf, "abcd") == 0);
    assert(CJStdFormat(buf, sizeof(buf), NULL) == -1 && buf[0] == '\0');
    assert(CJStdFormat(buf, sizeof(buf), "%.*f", 2, 1.25) == 4);
    assert(strcmp(buf, "1.25") == 0);
    assert(CJStdFormat(buf, 3, "%d", 123) == -1);
    assert(memcmp(buf, "12\0" "5", 5) == 0);
    assert(CJStdFormat(buf, 1, "%s", "a") == -1 && buf[0] == '\0');
}

int main(void)
{
    TestCopy();
    TestFormat();
    return 0;
}
