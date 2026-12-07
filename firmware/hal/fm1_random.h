/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stdint.h>
/* WL82 JL_RAND->R64L. The SDK crypto toolbox samples its low byte. */
static inline uint32_t fm1_random_word(void)
{
    return *(volatile uint32_t *)0x13b00u;
}
