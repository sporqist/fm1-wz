/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stdint.h>

/* The pi32v2 signed 32-bit multiply and multiply-accumulate write one 64-bit register pair. */
static inline __attribute__((always_inline)) int64_t fm1_mul_s32(int32_t a, int32_t b)
{
    int64_t product;
    __asm__("%0 = %1 * %2 (s)" : "=r"(product) : "r"(a), "r"(b));
    return product;
}

static inline __attribute__((always_inline)) int64_t fm1_mac_s32(int64_t accumulator, int32_t a, int32_t b)
{
    __asm__("%0 += %1 * %2 (s)" : "+r"(accumulator) : "r"(a), "r"(b));
    return accumulator;
}
