/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

#include <stdint.h>
#if defined(__wasi__)
#include <wasi/api.h>

int32_t CJ_RANDOM_GetSeed(uint64_t* seed)
{
    return __wasi_random_get((uint8_t*)seed, sizeof(*seed));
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
