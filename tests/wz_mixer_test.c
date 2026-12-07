/* SPDX-License-Identifier: GPL-3.0-only */
#define FELUCCA_BLE 1
#define FELUCCA_HEADPHONE_AUDIO 1
#define WZ_WIFI_SESSION 1
#define SESSION_WIRE_CLOCK 1
#include "wifi/panel.c"
#include <assert.h>

static void show(void) { host_blit_px = 0; ui_draw(); }
static void open_page(unsigned n)
{
    ui.menu = 1;
    ui.menu_sel = n;
    device_button(B_OCTUP);
    assert(ui.menu == 3);
}
int main(void)
{
    device_init(0, 0);
    theme_set(THEME_TAG | THEME_NEON);
    open_page(MI_MIXER);
    assert(wz_route == WZ_MIXER);
    song.sel = desk.selected = 0;
    for (unsigned i = 0; i < 8; i++) {
        trk[i].peak = 1800 + 2900*i;
        trk[i].p[P_LEVEL] = 57 + 6*i;
    }
    trk[3].peak = 50000;
    trk[4].p[P_MUTE] = 1;
    master_meter.l = 12345;
    master_meter.r = TANH_Q15[256];
    master_meter.reduction = 16500;
    show();
    assert(host_blit_px == 240 * 240 && desk.hot == 8 && desk.clip == 2);
    shot("build/mixer.ppm");
    show();
    show();
    assert(!host_blit_px);
    trk[6].peak = 30000;
    show();
    assert(host_blit_px && host_blit_px <= 13 * 71);
    master_meter.l = 21000;
    show();
    assert(host_blit_px && host_blit_px <= 102 * 8); /* no title or footer */
    device_turn(EN_K1, 1);
    assert(trk[0].p[P_LEVEL] == 58);
    int pan = trk[0].p[P_PAN];
    device_turn(EN_K2, 1);
    assert(trk[0].p[P_PAN] == pan + 1);
    ws_layout = 1;
    wh.mask = 0x87;
    device_turn(EN_SELECT, 5);
    device_turn(EN_K1, -1);
    assert(desk.selected == 5 && song.sel == 0 && trk[5].p[P_LEVEL] == 87);
    device_turn(EN_SELECT, 2);
    assert(song.sel == 7);
    fm1_ms += 1001;
    show();
    assert(!desk.hot && !desk.clip);
    device_button(B_OCTDN);
    assert(ui.menu == 1);
    ws_layout = 0;
    open_page(MI_DISPLAY);
    show();
    uint16_t before = fb[0];
    device_turn(EN_K1, 1); device_turn(EN_K1, 1);
    show();
    assert(wz_dim == 2 && fb[0] && fb[0] != before);
    unsigned light = backlight;
    device_turn(EN_SELECT, 1);
    device_turn(EN_K1, 1);
    assert(wz_motion == 1 && backlight == light);
    device_button(B_OCTDN);
    open_page(MI_PROJECTS);
    assert(wz_route == WZ_PROJECTS);
    device_button(B_OCTDN);
    assert(ui.menu == 1);
    device_link(0);
    open_page(MI_SESSION);
    uint8_t actions[14];
    unsigned count = wz_actions_for(actions), index = 0;
    while (index < count && actions[index] != WA_NAME) ++index;
    assert(index < count);
    device_turn(EN_SELECT, index);
    device_button(B_OCTUP);
    assert(nm.kind == NK_DEVICE && ui.menu == 0);
    name_set(nm.s, "NEON RIDER");
    nm.cur = nm.len = 10;
    device_button(B_OCTUP);
    assert(!name_on() && str_eq(wz_player_name(0), "NEON RIDER"));
    home_tracks();
    track_select(3);
    wz_personal_frame();
    fm1_ms += 5100;
    wz_personal_frame();
    assert(wz_pref.has_view && wz_pref.track == 3);
    wz_pref.page = 255;
    track_select(0);
    wz_restore_view(0);
    assert(song.sel == 3 && mix_mode());
    ws_layout = 1;
    wh.mask = 0x87;
    track_select(1);
    wz_restore_view(0);
    assert(song.sel == 1 && mix_mode());
    puts("Mixer peaks, clip hold, partial redraw, Split, dimming, name editor and resume passed");
    return 0;
}
