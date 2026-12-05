/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

#include "env_wasm.h"

#include <stddef.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { return __LINE__; } } while (0)

static int has_value(const char* name, const char* expected)
{
    const char* value = NULL;
    return CJ_ENV_GetEnv(name, &value) == 0 && value != NULL && strcmp(value, expected) == 0;
}

static int is_missing(const char* name)
{
    const char* value = "untouched";
    return CJ_ENV_GetEnv(name, &value) == 0 && value == NULL;
}

static int has_entry(const char* const* entries, const char* needle)
{
    while (*entries != NULL) {
        if (strcmp(*entries++, needle) == 0) {
            return 1;
        }
    }
    return 0;
}

int env_initial(void)
{
    const char* const* entries = NULL;
    CHECK(has_value("START", "first"));
    CHECK(has_value("START_LONGER", "prefix"));
    CHECK(has_value("EMPTY", ""));
    CHECK(has_value("EQUALS", "a=b=c"));
    CHECK(CJ_ENV_GetAllEnv(&entries) == 0);
    CHECK(has_entry(entries, "START=first"));
    CHECK(has_entry(entries, "START_LONGER=prefix"));
    CHECK(has_entry(entries, "EMPTY="));
    CHECK(has_entry(entries, "EQUALS=a=b=c"));
    return 0;
}

int env_empty(void)
{
    const char* const* entries = NULL;
    CHECK(CJ_ENV_GetAllEnv(&entries) == 0);
    CHECK(*entries == NULL);
    CHECK(is_missing("START"));
    CHECK(CJ_ENV_SetEnv("START", "inserted", 0) == 0);
    CHECK(has_value("START", "inserted"));
    return 0;
}

int env_invalid(void)
{
    CHECK(is_missing("NOT_PRESENT"));
    CHECK(is_missing(""));
    CHECK(is_missing("START="));
    CHECK(CJ_ENV_SetEnv("", "ignored", 1) != 0);
    CHECK(CJ_ENV_SetEnv("A=B", "ignored", 1) != 0);
    CHECK(CJ_ENV_RemoveEnv("") != 0);
    CHECK(CJ_ENV_RemoveEnv("A=B") != 0);
    CHECK(CJ_ENV_RemoveEnv("NOT_PRESENT") == 0);
    CHECK(has_value("START", "first"));
    return 0;
}

int env_overwrite(void)
{
    CHECK(CJ_ENV_SetEnv("START", "preserve original", 0) == 0);
    CHECK(has_value("START", "first"));
    CHECK(CJ_ENV_SetEnv("START", "replacement", 1) == 0);
    CHECK(has_value("START", "replacement"));
    CHECK(CJ_ENV_SetEnv("SET_EMPTY", "", 1) == 0);
    CHECK(has_value("SET_EMPTY", ""));
    return 0;
}

int env_remove(void)
{
    const char* const* entries = NULL;
    CHECK(CJ_ENV_RemoveEnv("START") == 0);
    CHECK(is_missing("START")); /* red control */
    CHECK(has_value("START_LONGER", "prefix"));
    CHECK(CJ_ENV_GetAllEnv(&entries) == 0);
    CHECK(!has_entry(entries, "START=first"));
    CHECK(has_entry(entries, "EMPTY="));
    return 0;
}

int env_boundaries(void)
{
    char key[256];
    static char value[65537];
    for (size_t i = 0; i < sizeof(key) - 1; ++i) {
        key[i] = 'k';
    }
    key[sizeof(key) - 1] = '\0';
    for (size_t i = 0; i < sizeof(value) - 1; ++i) {
        value[i] = 'v';
    }
    value[sizeof(value) - 1] = '\0';
    CHECK(CJ_ENV_SetEnv(key, value, 1) == 0);
    CHECK(has_value(key, value));
    key[sizeof(key) - 2] = '\0';
    CHECK(is_missing(key));

    for (unsigned i = 0; i < 64; ++i) {
        char num[] = "entry00";
        num[5] += (char)(i / 10);
        num[6] += (char)(i % 10);
        CHECK(CJ_ENV_SetEnv(num, "growing", 1) == 0);
    }
    const char* const* entries = NULL;
    CHECK(CJ_ENV_GetAllEnv(&entries) == 0);
    CHECK(has_entry(entries, "entry00=growing"));
    CHECK(has_entry(entries, "entry63=growing"));
    CHECK(has_value("START", "first"));
    return 0;
}

int env_host_error(void)
{
    const char* const* entries = NULL;
    CHECK(CJ_ENV_GetAllEnv(&entries) != 0);
    CHECK(entries == NULL);
    CHECK(has_value("START", "first"));
    return 0;
}
