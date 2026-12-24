/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

#include "env_wasm.h"
#include <stddef.h>

#if defined(__wasi__)
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wasi/api.h>
#else
/* wasm32-js can compile this file without libc headers. The guest links the
 * allocator and byte operations, and the adapter supplies the invocation imports.
 */
extern void* malloc(size_t size);
extern void* realloc(void* ptr, size_t size);
extern void free(void* ptr);
extern _Noreturn void exit(int status);
extern void* memcpy(void* dest, const void* src, size_t size);
extern void* memchr(const void* ptr, int byte, size_t size);
extern size_t strlen(const char* str);
extern int memcmp(const void* left, const void* right, size_t size);
extern char* strchr(const char* str, int byte);

#define CJ_WASM_IMPORT(name) __attribute__((import_module("wasi_snapshot_preview1"), import_name(name)))
CJ_WASM_IMPORT("environ_sizes_get")
extern uint16_t __wasi_environ_sizes_get(size_t* count, size_t* size);
CJ_WASM_IMPORT("environ_get")
extern uint16_t __wasi_environ_get(uint8_t** entries, uint8_t* bytes);
#endif

static char** entries;
static size_t count;
static size_t capacity;

static int32_t InitEnvironment(void)
{
    if (entries != NULL) {
        return 0;
    }

    size_t hostCount = 0;
    size_t hostSize = 0;
    if (__wasi_environ_sizes_get(&hostCount, &hostSize) != 0 ||
        hostCount >= SIZE_MAX / sizeof(char*) || hostCount > hostSize) {
        return -1;
    }

    char** table = malloc((hostCount + 1) * sizeof(*table));
    if (table == NULL) {
        return -1;
    }

    if (hostCount != 0) {
        uint8_t* bytes = malloc(hostSize);
        if (bytes == NULL) {
            free(table);
            return -1;
        }
        for (size_t i = 0; i < hostCount; ++i) {
            table[i] = NULL;
        }
        if (__wasi_environ_get((uint8_t**)table, bytes) != 0) {
            free(bytes);
            free(table);
            return -1;
        }

        size_t copied = 0;
        for (; copied < hostCount; ++copied) {
            uintptr_t offset = (uintptr_t)table[copied] - (uintptr_t)bytes;
            if (offset >= hostSize) {
                break;
            }
            const char* start = (const char*)bytes + offset;
            const char* end = memchr(start, '\0', hostSize - offset);
            if (end == NULL) {
                break;
            }
            size_t length = (size_t)(end - start) + 1;
            char* entry = malloc(length);
            if (entry == NULL) {
                break;
            }
            memcpy(entry, start, length);
            table[copied] = entry;
        }
        free(bytes);
        if (copied != hostCount) {
            for (size_t i = 0; i < copied; ++i) {
                free(table[i]);
            }
            free(table);
            return -1;
        }
    }

    table[hostCount] = NULL;
    capacity = hostCount + 1;
    count = hostCount;
    entries = table;
    return 0;
}

static int ValidName(const char* name)
{
    return name != NULL && name[0] != '\0' && strchr(name, '=') == NULL;
}

static const char* EntryValue(const char* entry, const char* name, size_t length)
{
    const char* separator = strchr(entry, '=');
    if (separator != NULL && (size_t)(separator - entry) == length &&
        memcmp(entry, name, length) == 0) {
        return separator + 1;
    }
    return NULL;
}

int32_t CJ_ENV_GetEnv(const char* name, const char** value)
{
    *value = NULL;
    if (!ValidName(name)) {
        return 0;
    }
    if (InitEnvironment() != 0) {
        return -1;
    }

    size_t length = strlen(name);
    for (size_t i = 0; i < count; ++i) {
        *value = EntryValue(entries[i], name, length);
        if (*value != NULL) {
            break;
        }
    }
    return 0;
}

int32_t CJ_ENV_SetEnv(const char* name, const char* value, int32_t overwrite)
{
    if (!ValidName(name) || value == NULL || InitEnvironment() != 0) {
        return -1;
    }

    size_t nameLength = strlen(name);
    size_t index = 0;
    while (index < count && EntryValue(entries[index], name, nameLength) == NULL) {
        ++index;
    }
    if (index < count && !overwrite) {
        return 0;
    }

    size_t valueLength = strlen(value);
    if (nameLength > SIZE_MAX - 2 || valueLength > SIZE_MAX - nameLength - 2) {
        return -1;
    }
    char* entry = malloc(nameLength + valueLength + 2);
    if (entry == NULL) {
        return -1;
    }
    memcpy(entry, name, nameLength);
    entry[nameLength] = '=';
    memcpy(entry + nameLength + 1, value, valueLength + 1);

    if (index == count) {
        if (count == capacity - 1) {
            size_t limit = SIZE_MAX / sizeof(*entries);
            size_t next = capacity > limit / 2 ? limit : capacity * 2;
            char** grown = capacity == limit ? NULL : realloc(entries, next * sizeof(*entries));
            if (grown == NULL) {
                free(entry);
                return -1;
            }
            entries = grown;
            capacity = next;
        }
        entries[++count] = NULL;
    } else {
        free(entries[index]);
    }
    entries[index] = entry;
    return 0;
}

int32_t CJ_ENV_RemoveEnv(const char* name)
{
    if (!ValidName(name) || InitEnvironment() != 0) {
        return -1;
    }

    size_t length = strlen(name);
    size_t kept = 0;
    for (size_t i = 0; i < count; ++i) {
        if (EntryValue(entries[i], name, length) != NULL) {
            free(entries[i]);
        } else {
            entries[kept++] = entries[i];
        }
    }
    count = kept;
    entries[count] = NULL;
    return 0;
}

int32_t CJ_ENV_GetAllEnv(const char* const** values)
{
    *values = NULL;
    if (InitEnvironment() != 0) {
        return -1;
    }
    *values = (const char* const*)entries;
    return 0;
}

#if defined(__wasi__)
char* CJ_ENV_GetCwd(void)
{
    size_t cap = 256;
    for (;;) {
        char* buf = malloc(cap);
        if (buf == NULL) {
            return NULL;
        }
        if (getcwd(buf, cap) != NULL) {
            return buf;
        }
        int err = errno;
        free(buf);
        if (err != ERANGE || cap > SIZE_MAX / 2) {
            return NULL;
        }
        cap *= 2;
    }
}
#endif

_Noreturn void CJ_ENV_Exit(int32_t status)
{
    exit(status);
}
