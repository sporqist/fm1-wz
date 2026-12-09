/* SPDX-License-Identifier: GPL-3.0-only */
#define FELUCCA_BLE 1
#define FELUCCA_HEADPHONE_AUDIO 1
#define WZ_WIFI_SESSION 1
#define SESSION_WIRE_CLOCK 1
#include "wifi/panel.c"
#include <assert.h>

static void ok(void) { device_button(B_OCTUP); }
static void back(void) { device_button(B_OCTDN); }
static void select_by(int delta) { device_turn(EN_SELECT, delta); }
static void change(int delta) { device_turn(EN_K1, delta); }
static void capture(const char *name)
{
    ui.force = 1;
    ui_draw();
    assert(!ui.force);
    host_blit_px = 0;
    ui_draw();
    assert(!host_blit_px);
    shot(name);
}
int main(void)
{
    device_init(0, 0);
    device_link(0);
    ui.menu = 1;
    ui.menu_sel = MI_BT;
    capture("build/menu.ppm");                    /* HEADPHONES is the second row */
    ui.menu_sel = MI_SESSION;
    ok();
    assert(wz_route == WZ_SESSION && !pair_active);
    capture("build/session.ppm");
    select_by(2);
    assert(!pair_active);
    ok();
    assert(wz_route == WZ_TIME && !pair_active);
    select_by(1);
    ok();
    /* Guided pairing: nothing to type, and no code reaches the radio. */
    assert(wz_route == WZ_CODE && pair_guided == 1 && bt_time_only());
    uint8_t code[8];
    assert(!core_wifi_code(code));
    change(10);
    ok();
    assert(pair_guided == 1 && !core_wifi_code(code));
    capture("build/code.ppm");
    assert(!memcmp(wifi_bond.code, (uint8_t[8]){0}, 8));
    back();
    assert(!pair_active && !pair_guided && !bt_time_only());
    transport_req = 0;
    back();
    assert(ui.menu == 1);
    select_by(1); ok();
    assert(wz_route == WZ_PHONES && ph.page == PH_HOME);
    capture("build/headphones.ppm");
    back();
    assert(ui.menu == 1 && !ph.active);
    select_by(1); ok();
    assert(wz_route == WZ_OUTPUT);
    speaker_set_mode(SPEAKER_DIGITAL_ONLY);
    ok();
    change(-1);
    assert(wz_route == WZ_WARN && speaker_mode() == SPEAKER_DIGITAL_ONLY);
    ok();
    assert(wz_route == WZ_OUTPUT && speaker_mode() == SPEAKER_DIGITAL_ONLY);
    select_by(3);
    change(1);
    assert(fx_peak_guard);
    capture("build/audio.ppm");
    select_by(1); ok();
    assert(wz_route == WZ_ALIGN && !align_click);
    change(1);
    select_by(1);
    change(5);
    assert(output_delay() == (25u * FS + 100) / 200 && !ALIGN_TICKS);
    select_by(2);
    ok();
    assert(align_click == 2);
    capture("build/delay.ppm");
    ok();
    assert(calibration.ticks == 25 && speaker_mode() == SPEAKER_DIGITAL_ONLY);
    back();
    speaker_set_mode(SPEAKER_PLAY_WITH_BT);
    ok(); change(1); select_by(3); ok();
    assert(align_click == 2 && !wz_sel);
    select_by(1); ok();
    assert(!calibration.ticks); /* Wireless path cannot be delayed. */
    select_by(-1); ok(); ok();
    assert(calibration.ticks == 2);
    select_by(1); ok();
    assert(calibration.ticks == 1);
    select_by(1); ok();
    assert(calibration.compare && !output_delay());
    select_by(1); ok();
    assert(!align_click && !calibration.compare && wz_sel == 6 && output_delay());
    speaker_set_mode(SPEAKER_DIGITAL_ONLY);
    back();
    assert(!output_delay() && !align_click && !calibration.active);
    phone_db.has_last = 1;
    phone_db.last[0] = 7;
    ok(); change(1); select_by(2); change(9);
    select_by(4); ok();
    assert(ALIGN_TICKS == 9 && ALIGN_MODE == ALIGN_MANUAL && !align_click);
    wz_load_delay((uint8_t[6]){8});
    assert(!ALIGN_MODE && !ALIGN_TICKS);
    wz_load_delay(phone_db.last);
    assert(ALIGN_TICKS == 9);
    bt_st_poll();
    assert(!bt_st.dirty);
    master_guard_set(0);
    memset(&wz_pref, 0, sizeof wz_pref);
    bt_st.loaded = 0;
    bt_st_load();
    assert(fx_peak_guard && speaker_mode() == SPEAKER_DIGITAL_ONLY && phone_db.last[0] == 7);
    /* There is no radio page: the menu's row is HEADPHONES, whose last two rows are the radio's BLUETOOTH and AUTOSTART;
     * the session rows are SESSION's, and the headphone rows, volume, route and sync are under HEADPHONES and AUDIO OUTPUT. */
    assert(!strcmp(MI_NAME[MI_BT], "HEADPHONES"));
    for (unsigned i = 0; i < sizeof wz_actions / sizeof *wz_actions; ++i)
        assert(strcmp(wz_actions[i], "WIRELESS") && strcmp(wz_actions[i], "SESSION EDITOR"));
    btp.on = 1;
    wz_close();
    wz_open(MI_BT);
    assert(ui.menu == 3 && wz_route == WZ_PHONES && ph.page == PH_HOME);
    select_by(3);                                   /* CONNECT, PAIR NEW, FORGET, BLUETOOTH */
    capture("build/radio.ppm");                    /* (HEADPHONES: BLUETOOTH and AUTOSTART last) */
    change(-1);
    assert(!btp.on);
    wz_radio_request = 0;
    change(1);
    assert(btp.on || wz_radio_request);             /* (the radio's own start is bt_page_input's) */
    wz_radio_request = 0;
    select_by(1);
    bt_set_t radio_set;
    bt_set_get(&radio_set);
    assert(!radio_set.autostart);
    change(1);
    bt_set_get(&radio_set);
    assert(radio_set.autostart);
    capture("build/radio-autostart.ppm");
    change(-1);
    bt_set_get(&radio_set);
    assert(!radio_set.autostart);
    back();
    assert(ui.menu == 1 && !ph.active);
    ui.menu = 0;
    /* SESSION: unlinked, it offers the roles and the recovery; linked it offers the share state and MODE. */
    uint8_t rows[14];
    unsigned n = wz_actions_for(rows), has_recover = 0, has_share = 0, has_mode = 0;
    for (unsigned i = 0; i < n; ++i)
        has_recover |= rows[i] == WA_RECOVER, has_share |= rows[i] == WA_SHARE, has_mode |= rows[i] == WA_MODE;
    assert(has_recover && !has_share && !has_mode);
    device_link(1);
    n = wz_actions_for(rows);
    has_recover = has_share = has_mode = 0;
    for (unsigned i = 0; i < n; ++i)
        has_recover |= rows[i] == WA_RECOVER, has_share |= rows[i] == WA_SHARE, has_mode |= rows[i] == WA_MODE;
    assert(has_recover && has_share && has_mode);
    for (unsigned i = 0; i < n; ++i)                /* a linked pair has MODE: no TIME SYNC pairing row beside it */
        assert(rows[i] != WA_TIME);
    wz_open(MI_SESSION);
    for (unsigned i = 0; i < n; ++i)
        if (rows[i] == WA_MODE) wz_sel = (uint8_t)i;
    bt_st.r.set &= (uint8_t)~BT_TIME_ONLY;          /* (wz_open loaded the saved state of the pairing steps above) */
    assert(!bt_time_only());
    change(1);
    assert(bt_time_only());
    change(-1);
    assert(!bt_time_only());
    capture("build/session-linked.ppm");
    puts("Panel tasks, quiet routing, monitor preview, headset profiles and stopped persistence passed");
    return 0;
}
