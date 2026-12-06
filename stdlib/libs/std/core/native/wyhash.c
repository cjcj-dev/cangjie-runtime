/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */


#include <stdint.h>

// String hashes pack the first byte into the most significant bits.
// A fixed-size memcpy permits a wide load even when a slice is unaligned.
static inline uint32_t Read4(const uint8_t* data)
{
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    uint32_t word;
    __builtin_memcpy(&word, data, sizeof(word));
    return __builtin_bswap32(word);
#elif defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    uint32_t word;
    __builtin_memcpy(&word, data, sizeof(word));
    return word;
#else
    return ((uint32_t)data[0] << 24) | ((uint32_t)data[1] << 16) |
        ((uint32_t)data[2] << 8) | (uint32_t)data[3];
#endif
}

static inline uint64_t Read8(const uint8_t* data)
{
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    uint64_t word;
    __builtin_memcpy(&word, data, sizeof(word));
    return __builtin_bswap64(word);
#elif defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    uint64_t word;
    __builtin_memcpy(&word, data, sizeof(word));
    return word;
#else
    return ((uint64_t)Read4(data) << 32) | Read4(data + 4);
#endif
}

static inline uint64_t Mix(uint64_t a, uint64_t b)
{
#if defined(__SIZEOF_INT128__) && !defined(__wasm__)
    __uint128_t product = (__uint128_t)a * b;
    return (uint64_t)product ^ (uint64_t)(product >> 64);
#else
    uint64_t ah = a >> 32;
    uint64_t bh = b >> 32;
    uint64_t al = (uint32_t)a;
    uint64_t bl = (uint32_t)b;
    uint64_t middle0 = ah * bl;
    uint64_t middle1 = al * bh;
    uint64_t low = al * bl;
    uint64_t partial = low + (middle0 << 32);
    uint64_t carry = partial < low;
    low = partial + (middle1 << 32);
    carry += low < partial;
    uint64_t high = ah * bh + (middle0 >> 32) + (middle1 >> 32) + carry;
    return low ^ high;
#endif
}

// The caller pins the array for the duration of this call and supplies at least four bytes.
extern uint64_t CJ_CORE_Wyhash(const uint8_t* data, int64_t size, uint64_t seed, uint64_t secret0, uint64_t secret1)
{
    const uint64_t secret2 = UINT64_C(0x8ebc6af09c88c6e3);
    const uint64_t secret3 = UINT64_C(0x589965cc75374cc3);
    const uint8_t* end = data + size;
    uint64_t a;
    uint64_t b;

    if (size < 8) {
        a = Read4(data);
        b = size == 4 ? a : Read4(end - 4);
    } else {
        int64_t remaining = size;
        if (remaining > 48) {
            uint64_t seed1 = seed;
            uint64_t seed2 = seed;
            do {
                seed = Mix(Read8(data) ^ secret1, Read8(data + 8) ^ seed);
                seed1 = Mix(Read8(data + 16) ^ secret2, Read8(data + 24) ^ seed1);
                seed2 = Mix(Read8(data + 32) ^ secret3, Read8(data + 40) ^ seed2);
                data += 48;
                remaining -= 48;
            } while (remaining > 48);
            seed ^= seed1 ^ seed2;
        }
        while (remaining > 16) {
            seed = Mix(Read8(data) ^ secret1, Read8(data + 8) ^ seed);
            data += 16;
            remaining -= 16;
        }
        a = Read8(size <= 16 ? data : end - 16);
        b = Read8(end - 8);
    }
    return Mix(a ^ secret1 ^ secret0 ^ (uint64_t)size, b ^ seed ^ secret1);
}
