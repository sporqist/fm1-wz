/* SPDX-License-Identifier: GPL-3.0-only */
static unsigned random_sample;
#define WZ_PAIR_RANDOM() (++random_sample * 37u)
#include "../session_device.c"

void panel_restore(void) { btp.on = 0; bt_page_on(); }
void panel_commit(void) { core_wifi_paired(); bt_st_poll(); }

/* Guided pairing probes (tests/wifi/guided.py). Choices go through wz_input. */
void device_open_session(void) { wz_open(MI_SESSION); }
int device_session_choose(unsigned action)
{
    uint8_t rows[14];
    unsigned n = wz_actions_for(rows);
    for (unsigned i = 0; i < n; ++i)
        if (rows[i] == action) {
            wz_sel = (uint8_t)i;
            device_button(B_OCTUP);
            return 1;
        }
    return 0;
}
int device_route(void) { return ui.menu == 3 ? wz_route : -1; }
int device_guided(void) { return pair_guided; }
int device_guide_fail(void) { return guide.fail; }
int device_radio_want(void) { return btp.on && bs.want; }
void device_service(void) { bt_service(); }
void device_draw(void) { ui_draw(); }
void device_nickname(unsigned n) { wz_pref.name = (uint8_t)n; }
int device_speaker(void) { return speaker_mode(); }
void device_set_speaker(int mode) { speaker_set_mode(mode); }
int device_menu(void) { return ui.menu; }
/* Both players approved: the radio handed over the bond (pair.py). */
void device_session_approved(const uint8_t code[8])
{
    guide_stop();
    memcpy(pair_code, code, 8);
    pair_guided = 2;
    guide.at = fm1_ms;
}
int device_session_bond(uint8_t out[8])
{
    memcpy(out, wifi_bond.code, 8);
    return !!memcmp(wifi_bond.code, (uint8_t[8]){0}, 8);
}
/* 0 title, 1 status, 2 and 3 the first rows, 4 the footer, 5 the highlighted row. */
const char *device_guide_text(unsigned which)
{
    const char *title = "", *status = "", *hint = "", *rows[14] = {0}, *values[14] = {0};
    unsigned sel;
    if (!pair_guided) return "";
    guide_draw(&title, &status, rows, values, &hint, &sel);
    const char *out[] = {title, status, rows[0], rows[1], hint, sel < 14 ? rows[sel] : ""};
    return which < 6 && out[which] ? out[which] : "";
}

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
