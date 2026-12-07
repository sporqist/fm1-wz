/* SPDX-License-Identifier: GPL-3.0-only */
/* Exercise the actual input, UI, LCD stream and mixer on the host. */
#define main mixer_functional_test
#include "wz_mixer_test.c"
#undef main
#include <time.h>

enum { N = 128 };
static uint16_t actual[240 * 240];
static unsigned cost[N], elapsed[N], frames, checksum;
static double us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t);
    return t.tv_sec * 1e6 + t.tv_nsec * 0.001;
}
static int order(const void *a, const void *b)
{
    return (*(unsigned *)a > *(unsigned *)b) - (*(unsigned *)a < *(unsigned *)b);
}
static int baseline;
static void stats(const char *name, unsigned budget)
{
    assert(frames == N);
    qsort(cost, N, sizeof *cost, order);
    qsort(elapsed, N, sizeof *elapsed, order);
    printf("%-15s %08x  LCD bytes %5u %5u %5u  CPU us %4u %4u %4u\n", name, checksum,
           cost[N/2], cost[121], cost[N-1], elapsed[N/2], elapsed[121], elapsed[N-1]);
    if (!baseline && budget) assert(cost[121] <= budget);
    frames = checksum = 0;
}
static void checked_draw(int encoder, int turn_by)
{
    fm1_ms += 17;
    host_wins = host_fill_px = host_blit_px = 0;
    double start = us();
    if (turn_by) device_turn(encoder, turn_by);
    typeof(desk) d = desk;
    master_meter_t m = master_meter;
    int32_t p[8];
    for (int i = 0; i < 8; ++i) p[i] = trk[i].peak;
    ui_draw();
    elapsed[frames] = (unsigned)(us() - start);
    cost[frames++] = 2u * (host_blit_px + host_fill_px) + 11u * host_wins;
    memcpy(actual, fb, sizeof actual);
    checksum = bt_hash(checksum, actual, sizeof actual);
    /* Rewind the consumable peaks and holds before the full render. */
    desk = d;
    master_meter = m;
    for (int i = 0; i < 8; ++i) trk[i].peak = p[i];
    --ui.frame;
    ui.force = 1;
    ui_draw();
    for (unsigned i = 0; i < 240u * 240u; ++i)
        if (actual[i] != fb[i]) {
            fprintf(stderr,"draw %u route %u sound %u x%u y%u %04x != %04x\n",
                    frames, wz_route, so.open, i%240u, i/240u, actual[i], fb[i]);
            abort();
        }
}
int main(int argc, char **argv)
{
    setbuf(stdout, NULL);
    baseline = argc > 1 && !strcmp(argv[1], "--baseline");
    device_init(0, 0);
    theme_set(THEME_TAG | (argc > 2 ? 0u : THEME_NEON));
    wz_dim = argc > 2 ? 2 : 0;
    open_page(MI_MIXER);
    show();
    for (int i = 0; i < N; ++i) {
        master_meter.l = i * 577 % 30001;
        master_meter.r = i * 997 % 31111;
        master_meter.reduction = i * 631 % 25000;
        for (int j = 0; j < 8; ++j) trk[j].peak = (i*9841 + 971*j) % 33000;
        checked_draw(0,0);
    }
    stats("eight VUs", 10000);
    for (int i = 0; i < N; ++i) checked_draw(i & 1 ? EN_K1 : EN_K2, i & 8 ? -3 : 3);
    stats("level/pan", 7000);
    for (int i = 0; i < N; ++i) checked_draw(EN_SELECT, i & 4 ? -2 : 2);
    stats("mixer cursor", 22000);
    device_button(B_OCTDN);
    open_page(MI_DISPLAY);
    show();
    for (int i = 0; i < N; ++i) checked_draw(EN_SELECT, i & 2 ? -1 : 1);
    stats("list cursor", 17000);
    device_button(B_OCTDN);
    ui.menu = 0;
    home_tracks();
    wz_sound_open(0);
    show();
    for (int i = 0; i < N; ++i) {
        checked_draw(EN_PRESET, i & 8 ? -3 : 3);
        assert(so.open);
        ws_frame();
    }
    stats("sound cursor", 24000);
    for (int i = 0; i < N; ++i) checked_draw(EN_K2, i & 4 ? -1 : 1);
    stats("sound banks", 25000);
    so_close();
    host_init_live();
    int32_t pcm[512];
    for (int j = 0; j < 8; ++j) {
        unsigned id = preset_first_of(j ? DM_K808 : DM_LAYER);
        assert(preset_load(&trk[j], id) >= 0);
    }
    for (int i = 0; i < N; ++i) {
        if (!(i % 8)) for (int j = 0; j < 8; ++j) drum_hit(&trk[j], 110);
        double start = us();
        for (unsigned k = 0; k < 256; k += CTL) mix_block(pcm + 2*k, CTL);
        elapsed[frames++] = (unsigned)(us() - start);
        checksum = bt_hash(checksum, pcm, sizeof pcm);
    }
    memset(cost, 0, sizeof cost);
    stats("LAYER + 7 K808", 0);
    /* Overlap bursty input and actual DSP work. The display test above
     * checks warm steady-state cost. Here we include holds and clipping. */
    ui.menu = 0;
    open_page(MI_MIXER);
    show();
    for (int i = 0; i < N; ++i) {
        if (!(i % 8)) for (int j = 0; j < 8; ++j) drum_hit(&trk[j], 110);
        for (unsigned k = 0; k < 768; k += CTL) mix_block(pcm + 2*(k % 256), CTL);
        if (!(i % 31)) master_meter.l = TANH_Q15[256];
        if (!(i % 17)) trk[(i / 17) % 8].peak = 49000;
        if (!(i % 13)) trk[(i / 13) % 8].p[P_MUTE] ^= 1;
        checked_draw(i & 1 ? EN_K1 : EN_K2, i & 4 ? -4 : 4);
    }
    stats("busy desk", 20000);
    return 0;
}
