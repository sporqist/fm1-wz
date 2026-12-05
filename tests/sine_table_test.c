/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "felucca_tables.h"
#include "../firmware/src/dsp.c"

int main(void)
{
    int32_t reference[1024];
    for (unsigned i = 0; i < 1024; i++)
        reference[i] = lround(32767 * sin(2 * acos(-1.0) * i / 1024));
    assert(sizeof SINE == sizeof sine_ram);
    dsp_lut_init();
    for (unsigned i = 0; i < 1024; i++) {
        int32_t a = reference[i], delta = reference[(i + 1) % 1024] - a;
        for (int32_t fraction = 0; fraction < 32768; fraction++) {
            uint32_t phase = i << 22 | (uint32_t)fraction << 7;
            assert(sine_i(phase) == a + ((delta * fraction) >> 15));
            assert((sine_interpolated(phase) >> 11) == a * 16 + ((delta * fraction) >> 11));
        }
    }
    puts("Q15 and Q19 sine matched the full table at all 33554432 interpolated phases.");
    return 0;
}
