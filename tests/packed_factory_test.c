/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include "drum_host.h"

/* A second, original copy of the factory header is the independent oracle. */
#define SMP_DATA original_data
#define SMP_ZONES original_zones
#define SMP_SETS original_sets
#define SMP_SET_NAMES original_names
#include "../build/gen/felucca_samples.h"
#undef SMP_DATA
#undef SMP_ZONES

int main(void)
{
    size_t visited = 0;
    for (unsigned z = 0; z < sizeof original_zones / sizeof original_zones[0]; z++) {
        const smp_zone_t *ref = &original_zones[z];
        const smp_zone_t *packed = &SMP_ZONES[z];
        assert(!memcmp(&ref->n, &packed->n, sizeof *ref - sizeof ref->off));
        const uint8_t *want = original_data + ref->off;
        SMP_READER(d, SMP_DATA + packed->off);
        unsigned len = (ref->n + 1) / 2;
        for (unsigned i = 0; i < len; i++) {
            assert(smp_byte(d, i) == want[i]);
            assert(smp_byte(d, len-i-1) == want[len-i-1]);
            unsigned jump = i * 277u % len;
            assert(smp_byte(d, jump) == want[jump]);
        }
        visited += len;
    }
    printf("Factory sample bytes matched forward, backward and interleaved seeks across all %zu zone bytes.\n", visited);
    return 0;
}
