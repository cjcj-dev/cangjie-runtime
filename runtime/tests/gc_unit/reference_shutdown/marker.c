// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
#include <stdio.h>
#include <time.h>

void shutdownMarker(void)
{
    struct timespec stamp;
    if (clock_gettime(CLOCK_MONOTONIC, &stamp) == 0) {
        fprintf(stderr, "MAIN_RETURN_NS %lld\n", (long long)stamp.tv_sec * 1000000000 + stamp.tv_nsec);
    }
}
