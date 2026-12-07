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
    assert(wz_route == WZ_CODE && pair_editing && bt_time_only());
    change(10);
    ok();
    change(11);
    assert(pair_code[0] == 0xab);
    capture("build/code.ppm");
    uint8_t code[8];
    assert(!core_wifi_code(code));
    select_by(14); ok();
    assert(!pair_editing && core_wifi_code(code) && code[0] == 0xab);
    ok();
    assert(pair_editing && !core_wifi_code(code) && pair_code[0] == 0xab);
    change(1);
    select_by(15); ok();
    assert(core_wifi_code(code) && code[0] == 0xbb);
    assert(!memcmp(wifi_bond.code, (uint8_t[8]){0}, 8));
    back();
    assert(!pair_active && !bt_time_only());
    transport_req = 0;
    back();
    assert(ui.menu == 1);
    select_by(1); ok();
    assert(wz_route == WZ_PHONES && ph.page == PH_PREP);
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
    puts("Panel tasks, quiet routing, monitor preview, headset profiles and stopped persistence passed");
    return 0;
}
