/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

#if defined(__wasi__)
#define _DEFAULT_SOURCE // getentropy under -std=c11
#endif
#include <stdint.h>
#if defined(__wasi__)
#include <errno.h>
#include <stddef.h>
#include <unistd.h>

// POSIX limits one getentropy request to 256 bytes.
#define ENTROPY_CHUNK 256

static int32_t FillEntropy(uint8_t* bytes, size_t size)
{
    while (size > 0) {
        size_t chunk = size < ENTROPY_CHUNK ? size : ENTROPY_CHUNK;
        if (getentropy(bytes, chunk) != 0) {
            return errno != 0 ? errno : EIO;
        }
        bytes += chunk;
        size -= chunk;
    }
    return 0;
}

int32_t CJ_RANDOM_GetSeed(uint64_t* seed)
{
    return FillEntropy((uint8_t*)seed, sizeof(*seed));
}
#else
#include <time.h>

#define NANOSECOND 1000000000

extern int64_t CJ_RANDOM_NanoNow(void)
{
    struct timespec nano = {0, 0};
    (void)clock_gettime(CLOCK_REALTIME, &nano);
    return (int64_t)(nano.tv_sec) * (int64_t)NANOSECOND + (int64_t)(nano.tv_nsec);
}
#endif
