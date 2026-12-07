/* SPDX-License-Identifier: GPL-3.0-only */
static unsigned random_sample;
#define WZ_PAIR_RANDOM() (++random_sample * 37u)
#include "../session_device.c"

void panel_restore(void) { btp.on = 0; bt_page_on(); }
void panel_commit(void) { core_wifi_paired(); bt_st_poll(); }

#ifdef WZ_LAYER_BENCH
#include <time.h>
/* Reset outside the timed interval. -1 = idle, 0 = K808, 1..3 = new patches. */
void layer_bench_hit(int patch)
{
    host_init_live();
    if (patch < 0) return;
    unsigned first = preset_first_of(patch ? DM_LAYER : DM_K808);
    if (preset_load(&trk[0], first + (patch ? patch - 1 : 0)) < 0) abort();
    drum_hit(&trk[0], 110);
}

double layer_bench_render(int32_t *pcm)
{
    struct timespec start, end;
    clock_gettime(CLOCK_MONOTONIC, &start);
    for (unsigned i = 0; i < 256; i += CTL) mix_block(pcm + 2*i, CTL);
    clock_gettime(CLOCK_MONOTONIC, &end);
    return (end.tv_sec-start.tv_sec)*1e6 + (end.tv_nsec-start.tv_nsec)/1e3;
}
#endif
