/* SPDX-License-Identifier: GPL-3.0-only */
/* Host-only split of the firmware benchmark into training and held-out kits. */
#include <time.h>
#define main upstream_bench_main
#include "bench_host.c"
#undef main

int main(int argc, char **argv)
{
    int train = argc == 2 && !strcmp(argv[1], "train");
    for (uint32_t c = 1; c < BENCH_N; ++c) {
        if (train ? c >= BENCH_HEAVY : c < BENCH_PHYS) continue;
        char name[32];
        int32_t peak;
        bench_name(c, name);
        host_init_live();
        bench_setup(c);
        render_mix(0, 0, SECS(0.5));
        clock_t begin = clock();
        uint32_t hash = render_hash(SECS(2), &peak);
        double ms = (clock() - begin) * 1000.0 / CLOCKS_PER_SEC;
        if (peak <= 0) return 1;
        printf("%s %08x %d %.3f\n", name, hash, peak, ms);
    }
    return 0;
}
