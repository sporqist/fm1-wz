/* SPDX-License-Identifier: GPL-3.0-only */
#define _POSIX_C_SOURCE 200809L
#include <time.h>
#include "drum_host.h"

#define CASE_MODAL_1_5 BENCH_N
#define CASE_FILTER_MODULATED (BENCH_N + 1u)
#define CASE_COUNT (BENCH_N + 2u)

static void start(unsigned c)
{
    host_init_live();
    if (c == CASE_MODAL_1_5) {
        bench_heavy(0, BH_FILTER);
        for (unsigned i = 0; i < NTRK; i++) {
            track_t *t = &trk[i];
            t->p[P_RMODEL] = i == 0u || i == 4u ? RS_MODAL : RS_OFF;
            t->p[P_RTUNE] = i == 0u ? 32 : 41;
            t->p[P_RDECAY] = 110;
            t->p[P_RMIX] = 85;
        }
        transport_req = 1;
    } else if (c == CASE_FILTER_MODULATED) {
        bench_heavy(0, BH_FILTER);
        for (unsigned i = 0; i < NTRK; i++) {
            trk[i].p[P_FTYPE] = FT_LP + i % 4u;
            trk[i].p[P_FCUT] = 13 + 13 * i;
            trk[i].p[P_FRESO] = 127 - 11 * i;
            trk[i].p[P_FENV] = i & 1u ? -45 : 55;
        }
        transport_req = 1;
    } else {
        bench_setup(c);
    }
}

static uint64_t nanos(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t))
        abort();
    return (uint64_t)t.tv_sec * 1000000000u + t.tv_nsec;
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "pcm")) {
        int32_t block[2 * CTL];
        for (unsigned c = 0; c < CASE_COUNT; c++) {
            start(c);
            for (unsigned i = 0; i < FS / CTL; i++) {
                mix_block(block, CTL);
                if (fwrite(block, sizeof block, 1, stdout) != 1)
                    return 1;
            }
        }
        return fflush(stdout) != 0;
    }
    if (argc != 2 || strcmp(argv[1], "measure"))
        return 2;
    const unsigned cases[] = {0, BENCH_MODELS + 2 * DM_SMPL, BENCH_HEAVY - 1, BENCH_HEAVY,
                              BENCH_PHYS, BENCH_MORE, CASE_MODAL_1_5, CASE_FILTER_MODULATED};
    const unsigned frames = (4u * FS / CTL) * CTL;
    for (unsigned j = 0; j < sizeof cases / sizeof cases[0]; j++) {
        unsigned c = cases[j];
        char name[32];
        if (c == CASE_MODAL_1_5)
            strcpy(name, "two-modal-tracks+filters");
        else if (c == CASE_FILTER_MODULATED)
            strcpy(name, "heavy+all-filter-types");
        else
            bench_name(c, name);
        for (unsigned trial = 0; trial < 5; trial++) {
            start(c);
            render_mix(0, 0, FS / 2u / CTL * CTL);
            uint64_t before = nanos();
            render_mix(0, 0, frames);
            printf("%s %.3f\n", name, (double)(nanos() - before) / frames);
        }
    }
    return 0;
}
