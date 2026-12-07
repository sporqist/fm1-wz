/* SPDX-License-Identifier: GPL-3.0-only */
#include "wz_handover_device.c"

#ifndef WZ_OVERVIEW_INCLUDED
static void wz_back(void) { }
static const char *wz_player_name(int remote)
{
    return remote == (bt_fml.role == FML_FOLLOWER) ? "LUNA" : "ORBIT MAXIMUS";
}
#include "../firmware/src/wz_overview.c"
#endif

void ov_open(void) { ui.menu = 3; overview_open(); }
int ov_sel(void) { return ov.track; }
int ov_play(void) { return ov_transport; }
int ov_review(void) { return ov.review; }
void ov_play_press(void) { overview_input(1u << panel.btn[B_PLAY]); }
void ov_mono(void) { theme_set(THEME_TAG | 0u); ui.force = 1; }
void ov_time(int on) { if (on) bt_st.r.set |= BT_TIME_ONLY; else bt_st.r.set &= ~BT_TIME_ONLY; }
void ov_step(int delta, int key)
{
    turn(EN_SELECT, delta);
    overview_input(key ? 1u << panel.btn[key > 0 ? B_OCTUP : B_OCTDN] : 0);
}
int ov_draw(const char *file)
{
    static uint16_t cached[240 * 240];
    host_blit_px = 0;
    overview_draw();
    unsigned pixels = host_blit_px;
    memcpy(cached, fb, sizeof fb);
    ui.force = 1;
    overview_draw();
    ui.force = 0;
    if (file) shot(file);
    return memcmp(cached, fb, sizeof fb) ? -1 : (int)pixels;
}
