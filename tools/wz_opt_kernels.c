/* SPDX-License-Identifier: GPL-3.0-only */
/* Include the release kernels through a generated probe header. A host
 * models the two pi32v2 instructions with their signed C equivalents. */
#include <stdint.h>
#ifdef HOST_TEST
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#if NATIVE
#define __PI32V2__ 1
static inline int64_t fm1_mul_s32(int32_t a, int32_t b) { return (int64_t)a * b; }
static inline int64_t fm1_mac_s32(int64_t c, int32_t a, int32_t b) { return c + (int64_t)a * b; }
#endif
#elif !NATIVE
#define DRUM_HOST 1
#endif
#define FELUCCA_HEADPHONE_AUDIO 1
#include "probe.h"

void modal(const px_modal_blk_t *b, px_modal_t *m, const int32_t *in, int32_t *out, uint32_t n)
{
    px_modal_modes(b, m, in, out, n);
}

__attribute__((noinline)) int32_t filter(int32_t a, int32_t b, int32_t s, int32_t v)
{
    return flt_sum(a, b, s, v);
}

/* WZ26 fx.c's panned mix product, comparing the current 32-bit expression
 * against an explicit wide multiply for |x| < 2^19 and 0 <= gain <= 4096. */
__attribute__((noinline)) int32_t pan(int32_t x, int32_t gain)
{
#if NATIVE
    return (int32_t)(fm1_mul_s32(x, gain) >> 12);
#else
    return (x * gain) >> 12;
#endif
}

#ifdef HOST_TEST
int main(int argc, char **argv)
{
    uint32_t seed = argc > 1 ? (uint32_t)strtoul(argv[1], NULL, 10) : 17099;
    uint32_t hash = 2166136261u;
    const int32_t edge[] = {-524287, -32768, -1, 0, 1, 32767, 524287};
    for (unsigned i = 0; i < sizeof edge / sizeof *edge; ++i)
        for (int32_t g = 0; g <= 4096; ++g)
            if (pan(edge[i], g) != (((int64_t)edge[i] * g) >> 12)) return 1;
    const int32_t half = 1 << 23;
    if (filter(1, 0, half - 1, 0) != 0 || filter(1, 0, half, 0) != 1 ||
        filter(1, 0, -half, 0) != 0 || filter(1, 0, -half - 1, 0) != -1 ||
        filter(INT32_MAX, INT32_MAX, INT32_MAX, -INT32_MAX) != 0 ||
        filter(INT32_MIN, INT32_MIN, INT32_MAX, -INT32_MAX) != 0) return 3;
    for (int i = 0; i < 100000; ++i) {
        int32_t a = (int32_t)px_rand(&seed) >> 5, b = (int32_t)px_rand(&seed) >> 5;
        int32_t s = (int32_t)px_rand(&seed) >> 6, v = (int32_t)px_rand(&seed) >> 6;
        int64_t acc = (int64_t)a * s + (int64_t)b * v + (1 << 23);
        if (filter(a, b, s, v) != (int32_t)(acc >> 24)) return 2;
    }
    clock_t begin = clock();
    for (int block = 0; block < 100000; ++block) {
        static px_modal_t state;
        static px_modal_blk_t params;
        int32_t in[32], out[32];
        if (!(block & 255)) {
            px_modal_block_q(&params, 12000000 + px_rand(&seed) % 90000000,
                             14000, 31000, 32000, 2000, 28000);
            /* Force both clamping edges and partial blocks. */
            state.s[0][0] = INT32_MAX;
            state.s[0][1] = INT32_MIN;
        }
        uint32_t n = block % 16 ? 32u : (px_rand(&seed) % 32u + 1u);
        for (uint32_t i = 0; i < n; ++i) in[i] = (int32_t)px_rand(&seed) >> 11;
        modal(&params, &state, in, out, n);
        for (uint32_t i = 0; i < n; ++i) hash = (hash ^ (uint32_t)out[i]) * 16777619u;
    }
    printf("%08x %.3f\n", hash, (clock() - begin) * 1000000.0 / CLOCKS_PER_SEC / 100000);
    return 0;
}
#endif
