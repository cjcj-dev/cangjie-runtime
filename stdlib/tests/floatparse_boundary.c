// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

// Link with std/convert/native/floatparse.c. The input has no trailing NUL.
#include <assert.h>
#include <stdint.h>
#include <string.h>

int32_t CJ_STRTOD_LEN(const uint8_t* ptr, size_t len, double* out);
int32_t CJ_STRTOF_LEN(const uint8_t* ptr, size_t len, float* out);

int main(void)
{
    uint8_t input[514];
    for (size_t len = 511; len <= 513; ++len) {
        memset(input, '0', sizeof(input));
        memcpy(input + len - 3, "1.5x", 4);
        double d = 0;
        float f = 0;
        assert(CJ_STRTOD_LEN(input, len, &d) == 1 && d == 1.5);
        assert(CJ_STRTOF_LEN(input, len, &f) == 1 && f == 1.5f);
        input[len - 1] = 'x';
        assert(CJ_STRTOD_LEN(input, len, &d) == 0 && d == 1.5);
        assert(CJ_STRTOF_LEN(input, len, &f) == 0 && f == 1.5f);
    }
    return 0;
}
