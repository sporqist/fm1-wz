/* SPDX-License-Identifier: GPL-3.0-only */
/* Research probe for the Random123 Philox2x32-10 algorithm.
 * The accompanying research note gives the paper and upstream test vectors.
 * Compile with -DFM1_SEED_HOST to run the known-answer and replay checks.
 */
#include <stdint.h>

typedef struct {
    uint32_t first;
    uint32_t second;
} seed_pair_t;

seed_pair_t event_seed(uint32_t occurrence, uint32_t lane, uint32_t project_seed)
{
    seed_pair_t words = {occurrence, lane};
    for (unsigned round = 0; round < 10; ++round) {
        uint64_t product = (uint64_t)words.first * UINT32_C(0xd256d193);
        words.first = (uint32_t)(product >> 32) ^ words.second ^ project_seed;
        words.second = (uint32_t)product;
        project_seed += UINT32_C(0x9e3779b9);
    }
    return words;
}

#ifdef FM1_SEED_HOST
#include <stdio.h>
#include <string.h>

static int vectors_match(void)
{
    const uint32_t vectors[][5] = {
        {0, 0, 0, UINT32_C(0xff1dae59), UINT32_C(0x6cd10df2)},
        {UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_C(0x2c3f628b), UINT32_C(0xab4fd7ad)},
        {UINT32_C(0x243f6a88), UINT32_C(0x85a308d3), UINT32_C(0x13198a2e),
         UINT32_C(0xdd7ce038), UINT32_C(0xf62a4c12)}
    };
    for (unsigned n = 0; n < sizeof vectors / sizeof vectors[0]; n++) {
        const uint32_t *v = vectors[n];
        seed_pair_t result = event_seed(v[0], v[1], v[2]);
        if (result.first != v[3] || result.second != v[4])
            return 0;
    }
    return 1;
}

/* Proxy for a struck voice's noise source. The probe checks the excitation,
 * independent of the mixer, existing feedback tails and voice allocation. */
static void noise_burst(uint32_t seed, uint32_t out[32])
{
    uint32_t x = seed ? seed : 1;
    for (unsigned i = 0; i < 32; ++i) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        out[i] = x;
    }
}

int main(void)
{
    const uint32_t project_seed = UINT32_C(0x587a610a);
    const uint32_t snare_lane = 0x0201;
    const unsigned count = 64;
    uint32_t reference[64][32], burst[32];
    if (!vectors_match())
        return 1;
    for (unsigned id = 0; id < count; ++id)
        noise_burst(event_seed(id, snare_lane, project_seed).first, reference[id]);
    for (unsigned n = 0; n < count; ++n) {
        unsigned id = (n * 17u + 31u) % count;
        /* Interleave another stream, then revisit the same snare occurrence. */
        noise_burst(event_seed(id, snare_lane + 1u, project_seed).first, burst);
        if (!memcmp(burst, reference[id], sizeof burst))
            return 2;
        noise_burst(event_seed(id, snare_lane, project_seed).first, burst);
        if (memcmp(burst, reference[id], sizeof burst))
            return 3;
    }
    puts("3 published vectors and 64 reordered 32-word excitation bursts matched.");
    return 0;
}
#endif
