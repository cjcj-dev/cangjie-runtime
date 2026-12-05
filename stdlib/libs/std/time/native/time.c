/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

#include <stdint.h>
#include <stdlib.h>
#include <time.h>

typedef struct NativeClock {
    int64_t sec;
    int64_t nanosec;
} NativeClock;

extern NativeClock CJ_TIME_Now(void)
{
    struct timespec wallNow = {0, 0};
#if defined(__wasi__)
    if (clock_gettime(CLOCK_REALTIME, &wallNow) != 0) {
        return (NativeClock){0, -1};
    }
#else
    (void)clock_gettime(CLOCK_REALTIME, &wallNow);
#endif
    int64_t sec = wallNow.tv_sec;
    int64_t nanoSec = wallNow.tv_nsec;

    NativeClock ret = {sec, nanoSec};
    return ret;
}

extern NativeClock CJ_TIME_MonotonicNow(void)
{
    struct timespec monoNow = {0, 0};
#if defined(__wasi__)
    if (clock_gettime(CLOCK_MONOTONIC, &monoNow) != 0) {
        return (NativeClock){0, -1};
    }
#else
    (void)clock_gettime(CLOCK_MONOTONIC, &monoNow);
#endif
    int64_t sec = monoNow.tv_sec;
    int64_t nanoSec = monoNow.tv_nsec;

    NativeClock ret = {sec, nanoSec};
    return ret;
}

#if defined(CJ_TIME_WASM_JS)
/* The JS adapter provides clocks. Local time uses UTC and named zones can
 * load from caller-supplied TZif bytes via TimeZone.loadFromTZData.
 */
extern const char* CJ_TIME_GetEnvVariable(const char* name)
{
    (void)name;
    return NULL;
}

extern int64_t CJ_TIME_GetLocalTimeOffset(void)
{
    return 0;
}

extern char* CJ_TIME_GetLocalTimeZoneProperty(void)
{
    return NULL;
}

extern uint8_t* CJ_TIME_GetTzDataById(const char* id, int64_t* len)
{
    (void)id;
    *len = 0;
    return NULL;
}

extern const char* CJ_TIME_GetRealPath(const char* path)
{
    (void)path;
    return NULL;
}

extern int64_t CJ_TIME_GetFileSize(const char* path, int64_t pathLen)
{
    (void)path;
    (void)pathLen;
    return -1;
}

extern int64_t CJ_TIME_ReadAllBytesFromFile(const char* path, int64_t pathLen, char* buf, int64_t bufLen)
{
    (void)path;
    (void)pathLen;
    (void)buf;
    (void)bufLen;
    return -1;
}
#else
extern const char *CJ_TIME_GetEnvVariable(const char *name)
{
    return getenv(name);
}
#endif
