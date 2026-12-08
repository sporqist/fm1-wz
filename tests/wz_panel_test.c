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
    assert(wz_route == WZ_PHONES && ph.page == PH_PREP);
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
    /* The menu's row is HEADPHONES, and the radio page behind SESSION > AUDIO OUT (titled so: MENU > HEADPHONES is another page) holds the radio and the
     * headphone rows only: the session rows (ROLE, MODE, SESSION, RECOVERY, LAYOUT) are SESSION's. */
    assert(!strcmp(MI_NAME[MI_BT], "HEADPHONES"));
    assert(!strcmp(wz_actions[WA_ADVANCED], "AUDIO OUT") && md_width("AUDIO OUT") <= md_width("HEADPHONES"));   /* SESSION's entry */
    assert(BT_SET_ROWS == 7 && !BT_DEVICES);
    assert(!strcmp(BT_NAME[BTR_ON], "BLUETOOTH") && !strcmp(BT_NAME[BTR_AUTO], "AUTOSTART") &&
           !strcmp(BT_NAME[BTR_PHONES], "HEADPHONES") && !strcmp(BT_NAME[BTR_VOLUME], "BT VOL") &&
           !strcmp(BT_NAME[BTR_SPEAKER], "SPEAKER") && !strcmp(BT_NAME[BTR_ALIGN], "AUDIO SYNC") &&
           !strcmp(BT_NAME[BTR_DELAY], "DELAY MS"));
    for (unsigned i = 0; i < BT_SET_ROWS; ++i)
        assert(strcmp(BT_NAME[i], "ROLE") && strcmp(BT_NAME[i], "MODE") && strcmp(BT_NAME[i], "SESSION") &&
               strcmp(BT_NAME[i], "RECOVERY") && strcmp(BT_NAME[i], "LAYOUT") && strcmp(BT_NAME[i], "RECONNECT"));
    btp.on = 1;
    wz_close();                                     /* SESSION > AUDIO OUT */
    bt_page_open();
    assert(ui.menu == 3 && bt_page_rows() == BT_SET_ROWS && btp.sel == BTR_ON);
    btp.msg = 0;                                    /* (an earlier step's message) */
    btp.msg_t = 0;
    capture("build/radio.ppm");                    /* (titled AUDIO OUT: see shots/radio.png) */
    select_by(1);
    assert(btp.sel == BTR_AUTO);
    capture("build/radio-autostart.ppm");
    select_by(-1);
    back();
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
